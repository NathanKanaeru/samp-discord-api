#include "Http.hpp"
#include "Logger.hpp"
#include "version.hpp"

#include <boost/asio/ssl/host_name_verification.hpp>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <random>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/socket.h>
#include <sys/time.h>
#endif

#ifndef PLUGIN_VERSION
#define PLUGIN_VERSION "unknown"
#endif

namespace
{
	using Streambuf_t = beast::flat_buffer;
	using Response_t = beast::http::response<beast::http::dynamic_body>;
	using ResponseCallback_t = std::function<void(Streambuf_t&, Response_t&)>;
	using TimePoint_t = std::chrono::steady_clock::time_point;

	constexpr std::size_t kMaxContentBytes = 2u * 1024u * 1024u;   // R-3
	constexpr std::size_t kMaxUrlBytes = 8192;
	constexpr std::uint64_t kBodyLimitBytes = 8ull * 1024ull * 1024ull; // S-3
	constexpr std::uint32_t kHeaderLimitBytes = 64u * 1024u;            // S-3
	constexpr unsigned int kMaxNetAttempts = 3;    // total tries per request
	constexpr unsigned int kMax429Retries = 5;     // T-1
	constexpr unsigned int kMax5xxRetries = 2;     // S-4 (3 tries total)
	constexpr std::size_t kMaxPendingEntries = 512;
	constexpr std::size_t kMaxBucketMappings = 1024;
	constexpr double kGlobalRequestsPerSecond = 50.0; // T-1 token bucket
	constexpr unsigned int kCircuitBreaker401Threshold = 5;
	constexpr long kSocketTimeoutSeconds = 15;     // T-4 SO_RCVTIMEO/SNDTIMEO

	bool IsIdempotent(beast::http::verb method)
	{
		return method == beast::http::verb::get
			|| method == beast::http::verb::head
			|| method == beast::http::verb::put
			|| method == beast::http::verb::delete_
			|| method == beast::http::verb::options;
	}

	std::chrono::milliseconds JitterMs(long max_ms)
	{
		thread_local std::mt19937 rng{ std::random_device{}() };
		std::uniform_int_distribution<long> dist(0, max_ms);
		return std::chrono::milliseconds(dist(rng));
	}

	// Parse a (possibly fractional) number of seconds, clamped. Rejects
	// trailing garbage other than whitespace. "0.5" -> 500 ms (T-2).
	bool ParseSecondsClamped(std::string const &text, double max_seconds,
		std::chrono::milliseconds &out)
	{
		if (text.empty())
			return false;
		errno = 0;
		char *end = nullptr;
		double value = std::strtod(text.c_str(), &end);
		if (end == text.c_str() || errno == ERANGE || !std::isfinite(value))
			return false;
		while (*end == ' ' || *end == '\t')
			++end;
		if (*end != '\0')
			return false;
		value = std::max(0.0, std::min(value, max_seconds));
		out = std::chrono::milliseconds(
			static_cast<long long>(std::llround(value * 1000.0)));
		return true;
	}

	bool HeaderValue(Response_t const &response, const char *name,
		std::string &out)
	{
		auto it = response.find(name);
		if (it == response.end())
			return false;
		out = it->value().to_string();
		return true;
	}

	std::string ToLower(std::string text)
	{
		for (char &c : text)
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
		return text;
	}

	// Minimal, bounded extraction from a 429 JSON body without pulling a
	// full parser onto the network thread for two scalar fields.
	bool Parse429Body(std::string const &body, double &retry_after_seconds,
		bool &is_global)
	{
		bool found = false;
		std::size_t pos = body.find("\"retry_after\"");
		if (pos != std::string::npos)
		{
			pos = body.find(':', pos);
			if (pos != std::string::npos)
			{
				char *end = nullptr;
				double value = std::strtod(body.c_str() + pos + 1, &end);
				if (end != body.c_str() + pos + 1 && std::isfinite(value))
				{
					retry_after_seconds = value;
					found = true;
				}
			}
		}
		pos = body.find("\"global\"");
		if (pos != std::string::npos)
		{
			pos = body.find(':', pos);
			if (pos != std::string::npos)
			{
				std::size_t value_pos =
					body.find_first_not_of(" \t\r\n", pos + 1);
				if (value_pos != std::string::npos
					&& body.compare(value_pos, 4, "true") == 0)
					is_global = true;
			}
		}
		return found;
	}

