# Ledger Cakupan Discord API v10 — samp-discord-api

Disusun 21 Desember 2026 dari kode repo `NathanKanaeru/samp-discord-api` (HEAD awal `ece9437`) dan dokumentasi Discord/discord.js yang diakses pada tanggal yang sama. Belum diverifikasi ke bot Discord live; status di bawah adalah hasil pembacaan kode, bukan hasil uji live.

Diperbarui 21 Desember 2026 sesudah **gelombang domain B** terintegrasi dan build hijau: emoji/sticker/soundboard, webhook/invite, interaction/command, dan auto-moderation/scheduled event/application/SKU/entitlement/subscription/lobby diverifikasi terhadap `src/natives_*.cpp`, `discord-connector.inc.in` (463 deklarasi native, 71 forward), dan handler di `src/*.cpp`. Cakupan naik dari 55,7% (gelombang A) menjadi **88,4%**; rincian per bagian ada di ringkasan di bawah. Escape hatch generik tetap tidak dihitung menaikkan baris. Emoji aplikasi (5 item) masih BELUM untuk gelombang berikut.

## Cara membaca dan cara menghitung

- **ADA** — endpoint/event/intent bisa dipakai dari Pawn lewat native/forward yang ada, atau berjalan internal dengan benar untuk keperluan plugin. Kekurangan kecil seperti audit log reason dicatat di kolom pemetaan tetapi tidak menurunkan status.
- **PARSIAL** — jalurnya ada tetapi terbatas secara material: hanya internal tanpa native Pawn, hanya dari cache tanpa REST fetch, hanya sebagian field/type, hanya untuk objek ter-cache, atau intent hanya bisa lewat angka manual.
- **BELUM** — tidak ada jalur yang bisa dipakai dari Pawn. Event yang hanya ada di enum/map `WebSocket` tanpa handler dihitung BELUM, karena payload-nya dibuang.
- **N/A** — di luar model plugin bot-token atau deprecated dan sudah ada penggantinya; alasannya ditulis per baris. Baris N/A tetap dienumerasi agar ledger lengkap, tetapi dikeluarkan dari penyebut persentase.
- Satu item = satu method+path REST, satu nama dispatch event, satu send/receive opcode, atau satu intent. Varian body pada path yang sama yang diperlakukan Discord sebagai operasi berbeda (DM vs group DM, interaction followup vs webhook biasa) dihitung terpisah dan diberi catatan.
- Persentase cakupan = `(ADA + 0,5 × PARSIAL) / (total − N/A)`. Angka ADA-saja juga dilaporkan agar PARSIAL tidak menyamarkan jarak ke paritas penuh.
- Cakupan field-level (field objek, enum type, komponen V2, CDN URL) tidak dihitung sebagai item terpisah; ringkasannya ada di bagian akhir dan memengaruhi status PARSIAL di tabel.

## Ringkasan angka

Catatan penghitungan: native generik `DCC_SendRestRequest`/`DCC_UploadRestFile` dan forward mentah opt-in `DCC_OnRawGatewayEvent` membuat semua endpoint/event secara teknis terjangkau dari Pawn, tetapi TIDAK dihitung menaikkan baris ledger — baris hanya naik bila ada permukaan typed setara discord.js (native/forward khusus + cache/handler). Escape hatch generik dicatat di sini agar angka tetap jujur terhadap target paritas typed.

| Bagian | Total | ADA | PARSIAL | BELUM | N/A | Cakupan |
|---|---:|---:|---:|---:|---:|---:|
| REST endpoint | 253 | 196 | 26 | 16 | 15 | 87,8% |
| Gateway dispatch event | 79 | 65 | 8 | 6 | 0 | 87,3% |
| Gateway send event | 8 | 5 | 3 | 0 | 0 | 81,3% |
| Gateway receive opcode (non-dispatch) | 4 | 4 | 0 | 0 | 0 | 100% |
| Gateway intent | 21 | 21 | 0 | 0 | 0 | 100% |
| **Total** | **365** | **291** | **37** | **22** | **15** | **88,4%** |

Jadi dari 365 item terenumerasi, 15 N/A, tersisa 350 item yang menjadi target: 291 ADA, 37 PARSIAL, 22 BELUM. Cakupan **88,4%** dengan bobot PARSIAL setengah, atau **83,1%** bila hanya ADA penuh yang dihitung. (Riwayat: baseline awal 20,9% 47/52/250 dari 349 target; 22,5% 54/49/246 sesudah gelombang kestabilan 1-2; gelombang domain A 21 Desember 2026 menjadi 55,7% 181/28/141 dari 350 target; gelombang domain B pada tanggal yang sama menaikkan ke angka di atas.) Angka ringkasan dihitung dari tabel di bawah dengan skrip penghitung, bukan diketik manual.

Keputusan PARSIAL gelombang B yang disengaja konservatif: 6 baris lobby Bearer `sdk.social_layer` dan 2 baris edit permission command OAuth2 punya native typed tetapi diperkirakan gagal (401/403) dengan bot token plugin, jadi dihitung PARSIAL dan tetap di penyebut — bukan N/A yang akan mengeluarkan mereka dari penyebut dan menggelembungkan persen. Delapan baris interaction juga PARSIAL: native typed-nya lengkap, tetapi id interaksi hanya hidup selama forward pengantarnya (dan application command sudah di-auto-defer), jadi followup/original susulan ala discord.js belum bisa. Satu baris webhook GitHub PARSIAL karena header `X-GitHub-Event` tidak dikirim, dan PATCH application PARSIAL karena field event-webhooks belum ada.

Angka ini akan berubah bila Discord menambah endpoint/event/intent; ledger ini adalah potret per 21 Desember 2026, termasuk endpoint yang relatif baru seperti computed permissions, invite target-users, application identities, lobby, `CHANNEL_INFO`, dan voice channel status/start-time update.

## Inventaris permukaan plugin saat ini

### Native Pawn (463 deklarasi di discord-connector.inc.in)

Dari 463 deklarasi `native` di `discord-connector.inc.in`, 461 terdaftar: 153 di `native_list` pada `src/main.cpp` (termasuk escape hatch generik `DCC_SendRestRequest`/`Ex`, `DCC_UploadRestFile`, dan helper JSON), gelombang domain A — 28 `message_native_list`, 63 `guild_native_list`, 43 `channel_native_list`, 49 `member_native_list` — dan gelombang domain B — 31 `emoji_native_list`, 25 `webhook_native_list`, 33 `interaction_native_list`, 36 `automod_native_list` — dan dua sisanya adalah alias Pawn `DCC_GetRoleColour = DCC_GetRoleColor` dan `DCC_SetEmbedColour = DCC_SetEmbedColor`. Native gelombang A/B memakai snowflake string + callback `(status, body[], args...)` sehingga objek tak ter-cache bisa diakses; daftar persisnya ada di kolom pemetaan tabel REST. Ada juga 2 `stock` pembungkus: `DCC_ClearBotNickname` dan `DCC_ClearBotActivity`. Nama `DCC_SetCommandPermission` hanya muncul di dalam komentar di `src/natives.cpp`, tidak terdaftar, dan tidak dihitung sebagai native yang ada (penggantinya `DCC_EditApplicationCommandPermissions`, PARSIAL karena OAuth2). Kategori di bawah adalah inventaris pra-gelombang-A (145 deklarasi saat itu).

- **channels** (18): `DCC_FindChannelByName`, `DCC_FindChannelById`, `DCC_GetChannelId`, `DCC_GetChannelType`, `DCC_GetChannelGuild`, `DCC_GetChannelName`, `DCC_GetChannelTopic`, `DCC_GetChannelPosition`, `DCC_IsChannelNsfw`, `DCC_GetChannelParentCategory`, `DCC_SendChannelMessage`, `DCC_SendChannelMessageEx`, `DCC_SetChannelName`, `DCC_SetChannelTopic`, `DCC_SetChannelPosition`, `DCC_SetChannelNsfw`, `DCC_SetChannelParentCategory`, `DCC_DeleteChannel`
- **messages** (16): `DCC_GetMessageId`, `DCC_GetMessageChannel`, `DCC_GetMessageAuthor`, `DCC_GetMessageContent`, `DCC_IsMessageTts`, `DCC_IsMessageMentioningEveryone`, `DCC_GetMessageUserMentionCount`, `DCC_GetMessageUserMention`, `DCC_GetMessageRoleMentionCount`, `DCC_GetMessageRoleMention`, `DCC_DeleteMessage`, `DCC_GetCreatedMessage`, `DCC_DeleteInternalMessage`, `DCC_EditMessage`, `DCC_SetMessagePersistent`, `DCC_CacheChannelMessage`
- **users** (7): `DCC_FindUserByName`, `DCC_FindUserById`, `DCC_GetUserName`, `DCC_GetUserId`, `DCC_GetUserDiscriminator`, `DCC_IsUserBot`, `DCC_IsUserVerified`
- **roles** (10): `DCC_FindRoleByName`, `DCC_FindRoleById`, `DCC_GetRoleId`, `DCC_GetRoleName`, `DCC_GetRoleColor`, `DCC_GetRoleColour`, `DCC_GetRolePermissions`, `DCC_IsRoleHoist`, `DCC_GetRolePosition`, `DCC_IsRoleMentionable`
- **guilds** (37): `DCC_FindGuildByName`, `DCC_FindGuildById`, `DCC_GetGuildId`, `DCC_GetGuildName`, `DCC_GetGuildOwnerId`, `DCC_GetGuildRole`, `DCC_GetGuildRoleCount`, `DCC_GetGuildMember`, `DCC_GetGuildMemberCount`, `DCC_GetGuildMemberVoiceChannel`, `DCC_GetGuildMemberNickname`, `DCC_GetGuildMemberRole`, `DCC_GetGuildMemberRoleCount`, `DCC_HasGuildMemberRole`, `DCC_GetGuildMemberStatus`, `DCC_GetGuildChannel`, `DCC_GetGuildChannelCount`, `DCC_GetAllGuilds`, `DCC_SetGuildName`, `DCC_CreateGuildChannel`, `DCC_GetCreatedGuildChannel`, `DCC_SetGuildMemberNickname`, `DCC_SetGuildMemberVoiceChannel`, `DCC_AddGuildMemberRole`, `DCC_RemoveGuildMemberRole`, `DCC_RemoveGuildMember`, `DCC_CreateGuildMemberBan`, `DCC_RemoveGuildMemberBan`, `DCC_SetGuildRolePosition`, `DCC_SetGuildRoleName`, `DCC_SetGuildRolePermissions`, `DCC_SetGuildRoleColor`, `DCC_SetGuildRoleHoist`, `DCC_SetGuildRoleMentionable`, `DCC_CreateGuildRole`, `DCC_GetCreatedGuildRole`, `DCC_DeleteGuildRole`
- **bot** (7): `DCC_GetBotPresenceStatus`, `DCC_TriggerBotTypingIndicator`, `DCC_SetBotNickname`, `DCC_CreatePrivateChannel`, `DCC_GetCreatedPrivateChannel`, `DCC_SetBotPresenceStatus`, `DCC_SetBotActivity`
- **misc** (1): `DCC_EscapeMarkdown`
- **embedded messages** (13): `DCC_CreateEmbed`, `DCC_DeleteEmbed`, `DCC_SendChannelEmbedMessage`, `DCC_AddEmbedField`, `DCC_SetEmbedTitle`, `DCC_SetEmbedDescription`, `DCC_SetEmbedUrl`, `DCC_SetEmbedTimestamp`, `DCC_SetEmbedColor`, `DCC_SetEmbedColour`, `DCC_SetEmbedFooter`, `DCC_SetEmbedThumbnail`, `DCC_SetEmbedImage`
- **emoji** (3): `DCC_CreateEmoji`, `DCC_DeleteEmoji`, `DCC_GetEmojiName`
- **reaction** (2): `DCC_CreateReaction`, `DCC_DeleteMessageReaction`
- **commands** (3): `DCC_CreateCommand`, `DCC_DeleteCommand`, `DCC_AddCommandOption`
- **interactions** (10): `DCC_GetInteractionOptionCount`, `DCC_GetInteractionOption`, `DCC_GetInteractionMentionCount`, `DCC_GetInteractionMention`, `DCC_GetInteractionContent`, `DCC_GetInteractionChannel`, `DCC_GetInteractionGuild`, `DCC_SendInteractionEmbed`, `DCC_SendInteractionMessage`, `DCC_SendInteractionModal`
- **components** (7): `DCC_CreateButton`, `DCC_CreateSelectMenu`, `DCC_AddSelectMenuOption`, `DCC_CreateTextInput`, `DCC_CreateFileUpload`, `DCC_CreateActionRow`, `DCC_AddComponentToActionRow`
- **modals** (3): `DCC_CreateModal`, `DCC_AddModalInput`, `DCC_AddModalComponent`
- **interaction retrieval** (8): `DCC_GetInteractionMenuValue`, `DCC_GetInteractionMenuCount`, `DCC_GetModalInputValue`, `DCC_GetModalSelectCount`, `DCC_GetModalSelectValue`, `DCC_GetModalAttachmentCount`, `DCC_GetModalAttachmentId`, `DCC_GetModalAttachmentUrl`

