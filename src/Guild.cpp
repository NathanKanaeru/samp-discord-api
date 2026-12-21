#include "Guild.hpp"
#include "Network.hpp"
#include "Channel.hpp"
#include "User.hpp"
#include "Role.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "SampConfigReader.hpp"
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

// ---------------------------------------------------------------------------
// CDN URL builders (see Guild.hpp for the contract).
// ---------------------------------------------------------------------------
namespace dcc_cdn
{
	bool IsValidImageHash(std::string const &hash)
	{
		if (hash.empty() || hash.size() > 128)
			return false;
		for (char const c : hash)
		{
			bool const allowed = (c >= 'A' && c <= 'Z')
				|| (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
				|| c == '_';
			if (!allowed)
				return false;
		}
		return true;
	}

	bool IsValidCdnSize(int size)
	{
		return size == 0
			|| (size >= 16 && size <= 4096 && (size & (size - 1)) == 0);
	}

	bool IsAnimatedHash(std::string const &hash)
	{
		return hash.size() > 2 && hash[0] == 'a' && hash[1] == '_';
	}

	bool BuildImageUrl(std::string &out, std::string const &path,
		std::string const &animated_hash, std::string const &format,
		int size, bool animated)
	{
		if (path.empty() || !IsValidCdnSize(size))
			return false;
		bool const is_animated = animated || IsAnimatedHash(animated_hash);
		std::string ext;
		if (format.empty())
			ext = is_animated ? "gif" : "png";
		else if (format == "png" || format == "jpg"
			|| format == "webp" || format == "gif")
			ext = format;
		else
			return false;

		std::string url = "https://cdn.discordapp.com/" + path
			+ "." + ext;
		bool first_query = true;
		if (size != 0)
		{
			url += "?size=" + std::to_string(size);
			first_query = false;
		}
		// Animated WebP needs the explicit opt-in; .gif animates on
		// its own and static formats ignore the parameter.
		if (ext == "webp" && is_animated)
			url += first_query ? "?animated=true" : "&animated=true";
		out = std::move(url);
		return true;
	}

	int DefaultAvatarIndex(std::string const &user_id,
		std::string const &discriminator)
	{
		std::uint64_t id = 0;
		if (!utils::ParseSnowflake(user_id, id) || id == 0)
			return -1;
		if (discriminator.empty() || discriminator == "0")
			return static_cast<int>((id >> 22) % 6);
		std::uint64_t disc = 0;
		if (!utils::ParseSnowflake(discriminator, disc) || disc > 9999)
			return -1;
		return static_cast<int>(disc % 5);
	}

	bool BuildDefaultAvatarUrl(std::string &out,
		std::string const &user_id, std::string const &discriminator)
	{
		int const index = DefaultAvatarIndex(user_id, discriminator);
		if (index < 0)
			return false;
		out = "https://cdn.discordapp.com/embed/avatars/"
			+ std::to_string(index) + ".png";
		return true;
	}
}

namespace
{
	// Voice-state object (GUILD_CREATE voice_states[] entry or
	// VOICE_STATE_UPDATE payload) -> cache entry. channel_id is
	// passed in because the two callers validate it differently
	// (null means "left voice" in both). session_id is not cached.
	GuildManager::CachedVoiceState VoiceStateFromJson(json const &data,
		Snowflake_t const &channel_id)
	{
		using State = GuildManager::CachedVoiceState;
		State state;
		state.ChannelId = channel_id;
		bool flag = false;
		if (utils::TryGetJsonBool(data, "mute", flag) && flag)
			state.Flags |= State::FLAG_MUTE;
		if (utils::TryGetJsonBool(data, "deaf", flag) && flag)
			state.Flags |= State::FLAG_DEAF;
		if (utils::TryGetJsonBool(data, "self_mute", flag) && flag)
			state.Flags |= State::FLAG_SELF_MUTE;
		if (utils::TryGetJsonBool(data, "self_deaf", flag) && flag)
			state.Flags |= State::FLAG_SELF_DEAF;
		if (utils::TryGetJsonBool(data, "self_stream", flag) && flag)
			state.Flags |= State::FLAG_SELF_STREAM;
		if (utils::TryGetJsonBool(data, "self_video", flag) && flag)
			state.Flags |= State::FLAG_SELF_VIDEO;
		if (utils::TryGetJsonBool(data, "suppress", flag) && flag)
			state.Flags |= State::FLAG_SUPPRESS;
		utils::TryGetJsonString(data, "request_to_speak_timestamp",
			state.RequestToSpeakTimestamp);
		if (state.RequestToSpeakTimestamp.size() > 64)
			state.RequestToSpeakTimestamp.clear();
		return state;
	}

