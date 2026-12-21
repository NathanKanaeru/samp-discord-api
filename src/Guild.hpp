#pragma once

#include "Singleton.hpp"
#include "types.hpp"
#include "Callback.hpp"

#include <string>
#include <atomic>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <deque>
#include <mutex>

#include <json.hpp>


using json = nlohmann::json;

// ---------------------------------------------------------------------------
// CDN URL builders (wave C4). Pure string construction, no request is
// sent and existence of the asset is not checked. Shared by the guild
// and member native slices (both include this header) so the format /
// size validation rules live in exactly one place.
//
// Rules (Discord CDN docs):
//  * base https://cdn.discordapp.com, except GIF stickers which live
//    on https://media.discordapp.net;
//  * format "" = auto: a hash starting with "a_" is animated and
//    yields .gif, anything else .png. Explicit formats: "png",
//    "jpg", "webp", "gif" (plus "json" for Lottie stickers, handled
//    by the sticker native, not here). An explicit "webp" URL for an
//    animated hash gets ?animated=true, without which Discord serves
//    a static frame;
//  * size 0 = no ?size= parameter; otherwise it must be a power of
//    two between 16 and 4096;
//  * ids must be valid snowflakes and hashes [A-Za-z0-9_] (1..128
//    chars), so a crafted hash cannot inject path segments or a
//    query string into the URL.
// Every function returns false (out untouched) on invalid input.
// ---------------------------------------------------------------------------
namespace dcc_cdn
{
	bool IsValidImageHash(std::string const &hash);
	bool IsValidCdnSize(int size);
	bool IsAnimatedHash(std::string const &hash);

	// path is the CDN path without extension, e.g.
	// "icons/<guild_id>/<icon_hash>"; animated_hash decides the auto
	// format / animated=true and may be empty (emoji/sticker, where
	// the caller passes animated explicitly).
	bool BuildImageUrl(std::string &out, std::string const &path,
		std::string const &animated_hash, std::string const &format,
		int size, bool animated = false);

	// Default avatar index: migrated accounts (discriminator "" or
	// "0") use (user_id >> 22) % 6, legacy accounts discriminator % 5.
	// Returns -1 on invalid input.
	int DefaultAvatarIndex(std::string const &user_id,
		std::string const &discriminator);
	bool BuildDefaultAvatarUrl(std::string &out,
		std::string const &user_id, std::string const &discriminator);
}

class Guild
{
public:
	struct Member
	{
		enum class PresenceStatus
		{
			INVALID = 0,
			ONLINE = 1,
			IDLE = 2,
			DO_NOT_DISTURB = 3,
			OFFLINE = 4
		};

		UserId_t UserId = INVALID_USER_ID;
		std::string Nickname;
		std::vector<RoleId_t> Roles;
		PresenceStatus Status = PresenceStatus::INVALID;
		ChannelId_t VoiceChannel = INVALID_CHANNEL_ID;
		// Wave C4 member fields. Empty string = absent/null in the
		// last member payload; Flags is the DCC_MEMBER_FLAG_*
		// bitfield. Filled by Update() from GUILD_CREATE members,
		// GUILD_MEMBER_ADD/UPDATE, GUILD_MEMBERS_CHUNK and the member
		// REST cache hook (all funnel through Member::Update).
		std::string Avatar; // per-guild avatar hash
		std::string Banner; // per-guild banner hash
		std::string JoinedAt; // ISO8601
		std::string PremiumSince; // ISO8601, boosting since
		std::string CommunicationDisabledUntil; // ISO8601 timeout end
		unsigned long long int Flags = 0;
		bool Deaf = false;
		bool Mute = false;
		bool Pending = false; // membership screening not passed yet


		void Update(json const &data);
		void UpdatePresence(std::string const &status);
		void UpdateVoiceChannel(ChannelId_t const &channel);

