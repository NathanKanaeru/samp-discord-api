#include "Guild.hpp"
#include "Network.hpp"
#include "Channel.hpp"
#include "User.hpp"
#include "Role.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <unordered_map>
#include <limits>
#include <utility>


// Thread model (audit-threading #2): the guild/role caches are only
// mutated and read on the main SA-MP thread. Gateway handlers below
// extract/validate fields on the WebSocket thread and Dispatch() the
// cache mutation + Pawn forward; the CreateGuildRole HTTP callback
// parses on the HTTP thread and Dispatch()es likewise. Dispatched
// lambdas re-resolve managers via Peek() instead of capturing a raw
// `this`, so work queued before a teardown/rebuild cannot touch a
// destroyed manager (and never resurrects one via Get()).

namespace
{
	// RAII for the m_CreatedRoleId slot (audit-threading #14): saves
	// the previous value and restores it on scope exit, including
	// when the Pawn callback throws or re-enters, instead of blindly
	// resetting to INVALID.
	struct CreatedRoleIdGuard
	{
		RoleId_t &slot;
		RoleId_t previous;
		CreatedRoleIdGuard(RoleId_t &slot_, RoleId_t value) :
			slot(slot_), previous(slot_)
		{
			slot = value;
		}
		~CreatedRoleIdGuard()
		{
			slot = previous;
		}
		CreatedRoleIdGuard(CreatedRoleIdGuard const &) = delete;
		CreatedRoleIdGuard &operator=(CreatedRoleIdGuard const &) = delete;
	};
}

Guild::Guild(GuildId_t pawn_id, json const &data) :
	m_PawnId(pawn_id)
{
	if (!utils::TryGetJsonString(data, "id", m_Id)
		|| !utils::IsValidSnowflake(m_Id))
	{
		m_Id.clear();
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"invalid JSON: expected snowflake \"id\" in \"{}\"",
			utils::DumpJsonForLog(data));
		return;
	}

	Update(data);

	if (utils::IsValidJson(data, "channels", json::value_t::array)
		&& ChannelManager::Peek() != nullptr)
	{
		for (auto &c : data["channels"])
		{
			auto const channel_id = ChannelManager::Peek()->AddChannel(c, pawn_id);
			if (channel_id == INVALID_CHANNEL_ID)
				continue;

			AddChannel(channel_id);
		}

		//After caching is done, cache Parent channel accordingly
		for (auto &c : data["channels"])
		{
			Snowflake_t id;
			if (!utils::TryGetJsonString(c, "id", id))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"id\" in \"{}\"",
					utils::DumpJsonForLog(c));
				continue;
			}

			auto const &channel = ChannelManager::Peek()->FindChannelById(id);
			if (channel)
			{
				if (channel->GetType() == Channel::Type::GUILD_CATEGORY)
					continue;

				Snowflake_t parent_id;
				utils::TryGetJsonString(c, "parent_id", parent_id);
				channel->UpdateParentChannel(parent_id);
			}
		}
	}

	if (utils::IsValidJson(data, "members", json::value_t::array)
		&& UserManager::Peek() != nullptr)
	{
		for (auto &m : data["members"])
		{
			if (!utils::IsValidJson(m, "user", json::value_t::object))
			{
				// we break here because all other array entries are likely
				// to be invalid too, and we don't want to spam an error message
				// for every single element in this array
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"user\" in \"{}\"",
					utils::DumpJsonForLog(m));
				continue;
			}

			Member member;
			member.UserId = UserManager::Peek()->AddUser(m["user"]);
			if (member.UserId == INVALID_USER_ID)
				continue; // never cache a member without a user (#9)
			member.Update(m);
			AddMember(std::move(member));
		}

		std::uint64_t member_count = 0;
		if (!utils::TryGetJsonUInt(data, "member_count", member_count)
			|| member_count != m_Members.size())
		{
			if (Network::Peek() != nullptr)
				Network::Peek()->WebSocket().RequestGuildMembers(m_Id);
		}
	}

	if (utils::IsValidJson(data, "voice_states", json::value_t::array))
	{
		for (auto &v : data["voice_states"])
		{
			Snowflake_t channel_id;
			json const *channel_json = utils::FindJsonValue(v, "channel_id");
			if (channel_json != nullptr && channel_json->is_null())
				continue; // not in a voice channel
			if (!utils::TryGetJsonString(v, "channel_id", channel_id))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"channel.id\" in \"{}\"",
					utils::DumpJsonForLog(v));
				continue;
			}
			
			Snowflake_t user_id;
			if (!utils::TryGetJsonString(v, "user_id", user_id))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"user.id\" in \"{}\"",
					utils::DumpJsonForLog(v));
				continue;
			}

			if (ChannelManager::Peek() == nullptr
				|| UserManager::Peek() == nullptr)
				break;
			Channel_t const &channel = ChannelManager::Peek()->FindChannelById(channel_id);

			for (auto &m : m_Members)
			{
				User_t const &user = UserManager::Peek()->FindUser(m.UserId);
				if (user && user->GetId() == user_id)
				{
					m.UpdateVoiceChannel(channel ? channel->GetPawnId() : INVALID_CHANNEL_ID);
					break;
				}
			}
		}
	}

	if (utils::IsValidJson(data, "presences", json::value_t::array))
	{
		for (auto &p : data["presences"])
		{
			Snowflake_t userid;
			if (!utils::TryGetJsonValue(p, userid, "user", "id"))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"user.id\" in \"{}\"",
					utils::DumpJsonForLog(p));
				continue;
			}

			std::string status;
			if (!utils::TryGetJsonString(p, "status", status))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"status\" in \"{}\"",
					utils::DumpJsonForLog(p));
				continue;
			}

			if (UserManager::Peek() == nullptr)
				break;
			for (auto &m : m_Members)
			{
				User_t const &user = UserManager::Peek()->FindUser(m.UserId);
				if (!user) // audit-threading #9: was assert()+deref
					continue;
				if (user->GetId() == userid)
				{
					m.UpdatePresence(status);
					break;
				}
			}
		}
	}
}