	// server.cfg "discord_expose_voice_token 1" opt-in (default off).
	// Read on every VOICE_SERVER_UPDATE so the safe default cannot
	// be latched on by an earlier config; the reader caches the
	// file content, so this is a short string scan.
	bool ExposeVoiceToken()
	{
		SampConfigReader *reader = SampConfigReader::Peek();
		if (reader == nullptr)
			return false;
		std::string value;
		if (!reader->GetVar("discord_expose_voice_token", value))
			return false;
		// First whitespace-separated token, lower-cased.
		std::string token;
		for (char const c : value)
		{
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
				break;
			token.push_back((c >= 'A' && c <= 'Z')
				? static_cast<char>(c - 'A' + 'a') : c);
		}
		return token == "1" || token == "true" || token == "yes"
			|| token == "on";
	}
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

			// Seed the snowflake voice-state cache (wave C4);
			// the constructor runs on the main thread.
			if (GuildManager::Peek() != nullptr
				&& utils::IsValidSnowflake(channel_id)
				&& utils::IsValidSnowflake(user_id))
				GuildManager::Peek()->NoteVoiceState(m_Id, user_id,
					VoiceStateFromJson(v, channel_id));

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

	// Wave C4 fields: string sets, explicit null clears, absent or
	// mistyped keeps the previous value (partial member payloads
	// such as GUILD_MEMBER_UPDATE omit most of these).
	auto update_nullable = [&data](const char *key, std::string &dest)
	{
		json const *value = utils::FindJsonValue(data, key);
		if (value == nullptr)
			return;
		if (value->is_null())
			dest.clear();
		else if (value->is_string() && value->get<std::string>().size() <= 128)
			dest = value->get<std::string>();
	};
	update_nullable("avatar", Avatar);
	update_nullable("banner", Banner);
	update_nullable("joined_at", JoinedAt);
	update_nullable("premium_since", PremiumSince);
	update_nullable("communication_disabled_until",
		CommunicationDisabledUntil);
	std::uint64_t flags = Flags;
	if (utils::TryGetJsonUInt(data, "flags", flags, flags))
		Flags = flags;
	bool flag = false;
	if (utils::TryGetJsonBool(data, "deaf", flag))
		Deaf = flag;
	if (utils::TryGetJsonBool(data, "mute", flag))
		Mute = flag;
	if (utils::TryGetJsonBool(data, "pending", flag))
		Pending = flag;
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

namespace
{
	// Nullable string field: string sets, explicit null clears,
	// absent/wrong type keeps the previous value.
	void UpdateNullableString(json const &data, const char *key,
		std::string &dest)
	{
		json const *value = utils::FindJsonValue(data, key);
		if (value == nullptr)
			return;
		if (value->is_null())
			dest.clear();
		else if (value->is_string())
			dest = value->get<std::string>();
	}

	void UpdateIntField(json const &data, const char *key, int &dest)
	{
		std::int64_t value = 0;
		if (utils::TryGetJsonInt(data, key, value)
			&& value >= -1000000 && value <= 1000000)
			dest = static_cast<int>(value);
	}

	void UpdateCountField(json const &data, const char *key, long long &dest)
	{
		std::int64_t value = 0;
		if (utils::TryGetJsonInt(data, key, value) && value >= 0)
			dest = static_cast<long long>(value);
	}