	bool IsAllDigits(std::string const &text)
	{
		return !text.empty()
			&& text.find_first_not_of("0123456789") == std::string::npos;
	}

	struct RouteInfo
	{
		std::string RouteKey; // "METHOD /channels/{channel_id}/messages"
		std::string MajorKey; // "channel_id=123" (may be empty)
	};

	// Build the rate-limit route template for a request target (T-2).
	// Major parameters (channel/guild/webhook id) keep their value in
	// MajorKey; every other id/token segment is templated away, so secrets
	// (interaction/webhook tokens) never enter keys or logs. The query
	// string is ignored.
	RouteInfo MakeRouteInfo(beast::http::verb method, std::string target)
	{
		std::size_t query = target.find('?');
		if (query != std::string::npos)
			target.erase(query);

		std::vector<std::string> segments;
		std::size_t start = 0;
		while (start < target.size())
		{
			std::size_t slash = target.find('/', start);
			std::string segment = target.substr(start,
				slash == std::string::npos ? std::string::npos
					: slash - start);
			if (!segment.empty())
				segments.push_back(segment);
			if (slash == std::string::npos)
				break;
			start = slash + 1;
		}
		// Drop the "/api/v10" prefix so keys match Discord's route naming.
		if (segments.size() >= 2 && segments[0] == "api"
			&& segments[1].size() > 1 && segments[1][0] == 'v'
			&& IsAllDigits(segments[1].substr(1)))
			segments.erase(segments.begin(), segments.begin() + 2);

		RouteInfo info;
		info.RouteKey = beast::http::to_string(method).to_string();
		for (std::size_t i = 0; i < segments.size(); ++i)
		{
			std::string const &segment = segments[i];
			std::string const prev = i > 0 ? segments[i - 1] : "";
			const char *major_name = nullptr;
			if (prev == "channels")
				major_name = "channel_id";
			else if (prev == "guilds")
				major_name = "guild_id";
			else if (prev == "webhooks")
				major_name = "webhook_id";

			info.RouteKey += '/';
			if (major_name != nullptr && IsAllDigits(segment))
			{
				info.RouteKey += '{';
				info.RouteKey += major_name;
				info.RouteKey += '}';
				if (!info.MajorKey.empty())
					info.MajorKey += '&';
				info.MajorKey += major_name;
				info.MajorKey += '=';
				info.MajorKey += segment;
			}
			else if (IsAllDigits(segment))
			{
				info.RouteKey += "{id}";
			}
			else if (segment.size() > 32
				&& segment.find_first_not_of(
					"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
					"0123456789-_.") == std::string::npos)
			{
				// Opaque token (interaction/webhook token): never key or
				// log its value.
				info.RouteKey += "{token}";
			}
			else
			{
				info.RouteKey += segment;
			}
		}
		if (segments.empty())
			info.RouteKey += '/';
		return info;
	}

	// Invoke a response callback exactly once, swallowing any exception it
	// throws so the network (or caller) thread survives (K-2).
	void InvokeCallback(ResponseCallback_t &callback, Streambuf_t &sb,
		Response_t &response)
	{
		if (!callback)
			return;
		try
		{
			callback(sb, response);
		}
		catch (std::exception const &e)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"HTTP response callback threw an exception: {}", e.what());
		}
		catch (...)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"HTTP response callback threw an unknown exception");
		}
	}

	// Synthetic failure (status 0): request never sent, rejected locally,
	// or its outcome is ambiguous and it must not be retried (K-4).
	void InvokeFailureCallback(ResponseCallback_t &callback,
		const char *reason)
	{
		Streambuf_t sb;
		Response_t response;
		response.version(11);
		response.result(0);
		response.reason(reason);
		response.prepare_payload();
		InvokeCallback(callback, sb, response);
	}

	void SetNativeSocketTimeouts(std::intptr_t native_socket)
	{
#if defined(_WIN32)
		DWORD timeout_ms = static_cast<DWORD>(kSocketTimeoutSeconds * 1000);
		::setsockopt(static_cast<SOCKET>(native_socket), SOL_SOCKET,
			SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout_ms),
			sizeof(timeout_ms));
		::setsockopt(static_cast<SOCKET>(native_socket), SOL_SOCKET,
			SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout_ms),
			sizeof(timeout_ms));
