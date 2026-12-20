#include "Channel.hpp"
#include "Message.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "Guild.hpp"
#include "utils.hpp"
#include "Embed.hpp"
#include "Component.hpp"

#include "fmt/format.h"

#include <limits>
#include <utility>


namespace
{
// RAII for the m_CreatedChannelId slot (audit-threading #14): saves
// the previous value and restores it on scope exit -- including when
// the Pawn callback triggers another callback synchronously or an
// exception escapes Execute() -- instead of blindly resetting to
// INVALID and clobbering an outer callback's slot.
struct ScopedCreatedChannelId
{
	ChannelId_t m_Previous;
	explicit ScopedCreatedChannelId(ChannelId_t id) :
		m_Previous(ChannelManager::Get()->GetCreatedGuildChannelId())
	{
		ChannelManager::Get()->SetCreatedGuildChannelId(id);
	}
	~ScopedCreatedChannelId()
	{
		ChannelManager::Get()->SetCreatedGuildChannelId(m_Previous);
	}
	ScopedCreatedChannelId(ScopedCreatedChannelId const &) = delete;
	ScopedCreatedChannelId &operator=(ScopedCreatedChannelId const &) = delete;
};

// Same for the created-message slot, used by the SendMessage paths
// below (the slot itself lives in MessageManager).
struct ScopedCreatedMessageId
{
	MessageId_t m_Previous;
	explicit ScopedCreatedMessageId(MessageId_t id) :
		m_Previous(MessageManager::Get()->GetCreatedMessageId())
	{
		MessageManager::Get()->SetCreatedMessageId(id);
	}
	~ScopedCreatedMessageId()
	{
		MessageManager::Get()->SetCreatedMessageId(m_Previous);
	}
	ScopedCreatedMessageId(ScopedCreatedMessageId const &) = delete;
	ScopedCreatedMessageId &operator=(ScopedCreatedMessageId const &) = delete;
};

// HTTP response log without dumping the full body and without paying
// for redaction/truncation when DEBUG is off (audit-threading
// #15/#16). Runs on the HTTP thread; Logger is thread-safe.
void LogHttpResponse(char const *what, Http::Response const &response)
{
	if (!Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::DEBUG))
		return;
	Logger::Get()->Log(samplog_LogLevel::DEBUG,
		"{}: status {}; body: {}; add: {}", what, response.status,
		utils::TruncateForLog(utils::RedactSecrets(response.body)),
		utils::TruncateForLog(response.additional_data));
}

// Shared tail of SendMessage/SendEmbeddedMessage. Runs on the HTTP
// thread: it only parses (safely) and Dispatch()es; the cache
// mutation and the Pawn callback run on the main thread
// (audit-threading #2). The callback is ALWAYS scheduled -- on
// failure (non-2xx, status 0, unparseable body, invalid message
// JSON) with DCC_GetCreatedMessage() == INVALID_MESSAGE_ID -- so a
// gamemode waiting for "message sent" is never left hanging
// (audit-threading #13).
void DispatchSendMessageResult(pawn_cb::Callback_t cb, Http::Response response)
{
	LogHttpResponse("channel message create response", response);

	json msg_json;
	bool ok = response.status / 100 == 2;
	if (ok)
	{
		msg_json = utils::ParseJsonSafe(response.body);
		ok = !msg_json.is_discarded() && msg_json.is_object();
	}
	if (!ok)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"channel message create failed: status {}", response.status);
	}

	// Move the parsed JSON into the dispatch instead of deep-copying
	// it (audit-threading #15); on failure an empty object is moved
	// and Create() is skipped entirely.
	PawnDispatcher::Get()->Dispatch([cb, ok, msg_json = std::move(msg_json)]() mutable
	{
		MessageId_t msg = INVALID_MESSAGE_ID;
		if (ok)
			msg = MessageManager::Get()->Create(msg_json);

		{
			ScopedCreatedMessageId slot(msg);
			cb->Execute();
		}
		// The callback may have deleted the message itself
		// (DCC_DeleteInternalMessage) or made it persistent; check
		// before dereferencing (audit-threading #9).
		if (msg != INVALID_MESSAGE_ID)
		{
			Message_t const &created = MessageManager::Get()->Find(msg);
			if (created && !created->Persistent())
				MessageManager::Get()->Delete(msg);
		}
	});
}

// --- Thread / stage-instance gateway handlers (phase 2) -----------
// All of these run on the WebSocket thread, copy the payload once,
// and Dispatch() the cache mutation + typed forward to the main
// thread, exactly like CHANNEL_CREATE above. Threads and stage
// channels live in the same Channel cache as every other channel
// (types 10-13), so DCC_FindChannelById / DCC_GetChannelType /
// DCC_SendChannelMessage work on them unchanged.

Snowflake_t JsonSnowflake(json const &data, const char *key)
{
	Snowflake_t value;
	utils::TryGetJsonValue(data, value, key);
	return value;
}

// THREAD_CREATE / THREAD_UPDATE: payload is a full channel object.
void DispatchThreadUpsert(json const &data, const char *forward_name)
{
	json payload = data;
	PawnDispatcher::Get()->Dispatch(
		[payload = std::move(payload), forward_name]() mutable
	{
		ChannelId_t const channel_id =
			ChannelManager::Get()->UpsertChannel(payload);
		if (channel_id == INVALID_CHANNEL_ID)
			return;
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, forward_name, channel_id);
	});
}