### Forward/callback Pawn (71)

- `forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user, DCC_InteractionType:type, const custom_id[]);`
- `forward DCC_OnChannelCreate(DCC_Channel:channel);`
- `forward DCC_OnChannelUpdate(DCC_Channel:channel);`
- `forward DCC_OnChannelDelete(DCC_Channel:channel);`
- `forward DCC_OnMessageCreate(DCC_Message:message);`
- `forward DCC_OnMessageDelete(DCC_Message:message);`
- `forward DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user, DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);`
- `forward DCC_OnUserUpdate(DCC_User:user);`
- `forward DCC_OnGuildCreate(DCC_Guild:guild);`
- `forward DCC_OnGuildUpdate(DCC_Guild:guild);`
- `forward DCC_OnGuildDelete(DCC_Guild:guild);`
- `forward DCC_OnGuildMemberAdd(DCC_Guild:guild, DCC_User:user);`
- `forward DCC_OnGuildMemberUpdate(DCC_Guild:guild, DCC_User:user);`
- `forward DCC_OnGuildMemberVoiceUpdate(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);`
- `forward DCC_OnGuildMemberRemove(DCC_Guild:guild, DCC_User:user);`
- `forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);`
- `forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);`
- `forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);`

Forward tambahan: `DCC_OnRawGatewayEvent` (mentah opt-in, tidak dihitung menaikkan baris), 23 forward gelombang domain B — emoji/soundboard: `DCC_OnGuildSoundboardSoundCreate`, `DCC_OnGuildSoundboardSoundUpdate`, `DCC_OnGuildSoundboardSoundDelete`, `DCC_OnGuildSoundboardSoundsUpdate`, `DCC_OnSoundboardSounds`, `DCC_OnChannelInfo`; interaction: `DCC_OnAutocomplete`, `DCC_OnApplicationCommandPermissionsUpdate`; automod/scheduled/monetisasi: `DCC_OnAutoModerationRuleCreate`, `DCC_OnAutoModerationRuleUpdate`, `DCC_OnAutoModerationRuleDelete`, `DCC_OnAutoModerationActionExecution`, `DCC_OnGuildScheduledEventCreate`, `DCC_OnGuildScheduledEventUpdate`, `DCC_OnGuildScheduledEventDelete`, `DCC_OnGuildScheduledEventUserAdd`, `DCC_OnGuildScheduledEventUserRemove`, `DCC_OnEntitlementCreate`, `DCC_OnEntitlementUpdate`, `DCC_OnEntitlementDelete`, `DCC_OnSubscriptionCreate`, `DCC_OnSubscriptionUpdate`, `DCC_OnSubscriptionDelete` — dan 29 forward gelombang domain A — message: `DCC_OnMessageUpdate`, `DCC_OnMessageDeleteBulk`, `DCC_OnChannelPinsUpdate`, `DCC_OnMessagePollVoteAdd`, `DCC_OnMessagePollVoteRemove`, `DCC_OnTypingStart`; guild: `DCC_OnGuildBanAdd`, `DCC_OnGuildBanRemove`, `DCC_OnGuildIntegrationsUpdate`, `DCC_OnIntegrationCreate`, `DCC_OnIntegrationUpdate`, `DCC_OnIntegrationDelete`, `DCC_OnWebhooksUpdate`, `DCC_OnInviteCreate`, `DCC_OnInviteDelete`, `DCC_OnGuildAuditLogEntryCreate`, `DCC_OnGuildEmojisUpdate`, `DCC_OnGuildStickersUpdate`; channel: `DCC_OnThreadCreate`, `DCC_OnThreadUpdate`, `DCC_OnThreadDelete`, `DCC_OnThreadListSync`, `DCC_OnThreadMemberUpdate`, `DCC_OnThreadMembersUpdate`, `DCC_OnStageInstanceCreate`, `DCC_OnStageInstanceUpdate`, `DCC_OnStageInstanceDelete`; member: `DCC_OnVoiceStateUpdate`, `DCC_OnPresenceUpdate`. Semua 71 nama forward di .inc punya pemanggil di `src/*.cpp` (dicek mekanis).

Catatan inventaris: `DCC_OnUserUpdate` aktif sejak gelombang kestabilan 2 (handler + map event); belum terverifikasi bot live. `DCC_OnGuildMemberUpdate` terpicu dari dua sumber: `GUILD_MEMBER_UPDATE` dan `PRESENCE_UPDATE`. `DCC_OnMessageReaction` menampung empat dispatch reaksi lewat enum `DCC_MessageReactionType`, tetapi hanya untuk pesan ter-cache.

### Enum dan konstanta di .inc

- `DCC_ChannelType`: lengkap 0-16 sejak gelombang A, termasuk announcement (5), announcement thread (10), public thread (11), private thread (12), stage voice (13), directory (14), forum (15), media (16). Konstanta baru lain: `DCC_INTENT_*`, `DCC_PERMISSION_*_LO/_HI`, `DCC_AUDIT_*`, flag message/channel, archive duration, stage privacy, forum sort/layout, invite target.
- `DCC_ComponentType`: action row (1), button (2), string select (3), text input (4), user select (5), role select (6), mentionable select (7), channel select (8), label (18), file upload (19). Komponen V2 section (9), text display (10), thumbnail (11), media gallery (12), file (13), separator (14), container (17) ada sebagai konstanta `DCC_COMPONENT_*` + builder JSON `DCC_Build*Component`, bukan anggota enum dan tanpa objek pawn-id.
- `DCC_ButtonStyle`: primary, secondary, success, danger, link. Belum ada premium (6, butuh sku_id).
- `DCC_CommandOptionType`: lengkap 1-11 termasuk mentionable (9), number (10), attachment (11).
- `DCC_InteractionType`: command (2), component (3), modal submit (5); ping (1) dan autocomplete (4) ada sebagai konstanta `DCC_INTERACTION_PING`/`DCC_INTERACTION_AUTOCOMPLETE`.
- `DCC_UserPresenceStatus` dan `DCC_BotPresenceStatus`, `DCC_TextInputStyle`, `DCC_MessageReactionType`, `DCC_StickerFormat`/`DCC_StickerType` ada, ditambah konstanta `DCC_AUTOMOD_*`, `DCC_SCHEDULED_EVENT_*`, `DCC_ENTITLEMENT_*`, `DCC_SUBSCRIPTION_STATUS_*`, `DCC_LOBBY_MEMBER_FLAG_*`, `DCC_INVITE_TARGET_JOB_*`, permission bitfield, intent, message flags, dan audit log action type. CDN URL builder tetap belum ada.

### Intent yang didukung

Konstanta intent bernama `DCC_INTENT_*` tersedia di `.inc`, termasuk `DCC_INTENT_ALL (53608447)`. Intent juga bisa diatur sebagai angka mentah lewat env `DCC_BOT_INTENTS` atau config `discord_bot_intents` (`src/main.cpp`), diteruskan ke Identify di `src/WebSocket.cpp`; default-nya `ALL_INTENTS 53608447`, yaitu semua 21 intent termasuk auto-moderation dan poll. Tiga intent privileged (`GUILD_MEMBERS`, `GUILD_PRESENCES`, `MESSAGE_CONTENT`) termasuk default, jadi bot yang belum mengaktifkannya di Developer Portal akan ditutup Discord dengan close code 4014; plugin mencatat pesan khusus untuk itu.

### Jalur internal yang sudah ada (bukan permukaan Pawn)

- REST base `/api/v10` di `src/Http.cpp`, dengan penanganan bucket rate limit dan 429, header `X-Audit-Log-Reason` lewat `Http::RequestOptions.audit_reason`, `skip_auth` untuk rute webhook-token (tanpa Authorization bot), dan multipart/form-data untuk upload file (`DCC_UploadRestFile`, `DCC_SendMessageWithAttachment`, create guild sticker, execute webhook with file, invite target-users). Pengiriman pesan typed mendukung `allowed_mentions`/`message_reference`/satu attachment; batasnya dicatat di baris POST message.
- Gateway `wss://gateway.discord.gg/?encoding=json&v=10` di-hardcode; tanpa sharding, tanpa kompresi, tanpa `resume_gateway_url`, tanpa ETF.
- Cache guild/channel/user/role/member/message plus emoji/sticker/soundboard guild (EmojiManager, di-refresh dari `GUILD_CREATE`, event update, dan hook REST sebelum forward terkait) diisi dari `READY`, `GUILD_CREATE`, `GUILD_MEMBERS_CHUNK`, dan event update tertentu. Banyak getter Pawn membaca cache ini, bukan REST; native gelombang A/B berbasis snowflake tetap bisa mengambil objek tak ter-cache lewat REST.
- Handler dispatch aktif kini mencakup 65 baris ADA + 8 PARSIAL pada tabel dispatch (termasuk `READY`/`GUILD_MEMBERS_CHUNK` internal); 6 dispatch BELUM yang sudah ada di enum/map `WebSocket.cpp` tetapi tanpa handler payload-nya dibuang, kecuali bila `DCC_OnRawGatewayEvent` opt-in diaktifkan gamemode (tidak dihitung menaikkan baris).

## Tabel REST API v10 per domain

