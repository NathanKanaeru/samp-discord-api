#include "WebSocket.hpp"
#include "Logger.hpp"
#include "sdk.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/version.hpp>
#if BOOST_VERSION >= 107300
#include <boost/asio/ssl/host_name_verification.hpp>
#else
#include <boost/asio/ssl/rfc2818_verification.hpp>
#endif

extern logprintf_t logprintf;

const double WebSocket::TOKEN_BUCKET_CAPACITY = 120.0;
const double WebSocket::TOKEN_BUCKET_REFILL_PER_SEC = 2.0;

namespace
{

std::mt19937::result_type MakeSeed()
{
	std::uint64_t seed = static_cast<std::uint64_t>(
		std::chrono::steady_clock::now().time_since_epoch().count());
	try
	{
		std::random_device rd;
		seed ^= (static_cast<std::uint64_t>(rd()) << 32) | rd();
	}
	catch (...)
	{
		// random_device is unavailable on some platforms; the clock seed
		// is enough for backoff/heartbeat jitter.
	}
	return static_cast<std::mt19937::result_type>(seed ^ (seed >> 32));
}

// Parses wss://host[:port][/path] (as returned in READY's
// resume_gateway_url). Returns false on anything malformed so the caller
// can fall back to the default gateway host.
bool ParseGatewayUrl(std::string const &url, std::string &host,
	std::string &port, std::string &path)
{
	std::string rest = url;
	std::size_t scheme_end = rest.find("://");
	if (scheme_end != std::string::npos)
		rest = rest.substr(scheme_end + 3);

	std::size_t path_begin = rest.find('/');
	std::string authority = (path_begin == std::string::npos)
		? rest : rest.substr(0, path_begin);
	std::string parsed_path = (path_begin == std::string::npos)
		? std::string() : rest.substr(path_begin);

	if (authority.empty() ||
		authority.find_first_of(" \t@") != std::string::npos)
		return false;

	std::string parsed_host = authority;
	std::string parsed_port = "443";
	std::size_t colon = authority.find_last_of(':');
	if (colon != std::string::npos)
	{
		std::string port_part = authority.substr(colon + 1);
		if (port_part.empty() ||
			port_part.find_first_not_of("0123456789") != std::string::npos)
			return false;
		parsed_host = authority.substr(0, colon);
		parsed_port = port_part;
	}
	if (parsed_host.empty())
		return false;

	if (parsed_path.empty())
		parsed_path = "/";
	if (parsed_path.find('?') == std::string::npos)
		parsed_path += "?encoding=json&v=10";

	host = parsed_host;
	port = parsed_port;
	path = parsed_path;
	return true;
}

} // anonymous namespace

WebSocket::WebSocket() :
	_ioContext(),
	_strand(_ioContext.get_executor()),
	_resolver(_ioContext),
	_sslContext(asio::ssl::context::tls_client),
	_stopping(false),
	_reconnectTimer(_ioContext),
	_deadlineTimer(_ioContext),
	_writeTimer(_ioContext),
	m_HeartbeatTimer(_ioContext),
	m_HeartbeatInterval(41250),
	_tokens(TOKEN_BUCKET_CAPACITY),
	_lastTokenRefill(std::chrono::steady_clock::now()),
	_rng(MakeSeed())
{
	// Verify the gateway certificate chain and (per connection, in
	// OnConnect) the hostname. The identify payload carries the bot token,
	// so an unverified TLS session would hand it to any MITM.
	beast::error_code ec;
	_sslContext.set_default_verify_paths(ec);
	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't load default CA verify paths for Discord gateway: {} ({}); "
			"TLS verification may fail if no CA bundle is available",
			ec.message(), ec.value());
	}
	_sslContext.set_verify_mode(asio::ssl::verify_peer, ec);
	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't enable TLS peer verification for Discord gateway: {} ({})",
			ec.message(), ec.value());
	}
	// Minimum TLS 1.2.
	_sslContext.set_options(
		asio::ssl::context::no_sslv2 |
		asio::ssl::context::no_sslv3 |
		asio::ssl::context::no_tlsv1 |
		asio::ssl::context::no_tlsv1_1, ec);
	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Can't restrict Discord gateway TLS versions: {} ({})",
			ec.message(), ec.value());
	}
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::WebSocket");
}

WebSocket::~WebSocket()
{
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::~WebSocket");

	_stopping.store(true);
	if (_netThread && _netThread->joinable())
	{
		if (_netThread->get_id() == std::this_thread::get_id())
		{
			// Destroyed from inside a gateway event handler: cannot join
			// ourselves. Queue the shutdown and detach.
			asio::post(_strand, [this]() { ShutdownOnStrand(); });
			_netThread->detach();
		}
		else
		{
			asio::post(_strand, [this]() { ShutdownOnStrand(); });
			_netThread->join();
		}
	}
}

void WebSocket::Initialize(std::string token, std::string gateway_url, int intents)
{
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::Initialize");

	if (_initialized || _stopping.load())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"WebSocket::Initialize called again; ignoring");
		return;
	}
	_initialized = true;
	_gatewayUrl = gateway_url;
	_apiToken = token;
	_intents = intents;

	// Queued behind any RegisterEvent posts made before Initialize(), so
	// handlers are in place before the first payload can arrive.
	asio::post(_strand, [this]() { StartConnect(); });

	_netThread = std::make_unique<std::thread>([this]()
	{
		while (!_stopping.load())
		{
			try
			{
				_ioContext.run();
				break;
			}
			catch (std::exception const &e)
			{
				// Handlers are individually guarded; this is the last
				// line of defence so one bad payload can never take the
				// whole game server down with the network thread.
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"Discord gateway io_context exception: {}", e.what());
				if (_stopping.load())
					break;
				_ioContext.restart();
			}
			catch (...)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"Discord gateway io_context unknown exception");
				if (_stopping.load())
					break;
				_ioContext.restart();
			}
		}
	});
}

