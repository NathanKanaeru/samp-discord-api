#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <json.hpp>

using json = nlohmann::json;


class Message
{
	friend class MessageManager;
private:
	Message() = default;
	Message(MessageId_t pawn_id, json const &data);
public:
	~Message() = default;

private:
	Snowflake_t m_Id;
	MessageId_t m_PawnId = INVALID_MESSAGE_ID;

	ChannelId_t m_Channel = INVALID_CHANNEL_ID;
	UserId_t m_Author = INVALID_USER_ID;

	std::string m_Content;
	bool m_IsTts = false;

	bool m_MentionsEveryone = false;
	std::vector<UserId_t> m_UserMentions;
	std::vector<RoleId_t> m_RoleMentions;

	// Phase-2 message fields (docs/API-COVERAGE.md, "Objek message").
	// All optional on the wire and in MESSAGE_UPDATE partial payloads,
	// so every one has an explicit "unknown" value: type -1, flags 0,
	// empty timestamps/ids, counts 0. Filled by ApplyExtraFields()
	// from the constructor and by UpdateFromJson() on updates.
	int m_Type = -1;
	bool m_Pinned = false;
	std::int64_t m_Flags = 0;
	std::string m_Timestamp;
	std::string m_EditedTimestamp;
	Snowflake_t m_WebhookId;
	Snowflake_t m_ReferencedMessageId;
	std::size_t m_AttachmentCount = 0;
	std::size_t m_EmbedCount = 0;
	std::size_t m_StickerCount = 0;
	bool m_HasPoll = false;

	bool _valid = false;

	// Was uninitialised and read for every incoming message
	// (audit-threading #7): non-persistent messages could leak in the
	// cache forever, or a just-created message could be dropped.
	bool m_Persistent = false;

	enum class ReactionType : int
	{
		REACTION_ADD = 0, // Sent when a user adds a reaction to a message.
		REACTION_REMOVE, // Sent when a user removes a reaction from a message.
		REACTION_REMOVE_ALL, // Sent when a user explicitly removes all reactions from a message.
		REACTION_REMOVE_EMOJI // Sent when a bot removes all instances of a given emoji from the reactions of a message.
	};
public:
	Snowflake_t const &GetId() const
	{
		return m_Id;
	}
	MessageId_t GetPawnId() const
	{
		return m_PawnId;
	}
	ChannelId_t const &GetChannel() const
	{
		return m_Channel;
	}
	UserId_t const &GetAuthor() const
	{
		return m_Author;
	}
	std::string const &GetContent() const
	{
		return m_Content;
	}
	bool IsTts() const
	{
		return m_IsTts;
	}
	bool MentionsEveryone() const
	{
		return m_MentionsEveryone;
	}
	decltype(m_UserMentions) const &GetUserMentions() const
	{
		return m_UserMentions;
	}
	decltype(m_RoleMentions) const &GetRoleMentions() const
	{
		return m_RoleMentions;
	}
	bool Persistent() const
	{
		return m_Persistent;
	}
	// Discord message type (0 = DEFAULT, 19 = REPLY, ...), -1 when
	// the payload that built/updated this entry carried no type.
	int GetType() const
	{
		return m_Type;
	}
	bool IsPinned() const
	{
		return m_Pinned;
	}
	std::int64_t GetFlags() const
	{
		return m_Flags;
	}
	std::string const &GetTimestamp() const
	{
		return m_Timestamp;
	}
	std::string const &GetEditedTimestamp() const
	{
		return m_EditedTimestamp;
	}
	Snowflake_t const &GetWebhookId() const
	{
		return m_WebhookId;
	}
	Snowflake_t const &GetReferencedMessageId() const
	{
		return m_ReferencedMessageId;
	}
	std::size_t GetAttachmentCount() const
	{
		return m_AttachmentCount;
	}
	std::size_t GetEmbedCount() const
	{
		return m_EmbedCount;
	}
	std::size_t GetStickerCount() const
	{
		return m_StickerCount;
	}
	bool HasPoll() const
	{
		return m_HasPoll;
	}

	// Merge a (possibly partial) message object into this entry:
	// only keys present in `data` overwrite, everything else keeps
	// its cached value. This is what MESSAGE_UPDATE needs -- Discord
	// sends e.g. only id/channel_id/embeds for an embed-resolution
	// update, with no author/content at all, so rebuilding through
	// the constructor would fail. Main thread only (cache rule).
	// Returns true when at least one field was present.
	bool UpdateFromJson(json const &data);

private:
	// Optional phase-2 fields shared by the constructor and
	// UpdateFromJson(); absent keys leave members untouched.
	void ApplyExtraFields(json const &data);
	// mentions/mention_roles arrays -> pawn ids (cached objects only).
	void ApplyMentions(json const &data);

public:

	bool IsValid() const
	{
		return _valid;
	}
	operator bool() const
	{
		return IsValid();
	}

