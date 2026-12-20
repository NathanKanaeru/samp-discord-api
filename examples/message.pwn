// Message domain (phase 2) example: typed message / reaction /
// pin / poll natives and the new dispatch forwards.
//
// Replace the placeholder snowflakes with real ids. Every REST
// native below reports through a callback of the form
//     public Callback(status, const body[], <format arguments...>)
// where status is the HTTP status (0 = never sent / local error)
// and body is the raw JSON response (read it with DCC_Json*).
// The natives return false immediately on invalid arguments; once
// they return true the callback fires exactly once.
//
// Poll vote forwards need the GUILD_MESSAGE_POLLS /
// DIRECT_MESSAGE_POLLS intents (both are in DCC_INTENT_ALL, the
// default mask). Message content in DCC_OnMessageCreate/Update
// needs the privileged MESSAGE_CONTENT intent.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for REST response bodies

#define EXAMPLE_CHANNEL_ID "123456789012345678"
#define EXAMPLE_MESSAGE_ID "123456789012345679"

main()
{
	print("Discord Connector - message domain example");
}

public OnGameModeInit()
{
	// Fetch one message by id (works uncached); the tag argument
	// rides along through the "i" format specifier.
	DCC_FetchMessage(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
		"OnMessageFetched", "i", 1);

	// Last 10 messages of the channel (body = JSON array).
	DCC_FetchChannelMessages(EXAMPLE_CHANNEL_ID, 10, "", "", "",
		"OnHistoryFetched");

	// Reply without pinging the replied-to user, and suppress
	// link embeds. sticker_ids would be "id1,id2" (max 3).
	DCC_SendMessageEx(EXAMPLE_CHANNEL_ID, "replying quietly",
		EXAMPLE_MESSAGE_ID, true,
		"{\"parse\":[],\"replied_user\":false}", "",
		DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS, false, "OnMessageSent");

	// One file attachment (multipart). The path is on the server
	// disk; filename/content_type default from the path.
	DCC_SendMessageWithAttachment(EXAMPLE_CHANNEL_ID, "see attachment",
		"scriptfiles/report.txt", "", "text/plain",
		"", "", "", 0, "OnMessageSent");

	// Poll: answers are '|' separated, duration in hours.
	DCC_CreatePollMessage(EXAMPLE_CHANNEL_ID, "Best map?",
		"Los Santos|San Fierro|Las Venturas", "", 24, false,
		DCC_POLL_LAYOUT_DEFAULT, "OnMessageSent");

	// Pin, react, then list who reacted. Emoji accepts a unicode
	// character, "name:id" or "<:name:id>".
	DCC_PinMessage(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
		"pinned by example gamemode", "OnRestDone", "s", "pin");
	DCC_AddMessageReaction(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
		"👍", "OnRestDone", "s", "add reaction");
	DCC_FetchMessageReactions(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
		"👍", DCC_REACTION_TYPE_NORMAL, "", 25,
		"OnReactionsFetched");
	DCC_FetchChannelPins(EXAMPLE_CHANNEL_ID, "", 50, "OnPinsFetched");

	// Edit by id: keep content, drop embeds, suppress embeds.
	// DCC_EditMessageById(channel, message, "", false, "[]", "",
	//     DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS, "OnRestDone", "s", "edit");

	// Bulk delete (2-100 comma-separated ids, < 2 weeks old),
	// crosspost, end a poll, delete one message: same shape.
	// DCC_BulkDeleteMessages(EXAMPLE_CHANNEL_ID,
	//     "111111111111111111,222222222222222222", "cleanup",
	//     "OnRestDone", "s", "bulk delete");
	// DCC_CrosspostMessage(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
	//     "OnRestDone", "s", "crosspost");
	// DCC_EndPoll(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
	//     "OnRestDone", "s", "end poll");
	// DCC_FetchPollAnswerVoters(EXAMPLE_CHANNEL_ID,
	//     EXAMPLE_MESSAGE_ID, 1, "", 25, "OnVotersFetched");
	// DCC_DeleteMessageById(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
	//     "example cleanup", "OnRestDone", "s", "delete");
	// DCC_RemoveOwnMessageReaction(EXAMPLE_CHANNEL_ID,
	//     EXAMPLE_MESSAGE_ID, "👍", "OnRestDone", "s", "unreact");
	// DCC_RemoveUserMessageReaction(EXAMPLE_CHANNEL_ID,
	//     EXAMPLE_MESSAGE_ID, "👍", "123456789012345680", "moderation",
	//     "OnRestDone", "s", "remove user reaction");
	// DCC_RemoveMessageEmojiReactions(EXAMPLE_CHANNEL_ID,
	//     EXAMPLE_MESSAGE_ID, "👍", "moderation",
	//     "OnRestDone", "s", "remove emoji reactions");
	// DCC_RemoveAllMessageReactions(EXAMPLE_CHANNEL_ID,
	//     EXAMPLE_MESSAGE_ID, "moderation",
	//     "OnRestDone", "s", "remove all reactions");
	// DCC_UnpinMessage(EXAMPLE_CHANNEL_ID, EXAMPLE_MESSAGE_ID,
	//     "example cleanup", "OnRestDone", "s", "unpin");
	return 1;
}