#else
		timeval timeout{};
		timeout.tv_sec = kSocketTimeoutSeconds;
		::setsockopt(static_cast<int>(native_socket), SOL_SOCKET,
			SO_RCVTIMEO, &timeout, sizeof(timeout));
		::setsockopt(static_cast<int>(native_socket), SOL_SOCKET,
			SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
	}
}

Http::Http(std::string token) :
	m_SslContext(asio::ssl::context::tls_client),
	m_Token(std::move(token))
{
	// All members are initialised at this point; configure TLS before the
	// network thread starts so it can never race the context (T-4).
	boost::system::error_code ec;
	m_SslContext.set_default_verify_paths(ec);
	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Could not load default TLS CA paths: {} ({})",
			ec.message(), ec.value());
	}
	m_SslContext.set_verify_mode(asio::ssl::verify_peer); // K-3
	m_SslContext.set_options(
		asio::ssl::context::default_workarounds
		| asio::ssl::context::no_sslv2
		| asio::ssl::context::no_sslv3
		| asio::ssl::context::no_tlsv1
		| asio::ssl::context::no_tlsv1_1); // TLS >= 1.2

	m_NetworkThreadRunning = true;
	m_NetworkThread = std::thread(&Http::NetworkThreadFunc, this);
}

Http::~Http()
{
	m_NetworkThreadRunning = false;
	WakeNetworkThread();

	// Wake a blocked read/write so join is bounded by the socket timeout
	// at worst, usually immediate (T-4). shutdown() only; the socket
	// itself stays owned by the stream on the network thread.
	std::intptr_t native_socket = m_NativeSocket.load();
	if (native_socket >= 0)
	{
#if defined(_WIN32)
		::shutdown(static_cast<SOCKET>(native_socket), SD_BOTH);
#else
		::shutdown(static_cast<int>(native_socket), SHUT_RDWR);
#endif
	}

	if (m_NetworkThread.joinable())
		m_NetworkThread.join();

	// Stragglers pushed in the shutdown race window: still answer every
	// callback exactly once (status 0) instead of leaking the entry.
	QueueEntry *raw_entry = nullptr;
	while (m_Queue.pop(raw_entry))
	{
		std::unique_ptr<QueueEntry> entry(raw_entry);
		InvokeFailureCallback(entry->Callback, "shutting down");
	}
}

void Http::WakeNetworkThread()
{
	{
		std::lock_guard<std::mutex> lock(m_WakeMutex);
	}
	m_WakeCv.notify_all();
}

bool Http::WaitInterruptible(std::chrono::milliseconds duration)
{
	std::unique_lock<std::mutex> lock(m_WakeMutex);
	m_WakeCv.wait_for(lock, duration,
		[this] { return !m_NetworkThreadRunning.load(); });
	return m_NetworkThreadRunning.load();
}