// THREAD_DELETE: payload is partial ({id, guild_id, parent_id,
// type}). The forward runs while the thread is still cached (an
// uncached thread is synthesised from the partial payload first, so
// the gamemode always gets a usable DCC_Channel), then the cache
// entry is erased. DCC_OnChannelDelete is NOT fired for threads.
void DispatchThreadDelete(json const &data)
{
	Snowflake_t const sfid = JsonSnowflake(data, "id");
	if (sfid.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"THREAD_DELETE without channel id");
		return;
	}
	json payload = data;
	PawnDispatcher::Get()->Dispatch(
		[sfid, payload = std::move(payload)]() mutable
	{
		ChannelId_t channel_id = INVALID_CHANNEL_ID;
		Channel_t const &cached =
			ChannelManager::Get()->FindChannelById(sfid);
		if (cached)
			channel_id = cached->GetPawnId();
		else
			channel_id = ChannelManager::Get()->AddChannel(payload);
		if (channel_id == INVALID_CHANNEL_ID)
			return;

		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnThreadDelete", channel_id);

		// The forward may have removed it already.
		ChannelManager::Get()->RemoveCachedChannel(channel_id);
	});
}

// THREAD_LIST_SYNC: {guild_id, channel_ids?, threads[], members[]}.
// Every listed thread is upserted; cached threads Discord no longer
// lists for the synced channels are pruned (see PruneSyncedThreads).
void DispatchThreadListSync(json const &data)
{
	json payload = data;
	PawnDispatcher::Get()->Dispatch([payload = std::move(payload)]() mutable
	{
		Snowflake_t const guild_sfid = JsonSnowflake(payload, "guild_id");
		GuildId_t guild_id = INVALID_GUILD_ID;
		if (!guild_sfid.empty())
		{
			Guild_t const &guild =
				GuildManager::Get()->FindGuildById(guild_sfid);
			if (guild)
				guild_id = guild->GetPawnId();
		}

		std::vector<Snowflake_t> channel_ids;
		if (json const *ids = utils::FindJsonValue(payload, "channel_ids"))
		{
			if (ids->is_array())
			{
				for (auto const &id : *ids)
				{
					if (id.is_string())
						channel_ids.push_back(id.get<std::string>());
				}
			}
		}

		std::vector<Snowflake_t> thread_ids;
		int thread_count = 0;
		if (json const *threads = utils::FindJsonValue(payload, "threads"))
		{
			if (threads->is_array())
			{
				for (auto const &thread : *threads)
				{
					if (!thread.is_object())
						continue;
					Snowflake_t const sfid = JsonSnowflake(thread, "id");
					if (ChannelManager::Get()->UpsertChannel(thread, guild_id)
						!= INVALID_CHANNEL_ID)
					{
						++thread_count;
						if (!sfid.empty())
							thread_ids.push_back(sfid);
					}
				}
			}
		}

		int member_count = 0;
		if (json const *members = utils::FindJsonValue(payload, "members"))
		{
			if (members->is_array())
				member_count = static_cast<int>(members->size());
		}

		if (guild_id != INVALID_GUILD_ID)
		{
			ChannelManager::Get()->PruneSyncedThreads(
				guild_id, channel_ids, thread_ids);
		}

		// forward DCC_OnThreadListSync(DCC_Guild:guild, thread_count, member_count);
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnThreadListSync",
			guild_id, thread_count, member_count);
	});
}

// THREAD_MEMBER_UPDATE: a thread-member object ({id = thread id,
// user_id, join_timestamp, flags, guild_id?}). The thread itself is
// not synthesised (its type is unknown here); an uncached thread is
// reported as DCC_INVALID_CHANNEL with the user id still delivered.
void DispatchThreadMemberUpdate(json const &data)
{
	Snowflake_t const thread_sfid = JsonSnowflake(data, "id");
	Snowflake_t const user_id = JsonSnowflake(data, "user_id");
	int flags = 0;
	utils::TryGetJsonValue(data, flags, "flags");
	if (thread_sfid.empty() || user_id.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"THREAD_MEMBER_UPDATE without thread/user id");
		return;
	}
	PawnDispatcher::Get()->Dispatch([thread_sfid, user_id, flags]()
	{
		ChannelId_t channel_id = INVALID_CHANNEL_ID;
		Channel_t const &channel =
			ChannelManager::Get()->FindChannelById(thread_sfid);
		if (channel)
			channel_id = channel->GetPawnId();

		// forward DCC_OnThreadMemberUpdate(DCC_Channel:thread,
		//     const user_id[], flags);
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnThreadMemberUpdate",
			channel_id, user_id.c_str(), flags);
	});
}