void Guild::Member::Update(json const &data)
{
	// we don't care about the user object, there's an extra event for users
	if (utils::IsValidJson(data, "roles", json::value_t::array))
	{
		Roles.clear();
		for (auto &mr : data["roles"])
		{
			Snowflake_t sfid;
			if (!utils::TryGetJsonValue(mr, sfid))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: not a string: \"{}\"",
					utils::DumpJsonForLog(mr));
				continue;
			}

			if (RoleManager::Peek() == nullptr)
				break;
			Role_t const &role = RoleManager::Peek()->FindRoleById(sfid);
			if (role)
			{
				Roles.push_back(role->GetPawnId());
			}
			else
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update member role: role id \"{}\" not cached", sfid);
			}
		}
	}

	if (json const *nick_json = utils::FindJsonValue(data, "nick"))
	{
		if (nick_json->is_string())
			utils::TryGetJsonValue(*nick_json, Nickname);
		else if (nick_json->is_null())
			Nickname.clear();
		else
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: invalid datatype for \"nick\" in \"{}\"",
				utils::DumpJsonForLog(data));
	}
}

void Guild::Member::UpdatePresence(std::string const &status)
{
	// "idle", "dnd", "online", or "offline"
	static const std::unordered_map<std::string, Member::PresenceStatus> status_map{
		{ "idle", Member::PresenceStatus::IDLE },
		{ "dnd", Member::PresenceStatus::DO_NOT_DISTURB },
		{ "online", Member::PresenceStatus::ONLINE },
		{ "offline", Member::PresenceStatus::OFFLINE },
		{ "invisible", Member::PresenceStatus::OFFLINE }
	};

	// find(), not at(): an unknown status string from Discord must
	// not throw std::out_of_range into the dispatcher (audit #8).
	auto const it = status_map.find(status);
	Status = (it != status_map.end())
		? it->second : Member::PresenceStatus::INVALID;
}

void Guild::Member::UpdateVoiceChannel(ChannelId_t const &Channel)
{
	VoiceChannel = Channel;
}