void Http::NetworkThreadFunc()
{
	std::deque<std::unique_ptr<QueueEntry>> pending;
	std::unordered_map<std::string, TimePoint_t> bucket_until;
	TimePoint_t global_until{};
	TimePoint_t circuit_until{};
	unsigned int consecutive_401 = 0;
	double tokens = kGlobalRequestsPerSecond;
	TimePoint_t last_refill = std::chrono::steady_clock::now();

	auto effective_bucket_key = [this](QueueEntry const &entry) {
		auto it = m_BucketHashes.find(entry.RouteKey);
		if (it != m_BucketHashes.end())
			return it->second + '|' + entry.MajorKey;
		return entry.RouteKey + '|' + entry.MajorKey;
	};

	while (m_NetworkThreadRunning)
	{
		try
		{
			// Capture the wake generation before touching the queue so a
			// push racing the wait below cannot be missed (S-2).
			std::uint64_t const seen_generation = m_WakeGeneration.load();

			while (pending.size() < kMaxPendingEntries)
			{
				QueueEntry *raw_entry = nullptr;
				if (!m_Queue.pop(raw_entry))
					break;
				pending.emplace_back(raw_entry);
			}

			if (pending.empty())
			{
				std::unique_lock<std::mutex> lock(m_WakeMutex);
				m_WakeCv.wait(lock, [this, seen_generation] {
					return !m_NetworkThreadRunning.load()
						|| m_WakeGeneration.load() != seen_generation;
				});
				continue;
			}

			TimePoint_t const now = std::chrono::steady_clock::now();
			double const elapsed = std::chrono::duration<double>(
				now - last_refill).count();
			last_refill = now;
			tokens = std::min(kGlobalRequestsPerSecond,
				tokens + elapsed * kGlobalRequestsPerSecond);
			TimePoint_t const token_ready_at = tokens >= 1.0 ? now
				: now + std::chrono::milliseconds(static_cast<long long>(
					(1.0 - tokens) / kGlobalRequestsPerSecond * 1000.0) + 1);

			// Pick the first entry that may go out now; rate-limited
			// entries stay pending without blocking other buckets.
			std::size_t chosen = pending.size();
			TimePoint_t wake_at = TimePoint_t::max();
			for (std::size_t i = 0; i < pending.size(); ++i)
			{
				QueueEntry &entry = *pending[i];
				TimePoint_t ready_at = std::max({ entry.ReadyAt,
					global_until, circuit_until, token_ready_at });
				auto bucket_it = bucket_until.find(
					effective_bucket_key(entry));
				if (bucket_it != bucket_until.end())
				{
					if (bucket_it->second <= now)
						bucket_until.erase(bucket_it);
					else
						ready_at = std::max(ready_at, bucket_it->second);
				}
				if (ready_at <= now)
				{
					chosen = i;
					break;
				}
				wake_at = std::min(wake_at, ready_at);
			}

			if (chosen == pending.size())
			{
				std::unique_lock<std::mutex> lock(m_WakeMutex);
				m_WakeCv.wait_until(lock, wake_at,
					[this, seen_generation] {
						return !m_NetworkThreadRunning.load()
							|| m_WakeGeneration.load() != seen_generation;
					});
				continue;
			}

			std::unique_ptr<QueueEntry> entry =
				std::move(pending[chosen]);
			pending.erase(pending.begin()
				+ static_cast<std::ptrdiff_t>(chosen));
			tokens -= 1.0;

			// ---- send one entry, with the K-4 retry matrix ----
			bool const idempotent = IsIdempotent(entry->Request->method());
			while (true)
			{
				if (!m_NetworkThreadRunning || !EnsureConnected())
				{
					InvokeFailureCallback(entry->Callback,
						"shutting down");
					break;
				}

				// Fresh parser/buffers per attempt (K-4, S-3).
				Streambuf_t sb;
				Response_t response;
				beast::http::response_parser<beast::http::dynamic_body>
					parser;
				parser.body_limit(kBodyLimitBytes);
				parser.header_limit(kHeaderLimitBytes);

				boost::system::error_code error_code;
				beast::get_lowest_layer(*m_SslStream).expires_after(
					std::chrono::seconds(kSocketTimeoutSeconds));
				beast::http::write(*m_SslStream, *entry->Request,
					error_code);
				if (error_code)
				{
					// Error before the write completed: safe to retry
					// for every method, POST/PATCH included (K-4).
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"Error while sending HTTP request '{}': {}",
						entry->RouteKey, error_code.message());
					Disconnect();
					if (++entry->AttemptsNet < kMaxNetAttempts
						&& m_NetworkThreadRunning)
					{
						WaitInterruptible(std::chrono::milliseconds(
							250 << entry->AttemptsNet) + JitterMs(250));
						continue;
					}
					InvokeFailureCallback(entry->Callback,
						"network error while sending");
					break;
				}

				beast::get_lowest_layer(*m_SslStream).expires_after(
					std::chrono::seconds(kSocketTimeoutSeconds));
				beast::http::read(*m_SslStream, sb, parser, error_code);
				if (error_code)
				{
					// The request was fully written; for POST/PATCH the
					// server may already have processed it. Never resend
					// (K-4): report the ambiguous failure as status 0.
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"Error while retrieving HTTP response for '{}': {}",
						entry->RouteKey, error_code.message());
					Disconnect();
					if (idempotent
						&& ++entry->AttemptsNet < kMaxNetAttempts
						&& m_NetworkThreadRunning)
					{
						WaitInterruptible(std::chrono::milliseconds(
							250 << entry->AttemptsNet) + JitterMs(250));
						continue;
					}
					InvokeFailureCallback(entry->Callback,
						"network error while receiving");
					break;
				}
				response = parser.release();
				unsigned int const status = response.result_int();
				bool const keep_alive = response.keep_alive(); // S-2

				// Learn / refresh the bucket hash for this route (T-2:
				// mapping is updatable, not insert-only).
				std::string bucket_hash;
				if (HeaderValue(response, "X-RateLimit-Bucket",
						bucket_hash) && !bucket_hash.empty())
				{
					if (m_BucketHashes.size() >= kMaxBucketMappings
						&& m_BucketHashes.find(entry->RouteKey)
							== m_BucketHashes.end())
					{
						m_BucketHashes.clear();
						Logger::Get()->Log(samplog_LogLevel::DEBUG,
							"rate-limit bucket mapping evicted (cap)");
					}
					m_BucketHashes[entry->RouteKey] = bucket_hash;
				}
				std::string const bucket_key =
					effective_bucket_key(*entry);

				// Preemptive per-bucket limit: Remaining 0 + Reset-After
				// (float seconds, clamped). The current entry already
				// succeeded/was answered; it is never requeued (K-4).
				std::string remaining;
				if (HeaderValue(response, "X-RateLimit-Remaining",
						remaining) && remaining == "0")
				{
					std::string reset_after;
					std::chrono::milliseconds delay{ 0 };
					if (HeaderValue(response, "X-RateLimit-Reset-After",
							reset_after)
						&& ParseSecondsClamped(reset_after, 60.0, delay))
					{
						bucket_until[bucket_key] =
							std::chrono::steady_clock::now() + delay
							+ std::chrono::milliseconds(100);
					}
				}
				if (bucket_until.size() > 4096)
				{
					TimePoint_t const prune_now =
						std::chrono::steady_clock::now();
					for (auto it = bucket_until.begin();
						it != bucket_until.end();)
					{
						if (it->second <= prune_now)
							it = bucket_until.erase(it);
						else
							++it;
					}
					if (bucket_until.size() > 4096)
						bucket_until.clear();
				}

				if (status == 429) // T-1
				{
					std::string body =
						beast::buffers_to_string(response.body().data());
					double retry_after_seconds = -1.0;
					bool is_global = false;
					Parse429Body(body, retry_after_seconds, is_global);

					std::string header;
					if (HeaderValue(response, "X-RateLimit-Global",
							header)
						&& ToLower(header) == "true")
						is_global = true;
					if (HeaderValue(response, "X-RateLimit-Scope",
							header)
						&& ToLower(header) == "global")
						is_global = true;

					std::chrono::milliseconds delay{ 1000 };
					if (retry_after_seconds >= 0.0)
					{
						delay = std::chrono::milliseconds(
							static_cast<long long>(std::llround(
								std::max(0.0, std::min(
									retry_after_seconds, 120.0))
								* 1000.0)));
					}
					else if (HeaderValue(response, "Retry-After", header))
					{
						ParseSecondsClamped(header, 120.0, delay);
					}

					TimePoint_t const until =
						std::chrono::steady_clock::now() + delay
						+ std::chrono::milliseconds(100);
					if (is_global)
						global_until = std::max(global_until, until);
					bucket_until[bucket_key] = std::max(
						bucket_until.count(bucket_key)
							? bucket_until[bucket_key] : TimePoint_t{},
						until);

					if (!keep_alive)
						Disconnect();

					if (entry->Attempts429 < kMax429Retries
						&& m_NetworkThreadRunning)
					{
						++entry->Attempts429;
						entry->ReadyAt = until;
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"429 on '{}' ({}), retry {}/{} after {} ms",
							entry->RouteKey,
							is_global ? "global" : "bucket",
							entry->Attempts429, kMax429Retries,
							delay.count());
						pending.push_back(std::move(entry));
					}
					else
					{
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"429 on '{}' giving up after {} retries",
							entry->RouteKey, entry->Attempts429);
						InvokeCallback(entry->Callback, sb, response);
					}
					break;
				}

				if ((status == 500 || status == 502 || status == 503
						|| status == 504)
					&& idempotent
					&& entry->Attempts5xx < kMax5xxRetries
					&& m_NetworkThreadRunning) // S-4
				{
					++entry->Attempts5xx;
					std::chrono::milliseconds delay =
						std::chrono::milliseconds(
							500 << entry->Attempts5xx) + JitterMs(500);
					std::string header;
					std::chrono::milliseconds retry_after{ 0 };
					if (HeaderValue(response, "Retry-After", header)
						&& ParseSecondsClamped(header, 60.0, retry_after))
						delay = std::max(delay, retry_after);
					entry->ReadyAt =
						std::chrono::steady_clock::now() + delay;
					Logger::Get()->Log(samplog_LogLevel::WARNING,
						"{} on '{}', retry {}/{} after {} ms",
						status, entry->RouteKey, entry->Attempts5xx,
						kMax5xxRetries, delay.count());
					if (!keep_alive)
						Disconnect();
					pending.push_back(std::move(entry));
					break;
				}

				if (status == 401) // T-1 circuit breaker
				{
					if (++consecutive_401
						>= kCircuitBreaker401Threshold)
					{
						circuit_until =
							std::chrono::steady_clock::now()
							+ std::chrono::seconds(60);
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"{} consecutive 401 responses: pausing all "
							"HTTP requests for 60 s (check the bot token)",
							consecutive_401);
					}
				}
				else
				{
					consecutive_401 = 0;
				}

				if (!keep_alive)
					Disconnect();

				InvokeCallback(entry->Callback, sb, response);
				break;
			}
		}
		catch (std::exception const &e)
		{
			// The REST thread must not die on an unexpected exception.
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"HTTP network thread exception: {}", e.what());
			WaitInterruptible(std::chrono::milliseconds(100));
		}
		catch (...)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"HTTP network thread unknown exception");
			WaitInterruptible(std::chrono::milliseconds(100));
		}
	}

	// Shutdown: answer everything still queued with status 0 (exactly
	// once) instead of silently dropping it.
	for (auto &entry : pending)
		InvokeFailureCallback(entry->Callback, "shutting down");
	pending.clear();
	QueueEntry *raw_entry = nullptr;
	while (m_Queue.pop(raw_entry))
	{
		std::unique_ptr<QueueEntry> entry(raw_entry);
		InvokeFailureCallback(entry->Callback, "shutting down");
	}

	Disconnect(true);
}