// THREAD_MEMBERS_UPDATE: {id, guild_id, member_count,
// added_members?, removed_member_ids?}.
void DispatchThreadMembersUpdate(json const &data)
{
	Snowflake_t const thread_sfid = JsonSnowflake(data, "id");
	if (thread_sfid.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"THREAD_MEMBERS_UPDATE without thread id");
		return;
	}
	int member_count = -1;
	utils::TryGetJsonValue(data, member_count, "member_count");
	int added_count = 0;
	int removed_count = 0;
	if (json const *added = utils::FindJsonValue(data, "added_members"))
	{
		if (added->is_array())
			added_count = static_cast<int>(added->size());
	}
	if (json const *removed =
			utils::FindJsonValue(data, "removed_member_ids"))
	{
		if (removed->is_array())
			removed_count = static_cast<int>(removed->size());
	}
	PawnDispatcher::Get()->Dispatch(
		[thread_sfid, member_count, added_count, removed_count]()
	{
		ChannelId_t channel_id = INVALID_CHANNEL_ID;
		Channel_t const &channel =
			ChannelManager::Get()->FindChannelById(thread_sfid);
		if (channel)
		{
			channel_id = channel->GetPawnId();
			if (member_count >= 0)
				channel->Update(json{{"member_count", member_count}});
		}

		// forward DCC_OnThreadMembersUpdate(DCC_Channel:thread,
		//     member_count, added_count, removed_count);
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnThreadMembersUpdate",
			channel_id, member_count, added_count, removed_count);
	});
}

// STAGE_INSTANCE_CREATE / UPDATE / DELETE: payload is a stage
// instance ({id, guild_id, channel_id, topic, privacy_level, ...}),
// not a channel. The stage channel is ensured in the cache (type
// 13, synthesised when CHANNEL_CREATE has not landed yet) and the
// instance topic/privacy are stored on it; on delete the stored
// state is cleared after the forward, the channel itself stays.
void DispatchStageInstance(json const &data, const char *forward_name,
	bool deleted)
{
	Snowflake_t const channel_sfid = JsonSnowflake(data, "channel_id");
	if (channel_sfid.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"stage instance event without channel_id");
		return;
	}
	Snowflake_t const guild_sfid = JsonSnowflake(data, "guild_id");
	std::string topic;
	utils::TryGetJsonValue(data, topic, "topic");
	int privacy_level = -1;
	utils::TryGetJsonValue(data, privacy_level, "privacy_level");

	PawnDispatcher::Get()->Dispatch(
		[channel_sfid, guild_sfid, topic, privacy_level, forward_name, deleted]()
	{
		ChannelId_t channel_id = INVALID_CHANNEL_ID;
		Channel_t const &cached =
			ChannelManager::Get()->FindChannelById(channel_sfid);
		if (cached)
		{
			channel_id = cached->GetPawnId();
			if (cached->GetType() != Channel::Type::GUILD_STAGE_VOICE)
			{
				cached->Update(json{
					{"type", static_cast<int>(Channel::Type::GUILD_STAGE_VOICE)},
					{"guild_id", guild_sfid}});
			}
		}
		else
		{
			json synth = json{
				{"id", channel_sfid},
				{"type", static_cast<int>(Channel::Type::GUILD_STAGE_VOICE)}};
			if (!guild_sfid.empty())
				synth["guild_id"] = guild_sfid;
			channel_id = ChannelManager::Get()->AddChannel(synth);
		}
		if (channel_id == INVALID_CHANNEL_ID)
			return;

		Channel_t const &channel =
			ChannelManager::Get()->FindChannel(channel_id);
		if (channel && !deleted)
			channel->UpdateStageInstance(topic, privacy_level);

		// forward DCC_OnStageInstanceCreate(DCC_Channel:channel,
		//     const topic[], privacy_level); (Update/Delete likewise)
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, forward_name,
			channel_id, topic.c_str(), privacy_level);

		if (deleted)
		{
			// Re-find: the forward may have removed the channel.
			Channel_t const &after =
				ChannelManager::Get()->FindChannel(channel_id);
			if (after)
				after->UpdateStageInstance(std::string(), -1);
		}
	});
}
} // namespace


#undef SendMessage // Windows at its finest


Channel::Channel(ChannelId_t pawn_id, json const &data, GuildId_t guild_id) :
	m_PawnId(pawn_id)
{
	std::underlying_type<Type>::type type;
	if (!utils::TryGetJsonValue(data, type, "type")
		|| !utils::TryGetJsonValue(data, m_Id, "id")
		|| m_Id.empty())
	{
		// m_Valid stays false; AddChannel refuses to cache this
		// object, so no half-built channel reaches a native.
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"type\" and \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
		return;
	}

	m_Type = static_cast<Type>(type);
	m_Valid = true;
	// Every non-DM type is a guild channel, including the newer
	// thread/stage/forum types (10-16) that the old three-type check
	// left with no guild and no name/topic.
	if (m_Type != Type::DM && m_Type != Type::GROUP_DM)
	{
		if (guild_id != 0)
		{
			m_GuildId = guild_id;
		}
		else
		{
			std::string guild_id_str;
			if (utils::TryGetJsonValue(data, guild_id_str, "guild_id")
				&& !guild_id_str.empty())
			{
				Guild_t const &guild = GuildManager::Get()->FindGuildById(guild_id_str);
				if (guild)
				{
					m_GuildId = guild->GetPawnId();
					guild->AddChannel(pawn_id);
				}
				else
				{
					// CHANNEL_CREATE can arrive before its guild is
					// cached. Keep the channel (FindChannelById must
					// work) with an invalid guild instead of
					// dereferencing an empty Guild_t
					// (audit-threading #9).
					Logger::Get()->Log(samplog_LogLevel::WARNING,
						"channel '{}' belongs to uncached guild '{}'; "
						"caching it without a guild", m_Id, guild_id_str);
				}
			}
			else if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"guild_id\" in \"{}\"",
					utils::DumpJsonForLog(data));
			}
		}
		Update(data);
	}
}

