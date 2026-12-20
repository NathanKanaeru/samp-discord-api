#pragma once

#include "Singleton.hpp"
#include "types.hpp"
#include "Callback.hpp"
#include <vector>

#include <string>
#include <atomic>
#include <map>
#include <unordered_map>

#include <json.hpp>

#undef SendMessage // Windows at its finest


using json = nlohmann::json;


class Channel
{
	friend class ChannelManager;
public:
	enum class Type : unsigned int
	{
		GUILD_TEXT = 0,
		DM = 1,
		GUILD_VOICE = 2,
		GROUP_DM = 3,
		GUILD_CATEGORY = 4,
		GUILD_NEWS = 5, // pre-rename name of GUILD_ANNOUNCEMENT
		GUILD_ANNOUNCEMENT = 5,
		GUILD_STORE = 6, // removed by Discord; value kept for old data
		// 7, 8 and 9 are unassigned upstream.
		ANNOUNCEMENT_THREAD = 10,
		PUBLIC_THREAD = 11,
		PRIVATE_THREAD = 12,
		GUILD_STAGE_VOICE = 13,
		GUILD_DIRECTORY = 14,
		GUILD_FORUM = 15,
		GUILD_MEDIA = 16
		// Unknown future values are still stored as their raw value
		// cast to Type, so DCC_GetChannelType keeps returning the
		// wire value; Channel.cpp treats every non-DM type as a
		// guild channel.
	};

public:
	Channel(ChannelId_t pawn_id, json const &data, GuildId_t guild_id);
	Channel(ChannelId_t pawn_id, Snowflake_t channel_id, Type type);
	~Channel() = default;

private:
	const ChannelId_t m_PawnId;

	Snowflake_t m_Id;

	GuildId_t m_GuildId = INVALID_GUILD_ID;

	// Default-initialised so a Channel built from invalid JSON never
	// carries an indeterminate type (audit-threading #7). Such an
	// object also has m_Valid == false and ChannelManager refuses to
	// put it in the cache at all (see AddChannel), so Find* can never
	// hand a half-built channel to a native.
	Type m_Type = Type::GUILD_TEXT;
	bool m_Valid = false;

	std::string
		m_Name,
		m_Topic;

	int m_Position = -1;
	bool m_IsNsfw = false;

	// Mutable: GetParentId() resolves the pawn id lazily from
	// m_ParentSnowflake, because a thread/forum post can be cached
	// before its parent channel (guild channel order in GUILD_CREATE
	// is not guaranteed, and REST thread creates race the gateway).
	// Main thread only, like the rest of the cache.
	mutable ChannelId_t m_ParentId = INVALID_CHANNEL_ID;
	Snowflake_t m_ParentSnowflake;

	// Phase-2 channel fields (thread/forum/stage/voice). -1 / empty
	// means "not seen in any payload yet", never a Discord default:
	// getters must not invent e.g. a bitrate Discord did not send.
	int m_Bitrate = -1;
	int m_UserLimit = -1;
	int m_RateLimitPerUser = -1;
	int m_Flags = -1;
	int m_DefaultAutoArchiveDuration = -1;
	int m_DefaultThreadRateLimitPerUser = -1;
	int m_DefaultSortOrder = -1;
	int m_DefaultForumLayout = -1;
	// Thread metadata (thread_metadata object).
	bool m_IsArchived = false;
	bool m_IsLocked = false;
	bool m_IsInvitable = false;
	int m_AutoArchiveDuration = -1;
	Snowflake_t m_OwnerId;
	Snowflake_t m_LastMessageId;
	int m_MemberCount = -1;
	int m_MessageCount = -1;
	std::vector<Snowflake_t> m_AppliedTags;
	// Stage instance state for GUILD_STAGE_VOICE channels, filled
	// from STAGE_INSTANCE_* dispatches and stage-instance REST
	// responses (the channel object itself carries neither field).
	std::string m_StageTopic;
	int m_StagePrivacyLevel = -1;

public:
	inline ChannelId_t GetPawnId() const
	{
		return m_PawnId;
	}
	inline Snowflake_t const &GetId() const
	{
		return m_Id;
	}
	inline Type GetType() const
	{
		return m_Type;
	}
	inline GuildId_t GetGuildId() const
	{
		return m_GuildId;
	}
	inline std::string const &GetName() const
	{
		return m_Name;
	}
	inline std::string const &GetTopic() const
	{
		return m_Topic;
	}
	inline int GetPosition() const
	{
		return m_Position;
	}
	inline bool IsNsfw() const
	{
		return m_IsNsfw;
	}
	// Defined in Channel.cpp: resolves (and caches) the parent pawn
	// id from m_ParentSnowflake on first use after the parent lands
	// in the cache. INVALID_CHANNEL_ID when there is no parent or
	// the parent is not cached (yet); GetParentSnowflake() still
	// tells the caller which parent Discord reported.
	ChannelId_t GetParentId() const;
	inline Snowflake_t const &GetParentSnowflake() const
	{
		return m_ParentSnowflake;
	}
	inline bool IsValid() const
	{
		return m_Valid;
	}
	inline bool IsThread() const
	{
		return m_Type == Type::ANNOUNCEMENT_THREAD
			|| m_Type == Type::PUBLIC_THREAD
			|| m_Type == Type::PRIVATE_THREAD;
	}
	inline int GetBitrate() const { return m_Bitrate; }
	inline int GetUserLimit() const { return m_UserLimit; }
	inline int GetRateLimitPerUser() const { return m_RateLimitPerUser; }
	inline int GetFlags() const { return m_Flags; }
	inline int GetDefaultAutoArchiveDuration() const
	{
		return m_DefaultAutoArchiveDuration;
	}
	inline int GetDefaultThreadRateLimitPerUser() const
	{
		return m_DefaultThreadRateLimitPerUser;
	}
	inline int GetDefaultSortOrder() const { return m_DefaultSortOrder; }
	inline int GetDefaultForumLayout() const { return m_DefaultForumLayout; }
	inline bool IsArchived() const { return m_IsArchived; }
	inline bool IsLocked() const { return m_IsLocked; }
	inline bool IsInvitable() const { return m_IsInvitable; }
	inline int GetAutoArchiveDuration() const { return m_AutoArchiveDuration; }
	inline Snowflake_t const &GetOwnerId() const { return m_OwnerId; }
	inline Snowflake_t const &GetLastMessageId() const { return m_LastMessageId; }
	inline int GetMemberCount() const { return m_MemberCount; }
	inline int GetMessageCount() const { return m_MessageCount; }
	inline std::vector<Snowflake_t> const &GetAppliedTags() const
	{
		return m_AppliedTags;
	}
	inline std::string const &GetStageTopic() const { return m_StageTopic; }
	inline int GetStagePrivacyLevel() const { return m_StagePrivacyLevel; }