bool Http::EnsureConnected()
{
	if (m_Connected && m_SslStream)
		return true;

	// Initial-connect failure lands here too: keep retrying with backoff
	// instead of killing REST permanently (T-4).
	long backoff_seconds = 1;
	while (m_NetworkThreadRunning)
	{
		if (Connect())
		{
			m_Connected = true;
			return true;
		}
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"HTTP connect failed, retrying in {} s", backoff_seconds);
		if (!WaitInterruptible(std::chrono::seconds(backoff_seconds)
				+ JitterMs(500)))
			return false;
		backoff_seconds = std::min(backoff_seconds * 2, 30L);
	}
	return false;
}

bool Http::Connect()
{
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "Http::Connect");
	Disconnect();

	m_SslStream.reset(new SslStream_t(m_IoService, m_SslContext));

	const char *API_HOST = "discord.com";

	// Verify the peer certificate and that it names discord.com (K-3).
	m_SslStream->set_verify_mode(asio::ssl::verify_peer);
	m_SslStream->set_verify_callback(
		asio::ssl::host_name_verification(API_HOST));

	// Set SNI Hostname (many hosts need this to handshake successfully)
	if (!SSL_set_tlsext_host_name(m_SslStream->native_handle(), API_HOST))
	{
		beast::error_code ec{
			static_cast<int>(::ERR_get_error()),
			asio::error::get_ssl_category() };
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't set SNI hostname for Discord API URL: {} ({})",
			ec.message(), ec.value());
		m_SslStream.reset();
		return false;
	}

	// connect to REST API
	asio::ip::tcp::resolver r{ m_IoService };
	boost::system::error_code error;
	auto target = r.resolve(API_HOST, "443", error);
	if (error)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't resolve Discord API URL: {} ({})",
			error.message(), error.value());
		m_SslStream.reset();
		return false;
	}

	beast::get_lowest_layer(*m_SslStream).expires_after(
		std::chrono::seconds(30));
	beast::get_lowest_layer(*m_SslStream).connect(target, error);
	if (error)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't connect to Discord API: {} ({})",
			error.message(), error.value());
		m_SslStream.reset();
		return false;
	}

	auto &socket = beast::get_lowest_layer(*m_SslStream).socket();
	boost::system::error_code option_error;
	socket.set_option(asio::ip::tcp::no_delay(true), option_error); // S-2
	// Real kernel timeouts for the synchronous handshake/read/write below;
	// Beast expires_after alone needs a running io_context (T-4).
	SetNativeSocketTimeouts(
		static_cast<std::intptr_t>(socket.native_handle()));
	m_NativeSocket = static_cast<std::intptr_t>(socket.native_handle());

	// SSL handshake
	beast::get_lowest_layer(*m_SslStream).expires_after(
		std::chrono::seconds(kSocketTimeoutSeconds));
	m_SslStream->handshake(asio::ssl::stream_base::client, error);
	if (error)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't establish secured connection to Discord API: {} ({})",
			error.message(), error.value());
		Disconnect();
		return false;
	}

	return true;
}