### Application command & permission (16 item: 14 ADA, 2 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/{application.id}/commands` | ADA | `DCC_FetchApplicationCommands("", with_localizations)`; fetch internal inisialisasi Command.cpp tetap jalan |
| `POST /applications/{application.id}/commands` | ADA | `DCC_CreateApplicationCommand(command_json, "")` objek JSON penuh: type chat-input/user/message, options choices/autocomplete/channel_types/min-max, localizations, contexts, integration_types, default_member_permissions, nsfw; `DCC_CreateCommand` lama (chat-input ter-cache+callback) tetap ada. Native JSON tidak menyinkronkan cache/callback command (lihat catatan field-level) |
| `PUT /applications/{application.id}/commands` | ADA | `DCC_BulkOverwriteApplicationCommands(commands_json, "")`; bisa menghapus command yang cache masih daftar, cache tidak disinkronkan |
| `GET /applications/{application.id}/commands/{command.id}` | ADA | `DCC_FetchApplicationCommand(command_id, "")` |
| `PATCH /applications/{application.id}/commands/{command.id}` | ADA | `DCC_EditApplicationCommand(command_id, command_json, "")` |
| `DELETE /applications/{application.id}/commands/{command.id}` | ADA | `DCC_DeleteApplicationCommand(command_id, "")` by snowflake + `DCC_DeleteCommand` lama untuk command ter-cache |
| `GET /applications/{application.id}/guilds/{guild.id}/commands` | ADA | `DCC_FetchApplicationCommands(guild_id, with_localizations)` |
| `POST /applications/{application.id}/guilds/{guild.id}/commands` | ADA | `DCC_CreateApplicationCommand(command_json, guild_id)` field JSON penuh seperti global; `DCC_CreateCommand` lama dengan guild tetap ada |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands` | ADA | `DCC_BulkOverwriteApplicationCommands(commands_json, guild_id)`; cache command tidak disinkronkan |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | ADA | `DCC_FetchApplicationCommand(command_id, guild_id)` |
| `PATCH /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | ADA | `DCC_EditApplicationCommand(command_id, command_json, guild_id)` |
| `DELETE /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | ADA | `DCC_DeleteApplicationCommand(command_id, guild_id)` by snowflake + `DCC_DeleteCommand` lama |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | ADA | `DCC_FetchApplicationCommandPermissions(guild_id, command_id)` |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | PARSIAL | `DCC_EditApplicationCommandPermissions(guild_id, command_id, permissions_json)` typed ada, tetapi Discord mensyaratkan OAuth2 scope `applications.commands.permissions.update`; dengan bot token plugin diperkirakan 403, status/body diteruskan apa adanya ke callback (belum uji live). Tetap di penyebut sebagai PARSIAL, bukan N/A, agar persen tidak menggelembung |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/permissions` | ADA | `DCC_FetchGuildCommandPermissions(guild_id)` |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/permissions` | PARSIAL | `DCC_BulkEditGuildCommandPermissions(guild_id, permissions_json)`; batas OAuth2 yang sama seperti edit permission per-command di atas |

### Application, OAuth2, emoji aplikasi, identitas (24 item: 2 ADA, 2 PARSIAL, 12 BELUM, 8 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/@me` | ADA | `DCC_FetchCurrentApplication` |
| `PATCH /applications/@me` | PARSIAL | `DCC_ModifyCurrentApplication` (description, icon/cover_image data-URI, interactions_endpoint_url, role_connections_verification_url, custom_install_url, tags, install_params, integration_types_config, flags); field event-webhooks yang lebih baru (`event_webhooks_url/status/types`) belum ada, jadi PARSIAL |
| `GET /oauth2/applications/@me` | PARSIAL | Internal saja untuk mengambil application id saat READY, tanpa native Pawn |
| `GET /oauth2/@me` | N/A | Butuh OAuth2 bearer token user; plugin hanya bot-token |
| `GET /oauth2/authorize` | N/A | Alur consent browser OAuth2, bukan operasi bot dari Pawn |
| `POST /oauth2/token` | N/A | Penukaran code/refresh token OAuth2 user, di luar model bot-token plugin |
| `POST /oauth2/token/revoke` | N/A | Sama seperti token exchange |
| `POST /oauth2/device/authorize` | N/A | Device authorization flow untuk user, bukan bot |
| `GET /applications/{application.id}/role-connections/metadata` | BELUM | - |
| `PUT /applications/{application.id}/role-connections/metadata` | BELUM | - |
| `GET /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_GetApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token |
| `PUT /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_UpdateApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token |
| `DELETE /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_DeleteApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token |
| `GET /applications/{application.id}/emojis` | BELUM | Emoji aplikasi belum ada (gelombang berikut); emoji guild sudah ADA di domain emoji, `DCC_CreateEmoji` hanya objek lokal reaksi/komponen |
| `POST /applications/{application.id}/emojis` | BELUM | Emoji aplikasi belum ada (gelombang berikut); emoji guild sudah ADA di domain emoji, `DCC_CreateEmoji` hanya objek lokal reaksi/komponen |
| `GET /applications/{application.id}/emojis/{emoji.id}` | BELUM | Emoji aplikasi belum ada (gelombang berikut); emoji guild sudah ADA di domain emoji, `DCC_CreateEmoji` hanya objek lokal reaksi/komponen |
| `PATCH /applications/{application.id}/emojis/{emoji.id}` | BELUM | Emoji aplikasi belum ada (gelombang berikut); emoji guild sudah ADA di domain emoji, `DCC_CreateEmoji` hanya objek lokal reaksi/komponen |
| `DELETE /applications/{application.id}/emojis/{emoji.id}` | BELUM | Emoji aplikasi belum ada (gelombang berikut); emoji guild sudah ADA di domain emoji, `DCC_CreateEmoji` hanya objek lokal reaksi/komponen |
| `GET /applications/{application.id}/activity-instances/{instance_id}` | ADA | `DCC_FetchApplicationActivityInstance` (application_id kosong = aplikasi bot ini) |
| `GET /applications/{application.id}/application-identities/{provider_type}/{provider_issued_user_id}` | BELUM | - |
| `GET /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | BELUM | - |
| `PATCH /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | BELUM | - |
| `GET /users/{user.id}/application-identities/{application.id}` | BELUM | - |
| `POST /users/{user.id}/application-identities/{application.id}/{provider_type}/{provider_issued_user_id}/delete` | BELUM | - |

### Monetisasi: SKU, entitlement, subscription (8 item: 8 ADA, 0 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/{application.id}/skus` | ADA | `DCC_FetchApplicationSkus` (application_id kosong = aplikasi bot ini) |
| `GET /applications/{application.id}/entitlements` | ADA | `DCC_FetchApplicationEntitlements` (user/sku_ids/guild/before/after/limit/exclude_ended/exclude_deleted) |
| `POST /applications/{application.id}/entitlements` | ADA | `DCC_CreateTestEntitlement` (test entitlement, owner guild/user) |
| `GET /applications/{application.id}/entitlements/{entitlement.id}` | ADA | `DCC_FetchApplicationEntitlement` |
| `DELETE /applications/{application.id}/entitlements/{entitlement.id}` | ADA | `DCC_DeleteTestEntitlement` |
| `POST /applications/{application.id}/entitlements/{entitlement.id}/consume` | ADA | `DCC_ConsumeEntitlement` |
| `GET /skus/{sku.id}/subscriptions` | ADA | `DCC_FetchSkuSubscriptions` (before/after/limit/user_id) |
| `GET /skus/{sku.id}/subscriptions/{subscription.id}` | ADA | `DCC_FetchSkuSubscription` |

### Guild inti, widget, welcome, onboarding, audit, integration (27 item: 23 ADA, 2 PARSIAL, 0 BELUM, 2 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /guilds` | N/A | Deprecated dan bot tidak bisa membuat guild; native typed `DCC_CreateGuild` ada tetapi Discord menolaknya untuk bot, error terlihat di callback |
| `GET /guilds/{guild.id}` | ADA | `DCC_FetchGuild` (REST, with_counts) + getter cache field guild; callback body JSON utuh |
| `PATCH /guilds/{guild.id}` | ADA | `DCC_ModifyGuild` options_json field penuh (whitelist tervalidasi) + `DCC_SetGuildName` lama |
| `DELETE /guilds/{guild.id}` | N/A | Deprecated, hanya owner guild; native typed `DCC_DeleteGuild` ada tetapi ditolak Discord untuk bot |
| `GET /guilds/{guild.id}/preview` | ADA | `DCC_FetchGuildPreview` |
| `GET /guilds/{guild.id}/widget` | ADA | `DCC_FetchGuildWidget` |
| `PATCH /guilds/{guild.id}/widget` | ADA | `DCC_ModifyGuildWidget` (enabled/channel) |
| `GET /guilds/{guild.id}/widget.json` | ADA | `DCC_FetchGuildWidgetJson`; URL builder sinkron `DCC_GetGuildWidgetJsonUrl` |
| `GET /guilds/{guild.id}/widget.png` | PARSIAL | Hanya URL builder typed `DCC_GetGuildWidgetPngUrl` (style tervalidasi); binary PNG tidak di-fetch |
| `GET /guilds/{guild.id}/vanity-url` | ADA | `DCC_FetchGuildVanityUrl` |
| `GET /guilds/{guild.id}/welcome-screen` | ADA | `DCC_FetchGuildWelcomeScreen` |
| `PATCH /guilds/{guild.id}/welcome-screen` | ADA | `DCC_ModifyGuildWelcomeScreen` options_json |
| `GET /guilds/{guild.id}/onboarding` | ADA | `DCC_FetchGuildOnboarding` |
| `PUT /guilds/{guild.id}/onboarding` | ADA | `DCC_ModifyGuildOnboarding` options_json; Discord menuntut objek penuh, body parsial dijawab 400 di callback |
| `PUT /guilds/{guild.id}/incident-actions` | ADA | `DCC_ModifyGuildIncidentActions` (timestamp ISO8601 atau kosong=null) |
| `POST /guilds/{guild.id}/mfa` | ADA | `DCC_ModifyGuildMfaLevel` |
| `GET /guilds/{guild.id}/audit-logs` | ADA | `DCC_FetchGuildAuditLog` (user/action_type/before/limit); konstanta `DCC_AUDIT_*` di .inc |
| `GET /guilds/{guild.id}/integrations` | ADA | `DCC_FetchGuildIntegrations` |
| `DELETE /guilds/{guild.id}/integrations/{integration.id}` | ADA | `DCC_DeleteGuildIntegration` |
| `GET /guilds/{guild.id}/invites` | ADA | `DCC_FetchGuildInvites`; invite ter-cache untuk lookup sinkron |
| `GET /guilds/{guild.id}/regions` | ADA | `DCC_FetchGuildVoiceRegions` |
| `GET /voice/regions` | ADA | `DCC_FetchVoiceRegions` |
| `GET /guilds/{guild.id}/messages/search` | PARSIAL | `DCC_SearchGuildMessages` subset filter typed (content/author/channel/limit/offset); filter lain hanya lewat escape hatch generik |
| `GET /guilds/{guild.id}/member-verification` | ADA | `DCC_FetchGuildMemberVerification`; endpoint unstable di sisi Discord |
| `PATCH /guilds/{guild.id}/member-verification` | ADA | `DCC_ModifyGuildMemberVerification` options_json; unstable |
| `GET /guilds/{guild.id}/permissions/member/{user.id}` | ADA | `DCC_FetchGuildMemberPermissions` (computed permissions, endpoint baru) |
| `GET /guilds/{guild.id}/permissions/role/{role.id}` | ADA | `DCC_FetchGuildRolePermissions` (computed permissions, endpoint baru) |

