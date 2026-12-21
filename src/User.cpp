#include "User.hpp"
#include "Network.hpp"
#include "Guild.hpp"
#include "Channel.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <iterator>
#include <limits>


// Threading model (audit-threading #2): the user cache (m_Users, the
// snowflake index and the LRU list) is only ever touched on the main
// SA-MP/open.mp thread. Gateway handlers run on the WebSocket thread,
// so they validate/extract what they need and Dispatch() the actual
// cache mutation + Pawn forward to the main thread. AddUser/FindUser*
// must therefore only be called from the main thread (natives, Pawn
// callbacks and dispatched lambdas); the remaining cross-thread callers
// in Guild/Channel/Message construction belong to those slices.
namespace
{
	// Log a payload without building the dump when the level is off,
	// and never dump it whole (audit-threading #16).
	void LogInvalidUserJson(const char *what, json const &data)
	{
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected {} in \"{}\"", what,
				utils::DumpJsonForLog(data));
		}
	}
}

User::User(UserId_t pawn_id, json const &data) :
	m_PawnId(pawn_id)
{
	if (!utils::TryGetJsonString(data, "id", m_Id)
		|| !utils::IsValidSnowflake(m_Id))
	{
		m_Id.clear();
		LogInvalidUserJson("\"id\"", data);
		return;
	}

	Update(data);
}

void User::Update(json const &data, bool in_dispatch)
{
	std::string username;
	if (!utils::TryGetJsonString(data, "username", username))
	{
		// Partial user objects (id only) must not clobber a previously
		// valid user or mark it invalid; only a fresh object that never
		// had a username stays invalid.
		if (m_Username.empty())
		{
			_valid = false;
			LogInvalidUserJson("\"username\"", data);
		}
		return;
	}
	m_Username = username;

	// API v10: discriminator is "0" for migrated accounts and may be
	// absent in partial payloads; keep the previous value then.
	std::string discriminator;
	if (utils::TryGetJsonString(data, "discriminator", discriminator))
		m_Discriminator = discriminator;
	else if (m_Discriminator.empty())
		m_Discriminator = "0";

	bool flag = false;
	if (utils::TryGetJsonBool(data, "bot", flag))
		m_IsBot = flag;
	if (utils::TryGetJsonBool(data, "verified", flag))
		m_IsVerified = flag;

	// Optional fields (phase 2): missing keeps the previous value,
	// an explicit JSON null clears the nullable string fields.
	auto update_nullable_string = [&data](const char *key,
		std::string &dest)
	{
		if (json const *value = utils::FindJsonValue(data, key))
		{
			if (value->is_string())
				dest = value->get<std::string>();
			else if (value->is_null())
				dest.clear();
		}
	};
	update_nullable_string("global_name", m_GlobalName);
	update_nullable_string("avatar", m_Avatar);
	update_nullable_string("banner", m_Banner);
	update_nullable_string("banner_color", m_BannerColor);
	std::string locale;
	if (utils::TryGetJsonString(data, "locale", locale))
		m_Locale = locale;
	if (json const *accent = utils::FindJsonValue(data, "accent_color"))
	{
		if (accent->is_number_integer())
			m_AccentColor = static_cast<int>(
				accent->get<std::int64_t>());
		else if (accent->is_null())
			m_AccentColor = -1;
	}
	std::uint64_t flags = m_Flags;
	if (utils::TryGetJsonUInt(data, "flags", flags, flags))
		m_Flags = flags;
	std::uint64_t public_flags = m_PublicFlags;
	if (utils::TryGetJsonUInt(data, "public_flags", public_flags,
			public_flags))
		m_PublicFlags = public_flags;
	std::int64_t premium_type = m_PremiumType;
	if (utils::TryGetJsonInt(data, "premium_type", premium_type,
			premium_type))
		m_PremiumType = static_cast<int>(premium_type);

	_valid = true;

	if (in_dispatch)
	{
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnUserUpdate", GetPawnId());
	}
}