void Http::Disconnect(bool graceful /*= false*/)
{
	m_Connected = false;
	// Clear before closing so the destructor does not shutdown() a
	// descriptor number that may already have been reused.
	m_NativeSocket = -1;
	if (!m_SslStream)
		return;

	boost::system::error_code error;
	if (graceful)
	{
		beast::get_lowest_layer(*m_SslStream).expires_after(
			std::chrono::seconds(5));
		m_SslStream->shutdown(error);
		if (error && error != boost::asio::error::eof
			&& error != boost::asio::ssl::error::stream_truncated)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"Error while shutting down SSL on HTTP connection: "
				"{} ({})", error.message(), error.value());
		}
	}
	auto &socket = beast::get_lowest_layer(*m_SslStream).socket();
	socket.shutdown(asio::ip::tcp::socket::shutdown_both, error);
	socket.close(error);
	m_SslStream.reset();
}

Http::SharedRequest_t Http::PrepareRequest(beast::http::verb const method,
	std::string const &url, std::string const &content, bool use_api)
{
	auto req = std::make_shared<Request_t>();
	req->method(method);
	req->target((use_api == true ? "/api/v10" : "") + url);
	req->version(11);
	req->insert(beast::http::field::connection, "keep-alive");
	req->insert(beast::http::field::host, "discord.com");
	req->insert(beast::http::field::user_agent,
		"DiscordBot (https://github.com/NathanKanaeru/samp-discord-api, "
		PLUGIN_VERSION ")"); // R-2
	if (!content.empty())
		req->insert(beast::http::field::content_type, "application/json");
	req->insert(beast::http::field::authorization, "Bot " + m_Token);
	req->body() = content;

	req->prepare_payload();

	return req;
}

