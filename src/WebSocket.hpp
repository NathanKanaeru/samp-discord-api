#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <json.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

using json = nlohmann::json;
namespace asio = boost::asio;
namespace beast = boost::beast;

// Discord gateway client.
//
// Threading model: every piece of mutable connection state (stream, timers,
// write queue, session/sequence, heartbeat bookkeeping) is touched only on
// _strand, which runs on the single network thread. Public entry points that
// may be called from the Pawn/main thread (RegisterEvent, RequestGuildMembers,
// UpdateStatus) copy their arguments and asio::post them onto the strand, so
// no caller ever touches the Beast stream directly.
//
// Connection lifecycle is an explicit state machine plus a generation
// counter: every handler captures the generation it belongs to and silently
// drops out if a newer connection has superseded it, so a late handler from a
// dead connection can never disturb the current one.
class WebSocket
{
	friend class Network;
public:
	enum class Event
	{
		READY,
		RESUMED,
		CHANNEL_CREATE,
		CHANNEL_UPDATE,
		CHANNEL_DELETE,
		CHANNEL_PINS_UPDATE,
		GUILD_CREATE,
		GUILD_UPDATE,
		GUILD_DELETE,
		GUILD_BAN_ADD,
		GUILD_BAN_REMOVE,
		GUILD_EMOJIS_UPDATE,
		GUILD_INTEGRATIONS_UPDATE,
		GUILD_MEMBER_ADD,
		GUILD_MEMBER_REMOVE,
		GUILD_MEMBER_UPDATE,
		GUILD_MEMBERS_CHUNK,
		GUILD_ROLE_CREATE,
		GUILD_ROLE_UPDATE,
		GUILD_ROLE_DELETE,
		MESSAGE_CREATE,
		MESSAGE_UPDATE,
		MESSAGE_DELETE,
		MESSAGE_DELETE_BULK,
		MESSAGE_REACTION_ADD,
		MESSAGE_REACTION_REMOVE,
		MESSAGE_REACTION_REMOVE_ALL,
		MESSAGE_REACTION_REMOVE_EMOJI,
		PRESENCE_UPDATE,
		TYPING_START,
		USER_UPDATE,
		VOICE_STATE_UPDATE,
		VOICE_SERVER_UPDATE,
		WEBHOOKS_UPDATE,
		PRESENCES_REPLACE,
		INVITE_CREATE,
		INVITE_DELETE,
		INTERACTION_CREATE,
		THREAD_CREATE,
		THREAD_UPDATE,
		THREAD_DELETE,
		THREAD_LIST_SYNC,
		THREAD_MEMBER_UPDATE,
		THREAD_MEMBERS_UPDATE,
		STAGE_INSTANCE_CREATE,
		STAGE_INSTANCE_UPDATE,
		STAGE_INSTANCE_REMOVE,
		STAGE_INSTANCE_DELETE,
		GUILD_AUDIT_LOG_ENTRY_CREATE,
		GUILD_STICKERS_UPDATE,
		INTEGRATION_CREATE,
		INTEGRATION_UPDATE,
		INTEGRATION_DELETE,
		MESSAGE_CONTENT,
		GUILD_SCHEDULED_EVENT_CREATE,
		GUILD_SCHEDULED_EVENT_UPDATE,
		GUILD_SCHEDULED_EVENT_DELETE,
		GUILD_SCHEDULED_EVENT_USER_ADD,
		GUILD_SCHEDULED_EVENT_USER_REMOVE,
		AUTO_MODERATION_RULE_CREATE,
		AUTO_MODERATION_RULE_UPDATE,
		AUTO_MODERATION_RULE_DELETE,
		AUTO_MODERATION_ACTION_EXECUTION,
		// Fase-2 foundation: remaining current Discord dispatch events
		// (docs/API-COVERAGE.md, tabel gateway dispatch). Appended so
		// existing enumerator values do not shift. Names are exactly
		// Discord's "t" strings; events_map in WebSocket.cpp mirrors
		// this list. No typed handler is implied by presence here --
		// handlers/forwards land per domain in later waves, and until
		// then these are reachable through the raw gateway hook.
		RATE_LIMITED,
		APPLICATION_COMMAND_PERMISSIONS_UPDATE,
		CHANNEL_INFO,
		ENTITLEMENT_CREATE,
		ENTITLEMENT_UPDATE,
		ENTITLEMENT_DELETE,
		GUILD_SOUNDBOARD_SOUND_CREATE,
		GUILD_SOUNDBOARD_SOUND_UPDATE,
		GUILD_SOUNDBOARD_SOUND_DELETE,
		GUILD_SOUNDBOARD_SOUNDS_UPDATE,
		SOUNDBOARD_SOUNDS,
		MESSAGE_POLL_VOTE_ADD,
		MESSAGE_POLL_VOTE_REMOVE,
		SUBSCRIPTION_CREATE,
		SUBSCRIPTION_UPDATE,
		SUBSCRIPTION_DELETE,
		VOICE_CHANNEL_EFFECT_SEND,
		VOICE_CHANNEL_STATUS_UPDATE,
		VOICE_CHANNEL_START_TIME_UPDATE,
	};
	using EventCallback_t = std::function<void(json const &)>;
	// Raw gateway hook: (dispatch event name "t", payload "d").
	// Invoked on the network thread for EVERY dispatch when set,
	// including events with no typed handler and names unknown to
	// events_map. The callback must not block; main.cpp's
	// implementation dumps + caps the JSON and queues the Pawn
	// forward on PawnDispatcher. Empty (default) = zero overhead:
	// no dump, no copy, one std::function truthiness check.
	using RawGatewayEventCallback_t =
		std::function<void(std::string const &, json const &)>;

private:
	WebSocket();

public:
	~WebSocket();

private: // types
	enum class State
	{
		Disconnected,
		Connecting,		// resolve / TCP / TLS / WS handshake in flight
		AwaitingHello,	// WS open, waiting for opcode 10
		Identifying,	// identify sent, waiting for READY
		Resuming,		// resume sent, waiting for RESUMED
		Ready,
		WaitingReconnect,
		Stopped
	};