Channel::Channel(ChannelId_t pawn_id, Snowflake_t channel_id, Type type) :
	m_PawnId(pawn_id),
	m_Id(channel_id),
	m_Type(type),
	m_Valid(!channel_id.empty())
{
}

void Channel::Update(json const &data)
{
	if (!data.is_object())
		return;

	// Type can change in place (text <-> announcement, and a stage
	// channel synthesised from a stage-instance payload starts life
	// as type 13 before CHANNEL_CREATE confirms it).
	std::underlying_type<Type>::type type;
	if (utils::TryGetJsonValue(data, type, "type"))
		m_Type = static_cast<Type>(type);

	utils::TryGetJsonValue(data, m_Name, "name");
	// Explicit null clears the topic; TryGetJsonValue alone would
	// keep the stale value forever.
	if (json const *topic = utils::FindJsonValue(data, "topic"))
	{
		if (topic->is_null())
			m_Topic.clear();
		else
			utils::TryGetJsonValue(data, m_Topic, "topic");
	}
	utils::TryGetJsonValue(data, m_Position, "position");
	utils::TryGetJsonValue(data, m_IsNsfw, "nsfw");
	utils::TryGetJsonValue(data, m_Bitrate, "bitrate");
	utils::TryGetJsonValue(data, m_UserLimit, "user_limit");
	utils::TryGetJsonValue(data, m_RateLimitPerUser, "rate_limit_per_user");
	utils::TryGetJsonValue(data, m_Flags, "flags");
	utils::TryGetJsonValue(data, m_DefaultAutoArchiveDuration,
		"default_auto_archive_duration");
	utils::TryGetJsonValue(data, m_DefaultThreadRateLimitPerUser,
		"default_thread_rate_limit_per_user");
	utils::TryGetJsonValue(data, m_DefaultSortOrder, "default_sort_order");
	utils::TryGetJsonValue(data, m_DefaultForumLayout, "default_forum_layout");
	utils::TryGetJsonValue(data, m_OwnerId, "owner_id");
	utils::TryGetJsonValue(data, m_MemberCount, "member_count");
	utils::TryGetJsonValue(data, m_MessageCount, "message_count");
	if (json const *last = utils::FindJsonValue(data, "last_message_id"))
	{
		if (last->is_null())
			m_LastMessageId.clear();
		else
			utils::TryGetJsonValue(data, m_LastMessageId, "last_message_id");
	}
	if (json const *parent = utils::FindJsonValue(data, "parent_id"))
	{
		if (parent->is_null())
			UpdateParentChannel(Snowflake_t());
		else
		{
			Snowflake_t parent_id;
			if (utils::TryGetJsonValue(data, parent_id, "parent_id"))
				UpdateParentChannel(parent_id);
		}
	}
	if (json const *meta = utils::FindJsonValue(data, "thread_metadata"))
	{
		if (meta->is_object())
		{
			utils::TryGetJsonValue(*meta, m_IsArchived, "archived");
			utils::TryGetJsonValue(*meta, m_IsLocked, "locked");
			utils::TryGetJsonValue(*meta, m_IsInvitable, "invitable");
			utils::TryGetJsonValue(*meta, m_AutoArchiveDuration,
				"auto_archive_duration");
		}
	}
	if (json const *tags = utils::FindJsonValue(data, "applied_tags"))
	{
		if (tags->is_array())
		{
			std::vector<Snowflake_t> parsed;
			for (auto const &tag : *tags)
			{
				if (tag.is_string())
					parsed.push_back(tag.get<std::string>());
			}
			m_AppliedTags = std::move(parsed);
		}
	}

	// Guild backfill: a channel cached before its guild (gateway
	// race, REST fetch of an uncached channel, synthesised stage
	// channel) joins the guild as soon as a payload names a guild
	// that is cached by then. Guild::AddChannel de-duplicates.
	if (m_GuildId == INVALID_GUILD_ID
		&& m_Type != Type::DM && m_Type != Type::GROUP_DM)
	{
		std::string guild_id_str;
		if (utils::TryGetJsonValue(data, guild_id_str, "guild_id")
			&& !guild_id_str.empty())
		{
			Guild_t const &guild = GuildManager::Get()->FindGuildById(guild_id_str);
			if (guild)
			{
				m_GuildId = guild->GetPawnId();
				guild->AddChannel(m_PawnId);
			}
		}
	}
}

void Channel::UpdateParentChannel(Snowflake_t const &parent_id)
{
	m_ParentSnowflake = parent_id;
	m_ParentId = INVALID_CHANNEL_ID;
	if (parent_id.empty())
		return;

	// Not an error when the parent is not cached yet: the snowflake
	// is kept and GetParentId() resolves it lazily. (The old code
	// logged an error and dropped the parent entirely.)
	Channel_t const &channel = ChannelManager::Get()->FindChannelById(parent_id);
	if (channel)
		m_ParentId = channel->GetPawnId();
}

ChannelId_t Channel::GetParentId() const
{
	if (m_ParentId == INVALID_CHANNEL_ID && !m_ParentSnowflake.empty())
	{
		Channel_t const &channel =
			ChannelManager::Get()->FindChannelById(m_ParentSnowflake);
		if (channel)
			m_ParentId = channel->GetPawnId();
	}
	return m_ParentId;
}