		inline ChannelId_t const &GetVoiceChannel() const
		{
			return VoiceChannel;
		}
	};

public:
	Guild(GuildId_t pawn_id, json const &data);
	~Guild() = default;

private:
	const GuildId_t m_PawnId;

	Snowflake_t m_Id;

	std::string
		m_Name;

	Snowflake_t m_OwnerId;

	// Phase-2 guild fields (additive cache; empty/-1 = unknown or
	// absent in the last payload). Filled by Update() from
	// GUILD_CREATE / GUILD_UPDATE and by the typed REST natives in
	// natives_guild.cpp when they fetch/modify a cached guild.
	// Main thread only, like the rest of the cache.
	std::string m_Description;
	std::string m_Icon;
	std::string m_Banner;
	std::string m_Splash;
	std::string m_DiscoverySplash;
	std::string m_VanityUrlCode;
	std::string m_PreferredLocale;
	Snowflake_t m_SystemChannelId;
	Snowflake_t m_RulesChannelId;
	Snowflake_t m_PublicUpdatesChannelId;
	Snowflake_t m_AfkChannelId;
	Snowflake_t m_WidgetChannelId;
	int m_VerificationLevel = -1;
	int m_MfaLevel = -1;
	int m_PremiumTier = -1;
	int m_NsfwLevel = -1;
	int m_ExplicitContentFilter = -1;
	int m_DefaultMessageNotifications = -1;
	int m_AfkTimeout = -1;
	int m_SystemChannelFlags = -1;
	long long m_MemberCount = -1;
	long long m_ApproximateMemberCount = -1;
	long long m_ApproximatePresenceCount = -1;
	bool m_WidgetEnabled = false;
	bool m_PremiumProgressBarEnabled = false;
	std::vector<std::string> m_Features;
	std::size_t m_EmojiCount = 0;
	std::size_t m_StickerCount = 0;

	std::vector<RoleId_t> m_Roles;
	std::vector<ChannelId_t> m_Channels;
	std::vector<Member> m_Members;
	std::unordered_set<UserId_t> m_MembersSet;

private:

public:
	inline GuildId_t GetPawnId() const
	{
		return m_PawnId;
	}
	inline Snowflake_t const &GetId() const
	{
		return m_Id;
	}
	inline std::string const &GetName() const
	{
		return m_Name;
	}
	inline Snowflake_t const &GetOwnerId() const
	{
		return m_OwnerId;
	}
	inline decltype(m_Roles) const &GetRoles() const
	{
		return m_Roles;
	}
	inline decltype(m_Members) const &GetMembers() const
	{
		return m_Members;
	}
	inline decltype(m_Channels) const &GetChannels() const
	{
		return m_Channels;
	}
	inline std::string const &GetDescription() const { return m_Description; }
	inline std::string const &GetIcon() const { return m_Icon; }
	inline std::string const &GetBanner() const { return m_Banner; }
	inline std::string const &GetSplash() const { return m_Splash; }
	inline std::string const &GetDiscoverySplash() const
	{
		return m_DiscoverySplash;
	}
	inline bool HasFeature(std::string const &feature) const
	{
		for (auto const &existing : m_Features)
			if (existing == feature)
				return true;
		return false;
	}
	inline std::string const &GetVanityUrlCode() const { return m_VanityUrlCode; }
	inline std::string const &GetPreferredLocale() const { return m_PreferredLocale; }
	inline Snowflake_t const &GetSystemChannelId() const { return m_SystemChannelId; }
	inline Snowflake_t const &GetRulesChannelId() const { return m_RulesChannelId; }
	inline Snowflake_t const &GetPublicUpdatesChannelId() const { return m_PublicUpdatesChannelId; }
	inline Snowflake_t const &GetAfkChannelId() const { return m_AfkChannelId; }
	inline Snowflake_t const &GetWidgetChannelId() const { return m_WidgetChannelId; }
	inline int GetVerificationLevel() const { return m_VerificationLevel; }
	inline int GetMfaLevel() const { return m_MfaLevel; }
	inline int GetPremiumTier() const { return m_PremiumTier; }
	inline int GetNsfwLevel() const { return m_NsfwLevel; }
	inline int GetExplicitContentFilter() const { return m_ExplicitContentFilter; }
	inline int GetDefaultMessageNotifications() const { return m_DefaultMessageNotifications; }
	inline int GetAfkTimeout() const { return m_AfkTimeout; }
	inline int GetSystemChannelFlags() const { return m_SystemChannelFlags; }
	inline long long GetMemberCount() const { return m_MemberCount; }
	inline long long GetApproximateMemberCount() const { return m_ApproximateMemberCount; }
	inline long long GetApproximatePresenceCount() const { return m_ApproximatePresenceCount; }
	inline bool IsWidgetEnabled() const { return m_WidgetEnabled; }
	inline bool IsPremiumProgressBarEnabled() const { return m_PremiumProgressBarEnabled; }
	inline std::vector<std::string> const &GetFeatures() const { return m_Features; }
	inline std::size_t GetEmojiCount() const { return m_EmojiCount; }
	inline std::size_t GetStickerCount() const { return m_StickerCount; }
	// GUILD_EMOJIS_UPDATE / GUILD_STICKERS_UPDATE carry the full
	// replacement array; only the count is cached (the emoji/sticker
	// objects themselves belong to their own domain slice).
	inline void SetEmojiCount(std::size_t count) { m_EmojiCount = count; }
	inline void SetStickerCount(std::size_t count) { m_StickerCount = count; }