void WebSocket::StartConnect()
{
	if (_stopping.load() || _fatalStop)
		return;
	if (_state != State::Disconnected && _state != State::WaitingReconnect)
		return; // already connecting/connected: idempotent

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::StartConnect");

	++_generation;
	const std::uint64_t generation = _generation;
	_state = State::Connecting;
	_helloReceived = false;
	_awaitingAck = false;
	_writeQueue.clear();
	_writeInProgress = false;
	_currentWriteBuffer.reset();
	_tokens = TOKEN_BUCKET_CAPACITY;
	_lastTokenRefill = std::chrono::steady_clock::now();

	// Resume goes to the host Discord handed us in READY; a fresh identify
	// goes to the default gateway.
	_currentHost = _gatewayUrl;
	_currentPort = "443";
	_currentPath = "/?encoding=json&v=10";
	if (CanResume() && !_resumeGatewayUrl.empty())
	{
		if (!ParseGatewayUrl(_resumeGatewayUrl, _currentHost,
				_currentPort, _currentPath))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring malformed resume_gateway_url; using default gateway");
			_currentHost = _gatewayUrl;
			_currentPort = "443";
			_currentPath = "/?encoding=json&v=10";
		}
	}
	else if (_gatewayUrl.find("://") != std::string::npos)
	{
		ParseGatewayUrl(_gatewayUrl, _currentHost, _currentPort, _currentPath);
	}

	try
	{
		_resolver.async_resolve(_currentHost, _currentPort,
			asio::bind_executor(_strand,
				[this, generation](beast::error_code ec,
					asio::ip::tcp::resolver::results_type results)
			{
				OnResolve(generation, ec, results);
			}));
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway resolve: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::OnResolve(std::uint64_t generation, beast::error_code ec,
	asio::ip::tcp::resolver::results_type results)
{
	if (generation != _generation)
		return;
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::OnResolve");

	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't resolve Discord gateway host '{}': {} ({})",
			_currentHost, ec.message(), ec.value());
		TerminateConnection(generation, true, 0, false, false);
		return;
	}

	try
	{
		std::shared_ptr<WebSocketStream_t> stream =
			std::make_shared<WebSocketStream_t>(_strand, _sslContext);
		_websocket = stream;
		_readBuffer = std::make_shared<beast::multi_buffer>();
		stream->read_message_max(MAX_READ_MESSAGE_BYTES);

		beast::get_lowest_layer(*stream).expires_after(
			std::chrono::seconds(30));
		beast::get_lowest_layer(*stream).async_connect(results,
			asio::bind_executor(_strand,
				[this, generation, stream](beast::error_code connect_ec,
					asio::ip::tcp::resolver::results_type::endpoint_type ep)
			{
				OnConnect(generation, stream, connect_ec, ep);
			}));
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway connect: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::OnConnect(std::uint64_t generation,
	std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec,
	asio::ip::tcp::resolver::results_type::endpoint_type ep)
{
	boost::ignore_unused(ep);
	if (generation != _generation)
		return;
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::OnConnect");

	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't connect to Discord gateway: {} ({})",
			ec.message(), ec.value());
		TerminateConnection(generation, true, 0, false, false);
		return;
	}

	try
	{
		// SNI (required for Cloudflare / Discord gateway) plus certificate
		// hostname verification against the host we actually dialed,
		// which may be a resume host rather than gateway.discord.gg.
		if (!SSL_set_tlsext_host_name(
				stream->next_layer().native_handle(), _currentHost.c_str()))
		{
			beast::error_code ssl_ec{
				static_cast<int>(::ERR_get_error()),
				asio::error::get_ssl_category() };
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Can't set SNI hostname for Discord gateway: {} ({})",
				ssl_ec.message(), ssl_ec.value());
			TerminateConnection(generation, true, 0, false, false);
			return;
		}
		stream->next_layer().set_verify_mode(asio::ssl::verify_peer);
#if BOOST_VERSION >= 107300
		stream->next_layer().set_verify_callback(
			asio::ssl::host_name_verification(_currentHost));
#else
		stream->next_layer().set_verify_callback(
			asio::ssl::rfc2818_verification(_currentHost));