void Guild::UpdateMember(UserId_t userid, json const &data)
{
	for (auto &m : m_Members)
	{
		if (m.UserId != userid)
			continue;

		m.Update(data);
		break;
	}
}

void Guild::UpdateMemberPresence(UserId_t userid, std::string const &status)
{
	for (auto &m : m_Members)
	{
		if (m.UserId != userid)
			continue;

		m.UpdatePresence(status);
		break;
	}
}

void Guild::UpdateMemberVoiceChannel(UserId_t user_id, ChannelId_t const &channel)
{
	for (auto &m : m_Members)
	{
		if (m.UserId != user_id)
			continue;

		m.UpdateVoiceChannel(channel);
		break;
	}
}

void Guild::Update(json const &data)
{
	utils::TryGetJsonString(data, "name", m_Name, m_Name);

	utils::TryGetJsonString(data, "owner_id", m_OwnerId, m_OwnerId);

	if (utils::IsValidJson(data, "roles", json::value_t::array)
		&& RoleManager::Peek() != nullptr)
	{
		for (auto &r : data["roles"])
		{
			std::string role_id;
			if (!utils::TryGetJsonString(r, "id", role_id))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"id\" in \"{}\"",
					utils::DumpJsonForLog(r));
				continue;
			}

			auto const &role = RoleManager::Peek()->FindRoleById(role_id);
			if (role)
			{
				role->Update(r);
				// Also (re)attach to this guild: after a rebuild the
				// role may be cached while this guild's list is not
				// (audit-threading #6). AddRole dedupes.
				AddRole(role->GetPawnId());
			}
			else
				AddRole(RoleManager::Peek()->AddRole(r));
		}
	}
}

