#include "Message.hpp"
#include "User.hpp"
#include "Channel.hpp"
#include "Guild.hpp"
#include "Role.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"
#include "Emoji.hpp"
#include "Embed.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>


namespace
{
// RAII for the m_CreatedMessageId slot (audit-threading #14):
// restores the previous value instead of resetting to INVALID, so a
// nested/synchronous callback or an exception out of Execute()
// cannot clobber an outer callback's slot.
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

// Snowflake -> pawn id for the phase-2 forwards. Main thread only
// (every cache is); INVALID_* when the object is not cached, in
// which case the forward still carries the snowflake string.
ChannelId_t LookupChannelPawn(Snowflake_t const &channel_id)
{
	if (channel_id.empty())
		return INVALID_CHANNEL_ID;
	Channel_t const &channel =
		ChannelManager::Get()->FindChannelById(channel_id);
	return channel ? channel->GetPawnId() : INVALID_CHANNEL_ID;
}

GuildId_t LookupGuildPawn(Snowflake_t const &guild_id,
	ChannelId_t channel_pawn)
{
	if (!guild_id.empty())
	{
		Guild_t const &guild = GuildManager::Get()->FindGuildById(guild_id);
		if (guild)
			return guild->GetPawnId();
	}
	// DM / thread payloads may omit guild_id; the cached channel
	// still knows its guild.
	if (channel_pawn != INVALID_CHANNEL_ID)
	{
		Channel_t const &channel =
			ChannelManager::Get()->FindChannel(channel_pawn);
		if (channel)
			return channel->GetGuildId();
	}
	return INVALID_GUILD_ID;
}

UserId_t LookupUserPawn(Snowflake_t const &user_id)
{
	if (user_id.empty())
		return INVALID_USER_ID;
	User_t const &user = UserManager::Get()->FindUserById(user_id);
	return user ? user->GetPawnId() : INVALID_USER_ID;
}
} // namespace

// Out-of-line definitions for the C++14 static constexpr caps.
constexpr std::size_t MessageManager::kMaxNonPersistentMessages;
constexpr std::size_t MessageManager::kMaxPersistentMessages;

Message::Message(MessageId_t pawn_id, json const &data) : m_PawnId(pawn_id)
{
	std::string author_id, channel_id, guild_id;
	_valid =
		utils::TryGetJsonValue(data, m_Id, "id") &&
		utils::TryGetJsonValue(data, author_id, "author", "id") &&
		utils::TryGetJsonValue(data, channel_id, "channel_id") &&
		utils::TryGetJsonValue(data, m_Content, "content") &&
		utils::TryGetJsonValue(data, m_IsTts, "tts") &&
		utils::TryGetJsonValue(data, m_MentionsEveryone, "mention_everyone");

	if (!_valid || m_Id.empty())
	{
		_valid = false;
		if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::ERROR))
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"can't construct message object: invalid JSON: \"{}\"",
				utils::DumpJsonForLog(data));
		return;
	}

	Channel_t const &channel = ChannelManager::Get()->FindChannelById(channel_id);
	if (!channel && !utils::TryGetJsonValue(data, guild_id, "guild_id"))
	{
		// DM in a channel we have not cached yet. AddDMChannel can
		// fail (missing channel_id), so never dereference the
		// FindChannel result unchecked (audit-threading #9).
		ChannelId_t cid = ChannelManager::Get()->AddDMChannel(data);
		Channel_t const &dm_channel = ChannelManager::Get()->FindChannel(cid);
		m_Channel = dm_channel ? dm_channel->GetPawnId() : INVALID_CHANNEL_ID;
	}
	else
	{
		m_Channel = channel ? channel->GetPawnId() : INVALID_CHANNEL_ID;
	}

	User_t const &user = UserManager::Get()->FindUserById(author_id);
	m_Author = user ? user->GetPawnId() : INVALID_USER_ID;

	ApplyMentions(data);
	ApplyExtraFields(data);
}

void Message::ApplyMentions(json const &data)
{
	// Replace, not append: an edit can remove mentions, and
	// UpdateFromJson() reuses this for MESSAGE_UPDATE payloads.
	if (utils::IsValidJson(data, "mentions", json::value_t::array))
	{
		m_UserMentions.clear();
		for (auto &c : data["mentions"])
		{
			std::string mu_id;
			if (!utils::TryGetJsonValue(c, mu_id, "id"))
				continue;

			User_t const &mu = UserManager::Get()->FindUserById(mu_id);
			if (mu)
				m_UserMentions.push_back(mu->GetPawnId());
		}
	}

	if (utils::IsValidJson(data, "mention_roles", json::value_t::array))
	{
		m_RoleMentions.clear();
		for (auto &c : data["mention_roles"])
		{
			// Discord sends mention_roles as an array of snowflake
			// strings; tolerate an object with "id" as well.
			std::string mr_id;
			if (c.is_string())
				mr_id = c.get<std::string>();
			else if (!utils::TryGetJsonValue(c, mr_id, "id"))
				continue;

			Role_t const &mr = RoleManager::Get()->FindRoleById(mr_id);
			if (mr)
				m_RoleMentions.push_back(mr->GetPawnId());
		}
	}
}