	void UpdateBoolField(json const &data, const char *key, bool &dest)
	{
		bool value = false;
		if (utils::TryGetJsonBool(data, key, value))
			dest = value;
	}
}

void Guild::Update(json const &data)
{
	utils::TryGetJsonString(data, "name", m_Name, m_Name);

	utils::TryGetJsonString(data, "owner_id", m_OwnerId, m_OwnerId);

	// Phase-2 fields. Every accessor is type-strict and leaves the
	// previous value alone when the field is absent (partial
	// GUILD_UPDATE / REST modify responses) or mistyped.
	UpdateNullableString(data, "description", m_Description);
	UpdateNullableString(data, "icon", m_Icon);
	UpdateNullableString(data, "banner", m_Banner);
	UpdateNullableString(data, "splash", m_Splash);
	UpdateNullableString(data, "discovery_splash", m_DiscoverySplash);
	UpdateNullableString(data, "vanity_url_code", m_VanityUrlCode);
	utils::TryGetJsonString(data, "preferred_locale",
		m_PreferredLocale, m_PreferredLocale);
	UpdateNullableString(data, "system_channel_id", m_SystemChannelId);
	UpdateNullableString(data, "rules_channel_id", m_RulesChannelId);
	UpdateNullableString(data, "public_updates_channel_id",
		m_PublicUpdatesChannelId);
	UpdateNullableString(data, "afk_channel_id", m_AfkChannelId);
	UpdateNullableString(data, "widget_channel_id", m_WidgetChannelId);
	UpdateIntField(data, "verification_level", m_VerificationLevel);
	UpdateIntField(data, "mfa_level", m_MfaLevel);
	UpdateIntField(data, "premium_tier", m_PremiumTier);
	UpdateIntField(data, "nsfw_level", m_NsfwLevel);
	UpdateIntField(data, "explicit_content_filter",
		m_ExplicitContentFilter);
	UpdateIntField(data, "default_message_notifications",
		m_DefaultMessageNotifications);
	UpdateIntField(data, "afk_timeout", m_AfkTimeout);
	UpdateIntField(data, "system_channel_flags", m_SystemChannelFlags);
	UpdateCountField(data, "member_count", m_MemberCount);
	UpdateCountField(data, "approximate_member_count",
		m_ApproximateMemberCount);
	UpdateCountField(data, "approximate_presence_count",
		m_ApproximatePresenceCount);
	UpdateBoolField(data, "widget_enabled", m_WidgetEnabled);
	UpdateBoolField(data, "premium_progress_bar_enabled",
		m_PremiumProgressBarEnabled);
	if (utils::IsValidJson(data, "features", json::value_t::array))
	{
		m_Features.clear();
		for (auto const &feature : data["features"])
			if (feature.is_string())
				m_Features.push_back(feature.get<std::string>());
	}
	if (utils::IsValidJson(data, "emojis", json::value_t::array))
		m_EmojiCount = data["emojis"].size();
	if (utils::IsValidJson(data, "stickers", json::value_t::array))
		m_StickerCount = data["stickers"].size();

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

Guild::Member const *Guild::FindMemberByUserId(UserId_t userid) const
{
	if (userid == INVALID_USER_ID)
		return nullptr;
	for (auto const &m : m_Members)
		if (m.UserId == userid)
			return &m;
	return nullptr;
}

namespace
{
	// Phase-2 dispatch helpers. Gateway payloads are validated and
	// reduced to plain strings/ints on the WebSocket thread; cache
	// mutation and the Pawn forward run on the main thread.
	bool GetSnowflakeField(json const &data, const char *key,
		Snowflake_t &dest)
	{
		return utils::TryGetJsonString(data, key, dest)
			&& utils::IsValidSnowflake(dest);
	}

	// Optional snowflake: absent/null -> empty, present but invalid
	// -> false (the whole event is dropped rather than forwarded
	// with a garbage id).
	bool GetOptionalSnowflakeField(json const &data, const char *key,
		Snowflake_t &dest)
	{
		dest.clear();
		json const *value = utils::FindJsonValue(data, key);
		if (value == nullptr || value->is_null())
			return true;
		return value->is_string()
			&& utils::IsValidSnowflake(dest = value->get<std::string>());
	}

	std::string GetOptionalStringField(json const &data, const char *key)
	{
		std::string dest;
		utils::TryGetJsonString(data, key, dest);
		if (dest.size() > 1024)
			dest.resize(1024);
		return dest;
	}

	int GetOptionalIntField(json const &data, const char *key, int fallback)
	{
		std::int64_t value = 0;
		if (utils::TryGetJsonInt(data, key, value)
			&& value >= -1000000000LL && value <= 1000000000LL)
			return static_cast<int>(value);
		return fallback;
	}

	void DispatchToMain(std::function<void()> &&func, const char *what)
	{
		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr || !dispatcher->Dispatch(std::move(func)))
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"{} dispatch dropped (dispatcher full/stopped)", what);
	}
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

