# Callbacks

Every event the connector forwards to your gamemode is listed here (**81 forwards** as of wave C; the grouped signature list at the end is complete). Add the corresponding `public` function to start receiving it. The plugin uses `amx_FindPublic` so the callback is recognised automatically as long as the signature matches.

* [Format-string spec](#format-string-spec) — for variadic callback arguments.
* [Channel events](#channel-events)
* [Message events](#message-events)
* [Reaction events](#reaction-events)
* [User events](#user-events)
* [Guild events](#guild-events)
* [Member events](#member-events)
* [Role events](#role-events)
* [Interaction events](#interaction-events)

---

## Format-string spec

Several natives accept a Pawn callback **plus** a format string and trailing variadic arguments (`DCC_SendChannelMessage`, `DCC_SendChannelMessageEx`, `DCC_SendChannelEmbedMessage`, `DCC_CacheChannelMessage`, `DCC_CreateGuildChannel`, `DCC_CreateGuildRole`, `DCC_CreatePrivateChannel`).

The format string has one specifier per variadic argument:

| Specifier | Meaning  | Pawn type        |
|-----------|----------|------------------|
| `d` / `i` | integer  | `cell` / enum    |
| `f`       | float    | `Float:`         |
| `b`       | boolean  | `bool:`          |
| `s`       | string   | string literal / `name[]` |
| `a`       | array    | the **next** argument must be `d` (size) |
| `r`       | reference| `&dest`          |

Example:

```pawn
forward OnPosted(channel, count, Float:duration);
public  OnPosted(channel, count, Float:duration) { /* ... */ }

DCC_SendChannelMessage(ch, "Done!", "OnPosted",
    "ddf", _:ch, 4, 1.25);
```

Pass an empty string as the callback name to skip the callback entirely.

---

## Channel events

```pawn
forward DCC_OnChannelCreate(DCC_Channel:channel);
forward DCC_OnChannelUpdate(DCC_Channel:channel);
forward DCC_OnChannelDelete(DCC_Channel:channel);
```

| Callback                | Fires when                                                |
|-------------------------|-----------------------------------------------------------|
| `DCC_OnChannelCreate`   | A new channel becomes visible to the bot.                 |
| `DCC_OnChannelUpdate`   | A channel's name, topic, NSFW flag, position or parent changes. |
| `DCC_OnChannelDelete`   | A channel is deleted (or the bot loses access).           |

After `DCC_OnChannelDelete`, the `DCC_Channel:` handle is invalidated.

---

## Message events

```pawn
forward DCC_OnMessageCreate(DCC_Message:message);
forward DCC_OnMessageDelete(DCC_Message:message);
```

`DCC_OnMessageCreate` covers every message the bot can see — guild messages, DMs, even messages from other bots. Filter early:

```pawn
public DCC_OnMessageCreate(DCC_Message:message)
{
    new DCC_User:author;
    DCC_GetMessageAuthor(message, author);

    new bool:is_bot;
    DCC_IsUserBot(author, is_bot);
    if (is_bot) return 1;

    /* ... */
    return 1;
}
```

The `DCC_Message:` handle is freed automatically after the callback returns unless you call `DCC_SetMessagePersistent(message, true)` — see [[Messages#persistence-and-caching]].

---

## Reaction events

```pawn
forward DCC_OnMessageReaction(DCC_Message:message,
                              DCC_User:reaction_user,
                              DCC_Emoji:emoji,
                              DCC_MessageReactionType:reaction_type);
```

`reaction_type`:

| Constant                | Fires when                                                       |
|-------------------------|-----------------------------------------------------------------|
| `REACTION_ADD`          | A user reacted.                                                 |
| `REACTION_REMOVE`       | A user un-reacted.                                              |
| `REACTION_REMOVE_ALL`   | Someone wiped all reactions on a message.                       |
| `REACTION_REMOVE_EMOJI` | A bot removed every instance of one specific emoji on a message.|

For `REMOVE_ALL`, `reaction_user` and `emoji` are invalid. For `REMOVE_EMOJI`, only `reaction_user` is invalid. The emoji handle is freed after the callback returns — copy out what you need.

---

## User events

```pawn
forward DCC_OnUserUpdate(DCC_User:user);
```

Fires whenever a cached user's username, discriminator or avatar changes.

---

## Guild events

```pawn
forward DCC_OnGuildCreate(DCC_Guild:guild);
forward DCC_OnGuildUpdate(DCC_Guild:guild);
forward DCC_OnGuildDelete(DCC_Guild:guild);
```

`DCC_OnGuildCreate` fires:

* once for each guild during startup, after the bot syncs it; and
* whenever the bot is invited to a new guild.

`DCC_OnGuildUpdate` fires for renames and other guild-level changes. `DCC_OnGuildDelete` fires when the bot is removed or the guild is deleted.

---

## Member events

```pawn
forward DCC_OnGuildMemberAdd        (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberUpdate     (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberRemove     (DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberVoiceUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
```

| Callback                          | Fires when                                                |
|-----------------------------------|-----------------------------------------------------------|
| `DCC_OnGuildMemberAdd`            | A user joins the guild.                                   |
| `DCC_OnGuildMemberUpdate`         | A member's nickname, role list, or status changes.        |
| `DCC_OnGuildMemberRemove`         | A user leaves, is kicked, or is banned.                   |
| `DCC_OnGuildMemberVoiceUpdate`    | A user joins / leaves / moves between voice channels.     |

`DCC_OnGuildMemberAdd` and `DCC_OnGuildMemberUpdate` require the **Server Members Intent** to be enabled in the Discord Developer Portal. `DCC_OnGuildMemberUpdate` also relies on the **Presence Intent** for the status fields.

`DCC_OnGuildMemberVoiceUpdate` reports `channel = DCC_INVALID_CHANNEL` when the user disconnects entirely.

---

## Role events

```pawn
forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);
```

Mirror events for role lifecycle. After `DCC_OnGuildRoleDelete` the handle is invalidated.

---

## Interaction events

```pawn
forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                          DCC_InteractionType:type, const custom_id[]);
```

Fires once per slash command, button click, select-menu pick, or modal submission. The interaction handle is valid until the callback returns; use one of the responder natives (see [[Interactions]]) before then.

For slash commands the dedicated callback you specified in `DCC_CreateCommand` is also invoked, alongside the generic `DCC_OnInteraction`. Use whichever fits your code structure better.

---

## All 81 forwards, grouped by domain
Signatures exactly as declared in `discord-connector.inc`. `DCC_OnRawGatewayEvent` only fires with `discord_raw_gateway_events 1` in `server.cfg`, and the `token` in `DCC_OnVoiceServerUpdate` is `""` unless `discord_expose_voice_token 1` is set (see [[Extended API]]). Note the message forward is `DCC_OnMessageCreate`.

### Core / handle-based (19)

```pawn
forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user, DCC_InteractionType:type, const custom_id[]);
forward DCC_OnRawGatewayEvent(const event[], const payload[]);
forward DCC_OnChannelCreate(DCC_Channel:channel);
forward DCC_OnChannelUpdate(DCC_Channel:channel);
forward DCC_OnChannelDelete(DCC_Channel:channel);
forward DCC_OnMessageCreate(DCC_Message:message);
forward DCC_OnMessageDelete(DCC_Message:message);
forward DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
forward DCC_OnUserUpdate(DCC_User:user);
forward DCC_OnGuildCreate(DCC_Guild:guild);
forward DCC_OnGuildUpdate(DCC_Guild:guild);
forward DCC_OnGuildDelete(DCC_Guild:guild);
forward DCC_OnGuildMemberAdd(DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberUpdate(DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildMemberVoiceUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
forward DCC_OnGuildMemberRemove(DCC_Guild:guild, DCC_User:user);
forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);
```

### Message (8)

```pawn
forward DCC_OnMessageUpdate(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
forward DCC_OnMessageDeleteBulk(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const message_ids[][DCC_ID_SIZE], count);
forward DCC_OnChannelPinsUpdate(DCC_Channel:channel, DCC_Guild:guild, const channel_id[], const guild_id[], const last_pin_timestamp[]);
forward DCC_OnMessagePollVoteAdd(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
forward DCC_OnMessagePollVoteRemove(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const message_id[], const channel_id[], const guild_id[], const user_id[], answer_id);
forward DCC_OnTypingStart(DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, const channel_id[], const guild_id[], const user_id[], timestamp);
forward DCC_OnMessageDeleteEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, const message_id[], const channel_id[], const guild_id[]);
forward DCC_OnMessageReactionEx(DCC_Message:message, DCC_Channel:channel, DCC_Guild:guild, DCC_User:user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type, const message_id[], const channel_id[], const guild_id[], const user_id[], const emoji_id[], const emoji_name[], bool:burst, reaction_kind);
```

### Guild (16)

```pawn
forward DCC_OnGuildBanAdd(const guild_id[], const user_id[], const username[]);
forward DCC_OnGuildBanRemove(const guild_id[], const user_id[], const username[]);
forward DCC_OnGuildIntegrationsUpdate(const guild_id[]);
forward DCC_OnIntegrationCreate(const guild_id[], const integration_id[], const name[], const type[]);
forward DCC_OnIntegrationUpdate(const guild_id[], const integration_id[], const name[], const type[]);
forward DCC_OnIntegrationDelete(const guild_id[], const integration_id[], const application_id[]);
forward DCC_OnWebhooksUpdate(const guild_id[], const channel_id[]);
forward DCC_OnInviteCreate(const guild_id[], const channel_id[], const code[], const inviter_id[], max_age, max_uses, bool:temporary, uses);
forward DCC_OnInviteDelete(const guild_id[], const channel_id[], const code[]);
forward DCC_OnGuildAuditLogEntryCreate(const guild_id[], const entry_id[], const user_id[], action_type, const target_id[], const reason[]);
forward DCC_OnGuildEmojisUpdate(const guild_id[], emoji_count);
forward DCC_OnGuildStickersUpdate(const guild_id[], sticker_count);
forward DCC_OnVoiceServerUpdate(const guild_id[], const endpoint[], const token[]);
forward DCC_OnVoiceChannelEffectSend(const guild_id[], const channel_id[], const user_id[], const emoji_id[], const emoji_name[], bool:emoji_animated, animation_type, animation_id, const sound_id[], Float:sound_volume);
forward DCC_OnVoiceChannelStatusUpdate(const guild_id[], const channel_id[], const status[]);
forward DCC_OnVoiceChannelStartTimeUpdate(const guild_id[], const channel_id[], const voice_start_time[]);
```

### Channel (9)

```pawn
forward DCC_OnThreadCreate(DCC_Channel:thread);
forward DCC_OnThreadUpdate(DCC_Channel:thread);
forward DCC_OnThreadDelete(DCC_Channel:thread);
forward DCC_OnThreadListSync(DCC_Guild:guild, thread_count, member_count);
forward DCC_OnThreadMemberUpdate(DCC_Channel:thread, const user_id[], flags);
forward DCC_OnThreadMembersUpdate(DCC_Channel:thread, member_count, added_count, removed_count);
forward DCC_OnStageInstanceCreate(DCC_Channel:channel, const topic[], privacy_level);
forward DCC_OnStageInstanceUpdate(DCC_Channel:channel, const topic[], privacy_level);
forward DCC_OnStageInstanceDelete(DCC_Channel:channel, const topic[], privacy_level);
```

### Member / user / role (2)

```pawn
forward DCC_OnVoiceStateUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel, const guild_id[], const user_id[], const channel_id[], bool:mute, bool:deaf, bool:self_mute, bool:self_deaf, bool:self_stream, bool:self_video, bool:suppress, const request_to_speak_timestamp[], const session_id[]);
forward DCC_OnPresenceUpdate(DCC_Guild:guild, DCC_User:user, const guild_id[], const user_id[], const status[], const activities_json[], const client_status_json[]);
```

### Emoji / sticker / soundboard (6)

```pawn
forward DCC_OnGuildSoundboardSoundCreate(const guild_id[], const sound_id[], const name[]);
forward DCC_OnGuildSoundboardSoundUpdate(const guild_id[], const sound_id[], const name[]);
forward DCC_OnGuildSoundboardSoundDelete(const guild_id[], const sound_id[]);
forward DCC_OnGuildSoundboardSoundsUpdate(const guild_id[], sound_count);
forward DCC_OnSoundboardSounds(const guild_id[], sound_count);
forward DCC_OnChannelInfo(const guild_id[], const channels_json[]);
```

### Interaction / application command (6)

```pawn
forward DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user, const command_name[]);
forward DCC_OnApplicationCommandPermissionsUpdate(const command_id[], const guild_id[], const permissions_json[]);
forward DCC_OnReady(const session_id[], const resume_gateway_url[], const application_id[]);
forward DCC_OnResumed();
forward DCC_OnRateLimited(opcode, Float:retry_after, const guild_id[]);
forward DCC_OnGuildMembersChunk(const guild_id[], chunk_index, chunk_count, const nonce[], member_count);
```

### AutoMod / scheduled events / application & lobby (15)

```pawn
forward DCC_OnAutoModerationRuleCreate(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
forward DCC_OnAutoModerationRuleUpdate(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
forward DCC_OnAutoModerationRuleDelete(const guild_id[], const rule_id[], const name[], event_type, trigger_type, bool:enabled, const creator_id[]);
forward DCC_OnAutoModerationActionExecution(const guild_id[], const rule_id[], rule_trigger_type, const user_id[], const channel_id[], const message_id[], const alert_system_message_id[], const content[], const matched_keyword[], const matched_content[], action_type);
forward DCC_OnGuildScheduledEventCreate(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
forward DCC_OnGuildScheduledEventUpdate(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
forward DCC_OnGuildScheduledEventDelete(const guild_id[], const event_id[], const channel_id[], const creator_id[], const name[], entity_type, status, const scheduled_start_time[], const scheduled_end_time[], user_count);
forward DCC_OnGuildScheduledEventUserAdd(const guild_id[], const event_id[], const user_id[]);
forward DCC_OnGuildScheduledEventUserRemove(const guild_id[], const event_id[], const user_id[]);
forward DCC_OnEntitlementCreate(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
forward DCC_OnEntitlementUpdate(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
forward DCC_OnEntitlementDelete(const entitlement_id[], const sku_id[], const application_id[], const user_id[], const guild_id[], type, bool:deleted, bool:consumed, const starts_at[], const ends_at[]);
forward DCC_OnSubscriptionCreate(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
forward DCC_OnSubscriptionUpdate(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
forward DCC_OnSubscriptionDelete(const subscription_id[], const user_id[], const sku_ids[], const entitlement_ids[], status, const current_period_start[], const current_period_end[], const canceled_at[]);
```