void Channel::UpdateStageInstance(std::string const &topic, int privacy_level)
{
	m_StageTopic = topic;
	m_StagePrivacyLevel = privacy_level;
}

void Channel::SendMessage(std::string &&msg, pawn_cb::Callback_t &&cb, EmbedId_t embedid, std::vector<ActionRowId_t> const &rows)
{
	json data = json::object();
	if (!msg.empty())
	{
		data["content"] = std::move(msg);
	}

	if (embedid != INVALID_EMBED_ID)
	{
		auto const& embed = EmbedManager::Get()->FindEmbed(embedid);
		if (embed)
		{
			json e = json::object({
				{ "title", embed->GetTitle() },
				{ "description", embed->GetDescription() },
				{ "url", embed->GetUrl() },
				{ "timestamp", embed->GetTimestamp() },
				{ "color", embed->GetColor() },
				{ "footer", {
					{"text", embed->GetFooterText()},
					{"icon_url", embed->GetFooterIconUrl()},
				} },
				{ "thumbnail", json::object() },
				{ "image", json::object() }
				});

			if (!embed->GetThumbnailUrl().empty())
				e["thumbnail"]["url"] = embed->GetThumbnailUrl();

			if (!embed->GetImageUrl().empty())
				e["image"]["url"] = embed->GetImageUrl();

			if (embed->GetFields().size())
			{
				json field_array = json::array();
				for (const auto& i : embed->GetFields())
				{
					field_array.push_back({
						{"name", i._name},
						{"value", i._value},
						{"inline", i._inline_}
						});
				}
				e["fields"] = field_array;
			}
			data["embeds"] = { e };
		}
	}

	if (!rows.empty())
	{
		json components = json::array();
		for (auto row_id : rows)
		{
			auto const& row = ComponentManager::Get()->FindActionRow(row_id);
			if (row)
				components.push_back(row->ToJson());
		}
		data["components"] = components;
	}

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Http::ResponseCb_t response_cb;
	if (cb)
	{
		response_cb = [cb](Http::Response response)
		{
			DispatchSendMessageResult(cb, std::move(response));
		};
	}

	Network::Get()->Http().Post(fmt::format("/channels/{:s}/messages", GetId()), json_str,
		std::move(response_cb));
}

void Channel::SetChannelName(std::string const &name)
{
	json data = {
		{ "name", name }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}", GetId()), json_str);
}

void Channel::SetChannelTopic(std::string const &topic)
{
	json data = {
		{ "topic", topic }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}", GetId()), json_str);
}

void Channel::SetChannelPosition(int const position)
{
	json data = {
		{ "position", position }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}", GetId()), json_str);
}

void Channel::SetChannelNsfw(bool const is_nsfw)
{
	json data = {
		{ "nsfw", is_nsfw }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}", GetId()), json_str);
}

void Channel::SetChannelParentCategory(Channel_t const &parent)
{
	if (!parent || parent->GetType() != Type::GUILD_CATEGORY)
		return;

	json data = {
		{ "parent_id", parent->GetId() }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}", GetId()), json_str);
}

void Channel::DeleteChannel()
{
	Network::Get()->Http().Delete(fmt::format("/channels/{:s}", GetId()));
}

void Channel::SendEmbeddedMessage(const Embed_t & embed, std::string&& msg, pawn_cb::Callback_t&& cb)
{
	json data = {
		{ "embeds", { json::object() } }
	};
	if (!msg.empty())
	{
		data["content"] = std::move(msg);
	}

	data["embeds"][0] = json::object({
		{ "title", embed->GetTitle() },
		{ "description", embed->GetDescription() },
		{ "url", embed->GetUrl() },
		{ "timestamp", embed->GetTimestamp() },
		{ "color", embed->GetColor() },
		{ "footer", {
			{"text", embed->GetFooterText()},
			{"icon_url", embed->GetFooterIconUrl()},
		} },
		{ "thumbnail", json::object() },
		{ "image", json::object() }
	});

	if (!embed->GetThumbnailUrl().empty())
	{
		data["embeds"][0]["thumbnail"]["url"] = embed->GetThumbnailUrl();
	}

	if (!embed->GetImageUrl().empty())
	{
		data["embeds"][0]["image"]["url"] = embed->GetImageUrl();
	}

	// Add fields (if any).
	if (embed->GetFields().size())
	{
		json field_array = json::array();
		for (const auto& i : embed->GetFields())
		{
			field_array.push_back({
				{"name", i._name},
				{"value", i._value},
				{"inline", i._inline_}
			});
		}
		data["embeds"][0]["fields"] = field_array;
	}

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Http::ResponseCb_t response_cb;
	if (cb)
	{
		response_cb = [cb](Http::Response response)
		{
			DispatchSendMessageResult(cb, std::move(response));
		};
	}

	Network::Get()->Http().Post(fmt::format("/channels/{:s}/messages", GetId()), json_str,
		std::move(response_cb));
}