		// Wave C4: full voice state for the snowflake cache,
		// extracted here so the dispatched lambda stays plain data.
		auto const voice_state = VoiceStateFromJson(data, channel_id);

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Dispatch([guild_id, user_id, channel_id,
			voice_state]() mutable
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || UserManager::Peek() == nullptr
				|| ChannelManager::Peek() == nullptr)
				return;
			// Cache first, even when guild/user/channel are not
			// in the object cache (the getters are snowflake-keyed).
			mgr->NoteVoiceState(guild_id, user_id, voice_state);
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
	// ------------------------------------------------------------------
	// Phase-2 guild-domain dispatch forwards. Parameters are typed
	// snowflake strings ("" when Discord omits the id) so they work
	// for guilds/users that are not in the object cache; see
	// src/inc/guild.inc.txt for the exact forward declarations.
	// ------------------------------------------------------------------

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_BAN_ADD,
		[](json const &data)
	{
		Snowflake_t guild_id, user_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, user_id, "user", "id")
			|| !utils::IsValidSnowflake(user_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"user.id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		std::string username;
		json user_json;
		if (utils::TryGetJsonObject(data, "user", user_json))
			utils::TryGetJsonString(user_json, "username", username);
		DispatchToMain([guild_id, user_id, username, user_json]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->NoteBanAdded(guild_id, user_id, "");
			// Cache the banned user so DCC_FindUserById keeps working
			// after the member object is gone.
			if (!user_json.empty() && UserManager::Peek() != nullptr)
				UserManager::Peek()->AddUser(user_json);
			// forward DCC_OnGuildBanAdd(const guild_id[], const user_id[], const username[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildBanAdd",
				guild_id.c_str(), user_id.c_str(), username.c_str());
		}, "GUILD_BAN_ADD");
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::GUILD_BAN_REMOVE,
		[](json const &data)
	{
		Snowflake_t guild_id, user_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::TryGetJsonValue(data, user_id, "user", "id")
			|| !utils::IsValidSnowflake(user_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"user.id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		std::string username;
		json user_json;
		if (utils::TryGetJsonObject(data, "user", user_json))
			utils::TryGetJsonString(user_json, "username", username);
		DispatchToMain([guild_id, user_id, username, user_json]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->NoteBanRemoved(guild_id, user_id);
			if (!user_json.empty() && UserManager::Peek() != nullptr)
				UserManager::Peek()->AddUser(user_json);
			// forward DCC_OnGuildBanRemove(const guild_id[], const user_id[], const username[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildBanRemove",
				guild_id.c_str(), user_id.c_str(), username.c_str());
		}, "GUILD_BAN_REMOVE");
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_INTEGRATIONS_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id))
			return;
		DispatchToMain([guild_id]()
		{
			// forward DCC_OnGuildIntegrationsUpdate(const guild_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnGuildIntegrationsUpdate", guild_id.c_str());
		}, "GUILD_INTEGRATIONS_UPDATE");
	});

	// INTEGRATION_CREATE / INTEGRATION_UPDATE carry the integration
	// object plus guild_id; INTEGRATION_DELETE carries only ids.
	auto const register_integration_event =
		[](WebSocket::Event event, const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			Snowflake_t guild_id, integration_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| !GetSnowflakeField(data, "id", integration_id))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"guild_id\" and \"id\" in \"{}\"",
					utils::DumpJsonForLog(data));
				return;
			}
			std::string const name = GetOptionalStringField(data, "name");
			std::string const type = GetOptionalStringField(data, "type");
			DispatchToMain([forward_name, guild_id, integration_id, name, type]()
			{
				// forward DCC_OnIntegrationCreate/Update(const guild_id[],
				//     const integration_id[], const name[], const type[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), integration_id.c_str(),
					name.c_str(), type.c_str());
			}, forward_name);
		});
	};
	register_integration_event(WebSocket::Event::INTEGRATION_CREATE,
		"DCC_OnIntegrationCreate");
	register_integration_event(WebSocket::Event::INTEGRATION_UPDATE,
		"DCC_OnIntegrationUpdate");

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::INTEGRATION_DELETE,
		[](json const &data)
	{
		Snowflake_t guild_id, integration_id, application_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "id", integration_id)
			|| !GetOptionalSnowflakeField(data, "application_id",
				application_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		DispatchToMain([guild_id, integration_id, application_id]()
		{
			// forward DCC_OnIntegrationDelete(const guild_id[],
			//     const integration_id[], const application_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnIntegrationDelete",
				guild_id.c_str(), integration_id.c_str(),
				application_id.c_str());
		}, "INTEGRATION_DELETE");
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::WEBHOOKS_UPDATE,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "channel_id", channel_id))
			return;
		DispatchToMain([guild_id, channel_id]()
		{
			// forward DCC_OnWebhooksUpdate(const guild_id[], const channel_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnWebhooksUpdate",
				guild_id.c_str(), channel_id.c_str());
		}, "WEBHOOKS_UPDATE");
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::INVITE_CREATE,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id, inviter_id;
		std::string code;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "channel_id", channel_id)
			|| !utils::TryGetJsonString(data, "code", code)
			|| code.empty() || code.size() > 64)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"channel_id\" and \"code\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		json inviter_json;
		if (utils::TryGetJsonObject(data, "inviter", inviter_json))
			utils::TryGetJsonString(inviter_json, "id", inviter_id);
		if (!inviter_id.empty() && !utils::IsValidSnowflake(inviter_id))
			inviter_id.clear();
		int const max_age = GetOptionalIntField(data, "max_age", 0);
		int const max_uses = GetOptionalIntField(data, "max_uses", 0);
		int const uses = GetOptionalIntField(data, "uses", 0);
		bool temporary = false;
		utils::TryGetJsonBool(data, "temporary", temporary);
		DispatchToMain([guild_id, channel_id, code, inviter_id,
			max_age, max_uses, uses, temporary]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			GuildManager::CachedInvite invite;
			invite.GuildId = guild_id;
			invite.ChannelId = channel_id;
			invite.InviterId = inviter_id;
			invite.Uses = uses;
			invite.MaxUses = max_uses;
			invite.MaxAge = max_age;
			invite.Temporary = temporary;
			mgr->NoteInviteCreated(code, invite);
			// forward DCC_OnInviteCreate(const guild_id[], const channel_id[],
			//     const code[], const inviter_id[], max_age, max_uses,
			//     bool:temporary, uses);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnInviteCreate",
				guild_id.c_str(), channel_id.c_str(), code.c_str(),
				inviter_id.c_str(), max_age, max_uses,
				temporary ? 1 : 0, uses);
		}, "INVITE_CREATE");
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::INVITE_DELETE,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id;
		std::string code;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "channel_id", channel_id)
			|| !utils::TryGetJsonString(data, "code", code)
			|| code.empty() || code.size() > 64)
			return;
		DispatchToMain([guild_id, channel_id, code]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->NoteInviteDeleted(code);
			// forward DCC_OnInviteDelete(const guild_id[],
			//     const channel_id[], const code[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnInviteDelete",
				guild_id.c_str(), channel_id.c_str(), code.c_str());
		}, "INVITE_DELETE");
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_AUDIT_LOG_ENTRY_CREATE, [](json const &data)
	{
		Snowflake_t guild_id, entry_id, user_id, target_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "id", entry_id)
			|| !GetOptionalSnowflakeField(data, "user_id", user_id)
			|| !GetOptionalSnowflakeField(data, "target_id", target_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"guild_id\" and \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		int const action_type = GetOptionalIntField(data, "action_type", -1);
		std::string const reason = GetOptionalStringField(data, "reason");
		DispatchToMain([guild_id, entry_id, user_id, action_type,
			target_id, reason]()
		{
			// forward DCC_OnGuildAuditLogEntryCreate(const guild_id[],
			//     const entry_id[], const user_id[], action_type,
			//     const target_id[], const reason[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnGuildAuditLogEntryCreate", guild_id.c_str(),
				entry_id.c_str(), user_id.c_str(), action_type,
				target_id.c_str(), reason.c_str());
		}, "GUILD_AUDIT_LOG_ENTRY_CREATE");
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_EMOJIS_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data, "emojis", json::value_t::array))
			return;
		int const emoji_count =
			static_cast<int>(data["emojis"].size());
		DispatchToMain([guild_id, emoji_count]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (guild)
				guild->SetEmojiCount(
					static_cast<std::size_t>(emoji_count));
			// forward DCC_OnGuildEmojisUpdate(const guild_id[], emoji_count);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnGuildEmojisUpdate",
				guild_id.c_str(), emoji_count);
		}, "GUILD_EMOJIS_UPDATE");
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_STICKERS_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data, "stickers", json::value_t::array))
			return;
		int const sticker_count =
			static_cast<int>(data["stickers"].size());
		DispatchToMain([guild_id, sticker_count]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (guild)
				guild->SetStickerCount(
					static_cast<std::size_t>(sticker_count));
			// forward DCC_OnGuildStickersUpdate(const guild_id[], sticker_count);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnGuildStickersUpdate", guild_id.c_str(),
				sticker_count);
		}, "GUILD_STICKERS_UPDATE");
	});

	// ------------------------------------------------------------------
	// Wave C4 voice dispatch. Signalling only: these forwards plus
	// DCC_UpdateVoiceState (op 4) are the boundary of this wave.
	// There is still no voice gateway / UDP / Opus transport, so a
	// gamemode cannot play or receive audio with these alone (see
	// the wave report). Parameters are snowflake strings ("" when
	// Discord omits the id), like the other phase-2 forwards.
	// ------------------------------------------------------------------

	// VOICE_SERVER_UPDATE {token, guild_id, endpoint}. The token is
	// a short-lived voice credential: discord.js exposes it to the
	// voice transport, but a Pawn gamemode has no transport, so by
	// default it is dropped on this thread and the forward receives
	// "". Only server.cfg "discord_expose_voice_token 1" passes it
	// through (for an external voice process the operator runs);
	// it is never cached and never logged. endpoint is "" when
	// Discord sends null (voice server gone / moving).
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::VOICE_SERVER_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id))
		{
			// No payload dump here: it contains the voice token.
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected snowflake \"guild_id\" in "
				"VOICE_SERVER_UPDATE");
			return;
		}
		std::string endpoint;
		json const *endpoint_json = utils::FindJsonValue(data, "endpoint");
		if (endpoint_json != nullptr && !endpoint_json->is_null())
		{
			if (!endpoint_json->is_string()
				|| endpoint_json->get<std::string>().size() > 255)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected string-or-null "
					"\"endpoint\" in VOICE_SERVER_UPDATE");
				return;
			}
			endpoint = endpoint_json->get<std::string>();
			for (unsigned char const c : endpoint)
				if (c <= 0x20 || c == 0x7F)
					endpoint.clear();
		}
		std::string token;
		if (ExposeVoiceToken())
		{
			utils::TryGetJsonString(data, "token", token);
			if (token.size() > 512)
				token.clear();
			for (unsigned char const c : token)
				if (c <= 0x20 || c == 0x7F)
					token.clear();
		}
		DispatchToMain([guild_id, endpoint, token]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			if (!guild_id.empty())
				mgr->NoteVoiceServer(guild_id, endpoint);
			// forward DCC_OnVoiceServerUpdate(const guild_id[],
			//     const endpoint[], const token[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnVoiceServerUpdate", guild_id.c_str(),
				endpoint.c_str(), token.c_str());
		}, "VOICE_SERVER_UPDATE");
	});

	// VOICE_CHANNEL_EFFECT_SEND {channel_id, guild_id, user_id,
	// emoji?, animation_type?, animation_id?, sound_id?,
	// sound_volume?}. Emoji reaction or soundboard sound in a
	// voice channel the bot is connected to. animation_* are -1
	// and sound_volume -1.0 when absent; emoji_id "" for a unicode
	// emoji (name carries the character) or no emoji.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::VOICE_CHANNEL_EFFECT_SEND,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id, user_id;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "channel_id", channel_id)
			|| !GetSnowflakeField(data, "user_id", user_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"channel_id\" and "
				"\"user_id\" in \"{}\"", utils::DumpJsonForLog(data));
			return;
		}
		std::string emoji_id, emoji_name;
		bool emoji_animated = false;
		json emoji_json;
		if (utils::TryGetJsonObject(data, "emoji", emoji_json))
		{
			// id is a snowflake string, or null for unicode emoji.
			utils::TryGetJsonString(emoji_json, "id", emoji_id);
			if (!emoji_id.empty()
				&& !utils::IsValidSnowflake(emoji_id))
				emoji_id.clear();
			emoji_name = GetOptionalStringField(emoji_json, "name");
			utils::TryGetJsonBool(emoji_json, "animated",
				emoji_animated);
		}
		int const animation_type =
			GetOptionalIntField(data, "animation_type", -1);
		int const animation_id =
			GetOptionalIntField(data, "animation_id", -1);
		// sound_id arrives as a snowflake string in current
		// payloads; accept an unsigned integer too.
		std::string sound_id;
		if (!utils::TryGetJsonString(data, "sound_id", sound_id))
		{
			std::uint64_t sound_value = 0;
			if (utils::TryGetJsonUInt(data, "sound_id", sound_value)
				&& sound_value != 0)
				sound_id = std::to_string(sound_value);
		}
		if (!sound_id.empty() && !utils::IsValidSnowflake(sound_id))
			sound_id.clear();
		double sound_volume = -1.0;
		utils::TryGetJsonDouble(data, "sound_volume", sound_volume,
			-1.0);
		if (!(sound_volume >= 0.0 && sound_volume <= 1.0))
			sound_volume = -1.0;
		DispatchToMain([guild_id, channel_id, user_id, emoji_id,
			emoji_name, emoji_animated, animation_type, animation_id,
			sound_id, sound_volume]()
		{
			// forward DCC_OnVoiceChannelEffectSend(
			//     const guild_id[], const channel_id[],
			//     const user_id[], const emoji_id[],
			//     const emoji_name[], bool:emoji_animated,
			//     animation_type, animation_id,
			//     const sound_id[], Float:sound_volume);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnVoiceChannelEffectSend", guild_id.c_str(),
				channel_id.c_str(), user_id.c_str(),
				emoji_id.c_str(), emoji_name.c_str(),
				emoji_animated ? 1 : 0, animation_type,
				animation_id, sound_id.c_str(),
				static_cast<float>(sound_volume));
		}, "VOICE_CHANNEL_EFFECT_SEND");
	});

	// VOICE_CHANNEL_STATUS_UPDATE {id, guild_id, status}. id is the
	// voice channel; status "" = cleared. Cached for
	// DCC_GetCachedVoiceChannelStatus.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::VOICE_CHANNEL_STATUS_UPDATE,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "id", channel_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected channel \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		// Voice channel statuses are short; cap like other strings.
		std::string status = GetOptionalStringField(data, "status");
		DispatchToMain([guild_id, channel_id, status]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->NoteVoiceChannelStatus(guild_id, channel_id, status);
			// forward DCC_OnVoiceChannelStatusUpdate(
			//     const guild_id[], const channel_id[],
			//     const status[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnVoiceChannelStatusUpdate", guild_id.c_str(),
				channel_id.c_str(), status.c_str());
		}, "VOICE_CHANNEL_STATUS_UPDATE");
	});

	// VOICE_CHANNEL_START_TIME_UPDATE {id, guild_id,
	// voice_start_time}. voice_start_time is forwarded as text:
	// Discord sends unix seconds (integer, as in CHANNEL_INFO) in
	// current payloads and an ISO8601 string in some client
	// libraries' models, so both shapes are accepted; "" = the
	// channel's voice session ended / field absent. Cached for
	// DCC_GetCachedVoiceChannelStartTime.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::VOICE_CHANNEL_START_TIME_UPDATE,
		[](json const &data)
	{
		Snowflake_t guild_id, channel_id;
		if (!GetOptionalSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "id", channel_id))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected channel \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
			return;
		}
		std::string start_time;
		json const *start_json =
			utils::FindJsonValue(data, "voice_start_time");
		if (start_json != nullptr && !start_json->is_null())
		{
			if (start_json->is_string())
			{
				start_time = start_json->get<std::string>();
				if (start_time.size() > 64)
					start_time.clear();
			}
			else if (start_json->is_number_unsigned()
				|| start_json->is_number_integer())
			{
				std::int64_t value = 0;
				if (utils::TryGetJsonInt(data, "voice_start_time",
						value) && value > 0)
					start_time = std::to_string(value);
			}
		}
		DispatchToMain([guild_id, channel_id, start_time]()
		{
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->NoteVoiceChannelStartTime(guild_id, channel_id,
				start_time);
			// forward DCC_OnVoiceChannelStartTimeUpdate(
			//     const guild_id[], const channel_id[],
			//     const voice_start_time[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnVoiceChannelStartTimeUpdate",
				guild_id.c_str(), channel_id.c_str(),
				start_time.c_str());
		}, "VOICE_CHANNEL_START_TIME_UPDATE");
	});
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
	m_Bans.erase(guild->GetId());
	m_VoiceServers.erase(guild->GetId());
	m_VoiceStates.erase(guild->GetId());
	for (auto it = m_VoiceChannels.begin();
		it != m_VoiceChannels.end(); )
	{
		if (it->second.GuildId == guild->GetId())
			it = m_VoiceChannels.erase(it);
		else
			++it;
	}
	for (auto it = m_Invites.begin(); it != m_Invites.end(); )
	{
		if (it->second.GuildId == guild->GetId())
			it = m_Invites.erase(it);
		else
			++it;
	}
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