forward OnMessageFetched(status, const body[], tag);
public OnMessageFetched(status, const body[], tag)
{
	new content[256], author_id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "content", content);
	DCC_JsonGetString(body, "author.id", author_id);
	printf("[message] fetch tag=%d status=%d author=%s content=%s",
		tag, status, author_id, content);
	return 1;
}

forward OnHistoryFetched(status, const body[]);
public OnHistoryFetched(status, const body[])
{
	printf("[message] history status=%d count=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnMessageSent(status, const body[]);
public OnMessageSent(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[message] sent status=%d id=%s", status, id);
	return 1;
}

forward OnRestDone(status, const body[], const what[]);
public OnRestDone(status, const body[], const what[])
{
	printf("[message] %s status=%d", what, status);
	return 1;
}

forward OnReactionsFetched(status, const body[]);
public OnReactionsFetched(status, const body[])
{
	printf("[message] reactions status=%d users=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnPinsFetched(status, const body[]);
public OnPinsFetched(status, const body[])
{
	printf("[message] pins status=%d items=%d has_more=%d",
		status, DCC_JsonArraySize(body, "items"),
		_:DCC_JsonGetBool(body, "has_more"));
	return 1;
}

forward OnVotersFetched(status, const body[]);
public OnVotersFetched(status, const body[])
{
	printf("[message] poll voters status=%d users=%d",
		status, DCC_JsonArraySize(body, "users"));
	return 1;
}

// ---- new dispatch forwards ----
// Pawn ids are DCC_INVALID_* when the object is not cached; the
// snowflake strings are always valid. guild_id is "" in DMs.

public DCC_OnMessageUpdate(DCC_Message:message, DCC_Channel:channel,
	DCC_Guild:guild, const message_id[], const channel_id[],
	const guild_id[])
{
	// The cache was refreshed before this forward, so the getters
	// already see the edited content/fields.
	new content[256], edited[33];
	new type, flags, attachments;
	new bool:pinned, bool:has_poll;
	if (message != DCC_INVALID_MESSAGE)
	{
		DCC_GetMessageContent(message, content);
		DCC_GetMessageEditedTimestamp(message, edited);
		DCC_GetMessageType(message, type);
		DCC_GetMessageFlags(message, flags);
		DCC_GetMessageAttachmentCount(message, attachments);
		DCC_IsMessagePinned(message, pinned);
		DCC_HasMessagePoll(message, has_poll);
	}
	printf("[message] update id=%s channel=%s guild=%s type=%d "
		"flags=%d attachments=%d pinned=%d poll=%d edited=%s "
		"content=%s",
		message_id, channel_id, guild_id, type, flags, attachments,
		_:pinned, _:has_poll, edited, content);
	return 1;
}

public DCC_OnMessageDeleteBulk(DCC_Channel:channel, DCC_Guild:guild,
	const channel_id[], const guild_id[],
	const message_ids[][DCC_ID_SIZE], count)
{
	printf("[message] bulk delete channel=%s guild=%s count=%d",
		channel_id, guild_id, count);
	for (new i = 0; i < count; i++)
		printf("[message]   deleted %s", message_ids[i]);
	return 1;
}

public DCC_OnChannelPinsUpdate(DCC_Channel:channel, DCC_Guild:guild,
	const channel_id[], const guild_id[],
	const last_pin_timestamp[])
{
	printf("[message] pins update channel=%s guild=%s last_pin=%s",
		channel_id, guild_id, last_pin_timestamp);
	return 1;
}

public DCC_OnMessagePollVoteAdd(DCC_Message:message,
	DCC_Channel:channel, DCC_Guild:guild, DCC_User:user,
	const message_id[], const channel_id[], const guild_id[],
	const user_id[], answer_id)
{
	printf("[message] poll vote+ message=%s channel=%s user=%s "
		"answer=%d", message_id, channel_id, user_id, answer_id);
	return 1;
}

public DCC_OnMessagePollVoteRemove(DCC_Message:message,
	DCC_Channel:channel, DCC_Guild:guild, DCC_User:user,
	const message_id[], const channel_id[], const guild_id[],
	const user_id[], answer_id)
{
	printf("[message] poll vote- message=%s channel=%s user=%s "
		"answer=%d", message_id, channel_id, user_id, answer_id);
	return 1;
}

public DCC_OnTypingStart(DCC_Channel:channel, DCC_Guild:guild,
	DCC_User:user, const channel_id[], const guild_id[],
	const user_id[], timestamp)
{
	printf("[message] typing channel=%s guild=%s user=%s at=%d",
		channel_id, guild_id, user_id, timestamp);
	return 1;
}