### Channel & permission overwrite (12 item: 8 ADA, 2 PARSIAL, 2 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/channels` | ADA | `DCC_FetchGuildChannels` (REST, hasil di-cache) + getter cache `DCC_GetGuildChannel`/`Count` |
| `POST /guilds/{guild.id}/channels` | PARSIAL | `DCC_CreateGuildChannel` hanya name dan type (enum type .inc kini 0-16); tanpa topic, parent, overwrites, bitrate, user_limit, rate_limit, forum tags, default sort/reaction, dsb saat create |
| `PATCH /guilds/{guild.id}/channels` | ADA | `DCC_ModifyGuildChannelPositions` bulk (CSV id:position[:parent[:lock]]); cache posisi/parent diperbarui sesudah 204 |
| `GET /channels/{channel.id}` | ADA | `DCC_FetchChannel` by snowflake (hasil di-upsert ke cache) + getter cache termasuk bitrate/user_limit/rate_limit/flags/thread metadata |
| `PATCH /channels/{channel.id}` | PARSIAL | `DCC_ModifyChannel` (name/topic/nsfw/rate_limit/parent/position/bitrate/user_limit/flags) + varian `DCC_ModifyThread` dan `DCC_ModifyForumChannel`; belum rtc_region, video_quality_mode, dan permission_overwrites array pada PATCH yang sama (overwrite lewat endpoint tersendiri di bawah) |
| `DELETE /channels/{channel.id}` | ADA | `DCC_DeleteChannel` + varian callback/audit `DCC_DeleteChannelEx`; juga menutup DM/group DM/thread |
| `PUT /channels/{channel.id}/permissions/{overwrite.id}` | ADA | `DCC_PutChannelPermissionOverwrite` (allow/deny bitfield string, type role/member) |
| `DELETE /channels/{channel.id}/permissions/{overwrite.id}` | ADA | `DCC_DeleteChannelPermissionOverwrite` |
| `GET /channels/{channel.id}/permissions/member/{user.id}` | BELUM | Computed permissions member di channel belum ada (varian level guild sudah ADA) |
| `GET /channels/{channel.id}/permissions/role/{role.id}` | BELUM | Computed permissions role di channel belum ada (varian level guild sudah ADA) |
| `POST /channels/{channel.id}/followers` | ADA | `DCC_FollowAnnouncementChannel` |
| `PUT /channels/{channel.id}/voice-status` | ADA | `DCC_SetVoiceChannelStatus` (kosong mengosongkan status); forward gateway status-nya masih BELUM, lihat dispatch |

### Member, role, ban, prune (27 item: 26 ADA, 1 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/members` | ADA | `DCC_ListGuildMembers` (REST limit 1-1000 + after, hasil mengisi cache) + getter cache |
| `GET /guilds/{guild.id}/members/{user.id}` | ADA | `DCC_FetchGuildMember` by snowflake + getter cache nickname/roles/presence/voice |
| `PUT /guilds/{guild.id}/members/{user.id}` | ADA | `DCC_AddGuildMember`: access_token OAuth2 user yang consent adalah parameter native yang disuplai gamemode (pola discord.js guild.members.add), jadi jalurnya nyata dengan bot token; masuk target sejak gelombang A |
| `PATCH /guilds/{guild.id}/members/{user.id}` | ADA | `DCC_ModifyGuildMember` options_json (nick/roles/mute/deaf/channel_id/communication_disabled_until/flags) + wrapper `DCC_TimeoutGuildMember` |
| `DELETE /guilds/{guild.id}/members/{user.id}` | ADA | `DCC_RemoveGuildMember` (handle) + `DCC_KickGuildMember` by snowflake dengan audit reason |
| `PATCH /guilds/{guild.id}/members/@me` | ADA | `DCC_ModifyCurrentGuildMember` (nick/avatar/banner/bio per guild) |
| `PATCH /guilds/{guild.id}/members/@me/nick` | PARSIAL | `DCC_SetBotNickname`; endpoint deprecated, penggantinya PATCH members/@me yang kini ADA |
| `PUT /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | ADA | `DCC_AddGuildMemberRole` + `DCC_AddGuildMemberRoleById` (audit reason) |
| `DELETE /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | ADA | `DCC_RemoveGuildMemberRole` + `DCC_RemoveGuildMemberRoleById` (audit reason) |
| `GET /guilds/{guild.id}/members/search` | ADA | `DCC_SearchGuildMembers` |
| `GET /users/@me/guilds/{guild.id}/member` | ADA | `DCC_FetchCurrentUserGuildMember` |
| `GET /users/@me/guilds` | ADA | `DCC_ListCurrentUserGuilds` (limit/before/after/with_counts) dan `DCC_FetchCurrentUserGuilds` (domain guild) + cache `DCC_GetAllGuilds` |
| `DELETE /users/@me/guilds/{guild.id}` | ADA | `DCC_LeaveGuild` by snowflake |
| `GET /guilds/{guild.id}/roles` | ADA | `DCC_ListGuildRoles` (REST, hasil mengisi cache) + getter cache |
| `POST /guilds/{guild.id}/roles` | ADA | `DCC_CreateGuildRoleEx` field penuh (permissions/color/hoist/mentionable/icon/unicode_emoji); `DCC_CreateGuildRole` lama hanya name tetap ada |
| `PATCH /guilds/{guild.id}/roles` | ADA | `DCC_ModifyGuildRolePositions` bulk array posisi + `DCC_SetGuildRolePosition` lama |
| `GET /guilds/{guild.id}/roles/{role.id}` | ADA | `DCC_FetchGuildRole` + getter cache termasuk icon/unicode_emoji/managed/flags/tags |
| `PATCH /guilds/{guild.id}/roles/{role.id}` | ADA | `DCC_ModifyGuildRole` options_json field penuh + setter terpisah lama |
| `DELETE /guilds/{guild.id}/roles/{role.id}` | ADA | `DCC_DeleteGuildRole` + `DCC_DeleteGuildRoleById` (audit reason) |
| `GET /guilds/{guild.id}/roles/member-counts` | ADA | `DCC_GetGuildRoleMemberCounts` |
| `GET /guilds/{guild.id}/bans` | ADA | `DCC_FetchGuildBans` (hasil mengisi cache ban) |
| `GET /guilds/{guild.id}/bans/{user.id}` | ADA | `DCC_FetchGuildBan` |
| `PUT /guilds/{guild.id}/bans/{user.id}` | ADA | `DCC_CreateGuildBan` by snowflake (delete_message_seconds 0-604800, audit reason, user tak ter-cache bisa); `DCC_CreateGuildMemberBan` lama tetap ada |
| `DELETE /guilds/{guild.id}/bans/{user.id}` | ADA | `DCC_RemoveGuildBan` by snowflake + `DCC_RemoveGuildMemberBan` lama |
| `POST /guilds/{guild.id}/bulk-ban` | ADA | `DCC_BulkBanGuildMembers` (1-200 user id) |
| `GET /guilds/{guild.id}/prune` | ADA | `DCC_FetchGuildPruneCount` (days/include_roles) |
| `POST /guilds/{guild.id}/prune` | ADA | `DCC_BeginGuildPrune` (days/include_roles/compute_prune_count) |

### Message, reaction, pin, poll (18 item: 16 ADA, 2 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/messages` | ADA | `DCC_FetchChannelMessages` (limit 1-100, before/after/around) |
| `POST /channels/{channel.id}/messages` | PARSIAL | `DCC_SendMessageEx` (reply/message_reference, allowed_mentions, sticker_ids, flags, tts), `DCC_SendMessageWithAttachment` (multipart 1 file), `DCC_CreatePollMessage`, plus jalur lama embed/components; belum components/embeds di native send baru, multi-attachment/description, nonce/enforce_nonce, thread_name/forum post, soundboard |
| `GET /channels/{channel.id}/messages/{message.id}` | ADA | `DCC_FetchMessage` body utuh + refresh cache; getter field bertambah (type/pinned/timestamp/edited/flags/jumlah attachment+embed/has_poll) |
| `PATCH /channels/{channel.id}/messages/{message.id}` | PARSIAL | `DCC_EditMessageById` (content keep/clear, embeds array maks 10, allowed_mentions, flags) + `DCC_EditMessage` lama; components dan penggantian attachments belum |
| `DELETE /channels/{channel.id}/messages/{message.id}` | ADA | `DCC_DeleteMessage` + `DCC_DeleteMessageById` (audit reason, evict cache) |
| `POST /channels/{channel.id}/messages/bulk-delete` | ADA | `DCC_BulkDeleteMessages` (2-100 id, dedupe, audit reason) |
| `POST /channels/{channel.id}/messages/{message.id}/crosspost` | ADA | `DCC_CrosspostMessage` |
| `PUT /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | ADA | `DCC_CreateReaction` + `DCC_AddMessageReaction` by snowflake (emoji dinormalisasi + URL-encode) |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | ADA | `DCC_RemoveOwnMessageReaction` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/{user.id}` | ADA | `DCC_RemoveUserMessageReaction` (audit reason) |
| `GET /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | ADA | `DCC_FetchMessageReactions` (type/after/limit) |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions` | ADA | `DCC_DeleteMessageReaction` tanpa emoji + `DCC_RemoveAllMessageReactions` by snowflake (audit reason) |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | ADA | `DCC_DeleteMessageReaction` dengan emoji + `DCC_RemoveMessageEmojiReactions` by snowflake (audit reason) |
| `GET /channels/{channel.id}/messages/pins` | ADA | `DCC_FetchChannelPins` (before/limit 1-50) |
| `PUT /channels/{channel.id}/messages/pins/{message.id}` | ADA | `DCC_PinMessage` (audit reason, flag pinned cache diperbarui) |
| `DELETE /channels/{channel.id}/messages/pins/{message.id}` | ADA | `DCC_UnpinMessage` (audit reason) |
| `GET /channels/{channel.id}/polls/{message.id}/answers/{answer_id}` | ADA | `DCC_FetchPollAnswerVoters`; membuat poll lewat `DCC_CreatePollMessage` |
| `POST /channels/{channel.id}/polls/{message.id}/expire` | ADA | `DCC_EndPoll` |

### Thread, forum, media (12 item: 12 ADA, 0 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /channels/{channel.id}/threads` | ADA | `DCC_CreateThread` (public/private/announcement) + `DCC_CreateForumThread` (forum/media + starter message + applied_tags) |
| `POST /channels/{channel.id}/messages/{message.id}/threads` | ADA | `DCC_CreateThreadFromMessage` |
| `GET /guilds/{guild.id}/threads/active` | ADA | `DCC_ListActiveGuildThreads` dan `DCC_FetchGuildActiveThreads` (dua domain, hasil di-cache) |
| `GET /channels/{channel.id}/threads/archived/public` | ADA | `DCC_ListPublicArchivedThreads` |
| `GET /channels/{channel.id}/threads/archived/private` | ADA | `DCC_ListPrivateArchivedThreads` |
| `GET /channels/{channel.id}/users/@me/threads/archived/private` | ADA | `DCC_ListJoinedPrivateArchivedThreads` |
| `GET /channels/{thread.id}/thread-members` | ADA | `DCC_ListThreadMembers` (with_member/after/limit) |
| `GET /channels/{thread.id}/thread-members/{user.id}` | ADA | `DCC_GetThreadMember` |
| `PUT /channels/{thread.id}/thread-members/@me` | ADA | `DCC_JoinThread` |
| `PUT /channels/{thread.id}/thread-members/{user.id}` | ADA | `DCC_AddThreadMember` |
| `DELETE /channels/{thread.id}/thread-members/@me` | ADA | `DCC_LeaveThread` |
| `DELETE /channels/{thread.id}/thread-members/{user.id}` | ADA | `DCC_RemoveThreadMember` |

