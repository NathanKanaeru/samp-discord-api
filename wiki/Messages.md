# Messages

Discord messages flow through the connector both ways: incoming messages (gateway events) become `DCC_Message:` handles delivered to your callbacks, and outgoing messages are produced by the channel and interaction APIs. This page covers everything you can do with a message handle on the Pawn side.

* [Message lifecycle](#message-lifecycle) — how Pawn handles are created and freed.
* [Reading a message](#reading-a-message) — author, content, mentions, channel, ID.
* [Sending](#sending) — handle-based sends plus the typed REST send natives (reply, stickers, attachments, full-field JSON).
* [Editing](#editing) — handle edit plus full-field edit by snowflake.
* [Deleting](#deleting) — single, bulk, crosspost.
* [Pins and polls](#pins-and-polls).
* [Message forwards](#message-forwards) — update/delete/pin/poll-vote/typing events.
* [Persistence and caching](#persistence-and-caching) — keep messages alive across callbacks.
* [Reactions](#reactions) — see [[Emojis and Reactions]].
* [Reference](#reference).

## Message lifecycle

When the gateway delivers a `MESSAGE_CREATE`, the connector:

1. Builds a `DCC_Message:` handle and fires `DCC_OnMessageCreate`.
2. After your handler returns, the message is **freed automatically** unless you mark it persistent with `DCC_SetMessagePersistent(message, true)` or you stash its `DCC_Message:` value via `DCC_GetCreatedMessage` after a `DCC_SendChannelMessage*` call.

This means: if you want to edit or react to a message later, set it persistent. Otherwise the handle becomes invalid as soon as `DCC_OnMessageCreate` returns.

## Reading a message

```pawn
public DCC_OnMessageCreate(DCC_Message:message)
{
    // Author
    new DCC_User:author;
    DCC_GetMessageAuthor(message, author);

    // Content
    new content[2001];
    DCC_GetMessageContent(message, content);

    // Channel and id
    new DCC_Channel:channel;
    DCC_GetMessageChannel(message, channel);

    new id_buf[DCC_ID_SIZE];
    DCC_GetMessageId(message, id_buf);

    // Flags
    new bool:tts, bool:everyone;
    DCC_IsMessageTts              (message, tts);
    DCC_IsMessageMentioningEveryone(message, everyone);

    // Mentioned users
    new umc;
    DCC_GetMessageUserMentionCount(message, umc);
    for (new i = 0; i < umc; i++)
    {
        new DCC_User:u;
        DCC_GetMessageUserMention(message, i, u);
        new uname[DCC_USERNAME_SIZE];
        DCC_GetUserName(u, uname);
        printf("mentioned user: %s", uname);
    }

    // Mentioned roles
    new rmc;
    DCC_GetMessageRoleMentionCount(message, rmc);
    for (new i = 0; i < rmc; i++)
    {
        new DCC_Role:r;
        DCC_GetMessageRoleMention(message, i, r);
    }
    return 1;
}
```

> Reading the actual user-typed text requires the **Message Content Intent** to be enabled in the Discord Developer Portal. Without it, `DCC_GetMessageContent` returns an empty string for messages that do not mention the bot.

## Sending

The handle-based sends cover plain text, embeds, and components:

```pawn
DCC_SendChannelMessage(channel, "Server restarting in 5 minutes.");
DCC_SendChannelEmbedMessage(channel, embed, "optional text");
DCC_SendChannelMessageEx(channel, "Pick one:", embed, rows, 1);
```

The typed REST natives address the channel by snowflake id, so they also
work for channels that are not in the cache. They are asynchronous: they
return `bool` (`true` = queued, `false` = invalid arguments, nothing sent)
and report through an optional callback
`public MyCallback(status, const body[], ...)` where `status` is the HTTP
status (`0` = never sent / network failure) and `body` is the raw JSON
response (truncated to 64 KiB). See [[Extended API]] for the shared
conventions.

```pawn
// Reply + allowed_mentions + stickers (comma-separated, max 3) + flags + tts.
// content may be "" only when sticker_ids is given.
DCC_SendMessageEx(channel_id, "pong", reply_message_id, true,
    "{\"parse\":[\"users\"],\"replied_user\":false}",
    "", DCC_MESSAGE_FLAG_SUPPRESS_NOTIFICATIONS, false, "OnSent");

// One file attachment (multipart, read from the server disk, max 25 MiB)
DCC_SendMessageWithAttachment(channel_id, "see log", "scriptfiles/server.log");

// Full create field set as JSON. Unknown keys are rejected. Keys include
// embeds/components (arrays, max 10/40), allowed_mentions,
// message_reference (reply or forward), sticker_ids, flags, tts, nonce +
// enforce_nonce, thread_name + applied_tags (forum/media posts), poll,
// shared_client_theme, and attachments via "files" (CSV or array of server
// paths, max 10, 25 MiB total) and/or "attachments" metadata objects.
// At least one of content/embeds/components/sticker_ids/poll/
// message_reference/soundboard_sound_id/attachments is required.
DCC_SendMessageFull(channel_id, "Report attached",
    "{\"files\":[\"scriptfiles/report.txt\"],\"flags\":4096}", "OnSent");
```

Message flags for sends: `DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS` (4) and
`DCC_MESSAGE_FLAG_SUPPRESS_NOTIFICATIONS` (4096). The full flag set
(`DCC_MESSAGE_FLAG_CROSSPOSTED`, `..._HAS_THREAD`, `..._EPHEMERAL`,
`..._IS_VOICE_MESSAGE`, `..._COMPONENTS_V2`, …) is listed in
[[Extended API]]; cached messages expose their raw flags via
`DCC_GetMessageFlags`.

Fetching existing messages by snowflake:

```pawn
DCC_FetchMessage(channel_id, message_id, "OnFetched");        // one message
DCC_FetchChannelMessages(channel_id, 50, "", "", "", "OnHistory"); // newest first, limit 1-100,
                                                                   // at most one of before/after/around
DCC_SearchGuildMessagesEx(guild_id, "{\"content\":\"restart\"}", "OnSearch"); // full filter set;
                                                                   // 202 + retry_after = index not ready
```

## Editing

```pawn
DCC_EditMessage(message, "edited content");

// or, with a different embed:
new DCC_Embed:e = DCC_CreateEmbed("New title", "Updated body");
DCC_EditMessage(message, "see embed", e);
```

The embed handle is consumed and freed by the call. The message handle must
still be valid (persistent or freshly created — see below).

By snowflake, without a cached handle:

```pawn
// set_content=false leaves content untouched; embeds_json "[]" removes all
// embeds, "" leaves them; flags -1 = unchanged.
DCC_EditMessageById(channel_id, message_id, "edited", true, "", "", -1, "OnEdited");

// Full-field edit: components (array, max 40; "[]" removes all),
// allowed_mentions, flags (0 or SUPPRESS_EMBEDS only), and attachment
// replacement. Attachments absent = keep current set, "attachments":[]
// removes all, {"id":"<existing snowflake>"} keeps one, and keep+upload
// mixes in the same multipart PATCH.
DCC_EditMessageFull(channel_id, message_id,
    "{\"content\":\"done\",\"components\":[]}", "OnEdited");
```

## Deleting

```pawn
DCC_DeleteMessage(message);
```

Removes the message on Discord. The Pawn handle is freed automatically afterwards.

If you only want to drop the **local cache entry** without touching Discord, use
`DCC_DeleteInternalMessage`:

```pawn
DCC_DeleteInternalMessage(message);
```

That is useful for persistent messages you no longer want to keep tracking.

By snowflake:

```pawn
DCC_DeleteMessageById(channel_id, message_id, "cleanup", "OnDeleted");
// Bulk delete: comma-separated ids, 2-100, each younger than 2 weeks
// (older ids fail the whole request with 400).
DCC_BulkDeleteMessages(channel_id, "111...,222...", "spam wave", "OnDeleted");
// Crosspost an announcement-channel message to following channels.
DCC_CrosspostMessage(channel_id, message_id, "OnCrossposted");
```

## Pins and polls

```pawn
DCC_PinMessage(channel_id, message_id, "rules", "OnPinned");
DCC_UnpinMessage(channel_id, message_id, "", "OnUnpinned");
// Body: {"items":[{"pinned_at":"...","message":{...}}],"has_more":bool}
DCC_FetchChannelPins(channel_id, "", 50, "OnPins");

// Poll: question max 300 chars, answers '|' separated (1-10, max 55 each),
// duration 1-768 hours.
DCC_CreatePollMessage(channel_id, "Restart tonight?", "Yes|No|Later",
    "", 24, false, DCC_POLL_LAYOUT_DEFAULT, "OnPoll");
// answer_id is the 1-based answer index; body is {"users":[...]}.
DCC_FetchPollAnswerVoters(channel_id, message_id, 1, "", 25, "OnVoters");
DCC_EndPoll(channel_id, message_id, "OnPollEnded");  // expire early
```

## Message forwards

Beyond `DCC_OnMessageCreate` / `DCC_OnMessageDelete` /
`DCC_OnMessageReaction`, these fire even when the message is not cached —
snowflake strings are always passed and the Pawn handles are
`DCC_INVALID_*` for uncached objects (`guild_id` is `""` for DMs):

```pawn
forward DCC_OnMessageUpdate(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
forward DCC_OnMessageDeleteBulk(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const message_ids[][DCC_ID_SIZE], count);
forward DCC_OnChannelPinsUpdate(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const last_pin_timestamp[]);
forward DCC_OnMessagePollVoteAdd(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
forward DCC_OnMessagePollVoteRemove(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
forward DCC_OnTypingStart(DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const channel_id[], const guild_id[], const user_id[], timestamp);
// Always-fire variants (cached or not). When the message IS cached the
// legacy forward fires first, then the Ex one — handle one or the other.
forward DCC_OnMessageDeleteEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
forward DCC_OnMessageReactionEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type, const message_id[], const channel_id[], const guild_id[], const user_id[], const emoji_id[], const emoji_name[], bool:burst, reaction_kind);
```

Poll-vote forwards need the `GUILD_MESSAGE_POLLS` /
`DIRECT_MESSAGE_POLLS` intents (both in the default `DCC_INTENT_ALL`).

## Persistence and caching

By default, message handles are short-lived. There are two ways to make a message handle stick around so you can edit or react to it later.

### Persistent messages

```pawn
public DCC_OnMessageCreate(DCC_Message:message)
{
    new content[64];
    DCC_GetMessageContent(message, content);
    if (!strcmp(content, "!status"))
    {
        // Mark this incoming message as persistent so we can edit it later.
        DCC_SetMessagePersistent(message, true);
        new DCC_Message:cached = message;

        // Later... edit it from somewhere else
        DCC_EditMessage(cached, "Status: OK");
    }
    return 1;
}
```

### Capturing a message after sending

`DCC_SendChannelMessage*` is fire-and-forget by default. To capture the resulting `DCC_Message:` handle, pass a callback. Inside that callback, `DCC_GetCreatedMessage()` returns the freshly-posted message:

```pawn
forward OnRulesPosted();
public  OnRulesPosted()
{
    new DCC_Message:msg = DCC_GetCreatedMessage();
    DCC_SetMessagePersistent(msg, true);  // keep it forever
}

DCC_SendChannelMessage(rules_channel, "Server rules:\n1. ...", "OnRulesPosted");
```

### Loading an existing message into the cache

If you know the snowflake of a message that already exists on Discord (for example, a sticky info post stored in your config), you can pull it into the cache and get a handle:

```pawn
forward OnRulesLoaded();
public  OnRulesLoaded()
{
    new DCC_Message:msg = DCC_GetCreatedMessage();
    DCC_SetMessagePersistent(msg, true);
    g_RulesMessage = msg;
}

DCC_CacheChannelMessage("rules_channel_id", "rules_message_id", "OnRulesLoaded");
```

## Reactions

See [[Emojis and Reactions]] for `DCC_CreateReaction`, `DCC_DeleteMessageReaction`, and the `DCC_OnMessageReaction` callback.

## Reference

```pawn
// metadata
DCC_GetMessageId             (DCC_Message:message, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
DCC_GetMessageChannel        (DCC_Message:message, &DCC_Channel:channel);
DCC_GetMessageAuthor         (DCC_Message:message, &DCC_User:author);
DCC_GetMessageContent        (DCC_Message:message, dest[], max_size = sizeof dest);
DCC_IsMessageTts             (DCC_Message:message, &bool:is_tts);
DCC_IsMessageMentioningEveryone(DCC_Message:message, &bool:mentions_everyone);
DCC_GetMessageUserMentionCount (DCC_Message:message, &count);
DCC_GetMessageUserMention      (DCC_Message:message, offset, &DCC_User:user);
DCC_GetMessageRoleMentionCount (DCC_Message:message, &count);
DCC_GetMessageRoleMention      (DCC_Message:message, offset, &DCC_Role:role);

// modify
DCC_EditMessage              (DCC_Message:message, const content[], DCC_Embed:embed = DCC_Embed:0);
DCC_DeleteMessage            (DCC_Message:message);          // delete on Discord
DCC_DeleteInternalMessage    (DCC_Message:message);          // free local handle only
DCC_SetMessagePersistent     (DCC_Message:message, bool:persistent);

// retrieval
DCC_Message:DCC_GetCreatedMessage();                          // for SendChannelMessage callbacks
DCC_CacheChannelMessage      (const channel_id[DCC_ID_SIZE],
                              const message_id[DCC_ID_SIZE],
                              const callback[] = "",
                              const format[]   = "", {Float,_}:...);
```

## Extended (typed REST) natives

All typed REST message natives (snowflake-id addressed, callback
`status`/`body` convention from [[Extended API]]):

```pawn
native bool:DCC_FetchMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_FetchChannelMessages(const channel_id[], limit = 50, const before_id[] = "", const after_id[] = "", const around_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_SendMessageEx(const channel_id[], const content[], const reply_message_id[] = "", bool:fail_if_reply_missing = true, const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, bool:tts = false, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_SendMessageWithAttachment(const channel_id[], const content[], const file_path[], const filename[] = "", const content_type[] = "", const reply_message_id[] = "", const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_SendMessageFull(const channel_id[], const content[], const options_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CreatePollMessage(const channel_id[], const question[], const answers[], const content[] = "", duration_hours = 24, bool:allow_multiselect = false, layout_type = DCC_POLL_LAYOUT_DEFAULT, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EditMessageById(const channel_id[], const message_id[], const content[], bool:set_content = true, const embeds_json[] = "", const allowed_mentions_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EditMessageFull(const channel_id[], const message_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteMessageById(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_BulkDeleteMessages(const channel_id[], const message_ids[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CrosspostMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_PinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_UnpinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_FetchChannelPins(const channel_id[], const before_timestamp[] = "", limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_FetchPollAnswerVoters(const channel_id[], const message_id[], answer_id, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EndPoll(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_SearchGuildMessagesEx(const guild_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);

// cached-message field getters (sentinels when the payload lacked the field)
native bool:DCC_GetMessageType(DCC_Message:message, &type);           // -1 unknown
native bool:DCC_IsMessagePinned(DCC_Message:message, &bool:is_pinned);
native bool:DCC_GetMessageTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
native bool:DCC_GetMessageEditedTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
native bool:DCC_GetMessageFlags(DCC_Message:message, &flags);
native bool:DCC_GetMessageAttachmentCount(DCC_Message:message, &count);
native bool:DCC_GetMessageEmbedCount(DCC_Message:message, &count);
native bool:DCC_HasMessagePoll(DCC_Message:message, &bool:has_poll);
```

Reaction REST natives are listed in [[Emojis and Reactions]].