	inline void AddChannel(ChannelId_t id)
	{
		if (id == INVALID_CHANNEL_ID)
			return;
		for (auto const existing : m_Channels)
			if (existing == id)
				return;
		m_Channels.push_back(id);
	}
	inline void RemoveChannel(ChannelId_t id)
	{
		for (auto it = m_Channels.begin(); it != m_Channels.end(); it++)
		{
			if (*it == id)
			{
				m_Channels.erase(it);
				break;
			}
		}
	}

	inline void AddMember(Member &&member)
	{
		if (member.UserId == INVALID_USER_ID)
			return;
		if (m_MembersSet.count(member.UserId) == 1)
			return;
		m_MembersSet.insert(member.UserId);
		m_Members.push_back(std::move(member));
	}
	inline void RemoveMember(UserId_t userid)
	{
		for (auto it = m_Members.begin(); it != m_Members.end(); it++)
		{
			if ((*it).UserId == userid)
			{
				m_Members.erase(it);
				m_MembersSet.erase(userid);
				break;
			}
		}
	}
	void UpdateMember(UserId_t userid, json const &data);
	void UpdateMemberPresence(UserId_t userid, std::string const &status);	
	void UpdateMemberVoiceChannel(UserId_t user_id, ChannelId_t const &channel);

	inline void AddRole(RoleId_t id)
	{
		if (id == INVALID_ROLE_ID)
			return;
		for (auto const existing : m_Roles)
			if (existing == id)
				return;
		m_Roles.push_back(id);
	}
	inline void RemoveRole(RoleId_t id)
	{
		for (auto it = m_Roles.begin(); it != m_Roles.end(); it++)
		{
			if (*it == id)
			{
				m_Roles.erase(it);
				break;
			}
		}
	}

	void Update(json const &data);

	void SetGuildName(std::string const &name);

	void SetMemberNickname(User_t const &user, std::string const &nickname);
	void SetMemberVoiceChannel(User_t const &user, Snowflake_t const &channel_id);
	void AddMemberRole(User_t const &user, Role_t const &role);
	void RemoveMemberRole(User_t const &user, Role_t const &role);
	void KickMember(User_t const &user);
	void CreateMemberBan(User_t const &user, std::string const &reason);
	void RemoveMemberBan(User_t const &user);
	const Member& FindMember(Snowflake_t const& member);
	// nullptr when the user is not a cached member of this guild.
	Member const *FindMemberByUserId(UserId_t userid) const;