void ChannelManager::Initialize()
{
	assert(m_Initialized != m_InitValue);

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::CHANNEL_CREATE, [](json const &data)
	{
		// One copy out of the handler argument (the signature is
		// json const&), then moved into the dispatch -- previously
		// the capture deep-copied it a second time
		// (audit-threading #15). Cache mutation + forward stay on
		// the main thread, in the original order.
		json payload = data;
		PawnDispatcher::Get()->Dispatch([payload = std::move(payload)]() mutable
		{
			json const &data = payload;
			auto const channel_id = ChannelManager::Get()->AddChannel(data);
			if (channel_id == INVALID_CHANNEL_ID)
				return;

			// forward DCC_OnChannelCreate(DCC_Channel:channel);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnChannelCreate", channel_id);
		});
	});
	
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::CHANNEL_UPDATE, [](json const &data)
	{
		// Extract the id on the WebSocket thread; only the fields
		// Update()/UpdateParentChannel() read travel to the main
		// thread, moved rather than deep-copied per capture.
		Snowflake_t sfid;
		if (!utils::TryGetJsonValue(data, sfid, "id") || sfid.empty())
		{
			if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"invalid JSON: expected \"id\" in \"{}\"",
					utils::DumpJsonForLog(data));
			return;
		}
		json payload = data;
		PawnDispatcher::Get()->Dispatch([sfid, payload = std::move(payload)]() mutable
		{
			json const &data = payload;

			// Upsert, not update-only: a thread/forum/stage channel
			// whose CHANNEL_CREATE was missed (or that only ever
			// existed via REST) must still enter the cache with its
			// real type instead of being dropped as "not cached".
			// Update() merges parent_id/thread_metadata/etc.
			ChannelId_t const channel_id =
				ChannelManager::Get()->UpsertChannel(data);
			if (channel_id == INVALID_CHANNEL_ID)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"can't update channel: invalid channel JSON for id \"{}\"",
					sfid);
				return;
			}

			// forward DCC_OnChannelUpdate(DCC_Channel:channel);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnChannelUpdate", channel_id);
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::CHANNEL_DELETE, [](json const &data)
	{
		ChannelManager::Get()->DeleteChannel(data);
	});

	// Threads (types 10-12) share the Channel cache; their forwards
	// are distinct from DCC_OnChannel* so a gamemode can tell a
	// thread apart without checking DCC_GetChannelType first.
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_CREATE,
		[](json const &data) { DispatchThreadUpsert(data, "DCC_OnThreadCreate"); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_UPDATE,
		[](json const &data) { DispatchThreadUpsert(data, "DCC_OnThreadUpdate"); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_DELETE,
		[](json const &data) { DispatchThreadDelete(data); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_LIST_SYNC,
		[](json const &data) { DispatchThreadListSync(data); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_MEMBER_UPDATE,
		[](json const &data) { DispatchThreadMemberUpdate(data); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::THREAD_MEMBERS_UPDATE,
		[](json const &data) { DispatchThreadMembersUpdate(data); });

	// Stage instances: the stage channel (type 13) is cached like
	// any channel; topic/privacy live on it (DCC_GetStageInstanceTopic).
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::STAGE_INSTANCE_CREATE,
		[](json const &data)
		{ DispatchStageInstance(data, "DCC_OnStageInstanceCreate", false); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::STAGE_INSTANCE_UPDATE,
		[](json const &data)
		{ DispatchStageInstance(data, "DCC_OnStageInstanceUpdate", false); });
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::STAGE_INSTANCE_DELETE,
		[](json const &data)
		{ DispatchStageInstance(data, "DCC_OnStageInstanceDelete", true); });

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::READY, [this](json const &data)
	{
		// READY runs on the WebSocket thread; AddChannel mutates the
		// cache, so it is dispatched to the main thread
		// (audit-threading #2). Only the private_channels array is
		// copied out of the (large) READY payload, and that copy is
		// moved into the dispatch. m_Initialized is atomic and is
		// still bumped here, so IsInitialized() timing is unchanged;
		// the dispatched adds are queued before any later gateway
		// event's dispatch, preserving order.
		static const char *PRIVATE_CHANNEL_KEY = "private_channels";
		if (utils::IsValidJson(data, PRIVATE_CHANNEL_KEY, json::value_t::array))
		{
			json private_channels = data.at(PRIVATE_CHANNEL_KEY);
			PawnDispatcher::Get()->Dispatch(
				[private_channels = std::move(private_channels)]() mutable
			{
				for (auto const &c : private_channels)
					ChannelManager::Get()->AddChannel(c);
			});
		}
		else if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"{}\" in \"{}\"",
				PRIVATE_CHANNEL_KEY, utils::DumpJsonForLog(data));
		}
		m_Initialized++;
	});
}

bool ChannelManager::IsInitialized()
{
	return m_Initialized == m_InitValue;
}