void UserManager::Initialize()
{
	// Registering twice would deliver every event twice (the event map
	// is a multimap with no unregister); make Initialize idempotent.
	if (m_HandlersRegistered.exchange(true))
		return;

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::READY, [](json const &data)
	{
		// WebSocket thread: validate + copy out, mutate on main thread.
		json user_json;
		if (!utils::TryGetJsonObject(data, "user", user_json))
		{
			if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::FATAL))
			{
				Logger::Get()->Log(samplog_LogLevel::FATAL,
					"invalid JSON: expected \"user\" in \"{}\"",
					utils::DumpJsonForLog(data));
			}
			return;
		}
		if (!PawnDispatcher::Get()->Dispatch([user_json]()
		{
			UserManager::Get()->AddUser(user_json); // that's our bot
			UserManager::Get()->m_Initialized.store(
				UserManager::Get()->m_InitValue);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"READY user dispatch dropped (dispatcher full/stopped)");
		}
	});

	// USER_UPDATE carries the (partial) current-user object. The
	// DCC_OnUserUpdate forward has always been declared in
	// discord-connector.inc.in; this handler is what fires it.
	// NOTE: WebSocket.cpp must also map the "USER_UPDATE" gateway
	// event name to Event::USER_UPDATE for this to ever run.
	// VOICE_STATE_UPDATE, full field set (phase 2 member domain).
	// GuildManager registers its own handler for the same event
	// (cache update + DCC_OnGuildMemberVoiceUpdate with only the
	// channel); the event map is a multimap, so this second handler
	// additionally fires the typed forward below without changing
	// the old one. GuildManager::Initialize() runs before
	// UserManager::Initialize() in main.cpp, so the old forward is
	// dispatched first. Unlike the old handler this one also fires
	// when guild/user/channel are not cached (pawn ids are then 0,
	// the snowflake strings always carry the real ids) and for
	// DM voice states without a guild_id.
	// forward DCC_OnVoiceStateUpdate(DCC_Guild:guild, DCC_User:user,
	//     DCC_Channel:channel, const guild_id[], const user_id[],
	//     const channel_id[], bool:mute, bool:deaf, bool:self_mute,
	//     bool:self_deaf, bool:self_stream, bool:self_video,
	//     bool:suppress, const request_to_speak_timestamp[],
	//     const session_id[]);
	// channel_id/request_to_speak_timestamp are "" when Discord
	// sends null (left voice / no speak request).
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::VOICE_STATE_UPDATE, [](json const &data)
	{
		// WebSocket thread: extract/validate, dispatch to main.
		Snowflake_t user_id;
		if (!utils::TryGetJsonString(data, "user_id", user_id)
			|| !utils::IsValidSnowflake(user_id))
		{
			LogInvalidUserJson("\"user_id\" in VOICE_STATE_UPDATE", data);
			return;
		}
		Snowflake_t guild_id, channel_id, session_id, speak_ts;
		utils::TryGetJsonString(data, "guild_id", guild_id);
		utils::TryGetJsonString(data, "channel_id", channel_id);
		utils::TryGetJsonString(data, "session_id", session_id);
		utils::TryGetJsonString(data, "request_to_speak_timestamp",
			speak_ts);
		bool mute = false, deaf = false, self_mute = false,
			self_deaf = false, self_stream = false, self_video = false,
			suppress = false;
		utils::TryGetJsonBool(data, "mute", mute);
		utils::TryGetJsonBool(data, "deaf", deaf);
		utils::TryGetJsonBool(data, "self_mute", self_mute);
		utils::TryGetJsonBool(data, "self_deaf", self_deaf);
		utils::TryGetJsonBool(data, "self_stream", self_stream);
		utils::TryGetJsonBool(data, "self_video", self_video);
		utils::TryGetJsonBool(data, "suppress", suppress);

		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr
			|| !dispatcher->Dispatch([guild_id, user_id, channel_id,
				session_id, speak_ts, mute, deaf, self_mute, self_deaf,
				self_stream, self_video, suppress]()
		{
			GuildId_t guild_pawn_id = INVALID_GUILD_ID;
			if (!guild_id.empty() && GuildManager::Peek() != nullptr)
			{
				Guild_t const &guild =
					GuildManager::Peek()->FindGuildById(guild_id);
				if (guild)
					guild_pawn_id = guild->GetPawnId();
			}
			UserId_t user_pawn_id = INVALID_USER_ID;
			if (UserManager::Peek() != nullptr)
			{
				User_t const &user =
					UserManager::Peek()->FindUserById(user_id);
				if (user)
					user_pawn_id = user->GetPawnId();
			}
			ChannelId_t channel_pawn_id = INVALID_CHANNEL_ID;
			if (!channel_id.empty()
				&& ChannelManager::Peek() != nullptr)
			{
				Channel_t const &channel =
					ChannelManager::Peek()->FindChannelById(channel_id);
				if (channel)
					channel_pawn_id = channel->GetPawnId();
			}
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnVoiceStateUpdate",
				guild_pawn_id, user_pawn_id, channel_pawn_id,
				guild_id, user_id, channel_id,
				mute, deaf, self_mute, self_deaf, self_stream,
				self_video, suppress, speak_ts, session_id);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"VOICE_STATE_UPDATE dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	// PRESENCE_UPDATE, typed forward (phase 2 member domain).
	// GuildManager's handler still stores the status and fires
	// DCC_OnGuildMemberUpdate; this second handler adds the full
	// presence payload. activities/client_status are compact JSON
	// strings ("[]"/"{}" when absent, truncated at 8 KiB -- a
	// truncated value is a JSON prefix, not valid JSON).
	// forward DCC_OnPresenceUpdate(DCC_Guild:guild, DCC_User:user,
	//     const guild_id[], const user_id[], const status[],
	//     const activities_json[], const client_status_json[]);
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::PRESENCE_UPDATE, [](json const &data)
	{
		Snowflake_t user_id;
		std::string status;
		if (!utils::TryGetJsonValue(data, user_id, "user", "id")
			|| !utils::IsValidSnowflake(user_id)
			|| !utils::TryGetJsonString(data, "status", status))
		{
			LogInvalidUserJson(
				"\"user.id\" and \"status\" in PRESENCE_UPDATE", data);
			return;
		}
		Snowflake_t guild_id;
		utils::TryGetJsonString(data, "guild_id", guild_id);
		std::string activities_json = "[]";
		if (json const *activities =
				utils::FindJsonValue(data, "activities"))
		{
			if (activities->is_array())
				utils::TryDumpJson(*activities, activities_json);
		}
		std::string client_status_json = "{}";
		if (json const *client_status =
				utils::FindJsonValue(data, "client_status"))
		{
			if (client_status->is_object())
				utils::TryDumpJson(*client_status,
					client_status_json);
		}
		if (activities_json.size() > 8192)
			activities_json.resize(8192);
		if (client_status_json.size() > 8192)
			client_status_json.resize(8192);

		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr
			|| !dispatcher->Dispatch([guild_id, user_id, status,
				activities_json, client_status_json]()
		{
			GuildId_t guild_pawn_id = INVALID_GUILD_ID;
			if (!guild_id.empty() && GuildManager::Peek() != nullptr)
			{
				Guild_t const &guild =
					GuildManager::Peek()->FindGuildById(guild_id);
				if (guild)
					guild_pawn_id = guild->GetPawnId();
			}
			UserId_t user_pawn_id = INVALID_USER_ID;
			if (UserManager::Peek() != nullptr)
			{
				User_t const &user =
					UserManager::Peek()->FindUserById(user_id);
				if (user)
					user_pawn_id = user->GetPawnId();
			}
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnPresenceUpdate",
				guild_pawn_id, user_pawn_id, guild_id, user_id, status,
				activities_json, client_status_json);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"PRESENCE_UPDATE dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::USER_UPDATE, [](json const &data)
	{
		Snowflake_t user_id;
		if (!utils::TryGetJsonString(data, "id", user_id)
			|| !utils::IsValidSnowflake(user_id))
		{
			LogInvalidUserJson("\"id\"", data);
			return;
		}

		if (!PawnDispatcher::Get()->Dispatch([data, user_id]()
		{
			User_t const &user = UserManager::Get()->FindUserById(user_id);
			if (!user)
			{
				// Not cached yet (e.g. update before READY finished):
				// cache it so the forward hands Pawn a usable id.
				UserId_t const id = UserManager::Get()->AddUser(data);
				if (id == INVALID_USER_ID)
					return;
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnUserUpdate", id);
				return;
			}
			// Update(in_dispatch=true) fires DCC_OnUserUpdate itself.
			user->Update(data, true);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"USER_UPDATE dispatch dropped (dispatcher full/stopped)");
		}
	});
}

bool UserManager::IsInitialized()
{
	return m_Initialized.load() >= m_InitValue;
}

void UserManager::TouchUser(UserId_t id)
{
	auto pos_it = m_LruPos.find(id);
	if (pos_it == m_LruPos.end())
	{
		m_LruOrder.push_front(id);
		m_LruPos.emplace(id, m_LruOrder.begin());
		return;
	}
	if (pos_it->second != m_LruOrder.begin())
		m_LruOrder.splice(m_LruOrder.begin(), m_LruOrder, pos_it->second);
}

void UserManager::EvictOverflow(UserId_t protected_id)
{
	// Soft cap: evict least-recently-used non-bot users. Bots (incl.
	// ourselves) and the just-added user are never evicted; if only
	// those remain the cache simply stays over the cap.
	while (m_Users.size() > kMaxCachedUsers)
	{
		bool evicted = false;
		for (auto it = m_LruOrder.rbegin(); it != m_LruOrder.rend(); ++it)
		{
			UserId_t const candidate = *it;
			if (candidate == protected_id)
				continue;
			auto user_it = m_Users.find(candidate);
			if (user_it == m_Users.end())
			{
				// Stale LRU entry; drop it and retry.
				m_LruPos.erase(candidate);
				m_LruOrder.erase(std::next(it).base());
				evicted = true;
				break;
			}
			if (!user_it->second || user_it->second->IsBot())
				continue;

			m_UsersBySnowflake.erase(user_it->second->GetId());
			m_Users.erase(user_it);
			m_LruPos.erase(candidate);
			m_LruOrder.erase(std::next(it).base());
			evicted = true;
			break;
		}
		if (!evicted)
			break;
	}
}

UserId_t UserManager::AddUser(json const &data)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonString(data, "id", sfid)
		|| !utils::IsValidSnowflake(sfid))
	{
		LogInvalidUserJson("\"id\"", data);
		return INVALID_USER_ID;
	}

	User_t const &existing = FindUserById(sfid);
	if (existing)
	{
		// Refresh mutable fields when the payload carries them;
		// partial objects leave the cached user untouched.
		std::string username;
		if (utils::TryGetJsonString(data, "username", username))
			existing->Update(data);
		return existing->GetPawnId();
	}

	// Monotonic id; on wrap (or a non-positive counter) scan for a
	// free id instead of overflowing signed cell.
	UserId_t id = INVALID_USER_ID;
	for (int attempt = 0; attempt < 2 && id == INVALID_USER_ID; ++attempt)
	{
		while (m_NextUserId > 0
			&& m_NextUserId < std::numeric_limits<UserId_t>::max())
		{
			UserId_t const candidate = m_NextUserId++;
			if (m_Users.find(candidate) == m_Users.end())
			{
				id = candidate;
				break;
			}
		}
		if (id == INVALID_USER_ID)
			m_NextUserId = 1; // wrapped: reuse only ids that are free
	}
	if (id == INVALID_USER_ID)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create user: no free pawn id");
		return INVALID_USER_ID;
	}

	auto inserted = m_Users.emplace(id, User_t(new User(id, data)));
	if (!inserted.second || !inserted.first->second
		|| !inserted.first->second->IsValid())
	{
		m_Users.erase(id);
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create user '{}': invalid user object", sfid);
		return INVALID_USER_ID;
	}

	m_UsersBySnowflake.emplace(sfid, id);
	TouchUser(id);
	EvictOverflow(id);

	Logger::Get()->Log(samplog_LogLevel::DEBUG,
		"successfully created user with id '{}'", id);
	return id;
}

