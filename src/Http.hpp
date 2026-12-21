#pragma once

#include <string>
#include <functional>
#include <memory>
#include <unordered_map>
#include <thread>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/asio/strand.hpp>
#include <boost/lockfree/queue.hpp>

#ifdef DELETE
#undef DELETE
#endif


namespace asio = boost::asio;
namespace beast = boost::beast;


class Http
{
public:
	struct Response
	{
		unsigned int status;
		std::string reason;
		std::string body;
		std::string additional_data;
	};
	using ResponseCb_t = std::function<void(Response)>;

	// Per-request extras for Request()/RequestMultipart(). audit_reason is
	// sent as X-Audit-Log-Reason, URL-encoded by Http (pass it raw).
	// headers are additional request headers; names/values are validated
	// (no CRLF or other controls) and may not override Authorization,
	// Host, Content-Type, Content-Length, User-Agent (nor Connection,
	// Transfer-Encoding, or X-Audit-Log-Reason itself).
	struct RequestOptions
	{
		std::string audit_reason;
		std::vector<std::pair<std::string, std::string>> headers;
		// Webhook-token routes (/webhooks/{id}/{token}/...) must not
		// carry the bot Authorization header: Discord rejects bot
		// auth there, and the token in the path is the credential.
		// Additive, default false = bot auth as before. (Explicit
		// constructor instead of a default member initializer:
		// C++14 rejects an NSDMI here because RequestOptions()
		// is used as a default argument inside class Http.)
		bool skip_auth;
		// OAuth2 user access token (wave C3): when non-empty the
		// request carries "Authorization: Bearer <token>" INSTEAD
		// of the bot token (skip_auth is then irrelevant). The
		// token is a credential: Http never logs it (only the
		// templated RouteKey is logged, as before), validates its
		// charset/length in SendRequest, and a 401 on a Bearer
		// request does not trip the bot-token circuit breaker.
		// Empty (default) = bot auth / skip_auth as before.
		std::string bearer_token;
		RequestOptions() : skip_auth(false) { }
	};

	// One multipart/form-data part. name is used as-is (callers pick e.g.
	// "files[0]"); an empty filename makes it a plain form field, an empty
	// content_type defaults to application/octet-stream for file parts
	// (and is omitted for plain fields). data is binary-safe.
	struct MultipartPart
	{
		std::string name;
		std::string filename;
		std::string content_type;
		std::string data;
	};

private:
	using Streambuf_t = beast::flat_buffer;
	using Response_t = beast::http::response<beast::http::dynamic_body>;
	using Request_t = beast::http::request<beast::http::string_body>;
	using SharedRequest_t = std::shared_ptr<Request_t>;
	using ResponseCallback_t = std::function<void(Streambuf_t&, Response_t&)>;
	using TimePoint_t = std::chrono::steady_clock::time_point;

	struct QueueEntry
	{
		QueueEntry(SharedRequest_t req, ResponseCallback_t &&cb,
			std::string route_key, std::string major_key,
			bool bot_auth = true, bool bearer_auth = false) :
			Request(req),
			Callback(std::move(cb)),
			RouteKey(std::move(route_key)),
			MajorKey(std::move(major_key)),
			BotAuth(bot_auth),
			BearerAuth(bearer_auth),
			ReadyAt(std::chrono::steady_clock::now())
		{ }
		SharedRequest_t Request;
		ResponseCallback_t Callback;
		// "METHOD /route/{template}" and the major-parameter values
		// (channel/guild/webhook ids) that, together with the bucket hash
		// reported by Discord, identify the effective rate-limit bucket.
		std::string RouteKey;
		std::string MajorKey;
		// Auth kind, for the 401 circuit breaker (bot token only)
		// and rate-limit bucket separation (Bearer buckets are
		// per-user at Discord and must not share the bot's).
		bool BotAuth;
		bool BearerAuth;
		// Earliest time this entry may be (re)sent (429 / 5xx backoff).
		TimePoint_t ReadyAt;
		unsigned int Attempts429 = 0;
		unsigned int Attempts5xx = 0;
		unsigned int AttemptsNet = 0;
	};

public:
	Http(std::string token);
	~Http();

private:
	asio::io_context m_IoService;
	asio::ssl::context m_SslContext;
	using SslStream_t = beast::ssl_stream<beast::tcp_stream>;
	std::unique_ptr<SslStream_t> m_SslStream;
	// Only touched by the network thread (except in the destructor, after
	// the thread has been joined).
	bool m_Connected = false;
	// Native socket of the live connection, so the destructor can shutdown()
	// it to wake a blocked read/write. -1 when there is no connection.
	std::atomic<std::intptr_t> m_NativeSocket{ -1 };