	// Control payloads (identify/resume/heartbeat) jump the queue and are
	// exempt from the gateway token bucket: a heartbeat must never be
	// delayed behind, or dropped because of, presence/member spam.
	enum class WriteKind
	{
		Control,
		Normal,
		Presence
	};

	struct QueuedWrite
	{
		WriteKind kind;
		std::string data;
		std::uint64_t generation;
	};

private: // variables
	const int LARGE_THRESHOLD_NUMBER = 100;
	static const std::size_t MAX_QUEUED_WRITES = 256;
	static const std::size_t MAX_READ_MESSAGE_BYTES = 16 * 1024 * 1024;
	// Discord gateway send limit: 120 events per 60 seconds per connection.
	static const double TOKEN_BUCKET_CAPACITY;		// 120
	static const double TOKEN_BUCKET_REFILL_PER_SEC;	// 2

	asio::io_context _ioContext;
	asio::strand<asio::io_context::executor_type> _strand;
	std::unique_ptr<std::thread> _netThread;
	asio::ip::tcp::resolver _resolver;
	asio::ssl::context _sslContext;
	using SslStream_t = beast::ssl_stream<beast::tcp_stream>;
	using WebSocketStream_t = beast::websocket::stream<SslStream_t>;
	// shared_ptr so in-flight handlers can keep their own stream (and its
	// close reason) alive after the member has moved on to a new connection.
	std::shared_ptr<WebSocketStream_t> _websocket;
	// Per-connection read buffer, likewise captured by the read handler so a
	// stale read can never write into the new connection's buffer.
	std::shared_ptr<beast::multi_buffer> _readBuffer;

	State _state = State::Disconnected;
	std::uint64_t _generation = 0;
	bool _initialized = false;
	std::atomic<bool> _stopping;
	bool _fatalStop = false;	// close code 4004/4010-4014: never reconnect

	asio::steady_timer _reconnectTimer;
	unsigned int _reconnectCount = 0;
	asio::steady_timer _deadlineTimer;	// Hello / READY deadline
	asio::steady_timer _writeTimer;		// token bucket refill wakeup
	bool _writeTimerArmed = false;

	std::string _apiToken;
	std::string _gatewayUrl;
	std::string _resumeGatewayUrl;
	std::string _currentHost;
	std::string _currentPort;
	std::string _currentPath;
	int _intents = 0;
	// Shard for identify, from discord_shard_id /
	// discord_shard_count in server.cfg (read once in
	// Initialize). One process serves exactly one shard; a
	// sharded bot runs one server process per shard id, each
	// with the same total count. Defaults [0, 1] = unsharded.
	// Atomic because DCC_GetShardInfo reads them from the
	// main thread while Initialize may not have run yet.
	std::atomic<int> _shardId{ 0 };
	std::atomic<int> _shardCount{ 1 };
	// zlib-stream transport compression, opt-in via
	// server.cfg discord_gateway_compress 1. When on, the
	// gateway URL gains &compress=zlib-stream and binary
	// frames are inflated with ONE shared-context z_stream
	// per connection (opaque pointer; zlib.h stays in the
	// .cpp). Reset on every new connection attempt.
	bool _compress = false;
	std::string _zlibBuffer;
	void *_inflateState = nullptr;