#endif

		beast::get_lowest_layer(*stream).expires_after(
			std::chrono::seconds(30));
		stream->next_layer().async_handshake(
			asio::ssl::stream_base::client,
			asio::bind_executor(_strand,
				[this, generation, stream](beast::error_code hs_ec)
			{
				OnSslHandshake(generation, stream, hs_ec);
			}));
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway TLS handshake: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::OnSslHandshake(std::uint64_t generation,
	std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec)
{
	if (generation != _generation)
		return;
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::OnSslHandshake");

	if (ec)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't establish secured connection to Discord gateway: {} ({})",
			ec.message(), ec.value());
		TerminateConnection(generation, true, 0, false, false);
		return;
	}

	try
	{
		// websocket stream has its own timeout system
		beast::get_lowest_layer(*stream).expires_never();
		stream->set_option(
			beast::websocket::stream_base::timeout::suggested(
				beast::role_type::client));
		stream->read_message_max(MAX_READ_MESSAGE_BYTES);
		stream->set_option(beast::websocket::stream_base::decorator(
			[](beast::websocket::request_type &req)
		{
			req.set(beast::http::field::user_agent,
				std::string(BOOST_BEAST_VERSION_STRING) +
				" samp-discord-api");
		}));

		stream->async_handshake(_currentHost + ":" + _currentPort,
			_currentPath,
			asio::bind_executor(_strand,
				[this, generation, stream](beast::error_code hs_ec)
			{
				OnHandshake(generation, stream, hs_ec);
			}));
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway websocket handshake: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::OnHandshake(std::uint64_t generation,
	std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec)
{
	if (generation != _generation)
		return;
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::OnHandshake");

	if (ec)
	{
		std::uint16_t code = stream->reason().code;
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't upgrade to WSS protocol: {} ({}), close code {}",
			ec.message(), ec.value(), code);
		if (code != 0)
			TerminateForCloseCode(generation, code);
		else
			TerminateConnection(generation, true, 0, false, false);
		return;
	}

	// Identify/resume is only sent after Hello (opcode 10), per protocol.
	// The reconnect backoff counter is deliberately NOT reset here: only a
	// READY/RESUMED proves the session works.
	_state = State::AwaitingHello;
	_deadlineTimer.expires_after(std::chrono::seconds(30));
	_deadlineTimer.async_wait(asio::bind_executor(_strand,
		[this, generation](beast::error_code wait_ec)
	{
		OnDeadline(generation, wait_ec);
	}));
	Read(generation, stream, _readBuffer);
}

void WebSocket::Disconnect(bool reconnect /*= false*/)
{
	// Safe from any thread; the actual transition happens on the strand.
	asio::post(_strand, [this, reconnect]()
	{
		TerminateConnection(_generation, reconnect,
			reconnect ? 4000 : 1000, false, false);
	});
}

void WebSocket::ClearSession()
{
	m_SessionId.clear();
	_hasSequence = false;
	_sequenceNumber = 0;
	_resumeGatewayUrl.clear();
}

void WebSocket::TerminateConnection(std::uint64_t generation, bool reconnect,
	std::uint16_t close_code, bool clear_session, bool fatal,
	long delay_override_ms /*= -1*/)
{
	if (generation != _generation)
		return; // a newer connection already superseded this one
	if (_state == State::Stopped)
		return;

	if (fatal)
		_fatalStop = true;
	if (clear_session)
		ClearSession();

	if (_state == State::WaitingReconnect)
	{
		if (reconnect && !_fatalStop && !_stopping.load())
			return; // reconnect already scheduled: idempotent
		_reconnectTimer.cancel();
		++_generation; // invalidate the pending reconnect handler
		_state = State::Disconnected;
		return;
	}
	if (_state == State::Disconnected)
	{
		if (reconnect && !_fatalStop && !_stopping.load())
		{
			_state = State::WaitingReconnect;
			ScheduleReconnect(delay_override_ms);
		}
		return;
	}

	Logger::Get()->Log(samplog_LogLevel::DEBUG,
		"WebSocket::TerminateConnection(reconnect={}, close_code={})",
		reconnect, close_code);

	const bool was_open = IsOpenState();
	const bool write_was_in_progress = _writeInProgress;

	// Cancel everything belonging to this generation first; their handlers
	// will observe the generation bump below and drop out.
	m_HeartbeatTimer.cancel();
	_deadlineTimer.cancel();
	_writeTimer.cancel();
	_writeTimerArmed = false;
	_resolver.cancel();
	_writeQueue.clear();
	_writeInProgress = false;
	_currentWriteBuffer.reset();
	_awaitingAck = false;
	_helloReceived = false;

	std::shared_ptr<WebSocketStream_t> stream = _websocket;
	_websocket.reset();
	_readBuffer.reset();

	++_generation;
	const bool will_reconnect =
		reconnect && !_fatalStop && !_stopping.load();
	_state = will_reconnect ? State::WaitingReconnect : State::Disconnected;

	if (stream)
	{
		if (close_code != 0 && was_open && !write_was_in_progress)
		{
			// Graceful close with our code (4000 for resume-able drops).
			// Skipped while a write is in flight: Beast allows only one
			// composed write, so that case hard-closes below instead.
			try
			{
				beast::websocket::close_reason reason(close_code);
				beast::get_lowest_layer(*stream).expires_after(
					std::chrono::seconds(5));
				stream->async_close(reason,
					asio::bind_executor(_strand,
						[stream](beast::error_code close_ec)
				{
					Logger::Get()->Log(samplog_LogLevel::DEBUG,
						"WebSocket::OnClose({})", close_ec.message());
				}));
			}
			catch (...)
			{
				beast::get_lowest_layer(*stream).close();
			}
		}
		else
		{
			beast::get_lowest_layer(*stream).close();
		}
	}

	if (will_reconnect)
		ScheduleReconnect(delay_override_ms);
}

void WebSocket::TerminateForCloseCode(std::uint64_t generation,
	std::uint16_t code)
{
	// https://discord.com/developers/docs/topics/opcodes-and-status-codes#gateway-gateway-close-event-codes
	switch (code)
	{
	case 4004: // authentication failed
	case 4010: // invalid shard
	case 4011: // sharding required
	case 4012: // invalid API version
	case 4013: // invalid intent(s)
	case 4014: // disallowed intent(s)
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Discord gateway closed with fatal code {}; not reconnecting. "
			"Fix the bot token/intents/shard configuration and restart.",
			code);
		if (code == 4014)
			logprintf(" >> discord-connector: bot could not connect due to intent permissions. Modify your discord bot settings and enable every intent.");
		else if (code == 4004)
			logprintf(" >> discord-connector: Discord rejected the bot token (close code 4004). Check the configured token.");
		else
			logprintf(" >> discord-connector: Discord gateway fatal close code %u; not reconnecting.", static_cast<unsigned int>(code));
		TerminateConnection(generation, false, 0, true, true);
		break;
	case 4007: // invalid sequence
	case 4009: // session timed out
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Discord gateway closed with code {}; session is not resumable, "
			"reconnecting with a fresh identify", code);
		TerminateConnection(generation, true, 0, true, false);
		break;
	default: // 4000-4003, 4005, 4008, 1000/1001, ...: resume if we can
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Discord gateway closed with code {}; reconnecting{}",
			code, CanResume() ? " and resuming session" : "");
		TerminateConnection(generation, true, 0, false, false);
		break;
	}
}