User_t const &UserManager::FindUser(UserId_t id)
{
	static User_t invalid_user;
	auto it = m_Users.find(id);
	if (it == m_Users.end() || !it->second)
		return invalid_user;
	return it->second;
}

User_t const &UserManager::FindUserByName(
	std::string const &name, std::string const &discriminator)
{
	static User_t invalid_user;
	for (auto const &u : m_Users)
	{
		User_t const &user = u.second;
		if (user && user->GetUsername().compare(name) == 0
			&& user->GetDiscriminator().compare(discriminator) == 0)
		{
			TouchUser(u.first);
			return user;
		}
	}
	return invalid_user;
}

User_t const &UserManager::FindUserById(Snowflake_t const &sfid)
{
	static User_t invalid_user;
	auto index_it = m_UsersBySnowflake.find(sfid);
	if (index_it == m_UsersBySnowflake.end())
		return invalid_user;

	auto it = m_Users.find(index_it->second);
	if (it == m_Users.end() || !it->second
		|| it->second->GetId().compare(sfid) != 0)
	{
		// Stale index entry (should not happen; eviction keeps the
		// index in sync) -- drop it instead of returning a wrong user.
		m_UsersBySnowflake.erase(index_it);
		return invalid_user;
	}

	TouchUser(it->first);
	return it->second;
}