void Message::ApplyExtraFields(json const &data)
{
	if (!data.is_object())
		return;

	std::int64_t int_value = 0;
	if (utils::TryGetJsonInt(data, "type", int_value))
		m_Type = static_cast<int>(int_value);
	if (utils::TryGetJsonInt(data, "flags", int_value))
		m_Flags = int_value;

	bool bool_value = false;
	if (utils::TryGetJsonBool(data, "pinned", bool_value))
		m_Pinned = bool_value;

	std::string text;
	if (utils::TryGetJsonString(data, "timestamp", text))
		m_Timestamp = text;
	// edited_timestamp is explicitly null on a never-edited message.
	json const *edited = utils::FindJsonValue(data, "edited_timestamp");
	if (edited != nullptr)
		m_EditedTimestamp = edited->is_string()
			? edited->get<std::string>() : std::string();
	if (utils::TryGetJsonString(data, "webhook_id", text))
		m_WebhookId = text;

	json const *reference = utils::FindJsonValue(data, "message_reference");
	if (reference != nullptr && reference->is_object()
		&& utils::TryGetJsonString(*reference, "message_id", text))
		m_ReferencedMessageId = text;

	json array;
	if (utils::TryGetJsonArray(data, "attachments", array))
		m_AttachmentCount = array.size();
	if (utils::TryGetJsonArray(data, "embeds", array))
		m_EmbedCount = array.size();
	if (utils::TryGetJsonArray(data, "sticker_items", array))
		m_StickerCount = array.size();

	json const *poll = utils::FindJsonValue(data, "poll");
	if (poll != nullptr)
		m_HasPoll = poll->is_object();
}

bool Message::UpdateFromJson(json const &data)
{
	if (!data.is_object())
		return false;

	bool touched = false;
	std::string text;
	if (utils::TryGetJsonString(data, "content", text))
	{
		m_Content = text;
		touched = true;
	}
	bool bool_value = false;
	if (utils::TryGetJsonBool(data, "tts", bool_value))
	{
		m_IsTts = bool_value;
		touched = true;
	}
	if (utils::TryGetJsonBool(data, "mention_everyone", bool_value))
	{
		m_MentionsEveryone = bool_value;
		touched = true;
	}
	if (utils::IsValidJson(data, "mentions", json::value_t::array)
		|| utils::IsValidJson(data, "mention_roles", json::value_t::array))
	{
		ApplyMentions(data);
		touched = true;
	}
	// Author/channel never change for a message, but a partial
	// payload may be the first time they are resolvable in cache
	// (e.g. the author was cached after MESSAGE_CREATE).
	if (utils::TryGetJsonValue(data, text, "author", "id"))
	{
		User_t const &user = UserManager::Get()->FindUserById(text);
		if (user)
		{
			m_Author = user->GetPawnId();
			touched = true;
		}
	}
	if (utils::TryGetJsonString(data, "channel_id", text))
	{
		Channel_t const &channel =
			ChannelManager::Get()->FindChannelById(text);
		if (channel)
		{
			m_Channel = channel->GetPawnId();
			touched = true;
		}
	}

	ApplyExtraFields(data);
	return touched
		|| utils::FindJsonValue(data, "embeds") != nullptr
		|| utils::FindJsonValue(data, "attachments") != nullptr
		|| utils::FindJsonValue(data, "pinned") != nullptr
		|| utils::FindJsonValue(data, "edited_timestamp") != nullptr;
}

void Message::SetPresistent(bool persistent)
{
	if (m_Persistent == persistent)
		return;
	m_Persistent = persistent;
	// Keep MessageManager's bucket counts/order/caps consistent.
	// Only meaningful for a cached message; the manager ignores
	// ids it does not hold (e.g. the invalid placeholder).
	if (m_PawnId != INVALID_MESSAGE_ID)
		MessageManager::Get()->OnMessagePersistentChanged(m_PawnId);
}

void Message::DeleteMessage()
{
	Channel_t const &channel = ChannelManager::Get()->FindChannel(GetChannel());
	if (!channel)
		return;

	Network::Get()->Http().Delete(fmt::format(
		"/channels/{:s}/messages/{:s}", channel->GetId(), GetId()));
}

void Message::AddReaction(Emoji_t const& emoji)
{
	if (!emoji)
		return;
	Channel_t const& channel = ChannelManager::Get()->FindChannel(GetChannel());
	if (!channel)
		return;

	// Discord wants the emoji URL-encoded as one path segment:
	// "name:id" for custom emoji, the raw UTF-8 character for
	// unicode emoji. UrlEncodePathSegment zero-pads every %XX (the
	// old hand-rolled loop emitted e.g. "%9" for a byte < 0x10,
	// which Discord rejects) and encodes the ':' separator.
	std::string emoji_str = emoji->GetName();
	if (emoji->GetSnowflake() != "")
		emoji_str += ":" + emoji->GetSnowflake();
	emoji_str = utils::UrlEncodePathSegment(emoji_str);
	Network::Get()->Http().Put(fmt::format(
		"/channels/{:s}/messages/{:s}/reactions/{}/@me", channel->GetId(), GetId(), emoji_str
	));
}

