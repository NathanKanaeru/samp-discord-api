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
			std::string route_key, std::string major_key) :
			Request(req),
			Callback(std::move(cb)),
			RouteKey(std::move(route_key)),
			MajorKey(std::move(major_key)),
			ReadyAt(std::chrono::steady_clock::now())
		{ }
		SharedRequest_t Request;
		ResponseCallback_t Callback;
		// "METHOD /route/{template}" and the major-parameter values
		// (channel/guild/webhook ids) that, together with the bucket hash
		// reported by Discord, identify the effective rate-limit bucket.
		std::string RouteKey;
		std::string MajorKey;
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

	SharedRequest_t PrepareRequest(beast::http::verb const method,
		std::string const &url, std::string const &content, bool use_api = true);
	void SendRequest(beast::http::verb const method, std::string const &url,
		std::string const &content, ResponseCallback_t &&callback, bool use_api = true);
	ResponseCallback_t CreateResponseCallback(ResponseCb_t &&callback);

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
};