	void SendMessage(std::string &&msg, pawn_cb::Callback_t &&cb, EmbedId_t embed = INVALID_EMBED_ID, std::vector<ActionRowId_t> const &rows = {});
	void SendEmbeddedMessage(const Embed_t & embed, std::string&& msg, pawn_cb::Callback_t&& cb);
	void SetChannelName(std::string const &name);
	void SetChannelTopic(std::string const &topic);
	void SetChannelPosition(int const position);
	void SetChannelNsfw(bool const is_nsfw);
	void SetChannelParentCategory(Channel_t const &parent);
	void DeleteChannel();
	// Merge a (partial or full) channel object into the cache entry:
	// only fields present in `data` change, explicit JSON null clears
	// topic/parent_id/last_message_id. Main thread only.
	void Update(json const &data);
	void UpdateParentChannel(Snowflake_t const &parent_id);
	// Stage-instance payload fields; empty topic / negative privacy
	// level clears the cached stage state (instance deleted).
	void UpdateStageInstance(std::string const &topic, int privacy_level);
};


// Cache ownership/threading (audit-threading #2): m_Channels and
// m_ChannelIndex are only ever touched on the main SA-MP/open.mp
// thread. HTTP/WebSocket callbacks in Channel.cpp parse on their own
// thread and Dispatch() the cache mutation + Pawn callback to the
// main thread; natives already run there. No mutex is taken here on
// purpose: Find* returns a reference into the map, so locking inside
// the manager could not make cross-thread use safe anyway.
class ChannelManager : public Singleton<ChannelManager>
{
	friend class Singleton<ChannelManager>;
private:
	ChannelManager() = default;
	~ChannelManager() = default;

private:
	const unsigned int m_InitValue = 1;
	std::atomic<unsigned int> m_Initialized{ 0 };

	std::map<ChannelId_t, Channel_t> m_Channels; //PAWN channel-id to actual channel map
	// Secondary index snowflake -> pawn id for O(1) FindChannelById
	// (audit-threading #15). Kept in sync on every insert/erase;
	// channels are de-duplicated by snowflake in AddChannel, so one
	// entry per snowflake is enough.
	std::unordered_map<Snowflake_t, ChannelId_t> m_ChannelIndex;
	// Monotonic pawn-id allocation (audit-threading #12): ids are not
	// reused until the counter wraps past INT32_MAX, so a stale
	// DCC_Channel held by a gamemode cannot silently point at a
	// different channel, and allocation is O(1) amortised instead of
	// a scan from 1 on every insert.
	ChannelId_t m_NextChannelId = 1;
	ChannelId_t m_CreatedChannelId = INVALID_CHANNEL_ID;

	ChannelId_t AllocateChannelId();
	bool EraseChannel(ChannelId_t id);

public:
	void Initialize();
	bool IsInitialized();

	bool CreateGuildChannel(Guild_t const &guild,
		std::string const &name, Channel::Type type, pawn_cb::Callback_t &&callback);
	ChannelId_t GetCreatedGuildChannelId() const
	{
		return m_CreatedChannelId;
	}
	void SetCreatedGuildChannelId(ChannelId_t id)
	{
		m_CreatedChannelId = id;
	}

	ChannelId_t AddChannel(json const &data, GuildId_t guild_id = 0);
	ChannelId_t AddDMChannel(json const & data);
	// AddChannel, but an already-cached channel is refreshed from
	// `data` (Update + guild backfill/registration) instead of being
	// returned untouched. REST responses (fetch/modify/thread
	// create/archived lists) and THREAD_* dispatches use this so the
	// cache never serves pre-request field values in the callback.
	// Main thread only. INVALID_CHANNEL_ID on invalid JSON.
	ChannelId_t UpsertChannel(json const &data, GuildId_t guild_id = 0);
	// Erase from the cache and from the owning guild's channel list.
	// Main thread only; false when the pawn id is not cached (a
	// forward may have removed it already).
	bool RemoveCachedChannel(ChannelId_t id);
	// THREAD_LIST_SYNC pruning: drop cached threads of `guild_id`
	// that Discord did not list. When `channel_ids` is non-empty
	// only threads whose parent is in it are candidates (partial
	// sync); empty means the sync covered the whole guild. No
	// forwards are fired for pruned threads. Main thread only.
	void PruneSyncedThreads(GuildId_t guild_id,
		std::vector<Snowflake_t> const &channel_ids,
		std::vector<Snowflake_t> const &keep_thread_ids);

	void DeleteChannel(json const &data);

	Channel_t const &FindChannel(ChannelId_t id);
	Channel_t const &FindChannelByName(std::string const &name);
	Channel_t const &FindChannelById(Snowflake_t const &sfid);
};