bool Message::DeleteReaction(EmojiId_t const emojiid)
{
	Channel_t const& channel = ChannelManager::Get()->FindChannel(GetChannel());
	if (!channel)
		return false;

	std::string url = fmt::format("/channels/{:s}/messages/{:s}/reactions", channel->GetId(), GetId());

	if (emojiid != INVALID_EMOJI_ID)
	{
		const auto& emoji = EmojiManager::Get()->FindEmoji(emojiid);

		if (!emoji)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR, "invalid emoji id '{}'", emojiid);
			return false;
		}

		// Same single-segment encoding as AddReaction().
		std::string emoji_str = emoji->GetName();
		if (emoji->GetSnowflake() != "")
			emoji_str += ":" + emoji->GetSnowflake();
		url += "/" + utils::UrlEncodePathSegment(emoji_str);
	}

	Network::Get()->Http().Delete(url);
	return true;
}

bool Message::EditMessage(const std::string& msg, const EmbedId_t embedid)
{
	Channel_t const& channel = ChannelManager::Get()->FindChannel(GetChannel());
	if (!channel)
		return false;

	json data = json::object();
	if (!msg.empty())
	{
		data["content"] = msg;
	}

	if (embedid != INVALID_EMBED_ID)
	{
		const auto& embed = EmbedManager::Get()->FindEmbed(embedid);
		if (!embed)
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR, "invalid embed id {}", embedid);
			return false;
		}

		data["embed"] =
		{
			{ "title", embed->GetTitle() },
			{ "description", embed->GetDescription() },
			{ "url", embed->GetUrl() },
			{ "timestamp", embed->GetTimestamp() },
			{ "color", embed->GetColor() },
			{ "footer", {
				{"text", embed->GetFooterText()},
				//{"icon_url", embed->GetFooterIconUrl()},
			}},
			{"thumbnail", {
				//{"url", embed->GetThumbnailUrl()}
			}},
			{"image", {
				//{"url", embed->GetImageUrl()}
			}}
		};

		if (!embed->GetThumbnailUrl().empty())
		{
			data["embed"]["thumbnail"] += {"url", embed->GetThumbnailUrl()};
		}

		if (!embed->GetFooterIconUrl().empty())
		{
			data["embed"]["footer"] += {"icon_url", embed->GetFooterIconUrl()};
		}

		if (!embed->GetImageUrl().empty())
		{
			data["embed"]["image"] += {"url", embed->GetImageUrl()};
		}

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
			data["embed"]["fields"] = field_array;
		}
		EmbedManager::Get()->DeleteEmbed(embedid);
	}

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);

	Network::Get()->Http().Patch(fmt::format("/channels/{:s}/messages/{:s}", channel->GetId(), GetId()), json_str);
	return true;
}