// ---------------------------------------------------------------------------
// Ban/invite caches (main thread only). Caps keep a hostile or buggy
// gateway stream from growing them without bound; eviction drops an
// arbitrary oldest-ish entry (unordered_map begin) rather than failing.
// ---------------------------------------------------------------------------
namespace
{
	constexpr std::size_t kMaxCachedBansPerGuild = 10000;
	constexpr std::size_t kMaxCachedBanGuilds = 1000;
	constexpr std::size_t kMaxCachedInvites = 10000;
}

void GuildManager::NoteBanAdded(Snowflake_t const &guild_id,
	Snowflake_t const &user_id, std::string const &reason)
{
	if (!utils::IsValidSnowflake(guild_id)
		|| !utils::IsValidSnowflake(user_id))
		return;
	if (m_Bans.find(guild_id) == m_Bans.end()
		&& m_Bans.size() >= kMaxCachedBanGuilds)
		m_Bans.erase(m_Bans.begin());
	auto &guild_bans = m_Bans[guild_id];
	if (guild_bans.find(user_id) == guild_bans.end()
		&& guild_bans.size() >= kMaxCachedBansPerGuild)
		guild_bans.erase(guild_bans.begin());
	guild_bans[user_id] = reason.size() > 512
		? reason.substr(0, 512) : reason;
}

