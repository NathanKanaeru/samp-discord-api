# Callbacks

Every event the connector forwards to your gamemode — **83 forwards**, grouped by domain, each with its exact signature from `discord-connector.inc`. Add the corresponding `public` function to start receiving it; the plugin looks callbacks up by name (`amx_FindPublic`), so the signature must match.

**Live-QA note:** 44 of the 83 forwards were observed firing against a real Discord bot during live QA (`docs/QA-RESULTS.md` in the repository); those are marked **✓ proven firing in live QA** below. The rest are implemented but could not be triggered in the QA environment (they need a human interaction, an OAuth2 user token, a monetised application, a second guild member, and similar) — absence of the mark is not evidence a forward is broken.

| Group | Forwards |
|---|---:|
| [Gateway lifecycle](#gateway-lifecycle) | 4 |
| [Guild](#guild) | 23 |
| [Channel & thread](#channel--thread) | 9 |
| [Message](#message) | 11 |
| [Member & presence](#member--presence) | 8 |
| [Interaction](#interaction) | 4 |
| [Voice](#voice) | 6 |
| [AutoMod](#automod) | 4 |
| [Scheduled events & stage](#scheduled-events--stage) | 8 |
| [Entitlements & subscriptions](#entitlements--subscriptions) | 6 |
| **Total** | **83** |

## Format-string spec

Several natives accept a Pawn callback **plus** a format string and trailing variadic arguments (for example `DCC_SendChannelMessage`, `DCC_CreateGuildChannel`, and every typed REST native). The format string has one specifier per variadic argument:

| Specifier | Meaning | Pawn type |
|---|---|---|
| `d` / `i` | integer | `cell` / enum |
| `f` | float | `Float:` |
| `b` | boolean | `bool:` |
| `s` | string | string literal / `name[]` |
| `a` | array | the **next** argument must be `d` (size) |
| `r` | reference | `&dest` (legacy callbacks only; not supported for REST callbacks) |

```pawn
forward OnPosted(channel, count, Float:duration);
public  OnPosted(channel, count, Float:duration) { /* ... */ }

DCC_SendChannelMessage(ch, "Done!", "OnPosted",
    "ddf", _:ch, 4, 1.25);
```

Pass an empty string as the callback name to skip the callback entirely. Typed REST callbacks run as `public MyCallback(status, const body[], <format arguments...>)` where `status` is the HTTP status code (0 = request never sent) and `body` is the raw JSON response; see [[Extended API]].

---

## Gateway lifecycle (4)

### `DCC_OnRawGatewayEvent`

Raw gateway events: opt-in via server.cfg "discord_raw_gateway_events 1" (default off).

```pawn
forward DCC_OnRawGatewayEvent(const event[], const payload[]);
```

✓ proven firing in live QA

### `DCC_OnReady`

Gateway session established (fresh identify; also after a non-resumable reconnect). application_id is "" only if Discord omitted it.

```pawn
forward DCC_OnReady(const session_id[], const resume_gateway_url[], const application_id[]);
```

✓ proven firing in live QA

### `DCC_OnResumed`

Gateway session resumed after a reconnect; no state was lost.

```pawn
forward DCC_OnResumed();
```

### `DCC_OnRateLimited`

Discord throttled one of our gateway send opcodes (e.g. 8 = Request Guild Members, 3 = presence, 4 = voice state).

```pawn
forward DCC_OnRateLimited(opcode, Float:retry_after, const guild_id[]);
```

---

## Guild (23)

### `DCC_OnGuildCreate`

Guild created event.

```pawn
forward DCC_OnGuildCreate(DCC_Guild:guild);
```

### `DCC_OnGuildUpdate`

Guild updated event.

```pawn
forward DCC_OnGuildUpdate(DCC_Guild:guild);
```

✓ proven firing in live QA

### `DCC_OnGuildDelete`

Guild deleted event.

```pawn
forward DCC_OnGuildDelete(DCC_Guild:guild);
```

### `DCC_OnGuildRoleCreate`

Guild role created event.

```pawn
forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
```

✓ proven firing in live QA

### `DCC_OnGuildRoleUpdate`

Guild role updated event.

```pawn
forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
```

✓ proven firing in live QA

### `DCC_OnGuildRoleDelete`

Guild role deleted event.

```pawn
forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);
```

✓ proven firing in live QA

### `DCC_OnGuildBanAdd`

Snowflake-string parameters ("" when Discord omits the id), so they also fire for guilds/users that are not in the object cache.

```pawn
forward DCC_OnGuildBanAdd(const guild_id[], const user_id[], const username[]);
```

### `DCC_OnGuildBanRemove`

Guild ban removed event.

```pawn
forward DCC_OnGuildBanRemove(const guild_id[], const user_id[], const username[]);
```

### `DCC_OnGuildIntegrationsUpdate`

Guild integrations updated event.

```pawn
forward DCC_OnGuildIntegrationsUpdate(const guild_id[]);
```

### `DCC_OnIntegrationCreate`

Integration created event.

```pawn
forward DCC_OnIntegrationCreate(const guild_id[], const integration_id[], const name[], const type[]);
```

### `DCC_OnIntegrationUpdate`

Integration updated event.

```pawn
forward DCC_OnIntegrationUpdate(const guild_id[], const integration_id[], const name[], const type[]);
```

### `DCC_OnIntegrationDelete`

Integration deleted event.

```pawn
forward DCC_OnIntegrationDelete(const guild_id[], const integration_id[], const application_id[]);
```

### `DCC_OnWebhooksUpdate`

Webhooks updated event.

```pawn
forward DCC_OnWebhooksUpdate(const guild_id[], const channel_id[]);
```

✓ proven firing in live QA

### `DCC_OnInviteCreate`

Invite created event.

```pawn
forward DCC_OnInviteCreate(const guild_id[], const channel_id[], const code[], const inviter_id[], max_age, max_uses, bool:temporary, uses);
```

✓ proven firing in live QA

### `DCC_OnInviteDelete`

Invite deleted event.

```pawn
forward DCC_OnInviteDelete(const guild_id[], const channel_id[], const code[]);
```

✓ proven firing in live QA

### `DCC_OnGuildAuditLogEntryCreate`

Guild audit log entry created event.

```pawn
forward DCC_OnGuildAuditLogEntryCreate(const guild_id[], const entry_id[], const user_id[], action_type, const target_id[], const reason[]);
```

✓ proven firing in live QA

### `DCC_OnGuildEmojisUpdate`

Guild emojis updated event.

```pawn
forward DCC_OnGuildEmojisUpdate(const guild_id[], emoji_count);
```

✓ proven firing in live QA

### `DCC_OnGuildStickersUpdate`

Guild stickers updated event.

```pawn
forward DCC_OnGuildStickersUpdate(const guild_id[], sticker_count);
```

✓ proven firing in live QA

### `DCC_OnGuildSoundboardSoundCreate`

A guild soundboard sound was created / updated. name is the sound's current name.

```pawn
forward DCC_OnGuildSoundboardSoundCreate(const guild_id[], const sound_id[], const name[]);
```

### `DCC_OnGuildSoundboardSoundUpdate`

Guild soundboard sound updated event.

```pawn
forward DCC_OnGuildSoundboardSoundUpdate(const guild_id[], const sound_id[], const name[]);
```

### `DCC_OnGuildSoundboardSoundDelete`

A guild soundboard sound was deleted (already evicted from the cache when this fires).

```pawn
forward DCC_OnGuildSoundboardSoundDelete(const guild_id[], const sound_id[]);
```

### `DCC_OnGuildSoundboardSoundsUpdate`

Discord pushed a guild's full sound set; the cache was replaced and now holds sound_count sounds.

```pawn
forward DCC_OnGuildSoundboardSoundsUpdate(const guild_id[], sound_count);
```

### `DCC_OnSoundboardSounds`

Answer to DCC_RequestSoundboardSounds for one guild; the cache was replaced and now holds sound_count sounds.

```pawn
forward DCC_OnSoundboardSounds(const guild_id[], sound_count);
```

✓ proven firing in live QA

---

## Channel & thread (9)

### `DCC_OnChannelCreate`

Channel created event.

```pawn
forward DCC_OnChannelCreate(DCC_Channel:channel);
```

✓ proven firing in live QA

### `DCC_OnChannelUpdate`

Channel updated event.

```pawn
forward DCC_OnChannelUpdate(DCC_Channel:channel);
```

✓ proven firing in live QA

### `DCC_OnChannelDelete`

Channel deleted event.

```pawn
forward DCC_OnChannelDelete(DCC_Channel:channel);
```

✓ proven firing in live QA

### `DCC_OnThreadCreate`

DCC_OnChannelCreate/Update/Delete already exist in the main include and also fire for forum/media/stage channels (check DCC_GetChannelType).

```pawn
forward DCC_OnThreadCreate(DCC_Channel:thread);
```

✓ proven firing in live QA

### `DCC_OnThreadUpdate`

Thread updated event.

```pawn
forward DCC_OnThreadUpdate(DCC_Channel:thread);
```

✓ proven firing in live QA

### `DCC_OnThreadDelete`

Thread deleted event.

```pawn
forward DCC_OnThreadDelete(DCC_Channel:thread);
```

✓ proven firing in live QA

### `DCC_OnThreadListSync`

After THREAD_LIST_SYNC: listed threads are cached, stale ones for the synced channels are pruned from the cache (no delete forwards).

```pawn
forward DCC_OnThreadListSync(DCC_Guild:guild, thread_count, member_count);
```

### `DCC_OnThreadMemberUpdate`

Thread is DCC_INVALID_CHANNEL when the thread is not cached; the user id is always delivered. flags is the thread-member flag field.

```pawn
forward DCC_OnThreadMemberUpdate(DCC_Channel:thread, const user_id[], flags);
```

✓ proven firing in live QA

### `DCC_OnThreadMembersUpdate`

Thread members updated event.

```pawn
forward DCC_OnThreadMembersUpdate(DCC_Channel:thread, member_count, added_count, removed_count);
```

✓ proven firing in live QA

---

## Message (11)

### `DCC_OnMessageCreate`

Message created event.

```pawn
forward DCC_OnMessageCreate(DCC_Message:message);
```

✓ proven firing in live QA

### `DCC_OnMessageDelete`

Message deleted event.

```pawn
forward DCC_OnMessageDelete(DCC_Message:message);
```

✓ proven firing in live QA

### `DCC_OnMessageReaction`

Fires on message reaction.

```pawn
forward DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
```

✓ proven firing in live QA

### `DCC_OnMessageUpdate`

A message was edited (or its embeds resolved).

```pawn
forward DCC_OnMessageUpdate(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
```

✓ proven firing in live QA

### `DCC_OnMessageDeleteBulk`

Messages were bulk-deleted. message_ids holds `count` ids.

```pawn
forward DCC_OnMessageDeleteBulk(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const message_ids[][DCC_ID_SIZE], count);
```

✓ proven firing in live QA

### `DCC_OnChannelPinsUpdate`

A message was pinned or unpinned in a channel. last_pin_timestamp is the ISO8601 time of the newest pin, or "" when the last pin was removed.

```pawn
forward DCC_OnChannelPinsUpdate(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const last_pin_timestamp[]);
```

✓ proven firing in live QA

### `DCC_OnMessagePollVoteAdd`

A user voted / removed a vote on a poll. answer_id is the 1-based answer index.

```pawn
forward DCC_OnMessagePollVoteAdd(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
```

### `DCC_OnMessagePollVoteRemove`

Message poll vote removed event.

```pawn
forward DCC_OnMessagePollVoteRemove(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
```

### `DCC_OnTypingStart`

A user started typing. timestamp is unix seconds.

```pawn
forward DCC_OnTypingStart(DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const channel_id[], const guild_id[], const user_id[], timestamp);
```

✓ proven firing in live QA

### `DCC_OnMessageDeleteEx`

DCC_OnMessageDeleteEx and DCC_OnMessageReactionEx fire for EVERY MESSAGE_DELETE / MESSAGE_REACTION_* dispatch, cached or not: snowflake strings are always passed ("" for absent ids, e.g.

```pawn
forward DCC_OnMessageDeleteEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
```

✓ proven firing in live QA

### `DCC_OnMessageReactionEx`

Fires on message reaction ex.

```pawn
forward DCC_OnMessageReactionEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type, const message_id[], const channel_id[], const guild_id[], const user_id[], const emoji_id[], const emoji_name[], bool:burst, reaction_kind);
```

✓ proven firing in live QA

---

## Member & presence (8)

### `DCC_OnUserUpdate`

User updated event.

```pawn
forward DCC_OnUserUpdate(DCC_User:user);
```

### `DCC_OnGuildMemberAdd`

Guild member added event.

```pawn
forward DCC_OnGuildMemberAdd(DCC_Guild:guild, DCC_User:user);
```

### `DCC_OnGuildMemberUpdate`

Guild member updated event.

```pawn
forward DCC_OnGuildMemberUpdate(DCC_Guild:guild, DCC_User:user);
```

✓ proven firing in live QA

### `DCC_OnGuildMemberVoiceUpdate`

Guild member voice updated event.

```pawn
forward DCC_OnGuildMemberVoiceUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
```

✓ proven firing in live QA

### `DCC_OnGuildMemberRemove`

Guild member removed event.

```pawn
forward DCC_OnGuildMemberRemove(DCC_Guild:guild, DCC_User:user);
```

### `DCC_OnPresenceUpdate`

Full presence; DCC_OnGuildMemberUpdate still fires from PRESENCE_UPDATE as before. activities_json/client_status_json are compact JSON ("[]"/"{}" when absent, truncated at 8 KiB).

```pawn
forward DCC_OnPresenceUpdate(DCC_Guild:guild, DCC_User:user, const guild_id[], const user_id[], const status[], const activities_json[], const client_status_json[]);
```

### `DCC_OnGuildMembersChunk`

One chunk of a guild-members answer (opcode 8, including the plugin's internal full sync, whose nonce is "").

```pawn
forward DCC_OnGuildMembersChunk(const guild_id[], chunk_index, chunk_count, const nonce[], member_count);
```

✓ proven firing in live QA

### `DCC_OnGuildMembersChunkEx`

GUILD_MEMBERS_CHUNK with counts: DCC_OnGuildMembersChunk keeps firing first, unchanged; this one fires after it with presence_count (presence objects in the chunk, 0 unless presences were requested) and not_found_count …

```pawn
forward DCC_OnGuildMembersChunkEx(const guild_id[], chunk_index, chunk_count, const nonce[], member_count, presence_count, not_found_count);
```

✓ proven firing in live QA

---

## Interaction (4)

### `DCC_OnInteraction`

Fires on interaction.

```pawn
forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user, DCC_InteractionType:type, const custom_id[]);
```

### `DCC_OnAutocomplete`

Autocomplete request for an application command option marked "autocomplete":true.

```pawn
forward DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user, const command_name[]);
```

### `DCC_OnApplicationCommandPermissionsUpdate`

A guild's permission overwrites for one command changed. permissions_json is the new overwrite array: [{"id":"<snowflake>","type":1,"permission":true}, ...].

```pawn
forward DCC_OnApplicationCommandPermissionsUpdate(const command_id[], const guild_id[], const permissions_json[]);
```

### `DCC_OnInteractionCreate`

Fired for EVERY interaction (types 2 command, 3 component, 4 autocomplete, 5 modal submit) before the type-specific forward/callback. command_name holds the command name for types 2/4 and the custom_id for types 3/5.

```pawn
forward DCC_OnInteractionCreate(DCC_Interaction:interaction, DCC_User:user, type, const command_name[]);
```

---

## Voice (6)

### `DCC_OnVoiceStateUpdate`

Full voice state for a guild member; the older DCC_OnGuildMemberVoiceUpdate (channel only) keeps firing first. Pawn ids are 0 when the object is not cached; the snowflake strings always carry the real ids.

```pawn
forward DCC_OnVoiceStateUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel, const guild_id[], const user_id[], const channel_id[], bool:mute, bool:deaf, bool:self_mute, bool:self_deaf, bool:self_stream, bool:self_video, bool:suppress, const request_to_speak_timestamp[], const session_id[]);
```

✓ proven firing in live QA

### `DCC_OnChannelInfo`

Answer to DCC_RequestChannelInfo. channels_json is a JSON array like [{"id":"...","status":"...","voice_start_time":123}] (fields depend on what was requested); parse it with the DCC_Json* helpers.

```pawn
forward DCC_OnChannelInfo(const guild_id[], const channels_json[]);
```

✓ proven firing in live QA

### `DCC_OnVoiceServerUpdate`

Voice dispatch (signalling only: with DCC_UpdateVoiceState op 4 this is the whole voice surface; there is no voice gateway/UDP/ Opus transport, so these alone cannot play or receive audio).

```pawn
forward DCC_OnVoiceServerUpdate(const guild_id[], const endpoint[], const token[]);
```

✓ proven firing in live QA

### `DCC_OnVoiceChannelEffectSend`

Emoji reaction / soundboard sound in a voice channel the bot is connected to. emoji_id "" = unicode emoji (emoji_name is the character) or none; animation_type/animation_id -1 and sound_volume -1.0 when absent; sound_id …

```pawn
forward DCC_OnVoiceChannelEffectSend(const guild_id[], const channel_id[], const user_id[], const emoji_id[], const emoji_name[], bool:emoji_animated, animation_type, animation_id, const sound_id[], Float:sound_volume);
```

### `DCC_OnVoiceChannelStatusUpdate`

Status "" = cleared.

```pawn
forward DCC_OnVoiceChannelStatusUpdate(const guild_id[], const channel_id[], const status[]);
```

✓ proven firing in live QA

### `DCC_OnVoiceChannelStartTimeUpdate`

Voice_start_time as text (unix seconds or ISO8601, as sent); "" = voice session ended.

```pawn
forward DCC_OnVoiceChannelStartTimeUpdate(const guild_id[], const channel_id[], const voice_start_time[]);
```

---

## AutoMod (4)

### `DCC_OnAutoModerationRuleCreate`

An auto-moderation rule was created/updated/deleted.

```pawn
forward DCC_OnAutoModerationRuleCreate(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
```

✓ proven firing in live QA

### `DCC_OnAutoModerationRuleUpdate`

Auto moderation rule updated event.

```pawn
forward DCC_OnAutoModerationRuleUpdate(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
```

✓ proven firing in live QA

### `DCC_OnAutoModerationRuleDelete`

Auto moderation rule deleted event.

```pawn
forward DCC_OnAutoModerationRuleDelete(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
```

✓ proven firing in live QA

### `DCC_OnAutoModerationActionExecution`

A rule triggered and an action executed. channel_id/message_id are "" for member-profile triggers (and message_id is "" when the message was blocked before posting); alert_system_message_id is set for …

```pawn
forward DCC_OnAutoModerationActionExecution(const guild_id[], const rule_id[], rule_trigger_type, const user_id[], const channel_id[], const message_id[], const alert_system_message_id[], const content[], const matched_keyword[], const matched_content[], action_type);
```

---

## Scheduled events & stage (8)

### `DCC_OnStageInstanceCreate`

Stage instance created event.

```pawn
forward DCC_OnStageInstanceCreate(DCC_Channel:channel, const topic[], privacy_level);
```

### `DCC_OnStageInstanceUpdate`

Stage instance updated event.

```pawn
forward DCC_OnStageInstanceUpdate(DCC_Channel:channel, const topic[], privacy_level);
```

### `DCC_OnStageInstanceDelete`

Stage instance deleted event.

```pawn
forward DCC_OnStageInstanceDelete(DCC_Channel:channel, const topic[], privacy_level);
```

### `DCC_OnGuildScheduledEventCreate`

A guild scheduled event was created/updated/deleted. channel_id is "" for EXTERNAL events, creator_id may be "" for very old events, scheduled_end_time "" when unset, user_count -1 when Discord did not include it.

```pawn
forward DCC_OnGuildScheduledEventCreate(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
```

✓ proven firing in live QA

### `DCC_OnGuildScheduledEventUpdate`

Guild scheduled event updated event.

```pawn
forward DCC_OnGuildScheduledEventUpdate(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
```

✓ proven firing in live QA

### `DCC_OnGuildScheduledEventDelete`

Guild scheduled event deleted event.

```pawn
forward DCC_OnGuildScheduledEventDelete(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
```

✓ proven firing in live QA

### `DCC_OnGuildScheduledEventUserAdd`

A user subscribed/unsubscribed ("interested") to an event.

```pawn
forward DCC_OnGuildScheduledEventUserAdd(const guild_id[], const event_id[], const user_id[]);
```

### `DCC_OnGuildScheduledEventUserRemove`

Guild scheduled event user removed event.

```pawn
forward DCC_OnGuildScheduledEventUserRemove(const guild_id[], const event_id[], const user_id[]);
```

---

## Entitlements & subscriptions (6)

### `DCC_OnEntitlementCreate`

An entitlement was created/updated/deleted (purchase, gift, test entitlement, subscription change, ...).

```pawn
forward DCC_OnEntitlementCreate(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
```

### `DCC_OnEntitlementUpdate`

Entitlement updated event.

```pawn
forward DCC_OnEntitlementUpdate(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
```

### `DCC_OnEntitlementDelete`

Entitlement deleted event.

```pawn
forward DCC_OnEntitlementDelete(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
```

### `DCC_OnSubscriptionCreate`

A subscription was created/updated/deleted. sku_ids and entitlement_ids are comma-separated snowflakes ("" when empty); canceled_at is ISO8601 or "".

```pawn
forward DCC_OnSubscriptionCreate(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
```

### `DCC_OnSubscriptionUpdate`

Subscription updated event.

```pawn
forward DCC_OnSubscriptionUpdate(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
```

### `DCC_OnSubscriptionDelete`

Subscription deleted event.

```pawn
forward DCC_OnSubscriptionDelete(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
```