void MessageManager::Initialize()
{
	// PAWN callbacks
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_CREATE, [](json const &data)
	{
		// One copy out of the handler argument (json const&), moved
		// into the dispatch instead of deep-copied again by the
		// capture (audit-threading #15). Create + forward + delete
		// stay on the main thread in the original order.
		json payload = data;
		PawnDispatcher::Get()->Dispatch([payload = std::move(payload)]() mutable
		{
			MessageId_t msg = MessageManager::Get()->Create(payload);
			if (msg != INVALID_MESSAGE_ID)
			{
				// forward DCC_OnMessageCreate(DCC_Message:message);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageCreate", msg);

				// The forward may have deleted the message itself
				// (DCC_DeleteInternalMessage) or made it
				// persistent; check before dereferencing
				// (audit-threading #9).
				Message_t const &created = MessageManager::Get()->Find(msg);
				if (created && !created->Persistent())
					MessageManager::Get()->Delete(msg);
			}
		});
	});

	// Wave C2: MESSAGE_DELETE and the four MESSAGE_REACTION_*
	// dispatches always fire the snowflake-carrying Ex forwards,
	// cached or not. The legacy forwards keep their exact
	// signatures and cached-only conditions, so a cached message
	// double-fires by design: legacy first, then Ex (documented in
	// message.inc.txt; gamemodes should handle one or the other,
	// not both, for the same action). Cache eviction for deletes
	// happens after both forwards so getters work inside either.

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_DELETE, [](json const &data)
	{
		Snowflake_t message_id, channel_id, guild_id;
		if (!utils::TryGetJsonString(data, "id", message_id)
			|| message_id.empty())
			return;
		utils::TryGetJsonString(data, "channel_id", channel_id);
		utils::TryGetJsonString(data, "guild_id", guild_id);

		PawnDispatcher::Get()->Dispatch(
			[message_id, channel_id, guild_id]() mutable
		{
			Message_t const &msg =
				MessageManager::Get()->FindById(message_id);
			if (msg)
			{
				MessageId_t const pawn_id = msg->GetPawnId();
				// forward DCC_OnMessageDelete(DCC_Message:message);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error,
					"DCC_OnMessageDelete", pawn_id);
			}
			// The legacy forward may have removed the cached copy
			// itself; re-resolve before the Ex forward.
			Message_t const &current =
				MessageManager::Get()->FindById(message_id);
			ChannelId_t const channel = LookupChannelPawn(channel_id);
			GuildId_t const guild = LookupGuildPawn(guild_id, channel);
			// forward DCC_OnMessageDeleteEx(DCC_Message:message,
			//     DCC_Channel:channel, DCC_Guild:guild,
			//     const message_id[], const channel_id[],
			//     const guild_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnMessageDeleteEx",
				current ? current->GetPawnId() : INVALID_MESSAGE_ID,
				channel, guild,
				message_id.c_str(), channel_id.c_str(),
				guild_id.c_str());

			// Delete() is a no-op if a forward already removed it.
			MessageManager::Get()->DeleteBySnowflake(message_id);
		});
	});

	// The four reaction dispatches share one shape. ADD/REMOVE
	// carry user_id + emoji, REMOVE_EMOJI only emoji, REMOVE_ALL
	// neither; burst/type ride along on ADD/REMOVE. The legacy
	// forward keeps its cached-only condition per event; the Ex
	// forward always fires with snowflakes ("" for absent ids,
	// DCC_INVALID_* pawn ids for uncached objects). The temporary
	// DCC_Emoji handle lives across both forwards.
	auto reaction_handler = [](Message::ReactionType reaction_type,
		bool has_user, bool has_emoji) {
		return [reaction_type, has_user, has_emoji](json const &data)
		{
			Snowflake_t message_id, channel_id, guild_id, user_id,
				emoji_id;
			std::string emoji_name;
			bool burst = false;
			std::int64_t reaction_kind = 0;
			if (!utils::TryGetJsonString(data, "message_id",
					message_id)
				|| message_id.empty())
				return;
			utils::TryGetJsonString(data, "channel_id", channel_id);
			utils::TryGetJsonString(data, "guild_id", guild_id);
			if (has_user)
				utils::TryGetJsonString(data, "user_id", user_id);
			if (has_emoji)
			{
				// emoji.name is null for some custom emoji; the
				// id still identifies it, so neither is required.
				json const *emoji =
					utils::FindJsonValue(data, "emoji");
				if (emoji != nullptr && emoji->is_object())
				{
					utils::TryGetJsonString(*emoji, "id", emoji_id);
					utils::TryGetJsonString(*emoji, "name",
						emoji_name);
				}
			}
			utils::TryGetJsonBool(data, "burst", burst);
			utils::TryGetJsonInt(data, "type", reaction_kind);

			PawnDispatcher::Get()->Dispatch(
				[reaction_type, has_user, has_emoji, message_id,
					channel_id, guild_id, user_id, emoji_id,
					emoji_name, burst, reaction_kind]() mutable
			{
				EmojiId_t const emoji = has_emoji
					? EmojiManager::Get()->AddEmoji(emoji_id,
						emoji_name)
					: INVALID_EMOJI_ID;
				Message_t const &msg =
					MessageManager::Get()->FindById(message_id);
				User_t const &user =
					UserManager::Get()->FindUserById(user_id);
				bool const legacy_cached = msg
					&& (!has_user || user);
				if (legacy_cached)
				{
					// forward DCC_OnMessageReaction(
					//     DCC_Message:message,
					//     DCC_User:reaction_user, DCC_Emoji:emoji,
					//     DCC_MessageReactionType:reaction_type);
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error,
						"DCC_OnMessageReaction", msg->GetPawnId(),
						has_user ? user->GetPawnId()
							: INVALID_USER_ID,
						emoji, static_cast<int>(reaction_type));
				}
				// Re-resolve: the legacy forward may have deleted
				// the cached message/user.
				Message_t const &current_msg =
					MessageManager::Get()->FindById(message_id);
				User_t const &current_user =
					UserManager::Get()->FindUserById(user_id);
				ChannelId_t const channel =
					LookupChannelPawn(channel_id);
				GuildId_t const guild =
					LookupGuildPawn(guild_id, channel);
				// forward DCC_OnMessageReactionEx(
				//     DCC_Message:message, DCC_Channel:channel,
				//     DCC_Guild:guild, DCC_User:user,
				//     DCC_Emoji:emoji,
				//     DCC_MessageReactionType:reaction_type,
				//     const message_id[], const channel_id[],
				//     const guild_id[], const user_id[],
				//     const emoji_id[], const emoji_name[],
				//     bool:burst, reaction_kind);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error,
					"DCC_OnMessageReactionEx",
					current_msg ? current_msg->GetPawnId()
						: INVALID_MESSAGE_ID,
					channel, guild,
					current_user ? current_user->GetPawnId()
						: INVALID_USER_ID,
					emoji, static_cast<int>(reaction_type),
					message_id.c_str(), channel_id.c_str(),
					guild_id.c_str(), user_id.c_str(),
					emoji_id.c_str(), emoji_name.c_str(),
					burst ? 1 : 0, static_cast<int>(reaction_kind));
				if (emoji != INVALID_EMOJI_ID)
					EmojiManager::Get()->DeleteEmoji(emoji);
			});
		};
	};
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_REACTION_ADD,
		reaction_handler(Message::ReactionType::REACTION_ADD, true,
			true));
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_REACTION_REMOVE,
		reaction_handler(Message::ReactionType::REACTION_REMOVE, true,
			true));
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_REACTION_REMOVE_ALL,
		reaction_handler(Message::ReactionType::REACTION_REMOVE_ALL,
			false, false));
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_REACTION_REMOVE_EMOJI,
		reaction_handler(Message::ReactionType::REACTION_REMOVE_EMOJI,
			false, true));

	// ---- Phase-2 dispatch forwards (message domain) ----
	// Every handler below extracts plain strings/ints on the
	// WebSocket thread and does cache work + the Pawn forward on
	// the main thread, exactly like the handlers above. Unlike
	// DCC_OnMessageDelete/DCC_OnMessageReaction they fire even when
	// the message is not cached: the snowflake strings are always
	// passed, pawn ids are INVALID_* for uncached objects.

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_UPDATE, [](json const &data)
	{
		Snowflake_t message_id, channel_id, guild_id;
		if (!utils::TryGetJsonString(data, "id", message_id)
			|| message_id.empty())
			return;
		utils::TryGetJsonString(data, "channel_id", channel_id);
		utils::TryGetJsonString(data, "guild_id", guild_id);

		json payload = data;
		PawnDispatcher::Get()->Dispatch(
			[payload = std::move(payload), message_id, channel_id, guild_id]() mutable
		{
			// Refresh the cache first so the forward (and every
			// getter it calls) sees the new content. A full
			// payload for an uncached message is cached just for
			// this forward, mirroring MESSAGE_CREATE; a partial
			// payload (embed resolution etc.) cannot build a
			// Message, so `message` stays INVALID and only the
			// snowflakes identify it.
			bool created_new = false;
			MessageId_t const message = MessageManager::Get()->ApplyUpdate(
				payload, true, &created_new);
			ChannelId_t const channel = LookupChannelPawn(channel_id);
			GuildId_t const guild = LookupGuildPawn(guild_id, channel);

			// forward DCC_OnMessageUpdate(DCC_Message:message,
			//     DCC_Channel:channel, DCC_Guild:guild,
			//     const message_id[], const channel_id[],
			//     const guild_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnMessageUpdate",
				message, channel, guild,
				message_id.c_str(), channel_id.c_str(), guild_id.c_str());

			if (created_new && message != INVALID_MESSAGE_ID)
			{
				Message_t const &created =
					MessageManager::Get()->Find(message);
				if (created && !created->Persistent())
					MessageManager::Get()->Delete(message);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_DELETE_BULK, [](json const &data)
	{
		Snowflake_t channel_id, guild_id;
		if (!utils::TryGetJsonString(data, "channel_id", channel_id))
			return;
		utils::TryGetJsonString(data, "guild_id", guild_id);

		json ids;
		if (!utils::TryGetJsonArray(data, "ids", ids))
			return;
		std::vector<Snowflake_t> message_ids;
		for (auto const &entry : ids)
		{
			if (!entry.is_string())
				continue;
			Snowflake_t const id = entry.get<std::string>();
			if (!id.empty() && id.size() <= 20)
				message_ids.push_back(id);
			if (message_ids.size() >= 100)
				break; // Discord caps bulk delete at 100
		}
		if (message_ids.empty())
			return;

		PawnDispatcher::Get()->Dispatch(
			[message_ids = std::move(message_ids), channel_id, guild_id]() mutable
		{
			ChannelId_t const channel = LookupChannelPawn(channel_id);
			GuildId_t const guild = LookupGuildPawn(guild_id, channel);

			// Flat cell array with DCC_ID_SIZE (21) stride, matching
			// `const message_ids[][DCC_ID_SIZE]` in Pawn.
			constexpr std::size_t kIdStride = 21;
			std::vector<cell> flat(message_ids.size() * kIdStride, 0);
			for (std::size_t i = 0; i < message_ids.size(); ++i)
			{
				std::size_t const len =
					std::min(message_ids[i].size(), kIdStride - 1);
				for (std::size_t j = 0; j < len; ++j)
					flat[i * kIdStride + j] =
						static_cast<unsigned char>(message_ids[i][j]);
			}

			// forward DCC_OnMessageDeleteBulk(DCC_Channel:channel,
			//     DCC_Guild:guild, const channel_id[],
			//     const guild_id[],
			//     const message_ids[][DCC_ID_SIZE], count);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnMessageDeleteBulk",
				channel, guild, channel_id.c_str(), guild_id.c_str(),
				flat, static_cast<int>(message_ids.size()));

			// Evict after the forward so getters still work inside
			// it, same order as DCC_OnMessageDelete.
			for (auto const &id : message_ids)
				MessageManager::Get()->DeleteBySnowflake(id);
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::CHANNEL_PINS_UPDATE, [](json const &data)
	{
		Snowflake_t channel_id, guild_id;
		std::string last_pin_timestamp;
		if (!utils::TryGetJsonString(data, "channel_id", channel_id))
			return;
		utils::TryGetJsonString(data, "guild_id", guild_id);
		// Null when the last pin was removed.
		utils::TryGetJsonString(data, "last_pin_timestamp",
			last_pin_timestamp);

		PawnDispatcher::Get()->Dispatch(
			[channel_id, guild_id, last_pin_timestamp]() mutable
		{
			ChannelId_t const channel = LookupChannelPawn(channel_id);
			GuildId_t const guild = LookupGuildPawn(guild_id, channel);
			// forward DCC_OnChannelPinsUpdate(DCC_Channel:channel,
			//     DCC_Guild:guild, const channel_id[],
			//     const guild_id[], const last_pin_timestamp[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnChannelPinsUpdate",
				channel, guild, channel_id.c_str(), guild_id.c_str(),
				last_pin_timestamp.c_str());
		});
	});

	// MESSAGE_POLL_VOTE_ADD / _REMOVE share the payload shape;
	// answer_id is a small int (not a snowflake). Needs the
	// GUILD_MESSAGE_POLLS / DIRECT_MESSAGE_POLLS intent, both in
	// the default DCC_INTENT_ALL mask.
	auto poll_vote_handler = [](const char *forward_name) {
		return [forward_name](json const &data)
		{
			Snowflake_t message_id, channel_id, guild_id, user_id;
			std::int64_t answer_id = 0;
			if (!utils::TryGetJsonString(data, "message_id", message_id)
				|| !utils::TryGetJsonString(data, "channel_id", channel_id)
				|| !utils::TryGetJsonString(data, "user_id", user_id)
				|| !utils::TryGetJsonInt(data, "answer_id", answer_id))
				return;
			utils::TryGetJsonString(data, "guild_id", guild_id);

			PawnDispatcher::Get()->Dispatch(
				[forward_name, message_id, channel_id, guild_id, user_id,
					answer_id]() mutable
			{
				Message_t const &msg =
					MessageManager::Get()->FindById(message_id);
				ChannelId_t const channel = LookupChannelPawn(channel_id);
				GuildId_t const guild = LookupGuildPawn(guild_id, channel);
				UserId_t const user = LookupUserPawn(user_id);
				// forward DCC_OnMessagePollVoteAdd(
				//     DCC_Message:message, DCC_Channel:channel,
				//     DCC_Guild:guild, DCC_User:user,
				//     const message_id[], const channel_id[],
				//     const guild_id[], const user_id[], answer_id);
				// (DCC_OnMessagePollVoteRemove has the same shape.)
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					msg ? msg->GetPawnId() : INVALID_MESSAGE_ID,
					channel, guild, user,
					message_id.c_str(), channel_id.c_str(),
					guild_id.c_str(), user_id.c_str(),
					static_cast<int>(answer_id));
			});
		};
	};
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_POLL_VOTE_ADD,
		poll_vote_handler("DCC_OnMessagePollVoteAdd"));
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::MESSAGE_POLL_VOTE_REMOVE,
		poll_vote_handler("DCC_OnMessagePollVoteRemove"));

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::TYPING_START, [](json const &data)
	{
		Snowflake_t channel_id, guild_id, user_id;
		std::int64_t timestamp = 0;
		if (!utils::TryGetJsonString(data, "channel_id", channel_id)
			|| !utils::TryGetJsonString(data, "user_id", user_id))
			return;
		utils::TryGetJsonString(data, "guild_id", guild_id);
		utils::TryGetJsonInt(data, "timestamp", timestamp);

		PawnDispatcher::Get()->Dispatch(
			[channel_id, guild_id, user_id, timestamp]() mutable
		{
			ChannelId_t const channel = LookupChannelPawn(channel_id);
			GuildId_t const guild = LookupGuildPawn(guild_id, channel);
			UserId_t const user = LookupUserPawn(user_id);
			// forward DCC_OnTypingStart(DCC_Channel:channel,
			//     DCC_Guild:guild, DCC_User:user,
			//     const channel_id[], const guild_id[],
			//     const user_id[], timestamp);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnTypingStart",
				channel, guild, user,
				channel_id.c_str(), guild_id.c_str(), user_id.c_str(),
				static_cast<int>(timestamp));
		});
	});
}