void Guild::SetGuildName(std::string const &name)
{
	if (m_Id.empty())
		return;
	json data = {
		{ "name", name }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Patch(fmt::format("/guilds/{:s}", GetId()), json_str);
}

void Guild::SetMemberNickname(User_t const &user, std::string const &nickname)
{
	if (!user || m_Id.empty())
		return;
	json data = {
		{ "nick", nickname }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Patch(fmt::format(
		"/guilds/{:s}/members/{:s}", GetId(), user->GetId()), json_str);
}

void Guild::SetMemberVoiceChannel(User_t const &user, Snowflake_t const &channel_id)
{
	if (!user || m_Id.empty())
		return;
	json data = {
		{ "channel_id", channel_id }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		return;
	}

	if (m_MembersSet.count(user->GetPawnId()) == 0)
	{
		return;
	}
	

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Patch(fmt::format(
		"/guilds/{:s}/members/{:s}", GetId(), user->GetId()), json_str);
}

void Guild::AddMemberRole(User_t const &user, Role_t const &role)
{
	if (!user || !role || m_Id.empty())
		return;
	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Put(fmt::format(
		"/guilds/{:s}/members/{:s}/roles/{:s}", GetId(), user->GetId(), role->GetId()));
}

void Guild::RemoveMemberRole(User_t const &user, Role_t const &role)
{
	if (!user || !role || m_Id.empty())
		return;
	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Delete(fmt::format(
		"/guilds/{:s}/members/{:s}/roles/{:s}", GetId(), user->GetId(), role->GetId()));
}

void Guild::KickMember(User_t const &user)
{
	if (!user || m_Id.empty())
		return;
	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Delete(fmt::format(
		"/guilds/{:s}/members/{:s}", GetId(), user->GetId()));
}

void Guild::CreateMemberBan(User_t const &user, std::string const &reason)
{
	if (!user || m_Id.empty())
		return;
	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	// reason is free text from Pawn: percent-encode it so it cannot
	// inject extra query parameters / CRLF into the request target.
	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Put(fmt::format(
		"/guilds/{:s}/bans/{:s}?reason={:s}", GetId(), user->GetId(),
		utils::UrlEncodePathSegment(reason)));
}

void Guild::RemoveMemberBan(User_t const &user)
{
	if (!user || m_Id.empty())
		return;
	if (m_MembersSet.count(user->GetPawnId()) == 0)
		return;

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Delete(fmt::format(
		"/guilds/{:s}/bans/{:s}", GetId(), user->GetId()));
}

void Guild::SetRolePosition(Role_t const &role, int position)
{
	if (!role || m_Id.empty())
		return;
	json data = {
		{
			{ "id", role->GetId() },
			{ "position", position }
		}
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Patch(fmt::format(
		"/guilds/{:s}/roles", GetId()), json_str);
}

template<typename T>
void GuildModifyRole(Guild *guild, Role_t const &role, const char *name, T value)
{
	if (guild == nullptr || !role || guild->GetId().empty())
		return;
	json data = {
		{ name, value },
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Patch(fmt::format(
		"/guilds/{:s}/roles/{:s}", guild->GetId(), role->GetId()), json_str);
}

void Guild::SetRoleName(Role_t const &role, std::string const &name)
{
	GuildModifyRole(this, role, "name", name);
}

void Guild::SetRolePermissions(Role_t const &role, unsigned long long permissions)
{
	// Discord API v10 expects permissions as a string, not a number.
	GuildModifyRole(this, role, "permissions",
		std::to_string(permissions));
}

void Guild::SetRoleColor(Role_t const &role, unsigned int color)
{
	GuildModifyRole(this, role, "color", color);
}

void Guild::SetRoleHoist(Role_t const &role, bool hoist)
{
	GuildModifyRole(this, role, "hoist", hoist);
}

void Guild::SetRoleMentionable(Role_t const &role, bool mentionable)
{
	GuildModifyRole(this, role, "mentionable", mentionable);
}

void Guild::DeleteRole(Role_t const &role)
{
	if (!role || m_Id.empty())
		return;
	if (Network::Peek() == nullptr)
		return;
	Network::Get()->Http().Delete(fmt::format(
		"/guilds/{:s}/roles/{:s}", GetId(), role->GetId()));
}


Guild::Member const &Guild::FindMember(Snowflake_t const &member)
{
	static Member const invalid_member;
	if (UserManager::Peek() == nullptr)
		return invalid_member;
	User_t const &user = UserManager::Peek()->FindUserById(member);
	if (!user)
		return invalid_member;
	for (auto const &m : m_Members)
	{
		if (m.UserId == user->GetPawnId())
			return m;
	}
	return invalid_member;
}

void GuildManager::DrainPendingGuildCreates()
{
	// Serialized so the dispatcher drain and an IsInitialized() drain
	// can never apply guild creates concurrently; the pending queue
	// itself is only locked for the swap, so the WebSocket thread
	// enqueueing the next GUILD_CREATE is not blocked by a big guild.
	std::lock_guard<std::mutex> drain_lock(m_DrainMutex);
	for (;;)
	{
		std::deque<json> batch;
		{
			std::lock_guard<std::mutex> lock(m_PendingMutex);
			batch.swap(m_PendingGuildCreates);
		}
		if (batch.empty())
			break;
		for (auto &data : batch)
		{
			AddGuild(data);
			// Count every initial GUILD_CREATE, even one for an
			// already-cached guild after a reconnect: READY counted
			// it in m_InitValue.
			m_Initialized++;
		}
	}
	if (m_Initialized.load() >= m_InitValue.load())
		m_IsInitialized = true;
}

void GuildManager::Initialize()
{
	// Idempotent: a second Initialize() on the same instance must not
	// register every gateway handler twice (audit-threading #6).
	if (m_HandlersRegistered.exchange(true))
		return;

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::READY, [](json const &data)
	{
		GuildManager *manager = GuildManager::Peek();
		if (manager == nullptr)
			return;
		if (!utils::IsValidJson(data, "guilds", json::value_t::array))
		{
			Logger::Get()->Log(samplog_LogLevel::FATAL,
				"invalid JSON: expected \"guilds\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		// Atomics only: safe on the WebSocket thread.
		manager->m_InitValue += static_cast<unsigned int>(data["guilds"].size());
		manager->m_Initialized++;
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_CREATE, [](json const &data)
	{
		GuildManager *manager = GuildManager::Peek();
		if (manager == nullptr)
			return;
		if (!manager->m_IsInitialized.load())
		{
			// Initial guilds: enqueue only; the cache mutation runs
			// on the main thread in DrainPendingGuildCreates(),
			// reached via the dispatcher once ProcessTick runs, or
			// via IsInitialized() while Load() blocks the main
			// thread waiting for exactly these guilds.
			{
				std::lock_guard<std::mutex> lock(manager->m_PendingMutex);
				manager->m_PendingGuildCreates.push_back(data);
			}
			if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
			{
				dispatcher->Dispatch([]()
				{
					if (GuildManager *mgr = GuildManager::Peek())
						mgr->DrainPendingGuildCreates();
				});
			}
		}
		else
		{
			if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
			{
				dispatcher->Dispatch([data]() mutable
				{
					GuildManager *mgr = GuildManager::Peek();
					if (mgr == nullptr)
						return;
					auto const guild_id = mgr->AddGuild(data);
					if (guild_id == INVALID_GUILD_ID)
						return;

					// forward DCC_OnGuildCreate(DCC_Guild:guild);
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error, "DCC_OnGuildCreate", guild_id);
				});
			}
		}
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_DELETE, [](json const &data)
	{
		Snowflake_t sfid;
		if (!utils::TryGetJsonString(data, "id", sfid))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([sfid]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			Guild_t const &guild = mgr->FindGuildById(sfid);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"can't delete guild: guild id \"{}\" not cached", sfid);
				return;
			}

			GuildId_t const guild_pawn_id = guild->GetPawnId();
			// forward DCC_OnGuildDelete(DCC_Guild:guild);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildDelete", guild_pawn_id);

			if (GuildManager *mgr_after = GuildManager::Peek())
			{
				auto const &guild_after = mgr_after->FindGuildById(sfid);
				if (guild_after && guild_after->GetPawnId() == guild_pawn_id)
					mgr_after->DeleteGuild(guild_after);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_UPDATE, [](json const &data)
	{
		Snowflake_t sfid;
		if (!utils::TryGetJsonString(data, "id", sfid))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([data, sfid]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			Guild_t const &guild = mgr->FindGuildById(sfid);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild: guild id \"{}\" not cached", sfid);
				return;
			}

			guild->Update(data);

			// forward DCC_OnGuildUpdate(DCC_Guild:guild);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildUpdate", guild->GetPawnId());
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_MEMBER_ADD, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data,
				"user", json::value_t::object,
				"roles", json::value_t::array))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\", \"user\" and \"roles\" "
				"in \"{}\"", utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([data, guild_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't add guild member: guild id \"{}\" not cached", guild_id);
				return;
			}

			// returns correct user if he already exists
			auto const userid = UserManager::Peek()->AddUser(data["user"]);
			if (userid == INVALID_USER_ID)
				return;
			Guild::Member member;
			member.UserId = userid;
			member.Update(data);

			guild->AddMember(std::move(member));

			// forward DCC_OnGuildMemberAdd(DCC_Guild:guild, DCC_User:user);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildMemberAdd", guild->GetPawnId(), userid);
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_MEMBER_REMOVE, [](json const &data)
	{
		Snowflake_t guild_id, user_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, user_id, "user", "id"))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"user.id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, user_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't remove guild member: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &user = UserManager::Peek()->FindUserById(user_id);
			if (!user)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't remove guild member: user id \"{}\" not cached", user_id);
				return;
			}

			GuildId_t const guild_pawn_id = guild->GetPawnId();
			UserId_t const user_pawn_id = user->GetPawnId();
			// forward DCC_OnGuildMemberRemove(DCC_Guild:guild, DCC_User:user);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildMemberRemove", guild_pawn_id, user_pawn_id);

			if (GuildManager *mgr_after = GuildManager::Peek())
			{
				auto const &guild_after = mgr_after->FindGuildById(guild_id);
				if (guild_after)
					guild_after->RemoveMember(user_pawn_id);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_MEMBER_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id, user_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, user_id, "user", "id"))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"user.id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([data, guild_id, user_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &user = UserManager::Peek()->FindUserById(user_id);
			if (!user)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member: user id \"{}\" not cached", user_id);
				return;
			}

			guild->UpdateMember(user->GetPawnId(), data);
			if (utils::IsValidJson(data, "user", json::value_t::object))
				user->Update(data["user"]);
			// forward DCC_OnGuildMemberUpdate(DCC_Guild:guild, DCC_User:user);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildMemberUpdate", guild->GetPawnId(), user->GetPawnId());
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_ROLE_CREATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data, "role", json::value_t::object))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"role\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([data, guild_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || RoleManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't add guild role: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const role = RoleManager::Peek()->AddRole(data["role"]);
			if (role == INVALID_ROLE_ID)
				return;
			guild->AddRole(role);

			// forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildRoleCreate", guild->GetPawnId(), role);
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_ROLE_DELETE, [](json const &data)
	{
		Snowflake_t guild_id, role_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonString(data, "role_id", role_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"role_id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, role_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || RoleManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't delete guild role: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &role = RoleManager::Peek()->FindRoleById(role_id);
			if (!role)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't delete guild role: role id \"{}\" not cached", role_id);
				return;
			}

			RoleId_t const role_pawn_id = role->GetPawnId();
			// forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildRoleDelete", guild->GetPawnId(), role_pawn_id);

			// The callback may have deleted the guild/role already;
			// re-resolve instead of using references across it (#9).
			GuildManager *mgr_after = GuildManager::Peek();
			if (mgr_after == nullptr || RoleManager::Peek() == nullptr)
				return;
			auto const &guild_after = mgr_after->FindGuildById(guild_id);
			if (guild_after)
				guild_after->RemoveRole(role_pawn_id);
			auto const &role_after = RoleManager::Peek()->FindRoleById(role_id);
			if (role_after)
				RoleManager::Peek()->RemoveRole(role_after);
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_ROLE_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id, role_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, role_id, "role", "id"))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"role.id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([data, guild_id, role_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || RoleManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild role: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &role = RoleManager::Peek()->FindRoleById(role_id);
			if (!role)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild role: role id \"{}\" not cached", role_id);
				return;
			}

			role->Update(data["role"]);

			// forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildRoleUpdate", guild->GetPawnId(), role->GetPawnId());
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::PRESENCE_UPDATE, [](json const &data)
	{
		// Extract the three needed fields on the WebSocket thread
		// instead of deep-copying the whole payload (audit #15).
		if (utils::FindJsonValue(data, "guild_id") == nullptr)
			return; // DM presence: no guild member to update
		Snowflake_t guild_id, user_id;
		std::string status;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, user_id, "user", "id")
			|| !utils::TryGetJsonString(data, "status", status))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\", \"user.id\" and "
				"\"status\" in \"{}\"", utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, user_id, status]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member presence: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &user = UserManager::Peek()->FindUserById(user_id);
			if (!user)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member presence: user id \"{}\" not cached", user_id);
				return;
			}

			guild->UpdateMemberPresence(user->GetPawnId(), status);

			// forward DCC_OnGuildMemberUpdate(DCC_Guild:guild, DCC_User:user);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildMemberUpdate", guild->GetPawnId(), user->GetPawnId());
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_MEMBERS_CHUNK, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (!utils::IsValidJson(data, "members", json::value_t::array))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected array \"members\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, data]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't sync offline guild members: guild id \"{}\" not cached", guild_id);
				return;
			}

			for (auto &m : data["members"])
			{
				if (!utils::IsValidJson(m, "user", json::value_t::object))
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"invalid JSON: expected \"user\" in \"{}\"",
						utils::DumpJsonForLog(m));
					continue;
				}

				// returns correct user if he already exists
				auto const userid = UserManager::Peek()->AddUser(m["user"]);
				if (userid == INVALID_USER_ID)
					continue;
				Guild::Member member;
				member.UserId = userid;
				member.Update(m);

				guild->AddMember(std::move(member));
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::VOICE_STATE_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id, user_id, channel_id;
		json const *channel_json = utils::FindJsonValue(data, "channel_id");
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::TryGetJsonString(data, "user_id", user_id)
			|| channel_json == nullptr
			|| (!channel_json->is_null()
				&& !utils::TryGetJsonString(data, "channel_id", channel_id)))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\", \"user_id\" and "
				"\"channel_id\" in \"{}\"", utils::DumpJsonForLog(data));
			return;
		}

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, user_id, channel_id]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr
				|| ChannelManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member voice channel: guild id \"{}\" not cached", guild_id);
				return;
			}

			auto const &user = UserManager::Peek()->FindUserById(user_id);
			if (!user)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update guild member voice channel: user id \"{}\" not cached", user_id);
				return;
			}

			ChannelId_t channel_pawn_id = INVALID_CHANNEL_ID;
			if (!channel_id.empty()) // joined a voice channel
			{
				auto const &channel = ChannelManager::Peek()->FindChannelById(channel_id);
				if (!channel)
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"can't update guild member voice channel: channel id \"{}\" not cached", channel_id);
					return;
				}
				channel_pawn_id = channel->GetPawnId();
			}
			guild->UpdateMemberVoiceChannel(user->GetPawnId(), channel_pawn_id);

			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildMemberVoiceUpdate", guild->GetPawnId(), user->GetPawnId(), channel_pawn_id);
		});
	});
	// TODO: events
}