void Http::SendRequest(beast::http::verb const method, std::string const &url,
	std::string const &content, ResponseCallback_t &&callback, bool use_api)
{
	RouteInfo const route = MakeRouteInfo(method,
		(use_api ? "/api/v10" : "") + url);
	std::string const method_str =
		beast::http::to_string(method).to_string();

	if (callback == nullptr)
	{
		// Always intercept the response so non-2xx replies are surfaced.
		// Bodies are never logged (R-2), only status and size.
		callback = CreateResponseCallback([method_str, route](Response r)
		{
			if (r.status / 100 != 2)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"{:s} {:s} --> {:d} {:s} (body {:d} bytes)",
					method_str, route.RouteKey, r.status, r.reason,
					r.body.size());
			}
			else if (Logger::Get()->IsLogLevel(samplog_LogLevel::DEBUG))
			{
				Logger::Get()->Log(samplog_LogLevel::DEBUG,
					"{:s} {:s} --> {:d} {:s} (body {:d} bytes)",
					method_str, route.RouteKey, r.status, r.reason,
					r.body.size());
			}
		});
	}
	else
	{
		// Wrap the user-supplied callback so its error responses are also
		// reported to the log even if the user code ignores them.
		auto inner = std::move(callback);
		callback = [inner, method_str, route](
			Streambuf_t &sb, Response_t &resp)
		{
			unsigned int const status = resp.result_int();
			if (status / 100 != 2)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"{:s} {:s} --> {:d} {:s} (body {:d} bytes)",
					method_str, route.RouteKey, status,
					resp.reason().to_string(), resp.body().size());
			}
			inner(sb, resp);
		};
	}

	// R-3: validate before anything reaches the queue or Beast.
	bool const url_invalid = url.empty() || url.size() > kMaxUrlBytes
		|| url.find_first_of(" \t\r\n") != std::string::npos
		|| std::any_of(url.begin(), url.end(), [](unsigned char c) {
			return c < 0x20 || c == 0x7f;
		});
	if (url_invalid || content.size() > kMaxContentBytes)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Rejecting HTTP {:s} request (invalid target or content "
			"{:d} bytes over the {:d} byte limit)",
			method_str, content.size(), kMaxContentBytes);
		InvokeFailureCallback(callback, "invalid request");
		return;
	}

	SharedRequest_t req;
	try
	{
		req = PrepareRequest(method, url, content, use_api);
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Could not prepare HTTP {:s} request '{}': {}",
			method_str, route.RouteKey, e.what());
		InvokeFailureCallback(callback, "invalid request");
		return;
	}

	if (!m_NetworkThreadRunning)
	{
		InvokeFailureCallback(callback, "shutting down");
		return;
	}

	std::unique_ptr<QueueEntry> entry(new QueueEntry(req,
		std::move(callback), route.RouteKey, route.MajorKey));
	if (!m_Queue.push(entry.get())) // S-1: queue full
	{
		std::uint64_t const dropped = ++m_QueueFullCount;
		if (dropped == 1 || dropped % 100 == 0)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"HTTP request queue full, dropping request '{}' "
				"({} dropped so far)", route.RouteKey, dropped);
		}
		InvokeFailureCallback(entry->Callback, "request queue full");
		return;
	}
	entry.release();
	m_WakeGeneration.fetch_add(1);
	WakeNetworkThread();
}