void WebSocket::ScheduleReconnect(long delay_override_ms)
{
	++_reconnectCount;

	long delay_ms;
	if (delay_override_ms >= 0)
	{
		delay_ms = delay_override_ms;
	}
	else
	{
		// Exponential backoff capped at 60s, full jitter in [1s, cap] so a
		// fleet of servers dropped at once does not reconnect in lockstep.
		// The counter only resets after READY/RESUMED, so a session that
		// keeps failing authentication backs off instead of hammering the
		// identify limit every couple of seconds.
		unsigned int cap_seconds = std::min(
			1u << std::min(_reconnectCount, 6u), 60u);
		std::uniform_int_distribution<long> dist(
			1000, static_cast<long>(cap_seconds) * 1000);
		delay_ms = dist(_rng);
	}

	Logger::Get()->Log(samplog_LogLevel::INFO,
		"reconnecting to Discord gateway in {:.1f} seconds",
		delay_ms / 1000.0);

	const std::uint64_t generation = _generation;
	_reconnectTimer.expires_after(std::chrono::milliseconds(delay_ms));
	_reconnectTimer.async_wait(asio::bind_executor(_strand,
		[this, generation](beast::error_code ec)
	{
		OnReconnect(generation, ec);
	}));
}

void WebSocket::OnReconnect(std::uint64_t generation, beast::error_code ec)
{
	if (generation != _generation)
		return;
	if (ec)
	{
		if (ec != asio::error::operation_aborted)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"reconnect timer error: {} ({})", ec.message(), ec.value());
		return;
	}
	if (_state == State::WaitingReconnect)
		StartConnect();
}

void WebSocket::OnDeadline(std::uint64_t generation, beast::error_code ec)
{
	if (generation != _generation || ec)
		return;
	if (_state == State::AwaitingHello ||
		_state == State::Identifying || _state == State::Resuming)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Discord gateway did not complete Hello/identify in time; "
			"reconnecting");
		TerminateConnection(generation, true, 4000, false, false);
	}
}

void WebSocket::ShutdownOnStrand()
{
	++_generation;
	_state = State::Stopped;
	m_HeartbeatTimer.cancel();
	_deadlineTimer.cancel();
	_writeTimer.cancel();
	_writeTimerArmed = false;
	_reconnectTimer.cancel();
	_resolver.cancel();
	_writeQueue.clear();
	_writeInProgress = false;
	_currentWriteBuffer.reset();
	if (_websocket)
	{
		beast::get_lowest_layer(*_websocket).close();
		_websocket.reset();
	}
	_readBuffer.reset();
	// With timers cancelled and the socket closed, pending handlers drain
	// as operation_aborted and io_context::run() returns for the join.
}

void WebSocket::Read(std::uint64_t generation,
	std::shared_ptr<WebSocketStream_t> stream,
	std::shared_ptr<beast::multi_buffer> buffer)
{
	if (generation != _generation || !stream || !buffer)
		return;
	try
	{
		stream->async_read(*buffer,
			asio::bind_executor(_strand,
				[this, generation, stream, buffer](beast::error_code ec,
					std::size_t bytes_transferred)
		{
			OnRead(generation, stream, buffer, ec, bytes_transferred);
		}));
	}
	catch (std::exception const &e)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway read: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::DispatchEvent(Event event, json const &data)
{
	// Copy the handler list first: a handler may register more handlers
	// (posted to the strand, so not during this loop, but stay safe) and
	// one throwing handler must not starve the others or kill the read.
	std::vector<EventCallback_t> callbacks;
	auto range = m_EventMap.equal_range(event);
	for (auto it = range.first; it != range.second; ++it)
		callbacks.push_back(it->second);

	for (std::size_t i = 0; i < callbacks.size(); ++i)
	{
		try
		{
			callbacks[i](data);
		}
		catch (json::exception const &e)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Discord gateway event handler JSON error: {}", e.what());
		}
		catch (std::exception const &e)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Discord gateway event handler error: {}", e.what());
		}
		catch (...)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Discord gateway event handler unknown error");
		}
	}
}