bool GuildManager::IsInitialized()
{
	if (m_IsInitialized.load())
		return true;

	// Apply any initial GUILD_CREATE payloads queued by the
	// WebSocket thread. During Load() the main thread blocks in
	// WaitForInitialization() polling this function before
	// ProcessTick() ever runs, so draining here is what lets
	// initialization complete without mutating the cache on the
	// network thread. (The retry thread also polls this; draining
	// is serialized by m_DrainMutex and no scripts are loaded on
	// that path.)
	DrainPendingGuildCreates();

	// >=, not ==: a repeated READY on reconnect raises both counters
	// and must not make the target unreachable (audit #18). Once
	// true, the flag latches.
	if (m_Initialized.load() >= m_InitValue.load())
		m_IsInitialized = true;

	return m_IsInitialized.load();
}

bool GuildManager::CreateGuildRole(Guild_t const &guild,
	std::string const &name, pawn_cb::Callback_t &&cb)
{
	// Synchronous failure still schedules the callback (with
	// INVALID created id): the native ignores our return value, so
	// returning false alone would leave Pawn waiting (#13).
	auto const schedule_failure = [&cb]()
	{
		if (!cb)
			return;
		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		{
			dispatcher->Dispatch([cb]() mutable
			{
				GuildManager *mgr = GuildManager::Peek();
				if (mgr == nullptr)
					return;
				CreatedRoleIdGuard guard(mgr->m_CreatedRoleId,
					INVALID_ROLE_ID);
				cb->Execute();
			});
		}
	};

	if (!guild || guild->GetId().empty() || Network::Peek() == nullptr)
	{
		schedule_failure();
		return false;
	}

	json data = {
		{ "name", name }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		schedule_failure();
		return false;
	}

	GuildId_t const guild_id = guild->GetPawnId();
	Snowflake_t const guild_sfid = guild->GetId();
	Network::Get()->Http().Post(fmt::format("/guilds/{:s}/roles", guild_sfid), json_str,
		[cb, guild_id, guild_sfid](Http::Response r) mutable
	{
		// HTTP thread: parse only. Cache mutation and the Pawn
		// callback run on the main thread via the dispatcher
		// (audit-threading #2). The callback is scheduled on
		// failure too, with GetCreatedRoleChannelId() == INVALID,
		// instead of leaving Pawn waiting forever (#13, S-5).
		DCC_LOG_DEBUG("role create response: status {}; body: {}",
			r.status, utils::TruncateForLog(
				utils::RedactSecrets(r.body)));

		json role_json;
		bool const success = (r.status / 100 == 2)
			&& !(role_json = utils::ParseJsonSafe(r.body)).is_discarded()
			&& role_json.is_object();
		if (!success)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"can't create guild role: HTTP status {}", r.status);
		}

		if (!cb && !success)
			return;
		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr)
			return;
		bool const queued = dispatcher->Dispatch(
			[cb, guild_id, guild_sfid, success, role_json]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;

			RoleId_t created_role_id = INVALID_ROLE_ID;
			if (success && RoleManager::Peek() != nullptr)
			{
				auto const &guild = mgr->FindGuild(guild_id);
				if (!guild || guild->GetId() != guild_sfid)
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"lost cached guild between network calls");
				}
				else
				{
					created_role_id = RoleManager::Peek()->AddRole(role_json);
					if (created_role_id != INVALID_ROLE_ID)
						guild->AddRole(created_role_id);
				}
			}

			if (cb)
			{
				CreatedRoleIdGuard guard(mgr->m_CreatedRoleId,
					created_role_id);
				cb->Execute();
			}
		});
		if (!queued)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"can't create guild role: dispatcher queue full/stopped, "
				"callback dropped");
		}
	});

	return true;
}

