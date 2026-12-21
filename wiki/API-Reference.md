# API Reference

Every native exported by `discord-connector.inc` (**562 natives, 81 forwards** as of wave C), grouped by category and accompanied by its full Pawn signature. The first sections are the original handle-based surface; the typed REST domains follow at the end (see [[Extended API]] for conventions). The shipped `.inc` is authoritative. Coverage percentages live only in `docs/API-COVERAGE.md` in the repository.

* [Channels](#channels)
* [Messages](#messages)
* [Users](#users)
* [Roles](#roles)
* [Guilds](#guilds)
* [Bot](#bot)
* [Misc](#misc)
* [Embeds](#embeds)
* [Emojis](#emojis)
* [Reactions](#reactions)
* [Slash Commands](#slash-commands)
* [Components](#components)
* [Modals](#modals)
* [Interactions](#interactions)

---

## Channels

See [[Channels]].

```pawn
DCC_Channel:DCC_FindChannelByName(const channel_name[]);
DCC_Channel:DCC_FindChannelById  (const channel_id[]);

DCC_GetChannelId            (DCC_Channel:channel, dest[DCC_ID_SIZE], max_size = sizeof dest);
DCC_GetChannelType          (DCC_Channel:channel, &DCC_ChannelType:type);
DCC_GetChannelGuild         (DCC_Channel:channel, &DCC_Guild:guild);
DCC_GetChannelName          (DCC_Channel:channel, dest[], max_size = sizeof dest);
DCC_GetChannelTopic         (DCC_Channel:channel, dest[], max_size = sizeof dest);
DCC_GetChannelPosition      (DCC_Channel:channel, &position);
DCC_IsChannelNsfw           (DCC_Channel:channel, &bool:is_nsfw);
DCC_GetChannelParentCategory(DCC_Channel:channel, &DCC_Channel:category);

DCC_SendChannelMessage     (DCC_Channel:channel, const message[],
                            const callback[]="", const format[]="", {Float,_}:...);
DCC_SendChannelMessageEx   (DCC_Channel:channel, const message[],
                            DCC_Embed:embed, DCC_ActionRow:rows[], rows_size,
                            const callback[]="", const format[]="", {Float,_}:...);

DCC_SetChannelName          (DCC_Channel:channel, const name[]);
DCC_SetChannelTopic         (DCC_Channel:channel, const topic[]);
DCC_SetChannelPosition      (DCC_Channel:channel, position);
DCC_SetChannelNsfw          (DCC_Channel:channel, bool:is_nsfw);
DCC_SetChannelParentCategory(DCC_Channel:channel, DCC_Channel:parent_category);
DCC_DeleteChannel           (DCC_Channel:channel);
```

---

## Messages

See [[Messages]].

```pawn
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

DCC_DeleteMessage            (DCC_Message:message);
DCC_Message:DCC_GetCreatedMessage();
DCC_DeleteInternalMessage    (DCC_Message:message);
DCC_EditMessage              (DCC_Message:message, const content[],
                              DCC_Embed:embed = DCC_Embed:0);
DCC_SetMessagePersistent     (DCC_Message:message, bool:persistent);
DCC_CacheChannelMessage      (const channel_id[DCC_ID_SIZE],
                              const message_id[DCC_ID_SIZE],
                              const callback[] = "",
                              const format[]   = "", {Float,_}:...);
```

---

## Users

See [[Users]].

```pawn
DCC_User:DCC_FindUserByName(const user_name[], const user_discriminator[]);
DCC_User:DCC_FindUserById  (const user_id[]);

DCC_GetUserName        (DCC_User:user, dest[DCC_USERNAME_SIZE], max_size = sizeof dest);
DCC_GetUserId          (DCC_User:user, dest[DCC_ID_SIZE],       max_size = DCC_ID_SIZE);
DCC_GetUserDiscriminator(DCC_User:user, dest[],                  max_size = sizeof dest);
DCC_IsUserBot          (DCC_User:user, &bool:is_bot);
DCC_IsUserVerified     (DCC_User:user, &bool:is_verified);
```

---

## Roles

See [[Roles]].

```pawn
DCC_Role:DCC_FindRoleByName(DCC_Guild:guild, const role_name[]);
DCC_Role:DCC_FindRoleById  (const role_id[]);

DCC_GetRoleId         (DCC_Role:role, dest[DCC_ID_SIZE], max_size = sizeof dest);
DCC_GetRoleName       (DCC_Role:role, dest[],            max_size = sizeof dest);
DCC_GetRoleColor      (DCC_Role:role, &color);
DCC_GetRoleColour     (DCC_Role:role, &colour) = DCC_GetRoleColor;       // alias
DCC_GetRolePermissions(DCC_Role:role, &perm_high, &perm_low);
DCC_IsRoleHoist       (DCC_Role:role, &bool:is_hoist);
DCC_GetRolePosition   (DCC_Role:role, &position);
DCC_IsRoleMentionable (DCC_Role:role, &bool:is_mentionable);
```

---

## Guilds

See [[Guilds]].

```pawn
DCC_Guild:DCC_FindGuildByName(const guild_name[]);
DCC_Guild:DCC_FindGuildById  (const guild_id[]);
DCC_GetAllGuilds(DCC_Guild:dest[], max_size = sizeof dest);

DCC_GetGuildId     (DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
DCC_GetGuildName   (DCC_Guild:guild, dest[],            max_size = sizeof dest);
DCC_GetGuildOwnerId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
DCC_SetGuildName   (DCC_Guild:guild, const name[]);

// channels
DCC_GetGuildChannel       (DCC_Guild:guild, offset, &DCC_Channel:channel);
DCC_GetGuildChannelCount  (DCC_Guild:guild, &count);
DCC_CreateGuildChannel    (DCC_Guild:guild, const name[], DCC_ChannelType:type,
                           const callback[]="", const format[]="", {Float,_}:...);
DCC_Channel:DCC_GetCreatedGuildChannel();

// roles
DCC_GetGuildRole         (DCC_Guild:guild, offset, &DCC_Role:role);
DCC_GetGuildRoleCount    (DCC_Guild:guild, &count);
DCC_CreateGuildRole      (DCC_Guild:guild, const name[],
                          const callback[]="", const format[]="", {Float,_}:...);
DCC_Role:DCC_GetCreatedGuildRole();
DCC_DeleteGuildRole      (DCC_Guild:guild, DCC_Role:role);
DCC_SetGuildRoleName     (DCC_Guild:guild, DCC_Role:role, const name[]);
DCC_SetGuildRolePosition (DCC_Guild:guild, DCC_Role:role, position);
DCC_SetGuildRolePermissions(DCC_Guild:guild, DCC_Role:role, perm_high, perm_low);
DCC_SetGuildRoleColor    (DCC_Guild:guild, DCC_Role:role, color);
DCC_SetGuildRoleHoist    (DCC_Guild:guild, DCC_Role:role, bool:hoist);
DCC_SetGuildRoleMentionable(DCC_Guild:guild, DCC_Role:role, bool:mentionable);

// members
DCC_GetGuildMember           (DCC_Guild:guild, offset, &DCC_User:user);
DCC_GetGuildMemberCount      (DCC_Guild:guild, &count);
DCC_GetGuildMemberNickname   (DCC_Guild:guild, DCC_User:user, dest[DCC_NICKNAME_SIZE],
                              max_size = sizeof dest);
DCC_GetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, &DCC_Channel:channel);
DCC_GetGuildMemberRole       (DCC_Guild:guild, DCC_User:user, offset, &DCC_Role:role);
DCC_GetGuildMemberRoleCount  (DCC_Guild:guild, DCC_User:user, &count);
DCC_HasGuildMemberRole       (DCC_Guild:guild, DCC_User:user, DCC_Role:role, &bool:has_role);
DCC_GetGuildMemberStatus     (DCC_Guild:guild, DCC_User:user, &DCC_UserPresenceStatus:status);
DCC_SetGuildMemberNickname   (DCC_Guild:guild, DCC_User:user, const nickname[]);
DCC_SetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
DCC_AddGuildMemberRole       (DCC_Guild:guild, DCC_User:user, DCC_Role:role);
DCC_RemoveGuildMemberRole    (DCC_Guild:guild, DCC_User:user, DCC_Role:role);
DCC_RemoveGuildMember        (DCC_Guild:guild, DCC_User:user);
DCC_CreateGuildMemberBan     (DCC_Guild:guild, DCC_User:user, const reason[]="");
DCC_RemoveGuildMemberBan     (DCC_Guild:guild, DCC_User:user);
```

---

## Bot

See [[Bot]].

```pawn
DCC_BotPresenceStatus:DCC_GetBotPresenceStatus();
DCC_SetBotPresenceStatus(DCC_BotPresenceStatus:status);
DCC_SetBotActivity(const name[]);
DCC_ClearBotActivity();                                        // stock
DCC_TriggerBotTypingIndicator(DCC_Channel:channel);
DCC_SetBotNickname(DCC_Guild:guild, const nickname[]);
DCC_ClearBotNickname(DCC_Guild:guild);                         // stock
DCC_CreatePrivateChannel(DCC_User:user, const callback[],
                         const format[] = "", {Float,_}:...);
DCC_Channel:DCC_GetCreatedPrivateChannel();
```

---

## Misc

```pawn
DCC_EscapeMarkdown(const src[], dest[], max_size = sizeof dest);
```

Escapes Discord markdown so user-provided text echoed back is rendered literally.

---

## Embeds

See [[Embeds]].

```pawn
DCC_Embed:DCC_CreateEmbed(const title[]=""        , const description[]=""    ,
                          const url[]=""          , const timestamp[]=""      ,
                          color = 0,
                          const footer_text[]=""  , const footer_icon_url[]="",
                          const thumbnail_url[]="", const image_url[]="");
DCC_DeleteEmbed(DCC_Embed:embed);

DCC_SendChannelEmbedMessage(DCC_Channel:ch, DCC_Embed:embed, const message[]="",
                            const callback[]="", const format[]="", {Float,_}:...);

DCC_AddEmbedField     (DCC_Embed:embed, const name[], const value[], bool:inline = false);
DCC_SetEmbedTitle     (DCC_Embed:embed, const title[]);
DCC_SetEmbedDescription(DCC_Embed:embed, const description[]);
DCC_SetEmbedUrl       (DCC_Embed:embed, const url[]);
DCC_SetEmbedTimestamp (DCC_Embed:embed, const timestamp[]);
DCC_SetEmbedColor     (DCC_Embed:embed, color);
DCC_SetEmbedColour    (DCC_Embed:embed, colour) = DCC_SetEmbedColor;     // alias
DCC_SetEmbedFooter    (DCC_Embed:embed, const footer_text[], const footer_icon_url[]="");
DCC_SetEmbedThumbnail (DCC_Embed:embed, const thumbnail_url[]);
DCC_SetEmbedImage     (DCC_Embed:embed, const image_url[]);
```

---

## Emojis

See [[Emojis and Reactions]].

```pawn
DCC_Emoji:DCC_CreateEmoji(const name[DCC_EMOJI_NAME_SIZE],
                          const snowflake[DCC_ID_SIZE] = "");
DCC_DeleteEmoji(DCC_Emoji:emoji);
DCC_GetEmojiName(DCC_Emoji:emoji, dest[DCC_EMOJI_NAME_SIZE],
                 maxlen = DCC_EMOJI_NAME_SIZE);
```

---

## Reactions

```pawn
DCC_CreateReaction       (DCC_Message:message, DCC_Emoji:reaction_emoji);
DCC_DeleteMessageReaction(DCC_Message:message, DCC_Emoji:reaction_emoji = DCC_Emoji:0);
```

---

## Slash Commands

See [[Slash Commands]].

```pawn
DCC_Command:DCC_CreateCommand(const command_name[DCC_COMMAND_SIZE],
                              const description[DCC_COMMAND_DESCRIPTION_SIZE],
                              const callback[],
                              bool:allow_everyone = true,
                              DCC_Guild:guild = DCC_INVALID_GUILD);
DCC_DeleteCommand(DCC_Command:command);
DCC_Option:DCC_AddCommandOption(const name[], const description[],
                                DCC_CommandOptionType:type,
                                bool:required = true,
                                DCC_Option:parent_option = DCC_Option:0);
```

---

## Components

See [[Message Components]].

```pawn
DCC_Component:DCC_CreateButton(const text[], DCC_ButtonStyle:style,
                               const custom_id[], const url[]="",
                               bool:disabled = false,
                               DCC_Emoji:emoji = DCC_Emoji:0);
DCC_Component:DCC_CreateSelectMenu(DCC_ComponentType:type, const custom_id[],
                                   const placeholder[]="",
                                   min_values = 1, max_values = 1,
                                   bool:disabled = false);
bool:DCC_AddSelectMenuOption(DCC_Component:menu,
                             const label[], const value[],
                             const description[]="",
                             DCC_Emoji:emoji = DCC_Emoji:0,
                             bool:is_default = false);
DCC_Component:DCC_CreateTextInput(const custom_id[], DCC_TextInputStyle:style,
                                  const label[],
                                  min_length = -1, max_length = -1,
                                  bool:required = true,
                                  const value[] = "", const placeholder[] = "");
DCC_Component:DCC_CreateFileUpload(const custom_id[],
                                   min_values = 1, max_values = 1,
                                   bool:required = true);
DCC_ActionRow:DCC_CreateActionRow();
bool:DCC_AddComponentToActionRow(DCC_ActionRow:row, DCC_Component:component);
```

---

## Modals

See [[Modals]].

```pawn
DCC_Modal:DCC_CreateModal(const title[], const custom_id[]);
bool:DCC_AddModalInput(DCC_Modal:modal, const custom_id[], DCC_TextInputStyle:style,
                       const label[],
                       min_length = -1, max_length = -1, bool:required = true,
                       const value[] = "", const placeholder[] = "");
bool:DCC_AddModalComponent(DCC_Modal:modal, DCC_Component:component,
                           const label[] = "", const description[] = "");
DCC_SendInteractionModal(DCC_Interaction:interaction, DCC_Modal:modal);
```

---

## Interactions

See [[Interactions]].

```pawn
DCC_GetInteractionOptionCount(DCC_Interaction:i, &option_count);
DCC_GetInteractionOption     (DCC_Interaction:i, offset,
                              path[], value[], &DCC_CommandOptionType:type,
                              path_size = sizeof path,
                              value_size = sizeof value);
DCC_GetInteractionMentionCount(DCC_Interaction:i, &count);
DCC_GetInteractionMention     (DCC_Interaction:i, offset, &DCC_User:user);
DCC_GetInteractionContent     (DCC_Interaction:i, dest[], max_size = sizeof dest);
DCC_GetInteractionChannel     (DCC_Interaction:i, &DCC_Channel:channel);
DCC_GetInteractionGuild       (DCC_Interaction:i, &DCC_Guild:guild);

DCC_GetInteractionMenuCount(DCC_Interaction:i, &count);
DCC_GetInteractionMenuValue(DCC_Interaction:i, offset, dest[],
                            max_size = sizeof dest);

DCC_GetModalInputValue     (DCC_Interaction:i, const custom_id[],
                            dest[], max_size = sizeof dest);
DCC_GetModalSelectCount    (DCC_Interaction:i, const custom_id[], &count);
DCC_GetModalSelectValue    (DCC_Interaction:i, const custom_id[], offset,
                            dest[], max_size = sizeof dest);
DCC_GetModalAttachmentCount(DCC_Interaction:i, const custom_id[], &count);
DCC_GetModalAttachmentId   (DCC_Interaction:i, const custom_id[], offset,
                            dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
DCC_GetModalAttachmentUrl  (DCC_Interaction:i, const custom_id[], offset,
                            dest[], max_size = sizeof dest);

DCC_SendInteractionMessage(DCC_Interaction:i, const message[] = "", bool:ephemeral = false);
DCC_SendInteractionEmbed  (DCC_Interaction:i, DCC_Embed:embed,
                           const message[] = "", bool:ephemeral = false);
DCC_SendInteractionModal  (DCC_Interaction:i, DCC_Modal:modal);
```

---

## Typed REST domains (wave A–C)
Snowflake-id addressed, callback `(status, body[], args...)`. Conventions, generic REST/JSON, bearer-token natives, CDN builders and the new `server.cfg` keys: [[Extended API]].

### Message (32)

```pawn
bool:DCC_FetchMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchChannelMessages(const channel_id[], limit = 50, const before_id[] = "", const after_id[] = "", const around_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendMessageEx(const channel_id[], const content[], const reply_message_id[] = "", bool:fail_if_reply_missing = true, const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, bool:tts = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendMessageWithAttachment(const channel_id[], const content[], const file_path[], const filename[] = "", const content_type[] = "", const reply_message_id[] = "", const allowed_mentions_json[] = "", const sticker_ids[] = "", flags = 0, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreatePollMessage(const channel_id[], const question[], const answers[], const content[] = "", duration_hours = 24, bool:allow_multiselect = false, layout_type = DCC_POLL_LAYOUT_DEFAULT, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditMessageById(const channel_id[], const message_id[], const content[], bool:set_content = true, const embeds_json[] = "", const allowed_mentions_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteMessageById(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkDeleteMessages(const channel_id[], const message_ids[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CrosspostMessage(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_PinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UnpinMessage(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchChannelPins(const channel_id[], const before_timestamp[] = "", limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveOwnMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveUserMessageReaction(const channel_id[], const message_id[], const emoji[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveMessageEmojiReactions(const channel_id[], const message_id[], const emoji[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveAllMessageReactions(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchMessageReactions(const channel_id[], const message_id[], const emoji[], reaction_type = -1, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchPollAnswerVoters(const channel_id[], const message_id[], answer_id, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EndPoll(const channel_id[], const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetMessageType(DCC_Message:message, &type);
bool:DCC_IsMessagePinned(DCC_Message:message, &bool:is_pinned);
bool:DCC_GetMessageTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
bool:DCC_GetMessageEditedTimestamp(DCC_Message:message, dest[], max_size = sizeof dest);
bool:DCC_GetMessageFlags(DCC_Message:message, &flags);
bool:DCC_GetMessageAttachmentCount(DCC_Message:message, &count);
bool:DCC_GetMessageEmbedCount(DCC_Message:message, &count);
bool:DCC_HasMessagePoll(DCC_Message:message, &bool:has_poll);
bool:DCC_SendMessageFull(const channel_id[], const content[], const options_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditMessageFull(const channel_id[], const message_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SearchGuildMessagesEx(const guild_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildWidgetPng(const guild_id[], const style[], const file_path[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### Guild (101)

```pawn
bool:DCC_CreateGuild(const name[], const options_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuild(const guild_id[], bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuild(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuild(const guild_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildPreview(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildChannels(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildActiveThreads(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchCurrentUserGuilds(const before[] = "", const after[] = "", limit = 200, bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildBans(const guild_id[], limit = 1000, const before[] = "", const after[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildBan(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildBan(const guild_id[], const user_id[], delete_message_seconds = 0, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveGuildBan(const guild_id[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkBanGuildMembers(const guild_id[], const user_ids_json[], delete_message_seconds = 0, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildPruneCount(const guild_id[], days = 7, const include_roles[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BeginGuildPrune(const guild_id[], days = 7, bool:compute_prune_count = true, const include_roles[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildVanityUrl(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildWidget(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildWidget(const guild_id[], bool:enabled, const channel_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildWidgetJson(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildWelcomeScreen(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildWelcomeScreen(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildOnboarding(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildOnboarding(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildTemplate(const guild_id[], const name[], const description[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildTemplates(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildTemplate(const template_code[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildTemplate(const guild_id[], const template_code[], const name[], const description[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SyncGuildTemplate(const guild_id[], const template_code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildTemplate(const guild_id[], const template_code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildFromTemplate(const template_code[], const name[], const icon[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildIntegrations(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildIntegration(const guild_id[], const integration_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildAuditLog(const guild_id[], const user_id[] = "", action_type = -1, const before[] = "", limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildMfaLevel(const guild_id[], level, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildIncidentActions(const guild_id[], const invites_disabled_until[], const dms_disabled_until[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildInvites(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildVoiceRegions(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchVoiceRegions(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SearchGuildMessages(const guild_id[], const content[] = "", const author_id[] = "", const channel_id[] = "", limit = 25, offset = 0, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildMemberVerification(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildMemberVerification(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildMemberPermissions(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildRolePermissions(const guild_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetGuildWidgetJsonUrl(const guild_id[], dest[], max_size = sizeof dest);
bool:DCC_GetGuildWidgetPngUrl(const guild_id[], const style[] = "", dest[], max_size = sizeof dest);
bool:DCC_GetGuildDescription(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildIcon(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildBanner(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildVanityUrlCode(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildSystemChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetGuildVerificationLevel(DCC_Guild:guild, &level);
bool:DCC_GetGuildMfaLevel(DCC_Guild:guild, &level);
bool:DCC_GetGuildPremiumTier(DCC_Guild:guild, &tier);
bool:DCC_GetGuildCachedMemberCount(DCC_Guild:guild, &count);
bool:DCC_GetGuildEmojiCount(DCC_Guild:guild, &count);
bool:DCC_GetGuildStickerCount(DCC_Guild:guild, &count);
bool:DCC_GetGuildFeatureCount(DCC_Guild:guild, &count);
bool:DCC_GetGuildFeature(DCC_Guild:guild, offset, dest[], max_size = sizeof dest);
bool:DCC_IsGuildUserBanned(const guild_id[], const user_id[]);
bool:DCC_GetCachedGuildBanCount(const guild_id[], &count);
bool:DCC_GetCachedInviteCount(&count);
bool:DCC_GetCachedInviteGuild(const code[], dest[], max_size = sizeof dest);
bool:DCC_GetCachedInviteChannel(const code[], dest[], max_size = sizeof dest);
bool:DCC_GetGuildSplash(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildDiscoverySplash(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildPreferredLocale(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_GetGuildRulesChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetGuildPublicUpdatesChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetGuildAfkChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetGuildWidgetChannelId(DCC_Guild:guild, dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetGuildNsfwLevel(DCC_Guild:guild, &level);
bool:DCC_GetGuildExplicitContentFilter(DCC_Guild:guild, &level);
bool:DCC_GetGuildDefaultMessageNotifications(DCC_Guild:guild, &level);
bool:DCC_GetGuildAfkTimeout(DCC_Guild:guild, &timeout_seconds);
bool:DCC_GetGuildSystemChannelFlags(DCC_Guild:guild, &flags);
bool:DCC_GetGuildApproximateMemberCount(DCC_Guild:guild, &count);
bool:DCC_GetGuildApproximatePresenceCount(DCC_Guild:guild, &count);
bool:DCC_IsGuildWidgetEnabled(DCC_Guild:guild, &bool:enabled);
bool:DCC_IsGuildPremiumProgressBarEnabled(DCC_Guild:guild, &bool:enabled);
bool:DCC_GetGuildFeatures(DCC_Guild:guild, dest[], max_size = sizeof dest);
bool:DCC_HasGuildFeature(DCC_Guild:guild, const feature[]);
bool:DCC_GetGuildIconCdnUrl(const guild_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetGuildSplashCdnUrl(const guild_id[], const splash_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetGuildDiscoverySplashCdnUrl(const guild_id[], const discovery_splash_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetGuildBannerCdnUrl(const guild_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedGuildIconUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedGuildSplashUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedGuildDiscoverySplashUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedGuildBannerUrl(DCC_Guild:guild, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetEmojiCdnUrl(const emoji_id[], bool:animated = false, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetStickerCdnUrl(const sticker_id[], format_type = 1, size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetApplicationIconCdnUrl(const application_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetApplicationCoverCdnUrl(const application_id[], const cover_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetTeamIconCdnUrl(const team_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetAttachmentCdnUrl(const channel_id[], const attachment_id[], const filename[], const ex[] = "", const is[] = "", const hm[] = "", dest[], max_size = sizeof dest);
bool:DCC_GetCachedVoiceServerEndpoint(const guild_id[], dest[], max_size = sizeof dest);
bool:DCC_GetCachedVoiceChannelStatus(const channel_id[], dest[], max_size = sizeof dest);
bool:DCC_GetCachedVoiceChannelStartTime(const channel_id[], dest[], max_size = sizeof dest);
bool:DCC_GetCachedVoiceChannelId(const guild_id[], const user_id[], dest[DCC_ID_SIZE], max_size = sizeof dest);
bool:DCC_GetCachedVoiceStateFlags(const guild_id[], const user_id[], &flags);
bool:DCC_GetCachedVoiceRequestToSpeak(const guild_id[], const user_id[], dest[], max_size = sizeof dest);
```

### Channel (47)

```pawn
bool:DCC_FetchChannel(const channel_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyChannel(DCC_Channel:channel, const name[] = "", const topic[] = "", nsfw = -1, rate_limit_per_user = -1, const parent_id[] = "", position = -1, bitrate = -1, user_limit = -1, flags = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyThread(DCC_Channel:thread, const name[] = "", archived = -1, locked = -1, invitable = -1, auto_archive_duration = -1, rate_limit_per_user = -1, const applied_tags[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyForumChannel(DCC_Channel:channel, default_auto_archive_duration = -1, default_thread_rate_limit_per_user = -1, default_sort_order = -1, default_forum_layout = -1, const default_reaction_emoji_id[] = "", const default_reaction_emoji_name[] = "", const available_tags_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteChannelEx(DCC_Channel:channel, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_PutChannelPermissionOverwrite(DCC_Channel:channel, const overwrite_id[], DCC_PermissionOverwriteType:type, const allow[] = "0", const deny[] = "0", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteChannelPermissionOverwrite(DCC_Channel:channel, const overwrite_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetChannelInvites(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateChannelInvite(DCC_Channel:channel, max_age = 86400, max_uses = 0, bool:temporary = false, bool:unique = false, target_type = DCC_INVITE_TARGET_NONE, const target_user_id[] = "", const target_application_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FollowAnnouncementChannel(DCC_Channel:channel, DCC_Channel:webhook_channel, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_TriggerChannelTyping(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddGroupDmRecipient(DCC_Channel:channel, const user_id[], const access_token[] = "", const nick[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveGroupDmRecipient(DCC_Channel:channel, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildChannelPositions(DCC_Guild:guild, const positions[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SetVoiceChannelStatus(DCC_Channel:channel, const status[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateThreadFromMessage(DCC_Channel:channel, const message_id[], const name[], auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateThread(DCC_Channel:channel, const name[], DCC_ChannelType:type = PUBLIC_THREAD, auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY, invitable = -1, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateForumThread(DCC_Channel:channel, const name[], const message_content[], const applied_tags[] = "", auto_archive_duration = -1, rate_limit_per_user = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_JoinThread(DCC_Channel:thread, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_LeaveThread(DCC_Channel:thread, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddThreadMember(DCC_Channel:thread, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveThreadMember(DCC_Channel:thread, const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetThreadMember(DCC_Channel:thread, const user_id[], bool:with_member = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListThreadMembers(DCC_Channel:thread, bool:with_member = false, const after[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListPublicArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListPrivateArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListJoinedPrivateArchivedThreads(DCC_Channel:channel, const before[] = "", limit = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListActiveGuildThreads(DCC_Guild:guild, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateStageInstance(DCC_Channel:channel, const topic[], privacy_level = DCC_STAGE_PRIVACY_GUILD_ONLY, bool:send_start_notification = false, const guild_scheduled_event_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetStageInstance(DCC_Channel:channel, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyStageInstance(DCC_Channel:channel, const topic[] = "", privacy_level = -1, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteStageInstance(DCC_Channel:channel, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
DCC_Channel:DCC_GetCreatedChannel();
DCC_GetChannelBitrate(DCC_Channel:channel, &bitrate);
DCC_GetChannelUserLimit(DCC_Channel:channel, &user_limit);
DCC_GetChannelRateLimitPerUser(DCC_Channel:channel, &rate_limit);
DCC_GetChannelFlags(DCC_Channel:channel, &flags);
DCC_IsChannelArchived(DCC_Channel:thread, &bool:is_archived);
DCC_IsChannelLocked(DCC_Channel:thread, &bool:is_locked);
DCC_GetChannelOwnerId(DCC_Channel:channel, dest[], max_size = sizeof dest);
DCC_GetChannelParentId(DCC_Channel:channel, dest[], max_size = sizeof dest);
DCC_GetStageInstanceTopic(DCC_Channel:channel, dest[], max_size = sizeof dest);
DCC_GetStageInstancePrivacyLevel(DCC_Channel:channel, &privacy_level);
bool:DCC_CreateGuildChannelEx(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyChannelEx(const channel_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchChannelMemberPermissions(const channel_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchChannelRolePermissions(const channel_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

### Member / user / role (70)

```pawn
bool:DCC_FetchGuildMember(const guild_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListGuildMembers(const guild_id[], limit = 100, const after_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...); // limit 1..1000, after_id = page cursor
bool:DCC_SearchGuildMembers(const guild_id[], const query[], limit = 25, const callback[] = "", const format[] = "", {Float, _}:...); // limit 1..1000
bool:DCC_AddGuildMember(const guild_id[], const user_id[], const access_token[], const options_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildMember(const guild_id[], const user_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_TimeoutGuildMember(const guild_id[], const user_id[], const until[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyCurrentGuildMember(const guild_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchCurrentUserGuildMember(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_KickGuildMember(const guild_id[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddGuildMemberRoleById(const guild_id[], const user_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveGuildMemberRoleById(const guild_id[], const user_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetGuildVoiceState(const guild_id[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildVoiceState(const guild_id[], const user_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListGuildRoles(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildRole(const guild_id[], const role_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildRoleEx(const guild_id[], const options_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildRole(const guild_id[], const role_id[], const options_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildRoleById(const guild_id[], const role_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildRolePositions(const guild_id[], const positions_json[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetGuildRoleMemberCounts(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_IsRoleManaged(DCC_Role:role, &bool:is_managed);
bool:DCC_GetRoleIcon(DCC_Role:role, dest[], max_size = sizeof dest); // icon hash, "" = none
bool:DCC_GetRoleUnicodeEmoji(DCC_Role:role, dest[], max_size = sizeof dest);
bool:DCC_GetRoleFlags(DCC_Role:role, &flags_low, &flags_high);
bool:DCC_GetRoleTags(DCC_Role:role, dest[], max_size = sizeof dest); // compact JSON, "" = absent
bool:DCC_FetchUser(const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchCurrentUser(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyCurrentUser(const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListCurrentUserGuilds(limit = 200, const before_id[] = "", const after_id[] = "", bool:with_counts = false, const callback[] = "", const format[] = "", {Float, _}:...); // limit 1..200
bool:DCC_LeaveGuild(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateDMChannel(const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGroupDMChannel(const access_tokens_json[], const nicks_json[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddGroupDMRecipient(const channel_id[], const user_id[], const access_token[], const nick[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveGroupDMRecipient(const channel_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ListCurrentUserConnections(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetApplicationRoleConnection(const application_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UpdateApplicationRoleConnection(const application_id[], const options_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteApplicationRoleConnection(const application_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetUserGlobalName(DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_GetUserAvatar(DCC_User:user, dest[], max_size = sizeof dest); // avatar hash, "" = none
bool:DCC_GetUserBanner(DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_GetUserAccentColor(DCC_User:user, &color); // -1 = none
bool:DCC_GetUserFlags(DCC_User:user, &flags_low, &flags_high);
bool:DCC_GetUserPublicFlags(DCC_User:user, &flags_low, &flags_high);
bool:DCC_GetUserPremiumType(DCC_User:user, &premium_type); // 0 none, 1 Classic, 2 Nitro, 3 Basic
bool:DCC_PermissionHas(const permissions[], permission_low, permission_high);
bool:DCC_PermissionHasAny(const permissions[], permission_low, permission_high);
bool:DCC_PermissionsToString(permission_low, permission_high, dest[], max_size = sizeof dest); // dest needs 21 cells
bool:DCC_PermissionsFromString(const permissions[], &permission_low, &permission_high);
bool:DCC_GetUserBannerColor(DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_GetGuildMemberAvatar(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest); // avatar hash
bool:DCC_GetGuildMemberBanner(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest); // banner hash
bool:DCC_GetGuildMemberFlags(DCC_Guild:guild, DCC_User:user, &flags_low, &flags_high); // DCC_MEMBER_FLAG_*
bool:DCC_GetGuildMemberJoinedAt(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_GetGuildMemberPremiumSince(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_GetGuildMemberCommunicationDisabledUntil(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
bool:DCC_IsGuildMemberMuted(DCC_Guild:guild, DCC_User:user, &bool:muted);
bool:DCC_IsGuildMemberDeafened(DCC_Guild:guild, DCC_User:user, &bool:deafened);
bool:DCC_IsGuildMemberPending(DCC_Guild:guild, DCC_User:user, &bool:pending);
bool:DCC_GetUserAvatarCdnUrl(const user_id[], const avatar_hash[] = "", const discriminator[] = "", const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetUserBannerCdnUrl(const user_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetDefaultAvatarCdnUrl(const user_id[], const discriminator[] = "", dest[], max_size = sizeof dest);
bool:DCC_GetMemberAvatarCdnUrl(const guild_id[], const user_id[], const avatar_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetMemberBannerCdnUrl(const guild_id[], const user_id[], const banner_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetRoleIconCdnUrl(const role_id[], const icon_hash[], const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedUserAvatarUrl(DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedUserBannerUrl(DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedMemberAvatarUrl(DCC_Guild:guild, DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedMemberBannerUrl(DCC_Guild:guild, DCC_User:user, const format[] = "", size = 0, dest[], max_size = sizeof dest);
bool:DCC_GetCachedRoleIconUrl(DCC_Role:role, const format[] = "", size = 0, dest[], max_size = sizeof dest);
```

### Emoji / sticker / soundboard (37)

```pawn
bool:DCC_FetchGuildEmojis(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildEmoji(const guild_id[], const name[], const image_file[] = "", const image_data_uri[] = "", const roles[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildEmoji(const guild_id[], const emoji_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildEmoji(const guild_id[], const emoji_id[], const name[] = "", const roles[] = "", bool:set_roles = false, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildEmoji(const guild_id[], const emoji_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildStickers(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildSticker(const guild_id[], const name[], const description[], const tags[], const file_path[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildSticker(const guild_id[], const sticker_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildSticker(const guild_id[], const sticker_id[], const name[] = "", const description[] = "", bool:set_description = false, const tags[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildSticker(const guild_id[], const sticker_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchSticker(const sticker_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchStickerPacks(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchStickerPack(const pack_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchSoundboardDefaultSounds(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildSoundboardSounds(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildSoundboardSound(const guild_id[], const name[], const sound_file[] = "", const sound_data_uri[] = "", Float:volume = -1.0, const emoji_id[] = "", const emoji_name[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildSoundboardSound(const guild_id[], const sound_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildSoundboardSound(const guild_id[], const sound_id[], const name[] = "", Float:volume = -1.0, const emoji_id[] = "", const emoji_name[] = "", bool:clear_emoji = false, const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildSoundboardSound(const guild_id[], const sound_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendSoundboardSound(const channel_id[], const sound_id[], const source_guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RequestSoundboardSounds(const guild_ids[]);
bool:DCC_UpdateVoiceState(const guild_id[], const channel_id[] = "", bool:self_mute = false, bool:self_deaf = false);
bool:DCC_RequestChannelInfo(const guild_id[], const fields[] = "");
bool:DCC_GetCachedGuildEmojiCount(const guild_id[], &count);
DCC_Emoji:DCC_GetCachedGuildEmoji(const guild_id[], offset);
bool:DCC_GetEmojiId(DCC_Emoji:emoji, dest[], max_size = sizeof dest);
bool:DCC_IsEmojiAnimated(DCC_Emoji:emoji, &bool:is_animated);
bool:DCC_GetCachedGuildStickerCount(const guild_id[], &count);
bool:DCC_GetCachedGuildSticker(const guild_id[], offset, id_dest[], name_dest[], max_id_size = sizeof id_dest, max_name_size = sizeof name_dest);
bool:DCC_GetCachedGuildSoundCount(const guild_id[], &count);
bool:DCC_GetCachedGuildSound(const guild_id[], offset, id_dest[], name_dest[], max_id_size = sizeof id_dest, max_name_size = sizeof name_dest);
bool:DCC_FetchApplicationEmojis(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateApplicationEmoji(const application_id[], const name[], const image_file[] = "", const image_data_uri[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationEmoji(const application_id[], const emoji_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyApplicationEmoji(const application_id[], const emoji_id[], const name[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteApplicationEmoji(const application_id[], const emoji_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetCachedApplicationEmojiCount(const application_id[], &count);
```

### Webhook / invite (26)

```pawn
bool:DCC_CreateChannelWebhook(const channel_id[], const name[], const avatar_data[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetChannelWebhooks(const channel_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetGuildWebhooks(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetWebhook(const webhook_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyWebhook(const webhook_id[], const name[] = "", const avatar_data[] = "", const channel_id[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteWebhook(const webhook_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetWebhookWithToken(const webhook_id[], const token[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyWebhookWithToken(const webhook_id[], const token[], const name[] = "", const avatar_data[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteWebhookWithToken(const webhook_id[], const token[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ExecuteWebhook(const webhook_id[], const token[], const content[] = "", const embeds_json[] = "", const components_json[] = "", const username[] = "", const avatar_url[] = "", bool:tts = false, const thread_id[] = "", bool:wait = false, const allowed_mentions_json[] = "", flags = 0, const thread_name[] = "", const applied_tags[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ExecuteWebhookWithFile(const webhook_id[], const token[], const content[], const file_path[], const filename[] = "", const content_type[] = "", const username[] = "", const avatar_url[] = "", bool:tts = false, const thread_id[] = "", bool:wait = false, const embeds_json[] = "", const components_json[] = "", const allowed_mentions_json[] = "", flags = 0, const thread_name[] = "", const applied_tags[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ExecuteSlackWebhook(const webhook_id[], const token[], const body_json[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ExecuteGitHubWebhook(const webhook_id[], const token[], const body_json[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetWebhookMessage(const webhook_id[], const token[], const message_id[], const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditWebhookMessage(const webhook_id[], const token[], const message_id[], const content[] = "", bool:clear_content = false, const embeds_json[] = "", const components_json[] = "", const allowed_mentions_json[] = "", flags = -1, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteWebhookMessage(const webhook_id[], const token[], const message_id[], const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetInvite(const code[], bool:with_counts = false, bool:with_expiration = false, const scheduled_event_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteInvite(const code[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetInviteTargetUsers(const code[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UpdateInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddInviteTargetUser(const code[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveInviteTargetUser(const code[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkAddInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkDeleteInviteTargetUsers(const code[], const user_ids[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetInviteTargetUsersJobStatus(const code[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ExecuteGitHubWebhookEx(const webhook_id[], const token[], const body_json[], const event_name[], bool:wait = false, const thread_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

### Interaction / application command (41)

```pawn
bool:DCC_FetchApplicationCommands(const guild_id[] = "", bool:with_localizations = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateApplicationCommand(const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditApplicationCommand(const command_id[], const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkOverwriteApplicationCommands(const commands_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildCommandPermissions(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationCommandPermissions(const guild_id[], const command_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditApplicationCommandPermissions(const guild_id[], const command_id[], const permissions_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkEditGuildCommandPermissions(const guild_id[], const permissions_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateInteractionResponse(DCC_Interaction:interaction, response_type, const data_json[] = "", bool:with_response = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeferInteractionResponse(DCC_Interaction:interaction, bool:ephemeral = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeferInteractionUpdate(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UpdateInteractionMessage(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendInteractionAutocomplete(DCC_Interaction:interaction, const choices_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendInteractionModalJson(DCC_Interaction:interaction, const modal_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditOriginalInteractionResponse(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateInteractionFollowup(DCC_Interaction:interaction, const data_json[], bool:wait = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_EditInteractionFollowup(DCC_Interaction:interaction, const message_id[], const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_GetInteractionType(DCC_Interaction:interaction, &DCC_InteractionType:type);
bool:DCC_GetInteractionId(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
bool:DCC_GetInteractionFocusedOption(DCC_Interaction:interaction, path[], value[], &DCC_CommandOptionType:type, path_size = sizeof path, value_size = sizeof value);
bool:DCC_BuildTextDisplayComponent(const content[], dest[], max_size = sizeof dest);
bool:DCC_BuildSeparatorComponent(bool:divider = true, spacing = DCC_SEPARATOR_SPACING_SMALL, dest[], max_size = sizeof dest);
bool:DCC_BuildThumbnailComponent(const url[], const description[] = "", bool:spoiler = false, dest[], max_size = sizeof dest);
bool:DCC_BuildMediaGalleryComponent(const items_json[], dest[], max_size = sizeof dest);
bool:DCC_BuildFileComponent(const url[], bool:spoiler = false, dest[], max_size = sizeof dest);
bool:DCC_BuildSectionComponent(const components_json[], const accessory_json[], dest[], max_size = sizeof dest);
bool:DCC_BuildContainerComponent(const components_json[], accent_color = -1, bool:spoiler = false, dest[], max_size = sizeof dest);
bool:DCC_GetInteractionLocale(DCC_Interaction:interaction, locale[], guild_locale[], locale_size = sizeof locale, guild_locale_size = sizeof guild_locale);
bool:DCC_GetInteractionResolved(DCC_Interaction:interaction, const kind[], const id[], dest[], max_size = sizeof dest);
bool:DCC_GetInteractionEntitlements(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
bool:DCC_GetInteractionAuthorizingOwners(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
bool:DCC_SetAutoDeferCommands(bool:enabled);
bool:DCC_GetAutoDeferCommands();
bool:DCC_RequestGuildMembers(const guild_id[], const query[] = "", limit = 0, bool:presences = false, const nonce[] = "", const user_ids_csv[] = "");
bool:DCC_SetBotActivityEx(type, const name[], const state[] = "", const url[] = "", const emoji_name[] = "", const emoji_id[] = "", start_ts = 0, end_ts = 0, status = -1);
```

### AutoMod / scheduled events / application & lobby (42)

```pawn
bool:DCC_FetchAutoModRules(const guild_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchAutoModRule(const guild_id[], const rule_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateAutoModRule(const guild_id[], const name[], event_type, trigger_type, const trigger_metadata_json[], const actions_json[], bool:enabled = false, const exempt_roles[] = "", const exempt_channels[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyAutoModRule(const guild_id[], const rule_id[], const name[] = "", event_type = -1, const trigger_metadata_json[] = "", const actions_json[] = "", enabled = -1, const exempt_roles[] = "", const exempt_channels[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteAutoModRule(const guild_id[], const rule_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildScheduledEvents(const guild_id[], bool:with_user_count = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateGuildScheduledEvent(const guild_id[], const channel_id[], const name[], const description[], const scheduled_start_time[], const scheduled_end_time[], privacy_level, entity_type, const entity_metadata_json[] = "", const image[] = "", const recurrence_rule_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildScheduledEvent(const guild_id[], const event_id[], bool:with_user_count = false, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyGuildScheduledEvent(const guild_id[], const event_id[], const channel_id[] = "", const name[] = "", const description[] = "", const scheduled_start_time[] = "", const scheduled_end_time[] = "", privacy_level = -1, entity_type = -1, const entity_metadata_json[] = "", status = -1, const image[] = "", const recurrence_rule_json[] = "", const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteGuildScheduledEvent(const guild_id[], const event_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGuildScheduledEventUsers(const guild_id[], const event_id[], limit = 100, bool:with_member = false, const before_user_id[] = "", const after_user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchCurrentApplication(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyCurrentApplication(const description[] = "", const icon[] = "", const cover_image[] = "", const interactions_endpoint_url[] = "", const role_connections_verification_url[] = "", const custom_install_url[] = "", const tags[] = "", const install_params_json[] = "", const integration_types_config_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationActivityInstance(const instance_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationSkus(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationEntitlements(const application_id[] = "", const user_id[] = "", const sku_ids[] = "", const before_id[] = "", const after_id[] = "", limit = 100, const guild_id[] = "", exclude_ended = -1, exclude_deleted = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateTestEntitlement(const sku_id[], const owner_id[], owner_type, const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteTestEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ConsumeEntitlement(const entitlement_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchSkuSubscriptions(const sku_id[], const before_id[] = "", const after_id[] = "", limit = 100, const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchSkuSubscription(const sku_id[], const subscription_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateLobby(const metadata_json[] = "", const members_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateOrJoinLobby(const secret[], const lobby_metadata_json[] = "", const member_metadata_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyLobby(const lobby_id[], const metadata_json[] = "", const members_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_LinkLobbyChannel(const lobby_id[], const channel_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_AddLobbyMember(const lobby_id[], const user_id[], const metadata_json[] = "", flags = -1, const additional_name[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_RemoveLobbyMember(const lobby_id[], const user_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_LeaveLobby(const lobby_id[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateLobbyInvite(const lobby_id[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_BulkUpdateLobbyMembers(const lobby_id[], const members_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchLobbyMessages(const lobby_id[], limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendLobbyMessage(const lobby_id[], const content[], const metadata_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SetLobbyMessageModerationMetadata(const lobby_id[], const message_id[], const metadata_json[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateOrJoinLobbyEx(const secret[], const bearer_token[], const lobby_metadata_json[] = "", const member_metadata_json[] = "", idle_timeout_seconds = -1, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_LinkLobbyChannelEx(const lobby_id[], const bearer_token[], const channel_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_LeaveLobbyEx(const lobby_id[], const bearer_token[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_CreateLobbyInviteEx(const lobby_id[], const bearer_token[], const user_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchLobbyMessagesEx(const lobby_id[], const bearer_token[], limit = 50, const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendLobbyMessageEx(const lobby_id[], const content[], const bearer_token[], const metadata_json[] = "", flags = -1, const callback[] = "", const format[] = "", {Float, _}:...);
```

### Application (11)

```pawn
bool:DCC_FetchApplicationIdentitiesByExternalId(const provider_type[], const provider_issued_user_id[], const provider_id[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationIdentityProfile(const user_id[], const provider_issued_user_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UpdateApplicationIdentityProfile(const user_id[], const provider_issued_user_id[], const username[] = "", const data_json[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchUserApplicationIdentities(const user_id[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_DeleteApplicationIdentity(const user_id[], const provider_type[], const provider_issued_user_id[], const provider_id[] = "", const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchApplicationRoleConnectionMetadata(const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UpdateApplicationRoleConnectionMetadata(const metadata_json[], const application_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchOAuth2CurrentApplication(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_ModifyCurrentApplicationEventWebhooks(const event_webhooks_url[] = "", event_webhooks_status = -1, const event_webhooks_types[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGateway(const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_FetchGatewayBot(const callback[] = "", const format[] = "", {Float, _}:...);
```

### Generic REST + JSON (10)

```pawn
bool:DCC_SendRestRequest(const method[], const path[], const body[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_SendRestRequestEx(const method[], const path[], const body[], const audit_reason[], const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_UploadRestFile(const method[], const path[], const payload_json[], const file_path[], const filename[] = "", const content_type[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
bool:DCC_JsonGetString(const json[], const path[], dest[], size = sizeof dest);
DCC_JsonGetInt(const json[], const path[], default_value = 0);
Float:DCC_JsonGetFloat(const json[], const path[], Float:default_value = 0.0);
bool:DCC_JsonGetBool(const json[], const path[], bool:default_value = false);
bool:DCC_JsonHas(const json[], const path[]);
DCC_JsonArraySize(const json[], const path[] = "");
bool:DCC_JsonGetRaw(const json[], const path[], dest[], size = sizeof dest);
```