void WebSocket::OnRead(std::uint64_t generation,
	std::shared_ptr<WebSocketStream_t> stream,
	std::shared_ptr<beast::multi_buffer> buffer,
	beast::error_code ec, std::size_t bytes_transferred)
{
	if (generation != _generation)
		return; // stale connection; its buffer/stream are its own

	if (ec)
	{
		buffer->clear();
		if (ec == asio::error::operation_aborted)
			return; // we terminated this connection ourselves

		const std::uint16_t code = stream->reason().code;
		if (ec == beast::websocket::error::message_too_big)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Discord gateway message exceeded {} bytes; "
				"reconnecting cleanly", MAX_READ_MESSAGE_BYTES);
			TerminateConnection(generation, true, 0, false, false);
		}
		else if (code != 0)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Discord terminated websocket connection; reason: {} ({})",
				stream->reason().reason.c_str(), code);
			TerminateForCloseCode(generation, code);
		}
		else
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Can't read from Discord websocket gateway: {} ({})",
				ec.message(), ec.value());
			TerminateConnection(generation, true, 0, false, false);
		}
		return;
	}

	// Nothing in here may escape: a malformed payload or a throwing event
	// handler must cost one message, not the whole game server process.
	try
	{
		std::string text = beast::buffers_to_string(buffer->data());
		buffer->clear();

		json result = json::parse(text);
		if (!result.is_object())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"Discord gateway payload is not a JSON object ({} bytes); ignoring",
				bytes_transferred);
		}
		else
		{
			json::const_iterator op_it = result.find("op");
			if (op_it == result.end() ||
				(!op_it->is_number_integer() && !op_it->is_number_unsigned()))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"Discord gateway payload has no valid opcode; ignoring");
			}
			else
			{
				const long long opcode = op_it->get<long long>();
				json::const_iterator d_it = result.find("d");
				const bool has_d = d_it != result.end();

				switch (opcode)
				{
				case 0: // dispatch
				{
					// "s" may legitimately be null.
					json::const_iterator s_it = result.find("s");
					if (s_it != result.end() &&
						(s_it->is_number_unsigned() ||
							(s_it->is_number_integer() &&
								s_it->get<long long>() >= 0)))
					{
						_sequenceNumber = s_it->get<std::uint64_t>();
						_hasSequence = true;
					}

					json::const_iterator t_it = result.find("t");
					if (t_it == result.end() || !t_it->is_string())
					{
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"Discord gateway dispatch has no valid event name; ignoring");
						break;
					}
					const std::string event_name = t_it->get<std::string>();
					json data = has_d ? *d_it : json::object();

#define __WS_EVENT_MAP_PAIR(event) { #event, Event::event }
					static const std::unordered_map<std::string, Event> events_map{
						__WS_EVENT_MAP_PAIR(READY),
						__WS_EVENT_MAP_PAIR(RESUMED),
						__WS_EVENT_MAP_PAIR(GUILD_CREATE),
						__WS_EVENT_MAP_PAIR(GUILD_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_DELETE),
						__WS_EVENT_MAP_PAIR(GUILD_ROLE_CREATE),
						__WS_EVENT_MAP_PAIR(GUILD_ROLE_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_ROLE_DELETE),
						__WS_EVENT_MAP_PAIR(CHANNEL_CREATE),
						__WS_EVENT_MAP_PAIR(CHANNEL_UPDATE),
						__WS_EVENT_MAP_PAIR(CHANNEL_DELETE),
						__WS_EVENT_MAP_PAIR(CHANNEL_PINS_UPDATE),
						__WS_EVENT_MAP_PAIR(THREAD_CREATE),
						__WS_EVENT_MAP_PAIR(THREAD_UPDATE),
						__WS_EVENT_MAP_PAIR(THREAD_DELETE),
						__WS_EVENT_MAP_PAIR(THREAD_LIST_SYNC),
						__WS_EVENT_MAP_PAIR(THREAD_MEMBER_UPDATE),
						__WS_EVENT_MAP_PAIR(THREAD_MEMBERS_UPDATE),
						__WS_EVENT_MAP_PAIR(STAGE_INSTANCE_CREATE),
						__WS_EVENT_MAP_PAIR(STAGE_INSTANCE_UPDATE),
						__WS_EVENT_MAP_PAIR(STAGE_INSTANCE_DELETE),
						__WS_EVENT_MAP_PAIR(GUILD_MEMBER_ADD),
						__WS_EVENT_MAP_PAIR(GUILD_MEMBER_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_MEMBER_REMOVE),
						__WS_EVENT_MAP_PAIR(GUILD_AUDIT_LOG_ENTRY_CREATE),
						__WS_EVENT_MAP_PAIR(GUILD_BAN_ADD),
						__WS_EVENT_MAP_PAIR(GUILD_BAN_REMOVE),
						__WS_EVENT_MAP_PAIR(GUILD_EMOJIS_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_STICKERS_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_INTEGRATIONS_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_MEMBERS_CHUNK),
						__WS_EVENT_MAP_PAIR(INTEGRATION_CREATE),
						__WS_EVENT_MAP_PAIR(INTEGRATION_UPDATE),
						__WS_EVENT_MAP_PAIR(INTEGRATION_DELETE),
						__WS_EVENT_MAP_PAIR(WEBHOOKS_UPDATE),
						__WS_EVENT_MAP_PAIR(INVITE_CREATE),
						__WS_EVENT_MAP_PAIR(INVITE_DELETE),
						__WS_EVENT_MAP_PAIR(VOICE_STATE_UPDATE),
						__WS_EVENT_MAP_PAIR(PRESENCE_UPDATE),
						__WS_EVENT_MAP_PAIR(MESSAGE_CREATE),
						__WS_EVENT_MAP_PAIR(MESSAGE_UPDATE),
						__WS_EVENT_MAP_PAIR(MESSAGE_DELETE),
						__WS_EVENT_MAP_PAIR(MESSAGE_DELETE_BULK),
						__WS_EVENT_MAP_PAIR(MESSAGE_REACTION_ADD),
						__WS_EVENT_MAP_PAIR(MESSAGE_REACTION_REMOVE),
						__WS_EVENT_MAP_PAIR(MESSAGE_REACTION_REMOVE_ALL),
						__WS_EVENT_MAP_PAIR(MESSAGE_REACTION_REMOVE_EMOJI),
						__WS_EVENT_MAP_PAIR(TYPING_START),
						__WS_EVENT_MAP_PAIR(GUILD_SCHEDULED_EVENT_CREATE),
						__WS_EVENT_MAP_PAIR(GUILD_SCHEDULED_EVENT_UPDATE),
						__WS_EVENT_MAP_PAIR(GUILD_SCHEDULED_EVENT_DELETE),
						__WS_EVENT_MAP_PAIR(GUILD_SCHEDULED_EVENT_USER_ADD),
						__WS_EVENT_MAP_PAIR(GUILD_SCHEDULED_EVENT_USER_REMOVE),
						__WS_EVENT_MAP_PAIR(AUTO_MODERATION_RULE_CREATE),
						__WS_EVENT_MAP_PAIR(AUTO_MODERATION_RULE_UPDATE),
						__WS_EVENT_MAP_PAIR(AUTO_MODERATION_RULE_DELETE),
						__WS_EVENT_MAP_PAIR(AUTO_MODERATION_ACTION_EXECUTION),
						__WS_EVENT_MAP_PAIR(INTERACTION_CREATE),
					__WS_EVENT_MAP_PAIR(USER_UPDATE),
					};
#undef __WS_EVENT_MAP_PAIR

					std::unordered_map<std::string, Event>::const_iterator it =
						events_map.find(event_name);
					if (it == events_map.end())
					{
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"Unknown gateway event '{}'", event_name);
						break;
					}

					const Event event = it->second;
					if (event == Event::READY)
					{
						if (data.is_object())
						{
							json::const_iterator session_it =
								data.find("session_id");
							if (session_it != data.end() &&
								session_it->is_string())
								m_SessionId = session_it->get<std::string>();
							json::const_iterator resume_it =
								data.find("resume_gateway_url");
							if (resume_it != data.end() &&
								resume_it->is_string())
								_resumeGatewayUrl =
									resume_it->get<std::string>();
						}
						if (m_SessionId.empty())
							Logger::Get()->Log(samplog_LogLevel::WARNING,
								"READY without session_id; resume will not be possible");
						_state = State::Ready;
						_reconnectCount = 0; // session proven: reset backoff
						_deadlineTimer.cancel();
						ReplayPresence();
					}
					else if (event == Event::RESUMED)
					{
						_state = State::Ready;
						_reconnectCount = 0;
						_deadlineTimer.cancel();
						ReplayPresence();
					}
					DispatchEvent(event, data);
				} break;

				case 1: // server requests an immediate heartbeat
					if (_helloReceived)
						SendHeartbeat();
					break;

				case 7: // reconnect requested by Discord: resume
					Logger::Get()->Log(samplog_LogLevel::INFO,
						"websocket gateway requested reconnect; attempting reconnect...");
					TerminateConnection(generation, true, 4000, false, false);
					break;

				case 9: // invalid session
				{
					const bool resumable =
						has_d && d_it->is_boolean() && d_it->get<bool>();
					if (resumable)
					{
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"Discord gateway invalid session (resumable); "
							"reconnecting and resuming");
						TerminateConnection(generation, true, 4000,
							false, false);
					}
					else
					{
						std::uniform_int_distribution<long> dist(1000, 5000);
						const long delay_ms = dist(_rng);
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"Discord gateway invalid session (not resumable); "
							"clearing session and re-identifying in {:.1f} seconds",
							delay_ms / 1000.0);
						TerminateConnection(generation, true, 4000,
							true, false, delay_ms);
					}
				} break;

				case 10: // hello
				{
					if (_helloReceived)
					{
						Logger::Get()->Log(samplog_LogLevel::WARNING,
							"duplicate Discord gateway Hello; ignoring");
						break;
					}
					long long interval_ms = 41250;
					if (has_d && d_it->is_object())
					{
						json::const_iterator hb_it =
							d_it->find("heartbeat_interval");
						if (hb_it != d_it->end() && hb_it->is_number())
							interval_ms = static_cast<long long>(
								hb_it->get<double>());
					}
					// Clamp: 0/negative would busy-loop heartbeats, a huge
					// value would silently disable zombie detection.
					interval_ms = std::max<long long>(1000,
						std::min<long long>(interval_ms, 120000));
					m_HeartbeatInterval =
						std::chrono::milliseconds(interval_ms);
					_helloReceived = true;
					_awaitingAck = false;

					// READY/RESUMED must follow within a sane window.
					_deadlineTimer.expires_after(std::chrono::seconds(60));
					_deadlineTimer.async_wait(
						asio::bind_executor(_strand,
							[this, generation](beast::error_code wait_ec)
					{
						OnDeadline(generation, wait_ec);
					}));

					// First heartbeat after interval * jitter, per protocol.
					std::uniform_real_distribution<double> jitter(0.0, 1.0);
					ScheduleHeartbeat(std::chrono::milliseconds(
						static_cast<long long>(interval_ms * jitter(_rng))));

					// Only now may we authenticate.
					if (CanResume())
					{
						_state = State::Resuming;
						SendResumePayload();
					}
					else
					{
						_state = State::Identifying;
						Identify();
					}
				} break;

				case 11: // heartbeat ACK
					_awaitingAck = false;
					break;

				default:
					Logger::Get()->Log(samplog_LogLevel::WARNING,
						"Unhandled payload opcode '{}'", opcode);
					break;
				}
			}
		}
	}
	catch (json::exception const &e)
	{
		buffer->clear();
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Discord gateway payload JSON error ({} bytes): {}",
			bytes_transferred, e.what());
	}
	catch (std::exception const &e)
	{
		buffer->clear();
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Discord gateway payload handling error: {}", e.what());
	}
	catch (...)
	{
		buffer->clear();
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Discord gateway payload handling unknown error");
	}

	// Always keep reading while this connection is still the live one.
	if (generation == _generation &&
		IsOpenState())
		Read(generation, stream, buffer);
}