GuildId_t GuildManager::AllocateGuildId()
{
	// Monotonic counter (audit-threading #12), same scheme as roles.
	for (;;)
	{
		GuildId_t const id = m_NextGuildId;
		m_NextGuildId = (m_NextGuildId == std::numeric_limits<GuildId_t>::max())
			? 1 : static_cast<GuildId_t>(m_NextGuildId + 1);
		if (id != INVALID_GUILD_ID && m_Guilds.find(id) == m_Guilds.end())
			return id;
	}
}

GuildId_t GuildManager::AddGuild(json const &data)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonString(data, "id", sfid)
		|| !utils::IsValidSnowflake(sfid))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"invalid JSON: expected snowflake \"id\" in \"{}\"",
			utils::DumpJsonForLog(data));
		return INVALID_GUILD_ID;
	}

	auto const &existing = FindGuildById(sfid);
	if (existing)
	{
		// guild already exists
		// we don't log an error here because this function can be called on
		// existing guilds after a gateway reconnect
		return INVALID_GUILD_ID;
	}

	GuildId_t const id = AllocateGuildId();
	auto const inserted = m_Guilds.emplace(id, Guild_t(new Guild(id, data)));
	if (!inserted.second || !inserted.first->second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create guild: duplicate key '{}'", id);
		return INVALID_GUILD_ID;
	}
	m_GuildIndex[sfid] = id;

	Logger::Get()->Log(samplog_LogLevel::INFO, "successfully created guild with id '{}'", id);
	return id;
}