bool ChannelManager::CreateGuildChannel(Guild_t const &guild,
	std::string const &name, Channel::Type type, pawn_cb::Callback_t &&cb)
{
	if (!guild)
		return false;

	json data = {
		{ "name", name },
		{ "type", static_cast<int>(type) }
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		return false;
	}

	// Capture the guild pawn id now (main thread); the HTTP callback
	// must not touch the guild/channel caches from the HTTP thread
	// (audit-threading #2), it only parses and Dispatch()es.
	GuildId_t const guild_id = guild->GetPawnId();
	Network::Get()->Http().Post(fmt::format("/guilds/{:s}/channels", guild->GetId()), json_str,
		[cb, guild_id](Http::Response r)
	{
		LogHttpResponse("channel create response", r);

		json channel_json;
		bool ok = r.status / 100 == 2;
		if (ok)
		{
			channel_json = utils::ParseJsonSafe(r.body);
			ok = !channel_json.is_discarded() && channel_json.is_object();
		}
		if (!ok)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"guild channel create failed: status {}", r.status);
		}

		if (!cb && !ok)
			return; // nobody to notify and nothing to cache

		// Cache mutation + callback on the main thread. The
		// callback is always scheduled when one was given: on
		// failure DCC_GetCreatedGuildChannel() reads
		// INVALID_CHANNEL_ID instead of the callback never firing
		// (audit-threading #13). Without a callback a successful
		// create is still cached, as before.
		PawnDispatcher::Get()->Dispatch(
			[cb, guild_id, ok, channel_json = std::move(channel_json)]() mutable
		{
			ChannelId_t channel_id = INVALID_CHANNEL_ID;
			if (ok)
			{
				channel_id = ChannelManager::Get()->AddChannel(channel_json, guild_id);
				// Passing guild_id to AddChannel skips the ctor's
				// guild-list registration, so do it here (main
				// thread; Guild::AddChannel de-duplicates).
				Guild_t const &guild = GuildManager::Get()->FindGuild(guild_id);
				if (guild && channel_id != INVALID_CHANNEL_ID)
					guild->AddChannel(channel_id);
			}

			if (cb)
			{
				ScopedCreatedChannelId slot(channel_id);
				cb->Execute();
			}
		});
	});

	return true;
}

ChannelId_t ChannelManager::AllocateChannelId()
{
	ChannelId_t id = m_NextChannelId;
	while (id == INVALID_CHANNEL_ID || m_Channels.find(id) != m_Channels.end())
		id = (id == std::numeric_limits<ChannelId_t>::max()) ? 1 : id + 1;
	m_NextChannelId = (id == std::numeric_limits<ChannelId_t>::max()) ? 1 : id + 1;
	return id;
}

bool ChannelManager::EraseChannel(ChannelId_t id)
{
	auto it = m_Channels.find(id);
	if (it == m_Channels.end())
		return false;

	if (!it->second)
	{
		m_Channels.erase(it);
		return true;
	}
	auto index_it = m_ChannelIndex.find(it->second->GetId());
	if (index_it != m_ChannelIndex.end() && index_it->second == id)
		m_ChannelIndex.erase(index_it);
	m_Channels.erase(it);
	return true;
}

ChannelId_t ChannelManager::AddChannel(json const &data, GuildId_t guild_id/* = 0*/)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonValue(data, sfid, "id") || sfid.empty())
	{
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
		return INVALID_CHANNEL_ID;
	}

	Channel_t const& channel = FindChannelById(sfid);
	if (channel)
	{
		// A channel cached before its guild (CHANNEL_CREATE racing
		// GUILD_CREATE) gets its guild backfilled when the guild
		// later re-adds it with a known guild id.
		if (guild_id != INVALID_GUILD_ID
			&& channel->GetGuildId() == INVALID_GUILD_ID)
			channel->m_GuildId = guild_id;
		return channel->GetPawnId(); // channel already exists
	}

	ChannelId_t id = AllocateChannelId();

	Channel_t created(new Channel(id, data, guild_id));
	if (!created->IsValid())
	{
		// Invalid JSON (missing/invalid type or id): do not cache a
		// half-built channel. The allocated pawn id is simply
		// skipped -- ids are monotonic, gaps are harmless.
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create channel: invalid channel JSON for id '{}'", sfid);
		return INVALID_CHANNEL_ID;
	}

	if (!m_Channels.emplace(id, std::move(created)).second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create channel: duplicate key '{}'", id);
		return INVALID_CHANNEL_ID;
	}
	m_ChannelIndex[sfid] = id;

	Logger::Get()->Log(samplog_LogLevel::INFO, "successfully added channel with id '{}'", id);
	return id;
}

ChannelId_t ChannelManager::AddDMChannel(json const& data)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonValue(data, sfid, "channel_id") || sfid.empty())
	{
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"channel_id\" in \"{}\"",
				utils::DumpJsonForLog(data));
		return INVALID_CHANNEL_ID;
	}

	Channel_t const& channel = FindChannelById(sfid);
	if (channel)
		return channel->GetPawnId(); // channel already exists

	ChannelId_t id = AllocateChannelId();

	if (!m_Channels.emplace(id, Channel_t(new Channel(id, sfid, Channel::Type::DM))).second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create channel: duplicate key '{}'", id);
		return INVALID_CHANNEL_ID;
	}
	m_ChannelIndex[sfid] = id;

	Logger::Get()->Log(samplog_LogLevel::INFO, "successfully added channel with id '{}'", id);
	return id;
}

