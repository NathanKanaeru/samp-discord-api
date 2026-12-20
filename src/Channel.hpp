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
		GUILD_NEWS = 5,
		GUILD_STORE = 6
		// Discord also sends 10-16 (threads/stage/directory/forum/media).
		// They are stored as their raw value cast to Type, exactly as
		// before, so DCC_GetChannelType keeps returning the wire value;
		// Channel.cpp treats every non-DM type as a guild channel.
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

	ChannelId_t m_ParentId = INVALID_CHANNEL_ID;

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
	inline ChannelId_t GetParentId() const
	{
		return m_ParentId;
	}
	inline bool IsValid() const
	{
		return m_Valid;
	}

	void SendMessage(std::string &&msg, pawn_cb::Callback_t &&cb, EmbedId_t embed = INVALID_EMBED_ID, std::vector<ActionRowId_t> const &rows = {});
	void SendEmbeddedMessage(const Embed_t & embed, std::string&& msg, pawn_cb::Callback_t&& cb);
	void SetChannelName(std::string const &name);
	void SetChannelTopic(std::string const &topic);
	void SetChannelPosition(int const position);
	void SetChannelNsfw(bool const is_nsfw);
	void SetChannelParentCategory(Channel_t const &parent);
	void DeleteChannel();
	void Update(json const &data);
	void UpdateParentChannel(Snowflake_t const &parent_id);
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

	void DeleteChannel(json const &data);

	Channel_t const &FindChannel(ChannelId_t id);
	Channel_t const &FindChannelByName(std::string const &name);
	Channel_t const &FindChannelById(Snowflake_t const &sfid);
};