void GuildManager::NoteBanRemoved(Snowflake_t const &guild_id,
	Snowflake_t const &user_id)
{
	auto const it = m_Bans.find(guild_id);
	if (it == m_Bans.end())
		return;
	it->second.erase(user_id);
	if (it->second.empty())
		m_Bans.erase(it);
}

void GuildManager::ReplaceGuildBans(Snowflake_t const &guild_id,
	std::unordered_map<Snowflake_t, std::string> bans)
{
	if (!utils::IsValidSnowflake(guild_id))
		return;
	if (bans.empty())
	{
		m_Bans.erase(guild_id);
		return;
	}
	while (bans.size() > kMaxCachedBansPerGuild)
		bans.erase(bans.begin());
	if (m_Bans.find(guild_id) == m_Bans.end()
		&& m_Bans.size() >= kMaxCachedBanGuilds)
		m_Bans.erase(m_Bans.begin());
	m_Bans[guild_id] = std::move(bans);
}

bool GuildManager::IsUserBanned(Snowflake_t const &guild_id,
	Snowflake_t const &user_id) const
{
	auto const it = m_Bans.find(guild_id);
	return it != m_Bans.end() && it->second.count(user_id) == 1;
}

std::size_t GuildManager::GetCachedBanCount(
	Snowflake_t const &guild_id) const
{
	auto const it = m_Bans.find(guild_id);
	return it == m_Bans.end() ? 0 : it->second.size();
}

