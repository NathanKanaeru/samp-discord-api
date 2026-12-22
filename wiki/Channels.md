# Channels

Channels hold messages, voice connections, threads, and DMs. Every channel
the bot can see is cached when the bot connects, and gateway updates keep
the cache fresh, so most code resolves a `DCC_Channel:` handle and calls
methods on it. On top of that, typed REST natives addressed by snowflake id
reach uncached channels and cover threads, stage instances, forum/media
channels, and permission overwrites. Messages themselves live in
[[Messages]]; creating channels inside a guild is also covered in
[[Guilds]]. Full signatures: [[API Reference]]; events: [[Callbacks]].

* [Channel types](#channel-types)
* [Channel handles](#channel-handles)
* [Channel metadata](#channel-metadata)
* [Sending messages](#sending-messages)
* [Editing, creating, and deleting channels](#editing-creating-and-deleting-channels)
* [Threads, stage instances, forum/media](#threads-stage-instances-forummedia)
* [Permission overwrites and invites](#permission-overwrites-and-invites)
* [Async REST pattern](#async-rest-pattern)
* [Channel callbacks](#channel-callbacks)
* [Reference](#reference)

## Channel types

```pawn
enum DCC_ChannelType
{
    GUILD_TEXT         = 0,
    DM                 = 1,
    GUILD_VOICE        = 2,
    GROUP_DM           = 3,
    GUILD_CATEGORY     = 4,
    GUILD_ANNOUNCEMENT = 5,   // formerly GUILD_NEWS
    GUILD_STORE        = 6,   // removed by Discord; kept so old data maps
    ANNOUNCEMENT_THREAD = 10,
    PUBLIC_THREAD      = 11,
    PRIVATE_THREAD     = 12,
    GUILD_STAGE_VOICE  = 13,
    GUILD_DIRECTORY    = 14,
    GUILD_FORUM        = 15,
    GUILD_MEDIA        = 16
};
```

Threads are channels: the handle-based natives (find/get/send/delete) work
on them, and `DCC_GetChannelType` returns the real type. Threads do **not**
fire `DCC_OnChannelDelete`; they have their own forwards (below).

## Channel handles

```pawn
new DCC_Channel:ch = DCC_FindChannelByName("general");
new DCC_Channel:bn = DCC_FindChannelById  ("123456789012345678");
```

Both return `DCC_INVALID_CHANNEL` when nothing matches — always check
before use. `DCC_FindChannelByName` matches the **first** channel with that
name across all guilds the bot is in; with several guilds sharing channel
names, prefer `DCC_FindChannelById` or iterate a guild's channels with
`DCC_GetGuildChannel` (see [[Guilds]]).

## Channel metadata

```pawn
new id_buf[DCC_ID_SIZE], name[64], topic[1024];
new DCC_ChannelType:type;
new DCC_Guild:guild;
new pos;
new bool:nsfw;
new DCC_Channel:parent;

DCC_GetChannelId            (ch, id_buf);
DCC_GetChannelType          (ch, type);
DCC_GetChannelGuild         (ch, guild);
DCC_GetChannelName          (ch, name);
DCC_GetChannelTopic         (ch, topic);
DCC_GetChannelPosition      (ch, pos);
DCC_IsChannelNsfw           (ch, nsfw);
DCC_GetChannelParentCategory(ch, parent);
```

`DCC_GetChannelGuild` yields `DCC_INVALID_GUILD` for DMs and group DMs;
`DCC_GetChannelParentCategory` yields `DCC_INVALID_CHANNEL` when the
channel is not nested in a category.

Cached-field getters for the rest of the channel object (all
`bool`-returning, `false` when the field is not cached):
`DCC_GetChannelBitrate`, `DCC_GetChannelUserLimit`,
`DCC_GetChannelRateLimitPerUser` (slowmode), `DCC_GetChannelFlags`,
`DCC_IsChannelArchived`, `DCC_IsChannelLocked`, `DCC_GetChannelOwnerId`,
`DCC_GetChannelParentId`, plus stage-instance fields
`DCC_GetStageInstanceTopic` / `DCC_GetStageInstancePrivacyLevel` and the
voice-channel cache (`DCC_GetCachedVoiceChannelStatus`,
`DCC_GetCachedVoiceChannelStartTime`, `DCC_GetCachedVoiceChannelId`).

## Sending messages

### Plain text

```pawn
DCC_SendChannelMessage(ch, "Hello, world!");
```

### With a callback

To operate on the resulting message (react to it, store its id for an
edit), pass a callback. Inside it, `DCC_GetCreatedMessage()` returns the
posted message handle:

```pawn
forward OnAnnouncementSent(channel, custom_data);
public  OnAnnouncementSent(channel, custom_data)
{
    new DCC_Message:msg = DCC_GetCreatedMessage();
    new id[DCC_ID_SIZE];
    DCC_GetMessageId(msg, id);
    printf("posted message %s in channel %d (custom=%d)", id, channel, custom_data);
}

DCC_SendChannelMessage(ch, "Hello!", "OnAnnouncementSent", "dd", _:ch, 42);
```

The format string `"dd"` describes the variadic arguments — see
[[Callbacks]] for the specifiers. For the full message surface (edit,
delete, pins, polls, attachments, bulk delete, search) see [[Messages]]
and the typed REST natives in [[Extended API]] (`DCC_SendMessageEx`,
`DCC_SendMessageFull`, …).

### With an embed

```pawn
new DCC_Embed:e = DCC_CreateEmbed("Round started", "Join now!", "", "", 0x57F287);
DCC_SendChannelEmbedMessage(ch, e);
```

See [[Embeds]].

### With buttons or select menus

`DCC_SendChannelMessageEx` accepts an embed handle and an array of action
rows. Pass `DCC_INVALID_EMBED` for no embed. The plugin validates each row
before sending and refuses invalid payloads (the reason is logged) — see
[[Message Components]] for the layout rules.

```pawn
new DCC_ActionRow:rows[2] = { row1, row2 };
DCC_SendChannelMessageEx(ch, "Choose your action:",
    DCC_INVALID_EMBED, rows, 2);
```

## Editing, creating, and deleting channels

Handle-based setters (fire-and-forget; failures are logged):

```pawn
DCC_SetChannelName          (ch, "new-name");           // 2..100 chars
DCC_SetChannelTopic         (ch, "Welcome to the server!");
DCC_SetChannelPosition      (ch, 5);
DCC_SetChannelNsfw          (ch, true);
DCC_SetChannelParentCategory(ch, category_channel);
DCC_DeleteChannel           (ch);
```

Setting a topic only works on text-like channels; a parent category must
be of type `GUILD_CATEGORY`.

Creating a channel is a guild operation:

```pawn
DCC_CreateGuildChannel(guild, "events", GUILD_TEXT, "OnEventChannelCreated");

forward OnEventChannelCreated();
public  OnEventChannelCreated()
{
    new DCC_Channel:ch = DCC_GetCreatedGuildChannel();
    DCC_SendChannelMessage(ch, "This channel was just created!");
}
```

The bot needs *Manage Channels* for create/delete. The typed REST forms
give you the HTTP result and an audit-log reason:
`DCC_CreateGuildChannelEx(guild_id, options_json, audit_reason, callback,
…)`, `DCC_ModifyChannel` / `DCC_ModifyChannelEx`,
`DCC_ModifyGuildChannelPositions`, `DCC_DeleteChannelEx(channel,
audit_reason, callback, …)`, and `DCC_FetchChannel(channel_id, …)` /
`DCC_FetchGuildChannels(guild_id, …)` for reads. Inside a REST callback
that created or fetched a channel, `DCC_GetCreatedChannel()` returns the
cached handle (same slot as `DCC_GetCreatedGuildChannel()`), or
`DCC_INVALID_CHANNEL` when the call did not produce one. Modify natives
follow the [[Extended API]] convention: `""` / `-1` leaves a field
unchanged, `"-"` clears a nullable field.

## Threads, stage instances, forum/media

* **Threads** — `DCC_CreateThreadFromMessage`, `DCC_CreateThread(channel,
  name, type = PUBLIC_THREAD, auto_archive_duration, invitable,
  rate_limit_per_user, audit_reason, callback, …)`, `DCC_CreateForumThread`,
  `DCC_JoinThread`, `DCC_LeaveThread`, `DCC_AddThreadMember`,
  `DCC_RemoveThreadMember`, `DCC_GetThreadMember`, `DCC_ListThreadMembers`,
  archived lists (`DCC_ListPublicArchivedThreads`,
  `DCC_ListPrivateArchivedThreads`, `DCC_ListJoinedPrivateArchivedThreads`),
  `DCC_ListActiveGuildThreads` / `DCC_FetchGuildActiveThreads`, and
  `DCC_ModifyThread`. Creating public/private threads needs the matching
  Discord permissions.
* **Stage instances** — `DCC_CreateStageInstance(channel, topic,
  privacy_level, send_start_notification, guild_scheduled_event_id,
  audit_reason, callback, …)`, `DCC_GetStageInstance`,
  `DCC_ModifyStageInstance`, `DCC_DeleteStageInstance`.
* **Forum/media** — `DCC_ModifyForumChannel`, plus thread creation above;
  forum posts are threads with a starter message.
* **Announcement channels** — `DCC_FollowAnnouncementChannel` mirrors an
  announcement channel into a target channel (crossposting itself is in
  [[Messages]]).
* **Voice channel status** — `DCC_SetVoiceChannelStatus`, with the cached
  getters listed under metadata. Voice *audio* transport is out of scope
  (see [[Home]]); voice state events are in [[Guilds]] / [[Callbacks]].
* **Channel info request** — `DCC_RequestChannelInfo` (gateway op 43)
  answers through `DCC_OnChannelInfo`.

## Permission overwrites and invites

* `DCC_PutChannelPermissionOverwrite` / `DCC_DeleteChannelPermissionOverwrite`
  manage per-role/per-member overwrites; computed-permission reads are
  `DCC_FetchChannelMemberPermissions` / `DCC_FetchChannelRolePermissions`
  (see also the permission helpers in [[Roles]]).
* `DCC_CreateChannelInvite` / `DCC_GetChannelInvites` manage channel
  invites; guild-wide invite listing and invite target-users are in
  [[Guilds]] / [[Extended API]].
* `DCC_TriggerChannelTyping(channel, callback, …)` is the REST form of the
  typing indicator (see [[Bot]]).
* DM and group-DM creation (`DCC_CreateDMChannel`,
  `DCC_CreateGroupDMChannel`, recipient add/remove) is covered in
  [[Bot]] and [[Users]].

## Async REST pattern

Typed REST natives return `bool` immediately (`false` = invalid arguments,
nothing sent, no callback) and report through
`public Callback(status, const body[], <format arguments...>)`, where
`status` is the HTTP status (`0` = never sent / network failure) and
`body` is the raw JSON response truncated to 64 KiB — read fields with the
`DCC_Json*` helpers, and consider `#pragma dynamic` for large bodies. An
empty callback name is fire-and-forget (failures only logged). Full
conventions: [[Extended API]].

```pawn
forward OnChannelFetched(status, const body[], tag);
public  OnChannelFetched(status, const body[], tag)
{
    if (status / 100 != 2)
        return printf("fetch channel failed: HTTP %d (tag %d)", status, tag);
    new name[64];
    DCC_JsonGetString(body, "name", name);
    new DCC_Channel:ch = DCC_GetCreatedChannel();  // cached by the fetch
    printf("channel %s (handle %d)", name, _:ch);
}

DCC_FetchChannel("123456789012345678", "OnChannelFetched", "d", 7);
```

## Channel callbacks

```pawn
forward DCC_OnChannelCreate(DCC_Channel:channel);
forward DCC_OnChannelUpdate(DCC_Channel:channel);
forward DCC_OnChannelDelete(DCC_Channel:channel);
forward DCC_OnChannelPinsUpdate(DCC_Channel:channel, DCC_Guild:guild,
    const channel_id[], const guild_id[], const last_pin_timestamp[]);

forward DCC_OnThreadCreate(DCC_Channel:thread);
forward DCC_OnThreadUpdate(DCC_Channel:thread);
forward DCC_OnThreadDelete(DCC_Channel:thread);
forward DCC_OnThreadListSync(DCC_Guild:guild, thread_count, member_count);
forward DCC_OnThreadMemberUpdate(DCC_Channel:thread, const user_id[], flags);
forward DCC_OnThreadMembersUpdate(DCC_Channel:thread, member_count,
    added_count, removed_count);

forward DCC_OnStageInstanceCreate(DCC_Channel:channel, const topic[], privacy_level);
forward DCC_OnStageInstanceUpdate(DCC_Channel:channel, const topic[], privacy_level);
forward DCC_OnStageInstanceDelete(DCC_Channel:channel, const topic[], privacy_level);
```

`DCC_OnChannelUpdate` fires whenever name, topic, position, NSFW flag, or
parent changes. Exact signatures for all 83 forwards: [[Callbacks]].

## Reference

```pawn
// lookup
native DCC_Channel:DCC_FindChannelByName(const channel_name[]);
native DCC_Channel:DCC_FindChannelById  (const channel_id[]);

// metadata
native DCC_GetChannelId            (DCC_Channel:channel, dest[DCC_ID_SIZE], max_size = sizeof dest);
native DCC_GetChannelType          (DCC_Channel:channel, &DCC_ChannelType:type);
native DCC_GetChannelGuild         (DCC_Channel:channel, &DCC_Guild:guild);
native DCC_GetChannelName          (DCC_Channel:channel, dest[], max_size = sizeof dest);
native DCC_GetChannelTopic         (DCC_Channel:channel, dest[], max_size = sizeof dest);
native DCC_GetChannelPosition      (DCC_Channel:channel, &position);
native DCC_IsChannelNsfw           (DCC_Channel:channel, &bool:is_nsfw);
native DCC_GetChannelParentCategory(DCC_Channel:channel, &DCC_Channel:category);

// messages
native DCC_SendChannelMessage     (DCC_Channel:channel, const message[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native DCC_SendChannelMessageEx   (DCC_Channel:channel, const message[],
    DCC_Embed:embed, DCC_ActionRow:rows[], rows_size,
    const callback[] = "", const format[] = "", {Float, _}:...);
native DCC_SendChannelEmbedMessage(DCC_Channel:channel, DCC_Embed:embed,
    const message[] = "", const callback[] = "", const format[] = "",
    {Float, _}:...);

// edit / delete (handle-based)
native DCC_SetChannelName          (DCC_Channel:channel, const name[]);
native DCC_SetChannelTopic         (DCC_Channel:channel, const topic[]);
native DCC_SetChannelPosition      (DCC_Channel:channel, position);
native DCC_SetChannelNsfw          (DCC_Channel:channel, bool:is_nsfw);
native DCC_SetChannelParentCategory(DCC_Channel:channel, DCC_Channel:parent_category);
native DCC_DeleteChannel           (DCC_Channel:channel);

// typed REST (async, see [[Extended API]])
native bool:DCC_FetchChannel(const channel_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_ModifyChannel(DCC_Channel:channel, const name[] = "",
    const topic[] = "", nsfw = -1, rate_limit_per_user = -1,
    const parent_id[] = "", position = -1, bitrate = -1,
    user_limit = -1, flags = -1, const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteChannelEx(DCC_Channel:channel,
    const audit_reason[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_CreateThread(DCC_Channel:channel, const name[],
    DCC_ChannelType:type = PUBLIC_THREAD,
    auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY, invitable = -1,
    rate_limit_per_user = -1, const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native DCC_Channel:DCC_GetCreatedChannel();
```

The `.inc` shipped with your build is authoritative; [[API Reference]]
mirrors it grouped by topic.
