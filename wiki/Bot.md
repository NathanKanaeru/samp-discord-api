# Bot

Natives that act on the bot user itself and on its application: presence
and activity, typing indicator, per-guild nickname, opening DM channels,
plus the typed REST application/gateway natives. For the bot as a guild
member (roles, voice, timeout) see [[Guilds]]; for reading other users see
[[Users]]. Full signatures for everything on this page are in
[[API Reference]]; gateway events are in [[Callbacks]].

* [Presence and activity](#presence-and-activity)
* [Typing indicator](#typing-indicator)
* [Bot nickname per guild](#bot-nickname-per-guild)
* [Opening a private DM channel](#opening-a-private-dm-channel)
* [Application and gateway natives](#application-and-gateway-natives)
* [Lifecycle forwards](#lifecycle-forwards)
* [Misc — Markdown escaping](#misc--markdown-escaping)
* [Reference](#reference)

## Presence and activity

```pawn
enum DCC_BotPresenceStatus
{
    INVALID = 0,
    ONLINE,
    IDLE,
    DO_NOT_DISTURB,
    INVISIBLE,
    OFFLINE
};
```

```pawn
DCC_SetBotPresenceStatus(ONLINE);
DCC_SetBotPresenceStatus(DO_NOT_DISTURB);

new DCC_BotPresenceStatus:status = DCC_GetBotPresenceStatus();

DCC_SetBotActivity("with players on Los Santos");  // shows as "Playing ..."
DCC_ClearBotActivity();                            // stock helper
```

`DCC_SetBotActivity` is the simple form and always shows the "Playing"
prefix. For a typed activity use `DCC_SetBotActivityEx` with a
`DCC_ACTIVITY_*` type (`PLAYING` 0, `STREAMING` 1, `LISTENING` 2,
`WATCHING` 3, `CUSTOM` 4, `COMPETING` 5):

```pawn
// Watching the server, with a state line; status -1 keeps current presence
DCC_SetBotActivityEx(DCC_ACTIVITY_WATCHING, "Los Santos",
                     "42 players online");
// Streaming needs a URL:
DCC_SetBotActivityEx(DCC_ACTIVITY_STREAMING, "the finals", "",
                     "https://twitch.tv/example");
```

`DCC_SetBotActivityFull` adds rich-presence fields on top of the same
shape: `details`, emoji, start/end timestamps, large/small image assets,
party id/size, join/spectate/match secrets, up to two buttons,
`DCC_ACTIVITY_FLAG_*` flags, and an application id. If you need a presence
payload none of these express, `DCC_SetBotPresenceJson(presence_json)`
sends a raw presence object. Presence/activity set this way is replayed
after READY/RESUMED, so it survives gateway reconnects.

## Typing indicator

Show the "*Bot is typing…*" indicator for ~10 seconds in a channel:

```pawn
DCC_TriggerBotTypingIndicator(ch);
```

Useful when the bot is about to post a long answer that takes more than a
few hundred milliseconds to compute. The typed REST twin
`DCC_TriggerChannelTyping(channel, callback, format, …)` does the same
request with the async `(status, body[], …)` callback described in
[[Extended API]]; see also [[Channels]].

## Bot nickname per guild

```pawn
DCC_SetBotNickname(guild, "GameMaster");
DCC_ClearBotNickname(guild);   // stock — equivalent to passing ""
```

Requires *Change Nickname* on the guild. Note: this native still calls
Discord's deprecated `PATCH /guilds/{id}/members/@me/nick` endpoint. The
supported replacement is `DCC_ModifyCurrentGuildMember(guild_id,
options_json, audit_reason, callback, format, …)` with a `{"nick": "…"}`
options object — prefer it in new code (see [[Guilds]]).

## Opening a private DM channel

Handle-based form — the callback takes no `status`/`body` arguments;
inside it, `DCC_GetCreatedPrivateChannel()` returns the new channel:

```pawn
new DCC_Channel:g_DM;

forward OnDmChannelReady();
public  OnDmChannelReady()
{
    g_DM = DCC_GetCreatedPrivateChannel();
    if (g_DM != DCC_INVALID_CHANNEL)
        DCC_SendChannelMessage(g_DM, "Hi, this is your verification code: 4815");
}

DCC_CreatePrivateChannel(target_user, "OnDmChannelReady");
```

After that, treat it like any other channel — send messages, embeds, even
buttons in a DM. A user who has DMs from server members disabled will make
the later send fail with a Discord `403` (logged, see [[Troubleshooting]]).

Typed REST form, addressed by snowflake id, with the standard async
callback. The created channel is cached before the callback runs; read its
id from the JSON body:

```pawn
forward OnDmCreated(status, const body[]);
public  OnDmCreated(status, const body[])
{
    if (status / 100 != 2)
        return printf("DM create failed: HTTP %d", status);
    new channel_id[DCC_ID_SIZE];
    DCC_JsonGetString(body, "id", channel_id);
    new DCC_Channel:dm = DCC_FindChannelById(channel_id);
    if (dm != DCC_INVALID_CHANNEL)
        DCC_SendChannelMessage(dm, "Hello!");
}

DCC_CreateDMChannel(user_id, "OnDmCreated");
```

Group DMs are `DCC_CreateGroupDMChannel(access_tokens_json, nicks_json, …)`
plus `DCC_AddGroupDMRecipient` / `DCC_RemoveGroupDMRecipient`; the
recipient tokens are user OAuth2 tokens with the `gdm.join` scope supplied
by your gamemode. See [[Users]].

## Application and gateway natives

Typed REST natives for the bot's own application object. They follow the
[[Extended API]] conventions: snowflake/string arguments, `bool` return
(`false` = invalid arguments, nothing sent, no callback), and a
`public Callback(status, const body[], <format arguments...>)` callback
where `status` is the HTTP status (`0` = never sent / network failure) and
`body` is the raw JSON response (truncated to 64 KiB, read it with the
`DCC_Json*` helpers).

```pawn
forward OnAppFetched(status, const body[]);
public  OnAppFetched(status, const body[])
{
    if (status / 100 != 2)
        return printf("fetch application failed: HTTP %d", status);
    new name[128];
    DCC_JsonGetString(body, "name", name);
    printf("application name: %s", name);
}

DCC_FetchCurrentApplication("OnAppFetched");
DCC_FetchGatewayBot("OnGatewayBot");   // url + recommended shard count
```

Coverage in this area:

* **Current application** — `DCC_FetchCurrentApplication`,
  `DCC_ModifyCurrentApplication` (description, icon/cover image,
  interactions endpoint URL, role-connections verification URL, custom
  install URL, tags, install params, integration types config, flags),
  `DCC_ModifyCurrentApplicationEventWebhooks` (event-webhooks
  url/status/types), `DCC_FetchOAuth2CurrentApplication`, and the cached
  `DCC_GetBotApplicationFlags(&flags)`.
* **Application identities** — `DCC_FetchApplicationIdentitiesByExternalId`,
  `DCC_FetchApplicationIdentityProfile`,
  `DCC_UpdateApplicationIdentityProfile`, `DCC_FetchUserApplicationIdentities`,
  `DCC_DeleteApplicationIdentity`. Bot-token natives, but the user must
  have authorized the `application_identities.write` scope.
* **Role-connection metadata schema** —
  `DCC_FetchApplicationRoleConnectionMetadata` /
  `DCC_UpdateApplicationRoleConnectionMetadata` (the schema is bot-token;
  writing a user's linked-role values is a user-token operation, see
  [[Users]]).
* **Monetization** — `DCC_FetchApplicationSkus`,
  `DCC_FetchApplicationEntitlements`, `DCC_FetchApplicationEntitlement`,
  `DCC_CreateTestEntitlement`, `DCC_DeleteTestEntitlement`,
  `DCC_ConsumeEntitlement`, `DCC_FetchSkuSubscriptions`,
  `DCC_FetchSkuSubscription`, plus the entitlement/subscription forwards
  in [[Callbacks]]. These need real SKU/entitlement state to exercise.
* **Lobbies / activity instances** — `DCC_CreateLobby`,
  `DCC_CreateOrJoinLobby`, `DCC_FetchLobby`, `DCC_ModifyLobby`,
  `DCC_DeleteLobby`, `DCC_LinkLobbyChannel`, `DCC_AddLobbyMember`,
  `DCC_RemoveLobbyMember`, `DCC_LeaveLobby`, `DCC_CreateLobbyInvite`,
  `DCC_BulkUpdateLobbyMembers`, `DCC_FetchLobbyMessages`,
  `DCC_SendLobbyMessage`, `DCC_SetLobbyMessageModerationMetadata`,
  `DCC_FetchApplicationActivityInstance`. The `*Ex` twins
  (`DCC_CreateOrJoinLobbyEx`, `DCC_LinkLobbyChannelEx`, `DCC_LeaveLobbyEx`,
  `DCC_CreateLobbyInviteEx`, `DCC_FetchLobbyMessagesEx`,
  `DCC_SendLobbyMessageEx`) take an explicit user OAuth2 `bearer_token`;
  the plugin uses it for that one request only and never stores it.
* **Application emoji** — `DCC_FetchApplicationEmojis`,
  `DCC_CreateApplicationEmoji`, `DCC_FetchApplicationEmoji`,
  `DCC_ModifyApplicationEmoji`, `DCC_DeleteApplicationEmoji`,
  `DCC_GetCachedApplicationEmojiCount` (see [[Emojis and Reactions]]).
* **Gateway** — `DCC_FetchGateway` / `DCC_FetchGatewayBot` (REST), and
  `DCC_GetShardInfo(&shard_id, &shard_count)` for the shard this process
  identified as (see `discord_shard_id` / `discord_shard_count` in
  [[Getting Started]]).
* **Current user** — `DCC_FetchCurrentUser`, `DCC_ModifyCurrentUser`,
  `DCC_ListCurrentUserGuilds`, `DCC_ListCurrentUserConnections`,
  `DCC_LeaveGuild` live with the user domain: [[Users]].

## Lifecycle forwards

```pawn
forward DCC_OnReady(const session_id[], const resume_gateway_url[],
                    const application_id[]);
forward DCC_OnResumed();
forward DCC_OnRateLimited(opcode, Float:retry_after, const guild_id[]);
```

`DCC_OnReady` fires on a fresh gateway identify, `DCC_OnResumed` after a
successful resume (no state lost), and `DCC_OnRateLimited` when Discord
rate-limits the bot. The full list of 83 forwards is in [[Callbacks]].

## Misc — Markdown escaping

When the bot echoes user-typed content back, you usually want to neutralise
Discord markdown so `_underscores_` or `**bold**` do not get rendered:

```pawn
new safe[256];
DCC_EscapeMarkdown(user_text, safe);
```

## Reference

```pawn
// presence and activity
native DCC_BotPresenceStatus:DCC_GetBotPresenceStatus();
native DCC_SetBotPresenceStatus(DCC_BotPresenceStatus:status);
native DCC_SetBotActivity(const name[]);
stock  DCC_ClearBotActivity();
native bool:DCC_SetBotActivityEx(type, const name[],
    const state_text[] = "", const url[] = "", const emoji_name[] = "",
    const emoji_id[] = "", start_ts = 0, end_ts = 0, status = -1);
native bool:DCC_SetBotActivityFull(type, const name[], /* …rich presence… */
    status = -1);   // full signature in [[API Reference]]
native bool:DCC_SetBotPresenceJson(const presence_json[]);

// typing indicator
native DCC_TriggerBotTypingIndicator(DCC_Channel:channel);
native bool:DCC_TriggerChannelTyping(DCC_Channel:channel,
    const callback[] = "", const format[] = "", {Float, _}:...);

// nickname per guild
native DCC_SetBotNickname(DCC_Guild:guild, const nickname[]);
stock  DCC_ClearBotNickname(DCC_Guild:guild);
native bool:DCC_ModifyCurrentGuildMember(const guild_id[],
    const options_json[], const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);

// DM channel
native DCC_CreatePrivateChannel(DCC_User:user, const callback[],
    const format[] = "", {Float, _}:...);
native DCC_Channel:DCC_GetCreatedPrivateChannel();
native bool:DCC_CreateDMChannel(const user_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);

// application / gateway (async REST, see [[Extended API]])
native bool:DCC_FetchCurrentApplication(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_FetchOAuth2CurrentApplication(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_FetchGateway(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_FetchGatewayBot(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_GetBotApplicationFlags(&flags);
native bool:DCC_GetShardInfo(&shard_id, &shard_count);

// misc
native DCC_EscapeMarkdown(const src[], dest[], max_size = sizeof dest);
```

The `.inc` file shipped with your build is authoritative for signatures;
[[API Reference]] mirrors it grouped by topic.