### Invite (11 item: 11 ADA, 0 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/invites` | ADA | `DCC_GetChannelInvites` |
| `POST /channels/{channel.id}/invites` | ADA | `DCC_CreateChannelInvite` (max_age/max_uses/temporary/unique/target stream/embedded app) |
| `GET /invites/{invite.code}` | ADA | `DCC_GetInvite` (with_counts/with_expiration/scheduled_event_id) |
| `DELETE /invites/{invite.code}` | ADA | `DCC_DeleteInvite` + audit reason |
| `GET /invites/{invite.code}/target-users` | ADA | `DCC_GetInviteTargetUsers`; body callback CSV sesuai Discord, bukan JSON |
| `PUT /invites/{invite.code}/target-users` | ADA | `DCC_UpdateInviteTargetUsers` multipart CSV dibangun dari daftar id (kosong = clear, cap lokal 10.000 id), replace-all async |
| `PUT /invites/{invite.code}/target-users/{user.id}` | ADA | `DCC_AddInviteTargetUser` |
| `DELETE /invites/{invite.code}/target-users/{user.id}` | ADA | `DCC_RemoveInviteTargetUser` |
| `POST /invites/{invite.code}/target-users/bulk-add` | ADA | `DCC_BulkAddInviteTargetUsers` (1-1000 user id) |
| `POST /invites/{invite.code}/target-users/bulk-delete` | ADA | `DCC_BulkDeleteInviteTargetUsers` (1-1000 user id) |
| `GET /invites/{invite.code}/target-users/job-status` | ADA | `DCC_GetInviteTargetUsersJobStatus` + konstanta `DCC_INVITE_TARGET_JOB_*` |

### Emoji guild, sticker, soundboard (20 item: 20 ADA, 0 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/emojis` | ADA | `DCC_FetchGuildEmojis` + cache getter `DCC_GetCachedGuildEmojiCount`/`DCC_GetCachedGuildEmoji`/`DCC_GetEmojiId`/`DCC_IsEmojiAnimated` |
| `POST /guilds/{guild.id}/emojis` | ADA | `DCC_CreateGuildEmoji` (file lokal PNG/JPEG/GIF/WebP ≤256 KiB di-sniff jadi data-URI, atau data-URI siap pakai; roles CSV; audit reason) |
| `GET /guilds/{guild.id}/emojis/{emoji.id}` | ADA | `DCC_FetchGuildEmoji` |
| `PATCH /guilds/{guild.id}/emojis/{emoji.id}` | ADA | `DCC_ModifyGuildEmoji` (name + roles, bisa clear roles) |
| `DELETE /guilds/{guild.id}/emojis/{emoji.id}` | ADA | `DCC_DeleteGuildEmoji` (emoji ter-cache gateway tidak bisa dihapus lewat `DCC_DeleteEmoji` lokal) |
| `GET /stickers/{sticker.id}` | ADA | `DCC_FetchSticker` |
| `GET /sticker-packs` | ADA | `DCC_FetchStickerPacks` |
| `GET /sticker-packs/{pack.id}` | ADA | `DCC_FetchStickerPack` |
| `GET /guilds/{guild.id}/stickers` | ADA | `DCC_FetchGuildStickers` + cache getter `DCC_GetCachedGuildStickerCount`/`DCC_GetCachedGuildSticker` |
| `POST /guilds/{guild.id}/stickers` | ADA | `DCC_CreateGuildSticker` multipart (name/description/tags + file png/apng/gif/json ≤512 KiB) |
| `GET /guilds/{guild.id}/stickers/{sticker.id}` | ADA | `DCC_FetchGuildSticker` |
| `PATCH /guilds/{guild.id}/stickers/{sticker.id}` | ADA | `DCC_ModifyGuildSticker` (name/description/tags, description bisa di-clear) |
| `DELETE /guilds/{guild.id}/stickers/{sticker.id}` | ADA | `DCC_DeleteGuildSticker` |
| `GET /soundboard-default-sounds` | ADA | `DCC_FetchSoundboardDefaultSounds` + cache getter sound (guild kosong = default) |
| `GET /guilds/{guild.id}/soundboard-sounds` | ADA | `DCC_FetchGuildSoundboardSounds` + `DCC_GetCachedGuildSoundCount`/`DCC_GetCachedGuildSound` |
| `POST /guilds/{guild.id}/soundboard-sounds` | ADA | `DCC_CreateGuildSoundboardSound` (file MP3/Ogg ≤512 KiB di-sniff jadi data-URI atau data-URI siap pakai; volume; emoji_id XOR emoji_name; durasi ≤5 dtk ditegakkan Discord) |
| `GET /guilds/{guild.id}/soundboard-sounds/{sound.id}` | ADA | `DCC_FetchGuildSoundboardSound` |
| `PATCH /guilds/{guild.id}/soundboard-sounds/{sound.id}` | ADA | `DCC_ModifyGuildSoundboardSound` (name/volume/emoji, emoji bisa di-clear) |
| `DELETE /guilds/{guild.id}/soundboard-sounds/{sound.id}` | ADA | `DCC_DeleteGuildSoundboardSound` |
| `POST /channels/{channel.id}/send-soundboard-sound` | ADA | `DCC_SendSoundboardSound` (source_guild_id opsional); bot harus sudah join voice lewat `DCC_UpdateVoiceState`, voice transport tetap belum ada dan jalur ini belum uji live |

### Webhook (15 item: 14 ADA, 1 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/webhooks` | ADA | `DCC_GetChannelWebhooks` |
| `POST /channels/{channel.id}/webhooks` | ADA | `DCC_CreateChannelWebhook` (name, avatar data-URI, audit reason) |
| `GET /guilds/{guild.id}/webhooks` | ADA | `DCC_GetGuildWebhooks` |
| `GET /webhooks/{webhook.id}` | ADA | `DCC_GetWebhook` (bot auth) |
| `GET /webhooks/{webhook.id}/{webhook.token}` | ADA | `DCC_GetWebhookWithToken` (tanpa Authorization bot, skip_auth) |
| `PATCH /webhooks/{webhook.id}` | ADA | `DCC_ModifyWebhook` (name/avatar/channel_id/audit reason) |
| `PATCH /webhooks/{webhook.id}/{webhook.token}` | ADA | `DCC_ModifyWebhookWithToken` (name/avatar, skip_auth) |
| `DELETE /webhooks/{webhook.id}` | ADA | `DCC_DeleteWebhook` |
| `DELETE /webhooks/{webhook.id}/{webhook.token}` | ADA | `DCC_DeleteWebhookWithToken` (skip_auth) |
| `POST /webhooks/{webhook.id}/{webhook.token}` | ADA | `DCC_ExecuteWebhook` (content/embeds/components JSON, username/avatar_url, tts, thread_id/wait, allowed_mentions, flags termasuk IS_COMPONENTS_V2, thread_name+applied_tags forum) + `DCC_ExecuteWebhookWithFile` multipart 1 file ≤25 MiB; payload poll belum ada (celah field) |
| `POST /webhooks/{webhook.id}/{webhook.token}/github` | PARSIAL | `DCC_ExecuteGitHubWebhook` body JSON diteruskan apa adanya, tetapi header `X-GitHub-Event` yang diharapkan Discord pada delivery GitHub asli tidak dikirim; tipe event yang butuh header bisa ditolak/diabaikan |
| `POST /webhooks/{webhook.id}/{webhook.token}/slack` | ADA | `DCC_ExecuteSlackWebhook` body JSON diteruskan apa adanya (wait/thread_id) |
| `GET /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | ADA | `DCC_GetWebhookMessage` (+ thread_id) |
| `PATCH /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | ADA | `DCC_EditWebhookMessage` (content/embeds/components/allowed_mentions/flags, bisa clear) |
| `DELETE /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | ADA | `DCC_DeleteWebhookMessage` (+ thread_id) |

### Interaction: callback, original response, followup (8 item: 0 ADA, 8 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /interactions/{interaction.id}/{interaction.token}/callback` | PARSIAL | `DCC_CreateInteractionResponse` semua type (1/4/5/6/7/8/9/12) + with_response dan wrapper typed defer/defer-update/update/autocomplete/modal-JSON; tetapi application command sudah di-auto-defer type 5 sebelum Pawn, jadi initial response pilihan script (mis. ephemeral) untuk command tidak bisa dipilih |
| `GET /webhooks/{application.id}/{interaction.token}/messages/@original` | PARSIAL | `DCC_GetOriginalInteractionResponse`; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/@original` | PARSIAL | `DCC_EditOriginalInteractionResponse` data_json penuh, di samping jalur lama `DCC_SendInteractionMessage`/`DCC_SendInteractionEmbed` sesudah auto-defer; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/@original` | PARSIAL | `DCC_DeleteOriginalInteractionResponse`; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |
| `POST /webhooks/{application.id}/{interaction.token}` | PARSIAL | `DCC_CreateInteractionFollowup` data_json + wait; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit; urutan sampai vs auto-defer tidak dijamin (bucket HTTP berbeda) |
| `GET /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | PARSIAL | `DCC_GetInteractionFollowup`; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | PARSIAL | `DCC_EditInteractionFollowup`; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | PARSIAL | `DCC_DeleteInteractionFollowup`; native typed ada, tetapi id `DCC_Interaction` dihapus sesudah forward yang mengantarkannya kembali, jadi native hanya bisa diantre sinkron di dalam forward itu; susulan dari timer/REST callback tidak bisa walau token Discord berlaku 15 menit |

### Auto-moderation, scheduled event, stage instance, voice state (19 item: 19 ADA, 0 PARSIAL, 0 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/auto-moderation/rules` | ADA | `DCC_FetchAutoModRules` |
| `POST /guilds/{guild.id}/auto-moderation/rules` | ADA | `DCC_CreateAutoModRule` typed tervalidasi (event/trigger/preset/action, trigger_metadata + actions JSON per trigger, exempt roles/channels, audit reason) |
| `GET /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | ADA | `DCC_FetchAutoModRule` |
| `PATCH /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | ADA | `DCC_ModifyAutoModRule` (metadata divalidasi bentuk generik karena trigger existing tidak diketahui lokal; kecocokan dinilai Discord) |
| `DELETE /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | ADA | `DCC_DeleteAutoModRule` + audit reason |
| `GET /guilds/{guild.id}/scheduled-events` | ADA | `DCC_FetchGuildScheduledEvents` (with_user_count) |
| `POST /guilds/{guild.id}/scheduled-events` | ADA | `DCC_CreateGuildScheduledEvent` (entity stage/voice/external, ISO8601, image data-URI, recurrence_rule JSON, audit reason) |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | ADA | `DCC_FetchGuildScheduledEvent` |
| `PATCH /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | ADA | `DCC_ModifyGuildScheduledEvent`; beralih ke EXTERNAL dalam satu call wajib channel/end/location sekaligus |
| `DELETE /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | ADA | `DCC_DeleteGuildScheduledEvent` + audit reason |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}/users` | ADA | `DCC_FetchGuildScheduledEventUsers` (limit/with_member/before/after) |
| `POST /stage-instances` | ADA | `DCC_CreateStageInstance` |
| `GET /stage-instances/{channel.id}` | ADA | `DCC_GetStageInstance` + getter cache topic/privacy |
| `PATCH /stage-instances/{channel.id}` | ADA | `DCC_ModifyStageInstance` |
| `DELETE /stage-instances/{channel.id}` | ADA | `DCC_DeleteStageInstance` |
| `GET /guilds/{guild.id}/voice-states/@me` | ADA | `DCC_GetGuildVoiceState` dengan user_id kosong = @me |
| `GET /guilds/{guild.id}/voice-states/{user.id}` | ADA | `DCC_GetGuildVoiceState` by snowflake; channel voice juga dari cache `DCC_GetGuildMemberVoiceChannel` |
| `PATCH /guilds/{guild.id}/voice-states/@me` | ADA | `DCC_ModifyGuildVoiceState` user_id kosong (suppress/request_to_speak_timestamp) |
| `PATCH /guilds/{guild.id}/voice-states/{user.id}` | ADA | `DCC_ModifyGuildVoiceState` (channel_id/suppress) |

