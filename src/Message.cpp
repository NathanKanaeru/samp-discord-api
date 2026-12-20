#include "Message.hpp"
#include "User.hpp"
#include "Channel.hpp"
#include "Role.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"
#include "Emoji.hpp"
#include "Embed.hpp"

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

	if (utils::IsValidJson(data, "mentions", json::value_t::array))
	{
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

	std::string emoji_str = emoji->GetName();

	if (emoji->GetSnowflake() != "")
	{
		emoji_str += ":" + emoji->GetSnowflake();
	}
	else
	{
		// This is a sort of hacky way thing, discord wants utf8 in hex: %F0%9F%99%82 (for hammer)
		// I did attempt to just send the unicode to it, but I had a 400 BAD REQUEST, this worked however.
		std::stringstream conversion;
		for (size_t i = 0; i < emoji_str.size(); i++)
		{
			conversion << "%" << std::hex << static_cast<unsigned int>(static_cast<unsigned char>(emoji_str[i]));
		}
		emoji_str = conversion.str();
	}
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

		if (emoji->GetSnowflake() != "")
		{
			// custom emoji
			url += fmt::format("/{:s}:{:s}", emoji->GetName(), emoji->GetSnowflake());
		}
		else
		{
			// unicode emoji
			std::stringstream conversion;
			std::string emoji_name = emoji->GetName();
			for (size_t i = 0; i < emoji_name.size(); i++)
			{
				conversion << "%" << std::hex << static_cast<unsigned int>(static_cast<unsigned char>(emoji_name[i]));
			}
			url += fmt::format("/{:s}", conversion.str());
		}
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

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_DELETE, [](json const &data)
	{
		Snowflake_t sfid;
		if (!utils::TryGetJsonValue(data, sfid, "id"))
			return;

		PawnDispatcher::Get()->Dispatch([sfid]() mutable
		{
			auto const &msg = MessageManager::Get()->FindById(sfid);
			if (msg)
			{
				MessageId_t const pawn_id = msg->GetPawnId();
				// forward DCC_OnMessageDelete(DCC_Message:message);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageDelete", pawn_id);

				// Delete() is a no-op if the forward already
				// removed it.
				MessageManager::Get()->Delete(pawn_id);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_REACTION_ADD, [](json const& data)
	{
		Snowflake_t user_id, message_id, emoji_id;
		std::string name;
		if (!utils::TryGetJsonValue(data, user_id, "user_id"))
			return;

		if (!utils::TryGetJsonValue(data, message_id, "message_id"))
			return;
		if (!utils::TryGetJsonValue(data, name, "emoji", "name"))
			return;
		utils::TryGetJsonValue(data, emoji_id, "emoji", "id");

		PawnDispatcher::Get()->Dispatch([user_id, message_id, emoji_id, name]() mutable
		{
			auto const& msg = MessageManager::Get()->FindById(message_id);
			auto const& user = UserManager::Get()->FindUserById(user_id);
			if (msg && user)
			{
				auto const id = EmojiManager::Get()->AddEmoji(emoji_id, name);
				// forward DCC_OnMessageReactionAdd(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageReaction", msg->GetPawnId(), user->GetPawnId(), id, static_cast<int>(Message::ReactionType::REACTION_ADD));
				EmojiManager::Get()->DeleteEmoji(id);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_REACTION_REMOVE, [](json const& data)
	{
		Snowflake_t user_id, message_id, emoji_id;
		std::string name;
		if (!utils::TryGetJsonValue(data, user_id, "user_id"))
			return;

		if (!utils::TryGetJsonValue(data, message_id, "message_id"))
			return;

		if (!utils::TryGetJsonValue(data, name, "emoji", "name"))
			return;
		utils::TryGetJsonValue(data, emoji_id, "emoji", "id");

		PawnDispatcher::Get()->Dispatch([user_id, message_id, emoji_id, name]() mutable
		{
			auto const& msg = MessageManager::Get()->FindById(message_id);
			auto const& user = UserManager::Get()->FindUserById(user_id);
			if (msg && user)
			{
				auto const id = EmojiManager::Get()->AddEmoji(emoji_id, name);
				// forward DCC_OnMessageReactionAdd(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageReaction", msg->GetPawnId(), user->GetPawnId(), id, static_cast<int>(Message::ReactionType::REACTION_REMOVE));
				EmojiManager::Get()->DeleteEmoji(id);
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_REACTION_REMOVE_ALL, [](json const& data)
	{
		Snowflake_t message_id;

		if (!utils::TryGetJsonValue(data, message_id, "message_id"))
			return;

		PawnDispatcher::Get()->Dispatch([message_id]() mutable
		{
			auto const& msg = MessageManager::Get()->FindById(message_id);
			if (msg)
			{
				// forward DCC_OnMessageReactionAdd(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageReaction", msg->GetPawnId(), INVALID_USER_ID, INVALID_EMOJI_ID, static_cast<int>(Message::ReactionType::REACTION_REMOVE_ALL));
			}
		});
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::MESSAGE_REACTION_REMOVE_EMOJI, [](json const& data)
	{
		Snowflake_t  message_id, emoji_id;
		std::string name;

		if (!utils::TryGetJsonValue(data, message_id, "message_id"))
			return;
		if (!utils::TryGetJsonValue(data, name, "emoji", "name"))
			return;
		utils::TryGetJsonValue(data, emoji_id, "emoji", "id");

		PawnDispatcher::Get()->Dispatch([message_id, emoji_id, name]() mutable
		{
			auto const& msg = MessageManager::Get()->FindById(message_id);
			if (msg)
			{
				auto const id = EmojiManager::Get()->AddEmoji(emoji_id, name);
				// forward DCC_OnMessageReactionAdd(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, "DCC_OnMessageReaction", msg->GetPawnId(), INVALID_USER_ID, id, static_cast<int>(Message::ReactionType::REACTION_REMOVE_EMOJI));
				EmojiManager::Get()->DeleteEmoji(id);
			}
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