void GuildManager::NoteInviteCreated(std::string const &code,
	CachedInvite invite)
{
	if (code.empty() || code.size() > 64)
		return;
	if (m_Invites.find(code) == m_Invites.end()
		&& m_Invites.size() >= kMaxCachedInvites)
		m_Invites.erase(m_Invites.begin());
	m_Invites[code] = std::move(invite);
}

void GuildManager::NoteInviteDeleted(std::string const &code)
{
	m_Invites.erase(code);
}

std::size_t GuildManager::GetCachedInviteCount() const
{
	return m_Invites.size();
}

GuildManager::CachedInvite const *GuildManager::FindCachedInvite(
	std::string const &code) const
{
	auto const it = m_Invites.find(code);
	return it == m_Invites.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------------------
// Voice caches (wave C4, main thread only). Same bounded-eviction
// approach as the ban/invite caches above. The voice token is never
// stored here (see Guild.hpp).
// ---------------------------------------------------------------------------
namespace
{
	constexpr std::size_t kMaxCachedVoiceGuilds = 1000;
	constexpr std::size_t kMaxCachedVoiceChannels = 10000;
	constexpr std::size_t kMaxCachedVoiceStatesPerGuild = 10000;
}

void GuildManager::NoteVoiceServer(Snowflake_t const &guild_id,
	std::string const &endpoint)
{
	if (!utils::IsValidSnowflake(guild_id) || endpoint.size() > 255)
		return;
	if (m_VoiceServers.find(guild_id) == m_VoiceServers.end()
		&& m_VoiceServers.size() >= kMaxCachedVoiceGuilds)
		m_VoiceServers.erase(m_VoiceServers.begin());
	m_VoiceServers[guild_id].Endpoint = endpoint;
}

GuildManager::CachedVoiceServer const *
GuildManager::FindCachedVoiceServer(Snowflake_t const &guild_id) const
{
	auto const it = m_VoiceServers.find(guild_id);
	return it == m_VoiceServers.end() ? nullptr : &it->second;
}

void GuildManager::NoteVoiceChannelStatus(Snowflake_t const &guild_id,
	Snowflake_t const &channel_id, std::string const &status)
{
	if (!utils::IsValidSnowflake(channel_id) || status.size() > 1024)
		return;
	if (m_VoiceChannels.find(channel_id) == m_VoiceChannels.end()
		&& m_VoiceChannels.size() >= kMaxCachedVoiceChannels)
		m_VoiceChannels.erase(m_VoiceChannels.begin());
	auto &entry = m_VoiceChannels[channel_id];
	if (!guild_id.empty())
		entry.GuildId = guild_id;
	entry.Status = status;
	entry.StatusKnown = true;
}

void GuildManager::NoteVoiceChannelStartTime(
	Snowflake_t const &guild_id, Snowflake_t const &channel_id,
	std::string const &start_time)
{
	if (!utils::IsValidSnowflake(channel_id)
		|| start_time.size() > 64)
		return;
	if (m_VoiceChannels.find(channel_id) == m_VoiceChannels.end()
		&& m_VoiceChannels.size() >= kMaxCachedVoiceChannels)
		m_VoiceChannels.erase(m_VoiceChannels.begin());
	auto &entry = m_VoiceChannels[channel_id];
	if (!guild_id.empty())
		entry.GuildId = guild_id;
	entry.VoiceStartTime = start_time;
	entry.VoiceStartTimeKnown = true;
}

GuildManager::CachedVoiceChannel const *
GuildManager::FindCachedVoiceChannel(
	Snowflake_t const &channel_id) const
{
	auto const it = m_VoiceChannels.find(channel_id);
	return it == m_VoiceChannels.end() ? nullptr : &it->second;
}

void GuildManager::NoteVoiceState(Snowflake_t const &guild_id,
	Snowflake_t const &user_id, CachedVoiceState state)
{
	if (!utils::IsValidSnowflake(guild_id)
		|| !utils::IsValidSnowflake(user_id))
		return;
	if (!state.ChannelId.empty()
		&& !utils::IsValidSnowflake(state.ChannelId))
		state.ChannelId.clear();
	if (m_VoiceStates.find(guild_id) == m_VoiceStates.end()
		&& m_VoiceStates.size() >= kMaxCachedVoiceGuilds)
		m_VoiceStates.erase(m_VoiceStates.begin());
	auto &guild_states = m_VoiceStates[guild_id];
	if (guild_states.find(user_id) == guild_states.end()
		&& guild_states.size() >= kMaxCachedVoiceStatesPerGuild)
		guild_states.erase(guild_states.begin());
	guild_states[user_id] = std::move(state);
}

GuildManager::CachedVoiceState const *
GuildManager::FindCachedVoiceState(Snowflake_t const &guild_id,
	Snowflake_t const &user_id) const
{
	auto const guild_it = m_VoiceStates.find(guild_id);
	if (guild_it == m_VoiceStates.end())
		return nullptr;
	auto const it = guild_it->second.find(user_id);
	return it == guild_it->second.end() ? nullptr : &it->second;
}