### User, DM, group DM, typing (9 item: 8 ADA, 0 PARSIAL, 0 BELUM, 1 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /users/@me` | ADA | `DCC_FetchCurrentUser` + user bot dari READY di cache |
| `PATCH /users/@me` | ADA | `DCC_ModifyCurrentUser` (username/avatar/banner data-URI) |
| `GET /users/{user.id}` | ADA | `DCC_FetchUser` by snowflake (user tak ter-cache bisa) + getter cache termasuk global_name/avatar/banner/flags/premium_type |
| `POST /users/@me/channels` | ADA | `DCC_CreateDMChannel` + `DCC_CreatePrivateChannel` lama |
| `POST /users/@me/channels (group DM)` | ADA | `DCC_CreateGroupDMChannel` (access_tokens + nicks JSON dari gamemode sesudah consent user) |
| `PUT /channels/{channel.id}/recipients/{user.id}` | ADA | `DCC_AddGroupDMRecipient` dan `DCC_AddGroupDmRecipient` (dua domain, access_token tidak di-log) |
| `DELETE /channels/{channel.id}/recipients/{user.id}` | ADA | `DCC_RemoveGroupDMRecipient` dan `DCC_RemoveGroupDmRecipient` |
| `GET /users/@me/connections` | N/A | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_ListCurrentUserConnections` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token |
| `POST /channels/{channel.id}/typing` | ADA | `DCC_TriggerBotTypingIndicator` + varian callback `DCC_TriggerChannelTyping` |

### Guild template, gateway REST, lobby/activity (24 item: 15 ADA, 6 PARSIAL, 2 BELUM, 1 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/templates` | ADA | `DCC_FetchGuildTemplates` |
| `POST /guilds/{guild.id}/templates` | ADA | `DCC_CreateGuildTemplate` (name/description) |
| `PUT /guilds/{guild.id}/templates/{template.code}` | ADA | `DCC_SyncGuildTemplate` |
| `PATCH /guilds/{guild.id}/templates/{template.code}` | ADA | `DCC_ModifyGuildTemplate` |
| `DELETE /guilds/{guild.id}/templates/{template.code}` | ADA | `DCC_DeleteGuildTemplate` |
| `GET /guilds/templates/{template.code}` | ADA | `DCC_FetchGuildTemplate` |
| `POST /guilds/templates/{template.code}` | N/A | Create guild from template deprecated; native typed `DCC_CreateGuildFromTemplate` ada tetapi ditolak Discord untuk bot |
| `GET /gateway` | BELUM | Gateway URL di-hardcode ke gateway.discord.gg, endpoint ini tidak dipanggil |
| `GET /gateway/bot` | BELUM | Tanpa shard recommendation dan session start limit; plugin single-connection tanpa sharding |
| `POST /lobbies` | ADA | `DCC_CreateLobby` bot-token (metadata/members/idle_timeout) |
| `PUT /lobbies` | PARSIAL | `DCC_CreateOrJoinLobby`; native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |
| `GET /lobbies/{lobby.id}` | ADA | `DCC_FetchLobby` bot-token |
| `PATCH /lobbies/{lobby.id}` | ADA | `DCC_ModifyLobby` bot-token (members_json mengganti daftar member) |
| `DELETE /lobbies/{lobby.id}` | ADA | `DCC_DeleteLobby` bot-token |
| `PATCH /lobbies/{lobby.id}/channel-linking` | PARSIAL | `DCC_LinkLobbyChannel` (kosong = unlink); native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |
| `PUT /lobbies/{lobby.id}/members/{user.id}` | ADA | `DCC_AddLobbyMember` bot-token |
| `DELETE /lobbies/{lobby.id}/members/@me` | PARSIAL | `DCC_LeaveLobby`; native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |
| `DELETE /lobbies/{lobby.id}/members/{user.id}` | ADA | `DCC_RemoveLobbyMember` bot-token |
| `POST /lobbies/{lobby.id}/members/@me/invites` | PARSIAL | `DCC_CreateLobbyInvite` dengan user_id kosong (@me); native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |
| `POST /lobbies/{lobby.id}/members/{user.id}/invites` | ADA | `DCC_CreateLobbyInvite` dengan user_id terisi, bot-token |
| `POST /lobbies/{lobby.id}/members/bulk` | ADA | `DCC_BulkUpdateLobbyMembers` bot-token (1-25 member) |
| `PUT /lobbies/{lobby.id}/messages/{message.id}/moderation-metadata` | ADA | `DCC_SetLobbyMessageModerationMetadata` bot-token |
| `GET /lobbies/{lobby.id}/messages` | PARSIAL | `DCC_FetchLobbyMessages`; native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |
| `POST /lobbies/{lobby.id}/messages` | PARSIAL | `DCC_SendLobbyMessage`; native typed ada dan ditandai `[Bearer]` di .inc, tetapi endpoint ini mensyaratkan OAuth2 bearer `sdk.social_layer`; dengan bot token plugin diperkirakan 401 dan status itu terlihat di callback. Dihitung PARSIAL (tetap di penyebut), bukan N/A: endpoint social-layer aplikasi ini bagian target ledger dan bukan flow consent/deprecated, jadi mengeluarkannya dari penyebut akan menggelembungkan persen |

### Alias deprecated (dihitung terpisah, bukan target implementasi) (3 item: 0 ADA, 0 PARSIAL, 0 BELUM, 3 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/pins` | N/A | Deprecated, pengganti GET /channels/{channel.id}/messages/pins yang kini ADA |
| `PUT /channels/{channel.id}/pins/{message.id}` | N/A | Deprecated, pengganti PUT messages/pins yang kini ADA |
| `DELETE /channels/{channel.id}/pins/{message.id}` | N/A | Deprecated, pengganti DELETE messages/pins yang kini ADA |

## Tabel gateway dispatch event

Total 79 dispatch: 65 ADA, 8 PARSIAL, 6 BELUM, 0 N/A.