void WebSocket::Write(std::string data)
{
	// Own the payload and hand it to the strand; callers may pass a
	// temporary (payload.dump()) from any thread.
	asio::post(_strand, [this, payload = std::move(data)]() mutable
	{
		EnqueueWrite(WriteKind::Normal, std::move(payload));
	});
}

void WebSocket::RefillTokens()
{
	const std::chrono::steady_clock::time_point now =
		std::chrono::steady_clock::now();
	const double elapsed =
		std::chrono::duration<double>(now - _lastTokenRefill).count();
	if (elapsed > 0.0)
	{
		_tokens = std::min(TOKEN_BUCKET_CAPACITY,
			_tokens + elapsed * TOKEN_BUCKET_REFILL_PER_SEC);
		_lastTokenRefill = now;
	}
}

void WebSocket::EnqueueWrite(WriteKind kind, std::string data)
{
	// Strand only.
	if (_stopping.load() || _state == State::Stopped)
		return;
	if (kind != WriteKind::Control && _state != State::Ready)
	{
		Logger::Get()->Log(samplog_LogLevel::DEBUG,
			"dropping gateway payload while not Ready");
		return;
	}
	if (kind == WriteKind::Control &&
		!IsOpenState())
		return;

	// Presence is state, not a stream: only the latest value matters, so
	// replace a still-queued presence instead of queueing another one.
	if (kind == WriteKind::Presence)
	{
		for (std::deque<QueuedWrite>::iterator it = _writeQueue.begin();
			it != _writeQueue.end(); ++it)
		{
			if (it->kind == WriteKind::Presence &&
				it->generation == _generation)
			{
				it->data = std::move(data);
				PumpWrites();
				return;
			}
		}
	}

	if (_writeQueue.size() >= MAX_QUEUED_WRITES &&
		kind != WriteKind::Control)
	{
		// Make room by dropping the oldest presence first, then the
		// oldest normal payload. A fresh presence that cannot be queued
		// is dropped itself; the stored last presence replays on READY.
		bool dropped = false;
		for (std::deque<QueuedWrite>::iterator it = _writeQueue.begin();
			it != _writeQueue.end(); ++it)
		{
			if (it->kind == WriteKind::Presence)
			{
				_writeQueue.erase(it);
				dropped = true;
				break;
			}
		}
		if (!dropped && kind == WriteKind::Presence)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"gateway write queue full; dropping presence update");
			return;
		}
		if (!dropped)
		{
			for (std::deque<QueuedWrite>::iterator it = _writeQueue.begin();
				it != _writeQueue.end(); ++it)
			{
				if (it->kind == WriteKind::Normal)
				{
					_writeQueue.erase(it);
					dropped = true;
					break;
				}
			}
		}
		if (dropped)
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"gateway write queue full ({}); dropped oldest payload",
				MAX_QUEUED_WRITES);
	}

	QueuedWrite entry;
	entry.kind = kind;
	entry.data = std::move(data);
	entry.generation = _generation;
	_writeQueue.push_back(std::move(entry));
	PumpWrites();
}