MessageId_t MessageManager::AllocateMessageId()
{
	MessageId_t id = m_NextMessageId;
	while (id == INVALID_MESSAGE_ID || m_Messages.find(id) != m_Messages.end())
		id = (id == std::numeric_limits<MessageId_t>::max()) ? 1 : id + 1;
	m_NextMessageId = (id == std::numeric_limits<MessageId_t>::max()) ? 1 : id + 1;
	return id;
}

MessageId_t MessageManager::Create(json const &data)
{
	MessageId_t id = AllocateMessageId();

	Message_t created(new Message(id, data));
	if (!created->IsValid())
	{
		// Invalid message JSON: do not cache a half-built message
		// (the ctor already logged the payload, truncated). The
		// allocated pawn id is skipped; ids are monotonic.
		return INVALID_MESSAGE_ID;
	}

	Snowflake_t const sfid = created->GetId();
	if (!m_Messages.emplace(id, std::move(created)).second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create message: duplicate key '{}'", id);
		return INVALID_MESSAGE_ID;
	}

	SnowflakeIndexEntry &entry = m_MessageIndex[sfid];
	if (entry.count == 0)
		entry.id = id; // oldest copy wins FindById, exactly like the
		               // old linear scan over the pawn-id-ordered map
	++entry.count;

	++m_NonPersistentCount;
	m_NonPersistentOrder.push_back(id);
	CompactOrderQueuesIfNeeded();
	EnforceCacheCaps(id);

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "created message with id '{}'", id);
	return id;
}