| Event | Status | Pemetaan / catatan |
|---|---|---|
| `READY` | PARSIAL | Internal inisialisasi cache guild/user/channel/command dan session_id; tanpa forward Pawn, resume_gateway_url dan application flags diabaikan |
| `RESUMED` | BELUM | Ada di enum dan map WebSocket, tanpa handler dan tanpa forward (resume ditangani internal) |
| `RATE_LIMITED` | BELUM | Ada di enum dan map WebSocket, tanpa handler; rate limit gateway opcode tidak diteruskan ke Pawn |
| `APPLICATION_COMMAND_PERMISSIONS_UPDATE` | ADA | `DCC_OnApplicationCommandPermissionsUpdate` (command_id/guild_id snowflake + permissions JSON) |
| `AUTO_MODERATION_RULE_CREATE` | ADA | `DCC_OnAutoModerationRuleCreate` (guild/rule/name/event/trigger/enabled/creator); intent AUTO_MODERATION_CONFIGURATION termasuk default |
| `AUTO_MODERATION_RULE_UPDATE` | ADA | `DCC_OnAutoModerationRuleUpdate` |
| `AUTO_MODERATION_RULE_DELETE` | ADA | `DCC_OnAutoModerationRuleDelete` |
| `AUTO_MODERATION_ACTION_EXECUTION` | ADA | `DCC_OnAutoModerationActionExecution` (guild/rule/trigger/user/channel/message/alert/content/matched/action); intent AUTO_MODERATION_EXECUTION termasuk default |
| `CHANNEL_CREATE` | ADA | `DCC_OnChannelCreate` |
| `CHANNEL_UPDATE` | ADA | `DCC_OnChannelUpdate`; channel tak ter-cache kini di-upsert dengan type benar, bukan dibuang |
| `CHANNEL_DELETE` | ADA | `DCC_OnChannelDelete`; channel tak ter-cache disintetis dari payload, forward tetap sekali lalu erase |
| `CHANNEL_INFO` | ADA | `DCC_OnChannelInfo` (guild_id + channels JSON), jawaban Request Channel Info opcode 43 |
| `CHANNEL_PINS_UPDATE` | ADA | `DCC_OnChannelPinsUpdate` (channel/guild + snowflake + last_pin_timestamp, tetap terpicu walau tak ter-cache) |
| `THREAD_CREATE` | ADA | `DCC_OnThreadCreate`; thread di-upsert ke cache dengan type 10-12 |
| `THREAD_UPDATE` | ADA | `DCC_OnThreadUpdate`; cache thread diperbarui |
| `THREAD_DELETE` | ADA | `DCC_OnThreadDelete` selagi ter-cache (payload parsial disintetis bila perlu), lalu cache di-erase |
| `THREAD_LIST_SYNC` | ADA | `DCC_OnThreadListSync`; semua thread terdaftar di-upsert, thread basi channel yang di-sync di-prune |
| `THREAD_MEMBER_UPDATE` | ADA | `DCC_OnThreadMemberUpdate` (thread tak ter-cache = invalid, user_id tetap terkirim) |
| `THREAD_MEMBERS_UPDATE` | ADA | `DCC_OnThreadMembersUpdate`; member_count cache diperbarui |
| `ENTITLEMENT_CREATE` | ADA | `DCC_OnEntitlementCreate` (entitlement/sku/application/user/guild/type/deleted/consumed/starts/ends) |
| `ENTITLEMENT_UPDATE` | ADA | `DCC_OnEntitlementUpdate` |
| `ENTITLEMENT_DELETE` | ADA | `DCC_OnEntitlementDelete` |
| `GUILD_CREATE` | ADA | `DCC_OnGuildCreate`; juga jalur lazy-load guild saat connect |
| `GUILD_UPDATE` | ADA | `DCC_OnGuildUpdate`; field guild yang disimpan hanya name dan owner_id |
| `GUILD_DELETE` | ADA | `DCC_OnGuildDelete`; unavailable karena outage dan bot keluar/kick tidak dibedakan ke Pawn |
| `GUILD_AUDIT_LOG_ENTRY_CREATE` | ADA | `DCC_OnGuildAuditLogEntryCreate` (guild/entry/user/action_type/target/reason) |
| `GUILD_BAN_ADD` | ADA | `DCC_OnGuildBanAdd` (guild/user/username, user ikut di-cache, cache ban diperbarui) |
| `GUILD_BAN_REMOVE` | ADA | `DCC_OnGuildBanRemove` |
| `GUILD_EMOJIS_UPDATE` | ADA | `DCC_OnGuildEmojisUpdate`; cache emoji guild di-refresh EmojiManager sebelum forward, getter cache tersedia |
| `GUILD_STICKERS_UPDATE` | ADA | `DCC_OnGuildStickersUpdate`; cache sticker di-refresh sebelum forward, getter cache tersedia |
| `GUILD_INTEGRATIONS_UPDATE` | ADA | `DCC_OnGuildIntegrationsUpdate` |
| `GUILD_MEMBER_ADD` | ADA | `DCC_OnGuildMemberAdd` |
| `GUILD_MEMBER_REMOVE` | ADA | `DCC_OnGuildMemberRemove`; hanya bila guild dan user ter-cache |
| `GUILD_MEMBER_UPDATE` | ADA | `DCC_OnGuildMemberUpdate`; nickname dan roles diperbarui, field member lain tidak disimpan |
| `GUILD_MEMBERS_CHUNK` | PARSIAL | Internal mengisi cache member; tanpa forward, nonce dan presences diabaikan |
| `GUILD_ROLE_CREATE` | ADA | `DCC_OnGuildRoleCreate` |
| `GUILD_ROLE_UPDATE` | ADA | `DCC_OnGuildRoleUpdate` |
| `GUILD_ROLE_DELETE` | ADA | `DCC_OnGuildRoleDelete` |
| `GUILD_SCHEDULED_EVENT_CREATE` | ADA | `DCC_OnGuildScheduledEventCreate` (guild/event/channel/creator/name/entity/status/start/end/user_count); intent GUILD_SCHEDULED_EVENTS termasuk default |
| `GUILD_SCHEDULED_EVENT_UPDATE` | ADA | `DCC_OnGuildScheduledEventUpdate` |
| `GUILD_SCHEDULED_EVENT_DELETE` | ADA | `DCC_OnGuildScheduledEventDelete` |
| `GUILD_SCHEDULED_EVENT_USER_ADD` | ADA | `DCC_OnGuildScheduledEventUserAdd` (guild/event/user) |
| `GUILD_SCHEDULED_EVENT_USER_REMOVE` | ADA | `DCC_OnGuildScheduledEventUserRemove` |
| `GUILD_SOUNDBOARD_SOUND_CREATE` | ADA | `DCC_OnGuildSoundboardSoundCreate` (guild/sound/name), cache sound di-refresh sebelum forward |
| `GUILD_SOUNDBOARD_SOUND_UPDATE` | ADA | `DCC_OnGuildSoundboardSoundUpdate` |
| `GUILD_SOUNDBOARD_SOUND_DELETE` | ADA | `DCC_OnGuildSoundboardSoundDelete` (guild/sound) |
| `GUILD_SOUNDBOARD_SOUNDS_UPDATE` | ADA | `DCC_OnGuildSoundboardSoundsUpdate` (guild + sound_count) |
| `SOUNDBOARD_SOUNDS` | ADA | `DCC_OnSoundboardSounds` (guild + sound_count), jawaban Request Soundboard Sounds opcode 31 |
| `INTEGRATION_CREATE` | ADA | `DCC_OnIntegrationCreate` (guild/integration/name/type) |
| `INTEGRATION_UPDATE` | ADA | `DCC_OnIntegrationUpdate` |
| `INTEGRATION_DELETE` | ADA | `DCC_OnIntegrationDelete` (guild/integration/application) |
| `INTERACTION_CREATE` | PARSIAL | Type 2 application command ke callback command ter-cache, type 3 component + type 5 modal submit ke `DCC_OnInteraction`, type 4 autocomplete ke `DCC_OnAutocomplete` (option focused terbaca); type 1 ping hanya HTTP interactions yang tidak dilayani plugin, resolved data terbatas (attachment modal), locale/entitlements/authorizing owners belum terekspos, command hasil native JSON tanpa callback cache tidak terpicu |
| `INVITE_CREATE` | ADA | `DCC_OnInviteCreate` (guild/channel/code/inviter/max_age/max_uses/temporary/uses; guild kosong untuk DM), invite di-cache |
| `INVITE_DELETE` | ADA | `DCC_OnInviteDelete` |
| `MESSAGE_CREATE` | ADA | `DCC_OnMessageCreate`; isi content bergantung intent MESSAGE_CONTENT, field pesan yang disimpan terbatas, pesan dihapus dari cache sesudah callback kecuali persistent |
| `MESSAGE_UPDATE` | ADA | `DCC_OnMessageUpdate`; cache di-refresh sebelum forward, snowflake selalu terkirim walau pesan tak ter-cache (payload parsial + tak ter-cache = message invalid) |
| `MESSAGE_DELETE` | PARSIAL | `DCC_OnMessageDelete` hanya bila pesan masih ter-cache, misalnya persistent atau hasil DCC_CacheChannelMessage; pesan biasa sudah dihapus dari cache sesudah DCC_OnMessageCreate |
| `MESSAGE_DELETE_BULK` | ADA | `DCC_OnMessageDeleteBulk` (maks 100 message_id); cache di-evict sesudah forward |
| `MESSAGE_REACTION_ADD` | PARSIAL | `DCC_OnMessageReaction` type REACTION_ADD, hanya bila pesan dan user ter-cache |
| `MESSAGE_REACTION_REMOVE` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE, hanya bila pesan dan user ter-cache |
| `MESSAGE_REACTION_REMOVE_ALL` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE_ALL, hanya bila pesan ter-cache, user dan emoji invalid |
| `MESSAGE_REACTION_REMOVE_EMOJI` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE_EMOJI, hanya bila pesan ter-cache, user invalid |
| `MESSAGE_POLL_VOTE_ADD` | ADA | `DCC_OnMessagePollVoteAdd` (snowflake + answer_id); butuh intent poll yang kini termasuk default |
| `MESSAGE_POLL_VOTE_REMOVE` | ADA | `DCC_OnMessagePollVoteRemove`; butuh intent poll yang kini termasuk default |
| `PRESENCE_UPDATE` | ADA | `DCC_OnPresenceUpdate` (status + activities/client_status sebagai JSON ringkas) di samping jalur lama status cache + `DCC_OnGuildMemberUpdate` |
| `STAGE_INSTANCE_CREATE` | ADA | `DCC_OnStageInstanceCreate` (channel/topic/privacy_level); state stage disimpan di cache channel |
| `STAGE_INSTANCE_UPDATE` | ADA | `DCC_OnStageInstanceUpdate` |
| `STAGE_INSTANCE_DELETE` | ADA | `DCC_OnStageInstanceDelete`; state stage dikosongkan sesudah forward, channel tetap ada |
| `SUBSCRIPTION_CREATE` | ADA | `DCC_OnSubscriptionCreate` (subscription/user/sku_ids/entitlement_ids/status/period/canceled_at) |
| `SUBSCRIPTION_UPDATE` | ADA | `DCC_OnSubscriptionUpdate` |
| `SUBSCRIPTION_DELETE` | ADA | `DCC_OnSubscriptionDelete` |
| `TYPING_START` | ADA | `DCC_OnTypingStart` (channel/guild/user + snowflake + timestamp) |
| `USER_UPDATE` | ADA | `DCC_OnUserUpdate`; handler aktif + terdaftar di map WebSocket sejak gelombang kestabilan 2 (belum uji live) |
| `VOICE_CHANNEL_EFFECT_SEND` | BELUM | Ada di enum dan map WebSocket, tanpa handler |
| `VOICE_CHANNEL_STATUS_UPDATE` | BELUM | Ada di enum dan map WebSocket, tanpa handler; REST set status (`DCC_SetVoiceChannelStatus`) dan jawaban opcode 43 (`DCC_OnChannelInfo`) sudah ADA |
| `VOICE_CHANNEL_START_TIME_UPDATE` | BELUM | Ada di enum dan map WebSocket, tanpa handler; terbaca lewat `DCC_OnChannelInfo` bila diminta opcode 43 |
| `VOICE_STATE_UPDATE` | ADA | `DCC_OnVoiceStateUpdate` field penuh (mute/deaf/self_mute/self_deaf/stream/video/suppress/request_to_speak_timestamp/session_id, snowflake selalu asli) di samping forward lama channel-saja |
| `VOICE_SERVER_UPDATE` | BELUM | Ada di enum dan map WebSocket, tanpa handler; voice transport belum ada |
| `WEBHOOKS_UPDATE` | ADA | `DCC_OnWebhooksUpdate` (guild/channel) |

## Tabel gateway send event

| Event | Status | Pemetaan / catatan |
|---|---|---|
| Heartbeat (op 1) | ADA | Internal berkala; heartbeat request dari Discord juga dijawab lewat jalur yang sama |
| Identify (op 2) | PARSIAL | Token, intents dari env/config, large_threshold 100, properties lama berawalan dolar; shard [0,1] + presence awal ada; tanpa compress/capabilities/native Pawn, multi-shard belum |
| Resume (op 6) | ADA | Internal session_id+seq, resume_gateway_url dari READY dipakai, hanya sesudah Hello |
| Request Guild Members (op 8) | PARSIAL | Internal saja query kosong limit 0; tanpa native Pawn, user_ids, presences, nonce |
| Request Soundboard Sounds (op 31) | ADA | `DCC_RequestSoundboardSounds` native Pawn (CSV 1-100 guild); jawaban lewat `DCC_OnSoundboardSounds` |
| Request Channel Info (op 43) | ADA | `DCC_RequestChannelInfo` native Pawn (fields status/voice_start_time); jawaban lewat `DCC_OnChannelInfo` |
| Update Voice State (op 4) | ADA | `DCC_UpdateVoiceState` native Pawn (join/move/leave signalling, self mute/deaf); voice transport UDP/Opus tetap belum ada, itu subsistem tersendiri bukan item opcode ini |
| Update Presence (op 3) | PARSIAL | `DCC_SetBotPresenceStatus` dan `DCC_SetBotActivity`; activity hanya type 0 playing dan name, payload activities array, tanpa url/state/emoji/timestamps/assets/party/secrets/buttons dan tipe activity selain playing |

## Tabel gateway receive opcode (non-dispatch)

| Event | Status | Pemetaan / catatan |
|---|---|---|
| Hello (op 10) | ADA | Internal, heartbeat_interval dipakai |
| Reconnect (op 7) | ADA | Internal, disconnect dan reconnect/resume |
| Invalid Session (op 9) | ADA | d=true resume; d=false jeda acak 1-5 dtk + session dibersihkan + identify |
| Heartbeat ACK (op 11) | ADA | Internal + deteksi zombie (ACK hilang -> tutup 4000 + resume) |

## Tabel gateway intent

Total 21 intent: semua termasuk default ALL_INTENTS 53608447, konstanta bernama DCC_INTENT_* tersedia di .inc; mask kustom tetap bisa lewat DCC_BOT_INTENTS/discord_bot_intents. Nilai bit dan status privileged mengikuti dokumentasi gateway Discord.

| Intent | Bit | Nilai | Privileged | Status | Catatan |
|---|---:|---:|---|---|---|
| `GUILDS` | 1<<0 | 1 | - | ADA | Termasuk default 131071 |
| `GUILD_MEMBERS` | 1<<1 | 2 | privileged | ADA | Termasuk default; harus diaktifkan di Developer Portal |
| `GUILD_MODERATION` | 1<<2 | 4 | - | ADA | Termasuk default; nama lama GUILD_BANS |
| `GUILD_EXPRESSIONS` | 1<<3 | 8 | - | ADA | Termasuk default; nama lama GUILD_EMOJIS_AND_STICKERS |
| `GUILD_INTEGRATIONS` | 1<<4 | 16 | - | ADA | Termasuk default |
| `GUILD_WEBHOOKS` | 1<<5 | 32 | - | ADA | Termasuk default |
| `GUILD_INVITES` | 1<<6 | 64 | - | ADA | Termasuk default |
| `GUILD_VOICE_STATES` | 1<<7 | 128 | - | ADA | Termasuk default |
| `GUILD_PRESENCES` | 1<<8 | 256 | privileged | ADA | Termasuk default; harus diaktifkan di Developer Portal |
| `GUILD_MESSAGES` | 1<<9 | 512 | - | ADA | Termasuk default |
| `GUILD_MESSAGE_REACTIONS` | 1<<10 | 1024 | - | ADA | Termasuk default |
| `GUILD_MESSAGE_TYPING` | 1<<11 | 2048 | - | ADA | Termasuk default |
| `DIRECT_MESSAGES` | 1<<12 | 4096 | - | ADA | Termasuk default |
| `DIRECT_MESSAGE_REACTIONS` | 1<<13 | 8192 | - | ADA | Termasuk default |
| `DIRECT_MESSAGE_TYPING` | 1<<14 | 16384 | - | ADA | Termasuk default |
| `MESSAGE_CONTENT` | 1<<15 | 32768 | privileged | ADA | Termasuk default; harus diaktifkan di Developer Portal, bukan event melainkan akses field content/embeds/attachments/components/poll |
| `GUILD_SCHEDULED_EVENTS` | 1<<16 | 65536 | - | ADA | Termasuk default |
| `AUTO_MODERATION_CONFIGURATION` | 1<<20 | 1048576 | - | ADA | Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc |
| `AUTO_MODERATION_EXECUTION` | 1<<21 | 2097152 | - | ADA | Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc |
| `GUILD_MESSAGE_POLLS` | 1<<24 | 16777216 | - | ADA | Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc |
| `DIRECT_MESSAGE_POLLS` | 1<<25 | 33554432 | - | ADA | Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc |

