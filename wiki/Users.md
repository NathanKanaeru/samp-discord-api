# Users

`DCC_User:` is the handle to a Discord user. The plugin caches every user
it sees in guilds the bot is part of, plus DMs and interaction targets, so
you receive `DCC_User:` handles from callbacks and lookup natives. Typed
REST natives by snowflake id cover fetching uncached users, the bot's own
user object, connections, DMs/group DMs, and linked-role (role-connection)
data. Per-guild member data lives in [[Guilds]]; the bot user itself in
[[Bot]]. Full signatures: [[API Reference]]; events: [[Callbacks]].

* [Lookup](#lookup)
* [Reading user data](#reading-user-data)
* [Per-guild user data](#per-guild-user-data)
* [Presence](#presence)
* [Typed REST user natives](#typed-rest-user-natives)
* [DMs and group DMs](#dms-and-group-dms)
* [Async REST pattern](#async-rest-pattern)
* [User events](#user-events)
* [Reference](#reference)

## Lookup

```pawn
new DCC_User:by_id   = DCC_FindUserById  ("123456789012345678");
new DCC_User:by_name = DCC_FindUserByName("Nathan", "0001");
```

* `DCC_FindUserById` is canonical — snowflake ids are stable.
* `DCC_FindUserByName` matches `username#discriminator`. Discord migrated
  most accounts to unique usernames, so the discriminator is usually `"0"`.
  Pass `""` to ignore the discriminator and match the first user with that
  username.

Both return `DCC_INVALID_USER` (`DCC_User:0`) on no match — check before
use. Lookup only sees the cache; to reach a user the bot has never seen,
fetch them by id with `DCC_FetchUser` (below).

## Reading user data

```pawn
new id[DCC_ID_SIZE], name[DCC_USERNAME_SIZE], discriminator[8];
new bool:is_bot, bool:is_verified;

DCC_GetUserId           (user, id);
DCC_GetUserName         (user, name);
DCC_GetUserDiscriminator(user, discriminator);
DCC_IsUserBot           (user, is_bot);
DCC_IsUserVerified      (user, is_verified);
```

Always check `is_bot` first when reacting to messages — otherwise your bot
replies to itself and to other bots in a loop.

Cached-field getters (`bool`-returning, `false` when the field is not
cached): `DCC_GetUserGlobalName` (display name), `DCC_GetUserAvatar` /
`DCC_GetUserBanner` (hashes), `DCC_GetUserAccentColor`,
`DCC_GetUserBannerColor`, `DCC_GetUserFlags` / `DCC_GetUserPublicFlags`
(64-bit flags as low/high cells), and `DCC_GetUserPremiumType`. CDN
builders turn ids + hashes into URLs locally: `DCC_GetUserAvatarCdnUrl`,
`DCC_GetUserBannerCdnUrl`, `DCC_GetDefaultAvatarCdnUrl`, plus the
cached shortcuts `DCC_GetCachedUserAvatarUrl` /
`DCC_GetCachedUserBannerUrl` (see [[Extended API]] for format/size rules;
signed attachment URLs cannot be minted locally).

## Per-guild user data

Anything that depends on the guild — nickname, roles, voice channel,
status, join date, timeout — is exposed via the member API in [[Guilds]]:

* `DCC_GetGuildMemberNickname(guild, user, dest)`
* `DCC_GetGuildMemberRole` / `DCC_GetGuildMemberRoleCount` /
  `DCC_HasGuildMemberRole`
* `DCC_GetGuildMemberVoiceChannel`
* `DCC_GetGuildMemberStatus` (requires the **Presence Intent**)
* Typed REST: `DCC_FetchGuildMember`, `DCC_ListGuildMembers`,
  `DCC_SearchGuildMembers`, `DCC_ModifyGuildMember`,
  `DCC_TimeoutGuildMember`, `DCC_KickGuildMember`

## Presence

With the **Presence Intent** enabled, member presence is cached and kept
fresh by gateway updates:

```pawn
new status[16];
if (DCC_GetMemberPresenceStatus(guild_id, user_id, status))
    printf("presence: %s", status);   // online / idle / dnd / offline
```

`DCC_GetMemberPresenceJson` returns the fuller presence object (activities,
client status) as JSON. Live changes fire `DCC_OnPresenceUpdate(guild,
user, guild_id, user_id, status, activities_json, client_status_json)`.
Asking for presences in a member chunk is
`DCC_RequestGuildMembers(guild_id, query, limit, true, nonce, user_ids_csv)`
— presences are stored before `DCC_OnGuildMembersChunkEx` runs, so the
getters already answer inside that forward. See [[Guilds]] and
[[Callbacks]].

## Typed REST user natives

All async with the [[Extended API]] conventions (`bool` return, callback
`(status, body[], …)`):

* **Fetch / current user** — `DCC_FetchUser(user_id, …)`,
  `DCC_FetchCurrentUser(…)` (the bot user),
  `DCC_ModifyCurrentUser(options_json, …)` (username/avatar/banner),
  `DCC_ListCurrentUserGuilds(limit, before_id, after_id, with_counts, …)`,
  `DCC_FetchCurrentUserGuilds`, `DCC_FetchCurrentUserGuildMember(guild_id,
  …)`, `DCC_LeaveGuild(guild_id, …)`.
* **Connections** — `DCC_ListCurrentUserConnections(…)` (the bot account's
  linked third-party connections).
* **Linked roles (role connection)** — `DCC_GetApplicationRoleConnection`,
  `DCC_UpdateApplicationRoleConnection`,
  `DCC_DeleteApplicationRoleConnection`, addressed by application id. The
  metadata *schema* natives are in [[Bot]]; writing a user's values is a
  user-token operation, so supply tokens from your own OAuth2 flow where
  Discord requires them — the plugin does not run that flow.
* **Application identities** — `DCC_FetchUserApplicationIdentities` and
  friends live with the application natives in [[Bot]].

## DMs and group DMs

Handle-based DM creation (`DCC_CreatePrivateChannel` +
`DCC_GetCreatedPrivateChannel`) is covered in [[Bot]]. The typed REST
forms, by snowflake id:

```pawn
DCC_CreateDMChannel(user_id, "OnDmCreated");       // body JSON has "id"
DCC_CreateGroupDMChannel(access_tokens_json, nicks_json, "OnGroupDm");
DCC_AddGroupDMRecipient(channel_id, user_id, access_token, nick,
                        "OnRestDone");
DCC_RemoveGroupDMRecipient(channel_id, user_id, "OnRestDone");
```

Group-DM recipient tokens are user OAuth2 tokens with the `gdm.join`
scope, supplied by your gamemode. The created DM channel is cached before
the callback runs; read its id from the body with
`DCC_JsonGetString(body, "id", …)` and resolve it with
`DCC_FindChannelById` (worked example in [[Bot]]). Sending into the DM is
then plain [[Channels]] / [[Messages]] API. Note that a user who disables
DMs from server members makes the send fail with a Discord `403`.

## Async REST pattern

Typed REST natives return `bool` immediately (`false` = invalid arguments,
nothing sent, no callback) and report through
`public Callback(status, const body[], <format arguments...>)` — HTTP
status (`0` = never sent / network failure) plus the raw JSON body
(truncated to 64 KiB; read it with `DCC_Json*`, consider
`#pragma dynamic`). An empty callback name is fire-and-forget.

```pawn
forward OnUserFetched(status, const body[]);
public  OnUserFetched(status, const body[])
{
    if (status / 100 != 2)
        return printf("fetch user failed: HTTP %d", status);
    new username[DCC_USERNAME_SIZE], global_name[64];
    DCC_JsonGetString(body, "username", username);
    DCC_JsonGetString(body, "global_name", global_name);
    printf("user %s (%s)", username, global_name);
}

DCC_FetchUser("123456789012345678", "OnUserFetched");
```

## User events

```pawn
forward DCC_OnUserUpdate(DCC_User:user);
forward DCC_OnPresenceUpdate(DCC_Guild:guild, DCC_User:user,
    const guild_id[], const user_id[], const status[],
    const activities_json[], const client_status_json[]);
forward DCC_OnVoiceStateUpdate(DCC_Guild:guild, DCC_User:user,
    DCC_Channel:channel, const guild_id[], const user_id[],
    const channel_id[], bool:mute, bool:deaf, bool:self_mute,
    bool:self_deaf, bool:self_stream, bool:self_video, bool:suppress,
    const request_to_speak_timestamp[], const session_id[]);
```

`DCC_OnUserUpdate` fires when a cached user's username, discriminator, or
avatar changes. Guild member add/update/remove and typing events are in
[[Guilds]] / [[Callbacks]] (all 83 forwards).

## Reference

```pawn
// lookup (cache)
native DCC_User:DCC_FindUserByName(const user_name[],
    const user_discriminator[]);
native DCC_User:DCC_FindUserById  (const user_id[]);

// cached fields
native DCC_GetUserName         (DCC_User:user, dest[DCC_USERNAME_SIZE],
    max_size = sizeof dest);
native DCC_GetUserId           (DCC_User:user, dest[DCC_ID_SIZE],
    max_size = DCC_ID_SIZE);
native DCC_GetUserDiscriminator(DCC_User:user, dest[],
    max_size = sizeof dest);
native DCC_IsUserBot           (DCC_User:user, &bool:is_bot);
native DCC_IsUserVerified      (DCC_User:user, &bool:is_verified);
native bool:DCC_GetUserGlobalName(DCC_User:user, dest[],
    max_size = sizeof dest);
native bool:DCC_GetUserFlags   (DCC_User:user, &flags_low, &flags_high);
native bool:DCC_GetUserPremiumType(DCC_User:user, &premium_type);
native bool:DCC_GetUserAvatarCdnUrl(const user_id[],
    const avatar_hash[] = "", const discriminator[] = "",
    const format[] = "", size = 0, dest[], max_size = sizeof dest);

// presence
native bool:DCC_GetMemberPresenceStatus(const guild_id[],
    const member_id[], dest[], max_size = sizeof dest);

// typed REST (async, see [[Extended API]])
native bool:DCC_FetchUser(const user_id[], const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_FetchCurrentUser(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_ModifyCurrentUser(const options_json[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_ListCurrentUserGuilds(limit = 200,
    const before_id[] = "", const after_id[] = "",
    bool:with_counts = false, const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_ListCurrentUserConnections(const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_CreateDMChannel(const user_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CreateGroupDMChannel(const access_tokens_json[],
    const nicks_json[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
```

The `.inc` shipped with your build is authoritative; [[API Reference]]
mirrors it grouped by topic.