	std::string m_Token;

	boost::lockfree::queue<
		QueueEntry*,
		boost::lockfree::fixed_sized<true>,
		boost::lockfree::capacity<8192>
	> m_Queue;
	std::atomic<bool> m_NetworkThreadRunning{ false };
	// Wakeup for the network thread (replaces the old 50 ms polling).
	// Producers bump m_WakeGeneration after a successful push and notify;
	// the consumer waits on a generation change, shutdown, or the next
	// rate-limit/backoff deadline, whichever comes first.
	std::mutex m_WakeMutex;
	std::condition_variable m_WakeCv;
	std::atomic<std::uint64_t> m_WakeGeneration{ 0 };
	std::atomic<std::uint64_t> m_QueueFullCount{ 0 };
	// RouteKey -> bucket hash as last reported by Discord. Only touched by
	// the network thread. Bounded (cleared when it grows past the cap).
	std::unordered_map<std::string, std::string> m_BucketHashes;
	// Declared last and started from the constructor body, after every
	// other member (SSL context included) is fully initialised.
	std::thread m_NetworkThread;

private: // functions
	void NetworkThreadFunc();
	void WakeNetworkThread();
	// Sleep that returns early on shutdown. Returns m_NetworkThreadRunning.
	bool WaitInterruptible(std::chrono::milliseconds duration);

	bool Connect();
	void Disconnect(bool graceful = false);
	// Connect (with backoff) until connected or shutting down.
	// Returns false only when shutting down.
	bool EnsureConnected();

	// content_type empty = application/json when content is non-empty,
	// no Content-Type header otherwise. options must already be validated
	// (SendRequest does); PrepareRequest only encodes/inserts them.
	SharedRequest_t PrepareRequest(beast::http::verb const method,
		std::string const &url, std::string const &content, bool use_api = true,
		RequestOptions const &options = RequestOptions(),
		std::string const &content_type = "");
	// Single send path for every public API. max_content_bytes 0 = the
	// default JSON cap (2 MiB); multipart passes its 25 MiB total cap.
	void SendRequest(beast::http::verb const method, std::string const &url,
		std::string const &content, ResponseCallback_t &&callback, bool use_api = true,
		RequestOptions const &options = RequestOptions(),
		std::string const &content_type = "",
		std::size_t max_content_bytes = 0);
	ResponseCallback_t CreateResponseCallback(ResponseCb_t &&callback);
	// Answer a locally rejected request exactly once with status 0
	// (method_label is only for the log line and is sanitised there).
	void RejectRequest(std::string const &method_label,
		ResponseCb_t &&callback, const char *reason);

public: // functions
	void Get(std::string const &url, ResponseCb_t &&callback, bool use_api = true);
	void Post(std::string const &url, std::string const &content,
		ResponseCb_t &&callback = nullptr);
	void Delete(std::string const &url);
	void Put(std::string const &url, std::string const& content = "");
	void Patch(std::string const &url, std::string const &content);
	// Additive overloads: same requests, but the caller learns the result
	// (status 0 = never sent / ambiguous network failure).
	void Delete(std::string const &url, ResponseCb_t &&callback);
	void Put(std::string const &url, std::string const &content,
		ResponseCb_t &&callback);
	void Patch(std::string const &url, std::string const &content,
		ResponseCb_t &&callback);

	// Generic JSON request. method must be exactly one of
	// GET/POST/PUT/PATCH/DELETE and path must start with '/' and contain
	// no space/CRLF/control characters; body is capped at 2 MiB. Any
	// local rejection (bad method/path/headers, oversize) answers cb
	// exactly once with status 0 and sends nothing. cb may be nullptr
	// (result is then only logged). Same retry/429/bucket rules as the
	// verb helpers above: non-idempotent methods are never resent after
	// the request was written.
	void Request(std::string method, std::string path, std::string body,
		ResponseCb_t cb, RequestOptions options = {});
	// Multipart variant: payload_json (if non-empty, capped at 2 MiB)
	// becomes the payload_json part, then parts in order. The assembled
	// body is capped at 25 MiB total. Same validation/rejection and
	// retry rules as Request().
	void RequestMultipart(std::string method, std::string path,
		std::string payload_json, std::vector<MultipartPart> parts,
		ResponseCb_t cb, RequestOptions options = {});
};