Http::ResponseCallback_t Http::CreateResponseCallback(ResponseCb_t &&callback)
{
	if (callback == nullptr)
		return nullptr;

	return [callback](Streambuf_t &sb, Response_t &resp)
	{
		callback({ resp.result_int(), resp.reason().to_string(),
			beast::buffers_to_string(resp.body().data()),
			beast::buffers_to_string(sb.data()) });
	};
}


void Http::Get(std::string const &url, ResponseCb_t &&callback, bool use_api)
{
	SendRequest(beast::http::verb::get, url, "",
		CreateResponseCallback(std::move(callback)), use_api);
}

void Http::Post(std::string const &url, std::string const &content,
	ResponseCb_t &&callback /*= nullptr*/)
{
	SendRequest(beast::http::verb::post, url, content,
		CreateResponseCallback(std::move(callback)));
}

void Http::Delete(std::string const &url)
{
	SendRequest(beast::http::verb::delete_, url, "", nullptr);
}

void Http::Put(std::string const &url, std::string const& content)
{
	SendRequest(beast::http::verb::put, url, content, nullptr);
}

void Http::Patch(std::string const &url, std::string const &content)
{
	SendRequest(beast::http::verb::patch, url, content, nullptr);
}

void Http::Delete(std::string const &url, ResponseCb_t &&callback)
{
	SendRequest(beast::http::verb::delete_, url, "",
		CreateResponseCallback(std::move(callback)));
}

void Http::Put(std::string const &url, std::string const &content,
	ResponseCb_t &&callback)
{
	SendRequest(beast::http::verb::put, url, content,
		CreateResponseCallback(std::move(callback)));
}

void Http::Patch(std::string const &url, std::string const &content,
	ResponseCb_t &&callback)
{
	SendRequest(beast::http::verb::patch, url, content,
		CreateResponseCallback(std::move(callback)));
}