	// Sequence starts out absent (heartbeat "d": null), not 0.
	std::uint64_t _sequenceNumber = 0;
	bool _hasSequence = false;
	std::string m_SessionId;

	asio::steady_timer m_HeartbeatTimer;
	std::chrono::milliseconds m_HeartbeatInterval;
	bool _helloReceived = false;
	bool _awaitingAck = false;

	std::deque<QueuedWrite> _writeQueue;
	bool _writeInProgress = false;
	std::uint64_t _writeGeneration = 0;
	std::shared_ptr<std::string> _currentWriteBuffer;
	double _tokens;
	std::chrono::steady_clock::time_point _lastTokenRefill;

	// Last presence payload, replayed after READY/RESUMED so a status set
	// before connect (or during an outage) is not lost.
	std::string _lastPresencePayload;

	std::multimap<Event, EventCallback_t> m_EventMap;
	// Strand-owned, like m_EventMap: SetRawGatewayEventCallback()
	// posts the assignment, OnRead() reads it on the strand.
	RawGatewayEventCallback_t _rawGatewayCallback;
	std::mt19937 _rng;

private: // functions
	void Initialize(std::string token, std::string gateway_url, int intents);

	// All of the following run on _strand only (names say so where the
	// distinction matters).
	void StartConnect();
	void OnResolve(std::uint64_t generation, beast::error_code ec,
		asio::ip::tcp::resolver::results_type results);
	void OnConnect(std::uint64_t generation,
		std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec,
		asio::ip::tcp::resolver::results_type::endpoint_type ep);
	void OnSslHandshake(std::uint64_t generation,
		std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec);
	void OnHandshake(std::uint64_t generation,
		std::shared_ptr<WebSocketStream_t> stream, beast::error_code ec);

	void Disconnect(bool reconnect = false);
	// Single, idempotent exit point for a connection generation. Schedules
	// the reconnect (with full-jitter backoff) itself; late handlers of the
	// same generation find the state already terminal and do nothing.
	// delay_override_ms >= 0 replaces the backoff delay (opcode 9).
	void TerminateConnection(std::uint64_t generation, bool reconnect,
		std::uint16_t close_code, bool clear_session, bool fatal,
		long delay_override_ms = -1);
	void TerminateForCloseCode(std::uint64_t generation, std::uint16_t code);
	void ScheduleReconnect(long delay_override_ms);
	void OnReconnect(std::uint64_t generation, beast::error_code ec);
	void OnDeadline(std::uint64_t generation, beast::error_code ec);
	void ShutdownOnStrand();
	void ClearSession();

	bool CanResume() const
	{
		return !m_SessionId.empty() && _hasSequence;
	}
	// States with an open stream expecting gateway payloads.
	bool IsOpenState() const
	{
		return _state == State::AwaitingHello ||
			_state == State::Identifying ||
			_state == State::Resuming ||
			_state == State::Ready;
	}

	void Read(std::uint64_t generation,
		std::shared_ptr<WebSocketStream_t> stream,
		std::shared_ptr<beast::multi_buffer> buffer);
	void OnRead(std::uint64_t generation,
		std::shared_ptr<WebSocketStream_t> stream,
		std::shared_ptr<beast::multi_buffer> buffer,
		beast::error_code ec, std::size_t bytes_transferred);
	void DispatchEvent(Event event, json const &data);
	// Strand only. Fires the raw hook if one is set; a throwing
	// hook costs one event, never the read loop.
	void EmitRawGatewayEvent(std::string const &event_name, json const &data);

	// Copies the payload and posts it to the strand. Safe from any thread.
	void Write(std::string data);
	// Strand only. Owns the payload in the queue; one async_write at a time.
	void EnqueueWrite(WriteKind kind, std::string data);
	void PumpWrites();
	void OnWrite(std::uint64_t generation, beast::error_code ec,
		std::size_t bytes_transferred);
	void RefillTokens();

	// Validates size and queues a Normal (token-bucket) gateway
	// payload. Safe from any thread. False = rejected locally.
	bool QueueNormalPayload(const char *what, json const &payload);