	void DeleteMessage();
	void AddReaction(Emoji_t const& emoji);
	bool DeleteReaction(EmojiId_t const emojiid);
	bool EditMessage(const std::string& msg, const EmbedId_t embedid = INVALID_EMBED_ID);
	// Keeps the historical (mis)spelling used by natives.cpp.
	// Defined in Message.cpp: toggling persistence moves the message
	// between the two bounded-cache buckets in MessageManager.
	void SetPresistent(bool persistent);
};


// Cache ownership/threading (audit-threading #2): m_Messages and the
// snowflake index are only ever touched on the main SA-MP/open.mp
// thread. HTTP/WebSocket callbacks in Message.cpp parse/extract on
// their own thread and Dispatch() the cache mutation + Pawn callback
// to the main thread; natives already run there.
class MessageManager : public Singleton<MessageManager>
{
	friend class Singleton<MessageManager>;
private:
	MessageManager() = default;
	~MessageManager() = default;

public:
	// Bounded message cache (audit-threading #11). Soft caps, FIFO
	// eviction of the oldest entry in the bucket; an evicted id then
	// behaves exactly like an invalid id in every native (return 0),
	// which gamemodes already have to handle. The message that was
	// just created / just made persistent is exempt from its own
	// eviction pass so the callback that is about to run can use it.
	static constexpr std::size_t kMaxNonPersistentMessages = 10000;
	static constexpr std::size_t kMaxPersistentMessages = 10000;

private:
	std::map<MessageId_t, Message_t> m_Messages; //PAWN message-id to actual message map

	// Secondary index snowflake -> pawn id for O(1) FindById
	// (audit-threading #15). The same snowflake can legitimately be
	// cached twice (gateway MESSAGE_CREATE + REST response), so the
	// entry also counts duplicates: deleting the indexed copy while
	// another copy remains re-indexes the survivor instead of losing
	// the snowflake. See EraseMessage in Message.cpp.
	struct SnowflakeIndexEntry
	{
		MessageId_t id = INVALID_MESSAGE_ID;
		std::size_t count = 0;
	};
	std::unordered_map<Snowflake_t, SnowflakeIndexEntry> m_MessageIndex;

	// Monotonic pawn-id allocation (audit-threading #12): no reuse
	// until wrap past INT32_MAX, O(1) amortised.
	MessageId_t m_NextMessageId = 1;

	// FIFO insert order per persistence bucket, for eviction.
	// Entries are removed lazily (deleted/toggled ids are skipped
	// when they reach the front) and the deques are compacted when
	// they grow far beyond the live count, so they stay bounded by
	// the caps above rather than by total messages ever seen.
	std::deque<MessageId_t> m_NonPersistentOrder;
	std::deque<MessageId_t> m_PersistentOrder;
	std::size_t m_NonPersistentCount = 0;
	std::size_t m_PersistentCount = 0;

	MessageId_t m_CreatedMessageId = INVALID_MESSAGE_ID;

	MessageId_t AllocateMessageId();
	bool EraseMessage(MessageId_t id);
	void EnforceCacheCaps(MessageId_t exempt_id);
	void CompactOrderQueuesIfNeeded();

public:
	void Initialize();

	MessageId_t GetCreatedMessageId() const
	{
		return m_CreatedMessageId;
	}
	void SetCreatedMessageId(MessageId_t id)
	{
		m_CreatedMessageId = id;
	}

	MessageId_t Create(json const &data);
	bool Delete(MessageId_t id);

	// MESSAGE_UPDATE / REST-response cache refresh. When the
	// snowflake in `data` is cached, merges the payload into that
	// entry (partial payloads are fine) and returns its pawn id.
	// When it is not cached and create_if_missing is set, tries
	// Create() -- which only succeeds for a full message object --
	// and reports through *created_new (when non-null) whether the
	// returned entry is that fresh copy, so the caller can apply
	// the usual delete-after-callback rule to it without touching
	// a pre-existing entry. Returns INVALID_MESSAGE_ID when the
	// payload has no usable id or nothing could be cached.
	// Main thread only.
	MessageId_t ApplyUpdate(json const &data, bool create_if_missing,
		bool *created_new = nullptr);

	// Erase every cached copy of a snowflake (MESSAGE_DELETE_BULK).
	// Returns how many entries were removed. Main thread only.
	std::size_t DeleteBySnowflake(Snowflake_t const &sfid);

	// Called by Message::SetPresistent after the flag flipped, so the
	// bucket counts/order/caps stay consistent. Main thread only.
	void OnMessagePersistentChanged(MessageId_t id);

	// This is for the cache.
	void CreateFromSnowflake(Snowflake_t channel, Snowflake_t message, pawn_cb::Callback_t&& callback);

	Message_t const &Find(MessageId_t id);
	Message_t const &FindById(Snowflake_t const &sfid);
};