ChannelId_t ChannelManager::UpsertChannel(json const &data, GuildId_t guild_id/* = 0*/)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonValue(data, sfid, "id") || sfid.empty())
	{
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
		return INVALID_CHANNEL_ID;
	}

	Channel_t const &existing = FindChannelById(sfid);
	if (!existing)
	{
		ChannelId_t const id = AddChannel(data, guild_id);
		if (id != INVALID_CHANNEL_ID && guild_id != INVALID_GUILD_ID)
		{
			// AddChannel with a known guild id skips the ctor's
			// guild-list registration; do it here (de-duplicated).
			Guild_t const &guild = GuildManager::Get()->FindGuild(guild_id);
			if (guild)
				guild->AddChannel(id);
		}
		return id;
	}

	ChannelId_t const pawn_id = existing->GetPawnId();
	if (guild_id != INVALID_GUILD_ID
		&& existing->GetGuildId() == INVALID_GUILD_ID)
		existing->m_GuildId = guild_id;
	existing->Update(data);
	if (existing->GetGuildId() != INVALID_GUILD_ID)
	{
		Guild_t const &guild =
			GuildManager::Get()->FindGuild(existing->GetGuildId());
		if (guild)
			guild->AddChannel(pawn_id);
	}
	return pawn_id;
}

bool ChannelManager::RemoveCachedChannel(ChannelId_t id)
{
	Channel_t const &channel = FindChannel(id);
	if (!channel)
		return false;
	GuildId_t const guild_id = channel->GetGuildId();
	if (guild_id != INVALID_GUILD_ID)
	{
		Guild_t const &guild = GuildManager::Get()->FindGuild(guild_id);
		if (guild)
			guild->RemoveChannel(id);
	}
	return EraseChannel(id);
}

void ChannelManager::PruneSyncedThreads(GuildId_t guild_id,
	std::vector<Snowflake_t> const &channel_ids,
	std::vector<Snowflake_t> const &keep_thread_ids)
{
	// Collect first: RemoveCachedChannel mutates m_Channels.
	std::vector<ChannelId_t> stale;
	for (auto const &entry : m_Channels)
	{
		Channel_t const &channel = entry.second;
		if (!channel || !channel->IsThread()
			|| channel->GetGuildId() != guild_id)
			continue;
		bool keep = false;
		for (auto const &id : keep_thread_ids)
		{
			if (id == channel->GetId())
			{
				keep = true;
				break;
			}
		}
		if (keep)
			continue;
		if (!channel_ids.empty())
		{
			bool synced_parent = false;
			for (auto const &id : channel_ids)
			{
				if (id == channel->GetParentSnowflake())
				{
					synced_parent = true;
					break;
				}
			}
			if (!synced_parent)
				continue;
		}
		stale.push_back(entry.first);
	}
	for (ChannelId_t const id : stale)
		RemoveCachedChannel(id);
	if (!stale.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::DEBUG,
			"THREAD_LIST_SYNC pruned {} stale thread(s)", stale.size());
	}
}

void ChannelManager::DeleteChannel(json const &data)
{
	// Called from the CHANNEL_DELETE gateway handler (WebSocket
	// thread): extract the id here, mutate the cache and call the
	// forward on the main thread, forward-before-erase as before.
	Snowflake_t sfid;
	if (!utils::TryGetJsonValue(data, sfid, "id") || sfid.empty())
	{
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"invalid JSON: expected \"id\" in \"{}\"",
				utils::DumpJsonForLog(data));
		return;
	}

	json payload = data;
	PawnDispatcher::Get()->Dispatch([sfid, payload = std::move(payload)]() mutable
	{
		ChannelId_t pawn_id = INVALID_CHANNEL_ID;
		Channel_t const &channel = ChannelManager::Get()->FindChannelById(sfid);
		if (channel)
		{
			pawn_id = channel->GetPawnId();
		}
		else
		{
			// CHANNEL_DELETE carries the full channel object, so a
			// channel that was never cached (missed create, REST-only
			// thread/forum/stage) can still be reported to the
			// gamemode instead of being dropped silently. It is
			// erased again right after the forward.
			pawn_id = ChannelManager::Get()->AddChannel(payload);
			if (pawn_id == INVALID_CHANNEL_ID)
				return;
		}

		// forward DCC_OnChannelDelete(DCC_Channel:channel);
		pawn_cb::Error error;
		pawn_cb::Callback::CallFirst(error, "DCC_OnChannelDelete", pawn_id);

		// The forward may have removed the channel already
		// (audit-threading #9); RemoveCachedChannel checks.
		ChannelManager::Get()->RemoveCachedChannel(pawn_id);
	});

}

Channel_t const &ChannelManager::FindChannel(ChannelId_t id)
{
	static Channel_t invalid_channel;
	auto it = m_Channels.find(id);
	if (it == m_Channels.end())
		return invalid_channel;
	return it->second;
}

Channel_t const &ChannelManager::FindChannelByName(std::string const &name)
{
	static Channel_t invalid_channel;
	for (auto const &c : m_Channels)
	{
		Channel_t const &channel = c.second;
		if (channel && channel->GetName().compare(name) == 0)
			return channel;
	}
	return invalid_channel;
}

Channel_t const &ChannelManager::FindChannelById(Snowflake_t const &sfid)
{
	static Channel_t invalid_channel;
	auto index_it = m_ChannelIndex.find(sfid);
	if (index_it == m_ChannelIndex.end())
		return invalid_channel;

	auto it = m_Channels.find(index_it->second);
	if (it == m_Channels.end() || !it->second
		|| it->second->GetId().compare(sfid) != 0)
	{
		// Stale index entry (should not happen; erase keeps the
		// index in sync). Self-heal instead of returning a channel
		// whose snowflake does not match.
		m_ChannelIndex.erase(index_it);
		return invalid_channel;
	}
	return it->second;
}