	void Identify();
	void SendResumePayload();
	void SendHeartbeat();
	void ScheduleHeartbeat(std::chrono::milliseconds delay);
	void DoHeartbeat(std::uint64_t generation, beast::error_code ec);
	void ReplayPresence();

public: // functions
	void RegisterEvent(Event event, EventCallback_t &&callback)
	{
		// Registration normally happens before the network thread starts;
		// posting keeps the map strand-owned either way and preserves order
		// relative to the connect posted by Initialize().
		asio::post(_strand,
			[this, event, cb = std::move(callback)]() mutable
		{
			if (!_stopping.load())
				m_EventMap.emplace(event, std::move(cb));
		});
	}
	void RequestGuildMembers(std::string guild_id);
	// Op 8 Request Guild Members, full form. guild_id must be a
	// snowflake. With user_ids non-empty (at most 100 snowflakes)
	// exactly those members are requested and query/limit are
	// omitted; otherwise query ("" = everyone) + limit
	// (0 = all matching) are sent. presences asks Discord to
	// include presence objects in the chunks (needs the
	// GUILD_PRESENCES intent); nonce (max 32 bytes) is echoed
	// back in GUILD_MEMBERS_CHUNK for correlation. Answers
	// arrive as GUILD_MEMBERS_CHUNK dispatches, or RATE_LIMITED
	// (opcode 8, meta.guild_id) when throttled -- Discord
	// rate-limits op 8 hard, so callers must not spam it.
	// Returns false on local validation failure (nothing sent).
	bool RequestGuildMembersEx(std::string guild_id,
		std::string query, int limit, bool presences,
		std::string nonce, std::vector<std::string> user_ids);
	void UpdateStatus(std::string const &status, std::string const &activity_name);
	// Op 3 Update Presence with a caller-built "activities"
	// array (Bot builds it from DCC_SetBotActivityEx fields).
	// Same store-and-replay-after-READY/RESUMED behaviour as
	// UpdateStatus; the two share the stored payload, so the
	// last call of either kind wins.
	void UpdatePresence(std::string const &status, json const &activities);
	// Op 3 with a complete caller-built presence object
	// ({since, activities, status, afk}; Bot normalizes and
	// validates it for DCC_SetBotPresenceJson / Full / Ex).
	// Same store-and-replay behaviour: the wrapped payload
	// is kept in _lastPresencePayload, replayed after
	// READY/RESUMED, and its "d" becomes the identify
	// presence on reconnect.
	void UpdatePresenceFull(json const &presence);
	// Shard this process identifies as (wave D2 getter for
	// DCC_GetShardInfo). [0, 1] until Initialize reads
	// discord_shard_id/discord_shard_count, and [0, 1] when
	// they are absent or invalid (see Initialize).
	void GetShardInfo(int &shard_id, int &shard_count) const
	{
		shard_id = _shardId.load();
		shard_count = _shardCount.load();
	}

	// Installs (or, with an empty callback, clears) the raw gateway
	// hook. Safe from any thread: the assignment is posted to the
	// strand, so it is ordered against dispatches and against the
	// connect posted by Initialize(). Clearing is likewise async --
	// a dispatch already in flight on the strand may still fire the
	// old hook once; consumers must tolerate that during teardown
	// (main.cpp's hook drops work once PawnDispatcher is gone).
	// Ordering guarantee: for a known event the typed handlers run
	// first (caches updated, typed Pawn forwards queued), then the
	// raw hook fires, so DCC_OnRawGatewayEvent is queued after the
	// typed forward for the same dispatch.
	void SetRawGatewayEventCallback(RawGatewayEventCallback_t callback);

	// Gateway send opcodes (fase-2 foundation; Pawn natives land in
	// a later wave). All three validate their arguments, then queue
	// through the same token-bucket write queue as op 8
	// (WriteKind::Normal: dropped with a log line if the gateway is
	// not Ready when the strand picks them up). Return value only
	// reports local validation/queueing, never Discord's answer --
	// answers arrive as dispatches (VOICE_STATE_UPDATE +
	// VOICE_SERVER_UPDATE, SOUNDBOARD_SOUNDS, CHANNEL_INFO), or as
	// RATE_LIMITED when Discord throttles the opcode.

	// Op 4 Update Voice State: join/move (channel_id = voice/stage
	// channel snowflake) or leave (channel_id empty -> null).
	// guild_id must be a valid snowflake; a non-empty channel_id
	// must be one too. Note Discord rate-limits voice state updates
	// far below the generic gateway bucket; callers must not spam.
	bool UpdateVoiceState(std::string guild_id, std::string channel_id,
		bool self_mute, bool self_deaf);

	// Op 31 Request Soundboard Sounds for 1..N guilds. Every id
	// must be a valid snowflake and the serialized payload must fit
	// Discord's 4096-byte gateway send limit, so very large guild
	// lists must be chunked by the caller.
	bool RequestSoundboardSounds(std::vector<std::string> guild_ids);

	// Op 43 Request Channel Info. fields entries must be "status"
	// and/or "voice_start_time" (duplicates are collapsed); an
	// empty fields list requests both. Unknown field names reject
	// the whole request instead of sending a payload Discord would
	// close the connection over (4002 decode error).
	bool RequestChannelInfo(std::string guild_id,
		std::vector<std::string> fields = std::vector<std::string>());
};