## Kesenjangan field-level dan permukaan non-endpoint (tidak dihitung terpisah)

Bagian ini menjelaskan kenapa banyak baris berstatus PARSIAL, dan apa yang harus ikut dibangun agar setara discord.js, bukan sekadar menambah endpoint:

- **Objek guild**: cache kini menyimpan description, icon/banner/splash hash, vanity, locale, system/rules/public-updates/afk/widget channel id, verification/mfa/premium/nsfw/filter/notification level, afk_timeout, system_channel_flags, member + approximate counts, features, emoji/sticker count, dengan getter untuk sebagian; field selebihnya terbaca dari body JSON `DCC_FetchGuild`.
- **Objek channel**: cache kini menyimpan bitrate, user_limit, rate_limit_per_user, flags, default archive/thread-rate/sort/layout, thread metadata (archived/locked/invitable), owner_id, last_message_id, member/message_count, applied_tags, parent snowflake, stage topic/privacy, dengan getter untuk sebagian. Permission overwrites, rtc_region, dan video_quality_mode belum terekspos dari cache (terbaca dari body `DCC_FetchChannel`).
- **Objek message**: cache kini juga menyimpan type, pinned, flags, timestamp, edited_timestamp, webhook_id, referenced_message_id, jumlah attachment/embed/sticker, has_poll; getter ada untuk type/pinned/timestamp/edited/flags/jumlah attachment+embed/has_poll. Isi attachments/embeds/reactions/poll, components, interaction metadata, dan channel mentions tetap hanya via body JSON `DCC_FetchMessage`.
- **Objek user/member**: user kini juga global_name, avatar, banner, locale, accent_color, flags, public_flags, premium_type dengan getter; clan/primary guild belum. Member dari cache tetap nickname/roles/presence/voice; field member penuh (joined_at, premium_since, deaf/mute, flags, communication_disabled_until, avatar per guild) terbaca dari body JSON fetch member dan bisa diubah lewat `DCC_ModifyGuildMember`/`DCC_ModifyCurrentGuildMember`.
- **Objek role**: kini juga icon, unicode_emoji, managed, flags, tags (JSON ringkas) dengan getter. Permissions diekspos sebagai high/low 32-bit plus konstanta `DCC_PERMISSION_*_LO/_HI` dan helper `DCC_PermissionHas`/`HasAny`/`PermissionsToString`/`FromString`.
- **Embed**: title, description, url, timestamp, color, footer, thumbnail, image, fields. Author tidak ada; hanya satu embed per pesan; tidak ada builder untuk embed yang diterima.
- **Application command**: native JSON gelombang B mengekspresikan objek penuh (type chat-input/user/message, choices, autocomplete, channel_types, min/max, localizations, contexts, integration_types, default_member_permissions, nsfw), tetapi tidak menyinkronkan cache `DCC_Command`/callback Pawn — command hasil JSON tidak terpicu sampai didaftarkan jalur lama, dan bulk overwrite bisa menghapus command yang cache masih daftar. Builder lama `DCC_CreateCommand` tetap chat-input dasar dengan deskripsi dibatasi `DCC_COMMAND_DESCRIPTION_SIZE` 32+1 di .inc, jauh di bawah batas Discord 100 karakter. Edit permission command butuh OAuth2 (2 baris PARSIAL).
- **Interaction**: autocomplete, update/deferred-update, followup, dan original response fetch/edit/delete kini ada sebagai native typed, tetapi semuanya PARSIAL karena id interaksi dihapus sesudah forward pengantarnya (retensi+TTL 15 menit belum ada) dan application command di-auto-defer sebelum Pawn. Resolved data penuh (member, role, channel, attachment selain file upload modal), locale/guild_locale, entitlements, dan authorizing integration owners tetap belum terekspos.
- **Komponen**: button dan select menu dasar, text input, file upload, label, plus builder JSON komponen V2 (section, text display, thumbnail, media gallery, file, separator, container) dan flag `IS_COMPONENTS_V2` yang bisa dikirim lewat webhook/interaction JSON. Select menu default values, channel types untuk channel select, button premium (sku_id), dan objek pawn-id untuk layout V2 belum ada; file component hanya mereferensi `attachment://`.
- **Emoji/sticker/soundboard**: objek guild ter-cache dengan getter count/handle/id/animated; field selebihnya (roles emoji, tags/format sticker, volume/emoji sound) terbaca dari body JSON fetch. Emoji aplikasi belum ada sama sekali (5 baris BELUM).
- **Webhook/invite**: body webhook memuat token di callback (skrip yang me-log body membocorkannya); execute webhook belum mendukung payload poll dan varian GitHub belum mengirim header `X-GitHub-Event`. Invite target-users replace-all dibatasi cap lokal 10.000 id.
- **Lobby/application**: 6 baris lobby Bearer dan field event-webhooks application adalah batas gelombang B (lihat ringkasan); native lobby Bearer akan menjawab 401 dengan bot token sampai ada jalur OAuth2 user-token.
- **Upload file**: multipart terpakai untuk attachment pesan satu file, create guild sticker, execute webhook with file, dan invite target-users; emoji/soundboard lewat file lokal yang di-sniff jadi data-URI, avatar/banner user lewat data-URI di `DCC_ModifyCurrentUser`. Multi-attachment pesan tetap belum.
- **Audit log reason**: parameter `audit_reason` (header `X-Audit-Log-Reason`, maks 512 tanpa karakter kontrol) tersedia pada native typed gelombang A/B yang mendukungnya (kick/ban/role/channel/message/member/emoji/webhook/invite/automod/scheduled-event dsb); native handle lama tidak berubah.
- **CDN**: tidak ada URL builder untuk avatar, guild icon/splash/banner, channel icon, role icon, emoji, sticker, attachment, dsb seperti `CDNRoutes` di discord-api-types.
- **Voice**: `DCC_UpdateVoiceState` (op 4), `DCC_RequestSoundboardSounds` (op 31), dan `DCC_RequestChannelInfo` (op 43) kini native Pawn, tetapi tidak ada voice gateway, UDP, enkripsi, Opus, atau pemutaran audio; `VOICE_SERVER_UPDATE`/`VOICE_CHANNEL_EFFECT_SEND`/`VOICE_CHANNEL_STATUS_UPDATE`/`VOICE_CHANNEL_START_TIME_UPDATE` belum ada handler. Ini subsistem tersendiri setara @discordjs/voice, bukan sekadar endpoint.
- **Sharding dan session limit**: satu koneksi gateway, tanpa `GET /gateway/bot`, tanpa shard id/count di Identify, tanpa max_concurrency.

## Urutan prioritas yang disarankan (usulan, bukan keputusan)

Selesai per gelombang domain A (21 Desember 2026): fondasi handler/forward, intent penuh + konstanta, multipart, audit reason, REST fetch by snowflake, dan domain message/guild/channel/member. Selesai per gelombang domain B (21 Desember 2026): emoji/sticker/soundboard, webhook/invite, interaction/command, auto-moderation/scheduled event/application/monetisasi/lobby, dan send-event native op 4/31/43. Sisa 22 BELUM + 37 PARSIAL:
1. BELUM REST (16): emoji aplikasi (5), application identities (5), role-connections metadata (2), computed permissions level channel (2), gateway REST `GET /gateway` + `GET /gateway/bot` (2, terkait sharding/session limit).
2. PARSIAL terbesar: retensi interaksi 15 menit + pilihan initial response command (8 baris interaction + dispatch INTERACTION_CREATE), jalur OAuth2 user-token untuk lobby Bearer (6) dan edit permission command (2), header `X-GitHub-Event` (1), field event-webhooks application (1), lalu sisa gelombang A (POST/PATCH message, create/PATCH channel, widget.png, guild message search, nick deprecated) dan send-event Identify/Request Guild Members/Update Presence.
3. Dispatch BELUM (6): `RESUMED`, `RATE_LIMITED`, dan 4 event voice (`VOICE_SERVER_UPDATE`, `VOICE_CHANNEL_EFFECT_SEND`, `VOICE_CHANNEL_STATUS_UPDATE`, `VOICE_CHANNEL_START_TIME_UPDATE`); dua terakhir sebagian terbaca lewat opcode 43.
4. Sinkronisasi cache command untuk native JSON dan verifikasi bot live atas seluruh permukaan gelombang A/B (status ledger ini hasil pembacaan kode + build hijau, bukan uji live).

## Sumber

- Kode plugin: `discord-connector.inc.in`, `src/natives.hpp`, `src/natives.cpp`, `src/natives_message.cpp`, `src/natives_guild.cpp`, `src/natives_channel.cpp`, `src/natives_member.cpp`, `src/natives_emoji.cpp`, `src/natives_webhook.cpp`, `src/natives_interaction.cpp`, `src/natives_automod.cpp`, `src/main.cpp`, `src/Bot.cpp`, `src/WebSocket.hpp`, `src/WebSocket.cpp`, `src/Channel.cpp`, `src/Guild.cpp`, `src/Message.cpp`, `src/User.cpp`, `src/Emoji.cpp`, `src/Command.cpp`, `src/CommandInteraction.cpp`, `src/Component.cpp`, `src/Http.cpp` pada repo lokal di atas.
- Discord Developer Docs, Gateway: https://docs.discord.com/developers/events/gateway
- Discord Developer Docs, Gateway Events: https://docs.discord.com/developers/events/gateway-events
- Discord Developer Docs, Opcodes and Status Codes: https://docs.discord.com/developers/topics/opcodes-and-status-codes
- Discord Developer Docs, Audit Logs Resource: https://docs.discord.com/developers/resources/audit-log
- discord-api-types (main) RoutesDeclarations, dipakai untuk enumerasi method+path REST v10: https://discord.js.org/docs/packages/discord-api-types/main/v10/RoutesDeclarations:Interface
- discord-api-types (main) GatewayDispatchEvents, disilangkan dengan daftar receive event di docs resmi: https://discord.js.org/docs/packages/discord-api-types/main/GatewayDispatchEvents:Enum

Catatan sumber: enumerasi REST mengikuti `Routes` discord-api-types cabang main yang ter-crawl 20 Desember 2026, ditambah pemisahan operasi yang di docs Discord diperlakukan berbeda pada path yang sama. Bila harness memilih target versi discord.js tertentu, ledger ini perlu dibekukan ke versi itu dan baris yang lebih baru dari target ditandai sebagai di luar target, bukan BELUM.
