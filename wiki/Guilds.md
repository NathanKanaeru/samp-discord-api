# Guilds

A *guild* is what end-users call a "server". Every cached guild gives you
access to its channels, roles, and members; most bot administration lives
here — nicknames, roles, kick/ban/timeout, voice moves, channel creation.
Typed REST natives by snowflake id cover the rest of the guild surface:
bans and prune, widget/welcome screen/onboarding, templates, integrations,
audit log, invites, member verification, and message search. Channels are
detailed in [[Channels]], roles in [[Roles]], users in [[Users]]. Full
signatures: [[API Reference]]; events: [[Callbacks]].

* [Lookup](#lookup)
* [Metadata](#metadata)
* [Iterating channels, roles, and members](#iterating-channels-roles-and-members)
* [Members](#members)
* [Creating channels and roles](#creating-channels-and-roles)
* [Moderation](#moderation)
* [Typed REST guild natives](#typed-rest-guild-natives)
* [Async REST pattern](#async-rest-pattern)
* [Callbacks](#callbacks)
* [Reference](#reference)

## Lookup

```pawn
new DCC_Guild:by_name = DCC_FindGuildByName("MyServer");
new DCC_Guild:by_id   = DCC_FindGuildById  ("987654321098765432");

new DCC_Guild:all[16];
new total = DCC_GetAllGuilds(all);
```

Both finders return `DCC_INVALID_GUILD` on no match — check before use.
`DCC_GetAllGuilds` fills your array with every guild the bot is in and
returns the count written; size the buffer for your bot's expected reach.
For a REST read (including approximate member/presence counts) use
`DCC_FetchGuild(guild_id, with_counts, callback, …)` or
`DCC_ListCurrentUserGuilds` (see [[Users]]); `DCC_LeaveGuild(guild_id, …)`
leaves a guild.

## Metadata

```pawn
new id[DCC_ID_SIZE], name[64], owner[DCC_ID_SIZE];
DCC_GetGuildId     (guild, id);
DCC_GetGuildName   (guild, name);
DCC_GetGuildOwnerId(guild, owner);

DCC_SetGuildName(guild, "New Server Name");   // requires Manage Server
```

Cached-field getters (`bool`-returning, `false` when not cached) cover the
rest of the guild object: `DCC_GetGuildDescription`, `DCC_GetGuildIcon`,
`DCC_GetGuildBanner`, `DCC_GetGuildSplash`, `DCC_GetGuildDiscoverySplash`,
`DCC_GetGuildPreferredLocale`, `DCC_GetGuildVerificationLevel`,
`DCC_GetGuildMfaLevel`, `DCC_GetGuildPremiumTier`,
`DCC_GetGuildCachedMemberCount`, `DCC_GetGuildApproximateMemberCount`,
`DCC_GetGuildApproximatePresenceCount`, `DCC_GetGuildNsfwLevel`,
`DCC_GetGuildExplicitContentFilter`,
`DCC_GetGuildDefaultMessageNotifications`, `DCC_GetGuildAfkTimeout`,
`DCC_GetGuildSystemChannelFlags`, `DCC_IsGuildPremiumProgressBarEnabled`,
the system/rules/public-updates/AFK/widget channel id getters
(`DCC_GetGuildSystemChannelId`, `DCC_GetGuildRulesChannelId`,
`DCC_GetGuildPublicUpdatesChannelId`, `DCC_GetGuildAfkChannelId`,
`DCC_GetGuildWidgetChannelId`), the vanity URL
(`DCC_GetGuildVanityUrlCode`), and feature flags
(`DCC_GetGuildFeatureCount` / `DCC_GetGuildFeature` / `DCC_GetGuildFeatures`
/ `DCC_HasGuildFeature`). CDN builders `DCC_GetGuildIconCdnUrl`,
`DCC_GetGuildSplashCdnUrl`, `DCC_GetGuildDiscoverySplashCdnUrl`, and
`DCC_GetGuildBannerCdnUrl` (plus `DCC_GetCachedGuild*Url` shortcuts) build
asset URLs locally — see [[Extended API]].

Full guild edits go through `DCC_ModifyGuild(guild_id, options_json,
audit_reason, callback, …)`; there are also `DCC_CreateGuild`,
`DCC_DeleteGuild`, and `DCC_FetchGuildPreview`.

## Iterating channels, roles, and members

```pawn
new channel_count;
DCC_GetGuildChannelCount(guild, channel_count);
for (new i = 0; i < channel_count; i++)
{
    new DCC_Channel:ch;
    DCC_GetGuildChannel(guild, i, ch);
    new name[64];
    DCC_GetChannelName(ch, name);
    printf("channel #%d: %s", i, name);
}

new role_count;
DCC_GetGuildRoleCount(guild, role_count);
for (new i = 0; i < role_count; i++)
{
    new DCC_Role:r;
    DCC_GetGuildRole(guild, i, r);
}

new member_count;
DCC_GetGuildMemberCount(guild, member_count);
for (new i = 0; i < member_count; i++)
{
    new DCC_User:u;
    DCC_GetGuildMember(guild, i, u);
    new uname[DCC_USERNAME_SIZE];
    DCC_GetUserName(u, uname);
    printf("member #%d: %s", i, uname);
}
```

> The member cache is only as complete as your intents allow. Without the
> **Server Members Intent** the bot sees a partial member list. To pull
> members on demand, `DCC_RequestGuildMembers(guild_id, query, limit,
> presences, nonce, user_ids_csv)` asks the gateway for a chunk; the answer
> arrives as `DCC_OnGuildMembersChunk` / `DCC_OnGuildMembersChunkEx` and
> fills the cache before the forward runs (see [[Callbacks]]). REST reads
> that bypass the cache: `DCC_ListGuildMembers`, `DCC_SearchGuildMembers`,
> `DCC_FetchGuildMember`.

## Members

### Nickname

```pawn
new nick[DCC_NICKNAME_SIZE];
DCC_GetGuildMemberNickname(guild, user, nick);

DCC_SetGuildMemberNickname(guild, user, "BobTheBuilder");
DCC_SetGuildMemberNickname(guild, user, "");           // reset
```

Cached member fields: `DCC_GetGuildMemberAvatar`,
`DCC_GetGuildMemberBanner`, `DCC_GetGuildMemberFlags`,
`DCC_GetGuildMemberJoinedAt`, `DCC_GetGuildMemberPremiumSince`,
`DCC_GetGuildMemberCommunicationDisabledUntil`, `DCC_IsGuildMemberMuted`,
`DCC_IsGuildMemberDeafened`, `DCC_IsGuildMemberPending`, and the member
CDN builders `DCC_GetMemberAvatarCdnUrl` / `DCC_GetMemberBannerCdnUrl`.

### Roles on a member

```pawn
new count;
DCC_GetGuildMemberRoleCount(guild, user, count);
for (new i = 0; i < count; i++)
{
    new DCC_Role:r;
    DCC_GetGuildMemberRole(guild, user, i, r);
}

new bool:has_admin;
DCC_HasGuildMemberRole(guild, user, admin_role, has_admin);

DCC_AddGuildMemberRole   (guild, user, vip_role);
DCC_RemoveGuildMemberRole(guild, user, vip_role);
```

By-id REST twins: `DCC_AddGuildMemberRoleById` /
`DCC_RemoveGuildMemberRoleById`. Role details: [[Roles]].

### Voice channel and voice state

```pawn
new DCC_Channel:vc;
DCC_GetGuildMemberVoiceChannel(guild, user, vc);
if (vc != DCC_INVALID_CHANNEL)
    DCC_SetGuildMemberVoiceChannel(guild, user, target_voice_channel);
```

`DCC_INVALID_CHANNEL` means the user is not in a voice channel. Full voice
state (mute/deaf/stream/video/suppress, request-to-speak) arrives in
`DCC_OnVoiceStateUpdate`; REST reads/writes are `DCC_GetGuildVoiceState` /
`DCC_ModifyGuildVoiceState`. Voice *audio* transport is out of scope (see
[[Home]]); the voice-server token is only exposed to Pawn with
`discord_expose_voice_token 1` (see [[Getting Started]]).

### Presence

```pawn
new DCC_UserPresenceStatus:status;
DCC_GetGuildMemberStatus(guild, user, status);
// INVALID, ONLINE, IDLE, DO_NOT_DISTURB, OFFLINE
```

Requires the **Presence Intent**. The richer form is
`DCC_GetMemberPresenceStatus(guild_id, member_id, dest, …)` /
`DCC_GetMemberPresenceJson(…)` plus the `DCC_OnPresenceUpdate` forward
(status string, activities JSON, client-status JSON) — see [[Users]] and
[[Callbacks]].

### Typed member natives

`DCC_FetchGuildMember`, `DCC_ListGuildMembers(guild_id, limit, after_id,
…)`, `DCC_SearchGuildMembers`, `DCC_AddGuildMember` (OAuth2 access token
supplied by your gamemode), `DCC_ModifyGuildMember(guild_id, user_id,
options_json, audit_reason, …)`, `DCC_ModifyCurrentGuildMember` (the bot
itself — the supported replacement for the deprecated nick endpoint, see
[[Bot]]), `DCC_TimeoutGuildMember(guild_id, user_id, until, …)`, and
`DCC_KickGuildMember`. Computed permissions:
`DCC_FetchGuildMemberPermissions` / `DCC_FetchGuildRolePermissions`.

## Creating channels and roles

```pawn
DCC_CreateGuildChannel(guild, "events", GUILD_TEXT, "OnEventChannelCreated");

forward OnEventChannelCreated();
public  OnEventChannelCreated()
{
    new DCC_Channel:ch = DCC_GetCreatedGuildChannel();
    DCC_SendChannelMessage(ch, "Channel ready!");
}

DCC_CreateGuildRole(guild, "Beta Tester", "OnBetaRoleCreated");

forward OnBetaRoleCreated();
public  OnBetaRoleCreated()
{
    new DCC_Role:r = DCC_GetCreatedGuildRole();
    DCC_SetGuildRoleColor      (g_Guild, r, 0x00FF00);
    DCC_SetGuildRoleHoist      (g_Guild, r, true);
    DCC_SetGuildRoleMentionable(g_Guild, r, false);
}
```

Channel types and the channel API: [[Channels]]. Role editing
(`DCC_SetGuildRoleName/Color/Position/Permissions/Hoist/Mentionable`,
`DCC_DeleteGuildRole`, and the typed REST forms): [[Roles]].

## Moderation

```pawn
DCC_RemoveGuildMember     (guild, user);                 // kick
DCC_CreateGuildMemberBan  (guild, user, "spamming");     // ban with reason
DCC_RemoveGuildMemberBan  (guild, user);                 // unban
```

The bot needs *Kick Members* / *Ban Members*, and role hierarchy still
applies (the bot cannot moderate members above its highest role). Typed
REST forms add audit reasons and results: `DCC_KickGuildMember`,
`DCC_CreateGuildBan`, `DCC_RemoveGuildBan`, `DCC_FetchGuildBans`,
`DCC_FetchGuildBan`, `DCC_BulkBanGuildMembers(guild_id, user_ids_json,
delete_message_seconds, …)`, `DCC_IsGuildUserBanned`, prune
(`DCC_FetchGuildPruneCount` / `DCC_BeginGuildPrune`), and timeout
(`DCC_TimeoutGuildMember`). Ban events fire as `DCC_OnGuildBanAdd` /
`DCC_OnGuildBanRemove` with guild/user ids.

## Typed REST guild natives

Beyond the member/role natives above, by area (all async, conventions in
[[Extended API]]):

* **Guild core** — `DCC_CreateGuild`, `DCC_FetchGuild`, `DCC_ModifyGuild`,
  `DCC_DeleteGuild`, `DCC_FetchGuildPreview`, `DCC_FetchGuildChannels`,
  `DCC_FetchGuildActiveThreads`, `DCC_ModifyGuildMfaLevel`,
  `DCC_ModifyGuildIncidentActions`, `DCC_LeaveGuild`.
* **Widget / welcome / onboarding / vanity** — `DCC_FetchGuildWidget`,
  `DCC_ModifyGuildWidget`, `DCC_FetchGuildWidgetJson`,
  `DCC_GetGuildWidgetJsonUrl`, `DCC_GetGuildWidgetPngUrl`,
  `DCC_FetchGuildWelcomeScreen`, `DCC_ModifyGuildWelcomeScreen`,
  `DCC_FetchGuildOnboarding`, `DCC_ModifyGuildOnboarding`,
  `DCC_FetchGuildVanityUrl`.
* **Templates** — `DCC_CreateGuildTemplate`, `DCC_FetchGuildTemplates`,
  `DCC_FetchGuildTemplate`, `DCC_ModifyGuildTemplate`,
  `DCC_SyncGuildTemplate`, `DCC_DeleteGuildTemplate`,
  `DCC_CreateGuildFromTemplate`.
* **Integrations / audit log / invites / voice regions** —
  `DCC_FetchGuildIntegrations`, `DCC_DeleteGuildIntegration`,
  `DCC_FetchGuildAuditLog(guild_id, user_id, action_type, before, limit,
  …)`, `DCC_FetchGuildInvites`, `DCC_FetchGuildVoiceRegions`,
  `DCC_FetchVoiceRegions`. Invite fetch/delete and target-users live in
  the webhook/invite domain ([[Extended API]]).
* **Search / verification** — `DCC_SearchGuildMessages` /
  `DCC_SearchGuildMessagesEx`, `DCC_FetchGuildMemberVerification`,
  `DCC_ModifyGuildMemberVerification`.
* **Emoji/sticker/soundboard, AutoMod, scheduled events** — guild-scoped
  natives for these live in their own domains: [[Emojis and Reactions]]
  and [[Extended API]].

## Async REST pattern

Typed REST natives return `bool` immediately (`false` = invalid arguments,
nothing sent, no callback) and report through
`public Callback(status, const body[], <format arguments...>)` — HTTP
status (`0` = never sent / network failure) plus the raw JSON body
(truncated to 64 KiB; read it with `DCC_Json*`, consider
`#pragma dynamic`). An empty callback name is fire-and-forget.

```pawn
forward OnMembersListed(status, const body[]);
public  OnMembersListed(status, const body[])
{
    if (status / 100 != 2)
        return printf("list members failed: HTTP %d", status);
    printf("members in page: %d", DCC_JsonArraySize(body));
}

DCC_ListGuildMembers(guild_id, 100, "", "OnMembersListed");
```

## Callbacks

```pawn
forward DCC_OnGuildCreate(DCC_Guild:guild);
forward DCC_OnGuildUpdate(DCC_Guild:guild);
forward DCC_OnGuildDelete(DCC_Guild:guild);

forward DCC_OnGuildMemberAdd        (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberUpdate     (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberRemove     (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberVoiceUpdate(DCC_Guild:guild, DCC_User:user,
                                     DCC_Channel:channel);

forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);

forward DCC_OnGuildBanAdd   (const guild_id[], const user_id[],
                             const username[]);
forward DCC_OnGuildBanRemove(const guild_id[], const user_id[],
                             const username[]);
```

`DCC_OnGuildMemberVoiceUpdate` reports `channel = DCC_INVALID_CHANNEL`
when the user disconnects from voice entirely. Also in this domain:
`DCC_OnGuildIntegrationsUpdate`, `DCC_OnIntegrationCreate/Update/Delete`,
`DCC_OnInviteCreate`, `DCC_OnInviteDelete`,
`DCC_OnGuildAuditLogEntryCreate`, `DCC_OnGuildEmojisUpdate`,
`DCC_OnGuildStickersUpdate`, `DCC_OnWebhooksUpdate`,
`DCC_OnVoiceStateUpdate`, `DCC_OnPresenceUpdate`,
`DCC_OnGuildMembersChunk` / `DCC_OnGuildMembersChunkEx`, and the voice
server/channel-status forwards. Exact signatures for all 83 forwards:
[[Callbacks]].

## Reference

```pawn
// lookup
native DCC_Guild:DCC_FindGuildByName(const guild_name[]);
native DCC_Guild:DCC_FindGuildById  (const guild_id[]);
native DCC_GetAllGuilds(DCC_Guild:dest[], max_size = sizeof dest);

// metadata
native DCC_GetGuildId     (DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
native DCC_GetGuildName   (DCC_Guild:guild, dest[],            max_size = sizeof dest);
native DCC_GetGuildOwnerId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
native DCC_SetGuildName   (DCC_Guild:guild, const name[]);

// channels
native DCC_GetGuildChannel      (DCC_Guild:guild, offset, &DCC_Channel:channel);
native DCC_GetGuildChannelCount (DCC_Guild:guild, &count);
native DCC_CreateGuildChannel   (DCC_Guild:guild, const name[],
    DCC_ChannelType:type, const callback[] = "", const format[] = "",
    {Float, _}:...);
native DCC_Channel:DCC_GetCreatedGuildChannel();

// roles (details in [[Roles]])
native DCC_GetGuildRole         (DCC_Guild:guild, offset, &DCC_Role:role);
native DCC_GetGuildRoleCount    (DCC_Guild:guild, &count);
native DCC_CreateGuildRole      (DCC_Guild:guild, const name[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native DCC_Role:DCC_GetCreatedGuildRole();
native DCC_DeleteGuildRole      (DCC_Guild:guild, DCC_Role:role);
native DCC_SetGuildRoleName     (DCC_Guild:guild, DCC_Role:role, const name[]);
native DCC_SetGuildRolePosition (DCC_Guild:guild, DCC_Role:role, position);
native DCC_SetGuildRolePermissions(DCC_Guild:guild, DCC_Role:role,
    perm_high, perm_low);
native DCC_SetGuildRoleColor    (DCC_Guild:guild, DCC_Role:role, color);
native DCC_SetGuildRoleHoist    (DCC_Guild:guild, DCC_Role:role, bool:hoist);
native DCC_SetGuildRoleMentionable(DCC_Guild:guild, DCC_Role:role,
    bool:mentionable);

// members
native DCC_GetGuildMember           (DCC_Guild:guild, offset, &DCC_User:user);
native DCC_GetGuildMemberCount      (DCC_Guild:guild, &count);
native DCC_GetGuildMemberNickname   (DCC_Guild:guild, DCC_User:user,
    dest[DCC_NICKNAME_SIZE], max_size = sizeof dest);
native DCC_GetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user,
    &DCC_Channel:channel);
native DCC_GetGuildMemberRole       (DCC_Guild:guild, DCC_User:user, offset,
    &DCC_Role:role);
native DCC_GetGuildMemberRoleCount  (DCC_Guild:guild, DCC_User:user, &count);
native DCC_HasGuildMemberRole       (DCC_Guild:guild, DCC_User:user,
    DCC_Role:role, &bool:has_role);
native DCC_GetGuildMemberStatus     (DCC_Guild:guild, DCC_User:user,
    &DCC_UserPresenceStatus:status);
native DCC_SetGuildMemberNickname   (DCC_Guild:guild, DCC_User:user,
    const nickname[]);
native DCC_SetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user,
    DCC_Channel:channel);
native DCC_AddGuildMemberRole       (DCC_Guild:guild, DCC_User:user,
    DCC_Role:role);
native DCC_RemoveGuildMemberRole    (DCC_Guild:guild, DCC_User:user,
    DCC_Role:role);
native DCC_RemoveGuildMember        (DCC_Guild:guild, DCC_User:user);
native DCC_CreateGuildMemberBan     (DCC_Guild:guild, DCC_User:user,
    const reason[] = "");
native DCC_RemoveGuildMemberBan     (DCC_Guild:guild, DCC_User:user);

// typed REST (async, see [[Extended API]])
native bool:DCC_FetchGuild(const guild_id[], bool:with_counts = false,
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_ModifyGuild(const guild_id[], const options_json[],
    const audit_reason[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_ListGuildMembers(const guild_id[], limit = 100,
    const after_id[] = "", const callback[] = "", const format[] = "",
    {Float, _}:...);
native bool:DCC_ModifyGuildMember(const guild_id[], const user_id[],
    const options_json[], const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_TimeoutGuildMember(const guild_id[], const user_id[],
    const until[], const audit_reason[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_BulkBanGuildMembers(const guild_id[],
    const user_ids_json[], delete_message_seconds = 0,
    const audit_reason[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_RequestGuildMembers(const guild_id[],
    const query[] = "", limit = 0, bool:presences = false,
    const nonce[] = "", const user_ids_csv[] = "");
```

The `.inc` shipped with your build is authoritative; [[API Reference]]
mirrors it grouped by topic.