void WebSocket::PumpWrites()
{
	// Strand only. Exactly one async_write is ever in flight, and its
	// buffer is owned by a shared_ptr captured in the completion handler,
	// so it outlives queue clears and stream replacement.
	if (_writeInProgress || _writeQueue.empty() || !_websocket ||
		!IsOpenState())
		return;

	// Drop entries left over from a dead generation.
	while (!_writeQueue.empty() &&
		_writeQueue.front().generation != _generation)
		_writeQueue.pop_front();
	if (_writeQueue.empty())
		return;

	// Control payloads (identify/resume/heartbeat) go first and do not
	// consume token-bucket tokens: heartbeats must never starve behind
	// presence/member traffic or be dropped by the rate limiter.
	std::deque<QueuedWrite>::iterator chosen = _writeQueue.end();
	for (std::deque<QueuedWrite>::iterator it = _writeQueue.begin();
		it != _writeQueue.end(); ++it)
	{
		if (it->kind == WriteKind::Control &&
			it->generation == _generation)
		{
			chosen = it;
			break;
		}
	}
	if (chosen == _writeQueue.end())
	{
		RefillTokens();
		if (_tokens < 1.0)
		{
			// Wait for the next token instead of bursting past Discord's
			// 120 events / 60 seconds gateway limit (close code 4008).
			if (!_writeTimerArmed)
			{
				_writeTimerArmed = true;
				const std::uint64_t generation = _generation;
				long wait_ms = static_cast<long>(std::ceil(
					(1.0 - _tokens) / TOKEN_BUCKET_REFILL_PER_SEC * 1000.0));
				wait_ms = std::max<long>(50, std::min<long>(wait_ms, 1000));
				_writeTimer.expires_after(
					std::chrono::milliseconds(wait_ms));
				_writeTimer.async_wait(asio::bind_executor(_strand,
					[this, generation](beast::error_code ec)
				{
					if (generation != _generation)
						return;
					_writeTimerArmed = false;
					if (!ec)
						PumpWrites();
				}));
			}
			return;
		}
		_tokens -= 1.0;
		chosen = _writeQueue.begin();
	}

	QueuedWrite entry = std::move(*chosen);
	_writeQueue.erase(chosen);

	std::shared_ptr<std::string> buffer =
		std::make_shared<std::string>(std::move(entry.data));
	std::shared_ptr<WebSocketStream_t> stream = _websocket;
	const std::uint64_t generation = _generation;
	_currentWriteBuffer = buffer;
	_writeGeneration = generation;
	_writeInProgress = true;
	try
	{
		stream->async_write(asio::buffer(*buffer),
			asio::bind_executor(_strand,
				[this, generation, stream, buffer](beast::error_code ec,
					std::size_t bytes_transferred)
		{
			OnWrite(generation, ec, bytes_transferred);
		}));
	}
	catch (std::exception const &e)
	{
		_writeInProgress = false;
		_currentWriteBuffer.reset();
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"Can't start Discord gateway write: {}", e.what());
		TerminateConnection(generation, true, 0, false, false);
	}
}

