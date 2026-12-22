# API Reference

Every native exported by `discord-connector.inc` — **574 natives**, grouped by domain, each with its exact Pawn signature from the shipped include. The include is authoritative; if this page and `discord-connector.inc` ever disagree, the include wins. Conventions for the typed REST natives (snowflake ids, the `(status, body, …)` callback shape, audit reasons) are in [[Extended API]]; callbacks are listed in [[Callbacks]] and constants in [[Constants]].

| Domain | Natives |
|---|---:|
| [Messages, reactions & polls](#messages-reactions--polls) | 54 |
| [Channels & threads](#channels--threads) | 66 |
| [Guilds](#guilds) | 67 |
| [Members](#members) | 43 |
| [Roles & permissions](#roles--permissions) | 42 |
| [Users & bot](#users--bot) | 40 |
| [Embeds](#embeds) | 13 |
| [Components & modals](#components--modals) | 23 |
| [Interactions & application commands](#interactions--application-commands) | 52 |
| [Emoji, stickers & soundboard](#emoji-stickers--soundboard) | 39 |
| [Webhooks](#webhooks) | 17 |
| [Invites](#invites) | 15 |
| [AutoMod](#automod) | 5 |
| [Scheduled events & stage](#scheduled-events--stage) | 12 |
| [Application, lobby, SKU & entitlements](#application-lobby-sku--entitlements) | 45 |
| [CDN URL builders](#cdn-url-builders) | 27 |
| [Generic REST, JSON & gateway](#generic-rest-json--gateway) | 13 |
| [Misc](#misc) | 1 |
| **Total** | **574** |

Two `stock` helpers ship in the include alongside the natives: `DCC_ClearBotNickname(guild)` and `DCC_ClearBotActivity()`.

---

## Messages, reactions & polls (54)

See also: [[Messages]] · [[Emojis and Reactions]].

### `DCC_SendChannelMessage`

Send channel message over REST; the result arrives in the callback.

```pawn
DCC_SendChannelMessage(DCC_Channel:channel, const message[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendChannelMessageEx`

Send channel message (extended variant) over REST; the result arrives in the callback.

```pawn
DCC_SendChannelMessageEx(DCC_Channel:channel, const message[], DCC_Embed:embed, DCC_ActionRow:rows[], rows_size, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetMessageId`

Read message ID.

```pawn
DCC_GetMessageId(DCC_Message:message, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
```

### `DCC_GetMessageChannel`

Read message channel.

```pawn
DCC_GetMessageChannel(DCC_Message:message, &DCC_Channel:channel);
```

### `DCC_GetMessageAuthor`

Read message author.

```pawn
DCC_GetMessageAuthor(DCC_Message:message, &DCC_User:author);
```

### `DCC_GetMessageContent`

Read message content.

```pawn
DCC_GetMessageContent(DCC_Message:message, dest[], max_size = sizeof dest);
```

### `DCC_IsMessageTts`

Check message TTS.

```pawn
DCC_IsMessageTts(DCC_Message:message, &bool:is_tts);
```

### `DCC_IsMessageMentioningEveryone`

Check message mentioning everyone.

```pawn
DCC_IsMessageMentioningEveryone(DCC_Message:message, &bool:mentions_everyone);
```

### `DCC_GetMessageUserMentionCount`

Read message user mention count.

```pawn
DCC_GetMessageUserMentionCount(DCC_Message:message, &mentioned_user_count);
```

### `DCC_GetMessageUserMention`

Read message user mention.

```pawn
DCC_GetMessageUserMention(DCC_Message:message, offset, &DCC_User:mentioned_user);
```

### `DCC_GetMessageRoleMentionCount`

Read message role mention count.

```pawn
DCC_GetMessageRoleMentionCount(DCC_Message:message, &mentioned_role_count);
```

### `DCC_GetMessageRoleMention`

Read message role mention.

```pawn
DCC_GetMessageRoleMention(DCC_Message:message, offset, &DCC_Role:mentioned_role);
```

### `DCC_DeleteMessage`

Delete message.

```pawn
DCC_DeleteMessage(DCC_Message:message);
```

### `DCC_GetCreatedMessage`

Inside a send-message result callback, get the created message handle. (For use in DCC_SendChannelMessage result callback.)

```pawn
DCC_Message:DCC_GetCreatedMessage();
```

### `DCC_DeleteInternalMessage`

Delete a message from the internal cache without a REST call. (This deletes a stored message, this DOES NOT delete it on discord, this is for persistent messages.)

```pawn
DCC_DeleteInternalMessage(DCC_Message:message);
```

### `DCC_EditMessage`

Edit message.

```pawn
DCC_EditMessage(DCC_Message:message, const content[], DCC_Embed:embed = DCC_Embed:0);
```

### `DCC_SetMessagePersistent`

Keep a cached message after its callback instead of evicting it (or release it).

```pawn
DCC_SetMessagePersistent(DCC_Message:message, bool:persistent);
```

### `DCC_CacheChannelMessage`

Fetch a message into the cache so the cached-message getters can read it.

```pawn
DCC_CacheChannelMessage(const channel_id[DCC_ID_SIZE], const message_id[DCC_ID_SIZE], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateReaction`

Create reaction.

```pawn
DCC_CreateReaction(DCC_Message:message, DCC_Emoji:reaction_emoji);
```

### `DCC_DeleteMessageReaction`

If reaction_emoji is 0 (default value) this will delete ALL of the reactions on the message.

```pawn
DCC_DeleteMessageReaction(DCC_Message:message, DCC_Emoji:reaction_emoji = DCC_Emoji:0);
```

### `DCC_FetchMessage`

GET one message; body is the message object.

```pawn
bool:DCC_FetchMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchChannelMessages`

GET channel history; body is a JSON array of message objects, newest first. limit 1-100; give at most one cursor (before_id / after_id / around_id, "" for none).

```pawn
bool:DCC_FetchChannelMessages(const channel_id[], limit = 50, const before_id[] = "", const after_id[] = "", const around_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendMessageEx`

POST a message with the fields DCC_SendChannelMessage lacks: reply reference, allowed_mentions, sticker_ids (comma-separated, max 3), flags and tts. content may be "" only with sticker_ids.

```pawn
bool:DCC_SendMessageEx(const channel_id[], const content[], const reply_message_id[] = "", bool:fail_if_reply_missing = true, const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, bool:tts = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendMessageWithAttachment`

POST a message with one file attachment (multipart).

```pawn
bool:DCC_SendMessageWithAttachment(const channel_id[], const content[], const file_path[], const filename[] = "", const content_type[] = "", const reply_message_id[] = "", const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreatePollMessage`

POST a poll message. question max 300 chars; answers is '|' separated ("Yes|No|Maybe"), 1-10 answers of max 55 chars; duration_hours 1-768.

```pawn
bool:DCC_CreatePollMessage(const channel_id[], const question[], const answers[], const content[] = "", duration_hours = 24, bool:allow_multiselect = false, layout_type = DCC_POLL_LAYOUT_DEFAULT, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditMessageById`

PATCH a message by id. set_content=false leaves the content untouched (content="" with set_content=true clears it). embeds_json is a JSON array of embed objects ("[]" removes all embeds, "" leaves them).

```pawn
bool:DCC_EditMessageById(const channel_id[], const message_id[], const content[], bool:set_content = true, const embeds_json[] = "", const allowed_mentions_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteMessageById`

DELETE one message by id (204, empty body).

```pawn
bool:DCC_DeleteMessageById(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkDeleteMessages`

Bulk delete: message_ids is comma-separated, 2-100 ids, each younger than 2 weeks (Discord rule; older ids fail the whole request with 400).

```pawn
bool:DCC_BulkDeleteMessages(const channel_id[], const message_ids[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CrosspostMessage`

Crosspost an announcement-channel message to following channels.

```pawn
bool:DCC_CrosspostMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_PinMessage`

Pin / unpin (204, empty body).

```pawn
bool:DCC_PinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UnpinMessage`

Unpin message over REST; the result arrives in the callback.

```pawn
bool:DCC_UnpinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchChannelPins`

GET channel pins. Body: {"items":[{"pinned_at":"...","message":{...}}],"has_more":bool} limit 1-50; before_timestamp is an ISO8601 pinned_at cursor ("" for the first page).

```pawn
bool:DCC_FetchChannelPins(const channel_id[], const before_timestamp[] = "", limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddMessageReaction`

Add / remove the bot's own reaction (204, empty body).

```pawn
bool:DCC_AddMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveOwnMessageReaction`

Remove own message reaction over REST; the result arrives in the callback.

```pawn
bool:DCC_RemoveOwnMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveUserMessageReaction`

Remove one user's reaction.

```pawn
bool:DCC_RemoveUserMessageReaction(const channel_id[], const message_id[], const emoji[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveMessageEmojiReactions`

Remove every reaction of one emoji / all reactions at all.

```pawn
bool:DCC_RemoveMessageEmojiReactions(const channel_id[], const message_id[], const emoji[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveAllMessageReactions`

Remove all message reactions over REST; the result arrives in the callback.

```pawn
bool:DCC_RemoveAllMessageReactions(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchMessageReactions`

GET the users who reacted with an emoji; body is a JSON array of user objects. reaction_type: -1 = Discord default (normal), DCC_REACTION_TYPE_NORMAL, DCC_REACTION_TYPE_BURST.

```pawn
bool:DCC_FetchMessageReactions(const channel_id[], const message_id[], const emoji[], reaction_type = -1, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchPollAnswerVoters`

GET voters of one poll answer; body is {"users":[...]}. answer_id is the 1-based answer index. after_user_id paginates, limit 1-100.

```pawn
bool:DCC_FetchPollAnswerVoters(const channel_id[], const message_id[], answer_id, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EndPoll`

End (expire) a poll early. Body is the updated message object; a cached copy is refreshed.

```pawn
bool:DCC_EndPoll(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetMessageType`

Same shape as the existing message getters.

```pawn
bool:DCC_GetMessageType(DCC_Message:message, &type);
```

### `DCC_IsMessagePinned`

Check message pinned.

```pawn
bool:DCC_IsMessagePinned(DCC_Message:message, &bool:is_pinned);
```

### `DCC_GetMessageTimestamp`

ISO8601 timestamps; edited is "" when never edited/unknown.

```pawn
bool:DCC_GetMessageTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
```

### `DCC_GetMessageEditedTimestamp`

Read message edited timestamp.

```pawn
bool:DCC_GetMessageEditedTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
```

### `DCC_GetMessageFlags`

Raw message flags bitfield (0 when none/unknown).

```pawn
bool:DCC_GetMessageFlags(DCC_Message:message, &flags);
```

### `DCC_GetMessageAttachmentCount`

Read message attachment count.

```pawn
bool:DCC_GetMessageAttachmentCount(DCC_Message:message, &count);
```

### `DCC_GetMessageEmbedCount`

Read message embed count.

```pawn
bool:DCC_GetMessageEmbedCount(DCC_Message:message, &count);
```

### `DCC_HasMessagePoll`

Check message poll.

```pawn
bool:DCC_HasMessagePoll(DCC_Message:message, &bool:has_poll);
```

### `DCC_SearchGuildMessages`

GET /guilds/{guild.id}/messages/search (at least one filter; limit 1-25, offset 0-9975)

```pawn
bool:DCC_SearchGuildMessages(const guild_id[], const content[] = "", const author_id[] = "", const channel_id[] = "", limit = 25, offset = 0, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateThreadFromMessage`

POST /channels/{id}/messages/{message.id}/threads.

```pawn
bool:DCC_CreateThreadFromMessage(DCC_Channel:channel, const message_id[], const name[], auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildDefaultMessageNotifications`

Read guild default message notifications.

```pawn
bool:DCC_GetGuildDefaultMessageNotifications(DCC_Guild:guild, &level);
```

### `DCC_SendMessageFull`

POST a message with the full create field set. options_json keys (unknown keys are rejected): content (only when the content argument is ""), embeds (array, max 10), components (array, max 40), allowed_mentions (object, …

```pawn
bool:DCC_SendMessageFull(const channel_id[], const content[], const options_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditMessageFull`

PATCH a message with components and attachment replacement. options_json keys: content (string, or null to clear), embeds (array max 10 or null), components (array max 40 or null; "[]" removes all), allowed_mentions, …

```pawn
bool:DCC_EditMessageFull(const channel_id[], const message_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SearchGuildMessagesEx`

GET /guilds/{guild.id}/messages/search, full filter set. options_json keys, at least one filter required: content, author_id / channel_id / mentions (snowflake or array, max 100 each), mention_everyone, has …

```pawn
bool:DCC_SearchGuildMessagesEx(const guild_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Channels & threads (66)

See also: [[Channels]].

### `DCC_FindChannelByName`

Find the cached channel by name.

```pawn
DCC_Channel:DCC_FindChannelByName(const channel_name[]);
```

### `DCC_FindChannelById`

Find the cached channel by ID.

```pawn
DCC_Channel:DCC_FindChannelById(const channel_id[]);
```

### `DCC_GetChannelId`

Read channel ID.

```pawn
DCC_GetChannelId(DCC_Channel:channel, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetChannelType`

Read channel type.

```pawn
DCC_GetChannelType(DCC_Channel:channel, &DCC_ChannelType:type);
```

### `DCC_GetChannelGuild`

Read channel guild.

```pawn
DCC_GetChannelGuild(DCC_Channel:channel, &DCC_Guild:guild);
```

### `DCC_GetChannelName`

Read channel name.

```pawn
DCC_GetChannelName(DCC_Channel:channel, dest[], max_size = sizeof dest);
```

### `DCC_GetChannelTopic`

Read channel topic.

```pawn
DCC_GetChannelTopic(DCC_Channel:channel, dest[], max_size = sizeof dest);
```

### `DCC_GetChannelPosition`

Read channel position.

```pawn
DCC_GetChannelPosition(DCC_Channel:channel, &position);
```

### `DCC_IsChannelNsfw`

Check channel NSFW.

```pawn
DCC_IsChannelNsfw(DCC_Channel:channel, &bool:is_nsfw);
```

### `DCC_GetChannelParentCategory`

Read channel parent category.

```pawn
DCC_GetChannelParentCategory(DCC_Channel:channel, &DCC_Channel:category);
```

### `DCC_SetChannelName`

Set channel name.

```pawn
DCC_SetChannelName(DCC_Channel:channel, const name[]);
```

### `DCC_SetChannelTopic`

Set channel topic.

```pawn
DCC_SetChannelTopic(DCC_Channel:channel, const topic[]);
```

### `DCC_SetChannelPosition`

Set channel position.

```pawn
DCC_SetChannelPosition(DCC_Channel:channel, position);
```

### `DCC_SetChannelNsfw`

Set channel NSFW.

```pawn
DCC_SetChannelNsfw(DCC_Channel:channel, bool:is_nsfw);
```

### `DCC_SetChannelParentCategory`

Set channel parent category.

```pawn
DCC_SetChannelParentCategory(DCC_Channel:channel, DCC_Channel:parent_category);
```

### `DCC_DeleteChannel`

Delete channel.

```pawn
DCC_DeleteChannel(DCC_Channel:channel);
```

### `DCC_GetGuildChannel`

Read guild channel.

```pawn
DCC_GetGuildChannel(DCC_Guild:guild, offset, &DCC_Channel:channel);
```

### `DCC_GetGuildChannelCount`

Read guild channel count.

```pawn
DCC_GetGuildChannelCount(DCC_Guild:guild, &count);
```

### `DCC_CreateGuildChannel`

Create guild channel over REST; the result arrives in the callback.

```pawn
DCC_CreateGuildChannel(DCC_Guild:guild, const name[], DCC_ChannelType:type, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetCreatedGuildChannel`

Inside a create-guild-channel result callback, get the created channel handle.

```pawn
DCC_Channel:DCC_GetCreatedGuildChannel();
```

### `DCC_FetchGuildChannels`

GET /guilds/{guild.id}/channels (REST fetch; also fills the channel cache)

```pawn
bool:DCC_FetchGuildChannels(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildActiveThreads`

PATCH /guilds/{guild.id}/channels. positions_json: JSON array of {id, position?, lock_permissions?, parent_id?}.

```pawn
bool:DCC_FetchGuildActiveThreads(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildSystemChannelId`

Read guild system channel ID.

```pawn
bool:DCC_GetGuildSystemChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_FetchChannel`

GET /channels/{id}; caches the channel, DCC_GetCreatedChannel() in cb.

```pawn
bool:DCC_FetchChannel(const channel_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyChannel`

PATCH /channels/{id}. parent_id "0" removes the parent; clearing a topic still goes through DCC_SetChannelTopic(channel, "").

```pawn
bool:DCC_ModifyChannel(DCC_Channel:channel, const name[] = "", const topic[] = "", nsfw = -1, rate_limit_per_user = -1, const parent_id[] = "", position = -1, bitrate = -1, user_limit = -1, flags = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyThread`

PATCH /channels/{thread.id}. applied_tags: comma-separated forum tag ids ("" unchanged, "0" clears all, max 5).

```pawn
bool:DCC_ModifyThread(DCC_Channel:thread, const name[] = "", archived = -1, locked = -1, invitable = -1, auto_archive_duration = -1, rate_limit_per_user = -1, const applied_tags[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyForumChannel`

PATCH /channels/{id} forum/media defaults.

```pawn
bool:DCC_ModifyForumChannel(DCC_Channel:channel, default_auto_archive_duration = -1, default_thread_rate_limit_per_user = -1, default_sort_order = -1, default_forum_layout = -1, const default_reaction_emoji_id[] = "", const default_reaction_emoji_name[] = "", const available_tags_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteChannelEx`

DELETE /channels/{id} with audit reason + callback.

```pawn
bool:DCC_DeleteChannelEx(DCC_Channel:channel, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FollowAnnouncementChannel`

POST /channels/{id}/followers: crosspost this announcement channel into webhook_channel.

```pawn
bool:DCC_FollowAnnouncementChannel(DCC_Channel:channel, DCC_Channel:webhook_channel, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_TriggerChannelTyping`

Show the bot as typing in a channel (by snowflake).

```pawn
bool:DCC_TriggerChannelTyping(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddGroupDmRecipient`

PUT /channels/{id}/recipients/{user.id} (group DM only). access_token is the recipient's OAuth2 token (gdm.join scope).

```pawn
bool:DCC_AddGroupDmRecipient(DCC_Channel:channel, const user_id[], const access_token[] = "", const nick[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveGroupDmRecipient`

DELETE /channels/{id}/recipients/{user.id} (group DM only)

```pawn
bool:DCC_RemoveGroupDmRecipient(DCC_Channel:channel, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildChannelPositions`

PATCH /guilds/{id}/channels. positions is a comma-separated list of "channel_id:position[:parent_id[:lock_permissions]]" entries (parent_id "0" = no parent), e.g.

```pawn
bool:DCC_ModifyGuildChannelPositions(DCC_Guild:guild, const positions[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SetVoiceChannelStatus`

PUT /channels/{id}/voice-status (voice/stage channels); "" clears.

```pawn
bool:DCC_SetVoiceChannelStatus(DCC_Channel:channel, const status[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateThread`

POST /channels/{id}/threads without a message. type is PUBLIC_THREAD/PRIVATE_THREAD (ANNOUNCEMENT_THREAD only under an announcement channel); invitable applies to private threads.

```pawn
bool:DCC_CreateThread(DCC_Channel:channel, const name[], DCC_ChannelType:type = PUBLIC_THREAD, auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY, invitable = -1, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateForumThread`

POST /channels/{id}/threads on a forum/media channel, with starter message content and optional comma-separated applied tag ids.

```pawn
bool:DCC_CreateForumThread(DCC_Channel:channel, const name[], const message_content[], const applied_tags[] = "", auto_archive_duration = -1, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_JoinThread`

PUT /channels/{thread.id}/thread-members/@me.

```pawn
bool:DCC_JoinThread(DCC_Channel:thread, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LeaveThread`

DELETE /channels/{thread.id}/thread-members/@me.

```pawn
bool:DCC_LeaveThread(DCC_Channel:thread, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListPublicArchivedThreads`

GET /channels/{id}/threads/archived/public; before is an ISO8601 timestamp.

```pawn
bool:DCC_ListPublicArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListPrivateArchivedThreads`

GET /channels/{id}/threads/archived/private (needs MANAGE_THREADS)

```pawn
bool:DCC_ListPrivateArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListJoinedPrivateArchivedThreads`

GET /channels/{id}/users/@me/threads/archived/private; before is a thread snowflake here, not a timestamp.

```pawn
bool:DCC_ListJoinedPrivateArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListActiveGuildThreads`

GET /guilds/{id}/threads/active; threads cached before the callback.

```pawn
bool:DCC_ListActiveGuildThreads(DCC_Guild:guild, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetCreatedChannel`

Inside a create-channel result callback, get the created channel handle.

```pawn
DCC_Channel:DCC_GetCreatedChannel();
```

### `DCC_GetChannelBitrate`

-1 when no payload has reported the field yet.

```pawn
DCC_GetChannelBitrate(DCC_Channel:channel, &bitrate);
```

### `DCC_GetChannelFlags`

Read channel flags.

```pawn
DCC_GetChannelFlags(DCC_Channel:channel, &flags);
```

### `DCC_IsChannelArchived`

Check channel archived.

```pawn
DCC_IsChannelArchived(DCC_Channel:thread, &bool:is_archived);
```

### `DCC_IsChannelLocked`

Check channel locked.

```pawn
DCC_IsChannelLocked(DCC_Channel:thread, &bool:is_locked);
```

### `DCC_GetChannelOwnerId`

Thread owner snowflake; empty dest for non-threads/unknown.

```pawn
DCC_GetChannelOwnerId(DCC_Channel:channel, dest[], max_size = sizeof dest);
```

### `DCC_GetChannelParentId`

Parent snowflake (category, or text/forum channel for threads); empty dest when there is no parent.

```pawn
DCC_GetChannelParentId(DCC_Channel:channel, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildVoiceState`

User_id "" = the bot itself (@me).

```pawn
bool:DCC_GetGuildVoiceState(const guild_id[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildVoiceState`

Options_json keys: channel_id, suppress, request_to_speak_timestamp (ISO8601/null, @me only).

```pawn
bool:DCC_ModifyGuildVoiceState(const guild_id[], const user_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateVoiceState`

Op 4 Update Voice State: join/move to a voice or stage channel, or leave voice with channel_id "".

```pawn
bool:DCC_UpdateVoiceState(const guild_id[], const channel_id[] = "", bool:self_mute = false, bool:self_deaf = false);
```

### `DCC_RequestChannelInfo`

Op 43 Request Channel Info: fields is a comma-separated subset of "status,voice_start_time" ("" = both).

```pawn
bool:DCC_RequestChannelInfo(const guild_id[], const fields[] = "");
```

### `DCC_CreateGuildChannelEx`

POST /guilds/{guild.id}/channels with every create field. options_json: name (required, 1-100), type (0 text, 2 voice, 4 category, 5 announcement, 13 stage, 14 directory, 15 forum, 16 media), topic (null or max 4096), …

```pawn
bool:DCC_CreateGuildChannelEx(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyChannelEx`

PATCH /channels/{channel.id} by snowflake (uncached channels work) with every modify field in one request, including rtc_region (null = automatic), video_quality_mode and the permission_overwrites array (null clears all …

```pawn
bool:DCC_ModifyChannelEx(const channel_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildRulesChannelId`

Read guild rules channel ID.

```pawn
bool:DCC_GetGuildRulesChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildPublicUpdatesChannelId`

Read guild public updates channel ID.

```pawn
bool:DCC_GetGuildPublicUpdatesChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildAfkChannelId`

Read guild AFK channel ID.

```pawn
bool:DCC_GetGuildAfkChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildWidgetChannelId`

Read guild widget channel ID.

```pawn
bool:DCC_GetGuildWidgetChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildSystemChannelFlags`

Read guild system channel flags.

```pawn
bool:DCC_GetGuildSystemChannelFlags(DCC_Guild:guild, &flags);
```

### `DCC_GetCachedVoiceServerEndpoint`

Filled by the voice dispatch forwards below (and VOICE_STATE_ UPDATE / GUILD_CREATE voice_states).

```pawn
bool:DCC_GetCachedVoiceServerEndpoint(const guild_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetCachedVoiceChannelStatus`

Read cached voice channel status.

```pawn
bool:DCC_GetCachedVoiceChannelStatus(const channel_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetCachedVoiceChannelStartTime`

Text form as Discord sent it (unix seconds or ISO8601).

```pawn
bool:DCC_GetCachedVoiceChannelStartTime(const channel_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetCachedVoiceChannelId`

Read cached voice channel ID.

```pawn
bool:DCC_GetCachedVoiceChannelId(const guild_id[], const user_id[], dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetCachedVoiceStateFlags`

Flags is a DCC_VOICE_STATE_* bitfield.

```pawn
bool:DCC_GetCachedVoiceStateFlags(const guild_id[], const user_id[], &flags);
```

### `DCC_GetCachedVoiceRequestToSpeak`

Stage request-to-speak ISO8601 timestamp, "" = none.

```pawn
bool:DCC_GetCachedVoiceRequestToSpeak(const guild_id[], const user_id[], dest[], max_size = sizeof dest);
```

---

## Guilds (67)

See also: [[Guilds]].

### `DCC_FindGuildByName`

Find the cached guild by name.

```pawn
DCC_Guild:DCC_FindGuildByName(const guild_name[]);
```

### `DCC_FindGuildById`

Find the cached guild by ID.

```pawn
DCC_Guild:DCC_FindGuildById(const guild_id[]);
```

### `DCC_GetGuildId`

Read guild ID.

```pawn
DCC_GetGuildId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildName`

Read guild name.

```pawn
DCC_GetGuildName(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildOwnerId`

Read guild owner ID.

```pawn
DCC_GetGuildOwnerId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildMemberCount`

Read guild member count.

```pawn
DCC_GetGuildMemberCount(DCC_Guild:guild, &count);
```

### `DCC_GetAllGuilds`

List every guild currently in the cache.

```pawn
DCC_GetAllGuilds(DCC_Guild:dest[], max_size = sizeof dest);
```

### `DCC_SetGuildName`

Set guild name.

```pawn
DCC_SetGuildName(DCC_Guild:guild, const name[]);
```

### `DCC_CreateGuild`

POST /guilds (deprecated; bots normally cannot create guilds). options_json: icon, verification_level, default_message_notifications, explicit_content_filter, roles, channels, afk_channel_id, afk_timeout, …

```pawn
bool:DCC_CreateGuild(const name[], const options_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuild`

GET /guilds/{guild.id} (?with_counts=true when with_counts)

```pawn
bool:DCC_FetchGuild(const guild_id[], bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuild`

PATCH /guilds/{guild.id}. options_json: name, verification_level, default_message_notifications, explicit_content_filter, afk_channel_id, afk_timeout, icon, owner_id, splash, banner, system_channel_id, …

```pawn
bool:DCC_ModifyGuild(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuild`

DELETE /guilds/{guild.id} (deprecated, owner only)

```pawn
bool:DCC_DeleteGuild(const guild_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildPreview`

GET /guilds/{guild.id}/preview.

```pawn
bool:DCC_FetchGuildPreview(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildBans`

GET /guilds/{guild.id}/bans.

```pawn
bool:DCC_FetchGuildBans(const guild_id[], limit = 1000, const before[] = "", const after[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildBan`

GET /guilds/{guild.id}/bans/{user.id} (404 = not banned)

```pawn
bool:DCC_FetchGuildBan(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildBan`

PUT /guilds/{guild.id}/bans/{user.id}.

```pawn
bool:DCC_CreateGuildBan(const guild_id[], const user_id[], delete_message_seconds = 0, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveGuildBan`

DELETE /guilds/{guild.id}/bans/{user.id}.

```pawn
bool:DCC_RemoveGuildBan(const guild_id[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkBanGuildMembers`

POST /guilds/{guild.id}/bulk-ban. user_ids_json: JSON array of 1-200 user snowflake strings.

```pawn
bool:DCC_BulkBanGuildMembers(const guild_id[], const user_ids_json[], delete_message_seconds = 0, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildPruneCount`

GET /guilds/{guild.id}/prune. include_roles: comma-separated role ids.

```pawn
bool:DCC_FetchGuildPruneCount(const guild_id[], days = 7, const include_roles[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BeginGuildPrune`

POST /guilds/{guild.id}/prune.

```pawn
bool:DCC_BeginGuildPrune(const guild_id[], days = 7, bool:compute_prune_count = true, const include_roles[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildVanityUrl`

GET /guilds/{guild.id}/vanity-url.

```pawn
bool:DCC_FetchGuildVanityUrl(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildWidget`

GET /guilds/{guild.id}/widget (settings)

```pawn
bool:DCC_FetchGuildWidget(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildWidget`

PATCH /guilds/{guild.id}/widget (channel_id "" clears it)

```pawn
bool:DCC_ModifyGuildWidget(const guild_id[], bool:enabled, const channel_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildWidgetJson`

GET /guilds/{guild.id}/widget.json (public widget data)

```pawn
bool:DCC_FetchGuildWidgetJson(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildWelcomeScreen`

GET /guilds/{guild.id}/welcome-screen.

```pawn
bool:DCC_FetchGuildWelcomeScreen(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildWelcomeScreen`

PATCH /guilds/{guild.id}/welcome-screen. options_json: enabled, description, welcome_channels.

```pawn
bool:DCC_ModifyGuildWelcomeScreen(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildOnboarding`

GET /guilds/{guild.id}/onboarding.

```pawn
bool:DCC_FetchGuildOnboarding(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildOnboarding`

PUT /guilds/{guild.id}/onboarding. options_json: prompts, default_channel_ids, enabled, mode (full object required by Discord).

```pawn
bool:DCC_ModifyGuildOnboarding(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildTemplate`

POST /guilds/{guild.id}/templates.

```pawn
bool:DCC_CreateGuildTemplate(const guild_id[], const name[], const description[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildTemplates`

GET /guilds/{guild.id}/templates.

```pawn
bool:DCC_FetchGuildTemplates(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildTemplate`

GET /guilds/templates/{template.code}.

```pawn
bool:DCC_FetchGuildTemplate(const template_code[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildTemplate`

PATCH /guilds/{guild.id}/templates/{template.code} (empty name = unchanged; description "" clears it)

```pawn
bool:DCC_ModifyGuildTemplate(const guild_id[], const template_code[], const name[], const description[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SyncGuildTemplate`

PUT /guilds/{guild.id}/templates/{template.code} (sync)

```pawn
bool:DCC_SyncGuildTemplate(const guild_id[], const template_code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildTemplate`

DELETE /guilds/{guild.id}/templates/{template.code}.

```pawn
bool:DCC_DeleteGuildTemplate(const guild_id[], const template_code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildFromTemplate`

POST /guilds/templates/{template.code} (deprecated). icon: image data URI or "" for none.

```pawn
bool:DCC_CreateGuildFromTemplate(const template_code[], const name[], const icon[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildIntegrations`

GET /guilds/{guild.id}/integrations.

```pawn
bool:DCC_FetchGuildIntegrations(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildIntegration`

DELETE /guilds/{guild.id}/integrations/{integration.id}.

```pawn
bool:DCC_DeleteGuildIntegration(const guild_id[], const integration_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildAuditLog`

GET /guilds/{guild.id}/audit-logs. user_id/before "" and action_type -1 omit the filter; limit 1-100.

```pawn
bool:DCC_FetchGuildAuditLog(const guild_id[], const user_id[] = "", action_type = -1, const before[] = "", limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildMfaLevel`

POST /guilds/{guild.id}/mfa (level: DCC_GUILD_MFA_*)

```pawn
bool:DCC_ModifyGuildMfaLevel(const guild_id[], level, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildIncidentActions`

PUT /guilds/{guild.id}/incident-actions.

```pawn
bool:DCC_ModifyGuildIncidentActions(const guild_id[], const invites_disabled_until[], const dms_disabled_until[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildVoiceRegions`

GET /guilds/{guild.id}/regions.

```pawn
bool:DCC_FetchGuildVoiceRegions(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchVoiceRegions`

GET /voice/regions.

```pawn
bool:DCC_FetchVoiceRegions(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildDescription`

Cached guild fields (empty/-1 = absent in the last guild payload).

```pawn
bool:DCC_GetGuildDescription(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildIcon`

Read guild icon.

```pawn
bool:DCC_GetGuildIcon(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildBanner`

Read guild banner.

```pawn
bool:DCC_GetGuildBanner(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildVanityUrlCode`

Read guild vanity URL code.

```pawn
bool:DCC_GetGuildVanityUrlCode(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildVerificationLevel`

Read guild verification level.

```pawn
bool:DCC_GetGuildVerificationLevel(DCC_Guild:guild, &level);
```

### `DCC_GetGuildMfaLevel`

Read guild MFA level.

```pawn
bool:DCC_GetGuildMfaLevel(DCC_Guild:guild, &level);
```

### `DCC_GetGuildPremiumTier`

Read guild premium tier.

```pawn
bool:DCC_GetGuildPremiumTier(DCC_Guild:guild, &tier);
```

### `DCC_GetGuildCachedMemberCount`

Discord's member_count total (-1 unknown), not the cache size.

```pawn
bool:DCC_GetGuildCachedMemberCount(DCC_Guild:guild, &count);
```

### `DCC_GetGuildFeatureCount`

Read guild feature count.

```pawn
bool:DCC_GetGuildFeatureCount(DCC_Guild:guild, &count);
```

### `DCC_GetGuildFeature`

Read guild feature.

```pawn
bool:DCC_GetGuildFeature(DCC_Guild:guild, offset, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedGuildBanCount`

Read cached guild ban count.

```pawn
bool:DCC_GetCachedGuildBanCount(const guild_id[], &count);
```

### `DCC_GetCachedGuildSoundCount`

Guild_id "" reads the cached default sounds.

```pawn
bool:DCC_GetCachedGuildSoundCount(const guild_id[], &count);
```

### `DCC_GetCachedGuildSound`

Read cached guild sound.

```pawn
bool:DCC_GetCachedGuildSound(const guild_id[], offset, id_dest[], name_dest[], max_id_size = sizeof id_dest, max_name_size = sizeof name_dest);
```

### `DCC_GetGuildSplash`

Remaining cached guild fields (empty/-1 = absent in the last guild payload; channel ids are snowflake strings, "" = none).

```pawn
bool:DCC_GetGuildSplash(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildDiscoverySplash`

Read guild discovery splash.

```pawn
bool:DCC_GetGuildDiscoverySplash(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildPreferredLocale`

Read guild preferred locale.

```pawn
bool:DCC_GetGuildPreferredLocale(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildNsfwLevel`

Read guild NSFW level.

```pawn
bool:DCC_GetGuildNsfwLevel(DCC_Guild:guild, &level);
```

### `DCC_GetGuildExplicitContentFilter`

Read guild ex plicit content filter.

```pawn
bool:DCC_GetGuildExplicitContentFilter(DCC_Guild:guild, &level);
```

### `DCC_GetGuildAfkTimeout`

Read guild AFK timeout.

```pawn
bool:DCC_GetGuildAfkTimeout(DCC_Guild:guild, &timeout_seconds);
```

### `DCC_GetGuildApproximateMemberCount`

Read guild approximate member count.

```pawn
bool:DCC_GetGuildApproximateMemberCount(DCC_Guild:guild, &count);
```

### `DCC_IsGuildWidgetEnabled`

Check guild widget enabled.

```pawn
bool:DCC_IsGuildWidgetEnabled(DCC_Guild:guild, &bool:enabled);
```

### `DCC_IsGuildPremiumProgressBarEnabled`

Check guild premium progress bar enabled.

```pawn
bool:DCC_IsGuildPremiumProgressBarEnabled(DCC_Guild:guild, &bool:enabled);
```

### `DCC_GetGuildFeatures`

All feature strings comma-joined ("" = none known).

```pawn
bool:DCC_GetGuildFeatures(DCC_Guild:guild, dest[], max_size = sizeof dest);
```

### `DCC_HasGuildFeature`

Feature is a DCC_GUILD_FEATURE_* string constant.

```pawn
bool:DCC_HasGuildFeature(DCC_Guild:guild, const feature[]);
```

### `DCC_FetchGuildWidgetPng`

GET /guilds/{guild.id}/widget.png saved as binary to file_path (style "", shield, banner1-banner4).

```pawn
bool:DCC_FetchGuildWidgetPng(const guild_id[], const style[], const file_path[], const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Members (43)

See also: [[Guilds]].

### `DCC_GetGuildMember`

Read guild member.

```pawn
DCC_GetGuildMember(DCC_Guild:guild, offset, &DCC_User:user);
```

### `DCC_GetGuildMemberVoiceChannel`

Read guild member voice channel.

```pawn
DCC_GetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, &DCC_Channel:channel);
```

### `DCC_GetGuildMemberNickname`

Read guild member nickname.

```pawn
DCC_GetGuildMemberNickname(DCC_Guild:guild, DCC_User:user, dest[DCC_NICKNAME_SIZE], max_size = sizeof dest);
```

### `DCC_GetGuildMemberRole`

Read guild member role.

```pawn
DCC_GetGuildMemberRole(DCC_Guild:guild, DCC_User:user, offset, &DCC_Role:role);
```

### `DCC_GetGuildMemberRoleCount`

Read guild member role count.

```pawn
DCC_GetGuildMemberRoleCount(DCC_Guild:guild, DCC_User:user, &count);
```

### `DCC_HasGuildMemberRole`

Check guild member role.

```pawn
DCC_HasGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role, &bool:has_role);
```

### `DCC_GetGuildMemberStatus`

Read guild member status.

```pawn
DCC_GetGuildMemberStatus(DCC_Guild:guild, DCC_User:user, &DCC_UserPresenceStatus:status);
```

### `DCC_SetGuildMemberNickname`

Set guild member nickname.

```pawn
DCC_SetGuildMemberNickname(DCC_Guild:guild, DCC_User:user, const nickname[]);
```

### `DCC_SetGuildMemberVoiceChannel`

Set guild member voice channel.

```pawn
DCC_SetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
```

### `DCC_AddGuildMemberRole`

Add guild member role.

```pawn
DCC_AddGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role);
```

### `DCC_RemoveGuildMemberRole`

Remove guild member role.

```pawn
DCC_RemoveGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role);
```

### `DCC_RemoveGuildMember`

Remove guild member. (Kicks the user from the server.)

```pawn
DCC_RemoveGuildMember(DCC_Guild:guild, DCC_User:user);
```

### `DCC_CreateGuildMemberBan`

Create guild member ban.

```pawn
DCC_CreateGuildMemberBan(DCC_Guild:guild, DCC_User:user, const reason[] = "");
```

### `DCC_RemoveGuildMemberBan`

Remove guild member ban.

```pawn
DCC_RemoveGuildMemberBan(DCC_Guild:guild, DCC_User:user);
```

### `DCC_FetchGuildMemberVerification`

GET /guilds/{guild.id}/member-verification (unstable upstream)

```pawn
bool:DCC_FetchGuildMemberVerification(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildMemberVerification`

PATCH /guilds/{guild.id}/member-verification (unstable upstream). options_json: enabled, version, description, terms, form_fields.

```pawn
bool:DCC_ModifyGuildMemberVerification(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddThreadMember`

PUT /channels/{thread.id}/thread-members/{user.id}.

```pawn
bool:DCC_AddThreadMember(DCC_Channel:thread, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveThreadMember`

DELETE /channels/{thread.id}/thread-members/{user.id}.

```pawn
bool:DCC_RemoveThreadMember(DCC_Channel:thread, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetThreadMember`

GET /channels/{thread.id}/thread-members/{user.id}.

```pawn
bool:DCC_GetThreadMember(DCC_Channel:thread, const user_id[], bool:with_member = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListThreadMembers`

GET /channels/{thread.id}/thread-members; after is a user snowflake for pagination, limit 1-100 (-1 = Discord default).

```pawn
bool:DCC_ListThreadMembers(DCC_Channel:thread, bool:with_member = false, const after[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildMember`

Guild members (REST, by snowflake id)

```pawn
bool:DCC_FetchGuildMember(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListGuildMembers`

Limit 1..1000, after_id = page cursor.

```pawn
bool:DCC_ListGuildMembers(const guild_id[], limit = 100, const after_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SearchGuildMembers`

Search guild members over REST; the result arrives in the callback. (Limit 1..1000.)

```pawn
bool:DCC_SearchGuildMembers(const guild_id[], const query[], limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddGuildMember`

Access_token = the user's OAuth2 token (scope guilds.join); a bot token alone cannot add members. options_json keys: nick, roles (array of role id strings), mute, deaf.

```pawn
bool:DCC_AddGuildMember(const guild_id[], const user_id[], const access_token[], const options_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildMember`

Options_json keys: nick (string/null), roles (array, replaces all), mute, deaf, channel_id (voice channel id/null = disconnect), communication_disabled_until (ISO8601/null = lift timeout), flags (DCC_MEMBER_FLAG_*).

```pawn
bool:DCC_ModifyGuildMember(const guild_id[], const user_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_TimeoutGuildMember`

Until = ISO8601 timestamp (max 28 days ahead) or "" to lift.

```pawn
bool:DCC_TimeoutGuildMember(const guild_id[], const user_id[], const until[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyCurrentGuildMember`

The bot's own member object. options_json keys: nick, avatar, banner (data:image/...;base64,...

```pawn
bool:DCC_ModifyCurrentGuildMember(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchCurrentUserGuildMember`

Fetch current user guild member over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchCurrentUserGuildMember(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_KickGuildMember`

Kick guild member over REST; the result arrives in the callback.

```pawn
bool:DCC_KickGuildMember(const guild_id[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddGuildMemberRoleById`

Add guild member role by ID over REST; the result arrives in the callback.

```pawn
bool:DCC_AddGuildMemberRoleById(const guild_id[], const user_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveGuildMemberRoleById`

Remove guild member role by ID over REST; the result arrives in the callback.

```pawn
bool:DCC_RemoveGuildMemberRoleById(const guild_id[], const user_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RequestGuildMembers`

With user_ids_csv non-empty (comma-separated snowflakes, max 100) exactly those members are requested and query/limit are ignored; otherwise query ("" = everyone) + limit (0 = all matching) select members.

```pawn
bool:DCC_RequestGuildMembers(const guild_id[], const query[] = "", limit = 0, bool:presences = false, const nonce[] = "", const user_ids_csv[] = "");
```

### `DCC_GetGuildMemberAvatar`

Per-guild member fields; "" = absent/null in the last member payload. (Avatar hash.)

```pawn
bool:DCC_GetGuildMemberAvatar(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildMemberBanner`

Read guild member banner. (Banner hash.)

```pawn
bool:DCC_GetGuildMemberBanner(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildMemberFlags`

Read guild member flags. (DCC_MEMBER_FLAG_*.)

```pawn
bool:DCC_GetGuildMemberFlags(DCC_Guild:guild, DCC_User:user, &flags_low, &flags_high);
```

### `DCC_GetGuildMemberJoinedAt`

Read guild member joined at.

```pawn
bool:DCC_GetGuildMemberJoinedAt(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildMemberPremiumSince`

Read guild member premium since.

```pawn
bool:DCC_GetGuildMemberPremiumSince(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildMemberCommunicationDisabledUntil`

Read guild member communication disabled until.

```pawn
bool:DCC_GetGuildMemberCommunicationDisabledUntil(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_IsGuildMemberMuted`

Check guild member muted.

```pawn
bool:DCC_IsGuildMemberMuted(DCC_Guild:guild, DCC_User:user, &bool:muted);
```

### `DCC_IsGuildMemberDeafened`

Check guild member deafened.

```pawn
bool:DCC_IsGuildMemberDeafened(DCC_Guild:guild, DCC_User:user, &bool:deafened);
```

### `DCC_IsGuildMemberPending`

Check guild member pending.

```pawn
bool:DCC_IsGuildMemberPending(DCC_Guild:guild, DCC_User:user, &bool:pending);
```

### `DCC_GetMemberPresenceStatus`

Last known member presence, from GUILD_MEMBERS_CHUNK presences (ask for them with DCC_RequestGuildMembers presences=true; needs the GUILD_PRESENCES intent) and kept fresh by PRESENCE_UPDATE.

```pawn
bool:DCC_GetMemberPresenceStatus(const guild_id[], const member_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetMemberPresenceJson`

{"status":...,"activities":[...],"client_status":{...}} for the same entry; activities/client_status are capped at 8 KiB when stored, so a capped entry can make this a JSON prefix rather than valid JSON.

```pawn
bool:DCC_GetMemberPresenceJson(const guild_id[], const member_id[], dest[], max_size = sizeof dest);
```

---

## Roles & permissions (42)

See also: [[Roles]].

### `DCC_FindRoleByName`

Find the cached role by name.

```pawn
DCC_Role:DCC_FindRoleByName(DCC_Guild:guild, const role_name[]);
```

### `DCC_FindRoleById`

Find the cached role by ID.

```pawn
DCC_Role:DCC_FindRoleById(const role_id[]);
```

### `DCC_GetRoleId`

Read role ID.

```pawn
DCC_GetRoleId(DCC_Role:role, dest[DCC_ID_SIZE], max_size = sizeof dest);
```

### `DCC_GetRoleName`

Read role name.

```pawn
DCC_GetRoleName(DCC_Role:role, dest[], max_size = sizeof dest);
```

### `DCC_GetRoleColor`

Read role color.

```pawn
DCC_GetRoleColor(DCC_Role:role, &color);
```

### `DCC_GetRoleColour`

Read role colour. (For our British mates.)

```pawn
DCC_GetRoleColour(DCC_Role:role, &colour) = DCC_GetRoleColor;
```

### `DCC_GetRolePermissions`

Read role permissions. (64 bit integer.)

```pawn
DCC_GetRolePermissions(DCC_Role:role, &perm_high, &perm_low);
```

### `DCC_IsRoleHoist`

Check role hoist.

```pawn
DCC_IsRoleHoist(DCC_Role:role, &bool:is_hoist);
```

### `DCC_GetRolePosition`

Read role position.

```pawn
DCC_GetRolePosition(DCC_Role:role, &position);
```

### `DCC_IsRoleMentionable`

Check role mentionable.

```pawn
DCC_IsRoleMentionable(DCC_Role:role, &bool:is_mentionable);
```

### `DCC_GetGuildRole`

Read guild role.

```pawn
DCC_GetGuildRole(DCC_Guild:guild, offset, &DCC_Role:role);
```

### `DCC_GetGuildRoleCount`

Read guild role count.

```pawn
DCC_GetGuildRoleCount(DCC_Guild:guild, &count);
```

### `DCC_SetGuildRolePosition`

Set guild role position.

```pawn
DCC_SetGuildRolePosition(DCC_Guild:guild, DCC_Role:role, position);
```

### `DCC_SetGuildRoleName`

Set guild role name.

```pawn
DCC_SetGuildRoleName(DCC_Guild:guild, DCC_Role:role, const name[]);
```

### `DCC_SetGuildRolePermissions`

Set guild role permissions.

```pawn
DCC_SetGuildRolePermissions(DCC_Guild:guild, DCC_Role:role, perm_high, perm_low);
```

### `DCC_SetGuildRoleColor`

Set guild role color.

```pawn
DCC_SetGuildRoleColor(DCC_Guild:guild, DCC_Role:role, color);
```

### `DCC_SetGuildRoleHoist`

Set guild role hoist.

```pawn
DCC_SetGuildRoleHoist(DCC_Guild:guild, DCC_Role:role, bool:hoist);
```

### `DCC_SetGuildRoleMentionable`

Set guild role mentionable.

```pawn
DCC_SetGuildRoleMentionable(DCC_Guild:guild, DCC_Role:role, bool:mentionable);
```

### `DCC_CreateGuildRole`

Create guild role over REST; the result arrives in the callback.

```pawn
DCC_CreateGuildRole(DCC_Guild:guild, const name[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetCreatedGuildRole`

Inside a create-guild-role result callback, get the created role handle.

```pawn
DCC_Role:DCC_GetCreatedGuildRole();
```

### `DCC_DeleteGuildRole`

Delete guild role.

```pawn
DCC_DeleteGuildRole(DCC_Guild:guild, DCC_Role:role);
```

### `DCC_FetchGuildMemberPermissions`

GET /guilds/{guild.id}/permissions/member/{user.id}.

```pawn
bool:DCC_FetchGuildMemberPermissions(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildRolePermissions`

GET /guilds/{guild.id}/permissions/role/{role.id}.

```pawn
bool:DCC_FetchGuildRolePermissions(const guild_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_PutChannelPermissionOverwrite`

PUT /channels/{id}/permissions/{overwrite.id}; allow/deny are permission bitfields as decimal strings ("" = "0").

```pawn
bool:DCC_PutChannelPermissionOverwrite(DCC_Channel:channel, const overwrite_id[], DCC_PermissionOverwriteType:type, const allow[] = "0", const deny[] = "0", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteChannelPermissionOverwrite`

DELETE /channels/{id}/permissions/{overwrite.id}.

```pawn
bool:DCC_DeleteChannelPermissionOverwrite(DCC_Channel:channel, const overwrite_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListGuildRoles`

Guild roles (REST, by snowflake id)

```pawn
bool:DCC_ListGuildRoles(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildRole`

Fetch guild role over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchGuildRole(const guild_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildRoleEx`

Full field set; options_json keys: name, permissions (decimal string), color (0..0xFFFFFF), hoist, mentionable, icon (data URI/null), unicode_emoji (string/null).

```pawn
bool:DCC_CreateGuildRoleEx(const guild_id[], const options_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildRole`

Modify guild role over REST; the result arrives in the callback.

```pawn
bool:DCC_ModifyGuildRole(const guild_id[], const role_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildRoleById`

Delete guild role by ID over REST; the result arrives in the callback.

```pawn
bool:DCC_DeleteGuildRoleById(const guild_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildRolePositions`

Positions_json = JSON array of {"id": role_id, "position": n}; the response body is the full role list.

```pawn
bool:DCC_ModifyGuildRolePositions(const guild_id[], const positions_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildRoleMemberCounts`

Body maps role id -> member count.

```pawn
bool:DCC_GetGuildRoleMemberCounts(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_IsRoleManaged`

Role cache getters (fields the original surface did not expose)

```pawn
bool:DCC_IsRoleManaged(DCC_Role:role, &bool:is_managed);
```

### `DCC_GetRoleIcon`

Read role icon. (Icon hash, "" = none.)

```pawn
bool:DCC_GetRoleIcon(DCC_Role:role, dest[], max_size = sizeof dest);
```

### `DCC_GetRoleFlags`

Read role flags.

```pawn
bool:DCC_GetRoleFlags(DCC_Role:role, &flags_low, &flags_high);
```

### `DCC_GetRoleTags`

Read role tags. (Compact JSON, "" = absent.)

```pawn
bool:DCC_GetRoleTags(DCC_Role:role, dest[], max_size = sizeof dest);
```

### `DCC_PermissionHas`

Check whether a permission bitfield contains every given permission bit.

```pawn
bool:DCC_PermissionHas(const permissions[], permission_low, permission_high);
```

### `DCC_PermissionHasAny`

Check whether a permission bitfield contains at least one given permission bit.

```pawn
bool:DCC_PermissionHasAny(const permissions[], permission_low, permission_high);
```

### `DCC_PermissionsToString`

Render a permission bitfield (low/high halves) as a decimal string. (Dest needs 21 cells.)

```pawn
bool:DCC_PermissionsToString(permission_low, permission_high, dest[], max_size = sizeof dest);
```

### `DCC_PermissionsFromString`

Parse a decimal permission bitfield string into low/high halves.

```pawn
bool:DCC_PermissionsFromString(const permissions[], &permission_low, &permission_high);
```

### `DCC_FetchChannelMemberPermissions`

GET /channels/{channel.id}/permissions/member/{user.id} and .../role/{role.id}: computed permissions in this channel with overwrites applied.

```pawn
bool:DCC_FetchChannelMemberPermissions(const channel_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchChannelRolePermissions`

Fetch channel role permissions over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchChannelRolePermissions(const channel_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Users & bot (40)

See also: [[Users]] · [[Bot]].

### `DCC_FindUserByName`

Find the cached user by name.

```pawn
DCC_User:DCC_FindUserByName(const user_name[], const user_discriminator[]);
```

### `DCC_FindUserById`

Find the cached user by ID.

```pawn
DCC_User:DCC_FindUserById(const user_id[]);
```

### `DCC_GetUserName`

Read user name.

```pawn
DCC_GetUserName(DCC_User:user, dest[DCC_USERNAME_SIZE], max_size = sizeof dest);
```

### `DCC_GetUserId`

Read user ID.

```pawn
DCC_GetUserId(DCC_User:user, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
```

### `DCC_GetUserDiscriminator`

Read user discriminator.

```pawn
DCC_GetUserDiscriminator(DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_IsUserBot`

Check user bot.

```pawn
DCC_IsUserBot(DCC_User:user, &bool:is_bot);
```

### `DCC_IsUserVerified`

Check user verified.

```pawn
DCC_IsUserVerified(DCC_User:user, &bool:is_verified);
```

### `DCC_GetBotPresenceStatus`

Read bot presence status.

```pawn
DCC_BotPresenceStatus:DCC_GetBotPresenceStatus();
```

### `DCC_TriggerBotTypingIndicator`

Show the bot as typing in a channel.

```pawn
DCC_TriggerBotTypingIndicator(DCC_Channel:channel);
```

### `DCC_SetBotNickname`

Set bot nickname.

```pawn
DCC_SetBotNickname(DCC_Guild:guild, const nickname[]);
```

### `DCC_CreatePrivateChannel`

Create private channel over REST; the result arrives in the callback.

```pawn
DCC_CreatePrivateChannel(DCC_User:user, const callback[], const format[] = "", {Float, _}:...);
```

### `DCC_GetCreatedPrivateChannel`

Inside a create-private-channel result callback, get the created channel handle.

```pawn
DCC_Channel:DCC_GetCreatedPrivateChannel();
```

### `DCC_SetBotPresenceStatus`

Set bot presence status.

```pawn
DCC_SetBotPresenceStatus(DCC_BotPresenceStatus:status);
```

### `DCC_SetBotActivity`

Set bot activity.

```pawn
DCC_SetBotActivity(const name[]);
```

### `DCC_FetchCurrentUserGuilds`

DELETE /users/@me/guilds/{guild.id} GET /users/@me/guilds (REST fetch; DCC_GetAllGuilds stays the cache read)

```pawn
bool:DCC_FetchCurrentUserGuilds(const before[] = "", const after[] = "", limit = 200, bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_IsGuildUserBanned`

Ban/invite cache lookups (false can mean "not cached"; use the fetch natives for an authoritative answer).

```pawn
bool:DCC_IsGuildUserBanned(const guild_id[], const user_id[]);
```

### `DCC_GetChannelUserLimit`

Read channel user limit.

```pawn
DCC_GetChannelUserLimit(DCC_Channel:channel, &user_limit);
```

### `DCC_GetChannelRateLimitPerUser`

Read channel rate limit per user.

```pawn
DCC_GetChannelRateLimitPerUser(DCC_Channel:channel, &rate_limit);
```

### `DCC_FetchUser`

Fetch user over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchUser(const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchCurrentUser`

Fetch current user over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchCurrentUser(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyCurrentUser`

Options_json keys: username, avatar, banner (data URI/null).

```pawn
bool:DCC_ModifyCurrentUser(const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListCurrentUserGuilds`

List current user guilds over REST; the result arrives in the callback. (Limit 1..200.)

```pawn
bool:DCC_ListCurrentUserGuilds(limit = 200, const before_id[] = "", const after_id[] = "", bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LeaveGuild`

Leave guild over REST; the result arrives in the callback.

```pawn
bool:DCC_LeaveGuild(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateDMChannel`

Created channel is cached before the callback; read its id from the body with DCC_JsonGetString(body, "id", ...).

```pawn
bool:DCC_CreateDMChannel(const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGroupDMChannel`

Access_tokens_json = JSON array of recipient OAuth2 tokens (scope gdm.join, 1..10); nicks_json = optional JSON object mapping user id -> nickname.

```pawn
bool:DCC_CreateGroupDMChannel(const access_tokens_json[], const nicks_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddGroupDMRecipient`

Add group DM recipient over REST; the result arrives in the callback.

```pawn
bool:DCC_AddGroupDMRecipient(const channel_id[], const user_id[], const access_token[], const nick[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveGroupDMRecipient`

Remove group DM recipient over REST; the result arrives in the callback.

```pawn
bool:DCC_RemoveGroupDMRecipient(const channel_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ListCurrentUserConnections`

The next four routes require an OAuth2 user token on Discord's side; with the plugin's bot token they are expected to answer 401.

```pawn
bool:DCC_ListCurrentUserConnections(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetUserGlobalName`

User cache getters (fields the original surface did not expose)

```pawn
bool:DCC_GetUserGlobalName(DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetUserAvatar`

Read user avatar. (Avatar hash, "" = none.)

```pawn
bool:DCC_GetUserAvatar(DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetUserBanner`

Read user banner.

```pawn
bool:DCC_GetUserBanner(DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_GetUserAccentColor`

Read user accent color. (-1 = none.)

```pawn
bool:DCC_GetUserAccentColor(DCC_User:user, &color);
```

### `DCC_GetUserFlags`

Read user flags.

```pawn
bool:DCC_GetUserFlags(DCC_User:user, &flags_low, &flags_high);
```

### `DCC_GetUserPublicFlags`

Read user public flags.

```pawn
bool:DCC_GetUserPublicFlags(DCC_User:user, &flags_low, &flags_high);
```

### `DCC_GetUserPremiumType`

0 none, 1 Classic, 2 Nitro, 3 Basic.

```pawn
bool:DCC_GetUserPremiumType(DCC_User:user, &premium_type);
```

### `DCC_GetGuildApproximatePresenceCount`

Read guild approximate presence count.

```pawn
bool:DCC_GetGuildApproximatePresenceCount(DCC_Guild:guild, &count);
```

### `DCC_SetBotActivityEx`

Full bot activity. Streaming (1) takes an http(s) url; custom (4) shows state as the status text (name may be ""); empty name+state clears the activity. start_ts/end_ts are unix seconds (0 = unset; e.g.

```pawn
bool:DCC_SetBotActivityEx(type, const name[], const state_text[] = "", const url[] = "", const emoji_name[] = "", const emoji_id[] = "", start_ts = 0, end_ts = 0, status = -1);
```

### `DCC_GetUserBannerColor`

Banner_color is "#rrggbb", "" = none.

```pawn
bool:DCC_GetUserBannerColor(DCC_User:user, dest[], max_size = sizeof dest);
```

### `DCC_SetBotPresenceJson`

Full presence from a gateway presence object {"since":null,"activities":[...],"status":"online","afk":false} with patch semantics: absent keys keep their current values ({"status":"idle"} changes only the status, …

```pawn
bool:DCC_SetBotPresenceJson(const presence_json[]);
```

### `DCC_SetBotActivityFull`

DCC_SetBotActivityEx plus rich presence: details, assets (image = application asset key or "mp:external/..." proxy path; text needs its image), party (party_current/ party_max both -1 = unset, else 0 <= current <= max), …

```pawn
bool:DCC_SetBotActivityFull(type, const name[], const state_text[] = "", const details[] = "", const url[] = "", const emoji_name[] = "", const emoji_id[] = "", start_ts = 0, end_ts = 0, const large_image[] = "", const large_text[] = "", const small_image[] = "", const small_text[] = "", const party_id[] = "", party_current = -1, party_max = -1, const secret_join[] = "", const secret_spectate[] = "", const secret_match[] = "", const button1_label[] = "", const button1_url[] = "", const button2_label[] = "", const button2_url[] = "", flags = 0, bool:instance = false, const application_id[] = "", status = -1);
```

---

## Embeds (13)

See also: [[Embeds]].

### `DCC_CreateEmbed`

Create embed.

```pawn
DCC_Embed:DCC_CreateEmbed(const title[] = "", const description[] = "", const url[] = "", const timestamp[] = "", color = 0, const footer_text[] = "", const footer_icon_url[] = "", const thumbnail_url[] = "", const image_url[] = "");
```

### `DCC_DeleteEmbed`

Delete embed.

```pawn
DCC_DeleteEmbed(DCC_Embed:embed);
```

### `DCC_SendChannelEmbedMessage`

Send channel embed message over REST; the result arrives in the callback.

```pawn
DCC_SendChannelEmbedMessage(DCC_Channel:channel, DCC_Embed:embed, const message[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddEmbedField`

Add embed field.

```pawn
DCC_AddEmbedField(DCC_Embed:embed, const name[], const value[], bool:inline = false);
```

### `DCC_SetEmbedTitle`

Set embed title.

```pawn
DCC_SetEmbedTitle(DCC_Embed:embed, const title[]);
```

### `DCC_SetEmbedDescription`

Set embed description.

```pawn
DCC_SetEmbedDescription(DCC_Embed:embed, const description[]);
```

### `DCC_SetEmbedUrl`

Set embed URL.

```pawn
DCC_SetEmbedUrl(DCC_Embed:embed, const url[]);
```

### `DCC_SetEmbedTimestamp`

Set embed timestamp.

```pawn
DCC_SetEmbedTimestamp(DCC_Embed:embed, const timestamp[]);
```

### `DCC_SetEmbedColor`

Set embed color.

```pawn
DCC_SetEmbedColor(DCC_Embed:embed, color);
```

### `DCC_SetEmbedColour`

Set embed colour. (Oi m8.)

```pawn
DCC_SetEmbedColour(DCC_Embed:embed, colour) = DCC_SetEmbedColor;
```

### `DCC_SetEmbedFooter`

Set embed footer.

```pawn
DCC_SetEmbedFooter(DCC_Embed:embed, const footer_text[], const footer_icon_url[] = "");
```

### `DCC_SetEmbedThumbnail`

Set embed thumbnail.

```pawn
DCC_SetEmbedThumbnail(DCC_Embed:embed, const thumbnail_url[]);
```

### `DCC_SetEmbedImage`

Set embed image.

```pawn
DCC_SetEmbedImage(DCC_Embed:embed, const image_url[]);
```

---

## Components & modals (23)

See also: [[Message Components]] · [[Modals]].

### `DCC_CreateButton`

Create button.

```pawn
DCC_Component:DCC_CreateButton(const text[], DCC_ButtonStyle:style, const custom_id[], const url[] = "", bool:disabled = false, DCC_Emoji:emoji = DCC_Emoji:0);
```

### `DCC_CreateSelectMenu`

Create select menu.

```pawn
DCC_Component:DCC_CreateSelectMenu(DCC_ComponentType:type, const custom_id[], const placeholder[] = "", min_values = 1, max_values = 1, bool:disabled = false);
```

### `DCC_AddSelectMenuOption`

Add select menu option.

```pawn
bool:DCC_AddSelectMenuOption(DCC_Component:menu, const label[], const value[], const description[] = "", DCC_Emoji:emoji = DCC_Emoji:0, bool:is_default = false);
```

### `DCC_CreateTextInput`

Create text input.

```pawn
DCC_Component:DCC_CreateTextInput(const custom_id[], DCC_TextInputStyle:style, const label[], min_length = -1, max_length = -1, bool:required = true, const value[] = "", const placeholder[] = "");
```

### `DCC_CreateFileUpload`

Create file upload.

```pawn
DCC_Component:DCC_CreateFileUpload(const custom_id[], min_values = 1, max_values = 1, bool:required = true);
```

### `DCC_CreateActionRow`

Create action row.

```pawn
DCC_ActionRow:DCC_CreateActionRow();
```

### `DCC_AddComponentToActionRow`

Add component to action row.

```pawn
bool:DCC_AddComponentToActionRow(DCC_ActionRow:row, DCC_Component:component);
```

### `DCC_CreateModal`

Create modal.

```pawn
DCC_Modal:DCC_CreateModal(const title[], const custom_id[]);
```

### `DCC_AddModalInput`

Add modal input.

```pawn
bool:DCC_AddModalInput(DCC_Modal:modal, const custom_id[], DCC_TextInputStyle:style, const label[], min_length = -1, max_length = -1, bool:required = true, const value[] = "", const placeholder[] = "");
```

### `DCC_AddModalComponent`

DCC_AddModalComponent attaches any input-style component (text input, select menu, file upload) to a modal.

```pawn
bool:DCC_AddModalComponent(DCC_Modal:modal, DCC_Component:component, const label[] = "", const description[] = "");
```

### `DCC_GetModalInputValue`

Read modal input value.

```pawn
DCC_GetModalInputValue(DCC_Interaction:interaction, const custom_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetModalSelectCount`

Read modal select count.

```pawn
DCC_GetModalSelectCount(DCC_Interaction:interaction, const custom_id[], &count);
```

### `DCC_GetModalSelectValue`

Read modal select value.

```pawn
DCC_GetModalSelectValue(DCC_Interaction:interaction, const custom_id[], offset, dest[], max_size = sizeof dest);
```

### `DCC_GetModalAttachmentCount`

Read modal attachment count.

```pawn
DCC_GetModalAttachmentCount(DCC_Interaction:interaction, const custom_id[], &count);
```

### `DCC_GetModalAttachmentId`

Read modal attachment ID.

```pawn
DCC_GetModalAttachmentId(DCC_Interaction:interaction, const custom_id[], offset, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
```

### `DCC_GetModalAttachmentUrl`

Read modal attachment URL.

```pawn
DCC_GetModalAttachmentUrl(DCC_Interaction:interaction, const custom_id[], offset, dest[], max_size = sizeof dest);
```

### `DCC_BuildTextDisplayComponent`

Each writes one component object as JSON text into dest (false on invalid input or a too-small buffer).

```pawn
bool:DCC_BuildTextDisplayComponent(const content[], dest[], max_size = sizeof dest);
```

### `DCC_BuildSeparatorComponent`

Build separator component.

```pawn
bool:DCC_BuildSeparatorComponent(bool:divider = true, spacing = DCC_SEPARATOR_SPACING_SMALL, dest[], max_size = sizeof dest);
```

### `DCC_BuildThumbnailComponent`

Build thumbnail component.

```pawn
bool:DCC_BuildThumbnailComponent(const url[], const description[] = "", bool:spoiler = false, dest[], max_size = sizeof dest);
```

### `DCC_BuildMediaGalleryComponent`

Items_json: [{"media":{"url":"https://..."},"description":"...", "spoiler":false}, ...] with 1..10 items.

```pawn
bool:DCC_BuildMediaGalleryComponent(const items_json[], dest[], max_size = sizeof dest);
```

### `DCC_BuildFileComponent`

Url must be attachment://<filename> of an uploaded file.

```pawn
bool:DCC_BuildFileComponent(const url[], bool:spoiler = false, dest[], max_size = sizeof dest);
```

### `DCC_BuildSectionComponent`

Components_json: array of 1..3 text display objects; accessory_json: one thumbnail or button object.

```pawn
bool:DCC_BuildSectionComponent(const components_json[], const accessory_json[], dest[], max_size = sizeof dest);
```

### `DCC_BuildContainerComponent`

Components_json: array of component objects (containers cannot nest); accent_color -1 = none, otherwise 0xRRGGBB.

```pawn
bool:DCC_BuildContainerComponent(const components_json[], accent_color = -1, bool:spoiler = false, dest[], max_size = sizeof dest);
```

---

## Interactions & application commands (52)

See also: [[Interactions]] · [[Slash Commands]].

### `DCC_CreateCommand`

Create command over REST; the result arrives in the callback.

```pawn
DCC_Command:DCC_CreateCommand(const command_name[DCC_COMMAND_SIZE], const description[DCC_COMMAND_DESCRIPTION_SIZE], const callback[], bool:allow_everyone = true, DCC_Guild:guild = DCC_INVALID_GUILD);
```

### `DCC_DeleteCommand`

Delete command.

```pawn
DCC_DeleteCommand(DCC_Command:command);
```

### `DCC_AddCommandOption`

Add command option.

```pawn
DCC_Option:DCC_AddCommandOption(const name[], const description[], DCC_CommandOptionType:type, bool:required = true, DCC_Option:parent_option = DCC_Option:0);
```

### `DCC_GetInteractionOptionCount`

Read interaction option count.

```pawn
DCC_GetInteractionOptionCount(DCC_Interaction:interaction, &option_count);
```

### `DCC_GetInteractionOption`

Read interaction option.

```pawn
DCC_GetInteractionOption(DCC_Interaction:interaction, offset, path[], value[], &DCC_CommandOptionType:type, path_size = sizeof path, value_size = sizeof value);
```

### `DCC_GetInteractionMentionCount`

Read interaction mention count.

```pawn
DCC_GetInteractionMentionCount(DCC_Interaction:interaction, &mentioned_user_count);
```

### `DCC_GetInteractionMention`

Read interaction mention.

```pawn
DCC_GetInteractionMention(DCC_Interaction:interaction, offset, &DCC_User:mentioned_user);
```

### `DCC_GetInteractionContent`

Read interaction content.

```pawn
DCC_GetInteractionContent(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionChannel`

Read interaction channel.

```pawn
DCC_GetInteractionChannel(DCC_Interaction:interaction, &DCC_Channel:channel);
```

### `DCC_GetInteractionGuild`

Read interaction guild.

```pawn
DCC_GetInteractionGuild(DCC_Interaction:interaction, &DCC_Guild:guild);
```

### `DCC_SendInteractionEmbed`

Send interaction embed.

```pawn
DCC_SendInteractionEmbed(DCC_Interaction:interaction, DCC_Embed:embed, const message[] = "", bool:ephemeral = false);
```

### `DCC_SendInteractionMessage`

Send interaction message.

```pawn
DCC_SendInteractionMessage(DCC_Interaction:interaction, const message[] = "", bool:ephemeral = false);
```

### `DCC_SendInteractionModal`

Send interaction modal.

```pawn
DCC_SendInteractionModal(DCC_Interaction:interaction, DCC_Modal:modal);
```

### `DCC_GetInteractionMenuValue`

Read interaction menu value.

```pawn
DCC_GetInteractionMenuValue(DCC_Interaction:interaction, offset, dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionMenuCount`

Read interaction menu count.

```pawn
DCC_GetInteractionMenuCount(DCC_Interaction:interaction, &count);
```

### `DCC_FetchApplicationCommands`

GET the scope's commands; body is a JSON array of command objects. with_localizations includes name/description localization dictionaries.

```pawn
bool:DCC_FetchApplicationCommands(const guild_id[] = "", bool:with_localizations = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateApplicationCommand`

POST a command from a full command object JSON, e.g.

```pawn
bool:DCC_CreateApplicationCommand(const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationCommand`

GET one command by snowflake; body is the command object.

```pawn
bool:DCC_FetchApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditApplicationCommand`

PATCH one command; only fields present in command_json change.

```pawn
bool:DCC_EditApplicationCommand(const command_id[], const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteApplicationCommand`

DELETE one command by snowflake (cached or not). 204 on success.

```pawn
bool:DCC_DeleteApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkOverwriteApplicationCommands`

PUT a JSON array of command objects, replacing the ENTIRE scope: commands missing from the array are deleted on Discord ("[]" deletes all of them).

```pawn
bool:DCC_BulkOverwriteApplicationCommands(const commands_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildCommandPermissions`

GET every command's permission overwrites in the guild; body is an array of {id, application_id, guild_id, permissions}.

```pawn
bool:DCC_FetchGuildCommandPermissions(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationCommandPermissions`

GET one command's permission overwrites in the guild.

```pawn
bool:DCC_FetchApplicationCommandPermissions(const guild_id[], const command_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditApplicationCommandPermissions`

PUT the full replacement overwrite array for one command: "[{\"id\":\"<role snowflake>\",\"type\":1,\"permission\":true}]" "[]" clears all overwrites.

```pawn
bool:DCC_EditApplicationCommandPermissions(const guild_id[], const command_id[], const permissions_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkEditGuildCommandPermissions`

PUT overwrites for several commands at once: "[{\"id\":\"<command snowflake>\",\"permissions\":[...]}, ...]"

```pawn
bool:DCC_BulkEditGuildCommandPermissions(const guild_id[], const permissions_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateInteractionResponse`

POST the initial response. data_json is the callback data object ("" = no data). with_response=true returns the created resource in the callback body; otherwise Discord answers 204/empty.

```pawn
bool:DCC_CreateInteractionResponse(DCC_Interaction:interaction, response_type, const data_json[] = "", bool:with_response = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeferInteractionResponse`

Type 5: "bot is thinking..." placeholder (component/modal interactions; commands are already deferred).

```pawn
bool:DCC_DeferInteractionResponse(DCC_Interaction:interaction, bool:ephemeral = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeferInteractionUpdate`

Type 6: acknowledge a component interaction, message unchanged.

```pawn
bool:DCC_DeferInteractionUpdate(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateInteractionMessage`

Type 7: replace the message the component sits on. data_json example: "{\"content\":\"done\",\"components\":[]}"

```pawn
bool:DCC_UpdateInteractionMessage(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendInteractionAutocomplete`

Type 8: answer DCC_OnAutocomplete. choices_json is an array of at most 25 {"name","value"} objects, e.g.

```pawn
bool:DCC_SendInteractionAutocomplete(DCC_Interaction:interaction, const choices_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendInteractionModalJson`

Type 9: modal from raw JSON {"title","custom_id","components"} (DCC_SendInteractionModal remains the pawn-object variant).

```pawn
bool:DCC_SendInteractionModalJson(DCC_Interaction:interaction, const modal_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetOriginalInteractionResponse`

GET the original response message object.

```pawn
bool:DCC_GetOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditOriginalInteractionResponse`

PATCH the original response with a message object JSON (content/embeds/components/flags/allowed_mentions/...).

```pawn
bool:DCC_EditOriginalInteractionResponse(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteOriginalInteractionResponse`

DELETE the original response. 204 on success.

```pawn
bool:DCC_DeleteOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateInteractionFollowup`

POST a followup message object JSON; "flags":64 makes it ephemeral. wait=true returns the created message (with its id) in the callback body, otherwise 204/empty.

```pawn
bool:DCC_CreateInteractionFollowup(DCC_Interaction:interaction, const data_json[], bool:wait = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInteractionFollowup`

GET / PATCH / DELETE one followup message by snowflake.

```pawn
bool:DCC_GetInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditInteractionFollowup`

Edit interaction followup over REST; the result arrives in the callback.

```pawn
bool:DCC_EditInteractionFollowup(DCC_Interaction:interaction, const message_id[], const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteInteractionFollowup`

Delete interaction followup over REST; the result arrives in the callback.

```pawn
bool:DCC_DeleteInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInteractionType`

Discord interaction type (1 ping, 2 command, 3 component, 4 autocomplete, 5 modal submit).

```pawn
bool:DCC_GetInteractionType(DCC_Interaction:interaction, &DCC_InteractionType:type);
```

### `DCC_GetInteractionId`

Interaction snowflake id (the token stays internal).

```pawn
bool:DCC_GetInteractionId(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionFocusedOption`

Autocomplete: the focused option's dotted path + partial value.

```pawn
bool:DCC_GetInteractionFocusedOption(DCC_Interaction:interaction, path[], value[], &DCC_CommandOptionType:type, path_size = sizeof path, value_size = sizeof value);
```

### `DCC_GetInteractionLocale`

Invoking user's selected language (e.g.

```pawn
bool:DCC_GetInteractionLocale(DCC_Interaction:interaction, locale[], guild_locale[], locale_size = sizeof locale, guild_locale_size = sizeof guild_locale);
```

### `DCC_GetInteractionResolved`

One object from the interaction's resolved data as JSON text (read it with DCC_Json*). kind is "user", "member", "role", "channel", "message" or "attachment"; id is the snowflake the option referenced.

```pawn
bool:DCC_GetInteractionResolved(DCC_Interaction:interaction, const kind[], const id[], dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionAuthorizingOwners`

Authorizing_integration_owners as JSON text: object mapping integration type ("0" guild install, "1" user install) to the owning guild/user snowflake ("{}" when absent).

```pawn
bool:DCC_GetInteractionAuthorizingOwners(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

### `DCC_SetAutoDeferCommands`

Toggle automatic deferring of application-command interactions at runtime; returns the previous setting.

```pawn
bool:DCC_SetAutoDeferCommands(bool:enabled);
```

### `DCC_GetAutoDeferCommands`

Read whether application commands are auto-deferred.

```pawn
bool:DCC_GetAutoDeferCommands();
```

### `DCC_ModifyApplicationCommandPermissionsEx`

Replace one command's guild permissions, authorized with the user's OAuth2 access token (scope applications.commands.permissions.update) instead of the bot token; the result arrives in the callback.

```pawn
bool:DCC_ModifyApplicationCommandPermissionsEx(const guild_id[], const command_id[], const permissions_json[], const bearer_token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildApplicationCommandPermissionsEx`

Replace all command permissions in a guild (bulk form), authorized with the user's OAuth2 access token (scope applications.commands.permissions.update) instead of the bot token; the result arrives in the callback.

```pawn
bool:DCC_ModifyGuildApplicationCommandPermissionsEx(const guild_id[], const permissions_json[], const bearer_token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BuildAutocompleteChoice`

Build autocomplete choice.

```pawn
bool:DCC_BuildAutocompleteChoice(const name[], const value[], dest[], max_size = sizeof dest);
```

### `DCC_BuildAutocompleteChoiceInt`

Build autocomplete choice int.

```pawn
bool:DCC_BuildAutocompleteChoiceInt(const name[], value, dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionDataJson`

Raw interaction "data" object as JSON text, cached at delivery and retained for the interaction's 15-minute lifetime: commands/autocomplete carry {id, name, type, options, resolved, target_id?}, components/modal submits …

```pawn
bool:DCC_GetInteractionDataJson(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

### `DCC_GetInteractionCommandJson`

Same, restricted to application-command (type 2) and autocomplete (type 4) interactions: read the raw options/resolved tree (nested sub-command options, focused flag, resolved user/member/role/channel/message/attachment …

```pawn
bool:DCC_GetInteractionCommandJson(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

---

## Emoji, stickers & soundboard (39)

See also: [[Emojis and Reactions]].

### `DCC_CreateEmoji`

Create emoji.

```pawn
DCC_Emoji:DCC_CreateEmoji(const name[DCC_EMOJI_NAME_SIZE], const snowflake[DCC_ID_SIZE] = "");
```

### `DCC_DeleteEmoji`

Delete emoji.

```pawn
DCC_DeleteEmoji(DCC_Emoji:emoji);
```

### `DCC_GetEmojiName`

Read emoji name.

```pawn
DCC_GetEmojiName(DCC_Emoji:emoji, dest[DCC_EMOJI_NAME_SIZE], maxlen = DCC_EMOJI_NAME_SIZE);
```

### `DCC_GetGuildEmojiCount`

Read guild emoji count.

```pawn
bool:DCC_GetGuildEmojiCount(DCC_Guild:guild, &count);
```

### `DCC_GetGuildStickerCount`

Read guild sticker count.

```pawn
bool:DCC_GetGuildStickerCount(DCC_Guild:guild, &count);
```

### `DCC_GetRoleUnicodeEmoji`

Read role unicode emoji.

```pawn
bool:DCC_GetRoleUnicodeEmoji(DCC_Role:role, dest[], max_size = sizeof dest);
```

### `DCC_FetchGuildEmojis`

GET all guild emoji; body is a JSON array of emoji objects.

```pawn
bool:DCC_FetchGuildEmojis(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildEmoji`

POST a new guild emoji. name is 2-32 chars (letters, digits, underscores).

```pawn
bool:DCC_CreateGuildEmoji(const guild_id[], const name[], const image_file[] = "", const image_data_uri[] = "", const roles[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildEmoji`

GET one guild emoji; body is the emoji object.

```pawn
bool:DCC_FetchGuildEmoji(const guild_id[], const emoji_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildEmoji`

PATCH a guild emoji. name "" leaves the name unchanged; roles are only sent when set_roles is true (roles "" then clears the role restriction).

```pawn
bool:DCC_ModifyGuildEmoji(const guild_id[], const emoji_id[], const name[] = "", const roles[] = "", bool:set_roles = false, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildEmoji`

DELETE a guild emoji (204, empty body).

```pawn
bool:DCC_DeleteGuildEmoji(const guild_id[], const emoji_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildStickers`

GET all guild stickers; body is a JSON array of sticker objects.

```pawn
bool:DCC_FetchGuildStickers(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildSticker`

POST a new guild sticker (multipart upload). name 2-30 chars, description "" or 2-100 chars, tags is the related unicode emoji or custom emoji name (max 200 chars), file_path is a .png/.apng/.gif/.json (Lottie) file on …

```pawn
bool:DCC_CreateGuildSticker(const guild_id[], const name[], const description[], const tags[], const file_path[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildSticker`

GET one guild sticker; body is the sticker object.

```pawn
bool:DCC_FetchGuildSticker(const guild_id[], const sticker_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildSticker`

PATCH a guild sticker. name/tags "" leave them unchanged; the description is only sent when set_description is true ("" then clears it).

```pawn
bool:DCC_ModifyGuildSticker(const guild_id[], const sticker_id[], const name[] = "", const description[] = "", bool:set_description = false, const tags[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildSticker`

DELETE a guild sticker (204, empty body).

```pawn
bool:DCC_DeleteGuildSticker(const guild_id[], const sticker_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchSticker`

GET any sticker (guild or standard) by id; body is the sticker object, which is also cached.

```pawn
bool:DCC_FetchSticker(const sticker_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchStickerPacks`

GET the Nitro sticker packs.

```pawn
bool:DCC_FetchStickerPacks(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchStickerPack`

GET one sticker pack; body is the pack object, its stickers are cached.

```pawn
bool:DCC_FetchStickerPack(const pack_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchSoundboardDefaultSounds`

GET the default soundboard sounds; body is a JSON array of sound objects.

```pawn
bool:DCC_FetchSoundboardDefaultSounds(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildSoundboardSounds`

GET a guild's soundboard sounds; body is a JSON array of sound objects.

```pawn
bool:DCC_FetchGuildSoundboardSounds(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildSoundboardSound`

POST a new guild sound. name 2-32 chars.

```pawn
bool:DCC_CreateGuildSoundboardSound(const guild_id[], const name[], const sound_file[] = "", const sound_data_uri[] = "", Float:volume = -1.0, const emoji_id[] = "", const emoji_name[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildSoundboardSound`

GET one guild sound; body is the sound object.

```pawn
bool:DCC_FetchGuildSoundboardSound(const guild_id[], const sound_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildSoundboardSound`

PATCH a guild sound. name "" / volume -1.0 leave them unchanged.

```pawn
bool:DCC_ModifyGuildSoundboardSound(const guild_id[], const sound_id[], const name[] = "", Float:volume = -1.0, const emoji_id[] = "", const emoji_name[] = "", bool:clear_emoji = false, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildSoundboardSound`

DELETE a guild sound (204, empty body).

```pawn
bool:DCC_DeleteGuildSoundboardSound(const guild_id[], const sound_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendSoundboardSound`

POST play a soundboard sound in a voice channel the bot is connected to (join first with DCC_UpdateVoiceState; needs SPEAK + USE_SOUNDBOARD).

```pawn
bool:DCC_SendSoundboardSound(const channel_id[], const sound_id[], const source_guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RequestSoundboardSounds`

Op 31 Request Soundboard Sounds: guild_ids is a comma-separated list of 1-100 guild ids.

```pawn
bool:DCC_RequestSoundboardSounds(const guild_ids[]);
```

### `DCC_GetCachedGuildEmojiCount`

Read cached guild emoji count.

```pawn
bool:DCC_GetCachedGuildEmojiCount(const guild_id[], &count);
```

### `DCC_GetCachedGuildEmoji`

The offset-th cached guild emoji (ordered by snowflake), or DCC_INVALID_EMOJI when out of range.

```pawn
DCC_Emoji:DCC_GetCachedGuildEmoji(const guild_id[], offset);
```

### `DCC_GetEmojiId`

Snowflake of a custom emoji; "" for a unicode emoji.

```pawn
bool:DCC_GetEmojiId(DCC_Emoji:emoji, dest[], max_size = sizeof dest);
```

### `DCC_IsEmojiAnimated`

Animated flag: the real value for cached guild emoji, false for locally created emoji (unknown).

```pawn
bool:DCC_IsEmojiAnimated(DCC_Emoji:emoji, &bool:is_animated);
```

### `DCC_GetCachedGuildStickerCount`

Read cached guild sticker count.

```pawn
bool:DCC_GetCachedGuildStickerCount(const guild_id[], &count);
```

### `DCC_GetCachedGuildSticker`

The offset-th cached guild sticker (ordered by snowflake).

```pawn
bool:DCC_GetCachedGuildSticker(const guild_id[], offset, id_dest[], name_dest[], max_id_size = sizeof id_dest, max_name_size = sizeof name_dest);
```

### `DCC_FetchApplicationEmojis`

Emoji owned by the application itself, usable in every guild the app is in and in DMs. application_id "" means this bot's application (known after READY; before that the callback fires once with status 0).

```pawn
bool:DCC_FetchApplicationEmojis(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateApplicationEmoji`

POST a new application emoji.

```pawn
bool:DCC_CreateApplicationEmoji(const application_id[], const name[], const image_file[] = "", const image_data_uri[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationEmoji`

GET one application emoji; body is the emoji object.

```pawn
bool:DCC_FetchApplicationEmoji(const application_id[], const emoji_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyApplicationEmoji`

PATCH an application emoji; name is the only editable field.

```pawn
bool:DCC_ModifyApplicationEmoji(const application_id[], const emoji_id[], const name[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteApplicationEmoji`

DELETE an application emoji (204, empty body).

```pawn
bool:DCC_DeleteApplicationEmoji(const application_id[], const emoji_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetCachedApplicationEmojiCount`

Application_id "" reads this bot's application (0 when the id is not known yet / nothing cached).

```pawn
bool:DCC_GetCachedApplicationEmojiCount(const application_id[], &count);
```

---

## Webhooks (17)

### `DCC_CreateChannelWebhook`

POST /channels/{id}/webhooks; body is the webhook object (including token). name 1-80 chars, must not contain "clyde" or "discord". avatar_data is a data:image/png|jpeg|gif;base64,...

```pawn
bool:DCC_CreateChannelWebhook(const channel_id[], const name[], const avatar_data[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetChannelWebhooks`

GET /channels/{id}/webhooks (JSON array).

```pawn
bool:DCC_GetChannelWebhooks(const channel_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetGuildWebhooks`

GET /guilds/{id}/webhooks (JSON array).

```pawn
bool:DCC_GetGuildWebhooks(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetWebhook`

GET /webhooks/{id} with bot auth.

```pawn
bool:DCC_GetWebhook(const webhook_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyWebhook`

PATCH /webhooks/{id} with bot auth.

```pawn
bool:DCC_ModifyWebhook(const webhook_id[], const name[] = "", const avatar_data[] = "", const channel_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteWebhook`

DELETE /webhooks/{id} with bot auth (204 on success).

```pawn
bool:DCC_DeleteWebhook(const webhook_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetWebhookWithToken`

GET /webhooks/{id}/{token}.

```pawn
bool:DCC_GetWebhookWithToken(const webhook_id[], const token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyWebhookWithToken`

PATCH /webhooks/{id}/{token}.

```pawn
bool:DCC_ModifyWebhookWithToken(const webhook_id[], const token[], const name[] = "", const avatar_data[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteWebhookWithToken`

DELETE /webhooks/{id}/{token} (204 on success).

```pawn
bool:DCC_DeleteWebhookWithToken(const webhook_id[], const token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ExecuteWebhook`

POST /webhooks/{id}/{token}.

```pawn
bool:DCC_ExecuteWebhook(const webhook_id[], const token[], const content[] = "", const embeds_json[] = "", const components_json[] = "", const username[] = "", const avatar_url[] = "", bool:tts = false, const thread_id[] = "", bool:wait = false, const allowed_mentions_json[] = "", flags = 0, const thread_name[] = "", const applied_tags[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ExecuteWebhookWithFile`

Multipart form of DCC_ExecuteWebhook with one file attachment (server-side file_path, 25 MiB cap; filename/content_type default from the path).

```pawn
bool:DCC_ExecuteWebhookWithFile(const webhook_id[], const token[], const content[], const file_path[], const filename[] = "", const content_type[] = "", const username[] = "", const avatar_url[] = "", bool:tts = false, const thread_id[] = "", bool:wait = false, const embeds_json[] = "", const components_json[] = "", const allowed_mentions_json[] = "", flags = 0, const thread_name[] = "", const applied_tags[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ExecuteSlackWebhook`

POST /webhooks/{id}/{token}/slack with a Slack incoming-webhook JSON payload ({"text":"...","attachments":[...]} etc.).

```pawn
bool:DCC_ExecuteSlackWebhook(const webhook_id[], const token[], const body_json[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ExecuteGitHubWebhook`

POST /webhooks/{id}/{token}/github with a GitHub webhook event JSON payload.

```pawn
bool:DCC_ExecuteGitHubWebhook(const webhook_id[], const token[], const body_json[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetWebhookMessage`

GET /webhooks/{id}/{token}/messages/{message_id}; only messages sent by this webhook. thread_id for thread/forum posts.

```pawn
bool:DCC_GetWebhookMessage(const webhook_id[], const token[], const message_id[], const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_EditWebhookMessage`

PATCH the same route. "" = unchanged (embeds/components "[]" clears them); clear_content sends content "" explicitly. flags -1 = unchanged, otherwise SUPPRESS_EMBEDS / IS_COMPONENTS_V2 only.

```pawn
bool:DCC_EditWebhookMessage(const webhook_id[], const token[], const message_id[], const content[] = "", bool:clear_content = false, const embeds_json[] = "", const components_json[] = "", const allowed_mentions_json[] = "", flags = -1, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteWebhookMessage`

DELETE the same route (204 on success).

```pawn
bool:DCC_DeleteWebhookMessage(const webhook_id[], const token[], const message_id[], const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ExecuteGitHubWebhookEx`

Same GitHub-compatible execute, with event_name sent as the X-GitHub-Event header exactly like a real GitHub delivery.

```pawn
bool:DCC_ExecuteGitHubWebhookEx(const webhook_id[], const token[], const body_json[], const event_name[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Invites (15)

### `DCC_FetchGuildInvites`

GET /guilds/{guild.id}/invites (also fills the invite cache)

```pawn
bool:DCC_FetchGuildInvites(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetCachedInviteCount`

Read cached invite count.

```pawn
bool:DCC_GetCachedInviteCount(&count);
```

### `DCC_GetCachedInviteGuild`

Read cached invite guild.

```pawn
bool:DCC_GetCachedInviteGuild(const code[], dest[], max_size = sizeof dest);
```

### `DCC_GetCachedInviteChannel`

Read cached invite channel.

```pawn
bool:DCC_GetCachedInviteChannel(const code[], dest[], max_size = sizeof dest);
```

### `DCC_GetChannelInvites`

GET /channels/{id}/invites (JSON array in the callback body)

```pawn
bool:DCC_GetChannelInvites(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateChannelInvite`

POST /channels/{id}/invites. max_age 0 = never expires (max 604800), max_uses 0 = unlimited (max 100). target_type stream needs target_user_id, embedded application needs target_application_id.

```pawn
bool:DCC_CreateChannelInvite(DCC_Channel:channel, max_age = 86400, max_uses = 0, bool:temporary = false, bool:unique = false, target_type = DCC_INVITE_TARGET_NONE, const target_user_id[] = "", const target_application_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInvite`

GET /invites/{code}. with_counts adds approximate member counts; scheduled_event_id embeds that guild scheduled event.

```pawn
bool:DCC_GetInvite(const code[], bool:with_counts = false, bool:with_expiration = false, const scheduled_event_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteInvite`

DELETE /invites/{code}; body is the deleted invite object.

```pawn
bool:DCC_DeleteInvite(const code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInviteTargetUsers`

GET /invites/{code}/target-users.

```pawn
bool:DCC_GetInviteTargetUsers(const code[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateInviteTargetUsers`

PUT /invites/{code}/target-users: REPLACES the whole target list from comma-separated user_ids ("" clears it, max 10000), uploaded as the target_users_file CSV and processed asynchronously -- poll …

```pawn
bool:DCC_UpdateInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddInviteTargetUser`

PUT /invites/{code}/target-users/{user_id} (204, in place).

```pawn
bool:DCC_AddInviteTargetUser(const code[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveInviteTargetUser`

DELETE /invites/{code}/target-users/{user_id} (204, in place).

```pawn
bool:DCC_RemoveInviteTargetUser(const code[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkAddInviteTargetUsers`

POST /invites/{code}/target-users/bulk-add with comma-separated user_ids, 1-1000 ids (204, in place).

```pawn
bool:DCC_BulkAddInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkDeleteInviteTargetUsers`

POST /invites/{code}/target-users/bulk-delete, same shape.

```pawn
bool:DCC_BulkDeleteInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInviteTargetUsersJobStatus`

GET /invites/{code}/target-users/job-status; body is {status,total_users,processed_users,error_message?} with the DCC_INVITE_TARGET_JOB_* status values.

```pawn
bool:DCC_GetInviteTargetUsersJobStatus(const code[], const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## AutoMod (5)

### `DCC_FetchAutoModRules`

All rule endpoints need MANAGE_GUILD (plus MODERATE_MEMBERS for a TIMEOUT action).

```pawn
bool:DCC_FetchAutoModRules(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchAutoModRule`

Fetch auto mod rule over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchAutoModRule(const guild_id[], const rule_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateAutoModRule`

Create a rule. name max 100 chars.

```pawn
bool:DCC_CreateAutoModRule(const guild_id[], const name[], event_type, trigger_type, const trigger_metadata_json[], const actions_json[], bool:enabled = false, const exempt_roles[] = "", const exempt_channels[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyAutoModRule`

Modify a rule. The trigger type cannot be changed (delete + recreate). trigger_metadata_json, when given, replaces the whole metadata object -- send the complete object for the rule's trigger.

```pawn
bool:DCC_ModifyAutoModRule(const guild_id[], const rule_id[], const name[] = "", event_type = -1, const trigger_metadata_json[] = "", const actions_json[] = "", enabled = -1, const exempt_roles[] = "", const exempt_channels[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteAutoModRule`

Delete auto mod rule over REST; the result arrives in the callback.

```pawn
bool:DCC_DeleteAutoModRule(const guild_id[], const rule_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Scheduled events & stage (12)

### `DCC_CreateStageInstance`

POST /stage-instances on a stage channel (GUILD_STAGE_VOICE)

```pawn
bool:DCC_CreateStageInstance(DCC_Channel:channel, const topic[], privacy_level = DCC_STAGE_PRIVACY_GUILD_ONLY, bool:send_start_notification = false, const guild_scheduled_event_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetStageInstance`

GET /stage-instances/{channel.id}.

```pawn
bool:DCC_GetStageInstance(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyStageInstance`

PATCH /stage-instances/{channel.id}; "" / -1 leaves unchanged.

```pawn
bool:DCC_ModifyStageInstance(DCC_Channel:channel, const topic[] = "", privacy_level = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteStageInstance`

DELETE /stage-instances/{channel.id}; the stage channel stays.

```pawn
bool:DCC_DeleteStageInstance(DCC_Channel:channel, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetStageInstanceTopic`

Cached stage-instance state; empty topic / -1 privacy when no stage instance is live or known.

```pawn
DCC_GetStageInstanceTopic(DCC_Channel:channel, dest[], max_size = sizeof dest);
```

### `DCC_GetStageInstancePrivacyLevel`

Read stage instance privacy level.

```pawn
DCC_GetStageInstancePrivacyLevel(DCC_Channel:channel, &privacy_level);
```

### `DCC_FetchGuildScheduledEvents`

Bodies are scheduled event objects (list/users = JSON arrays).

```pawn
bool:DCC_FetchGuildScheduledEvents(const guild_id[], bool:with_user_count = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateGuildScheduledEvent`

Create an event. name 1-100 chars, description max 1000 ("" omits it), times are ISO8601 ("2026-12-25T20:00:00Z").

```pawn
bool:DCC_CreateGuildScheduledEvent(const guild_id[], const channel_id[], const name[], const description[], const scheduled_start_time[], const scheduled_end_time[], privacy_level, entity_type, const entity_metadata_json[] = "", const image[] = "", const recurrence_rule_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildScheduledEvent`

Fetch guild scheduled event over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchGuildScheduledEvent(const guild_id[], const event_id[], bool:with_user_count = false, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyGuildScheduledEvent`

Modify an event. "-" clears channel_id (to null), description, scheduled_end_time and image; entity_metadata_json / recurrence_rule_json "null" clears them.

```pawn
bool:DCC_ModifyGuildScheduledEvent(const guild_id[], const event_id[], const channel_id[] = "", const name[] = "", const description[] = "", const scheduled_start_time[] = "", const scheduled_end_time[] = "", privacy_level = -1, entity_type = -1, const entity_metadata_json[] = "", status = -1, const image[] = "", const recurrence_rule_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteGuildScheduledEvent`

Delete guild scheduled event over REST; the result arrives in the callback.

```pawn
bool:DCC_DeleteGuildScheduledEvent(const guild_id[], const event_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGuildScheduledEventUsers`

Users subscribed to an event: [{guild_scheduled_event_id, user, member?}]. limit 1-100; before/after_user_id paginate by user id.

```pawn
bool:DCC_FetchGuildScheduledEventUsers(const guild_id[], const event_id[], limit = 100, bool:with_member = false, const before_user_id[] = "", const after_user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

---

## Application, lobby, SKU & entitlements (45)

### `DCC_GetApplicationRoleConnection`

Read application role connection.

```pawn
bool:DCC_GetApplicationRoleConnection(const application_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateApplicationRoleConnection`

Options_json keys: platform_name, platform_username, metadata (object of string/number/bool values).

```pawn
bool:DCC_UpdateApplicationRoleConnection(const application_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteApplicationRoleConnection`

Delete application role connection over REST; the result arrives in the callback.

```pawn
bool:DCC_DeleteApplicationRoleConnection(const application_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchCurrentApplication`

GET /applications/@me; body is the application object.

```pawn
bool:DCC_FetchCurrentApplication(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyCurrentApplication`

PATCH /applications/@me. description max 400 chars ("-" clears to ""); icon/cover_image are data URIs ("-" clears to null); the three URLs must be https:// ("-" clears to null); tags is '|' separated, max 5 tags of max …

```pawn
bool:DCC_ModifyCurrentApplication(const description[] = "", const icon[] = "", const cover_image[] = "", const interactions_endpoint_url[] = "", const role_connections_verification_url[] = "", const custom_install_url[] = "", const tags[] = "", const install_params_json[] = "", const integration_types_config_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationActivityInstance`

Embedded Activity instance by id; body is the activity instance object (participants, location, ...).

```pawn
bool:DCC_FetchApplicationActivityInstance(const instance_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationSkus`

Body is a JSON array of SKU objects.

```pawn
bool:DCC_FetchApplicationSkus(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationEntitlements`

List entitlements; body is a JSON array. sku_ids is comma-separated; before/after_id paginate by entitlement id; limit 1-100; exclude_ended/exclude_deleted -1 = Discord default (ended included, deleted excluded), 0/1 = …

```pawn
bool:DCC_FetchApplicationEntitlements(const application_id[] = "", const user_id[] = "", const sku_ids[] = "", const before_id[] = "", const after_id[] = "", limit = 100, const guild_id[] = "", exclude_ended = -1, exclude_deleted = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationEntitlement`

Fetch application entitlement over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchApplicationEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateTestEntitlement`

Test entitlement for development: Discord acts as if the guild (owner_type 1) or user (owner_type 2) owns the SKU. Body is a partial entitlement object (test entitlements do not expire).

```pawn
bool:DCC_CreateTestEntitlement(const sku_id[], const owner_id[], owner_type, const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteTestEntitlement`

Delete a test entitlement (only test entitlements; 204).

```pawn
bool:DCC_DeleteTestEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ConsumeEntitlement`

Mark a consumable SKU entitlement as consumed (204).

```pawn
bool:DCC_ConsumeEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchSkuSubscriptions`

Subscriptions of one SKU; body is a JSON array. limit 1-100.

```pawn
bool:DCC_FetchSkuSubscriptions(const sku_id[], const before_id[] = "", const after_id[] = "", limit = 100, const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchSkuSubscription`

Fetch SKU subscription over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchSkuSubscription(const sku_id[], const subscription_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateLobby`

Metadata_json values are flat string objects ({"key":"value"}), max total key+value length 1000; "null" clears where clearing is meaningful.

```pawn
bool:DCC_CreateLobby(const metadata_json[] = "", const members_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateOrJoinLobby`

Create-or-join by secret (max 250 chars) as the calling user.

```pawn
bool:DCC_CreateOrJoinLobby(const secret[], const lobby_metadata_json[] = "", const member_metadata_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchLobby`

Fetch lobby over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyLobby`

Modify a lobby (Bot token). members_json REPLACES the member list (members not listed are removed).

```pawn
bool:DCC_ModifyLobby(const lobby_id[], const metadata_json[] = "", const members_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteLobby`

Delete a lobby (Bot token, 204; safe if already deleted).

```pawn
bool:DCC_DeleteLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LinkLobbyChannel`

Link a guild text channel to the lobby ("" unlinks).

```pawn
bool:DCC_LinkLobbyChannel(const lobby_id[], const channel_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_AddLobbyMember`

Add a member or update their fields (Bot token). flags -1 = unchanged, otherwise DCC_LOBBY_MEMBER_FLAG_* bits. additional_name "" = unchanged, "-" clears, else 1-80 chars.

```pawn
bool:DCC_AddLobbyMember(const lobby_id[], const user_id[], const metadata_json[] = "", flags = -1, const additional_name[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_RemoveLobbyMember`

Remove a member server-side (Bot token, 204).

```pawn
bool:DCC_RemoveLobbyMember(const lobby_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LeaveLobby`

The calling user leaves the lobby.

```pawn
bool:DCC_LeaveLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateLobbyInvite`

Single-use one-hour invite to the lobby's linked channel; body is {"code":"..."}.

```pawn
bool:DCC_CreateLobbyInvite(const lobby_id[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_BulkUpdateLobbyMembers`

Bulk add/update/remove up to 25 members (Bot token).

```pawn
bool:DCC_BulkUpdateLobbyMembers(const lobby_id[], const members_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchLobbyMessages`

Most recent lobby messages, limit 1-200.

```pawn
bool:DCC_FetchLobbyMessages(const lobby_id[], limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendLobbyMessage`

Send a message to the lobby as the calling user. flags -1 omits the field.

```pawn
bool:DCC_SendLobbyMessage(const lobby_id[], const content[], const metadata_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SetLobbyMessageModerationMetadata`

Set moderation metadata on a lobby message (Bot token, 204). metadata_json is a flat string object: max 5 keys, key max 1024 chars, value max 2000 chars.

```pawn
bool:DCC_SetLobbyMessageModerationMetadata(const lobby_id[], const message_id[], const metadata_json[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationIdentitiesByExternalId`

Resolve an external account to Discord identities: GET /applications/{id}/application-identities/{provider_type}/ {provider_issued_user_id}.

```pawn
bool:DCC_FetchApplicationIdentitiesByExternalId(const provider_type[], const provider_issued_user_id[], const provider_id[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationIdentityProfile`

GET the profile stored on the user's matching identity; body is {username, metadata, data} (see the update native for the data shape).

```pawn
bool:DCC_FetchApplicationIdentityProfile(const user_id[], const provider_issued_user_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateApplicationIdentityProfile`

PATCH the profile. username "" = unchanged, "-" clears (max 1024 chars). data_json is the profile data object and REPLACES the stored data wholesale -- always send the complete set; "null" clears it, "" leaves it …

```pawn
bool:DCC_UpdateApplicationIdentityProfile(const user_id[], const provider_issued_user_id[], const username[] = "", const data_json[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchUserApplicationIdentities`

GET all of the user's identities for this application (same wrapped list shape as the by-external-id native).

```pawn
bool:DCC_FetchUserApplicationIdentities(const user_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_DeleteApplicationIdentity`

POST .../delete: delete one identity and its profile data (204).

```pawn
bool:DCC_DeleteApplicationIdentity(const user_id[], const provider_type[], const provider_issued_user_id[], const provider_id[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchApplicationRoleConnectionMetadata`

GET the schema; body is a JSON array of at most 5 records {type, key, name, description, name_localizations?, description_localizations?}.

```pawn
bool:DCC_FetchApplicationRoleConnectionMetadata(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UpdateApplicationRoleConnectionMetadata`

PUT the schema; metadata_json is a JSON array of at most 5 records and REPLACES the whole schema ("[]" clears it).

```pawn
bool:DCC_UpdateApplicationRoleConnectionMetadata(const metadata_json[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchOAuth2CurrentApplication`

GET /oauth2/applications/@me with the bot token; body is the application object (OAuth2-flavoured view).

```pawn
bool:DCC_FetchOAuth2CurrentApplication(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_ModifyCurrentApplicationEventWebhooks`

PATCH /applications/@me, event-webhooks fields only (the other fields stay on DCC_ModifyCurrentApplication).

```pawn
bool:DCC_ModifyCurrentApplicationEventWebhooks(const event_webhooks_url[] = "", event_webhooks_status = -1, const event_webhooks_types[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateOrJoinLobbyEx`

Same, authorized with the user's OAuth2 access token (sdk.social_layer) instead of the bot token.

```pawn
bool:DCC_CreateOrJoinLobbyEx(const secret[], const bearer_token[], const lobby_metadata_json[] = "", const member_metadata_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LinkLobbyChannelEx`

Link lobby channel (extended variant) over REST; the result arrives in the callback.

```pawn
bool:DCC_LinkLobbyChannelEx(const lobby_id[], const bearer_token[], const channel_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_LeaveLobbyEx`

Leave lobby (extended variant) over REST; the result arrives in the callback.

```pawn
bool:DCC_LeaveLobbyEx(const lobby_id[], const bearer_token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_CreateLobbyInviteEx`

User_id "" (@me, the token's user) is the documented form.

```pawn
bool:DCC_CreateLobbyInviteEx(const lobby_id[], const bearer_token[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchLobbyMessagesEx`

Fetch lobby messages (extended variant) over REST; the result arrives in the callback.

```pawn
bool:DCC_FetchLobbyMessagesEx(const lobby_id[], const bearer_token[], limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendLobbyMessageEx`

Send lobby message (extended variant) over REST; the result arrives in the callback.

```pawn
bool:DCC_SendLobbyMessageEx(const lobby_id[], const content[], const bearer_token[], const metadata_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetInteractionEntitlements`

Entitlements array as JSON text ("[]" when none).

```pawn
bool:DCC_GetInteractionEntitlements(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
```

### `DCC_GetBotApplicationFlags`

Read the application flags from the READY dispatch (false before the first READY).

```pawn
bool:DCC_GetBotApplicationFlags(&flags);
```

---

## CDN URL builders (27)

### `DCC_GetGuildWidgetJsonUrl`

Builds the public widget JSON URL (no request is sent).

```pawn
bool:DCC_GetGuildWidgetJsonUrl(const guild_id[], dest[], max_size = sizeof dest);
```

### `DCC_GetGuildWidgetPngUrl`

Builds the widget PNG URL; style: "", "shield", "banner1".."banner4".

```pawn
bool:DCC_GetGuildWidgetPngUrl(const guild_id[], const style[] = "", dest[], max_size = sizeof dest);
```

### `DCC_GetGuildIconCdnUrl`

Format "" = auto (a hash starting with "a_" is animated and yields .gif, anything else .png); explicit formats: "png", "jpg", "webp", "gif".

```pawn
bool:DCC_GetGuildIconCdnUrl(const guild_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildSplashCdnUrl`

Read guild splash CDN URL.

```pawn
bool:DCC_GetGuildSplashCdnUrl(const guild_id[], const splash_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildDiscoverySplashCdnUrl`

Read guild discovery splash CDN URL.

```pawn
bool:DCC_GetGuildDiscoverySplashCdnUrl(const guild_id[], const discovery_splash_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetGuildBannerCdnUrl`

Read guild banner CDN URL.

```pawn
bool:DCC_GetGuildBannerCdnUrl(const guild_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedGuildIconUrl`

Cached-guild variants (false = guild has no such asset).

```pawn
bool:DCC_GetCachedGuildIconUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedGuildSplashUrl`

Read cached guild splash URL.

```pawn
bool:DCC_GetCachedGuildSplashUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedGuildDiscoverySplashUrl`

Read cached guild discovery splash URL.

```pawn
bool:DCC_GetCachedGuildDiscoverySplashUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedGuildBannerUrl`

Read cached guild banner URL.

```pawn
bool:DCC_GetCachedGuildBannerUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetEmojiCdnUrl`

Custom emoji (animated = the emoji's animated flag).

```pawn
bool:DCC_GetEmojiCdnUrl(const emoji_id[], bool:animated = false, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetStickerCdnUrl`

Sticker by DCC_STICKER_FORMAT_*: PNG/APNG -> .png, LOTTIE -> .json (size must be 0), GIF -> media proxy .gif.

```pawn
bool:DCC_GetStickerCdnUrl(const sticker_id[], format_type = 1, size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetApplicationIconCdnUrl`

Application icon / rich-presence cover image, team icon.

```pawn
bool:DCC_GetApplicationIconCdnUrl(const application_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetApplicationCoverCdnUrl`

Read application cover CDN URL.

```pawn
bool:DCC_GetApplicationCoverCdnUrl(const application_id[], const cover_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetTeamIconCdnUrl`

Read team icon CDN URL.

```pawn
bool:DCC_GetTeamIconCdnUrl(const team_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetAttachmentCdnUrl`

Attachment URL. Signed since Dec 2023: with ex/is/hm all "" the path builds but Discord answers 404; pass the ex/is/hm values copied from a url/proxy_url Discord gave you to reconstruct a working signed URL (a signature …

```pawn
bool:DCC_GetAttachmentCdnUrl(const channel_id[], const attachment_id[], const filename[], const ex[] = "", const is[] = "", const hm[] = "", dest[], max_size = sizeof dest);
```

### `DCC_GetUserAvatarCdnUrl`

CDN URL builders (synchronous, no request is sent) format "" = auto (a hash starting with "a_" is animated and yields .gif, anything else .png); explicit formats: "png", "jpg", "webp", "gif".

```pawn
bool:DCC_GetUserAvatarCdnUrl(const user_id[], const avatar_hash[] = "", const discriminator[] = "", const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetUserBannerCdnUrl`

Read user banner CDN URL.

```pawn
bool:DCC_GetUserBannerCdnUrl(const user_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetDefaultAvatarCdnUrl`

Read default avatar CDN URL.

```pawn
bool:DCC_GetDefaultAvatarCdnUrl(const user_id[], const discriminator[] = "", dest[], max_size = sizeof dest);
```

### `DCC_GetMemberAvatarCdnUrl`

Read member avatar CDN URL.

```pawn
bool:DCC_GetMemberAvatarCdnUrl(const guild_id[], const user_id[], const avatar_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetMemberBannerCdnUrl`

Read member banner CDN URL.

```pawn
bool:DCC_GetMemberBannerCdnUrl(const guild_id[], const user_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetRoleIconCdnUrl`

Read role icon CDN URL.

```pawn
bool:DCC_GetRoleIconCdnUrl(const role_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedUserAvatarUrl`

Cached variants. User/member avatar fall back to the default avatar (member: per-guild -> user -> default); banner/role icon return false when the asset does not exist.

```pawn
bool:DCC_GetCachedUserAvatarUrl(DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedUserBannerUrl`

Read cached user banner URL.

```pawn
bool:DCC_GetCachedUserBannerUrl(DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedMemberAvatarUrl`

Read cached member avatar URL.

```pawn
bool:DCC_GetCachedMemberAvatarUrl(DCC_Guild:guild, DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedMemberBannerUrl`

Read cached member banner URL.

```pawn
bool:DCC_GetCachedMemberBannerUrl(DCC_Guild:guild, DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### `DCC_GetCachedRoleIconUrl`

Read cached role icon URL.

```pawn
bool:DCC_GetCachedRoleIconUrl(DCC_Role:role, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

---

## Generic REST, JSON & gateway (13)

See also: [[Extended API]].

### `DCC_SendRestRequest`

Generic REST (Discord API v10) Escape hatch for every route that has no dedicated native yet.

```pawn
bool:DCC_SendRestRequest(const method[], const path[], const body[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_SendRestRequestEx`

Same as DCC_SendRestRequest, plus an audit-log reason (X-Audit-Log-Reason, max 512 chars; "" for none).

```pawn
bool:DCC_SendRestRequestEx(const method[], const path[], const body[], const audit_reason[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_UploadRestFile`

Multipart upload of one local file as part "files[0]"; `payload_json` is sent as the "payload_json" part ("" for none).

```pawn
bool:DCC_UploadRestFile(const method[], const path[], const payload_json[], const file_path[], const filename[] = "", const content_type[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_JsonGetString`

Read a string value from JSON text by dot-notation path into dest.

```pawn
bool:DCC_JsonGetString(const json[], const path[], dest[], size = sizeof dest);
```

### `DCC_JsonGetInt`

Read an integer value from JSON text by dot-notation path (default when missing or mistyped).

```pawn
DCC_JsonGetInt(const json[], const path[], default_value = 0);
```

### `DCC_JsonGetFloat`

Read a float value from JSON text by dot-notation path (default when missing or mistyped).

```pawn
Float:DCC_JsonGetFloat(const json[], const path[], Float:default_value = 0.0);
```

### `DCC_JsonGetBool`

Read a boolean value from JSON text by dot-notation path (default when missing or mistyped).

```pawn
bool:DCC_JsonGetBool(const json[], const path[], bool:default_value = false);
```

### `DCC_JsonHas`

Check whether a dot-notation path exists in JSON text (true even for a JSON null).

```pawn
bool:DCC_JsonHas(const json[], const path[]);
```

### `DCC_JsonArraySize`

Read the length of the JSON array at a dot-notation path (-1 when it is not an array).

```pawn
DCC_JsonArraySize(const json[], const path[] = "");
```

### `DCC_JsonGetRaw`

Read the sub-value at a dot-notation path as compact JSON text into dest.

```pawn
bool:DCC_JsonGetRaw(const json[], const path[], dest[], size = sizeof dest);
```

### `DCC_FetchGateway`

GET /gateway (public, no Authorization header sent).

```pawn
bool:DCC_FetchGateway(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_FetchGatewayBot`

GET /gateway/bot (bot token).

```pawn
bool:DCC_FetchGatewayBot(const callback[] = "", const format[] = "", {Float, _}:...);
```

### `DCC_GetShardInfo`

Read the shard id/count this process identifies as (0/1 = unsharded).

```pawn
bool:DCC_GetShardInfo(&shard_id, &shard_count);
```

---

## Misc (1)

### `DCC_EscapeMarkdown`

Escape Discord markdown characters in a string.

```pawn
DCC_EscapeMarkdown(const src[], dest[], max_size = sizeof dest);
```