bool MessageManager::EraseMessage(MessageId_t id)
{
	auto it = m_Messages.find(id);
	if (it == m_Messages.end())
		return false;

	if (!it->second)
	{
		m_Messages.erase(it);
		return true;
	}
	bool const persistent = it->second->Persistent();
	Snowflake_t const sfid = it->second->GetId();
	m_Messages.erase(it);

	if (persistent)
	{
		if (m_PersistentCount > 0)
			--m_PersistentCount;
	}
	else if (m_NonPersistentCount > 0)
	{
		--m_NonPersistentCount;
	}

	auto index_it = m_MessageIndex.find(sfid);
	if (index_it != m_MessageIndex.end())
	{
		if (index_it->second.count > 0)
			--index_it->second.count;
		if (index_it->second.count == 0)
		{
			m_MessageIndex.erase(index_it);
		}
		else if (index_it->second.id == id)
		{
			// Another copy of this snowflake is still cached
			// (gateway + REST). Re-index the survivor; this scan
			// only runs on that duplicate path, never on the
			// common delete.
			index_it->second.id = INVALID_MESSAGE_ID;
			for (auto const &pair : m_Messages)
			{
				if (pair.second && pair.second->GetId().compare(sfid) == 0)
				{
					index_it->second.id = pair.first;
					break;
				}
			}
			if (index_it->second.id == INVALID_MESSAGE_ID)
				m_MessageIndex.erase(index_it); // count was stale
		}
	}
	return true;
}

