# Extended API (typed REST domains)

`samp-discord-api` ([NathanKanaeru/samp-discord-api](https://github.com/NathanKanaeru/samp-discord-api),
this fork of the SA-MP/open.mp Discord connector) exposes **574 natives
and 83 forwards**. The original handle-based surface is unchanged; on
top of it sit typed REST natives grouped by domain. Coverage against
Discord API v10 is tracked in `docs/API-COVERAGE.md` in the repository:
the ledger stands at **349/349** target items. Live QA on 2026-12-22
(open.mp 1.6.7 under qemu-i386, real bot in a testing guild) finished
**549 PASS / 0 FAIL / 128 SKIP**, i.e. **229 LULUS / 0 GAGAL / 120
TIDAK-BISA-DIUJI** of the 349 ledger items, each cannot-test item with a
stated reason (user OAuth2, human interaction, second member,
owner-only/destructive, production entitlement, disabled guild feature,
or an endpoint Discord itself disabled); details in
`docs/QA-RESULTS.md`. Voice audio transport is outside that ledger —
see [Voice](#voice-signalling-only-no-audio-transport) below.

## Native categories by domain

| Domain | Natives | Forwards | Contents |
|---|---:|---:|---|
| Core / handle-based | 155 | 19 | Cached-object natives (channel/message/user/role/guild/bot/embed/component/modal), generic REST + JSON helpers, and the original forwards. |
| Message | 32 | 8 | Typed REST message/reaction/pin/poll natives addressed by snowflake id, plus cached-message field getters. |
| Guild | 101 | 16 | Guild fetch/modify, bans, prune, widget, welcome screen, onboarding, templates, integrations, audit log, invites, voice regions, cached-field getters and CDN URLs. |
| Channel | 47 | 9 | Channel/thread/forum/stage-instance REST natives, permission overwrites, invites, follow, typing, voice-channel status. |
| Member / user / role | 75 | 3 | Guild member, role, current-user, DM/group-DM, connections, role-connection, permission-string helpers, user/member field getters and CDN URLs. |
| Emoji / sticker / soundboard | 37 | 6 | Guild + application emoji, stickers, soundboard sounds, voice-state/channel-info gateway requests, cached getters. |
| Webhook / invite | 26 | 0 | Webhook CRUD + execute (incl. Slack/GitHub-compatible and file upload), webhook messages, invite fetch/delete/target-users. |
| Interaction / application command | 48 | 7 | Application-command CRUD + permissions, interaction responses/followups/autocomplete, Components-V2 JSON builders, interaction field getters, auto-defer control. |
| AutoMod / scheduled events / application & lobby | 42 | 15 | AutoMod rules, guild scheduled events, current application, SKUs/entitlements/subscriptions, lobbies (incl. bearer-token `*Ex` variants). |
| Application | 11 | 0 | Application identities, role-connection metadata schema, OAuth2 current application, event-webhooks fields, gateway REST (`/gateway`, `/gateway/bot`). |
| **Total** | **574** | **83** | |

Counts are declarations in `discord-connector.inc` (the two `Colour`
aliases are counted as declared; the two `stock` wrappers
`DCC_ClearBotNickname` / `DCC_ClearBotActivity` are not natives and are
not counted). Full signatures: [[API Reference]]; the `.inc` file
shipped with the plugin is authoritative.

## Conventions of the typed REST natives

* Objects are addressed by **snowflake id string**, not by cached Pawn
  handle, so uncached guilds/channels/messages/users are reachable.
* Async natives return `bool`: `true` = queued, `false` = invalid
  arguments (nothing sent, no callback).
* The callback runs on the main thread as
  `public MyCallback(status, const body[], <format arguments...>)` —
  `status` is the HTTP status (`0` = never sent / network failure),
  `body` is the raw JSON response truncated to 64 KiB. Consider
  `#pragma dynamic` for large bodies. An empty callback name is
  fire-and-forget (failures only logged).
* `format` uses the usual specifiers (`d`, `i`, `f`, `b`, `s`,
  `a`+size); `r` (reference) is not supported for REST callbacks.
* Modify natives: `""` / `-1` leaves a field unchanged; `"-"` (or the
  JSON literal `"null"` for JSON fields) clears a nullable field.
* `audit_reason` parameters are sent as `X-Audit-Log-Reason`.
* Read response fields with the `DCC_Json*` helpers (below).

## Generic REST + JSON escape hatch

For any Discord API v10 route without a dedicated native:

```pawn
native bool:DCC_SendRestRequest(const method[], const path[], const body[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_SendRestRequestEx(const method[], const path[], const body[], const audit_reason[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_UploadRestFile(const method[], const path[], const payload_json[], const file_path[], const filename[] = "", const content_type[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

`path` is relative to the API base (e.g. `"/users/@me"`).
`DCC_UploadRestFile` sends one local file (max 25 MiB, read from the
server disk) as multipart part `files[0]` plus a `payload_json` part.

The gateway-side escape hatch is `discord_raw_gateway_events 1`:
`DCC_OnRawGatewayEvent(event[], payload[])` then fires for **every**
gateway dispatch (after the typed forward), payload = the dispatch `d`
object as JSON truncated to 64 KiB (a truncated payload is a JSON
prefix, not valid JSON). It is opt-in and off by default.

JSON helpers for response bodies — `path` is dot notation
(`"author.username"`, `"embeds.0.title"`; `""` = root). Types are
strict (a JSON string is not a number, `1` is not a bool, snowflakes
stay strings):

```pawn
native bool:DCC_JsonGetString(const json[], const path[], dest[], size = sizeof dest);
native DCC_JsonGetInt(const json[], const path[], default_value = 0);
native Float:DCC_JsonGetFloat(const json[], const path[], Float:default_value = 0.0);
native bool:DCC_JsonGetBool(const json[], const path[], bool:default_value = false);
native bool:DCC_JsonHas(const json[], const path[]);
native DCC_JsonArraySize(const json[], const path[] = "");
native bool:DCC_JsonGetRaw(const json[], const path[], dest[], size = sizeof dest);
```

## Bearer-token (OAuth2 user) natives

A few endpoints are documented by Discord for a **user OAuth2 access
token** instead of the bot token. Those are the `*Ex` variants that take
an explicit `bearer_token[]` supplied by your gamemode:

* **Lobby** — `DCC_CreateOrJoinLobbyEx`, `DCC_LinkLobbyChannelEx`,
  `DCC_LeaveLobbyEx`, `DCC_CreateLobbyInviteEx`,
  `DCC_FetchLobbyMessagesEx`, `DCC_SendLobbyMessageEx`. (The non-`Ex`
  twins send the bot token and are expected to answer 401; the remaining
  lobby natives — create/fetch/modify/delete, member add/remove/bulk,
  moderation metadata — are server-side bot-token endpoints.)
* **Command permissions** — `DCC_ModifyApplicationCommandPermissionsEx`
  (per command; scope `applications.commands.permissions.update`). The
  bulk twin `DCC_ModifyGuildApplicationCommandPermissionsEx` and the
  bot-token `DCC_BulkEditGuildCommandPermissions` (deprecated, see above) are **deprecated**:
  Discord disabled the batch `PUT .../commands/permissions` endpoint
  (405, verified live 2026-12-22). Edit permissions per command.

The token is used for that one request only: it is validated (1–512
chars, OAuth2 charset), **never logged, and not stored** by the plugin.
The plugin does not run the OAuth2 flow or refresh tokens — obtaining,
refreshing, and safely storing user tokens is the gamemode's job; an
expired token answers 401/403 in the callback. Never log or hard-code
user tokens in your gamemode. Related: application identities
(`DCC_FetchApplicationIdentitiesByExternalId` and friends) use the bot
token but require the user to have authorized the
`application_identities.write` scope, and writing linked-role metadata
values is a user-token operation (only the schema natives
`DCC_FetchApplicationRoleConnectionMetadata` /
`DCC_UpdateApplicationRoleConnectionMetadata` are bot-token). Group-DM
creation (`DCC_CreateGroupDMChannel`) likewise takes recipient access
tokens from the gamemode.

## Domain notes

* **AutoMod** — rule CRUD (`DCC_FetchAutoModRules` …
  `DCC_DeleteAutoModRule`); trigger types keyword/spam/keyword-preset/
  mention-spam/member-profile (`DCC_AUTOMOD_TRIGGER_*`), actions
  block-message/alert/timeout/block-interaction
  (`DCC_AUTOMOD_ACTION_*`). Needs `MANAGE_GUILD` (plus
  `MODERATE_MEMBERS` for timeout actions); rule forwards need the
  `AUTO_MODERATION_CONFIGURATION` intent, action execution
  `AUTO_MODERATION_EXECUTION`.
* **Scheduled events** — `DCC_FetchGuildScheduledEvents`,
  `DCC_CreateGuildScheduledEvent` (stage/voice/external entity types,
  recurrence rule JSON), fetch/modify/delete, and
  `DCC_FetchGuildScheduledEventUsers`. Needs the
  `GUILD_SCHEDULED_EVENTS` intent for the forwards.
* **Stage instances** — `DCC_CreateStageInstance` /
  `DCC_GetStageInstance` / `DCC_ModifyStageInstance` /
  `DCC_DeleteStageInstance` on a stage channel, plus
  `DCC_SetVoiceChannelStatus` and request-to-speak voice state.
* **Soundboard** — default/guild sounds CRUD, `DCC_SendSoundboardSound`
  playback (join voice first, see below), gateway
  `DCC_RequestSoundboardSounds`. See [[Emojis and Reactions]].
* **Polls** — `DCC_CreatePollMessage`, `DCC_FetchPollAnswerVoters`,
  `DCC_EndPoll`, poll-vote forwards. See [[Messages]].
* **Lobby** — bot-token server-side natives plus the bearer `*Ex`
  variants above; note Discord's development rate limits (e.g. 100
  creates per 2 hours per application without increased limits), 429s
  surface in the callback as usual.

## Flags

Flag constants declared in the `.inc` (test with `&`):

* Message: `DCC_MESSAGE_FLAG_CROSSPOSTED`, `..._IS_CROSSPOST`,
  `..._SUPPRESS_EMBEDS` (4), `..._SOURCE_MESSAGE_DELETED`,
  `..._URGENT`, `..._HAS_THREAD`, `..._EPHEMERAL` (64), `..._LOADING`,
  `..._FAILED_TO_MENTION_SOME_ROLES_IN_THREAD`,
  `..._SUPPRESS_NOTIFICATIONS` (4096), `..._IS_VOICE_MESSAGE` (8192),
  `..._HAS_SNAPSHOT`, `..._COMPONENTS_V2` (32768).
* User/member/role: `DCC_USER_FLAG_*`, `DCC_MEMBER_FLAG_*`,
  `DCC_ROLE_FLAG_IN_PROMPT`; read via `DCC_GetUserFlags`,
  `DCC_GetUserPublicFlags`, `DCC_GetGuildMemberFlags`,
  `DCC_GetRoleFlags`. Permission bitfields (64-bit, hi/lo cells) have
  `DCC_PERMISSION_*` constants and the `DCC_PermissionHas` /
  `DCC_PermissionsToString` / `DCC_PermissionsFromString` helpers.
* Channel: `DCC_CHANNEL_FLAG_PINNED`, `..._REQUIRE_TAG`,
  `..._HIDE_MEDIA_DOWNLOAD_OPTIONS`, `..._CHANNEL_OBFUSCATED`,
  `..._IS_SPOILER_CHANNEL` (via `DCC_GetChannelFlags`).
* Application: `DCC_APPLICATION_FLAG_*` (gateway presence/members/
  message-content, embedded, badges, …); the bot's own flags from READY
  via `DCC_GetBotApplicationFlags`.
* Voice state: `DCC_VOICE_STATE_MUTE/DEAF/SELF_MUTE/SELF_DEAF/
  SELF_STREAM/SELF_VIDEO/SUPPRESS` (via `DCC_GetCachedVoiceStateFlags`).
* Activity: `DCC_ACTIVITY_FLAG_*` for `DCC_SetBotActivityFull`.
* Lobby member: `DCC_LOBBY_MEMBER_FLAG_CAN_LINK_LOBBY`.

## Voice: signalling only, no audio transport

The voice surface is signalling: `DCC_UpdateVoiceState` (gateway op 4,
join/move/leave a voice or stage channel), `DCC_RequestChannelInfo`
(op 43), voice-state/status REST natives, cached getters
(`DCC_GetCachedVoiceServerEndpoint`, `...ChannelStatus`,
`...ChannelStartTime`, `...ChannelId`, `...StateFlags`,
`...RequestToSpeak`), and the forwards `DCC_OnVoiceStateUpdate`,
`DCC_OnVoiceServerUpdate`, `DCC_OnVoiceChannelEffectSend`,
`DCC_OnVoiceChannelStatusUpdate`, `DCC_OnVoiceChannelStartTimeUpdate`.
Joining is what `DCC_SendSoundboardSound` requires. There is **no voice
gateway/UDP/RTP/Opus transport** — the bot cannot send or receive audio;
that is a separate package's job (like @discordjs/voice next to
discord.js) and is outside the coverage ledger. The voice token in
`DCC_OnVoiceServerUpdate` is `""` unless `discord_expose_voice_token 1`
is set for an external voice process; it is never cached or logged.

## CDN URL builders

Pure string builders (no network, no callback) for Discord CDN assets.
`format` is `""` (default), `"png"`, `"jpg"`, `"webp"` or `"gif"`
where animated; `size` is a power of two (16–4096) or `0` for default.
They return `false` on invalid ids/hashes/format/size:

`DCC_GetGuildIconCdnUrl`, `DCC_GetGuildSplashCdnUrl`,
`DCC_GetGuildDiscoverySplashCdnUrl`, `DCC_GetGuildBannerCdnUrl`,
`DCC_GetEmojiCdnUrl`, `DCC_GetStickerCdnUrl`,
`DCC_GetApplicationIconCdnUrl`, `DCC_GetApplicationCoverCdnUrl`,
`DCC_GetTeamIconCdnUrl`, `DCC_GetAttachmentCdnUrl` (signed-URL
`ex`/`is`/`hm` parameters pass through), `DCC_GetUserAvatarCdnUrl`,
`DCC_GetUserBannerCdnUrl`, `DCC_GetDefaultAvatarCdnUrl`,
`DCC_GetMemberAvatarCdnUrl`, `DCC_GetMemberBannerCdnUrl`,
`DCC_GetRoleIconCdnUrl`. Cached-object shortcuts such as
`DCC_GetCachedUserAvatarUrl` build the same URL from the cache.

## New `server.cfg` keys

All optional; booleans accept `1/true/yes/on`.

| Key | Default | Effect |
|---|---|---|
| `discord_raw_gateway_events` | off | Fire `DCC_OnRawGatewayEvent(event[], payload[])` for **every** gateway dispatch (after the typed forward), payload = dispatch `d` as JSON, truncated to 64 KiB (a truncated payload is a JSON prefix, not valid JSON). |
| `discord_auto_defer_commands` | on | `0` disables the automatic type-5 defer for application commands; your script must then send the initial response within Discord's 3-second window. Runtime override: `DCC_SetAutoDeferCommands` / `DCC_GetAutoDeferCommands`. |
| `discord_shard_id` / `discord_shard_count` | `0` / `1` | Gateway sharding: one process = one shard; run one server process per shard id, all with the same count (`0 <= id < count`, count 1–10000). Invalid combinations log an error and identify unsharded `[0, 1]` — fix the config, that fallback can duplicate shard 0. Read the effective pair back with `DCC_GetShardInfo(&shard_id, &shard_count)`; `DCC_FetchGatewayBot` reports Discord's recommended shard count and session-start limits. |
| `discord_expose_voice_token` | off | Pass the real voice `token` to `DCC_OnVoiceServerUpdate`. Default off: the token argument is `""`. Only enable if your script actually connects to voice; treat the token as a secret. |
| `discord_gateway_compress` | off | Opt-in **zlib-stream transport compression**: appends `&compress=zlib-stream` to the gateway URL (including the resume URL) and inflates binary frames with one shared-context inflater per connection. Default off, like discord.js. The Identify payload's `"compress": false` field stays — that is the separate legacy per-payload compression. |
| `discord_bot_token` | — | Bot token (alternative to the `DCC_BOT_TOKEN` environment variable). |
| `discord_bot_intents` | `53608447` | Gateway intents bitmask (`DCC_INTENT_ALL`, all 21 incl. privileged; `DCC_BOT_INTENTS` env var overrides). Privileged intents (guild members, presences, message content) must also be enabled in the Developer Portal or Discord closes the gateway with code 4014. |

## Forwards by domain (83)

### Core / handle-based forwards (19)

`DCC_OnInteraction`, `DCC_OnRawGatewayEvent`, `DCC_OnChannelCreate`, `DCC_OnChannelUpdate`, `DCC_OnChannelDelete`, `DCC_OnMessageCreate`, `DCC_OnMessageDelete`, `DCC_OnMessageReaction`, `DCC_OnUserUpdate`, `DCC_OnGuildCreate`, `DCC_OnGuildUpdate`, `DCC_OnGuildDelete`, `DCC_OnGuildMemberAdd`, `DCC_OnGuildMemberUpdate`, `DCC_OnGuildMemberVoiceUpdate`, `DCC_OnGuildMemberRemove`, `DCC_OnGuildRoleCreate`, `DCC_OnGuildRoleUpdate`, `DCC_OnGuildRoleDelete`

### Message forwards (8)

`DCC_OnMessageUpdate`, `DCC_OnMessageDeleteBulk`, `DCC_OnChannelPinsUpdate`, `DCC_OnMessagePollVoteAdd`, `DCC_OnMessagePollVoteRemove`, `DCC_OnTypingStart`, `DCC_OnMessageDeleteEx`, `DCC_OnMessageReactionEx`

### Guild forwards (16)

`DCC_OnGuildBanAdd`, `DCC_OnGuildBanRemove`, `DCC_OnGuildIntegrationsUpdate`, `DCC_OnIntegrationCreate`, `DCC_OnIntegrationUpdate`, `DCC_OnIntegrationDelete`, `DCC_OnWebhooksUpdate`, `DCC_OnInviteCreate`, `DCC_OnInviteDelete`, `DCC_OnGuildAuditLogEntryCreate`, `DCC_OnGuildEmojisUpdate`, `DCC_OnGuildStickersUpdate`, `DCC_OnVoiceServerUpdate`, `DCC_OnVoiceChannelEffectSend`, `DCC_OnVoiceChannelStatusUpdate`, `DCC_OnVoiceChannelStartTimeUpdate`

### Channel forwards (9)

`DCC_OnThreadCreate`, `DCC_OnThreadUpdate`, `DCC_OnThreadDelete`, `DCC_OnThreadListSync`, `DCC_OnThreadMemberUpdate`, `DCC_OnThreadMembersUpdate`, `DCC_OnStageInstanceCreate`, `DCC_OnStageInstanceUpdate`, `DCC_OnStageInstanceDelete`

### Member / user / role forwards (3)

`DCC_OnVoiceStateUpdate`, `DCC_OnPresenceUpdate`, `DCC_OnGuildMembersChunkEx`

### Emoji / sticker / soundboard forwards (6)

`DCC_OnGuildSoundboardSoundCreate`, `DCC_OnGuildSoundboardSoundUpdate`, `DCC_OnGuildSoundboardSoundDelete`, `DCC_OnGuildSoundboardSoundsUpdate`, `DCC_OnSoundboardSounds`, `DCC_OnChannelInfo`

### Interaction / application command forwards (7)

`DCC_OnInteractionCreate` (generic, fires first for every interaction type), `DCC_OnAutocomplete`, `DCC_OnApplicationCommandPermissionsUpdate`, `DCC_OnReady`, `DCC_OnResumed`, `DCC_OnRateLimited`, `DCC_OnGuildMembersChunk`

### AutoMod / scheduled events / application & lobby forwards (15)

`DCC_OnAutoModerationRuleCreate`, `DCC_OnAutoModerationRuleUpdate`, `DCC_OnAutoModerationRuleDelete`, `DCC_OnAutoModerationActionExecution`, `DCC_OnGuildScheduledEventCreate`, `DCC_OnGuildScheduledEventUpdate`, `DCC_OnGuildScheduledEventDelete`, `DCC_OnGuildScheduledEventUserAdd`, `DCC_OnGuildScheduledEventUserRemove`, `DCC_OnEntitlementCreate`, `DCC_OnEntitlementUpdate`, `DCC_OnEntitlementDelete`, `DCC_OnSubscriptionCreate`, `DCC_OnSubscriptionUpdate`, `DCC_OnSubscriptionDelete`

Full signatures for every forward: [[Callbacks]].

## Native names by domain

### Message (32 natives)

`DCC_FetchMessage`, `DCC_FetchChannelMessages`, `DCC_SendMessageEx`, `DCC_SendMessageWithAttachment`, `DCC_CreatePollMessage`, `DCC_EditMessageById`, `DCC_DeleteMessageById`, `DCC_BulkDeleteMessages`, `DCC_CrosspostMessage`, `DCC_PinMessage`, `DCC_UnpinMessage`, `DCC_FetchChannelPins`, `DCC_AddMessageReaction`, `DCC_RemoveOwnMessageReaction`, `DCC_RemoveUserMessageReaction`, `DCC_RemoveMessageEmojiReactions`, `DCC_RemoveAllMessageReactions`, `DCC_FetchMessageReactions`, `DCC_FetchPollAnswerVoters`, `DCC_EndPoll`, `DCC_GetMessageType`, `DCC_IsMessagePinned`, `DCC_GetMessageTimestamp`, `DCC_GetMessageEditedTimestamp`, `DCC_GetMessageFlags`, `DCC_GetMessageAttachmentCount`, `DCC_GetMessageEmbedCount`, `DCC_HasMessagePoll`, `DCC_SendMessageFull`, `DCC_EditMessageFull`, `DCC_SearchGuildMessagesEx`, `DCC_FetchGuildWidgetPng`

### Guild (101 natives)

`DCC_CreateGuild`, `DCC_FetchGuild`, `DCC_ModifyGuild`, `DCC_DeleteGuild`, `DCC_FetchGuildPreview`, `DCC_FetchGuildChannels`, `DCC_FetchGuildActiveThreads`, `DCC_FetchCurrentUserGuilds`, `DCC_FetchGuildBans`, `DCC_FetchGuildBan`, `DCC_CreateGuildBan`, `DCC_RemoveGuildBan`, `DCC_BulkBanGuildMembers`, `DCC_FetchGuildPruneCount`, `DCC_BeginGuildPrune`, `DCC_FetchGuildVanityUrl`, `DCC_FetchGuildWidget`, `DCC_ModifyGuildWidget`, `DCC_FetchGuildWidgetJson`, `DCC_FetchGuildWelcomeScreen`, `DCC_ModifyGuildWelcomeScreen`, `DCC_FetchGuildOnboarding`, `DCC_ModifyGuildOnboarding`, `DCC_CreateGuildTemplate`, `DCC_FetchGuildTemplates`, `DCC_FetchGuildTemplate`, `DCC_ModifyGuildTemplate`, `DCC_SyncGuildTemplate`, `DCC_DeleteGuildTemplate`, `DCC_CreateGuildFromTemplate`, `DCC_FetchGuildIntegrations`, `DCC_DeleteGuildIntegration`, `DCC_FetchGuildAuditLog`, `DCC_ModifyGuildMfaLevel`, `DCC_ModifyGuildIncidentActions`, `DCC_FetchGuildInvites`, `DCC_FetchGuildVoiceRegions`, `DCC_FetchVoiceRegions`, `DCC_SearchGuildMessages`, `DCC_FetchGuildMemberVerification`, `DCC_ModifyGuildMemberVerification`, `DCC_FetchGuildMemberPermissions`, `DCC_FetchGuildRolePermissions`, `DCC_GetGuildWidgetJsonUrl`, `DCC_GetGuildWidgetPngUrl`, `DCC_GetGuildDescription`, `DCC_GetGuildIcon`, `DCC_GetGuildBanner`, `DCC_GetGuildVanityUrlCode`, `DCC_GetGuildSystemChannelId`, `DCC_GetGuildVerificationLevel`, `DCC_GetGuildMfaLevel`, `DCC_GetGuildPremiumTier`, `DCC_GetGuildCachedMemberCount`, `DCC_GetGuildEmojiCount`, `DCC_GetGuildStickerCount`, `DCC_GetGuildFeatureCount`, `DCC_GetGuildFeature`, `DCC_IsGuildUserBanned`, `DCC_GetCachedGuildBanCount`, `DCC_GetCachedInviteCount`, `DCC_GetCachedInviteGuild`, `DCC_GetCachedInviteChannel`, `DCC_GetGuildSplash`, `DCC_GetGuildDiscoverySplash`, `DCC_GetGuildPreferredLocale`, `DCC_GetGuildRulesChannelId`, `DCC_GetGuildPublicUpdatesChannelId`, `DCC_GetGuildAfkChannelId`, `DCC_GetGuildWidgetChannelId`, `DCC_GetGuildNsfwLevel`, `DCC_GetGuildExplicitContentFilter`, `DCC_GetGuildDefaultMessageNotifications`, `DCC_GetGuildAfkTimeout`, `DCC_GetGuildSystemChannelFlags`, `DCC_GetGuildApproximateMemberCount`, `DCC_GetGuildApproximatePresenceCount`, `DCC_IsGuildWidgetEnabled`, `DCC_IsGuildPremiumProgressBarEnabled`, `DCC_GetGuildFeatures`, `DCC_HasGuildFeature`, `DCC_GetGuildIconCdnUrl`, `DCC_GetGuildSplashCdnUrl`, `DCC_GetGuildDiscoverySplashCdnUrl`, `DCC_GetGuildBannerCdnUrl`, `DCC_GetCachedGuildIconUrl`, `DCC_GetCachedGuildSplashUrl`, `DCC_GetCachedGuildDiscoverySplashUrl`, `DCC_GetCachedGuildBannerUrl`, `DCC_GetEmojiCdnUrl`, `DCC_GetStickerCdnUrl`, `DCC_GetApplicationIconCdnUrl`, `DCC_GetApplicationCoverCdnUrl`, `DCC_GetTeamIconCdnUrl`, `DCC_GetAttachmentCdnUrl`, `DCC_GetCachedVoiceServerEndpoint`, `DCC_GetCachedVoiceChannelStatus`, `DCC_GetCachedVoiceChannelStartTime`, `DCC_GetCachedVoiceChannelId`, `DCC_GetCachedVoiceStateFlags`, `DCC_GetCachedVoiceRequestToSpeak`

### Channel (47 natives)

`DCC_FetchChannel`, `DCC_ModifyChannel`, `DCC_ModifyThread`, `DCC_ModifyForumChannel`, `DCC_DeleteChannelEx`, `DCC_PutChannelPermissionOverwrite`, `DCC_DeleteChannelPermissionOverwrite`, `DCC_GetChannelInvites`, `DCC_CreateChannelInvite`, `DCC_FollowAnnouncementChannel`, `DCC_TriggerChannelTyping`, `DCC_AddGroupDmRecipient`, `DCC_RemoveGroupDmRecipient`, `DCC_ModifyGuildChannelPositions`, `DCC_SetVoiceChannelStatus`, `DCC_CreateThreadFromMessage`, `DCC_CreateThread`, `DCC_CreateForumThread`, `DCC_JoinThread`, `DCC_LeaveThread`, `DCC_AddThreadMember`, `DCC_RemoveThreadMember`, `DCC_GetThreadMember`, `DCC_ListThreadMembers`, `DCC_ListPublicArchivedThreads`, `DCC_ListPrivateArchivedThreads`, `DCC_ListJoinedPrivateArchivedThreads`, `DCC_ListActiveGuildThreads`, `DCC_CreateStageInstance`, `DCC_GetStageInstance`, `DCC_ModifyStageInstance`, `DCC_DeleteStageInstance`, `DCC_GetChannelBitrate`, `DCC_GetChannelUserLimit`, `DCC_GetChannelRateLimitPerUser`, `DCC_GetChannelFlags`, `DCC_IsChannelArchived`, `DCC_IsChannelLocked`, `DCC_GetChannelOwnerId`, `DCC_GetChannelParentId`, `DCC_GetStageInstanceTopic`, `DCC_GetStageInstancePrivacyLevel`, `DCC_CreateGuildChannelEx`, `DCC_ModifyChannelEx`, `DCC_FetchChannelMemberPermissions`, `DCC_FetchChannelRolePermissions`, `DCC_GetCreatedChannel`

### Member / user / role (75 natives)

`DCC_FetchGuildMember`, `DCC_ListGuildMembers`, `DCC_SearchGuildMembers`, `DCC_AddGuildMember`, `DCC_ModifyGuildMember`, `DCC_TimeoutGuildMember`, `DCC_ModifyCurrentGuildMember`, `DCC_FetchCurrentUserGuildMember`, `DCC_KickGuildMember`, `DCC_AddGuildMemberRoleById`, `DCC_RemoveGuildMemberRoleById`, `DCC_GetGuildVoiceState`, `DCC_ModifyGuildVoiceState`, `DCC_ListGuildRoles`, `DCC_FetchGuildRole`, `DCC_CreateGuildRoleEx`, `DCC_ModifyGuildRole`, `DCC_DeleteGuildRoleById`, `DCC_ModifyGuildRolePositions`, `DCC_GetGuildRoleMemberCounts`, `DCC_IsRoleManaged`, `DCC_GetRoleIcon`, `DCC_GetRoleUnicodeEmoji`, `DCC_GetRoleFlags`, `DCC_GetRoleTags`, `DCC_FetchUser`, `DCC_FetchCurrentUser`, `DCC_ModifyCurrentUser`, `DCC_ListCurrentUserGuilds`, `DCC_LeaveGuild`, `DCC_CreateDMChannel`, `DCC_CreateGroupDMChannel`, `DCC_AddGroupDMRecipient`, `DCC_RemoveGroupDMRecipient`, `DCC_ListCurrentUserConnections`, `DCC_GetApplicationRoleConnection`, `DCC_UpdateApplicationRoleConnection`, `DCC_DeleteApplicationRoleConnection`, `DCC_GetUserGlobalName`, `DCC_GetUserAvatar`, `DCC_GetUserBanner`, `DCC_GetUserAccentColor`, `DCC_GetUserFlags`, `DCC_GetUserPublicFlags`, `DCC_GetUserPremiumType`, `DCC_PermissionHas`, `DCC_PermissionHasAny`, `DCC_PermissionsToString`, `DCC_PermissionsFromString`, `DCC_GetUserBannerColor`, `DCC_GetGuildMemberAvatar`, `DCC_GetGuildMemberBanner`, `DCC_GetGuildMemberFlags`, `DCC_GetGuildMemberJoinedAt`, `DCC_GetGuildMemberPremiumSince`, `DCC_GetGuildMemberCommunicationDisabledUntil`, `DCC_IsGuildMemberMuted`, `DCC_IsGuildMemberDeafened`, `DCC_IsGuildMemberPending`, `DCC_GetUserAvatarCdnUrl`, `DCC_GetUserBannerCdnUrl`, `DCC_GetDefaultAvatarCdnUrl`, `DCC_GetMemberAvatarCdnUrl`, `DCC_GetMemberBannerCdnUrl`, `DCC_GetRoleIconCdnUrl`, `DCC_GetCachedUserAvatarUrl`, `DCC_GetCachedUserBannerUrl`, `DCC_GetCachedMemberAvatarUrl`, `DCC_GetCachedMemberBannerUrl`, `DCC_GetCachedRoleIconUrl`, `DCC_SetBotPresenceJson`, `DCC_SetBotActivityFull`, `DCC_GetMemberPresenceStatus`, `DCC_GetMemberPresenceJson`, `DCC_GetShardInfo`

### Emoji / sticker / soundboard (37 natives)

`DCC_FetchGuildEmojis`, `DCC_CreateGuildEmoji`, `DCC_FetchGuildEmoji`, `DCC_ModifyGuildEmoji`, `DCC_DeleteGuildEmoji`, `DCC_FetchGuildStickers`, `DCC_CreateGuildSticker`, `DCC_FetchGuildSticker`, `DCC_ModifyGuildSticker`, `DCC_DeleteGuildSticker`, `DCC_FetchSticker`, `DCC_FetchStickerPacks`, `DCC_FetchStickerPack`, `DCC_FetchSoundboardDefaultSounds`, `DCC_FetchGuildSoundboardSounds`, `DCC_CreateGuildSoundboardSound`, `DCC_FetchGuildSoundboardSound`, `DCC_ModifyGuildSoundboardSound`, `DCC_DeleteGuildSoundboardSound`, `DCC_SendSoundboardSound`, `DCC_RequestSoundboardSounds`, `DCC_UpdateVoiceState`, `DCC_RequestChannelInfo`, `DCC_GetCachedGuildEmojiCount`, `DCC_GetCachedGuildEmoji`, `DCC_GetEmojiId`, `DCC_IsEmojiAnimated`, `DCC_GetCachedGuildStickerCount`, `DCC_GetCachedGuildSticker`, `DCC_GetCachedGuildSoundCount`, `DCC_GetCachedGuildSound`, `DCC_FetchApplicationEmojis`, `DCC_CreateApplicationEmoji`, `DCC_FetchApplicationEmoji`, `DCC_ModifyApplicationEmoji`, `DCC_DeleteApplicationEmoji`, `DCC_GetCachedApplicationEmojiCount`

### Webhook / invite (26 natives)

`DCC_CreateChannelWebhook`, `DCC_GetChannelWebhooks`, `DCC_GetGuildWebhooks`, `DCC_GetWebhook`, `DCC_ModifyWebhook`, `DCC_DeleteWebhook`, `DCC_GetWebhookWithToken`, `DCC_ModifyWebhookWithToken`, `DCC_DeleteWebhookWithToken`, `DCC_ExecuteWebhook`, `DCC_ExecuteWebhookWithFile`, `DCC_ExecuteSlackWebhook`, `DCC_ExecuteGitHubWebhook`, `DCC_GetWebhookMessage`, `DCC_EditWebhookMessage`, `DCC_DeleteWebhookMessage`, `DCC_GetInvite`, `DCC_DeleteInvite`, `DCC_GetInviteTargetUsers`, `DCC_UpdateInviteTargetUsers`, `DCC_AddInviteTargetUser`, `DCC_RemoveInviteTargetUser`, `DCC_BulkAddInviteTargetUsers`, `DCC_BulkDeleteInviteTargetUsers`, `DCC_GetInviteTargetUsersJobStatus`, `DCC_ExecuteGitHubWebhookEx`

### Interaction / application command (48 natives)

`DCC_FetchApplicationCommands`, `DCC_CreateApplicationCommand`, `DCC_FetchApplicationCommand`, `DCC_EditApplicationCommand`, `DCC_DeleteApplicationCommand`, `DCC_BulkOverwriteApplicationCommands`, `DCC_FetchGuildCommandPermissions`, `DCC_FetchApplicationCommandPermissions`, `DCC_EditApplicationCommandPermissions`, `DCC_BulkEditGuildCommandPermissions`, `DCC_CreateInteractionResponse`, `DCC_DeferInteractionResponse`, `DCC_DeferInteractionUpdate`, `DCC_UpdateInteractionMessage`, `DCC_SendInteractionAutocomplete`, `DCC_SendInteractionModalJson`, `DCC_GetOriginalInteractionResponse`, `DCC_EditOriginalInteractionResponse`, `DCC_DeleteOriginalInteractionResponse`, `DCC_CreateInteractionFollowup`, `DCC_GetInteractionFollowup`, `DCC_EditInteractionFollowup`, `DCC_DeleteInteractionFollowup`, `DCC_GetInteractionType`, `DCC_GetInteractionId`, `DCC_GetInteractionFocusedOption`, `DCC_BuildTextDisplayComponent`, `DCC_BuildSeparatorComponent`, `DCC_BuildThumbnailComponent`, `DCC_BuildMediaGalleryComponent`, `DCC_BuildFileComponent`, `DCC_BuildSectionComponent`, `DCC_BuildContainerComponent`, `DCC_GetInteractionLocale`, `DCC_GetInteractionResolved`, `DCC_GetInteractionEntitlements`, `DCC_GetInteractionAuthorizingOwners`, `DCC_SetAutoDeferCommands`, `DCC_GetAutoDeferCommands`, `DCC_RequestGuildMembers`, `DCC_SetBotActivityEx`, `DCC_ModifyApplicationCommandPermissionsEx`, `DCC_ModifyGuildApplicationCommandPermissionsEx` (deprecated, see above), `DCC_BuildAutocompleteChoice`, `DCC_BuildAutocompleteChoiceInt`, `DCC_GetInteractionDataJson`, `DCC_GetInteractionCommandJson`, `DCC_GetBotApplicationFlags`

### AutoMod / scheduled events / application & lobby (42 natives)

`DCC_FetchAutoModRules`, `DCC_FetchAutoModRule`, `DCC_CreateAutoModRule`, `DCC_ModifyAutoModRule`, `DCC_DeleteAutoModRule`, `DCC_FetchGuildScheduledEvents`, `DCC_CreateGuildScheduledEvent`, `DCC_FetchGuildScheduledEvent`, `DCC_ModifyGuildScheduledEvent`, `DCC_DeleteGuildScheduledEvent`, `DCC_FetchGuildScheduledEventUsers`, `DCC_FetchCurrentApplication`, `DCC_ModifyCurrentApplication`, `DCC_FetchApplicationActivityInstance`, `DCC_FetchApplicationSkus`, `DCC_FetchApplicationEntitlements`, `DCC_FetchApplicationEntitlement`, `DCC_CreateTestEntitlement`, `DCC_DeleteTestEntitlement`, `DCC_ConsumeEntitlement`, `DCC_FetchSkuSubscriptions`, `DCC_FetchSkuSubscription`, `DCC_CreateLobby`, `DCC_CreateOrJoinLobby`, `DCC_FetchLobby`, `DCC_ModifyLobby`, `DCC_DeleteLobby`, `DCC_LinkLobbyChannel`, `DCC_AddLobbyMember`, `DCC_RemoveLobbyMember`, `DCC_LeaveLobby`, `DCC_CreateLobbyInvite`, `DCC_BulkUpdateLobbyMembers`, `DCC_FetchLobbyMessages`, `DCC_SendLobbyMessage`, `DCC_SetLobbyMessageModerationMetadata`, `DCC_CreateOrJoinLobbyEx`, `DCC_LinkLobbyChannelEx`, `DCC_LeaveLobbyEx`, `DCC_CreateLobbyInviteEx`, `DCC_FetchLobbyMessagesEx`, `DCC_SendLobbyMessageEx`

### Application (11 natives)

`DCC_FetchApplicationIdentitiesByExternalId`, `DCC_FetchApplicationIdentityProfile`, `DCC_UpdateApplicationIdentityProfile`, `DCC_FetchUserApplicationIdentities`, `DCC_DeleteApplicationIdentity`, `DCC_FetchApplicationRoleConnectionMetadata`, `DCC_UpdateApplicationRoleConnectionMetadata`, `DCC_FetchOAuth2CurrentApplication`, `DCC_ModifyCurrentApplicationEventWebhooks`, `DCC_FetchGateway`, `DCC_FetchGatewayBot`