	void SetRolePosition(Role_t const &role, int position);
	void SetRoleName(Role_t const &role, std::string const &name);
	void SetRolePermissions(Role_t const &role, unsigned long long permissions);
	void SetRoleColor(Role_t const &role, unsigned int color);
	void SetRoleHoist(Role_t const &role, bool hoist);
	void SetRoleMentionable(Role_t const &role, bool mentionable);
	void DeleteRole(Role_t const &role);
};


class GuildManager : public Singleton<GuildManager>
{
	friend class Singleton<GuildManager>;
private:
	GuildManager() = default;
	~GuildManager() = default;

private:
	std::atomic<unsigned int>
		m_InitValue{ 1 },
		m_Initialized{ 0 };
	std::atomic<bool> m_IsInitialized{ false };

	std::map<GuildId_t, Guild_t> m_Guilds; //PAWN guild-id to actual guild map
	// Secondary index snowflake -> PAWN id for FindGuildById
	// (audit-threading #15). Kept in sync by AddGuild/DeleteGuild;
	// only touched on the main thread like m_Guilds.
	std::unordered_map<Snowflake_t, GuildId_t> m_GuildIndex;
	// Monotonic PAWN id source (audit-threading #12): ids are not
	// reused until the counter wraps past the positive cell range.
	GuildId_t m_NextGuildId = 1;
	RoleId_t m_CreatedRoleId = INVALID_ROLE_ID;

	std::atomic<bool> m_HandlersRegistered{ false };
	// GUILD_CREATE payloads that arrived before initialization
	// finished. The WebSocket thread only enqueues here (mutex);
	// the cache mutation itself happens in
	// DrainPendingGuildCreates() on the main thread (via
	// PawnDispatcher, or via IsInitialized() while Load() blocks
	// the main thread before ProcessTick starts).
	std::deque<json> m_PendingGuildCreates;
	std::mutex m_PendingMutex;
	std::mutex m_DrainMutex;

	// Phase-2 ban/invite caches, keyed by snowflake string so they
	// also work for guilds/users that are not in the object cache.
	// Main thread only (gateway handlers Dispatch() before touching
	// them; REST hooks run on the main thread too). Bounded: see
	// the caps in Guild.cpp.
	std::unordered_map<Snowflake_t,
		std::unordered_map<Snowflake_t, std::string>> m_Bans; // guild -> user -> reason
public:
	struct CachedInvite
	{
		Snowflake_t GuildId;
		Snowflake_t ChannelId;
		Snowflake_t InviterId;
		int Uses = 0;
		int MaxUses = 0;
		int MaxAge = 0;
		bool Temporary = false;
	};
private:
	std::unordered_map<std::string, CachedInvite> m_Invites; // code -> invite