bool MessageManager::Delete(MessageId_t id)
{
	if (!EraseMessage(id))
		return false;

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "deleted message with id '{}'", id);
	return true;
}

MessageId_t MessageManager::ApplyUpdate(json const &data,
	bool create_if_missing, bool *created_new)
{
	if (created_new != nullptr)
		*created_new = false;

	Snowflake_t sfid;
	if (!utils::TryGetJsonString(data, "id", sfid) || sfid.empty())
		return INVALID_MESSAGE_ID;

	Message_t const &cached = FindById(sfid);
	if (cached)
	{
		cached->UpdateFromJson(data);
		return cached->GetPawnId();
	}

	if (!create_if_missing)
		return INVALID_MESSAGE_ID;

	// Only a full message object can become a cache entry. A
	// partial MESSAGE_UPDATE (embed resolution etc.) for an
	// uncached message must not go through Create(): it would log
	// an invalid-JSON error and burn a pawn id for nothing.
	std::string author_id, channel_id, content;
	bool flag = false;
	if (!utils::TryGetJsonValue(data, author_id, "author", "id")
		|| !utils::TryGetJsonString(data, "channel_id", channel_id)
		|| !utils::TryGetJsonString(data, "content", content)
		|| !utils::TryGetJsonBool(data, "tts", flag)
		|| !utils::TryGetJsonBool(data, "mention_everyone", flag))
		return INVALID_MESSAGE_ID;

	MessageId_t const id = Create(data);
	if (id != INVALID_MESSAGE_ID && created_new != nullptr)
		*created_new = true;
	return id;
}

std::size_t MessageManager::DeleteBySnowflake(Snowflake_t const &sfid)
{
	std::size_t removed = 0;
	// The same snowflake can be cached twice (gateway + REST);
	// EraseMessage re-indexes the survivor, so loop until gone.
	while (true)
	{
		Message_t const &msg = FindById(sfid);
		if (!msg)
			break;
		if (!Delete(msg->GetPawnId()))
			break; // never spin on a failed erase
		++removed;
	}
	return removed;
}

void MessageManager::OnMessagePersistentChanged(MessageId_t id)
{
	Message_t const &msg = Find(id);
	if (!msg)
		return;

	if (msg->Persistent())
	{
		if (m_NonPersistentCount > 0)
			--m_NonPersistentCount;
		++m_PersistentCount;
		m_PersistentOrder.push_back(id);
	}
	else
	{
		if (m_PersistentCount > 0)
			--m_PersistentCount;
		++m_NonPersistentCount;
		m_NonPersistentOrder.push_back(id);
	}
	CompactOrderQueuesIfNeeded();
	// Exempt the toggled message itself: making a message persistent
	// must not evict that same message before the gamemode can use
	// it; the oldest other entry goes instead.
	EnforceCacheCaps(id);
}

void MessageManager::CompactOrderQueuesIfNeeded()
{
	// Lazy deletion leaves dead ids in the FIFO deques. Rebuild a
	// deque once it is much larger than its live bucket so memory
	// stays bounded by the caps, not by messages ever seen. The
	// rebuild is O(deque) but only after O(deque) inserts, so it is
	// amortised O(1) per message.
	auto compact = [this](std::deque<MessageId_t> &order,
		std::size_t live, bool persistent)
	{
		if (order.size() <= live * 2 + 1024)
			return;
		std::deque<MessageId_t> kept;
		for (MessageId_t id : order)
		{
			Message_t const &msg = Find(id);
			if (msg && msg->Persistent() == persistent)
				kept.push_back(id);
		}
		order.swap(kept);
	};
	compact(m_NonPersistentOrder, m_NonPersistentCount, false);
	compact(m_PersistentOrder, m_PersistentCount, true);
}