void WebSocket::OnWrite(std::uint64_t generation, beast::error_code ec,
	std::size_t bytes_transferred)
{
	boost::ignore_unused(bytes_transferred);
	if (generation != _generation || generation != _writeGeneration)
		return; // completion of a dead connection's write: touch nothing

	_writeInProgress = false;
	_currentWriteBuffer.reset();

	if (ec)
	{
		if (ec != asio::error::operation_aborted)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Can't write to Discord websocket gateway: {} ({})",
				ec.message(), ec.value());
			TerminateConnection(generation, true, 0, false, false);
		}
		return;
	}
	PumpWrites();
}

void WebSocket::Identify()
{
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::Identify");

	const char *os_name =
#ifdef WIN32
		"Windows";
#else
		"Linux";
#endif

	json identify_payload = {
		{ "op", 2 },
		{ "d",{
			{ "token", _apiToken },
			{ "compress", false },
			{ "intents", _intents },
			{ "large_threshold", LARGE_THRESHOLD_NUMBER },
			{ "properties",{
				{ "$os", os_name },
				{ "$browser", "samp-discord-api" },
				{ "$device", "samp-discord-api" },
				{ "$referrer", "" },
				{ "$referring_domain", "" }
			} }
		} }
	};

	EnqueueWrite(WriteKind::Control, identify_payload.dump());
}

void WebSocket::SendResumePayload()
{
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "WebSocket::SendResumePayload");

	if (!CanResume())
	{
		// Never send a resume with an empty session id / no sequence.
		_state = State::Identifying;
		Identify();
		return;
	}

	json resume_payload = {
		{ "op", 6 },
		{ "d",{
			{ "token", _apiToken },
			{ "session_id", m_SessionId },
			{ "seq", _sequenceNumber }
		} }
	};

	EnqueueWrite(WriteKind::Control, resume_payload.dump());
}

void WebSocket::RequestGuildMembers(std::string guild_id)
{
	json payload = {
		{ "op", 8 },
		{ "d",{
			{ "guild_id", guild_id },
			{ "query", "" },
			{ "limit", 0 }
		} }
	};

	std::string data = payload.dump();
	asio::post(_strand, [this, data = std::move(data)]() mutable
	{
		EnqueueWrite(WriteKind::Normal, std::move(data));
	});
}

void WebSocket::UpdateStatus(std::string const &status,
	std::string const &activity_name)
{
	json payload = {
		{ "op", 3 },
		{ "d", {
			{ "since", nullptr },
			{ "activities", json::array() },
			{ "status", status },
			{ "afk", false },
		} }
	};

	if (!activity_name.empty())
	{
		payload.at("d").at("activities") = json::array({
			{
				{ "name", activity_name },
				{ "type", 0 }
			}
		});
	}

	std::string data = payload.dump();
	asio::post(_strand, [this, data = std::move(data)]() mutable
	{
		// Remember it even while disconnected; ReplayPresence() sends it
		// after the next READY/RESUMED.
		_lastPresencePayload = data;
		EnqueueWrite(WriteKind::Presence, std::move(data));
	});
}

void WebSocket::ReplayPresence()
{
	if (!_lastPresencePayload.empty())
		EnqueueWrite(WriteKind::Presence, _lastPresencePayload);
}

void WebSocket::SendHeartbeat()
{
	if (!_helloReceived ||
		!IsOpenState())
		return;

	json heartbeat_payload;
	heartbeat_payload["op"] = 1;
	if (_hasSequence)
		heartbeat_payload["d"] = _sequenceNumber;
	else
		heartbeat_payload["d"] = nullptr;

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "sending heartbeat");
	EnqueueWrite(WriteKind::Control, heartbeat_payload.dump());
	_awaitingAck = true;
}

void WebSocket::ScheduleHeartbeat(std::chrono::milliseconds delay)
{
	const std::uint64_t generation = _generation;
	m_HeartbeatTimer.expires_after(delay);
	m_HeartbeatTimer.async_wait(asio::bind_executor(_strand,
		[this, generation](beast::error_code ec)
	{
		DoHeartbeat(generation, ec);
	}));
}

void WebSocket::DoHeartbeat(std::uint64_t generation, beast::error_code ec)
{
	if (generation != _generation)
		return;
	if (ec)
	{
		if (ec != asio::error::operation_aborted)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"Heartbeat timer error: {} ({})", ec.message(), ec.value());
		return;
	}
	if (_state != State::Identifying && _state != State::Resuming &&
		_state != State::Ready)
		return;

	if (_awaitingAck)
	{
		// Previous heartbeat was never ACKed: the connection is a zombie
		// (half-open). Close with 4000 so the session stays resumable.
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"Discord gateway heartbeat ACK missing; connection is a "
			"zombie, reconnecting and resuming");
		TerminateConnection(generation, true, 4000, false, false);
		return;
	}

	SendHeartbeat();
	ScheduleHeartbeat(m_HeartbeatInterval);
}