	// Wave C4 voice caches, keyed by snowflake so they also work
	// for guilds/channels/users outside the object cache. Main
	// thread only, bounded by the caps in Guild.cpp.
	//
	// The VOICE_SERVER_UPDATE token is deliberately NOT cached:
	// it is a short-lived voice credential and only ever reaches
	// Pawn through the DCC_OnVoiceServerUpdate forward when the
	// operator opted in with server.cfg
	// "discord_expose_voice_token 1" (default: token is "").
	// The endpoint alone cannot join voice.
public:
	struct CachedVoiceServer
	{
		std::string Endpoint; // "" = Discord sent null (no server)
	};
	struct CachedVoiceChannel
	{
		Snowflake_t GuildId; // "" when the event carried none
		std::string Status;
		bool StatusKnown = false;
		std::string VoiceStartTime; // as sent: unix seconds or ISO8601
		bool VoiceStartTimeKnown = false;
	};
	// DCC_VOICE_STATE_* bit values (src/inc/guild.inc.txt).
	struct CachedVoiceState
	{
		static constexpr int FLAG_MUTE = 1 << 0;
		static constexpr int FLAG_DEAF = 1 << 1;
		static constexpr int FLAG_SELF_MUTE = 1 << 2;
		static constexpr int FLAG_SELF_DEAF = 1 << 3;
		static constexpr int FLAG_SELF_STREAM = 1 << 4;
		static constexpr int FLAG_SELF_VIDEO = 1 << 5;
		static constexpr int FLAG_SUPPRESS = 1 << 6;
		Snowflake_t ChannelId; // "" = not in a voice channel
		int Flags = 0;
		std::string RequestToSpeakTimestamp; // "" = none
	};
private:
	std::unordered_map<Snowflake_t, CachedVoiceServer> m_VoiceServers;
	std::unordered_map<Snowflake_t, CachedVoiceChannel> m_VoiceChannels;
	// guild_id -> user_id -> state
	std::unordered_map<Snowflake_t,
		std::unordered_map<Snowflake_t, CachedVoiceState>> m_VoiceStates;

private:
	GuildId_t AddGuild(json const &data);
	void DeleteGuild(Guild_t const &guild);
	void DrainPendingGuildCreates();
	GuildId_t AllocateGuildId();

public:
	void Initialize();
	bool IsInitialized();

	bool CreateGuildRole(Guild_t const &guild,
		std::string const &name, pawn_cb::Callback_t &&callback);
	RoleId_t GetCreatedRoleChannelId() const
	{
		return m_CreatedRoleId;
	}
	std::vector<GuildId_t> GetAllGuildIds() const;

	std::vector<GuildId_t> const GetGuilds()
	{
		std::vector<GuildId_t> tmp;
		for (const auto& i : m_Guilds)
		{
			tmp.push_back(i.first);
		}
		return tmp;
	}
	Guild_t const &FindGuild(GuildId_t id);
	Guild_t const &FindGuildByName(std::string const &name);
	Guild_t const &FindGuildById(Snowflake_t const &sfid);

	// Ban/invite cache accessors (main thread only, see above).
	void NoteBanAdded(Snowflake_t const &guild_id,
		Snowflake_t const &user_id, std::string const &reason);
	void NoteBanRemoved(Snowflake_t const &guild_id,
		Snowflake_t const &user_id);
	// Replace one guild's ban set from a GET /guilds/{id}/bans page.
	// Only call with a complete list (no before/after paging), or
	// the cache would forget bans outside the page.
	void ReplaceGuildBans(Snowflake_t const &guild_id,
		std::unordered_map<Snowflake_t, std::string> bans);
	bool IsUserBanned(Snowflake_t const &guild_id,
		Snowflake_t const &user_id) const;
	std::size_t GetCachedBanCount(Snowflake_t const &guild_id) const;
	void NoteInviteCreated(std::string const &code, CachedInvite invite);
	void NoteInviteDeleted(std::string const &code);
	std::size_t GetCachedInviteCount() const;
	CachedInvite const *FindCachedInvite(std::string const &code) const;

	// Voice cache accessors (main thread only, see above).
	void NoteVoiceServer(Snowflake_t const &guild_id,
		std::string const &endpoint);
	CachedVoiceServer const *FindCachedVoiceServer(
		Snowflake_t const &guild_id) const;
	void NoteVoiceChannelStatus(Snowflake_t const &guild_id,
		Snowflake_t const &channel_id, std::string const &status);
	void NoteVoiceChannelStartTime(Snowflake_t const &guild_id,
		Snowflake_t const &channel_id, std::string const &start_time);
	CachedVoiceChannel const *FindCachedVoiceChannel(
		Snowflake_t const &channel_id) const;
	void NoteVoiceState(Snowflake_t const &guild_id,
		Snowflake_t const &user_id, CachedVoiceState state);
	CachedVoiceState const *FindCachedVoiceState(
		Snowflake_t const &guild_id, Snowflake_t const &user_id) const;
};