void MessageManager::EnforceCacheCaps(MessageId_t exempt_id)
{
	auto evict = [this, exempt_id](std::deque<MessageId_t> &order,
		std::size_t &count, std::size_t cap, bool persistent)
	{
		while (count > cap)
		{
			MessageId_t victim = INVALID_MESSAGE_ID;
			bool skipped_exempt = false;
			while (!order.empty())
			{
				MessageId_t candidate = order.front();
				order.pop_front();
				if (candidate == exempt_id)
				{
					skipped_exempt = true;
					continue;
				}
				Message_t const &msg = Find(candidate);
				if (msg && msg->Persistent() == persistent)
				{
					victim = candidate;
					break;
				}
				// Dead/toggled id: drop it from the order queue.
			}
			if (skipped_exempt)
			{
				// Restore the exempt id's FIFO place (it was ahead
				// of the victim, if any) so a later eviction pass
				// can still reach it.
				Message_t const &exempt = Find(exempt_id);
				if (exempt && exempt->Persistent() == persistent)
					order.push_front(exempt_id);
			}
			if (victim == INVALID_MESSAGE_ID)
				break; // only the exempt message left; cap is soft by one
			if (persistent)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"persistent message cache over cap ({}); evicting "
					"oldest persistent message '{}'", cap, victim);
			}
			else
			{
				Logger::Get()->Log(samplog_LogLevel::DEBUG,
					"message cache over cap ({}); evicting oldest "
					"non-persistent message '{}'", cap, victim);
			}
			EraseMessage(victim); // decrements count, fixes index
		}
	};

	evict(m_NonPersistentOrder, m_NonPersistentCount,
		kMaxNonPersistentMessages, false);
	evict(m_PersistentOrder, m_PersistentCount,
		kMaxPersistentMessages, true);
}

void MessageManager::CreateFromSnowflake(Snowflake_t channel, Snowflake_t message, pawn_cb::Callback_t&& callback)
{
	Network::Get()->Http().Get(fmt::format("/channels/{:s}/messages/{:s}", channel, message),
		[callback](Http::Response r)
		{
			// HTTP thread: log (truncated, level-guarded) and parse
			// safely only. Cache mutation + Pawn callback + the
			// post-callback delete all happen on the main thread
			// (audit-threading #2/#13); previously the message was
			// created and deleted here, before the dispatched
			// callback could ever read it.
			if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::DEBUG))
			{
				Logger::Get()->Log(samplog_LogLevel::DEBUG,
					"message fetch response: status {}; body: {}; add: {}",
					r.status,
					utils::TruncateForLog(utils::RedactSecrets(r.body)),
					utils::TruncateForLog(r.additional_data));
			}

			json msg_json;
			bool ok = r.status / 100 == 2;
			if (ok)
			{
				msg_json = utils::ParseJsonSafe(r.body);
				ok = !msg_json.is_discarded() && msg_json.is_object();
			}
			if (!ok)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"message fetch failed: status {}", r.status);
			}

			if (!callback && !ok)
				return; // nobody to notify and nothing to cache

			// Always schedule the callback when one was given: on
			// failure DCC_GetCreatedMessage() reads
			// INVALID_MESSAGE_ID (audit-threading #13). Without a
			// callback a successful fetch is still cached (and, if
			// not made persistent, removed again below -- there is
			// no callback that could persist it, matching the old
			// net effect without the cross-thread delete).
			PawnDispatcher::Get()->Dispatch(
				[callback, ok, msg_json = std::move(msg_json)]() mutable
			{
				MessageId_t message_id = INVALID_MESSAGE_ID;
				if (ok)
					message_id = MessageManager::Get()->Create(msg_json);

				if (callback)
				{
					ScopedCreatedMessageId slot(message_id);
					callback->Execute();
				}

				// Delete AFTER the callback, like SendMessage: the
				// callback may have deleted it itself or made it
				// persistent (audit-threading #9/#13).
				if (message_id != INVALID_MESSAGE_ID)
				{
					Message_t const &created =
						MessageManager::Get()->Find(message_id);
					if (created && !created->Persistent())
						MessageManager::Get()->Delete(message_id);
				}
			});
		}
	);
}

Message_t const &MessageManager::Find(MessageId_t id)
{
	static Message_t invalid_msg;
	auto it = m_Messages.find(id);
	if (it == m_Messages.end())
		return invalid_msg;
	return it->second;
}

Message_t const &MessageManager::FindById(Snowflake_t const &sfid)
{
	static Message_t invalid_msg;
	auto index_it = m_MessageIndex.find(sfid);
	if (index_it == m_MessageIndex.end())
		return invalid_msg;

	auto it = m_Messages.find(index_it->second.id);
	if (it == m_Messages.end() || !it->second
		|| it->second->GetId().compare(sfid) != 0)
	{
		// Stale index entry (should not happen; EraseMessage keeps
		// the index in sync). Self-heal rather than returning a
		// message whose snowflake does not match.
		m_MessageIndex.erase(index_it);
		return invalid_msg;
	}
	return it->second;
}