void GuildManager::DeleteGuild(Guild_t const &guild)
{
	if (!guild)
		return;
	auto const index_it = m_GuildIndex.find(guild->GetId());
	if (index_it != m_GuildIndex.end()
		&& index_it->second == guild->GetPawnId())
		m_GuildIndex.erase(index_it);
	m_Guilds.erase(guild->GetPawnId());
}

std::vector<GuildId_t> GuildManager::GetAllGuildIds() const
{
	std::vector<GuildId_t> guild_ids;
	for (auto &g : m_Guilds)
		guild_ids.push_back(g.first);

	return guild_ids;
}

Guild_t const &GuildManager::FindGuild(GuildId_t id)
{
	static Guild_t invalid_guild;
	auto it = m_Guilds.find(id);
	if (it == m_Guilds.end())
		return invalid_guild;
	return it->second;
}

Guild_t const &GuildManager::FindGuildByName(std::string const &name)
{
	static Guild_t invalid_guild;
	for (auto const &g : m_Guilds)
	{
		Guild_t const &guild = g.second;
		if (guild && guild->GetName() == name)
			return guild;
	}
	return invalid_guild;
}

Guild_t const &GuildManager::FindGuildById(Snowflake_t const &sfid)
{
	static Guild_t invalid_guild;
	auto const index_it = m_GuildIndex.find(sfid);
	if (index_it != m_GuildIndex.end())
	{
		auto const it = m_Guilds.find(index_it->second);
		if (it != m_Guilds.end() && it->second
			&& it->second->GetId() == sfid)
			return it->second;
		m_GuildIndex.erase(index_it); // stale entry: self-heal below
	}
	for (auto const &g : m_Guilds)
	{
		Guild_t const &guild = g.second;
		if (guild && guild->GetId() == sfid)
		{
			m_GuildIndex[sfid] = g.first;
			return guild;
		}
	}
	return invalid_guild;
}
