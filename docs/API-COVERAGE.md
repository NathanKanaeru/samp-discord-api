# Ledger Cakupan Discord API v10 — samp-discord-api

Disusun 21 Desember 2026 dari kode repo `NathanKanaeru/samp-discord-api` (HEAD awal `ece9437`) dan dokumentasi Discord/discord.js yang diakses pada tanggal yang sama. Belum diverifikasi ke bot Discord live; status di bawah adalah hasil pembacaan kode, bukan hasil uji live.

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
| REST endpoint | 253 | 13 | 33 | 191 | 16 | 12,4% |
| Gateway dispatch event | 79 | 14 | 10 | 55 | 0 | 24,1% |
| Gateway send event | 8 | 1 | 7 | 0 | 0 | 56,3% |
| Gateway receive opcode (non-dispatch) | 4 | 4 | 0 | 0 | 0 | 100% |
| Gateway intent | 21 | 21 | 0 | 0 | 0 | 100% |
| **Total** | **365** | **54** | **49** | **246** | **16** | **22,5%** |

Jadi dari 365 item terenumerasi, 16 N/A, tersisa 349 item yang menjadi target: 54 ADA, 49 PARSIAL, 246 BELUM. Cakupan **22,5%** dengan bobot PARSIAL setengah, atau **15,5%** bila hanya ADA penuh yang dihitung. (Baseline awal 20,9%: 47/52/250; naik sesudah gelombang kestabilan 1-2 mengaktifkan USER_UPDATE dan intent penuh.)

Angka ini akan berubah bila Discord menambah endpoint/event/intent; ledger ini adalah potret per 21 Desember 2026, termasuk endpoint yang relatif baru seperti computed permissions, invite target-users, application identities, lobby, `CHANNEL_INFO`, dan voice channel status/start-time update.

## Inventaris permukaan plugin saat ini

### Native Pawn (145 deklarasi di discord-connector.inc.in)

Dari 145 deklarasi `native` di `discord-connector.inc.in`, 143 terdaftar di `native_list` pada `src/main.cpp` dan terdeklarasi di `src/natives.hpp`; dua sisanya adalah alias Pawn `DCC_GetRoleColour = DCC_GetRoleColor` dan `DCC_SetEmbedColour = DCC_SetEmbedColor`. Ada juga 2 `stock` pembungkus: `DCC_ClearBotNickname` dan `DCC_ClearBotActivity`. Nama `DCC_SetCommandPermission` hanya muncul di dalam komentar di `src/natives.cpp`, tidak terdaftar, dan tidak dihitung sebagai native yang ada.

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

### Forward/callback Pawn (18)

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

Catatan inventaris: `DCC_OnUserUpdate` aktif sejak gelombang kestabilan 2 (handler + map event); belum terverifikasi bot live. `DCC_OnGuildMemberUpdate` terpicu dari dua sumber: `GUILD_MEMBER_UPDATE` dan `PRESENCE_UPDATE`. `DCC_OnMessageReaction` menampung empat dispatch reaksi lewat enum `DCC_MessageReactionType`, tetapi hanya untuk pesan ter-cache.

### Enum dan konstanta di .inc

- `DCC_ChannelType`: hanya `GUILD_TEXT=0`, `DM=1`, `GUILD_VOICE=2`, `GROUP_DM=3`, `GUILD_CATEGORY=4`. Belum ada announcement (5), announcement thread (10), public thread (11), private thread (12), stage voice (13), directory (14), forum (15), media (16).
- `DCC_ComponentType`: action row (1), button (2), string select (3), text input (4), user select (5), role select (6), mentionable select (7), channel select (8), label (18), file upload (19). Belum ada section (9), text display (10), thumbnail (11), media gallery (12), file (13), separator (14), container (17), dan komponen V2 lain.
- `DCC_ButtonStyle`: primary, secondary, success, danger, link. Belum ada premium (6, butuh sku_id).
- `DCC_CommandOptionType`: sub-command (1), sub-command group (2), string (3), integer (4), boolean (5), user (6), channel (7), role (8). Belum ada mentionable (9), number (10), attachment (11).
- `DCC_InteractionType`: command (2), component (3), modal submit (5). Belum ada ping (1) dan autocomplete (4).
- `DCC_UserPresenceStatus` dan `DCC_BotPresenceStatus`, `DCC_TextInputStyle`, `DCC_MessageReactionType` ada. Tidak ada konstanta permission bitfield, intent, message flags, user flags, guild features, audit log action type, auto-moderation trigger/action type, atau CDN URL builder.

### Intent yang didukung

Tidak ada konstanta intent bernama di `.inc`. Intent diatur sebagai angka mentah lewat env `DCC_BOT_INTENTS` atau config `discord_bot_intents` (`src/main.cpp`), diteruskan ke Identify di `src/WebSocket.cpp`. Default-nya `ALL_INTENTS 131071` (bit 0–16), yang pada saat ditulis memang semua intent, tetapi sekarang tidak lagi: `AUTO_MODERATION_CONFIGURATION (1<<20)`, `AUTO_MODERATION_EXECUTION (1<<21)`, `GUILD_MESSAGE_POLLS (1<<24)`, dan `DIRECT_MESSAGE_POLLS (1<<25)` tidak termasuk. Nilai semua intent saat ini adalah `53608447`. Tiga intent privileged (`GUILD_MEMBERS`, `GUILD_PRESENCES`, `MESSAGE_CONTENT`) termasuk default, jadi bot yang belum mengaktifkannya di Developer Portal akan ditutup Discord dengan close code 4014; plugin mencatat pesan khusus untuk itu.

### Jalur internal yang sudah ada (bukan permukaan Pawn)

- REST base `/api/v10` di `src/Http.cpp`, dengan penanganan bucket rate limit dan 429. Tidak ada header `X-Audit-Log-Reason` di mana pun, tidak ada multipart/form-data untuk upload file, dan tidak ada `allowed_mentions`/`message_reference`/`attachments` pada pengiriman pesan.
- Gateway `wss://gateway.discord.gg/?encoding=json&v=10` di-hardcode; tanpa sharding, tanpa kompresi, tanpa `resume_gateway_url`, tanpa ETF.
- Cache guild/channel/user/role/member/message diisi dari `READY`, `GUILD_CREATE`, `GUILD_MEMBERS_CHUNK`, dan event update tertentu. Banyak getter Pawn membaca cache ini, bukan REST; objek yang belum ter-cache umumnya tidak bisa diambil.
- Enum event `WebSocket::Event` punya 63 nama dan map dispatch di `WebSocket.cpp` mengenali 58 nama dispatch unik, tetapi hanya 23 dispatch yang punya handler aktif (termasuk `READY` yang didaftarkan beberapa manager). Sisanya dibuang diam-diam. Enum juga memuat nama yang bukan dispatch Discord saat ini: `MESSAGE_CONTENT` (itu intent), `PRESENCES_REPLACE`, dan `STAGE_INSTANCE_REMOVE`.

## Tabel REST API v10 per domain

### Application command & permission (16 item: 2 ADA, 4 PARSIAL, 10 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/{application.id}/commands` | PARSIAL | Hanya internal saat inisialisasi (Command.cpp), tanpa native Pawn untuk list/fetch |
| `POST /applications/{application.id}/commands` | PARSIAL | `DCC_CreateCommand` global; hanya chat-input, name/description/options dasar; tanpa type user/message, contexts, integration_types, dm_permission, localizations, default_member_permissions, nsfw |
| `PUT /applications/{application.id}/commands` | BELUM | Bulk overwrite global belum ada |
| `GET /applications/{application.id}/commands/{command.id}` | BELUM | - |
| `PATCH /applications/{application.id}/commands/{command.id}` | BELUM | Edit command belum ada; ubah = delete + create |
| `DELETE /applications/{application.id}/commands/{command.id}` | ADA | `DCC_DeleteCommand` (command global yang dikenal plugin) |
| `GET /applications/{application.id}/guilds/{guild.id}/commands` | PARSIAL | Hanya internal saat inisialisasi, tanpa native Pawn |
| `POST /applications/{application.id}/guilds/{guild.id}/commands` | PARSIAL | `DCC_CreateCommand` dengan guild; batas field sama seperti global, allow_everyone=false hanya diterjemahkan ke default_member_permissions=0 |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands` | BELUM | Bulk overwrite guild belum ada |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | BELUM | - |
| `PATCH /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | BELUM | - |
| `DELETE /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | ADA | `DCC_DeleteCommand` (command guild yang dikenal plugin) |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | BELUM | - |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | BELUM | Kode permission di Command.cpp dan native DCC_SetCommandPermission di natives.cpp masih dikomentari, tidak terdaftar |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/permissions` | BELUM | Semua permission command di guild belum ada |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/permissions` | BELUM | - |

### Application, OAuth2, emoji aplikasi, identitas (24 item: 0 ADA, 1 PARSIAL, 15 BELUM, 8 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/@me` | BELUM | Plugin memakai varian /oauth2/applications/@me secara internal, endpoint ini sendiri tidak dipanggil dan tidak ada native |
| `PATCH /applications/@me` | BELUM | Edit application (description, icon, interactions_endpoint_url, flags, install params, dsb) belum ada |
| `GET /oauth2/applications/@me` | PARSIAL | Internal saja untuk mengambil application id saat READY, tanpa native Pawn |
| `GET /oauth2/@me` | N/A | Butuh OAuth2 bearer token user; plugin hanya bot-token |
| `GET /oauth2/authorize` | N/A | Alur consent browser OAuth2, bukan operasi bot dari Pawn |
| `POST /oauth2/token` | N/A | Penukaran code/refresh token OAuth2 user, di luar model bot-token plugin |
| `POST /oauth2/token/revoke` | N/A | Sama seperti token exchange |
| `POST /oauth2/device/authorize` | N/A | Device authorization flow untuk user, bukan bot |
| `GET /applications/{application.id}/role-connections/metadata` | BELUM | - |
| `PUT /applications/{application.id}/role-connections/metadata` | BELUM | - |
| `GET /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 token user pemilik role connection |
| `PUT /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 token user |
| `DELETE /users/@me/applications/{application.id}/role-connection` | N/A | Butuh OAuth2 token user |
| `GET /applications/{application.id}/emojis` | BELUM | Emoji aplikasi belum ada; DCC_CreateEmoji hanya objek lokal untuk reaksi/komponen |
| `POST /applications/{application.id}/emojis` | BELUM | - |
| `GET /applications/{application.id}/emojis/{emoji.id}` | BELUM | - |
| `PATCH /applications/{application.id}/emojis/{emoji.id}` | BELUM | - |
| `DELETE /applications/{application.id}/emojis/{emoji.id}` | BELUM | - |
| `GET /applications/{application.id}/activity-instances/{instance_id}` | BELUM | Embedded Activities, belum ada |
| `GET /applications/{application.id}/application-identities/{provider_type}/{provider_issued_user_id}` | BELUM | - |
| `GET /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | BELUM | - |
| `PATCH /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | BELUM | - |
| `GET /users/{user.id}/application-identities/{application.id}` | BELUM | - |
| `POST /users/{user.id}/application-identities/{application.id}/{provider_type}/{provider_issued_user_id}/delete` | BELUM | - |

### Monetisasi: SKU, entitlement, subscription (8 item: 0 ADA, 0 PARSIAL, 8 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /applications/{application.id}/skus` | BELUM | - |
| `GET /applications/{application.id}/entitlements` | BELUM | - |
| `POST /applications/{application.id}/entitlements` | BELUM | Buat test entitlement belum ada |
| `GET /applications/{application.id}/entitlements/{entitlement.id}` | BELUM | - |
| `DELETE /applications/{application.id}/entitlements/{entitlement.id}` | BELUM | - |
| `POST /applications/{application.id}/entitlements/{entitlement.id}/consume` | BELUM | - |
| `GET /skus/{sku.id}/subscriptions` | BELUM | - |
| `GET /skus/{sku.id}/subscriptions/{subscription.id}` | BELUM | - |

### Guild inti, widget, welcome, onboarding, audit, integration (27 item: 0 ADA, 2 PARSIAL, 23 BELUM, 2 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /guilds` | N/A | Deprecated dan bot tidak bisa membuat guild |
| `GET /guilds/{guild.id}` | PARSIAL | Dari cache GUILD_CREATE; getter hanya id, name, owner_id, roles, members, channels; tanpa REST fetch dan with_counts |
| `PATCH /guilds/{guild.id}` | PARSIAL | `DCC_SetGuildName` hanya name; tanpa icon, splash, banner, owner, region, afk, system channel, verification, dsb |
| `DELETE /guilds/{guild.id}` | N/A | Deprecated, hanya owner guild |
| `GET /guilds/{guild.id}/preview` | BELUM | - |
| `GET /guilds/{guild.id}/widget` | BELUM | - |
| `PATCH /guilds/{guild.id}/widget` | BELUM | - |
| `GET /guilds/{guild.id}/widget.json` | BELUM | - |
| `GET /guilds/{guild.id}/widget.png` | BELUM | - |
| `GET /guilds/{guild.id}/vanity-url` | BELUM | - |
| `GET /guilds/{guild.id}/welcome-screen` | BELUM | - |
| `PATCH /guilds/{guild.id}/welcome-screen` | BELUM | - |
| `GET /guilds/{guild.id}/onboarding` | BELUM | - |
| `PUT /guilds/{guild.id}/onboarding` | BELUM | - |
| `PUT /guilds/{guild.id}/incident-actions` | BELUM | Invites/paused DMs incident actions belum ada |
| `POST /guilds/{guild.id}/mfa` | BELUM | Modify guild MFA level belum ada |
| `GET /guilds/{guild.id}/audit-logs` | BELUM | Audit log REST belum ada, event gateway-nya juga tanpa handler |
| `GET /guilds/{guild.id}/integrations` | BELUM | - |
| `DELETE /guilds/{guild.id}/integrations/{integration.id}` | BELUM | - |
| `GET /guilds/{guild.id}/invites` | BELUM | Lihat juga domain Invite |
| `GET /guilds/{guild.id}/regions` | BELUM | Voice regions guild belum ada |
| `GET /voice/regions` | BELUM | - |
| `GET /guilds/{guild.id}/messages/search` | BELUM | Search messages in guild belum ada |
| `GET /guilds/{guild.id}/member-verification` | BELUM | Member verification, ditandai unstable di discord-api-types |
| `PATCH /guilds/{guild.id}/member-verification` | BELUM | Unstable |
| `GET /guilds/{guild.id}/permissions/member/{user.id}` | BELUM | Computed permissions member, endpoint baru |
| `GET /guilds/{guild.id}/permissions/role/{role.id}` | BELUM | Computed permissions role, endpoint baru |

### Channel & permission overwrite (12 item: 1 ADA, 5 PARSIAL, 6 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/channels` | PARSIAL | Dari cache; `DCC_GetGuildChannel` dan `DCC_GetGuildChannelCount`, tanpa REST fetch |
| `POST /guilds/{guild.id}/channels` | PARSIAL | `DCC_CreateGuildChannel` hanya name dan type; enum type Pawn hanya 0-4, tanpa topic, parent, overwrites, bitrate, user_limit, rate_limit, forum tags, default sort/reaction, dsb |
| `PATCH /guilds/{guild.id}/channels` | PARSIAL | Bulk posisi tidak dipanggil; yang ada `DCC_SetChannelPosition` per channel lewat PATCH /channels/{id} |
| `GET /channels/{channel.id}` | PARSIAL | Dari cache; getter id, type, guild, name, topic, position, nsfw, parent; tanpa REST fetch dan field lain |
| `PATCH /channels/{channel.id}` | PARSIAL | Setter terpisah name, topic, position, nsfw, parent_category; tanpa bitrate, user_limit, rate_limit_per_user, overwrites, archived/locked, applied_tags, default_auto_archive_duration, flags, dsb |
| `DELETE /channels/{channel.id}` | ADA | `DCC_DeleteChannel`; juga menutup DM/group DM/thread |
| `PUT /channels/{channel.id}/permissions/{overwrite.id}` | BELUM | Edit channel permission overwrite belum ada sama sekali |
| `DELETE /channels/{channel.id}/permissions/{overwrite.id}` | BELUM | - |
| `GET /channels/{channel.id}/permissions/member/{user.id}` | BELUM | Computed permissions member di channel, endpoint baru |
| `GET /channels/{channel.id}/permissions/role/{role.id}` | BELUM | Computed permissions role di channel, endpoint baru |
| `POST /channels/{channel.id}/followers` | BELUM | Follow announcement channel belum ada |
| `PUT /channels/{channel.id}/voice-status` | BELUM | Set voice channel status belum ada |

### Member, role, ban, prune (27 item: 5 ADA, 12 PARSIAL, 9 BELUM, 1 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/members` | PARSIAL | Cache member dari GUILD_CREATE, chunk, dan Request Guild Members internal; `DCC_GetGuildMember`/`Count`; tanpa REST list, limit, after |
| `GET /guilds/{guild.id}/members/{user.id}` | PARSIAL | Dari cache; nickname, roles, presence status, voice channel; tanpa REST fetch dan field member lain |
| `PUT /guilds/{guild.id}/members/{user.id}` | N/A | Add guild member butuh OAuth2 access_token user yang memberi consent; di luar model bot-token plugin |
| `PATCH /guilds/{guild.id}/members/{user.id}` | PARSIAL | `DCC_SetGuildMemberNickname` dan `DCC_SetGuildMemberVoiceChannel`; tanpa roles array, mute, deaf, flags, communication_disabled_until (timeout) |
| `DELETE /guilds/{guild.id}/members/{user.id}` | ADA | `DCC_RemoveGuildMember` (kick); tanpa audit log reason |
| `PATCH /guilds/{guild.id}/members/@me` | PARSIAL | Modify current member belum dipakai; nickname bot masih lewat endpoint nick lama di bawah, tanpa avatar/banner/bio per guild |
| `PATCH /guilds/{guild.id}/members/@me/nick` | PARSIAL | `DCC_SetBotNickname`; endpoint deprecated, penggantinya PATCH members/@me |
| `PUT /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | ADA | `DCC_AddGuildMemberRole`; tanpa audit log reason |
| `DELETE /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | ADA | `DCC_RemoveGuildMemberRole`; tanpa audit log reason |
| `GET /guilds/{guild.id}/members/search` | BELUM | Search guild members belum ada |
| `GET /users/@me/guilds/{guild.id}/member` | BELUM | Current user guild member belum ada |
| `GET /users/@me/guilds` | PARSIAL | Dari cache; `DCC_GetAllGuilds`, tanpa REST fetch, before/after/limit, with_counts |
| `DELETE /users/@me/guilds/{guild.id}` | BELUM | Leave guild belum ada |
| `GET /guilds/{guild.id}/roles` | PARSIAL | Dari cache; `DCC_GetGuildRole`/`Count`, tanpa REST fetch |
| `POST /guilds/{guild.id}/roles` | PARSIAL | `DCC_CreateGuildRole` hanya name; tanpa permissions, color, hoist, mentionable, icon, unicode_emoji saat create |
| `PATCH /guilds/{guild.id}/roles` | PARSIAL | `DCC_SetGuildRolePosition` satu role per panggilan; tanpa bulk array dan audit reason |
| `GET /guilds/{guild.id}/roles/{role.id}` | PARSIAL | Dari cache; id, name, color, permissions, hoist, position, mentionable; tanpa icon, unicode_emoji, flags, tags, managed |
| `PATCH /guilds/{guild.id}/roles/{role.id}` | PARSIAL | Setter terpisah name, permissions, color, hoist, mentionable; tanpa icon dan unicode_emoji |
| `DELETE /guilds/{guild.id}/roles/{role.id}` | ADA | `DCC_DeleteGuildRole`; tanpa audit log reason |
| `GET /guilds/{guild.id}/roles/member-counts` | BELUM | - |
| `GET /guilds/{guild.id}/bans` | BELUM | List bans belum ada |
| `GET /guilds/{guild.id}/bans/{user.id}` | BELUM | Get ban belum ada |
| `PUT /guilds/{guild.id}/bans/{user.id}` | PARSIAL | `DCC_CreateGuildMemberBan`; reason dikirim sebagai query string tanpa URL-encoding, tanpa delete_message_seconds, dan hanya untuk member ter-cache |
| `DELETE /guilds/{guild.id}/bans/{user.id}` | ADA | `DCC_RemoveGuildMemberBan`; butuh handle DCC_User dari cache, tanpa audit log reason |
| `POST /guilds/{guild.id}/bulk-ban` | BELUM | - |
| `GET /guilds/{guild.id}/prune` | BELUM | Get guild prune count belum ada |
| `POST /guilds/{guild.id}/prune` | BELUM | Begin guild prune belum ada |

### Message, reaction, pin, poll (18 item: 4 ADA, 3 PARSIAL, 11 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/messages` | BELUM | Get channel message history belum ada |
| `POST /channels/{channel.id}/messages` | PARSIAL | `DCC_SendChannelMessage`, `DCC_SendChannelMessageEx`, `DCC_SendChannelEmbedMessage`; content, satu embed, components; tanpa file/attachment upload, reply/message_reference, allowed_mentions, tts, flags, sticker_ids, poll, nonce, thread_name/forum post, soundboard, enforce_nonce |
| `GET /channels/{channel.id}/messages/{message.id}` | PARSIAL | `DCC_CacheChannelMessage` fetch dan cache satu pesan; getter pesan terbatas, lihat catatan field |
| `PATCH /channels/{channel.id}/messages/{message.id}` | PARSIAL | `DCC_EditMessage` content dan embed; payload memakai field embed tunggal, tanpa components, flags, allowed_mentions, attachments |
| `DELETE /channels/{channel.id}/messages/{message.id}` | ADA | `DCC_DeleteMessage`; tanpa audit log reason |
| `POST /channels/{channel.id}/messages/bulk-delete` | BELUM | - |
| `POST /channels/{channel.id}/messages/{message.id}/crosspost` | BELUM | - |
| `PUT /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | ADA | `DCC_CreateReaction` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | BELUM | Delete own reaction belum ada; DCC_DeleteMessageReaction menghapus semua reaksi emoji itu, lebih destruktif |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/{user.id}` | BELUM | Delete user reaction belum ada |
| `GET /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | BELUM | Get reactions (list user) belum ada |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions` | ADA | `DCC_DeleteMessageReaction` tanpa emoji |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | ADA | `DCC_DeleteMessageReaction` dengan emoji |
| `GET /channels/{channel.id}/messages/pins` | BELUM | Get channel pins belum ada |
| `PUT /channels/{channel.id}/messages/pins/{message.id}` | BELUM | Pin message belum ada |
| `DELETE /channels/{channel.id}/messages/pins/{message.id}` | BELUM | Unpin message belum ada |
| `GET /channels/{channel.id}/polls/{message.id}/answers/{answer_id}` | BELUM | Get poll answer voters belum ada; membuat poll juga belum bisa karena field poll di create message tidak ada |
| `POST /channels/{channel.id}/polls/{message.id}/expire` | BELUM | Expire poll belum ada |

### Thread, forum, media (12 item: 0 ADA, 0 PARSIAL, 12 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /channels/{channel.id}/threads` | BELUM | Start thread without message dan forum/media thread belum ada |
| `POST /channels/{channel.id}/messages/{message.id}/threads` | BELUM | Start thread from message belum ada |
| `GET /guilds/{guild.id}/threads/active` | BELUM | List active guild threads belum ada |
| `GET /channels/{channel.id}/threads/archived/public` | BELUM | - |
| `GET /channels/{channel.id}/threads/archived/private` | BELUM | - |
| `GET /channels/{channel.id}/users/@me/threads/archived/private` | BELUM | List joined private archived threads belum ada |
| `GET /channels/{thread.id}/thread-members` | BELUM | - |
| `GET /channels/{thread.id}/thread-members/{user.id}` | BELUM | - |
| `PUT /channels/{thread.id}/thread-members/@me` | BELUM | Join thread belum ada |
| `PUT /channels/{thread.id}/thread-members/{user.id}` | BELUM | Add thread member belum ada |
| `DELETE /channels/{thread.id}/thread-members/@me` | BELUM | Leave thread belum ada |
| `DELETE /channels/{thread.id}/thread-members/{user.id}` | BELUM | Remove thread member belum ada |

### Invite (11 item: 0 ADA, 0 PARSIAL, 11 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/invites` | BELUM | - |
| `POST /channels/{channel.id}/invites` | BELUM | Create channel invite belum ada |
| `GET /invites/{invite.code}` | BELUM | Get invite belum ada |
| `DELETE /invites/{invite.code}` | BELUM | Delete invite belum ada |
| `GET /invites/{invite.code}/target-users` | BELUM | - |
| `PUT /invites/{invite.code}/target-users` | BELUM | - |
| `PUT /invites/{invite.code}/target-users/{user.id}` | BELUM | - |
| `DELETE /invites/{invite.code}/target-users/{user.id}` | BELUM | - |
| `POST /invites/{invite.code}/target-users/bulk-add` | BELUM | - |
| `POST /invites/{invite.code}/target-users/bulk-delete` | BELUM | - |
| `GET /invites/{invite.code}/target-users/job-status` | BELUM | - |

### Emoji guild, sticker, soundboard (20 item: 0 ADA, 0 PARSIAL, 20 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/emojis` | BELUM | List guild emojis belum ada; DCC_CreateEmoji hanya objek lokal |
| `POST /guilds/{guild.id}/emojis` | BELUM | Create guild emoji belum ada |
| `GET /guilds/{guild.id}/emojis/{emoji.id}` | BELUM | - |
| `PATCH /guilds/{guild.id}/emojis/{emoji.id}` | BELUM | - |
| `DELETE /guilds/{guild.id}/emojis/{emoji.id}` | BELUM | - |
| `GET /stickers/{sticker.id}` | BELUM | - |
| `GET /sticker-packs` | BELUM | List sticker packs belum ada |
| `GET /sticker-packs/{pack.id}` | BELUM | - |
| `GET /guilds/{guild.id}/stickers` | BELUM | - |
| `POST /guilds/{guild.id}/stickers` | BELUM | Create guild sticker belum ada, butuh multipart file |
| `GET /guilds/{guild.id}/stickers/{sticker.id}` | BELUM | - |
| `PATCH /guilds/{guild.id}/stickers/{sticker.id}` | BELUM | - |
| `DELETE /guilds/{guild.id}/stickers/{sticker.id}` | BELUM | - |
| `GET /soundboard-default-sounds` | BELUM | - |
| `GET /guilds/{guild.id}/soundboard-sounds` | BELUM | - |
| `POST /guilds/{guild.id}/soundboard-sounds` | BELUM | - |
| `GET /guilds/{guild.id}/soundboard-sounds/{sound.id}` | BELUM | - |
| `PATCH /guilds/{guild.id}/soundboard-sounds/{sound.id}` | BELUM | - |
| `DELETE /guilds/{guild.id}/soundboard-sounds/{sound.id}` | BELUM | - |
| `POST /channels/{channel.id}/send-soundboard-sound` | BELUM | - |

### Webhook (15 item: 0 ADA, 0 PARSIAL, 15 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/webhooks` | BELUM | - |
| `POST /channels/{channel.id}/webhooks` | BELUM | Create webhook belum ada |
| `GET /guilds/{guild.id}/webhooks` | BELUM | - |
| `GET /webhooks/{webhook.id}` | BELUM | - |
| `GET /webhooks/{webhook.id}/{webhook.token}` | BELUM | - |
| `PATCH /webhooks/{webhook.id}` | BELUM | - |
| `PATCH /webhooks/{webhook.id}/{webhook.token}` | BELUM | - |
| `DELETE /webhooks/{webhook.id}` | BELUM | - |
| `DELETE /webhooks/{webhook.id}/{webhook.token}` | BELUM | - |
| `POST /webhooks/{webhook.id}/{webhook.token}` | BELUM | Execute webhook belum ada; jalur webhook yang dipakai plugin hanya untuk interaction original/followup, lihat domain Interaction |
| `POST /webhooks/{webhook.id}/{webhook.token}/github` | BELUM | Execute GitHub-compatible webhook belum ada |
| `POST /webhooks/{webhook.id}/{webhook.token}/slack` | BELUM | Execute Slack-compatible webhook belum ada |
| `GET /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | BELUM | Get webhook message belum ada |
| `PATCH /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | BELUM | Edit webhook message belum ada |
| `DELETE /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | BELUM | Delete webhook message belum ada |

### Interaction: callback, original response, followup (8 item: 0 ADA, 2 PARSIAL, 6 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `POST /interactions/{interaction.id}/{interaction.token}/callback` | PARSIAL | Type 4 channel message, type 5 deferred otomatis untuk application command, type 9 modal; tanpa type 1 pong, 6 deferred update, 7 update message, 8 autocomplete result, dan query with_response |
| `GET /webhooks/{application.id}/{interaction.token}/messages/@original` | BELUM | Get original interaction response belum ada |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/@original` | PARSIAL | Internal untuk menjawab command sesudah auto-defer lewat DCC_SendInteractionMessage dan DCC_SendInteractionEmbed; tanpa native edit original tersendiri, components hanya dari jalur embed/message internal |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/@original` | BELUM | - |
| `POST /webhooks/{application.id}/{interaction.token}` | BELUM | Create followup message belum ada |
| `GET /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | BELUM | Get followup message belum ada |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | BELUM | Edit followup message belum ada |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | BELUM | Delete followup message belum ada |

### Auto-moderation, scheduled event, stage instance, voice state (19 item: 0 ADA, 1 PARSIAL, 18 BELUM, 0 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/auto-moderation/rules` | BELUM | - |
| `POST /guilds/{guild.id}/auto-moderation/rules` | BELUM | - |
| `GET /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | BELUM | - |
| `PATCH /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | BELUM | - |
| `DELETE /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | BELUM | - |
| `GET /guilds/{guild.id}/scheduled-events` | BELUM | - |
| `POST /guilds/{guild.id}/scheduled-events` | BELUM | - |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | BELUM | - |
| `PATCH /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | BELUM | - |
| `DELETE /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | BELUM | - |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}/users` | BELUM | - |
| `POST /stage-instances` | BELUM | - |
| `GET /stage-instances/{channel.id}` | BELUM | - |
| `PATCH /stage-instances/{channel.id}` | BELUM | - |
| `DELETE /stage-instances/{channel.id}` | BELUM | - |
| `GET /guilds/{guild.id}/voice-states/@me` | BELUM | - |
| `GET /guilds/{guild.id}/voice-states/{user.id}` | PARSIAL | Hanya channel voice dari cache lewat DCC_GetGuildMemberVoiceChannel; tanpa mute, deaf, self stream/video, request_to_speak_timestamp, suppress |
| `PATCH /guilds/{guild.id}/voice-states/@me` | BELUM | Modify current user voice state (suppress, request to speak) belum ada |
| `PATCH /guilds/{guild.id}/voice-states/{user.id}` | BELUM | Modify user voice state belum ada |

### User, DM, group DM, typing (9 item: 1 ADA, 3 PARSIAL, 4 BELUM, 1 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /users/@me` | PARSIAL | User bot dari READY di cache; getter name, id, discriminator, bot, verified; tanpa native khusus current user dan field lain |
| `PATCH /users/@me` | BELUM | Modify current user (username, avatar, banner) belum ada |
| `GET /users/{user.id}` | PARSIAL | Hanya user ter-cache lewat DCC_FindUserById dan getter; tanpa REST fetch user belum ter-cache |
| `POST /users/@me/channels` | PARSIAL | `DCC_CreatePrivateChannel` untuk DM satu recipient; varian group DM di baris berikut belum ada |
| `POST /users/@me/channels (group DM)` | BELUM | Group DM dengan access_tokens dan nicks belum ada; path sama, body berbeda |
| `PUT /channels/{channel.id}/recipients/{user.id}` | BELUM | Group DM add recipient belum ada |
| `DELETE /channels/{channel.id}/recipients/{user.id}` | BELUM | Group DM remove recipient belum ada |
| `GET /users/@me/connections` | N/A | Butuh OAuth2 token user |
| `POST /channels/{channel.id}/typing` | ADA | `DCC_TriggerBotTypingIndicator` |

### Guild template, gateway REST, lobby/activity (24 item: 0 ADA, 0 PARSIAL, 23 BELUM, 1 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /guilds/{guild.id}/templates` | BELUM | - |
| `POST /guilds/{guild.id}/templates` | BELUM | - |
| `PUT /guilds/{guild.id}/templates/{template.code}` | BELUM | Sync guild template belum ada |
| `PATCH /guilds/{guild.id}/templates/{template.code}` | BELUM | - |
| `DELETE /guilds/{guild.id}/templates/{template.code}` | BELUM | - |
| `GET /guilds/templates/{template.code}` | BELUM | Get guild template belum ada |
| `POST /guilds/templates/{template.code}` | N/A | Create guild from template deprecated |
| `GET /gateway` | BELUM | Gateway URL di-hardcode ke gateway.discord.gg, endpoint ini tidak dipanggil |
| `GET /gateway/bot` | BELUM | Tanpa shard recommendation dan session start limit; plugin single-connection tanpa sharding |
| `POST /lobbies` | BELUM | Lobby untuk Activities/social belum ada |
| `PUT /lobbies` | BELUM | - |
| `GET /lobbies/{lobby.id}` | BELUM | - |
| `PATCH /lobbies/{lobby.id}` | BELUM | - |
| `DELETE /lobbies/{lobby.id}` | BELUM | - |
| `PATCH /lobbies/{lobby.id}/channel-linking` | BELUM | - |
| `PUT /lobbies/{lobby.id}/members/{user.id}` | BELUM | - |
| `DELETE /lobbies/{lobby.id}/members/@me` | BELUM | - |
| `DELETE /lobbies/{lobby.id}/members/{user.id}` | BELUM | - |
| `POST /lobbies/{lobby.id}/members/@me/invites` | BELUM | - |
| `POST /lobbies/{lobby.id}/members/{user.id}/invites` | BELUM | - |
| `POST /lobbies/{lobby.id}/members/bulk` | BELUM | - |
| `PUT /lobbies/{lobby.id}/messages/{message.id}/moderation-metadata` | BELUM | - |
| `GET /lobbies/{lobby.id}/messages` | BELUM | - |
| `POST /lobbies/{lobby.id}/messages` | BELUM | - |

### Alias deprecated (dihitung terpisah, bukan target implementasi) (3 item: 0 ADA, 0 PARSIAL, 0 BELUM, 3 N/A)

| Endpoint | Status | Pemetaan / catatan |
|---|---|---|
| `GET /channels/{channel.id}/pins` | N/A | Deprecated, pengganti GET /channels/{channel.id}/messages/pins |
| `PUT /channels/{channel.id}/pins/{message.id}` | N/A | Deprecated, pengganti PUT messages/pins |
| `DELETE /channels/{channel.id}/pins/{message.id}` | N/A | Deprecated, pengganti DELETE messages/pins |

## Tabel gateway dispatch event

Total 79 dispatch: 13 ADA, 10 PARSIAL, 56 BELUM, 0 N/A.

| Event | Status | Pemetaan / catatan |
|---|---|---|
| `READY` | PARSIAL | Internal inisialisasi cache guild/user/channel/command dan session_id; tanpa forward Pawn, resume_gateway_url dan application flags diabaikan |
| `RESUMED` | BELUM | Ada di enum dan map WebSocket, tanpa handler dan tanpa forward |
| `RATE_LIMITED` | BELUM | Tidak ada di enum/map; rate limit gateway opcode tidak diteruskan ke Pawn |
| `APPLICATION_COMMAND_PERMISSIONS_UPDATE` | BELUM | Tidak ada di enum/map |
| `AUTO_MODERATION_RULE_CREATE` | BELUM | Ada di enum dan map, tanpa handler; intent default juga tidak mencakup AUTO_MODERATION_CONFIGURATION |
| `AUTO_MODERATION_RULE_UPDATE` | BELUM | Ada di enum dan map, tanpa handler; intent default tidak mencakup |
| `AUTO_MODERATION_RULE_DELETE` | BELUM | Ada di enum dan map, tanpa handler; intent default tidak mencakup |
| `AUTO_MODERATION_ACTION_EXECUTION` | BELUM | Ada di enum dan map, tanpa handler; intent default tidak mencakup AUTO_MODERATION_EXECUTION |
| `CHANNEL_CREATE` | ADA | `DCC_OnChannelCreate` |
| `CHANNEL_UPDATE` | ADA | `DCC_OnChannelUpdate`; hanya channel ter-cache, field channel yang disimpan terbatas |
| `CHANNEL_DELETE` | ADA | `DCC_OnChannelDelete`; hanya channel ter-cache |
| `CHANNEL_INFO` | BELUM | Tidak ada di enum/map; jawaban Request Channel Info opcode 43 |
| `CHANNEL_PINS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `THREAD_CREATE` | BELUM | Ada di enum dan map, tanpa handler; thread tidak masuk cache sebagai thread |
| `THREAD_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `THREAD_DELETE` | BELUM | Ada di enum dan map, tanpa handler |
| `THREAD_LIST_SYNC` | BELUM | Ada di enum dan map, tanpa handler |
| `THREAD_MEMBER_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `THREAD_MEMBERS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `ENTITLEMENT_CREATE` | BELUM | Tidak ada di enum/map |
| `ENTITLEMENT_UPDATE` | BELUM | Tidak ada di enum/map |
| `ENTITLEMENT_DELETE` | BELUM | Tidak ada di enum/map |
| `GUILD_CREATE` | ADA | `DCC_OnGuildCreate`; juga jalur lazy-load guild saat connect |
| `GUILD_UPDATE` | ADA | `DCC_OnGuildUpdate`; field guild yang disimpan hanya name dan owner_id |
| `GUILD_DELETE` | ADA | `DCC_OnGuildDelete`; unavailable karena outage dan bot keluar/kick tidak dibedakan ke Pawn |
| `GUILD_AUDIT_LOG_ENTRY_CREATE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_BAN_ADD` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_BAN_REMOVE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_EMOJIS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler; emoji guild tidak di-cache |
| `GUILD_STICKERS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler; sticker tidak di-cache |
| `GUILD_INTEGRATIONS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_MEMBER_ADD` | ADA | `DCC_OnGuildMemberAdd` |
| `GUILD_MEMBER_REMOVE` | ADA | `DCC_OnGuildMemberRemove`; hanya bila guild dan user ter-cache |
| `GUILD_MEMBER_UPDATE` | ADA | `DCC_OnGuildMemberUpdate`; nickname dan roles diperbarui, field member lain tidak disimpan |
| `GUILD_MEMBERS_CHUNK` | PARSIAL | Internal mengisi cache member; tanpa forward, nonce dan presences diabaikan |
| `GUILD_ROLE_CREATE` | ADA | `DCC_OnGuildRoleCreate` |
| `GUILD_ROLE_UPDATE` | ADA | `DCC_OnGuildRoleUpdate` |
| `GUILD_ROLE_DELETE` | ADA | `DCC_OnGuildRoleDelete` |
| `GUILD_SCHEDULED_EVENT_CREATE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_SCHEDULED_EVENT_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_SCHEDULED_EVENT_DELETE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_SCHEDULED_EVENT_USER_ADD` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_SCHEDULED_EVENT_USER_REMOVE` | BELUM | Ada di enum dan map, tanpa handler |
| `GUILD_SOUNDBOARD_SOUND_CREATE` | BELUM | Tidak ada di enum/map |
| `GUILD_SOUNDBOARD_SOUND_UPDATE` | BELUM | Tidak ada di enum/map |
| `GUILD_SOUNDBOARD_SOUND_DELETE` | BELUM | Tidak ada di enum/map |
| `GUILD_SOUNDBOARD_SOUNDS_UPDATE` | BELUM | Tidak ada di enum/map |
| `SOUNDBOARD_SOUNDS` | BELUM | Tidak ada di enum/map; jawaban Request Soundboard Sounds opcode 31 |
| `INTEGRATION_CREATE` | BELUM | Ada di enum dan map, tanpa handler |
| `INTEGRATION_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `INTEGRATION_DELETE` | BELUM | Ada di enum dan map, tanpa handler |
| `INTERACTION_CREATE` | PARSIAL | Type 2 application command ke callback command, type 3 component dan type 5 modal submit ke DCC_OnInteraction; type 1 ping dan type 4 autocomplete tidak ditangani, resolved data terbatas |
| `INVITE_CREATE` | BELUM | Ada di enum dan map, tanpa handler |
| `INVITE_DELETE` | BELUM | Ada di enum dan map, tanpa handler |
| `MESSAGE_CREATE` | ADA | `DCC_OnMessageCreate`; isi content bergantung intent MESSAGE_CONTENT, field pesan yang disimpan terbatas, pesan dihapus dari cache sesudah callback kecuali persistent |
| `MESSAGE_UPDATE` | BELUM | Ada di enum dan map, tanpa handler; edit pesan tidak diteruskan ke Pawn dan cache tidak diperbarui |
| `MESSAGE_DELETE` | PARSIAL | `DCC_OnMessageDelete` hanya bila pesan masih ter-cache, misalnya persistent atau hasil DCC_CacheChannelMessage; pesan biasa sudah dihapus dari cache sesudah DCC_OnMessageCreate |
| `MESSAGE_DELETE_BULK` | BELUM | Ada di enum dan map, tanpa handler |
| `MESSAGE_REACTION_ADD` | PARSIAL | `DCC_OnMessageReaction` type REACTION_ADD, hanya bila pesan dan user ter-cache |
| `MESSAGE_REACTION_REMOVE` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE, hanya bila pesan dan user ter-cache |
| `MESSAGE_REACTION_REMOVE_ALL` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE_ALL, hanya bila pesan ter-cache, user dan emoji invalid |
| `MESSAGE_REACTION_REMOVE_EMOJI` | PARSIAL | `DCC_OnMessageReaction` type REACTION_REMOVE_EMOJI, hanya bila pesan ter-cache, user invalid |
| `MESSAGE_POLL_VOTE_ADD` | BELUM | Tidak ada di enum/map; intent default tidak mencakup GUILD_MESSAGE_POLLS dan DIRECT_MESSAGE_POLLS |
| `MESSAGE_POLL_VOTE_REMOVE` | BELUM | Tidak ada di enum/map; intent default tidak mencakup poll intents |
| `PRESENCE_UPDATE` | PARSIAL | Status disimpan untuk DCC_GetGuildMemberStatus dan diteruskan sebagai DCC_OnGuildMemberUpdate; activities, client_status, dan forward presence tersendiri tidak ada |
| `STAGE_INSTANCE_CREATE` | BELUM | Ada di enum dan map, tanpa handler |
| `STAGE_INSTANCE_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |
| `STAGE_INSTANCE_DELETE` | BELUM | Ada di enum dan map, tanpa handler |
| `SUBSCRIPTION_CREATE` | BELUM | Tidak ada di enum/map |
| `SUBSCRIPTION_UPDATE` | BELUM | Tidak ada di enum/map |
| `SUBSCRIPTION_DELETE` | BELUM | Tidak ada di enum/map |
| `TYPING_START` | BELUM | Ada di enum dan map, tanpa handler |
| `USER_UPDATE` | ADA | `DCC_OnUserUpdate`; handler aktif + terdaftar di map WebSocket sejak gelombang kestabilan 2 (belum uji live) |
| `VOICE_CHANNEL_EFFECT_SEND` | BELUM | Tidak ada di enum/map |
| `VOICE_CHANNEL_STATUS_UPDATE` | BELUM | Tidak ada di enum/map |
| `VOICE_CHANNEL_START_TIME_UPDATE` | BELUM | Tidak ada di enum/map |
| `VOICE_STATE_UPDATE` | PARSIAL | `DCC_OnGuildMemberVoiceUpdate` hanya channel; mute, deaf, self_mute, self_deaf, stream, video, suppress, request_to_speak tidak disimpan dan tidak diteruskan |
| `VOICE_SERVER_UPDATE` | BELUM | Ada di enum, tidak ada di map dan tanpa handler; voice transport belum ada |
| `WEBHOOKS_UPDATE` | BELUM | Ada di enum dan map, tanpa handler |

## Tabel gateway send event

| Event | Status | Pemetaan / catatan |
|---|---|---|
| Heartbeat (op 1) | ADA | Internal berkala; heartbeat request dari Discord juga dijawab lewat jalur yang sama |
| Identify (op 2) | PARSIAL | Token, intents dari env/config, large_threshold 100, properties lama berawalan dolar; shard [0,1] + presence awal ada; tanpa compress/capabilities/native Pawn, multi-shard belum |
| Resume (op 6) | ADA | Internal session_id+seq, resume_gateway_url dari READY dipakai, hanya sesudah Hello |
| Request Guild Members (op 8) | PARSIAL | Internal saja query kosong limit 0; tanpa native Pawn, user_ids, presences, nonce |
| Request Soundboard Sounds (op 31) | PARSIAL | API C++ WebSocket::RequestSoundboardSounds; native Pawn belum |
| Request Channel Info (op 43) | PARSIAL | API C++ WebSocket::RequestChannelInfo; native Pawn belum |
| Update Voice State (op 4) | PARSIAL | API C++ WebSocket::UpdateVoiceState; native Pawn + voice transport belum |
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

- **Objek guild**: hanya id, name, owner_id yang disimpan. Icon, splash, banner, description, features, verification/mfa level, afk/system/rules channel, member/presence count, premium tier/count, locale, nsfw level, dan field lain tidak terekspos.
- **Objek channel**: hanya id, type, guild, name, topic, position, nsfw, parent. Permission overwrites, bitrate, user_limit, rate_limit_per_user, last_message_id, rtc_region, video_quality_mode, thread metadata, forum tags, default reaction/sort/layout, flags, dan applied tags tidak terekspos.
- **Objek message**: hanya id, author, channel, content, tts, mention_everyone, user mentions, role mentions. Timestamp, edited timestamp, attachments, embeds yang diterima, reactions, pinned, type, webhook_id, flags, message_reference, referenced_message, components, stickers, poll, interaction metadata, dan channel mentions tidak terekspos. Getter juga tidak ada untuk sebagian besar field itu.
- **Objek user/member**: user hanya username, discriminator, bot, verified. Global name, avatar, banner, accent color, public flags, premium type, clan/primary guild tidak ada. Member hanya nickname, roles, presence status, voice channel; joined_at, premium_since, deaf/mute, flags, communication_disabled_until, avatar per guild tidak ada.
- **Objek role**: name, color, hoist, position, permissions, mentionable. Icon, unicode_emoji, managed, flags, tags (bot_id, integration_id, premium_subscriber, subscription listing) tidak ada. Permissions diekspos sebagai high/low 32-bit, tanpa konstanta permission bernama.
- **Embed**: title, description, url, timestamp, color, footer, thumbnail, image, fields. Author tidak ada; hanya satu embed per pesan; tidak ada builder untuk embed yang diterima.
- **Application command**: hanya chat-input dengan option dasar. Choices, autocomplete, channel_types, min/max value/length, name/description localizations, context menu command, contexts, integration_types, dan default_member_permissions penuh belum ada. Deskripsi dibatasi `DCC_COMMAND_DESCRIPTION_SIZE` 32+1 di .inc, jauh di bawah batas Discord 100 karakter.
- **Interaction**: tidak ada autocomplete response, update/deferred-update component response, followup, original response fetch/delete, resolved data penuh (member, role, channel, attachment selain file upload modal), locale/guild_locale, entitlements, dan authorizing integration owners.
- **Komponen**: button dan select menu dasar, text input, file upload, label. Select menu default values, channel types untuk channel select, dan komponen V2 (section, text display, thumbnail, media gallery, file, separator, container) belum ada; flag `IS_COMPONENTS_V2` juga tidak bisa dikirim.
- **Upload file**: tidak ada multipart di lapisan HTTP, jadi attachment pesan, emoji/sticker/soundboard upload, avatar/icon/banner, dan webhook file semuanya terhalang di fondasi yang sama.
- **Audit log reason**: tidak ada parameter reason pada kick, ban selain query string, role, channel, dan operasi moderasi lain; header `X-Audit-Log-Reason` tidak pernah dikirim.
- **CDN**: tidak ada URL builder untuk avatar, guild icon/splash/banner, channel icon, role icon, emoji, sticker, attachment, dsb seperti `CDNRoutes` di discord-api-types.
- **Voice**: tidak ada voice gateway, UDP, enkripsi, Opus, atau pemutaran audio; `VOICE_SERVER_UPDATE` dan Update Voice State belum ada. Ini subsistem tersendiri setara @discordjs/voice, bukan sekadar endpoint.
- **Sharding dan session limit**: satu koneksi gateway, tanpa `GET /gateway/bot`, tanpa shard id/count di Identify, tanpa max_concurrency.

## Urutan prioritas yang disarankan (usulan, bukan keputusan)

1. Fondasi yang membuka banyak baris sekaligus: handler generik untuk semua dispatch yang sudah di-map, forward baru, intent default diperbarui ke 53608447 plus konstanta bernama, multipart upload, audit log reason, dan REST fetch untuk objek belum ter-cache.
2. Perbaikan yang sudah terdeklarasi tetapi mati: `USER_UPDATE`/`DCC_OnUserUpdate`, `MESSAGE_UPDATE`, `MESSAGE_DELETE_BULK`, ban add/remove, typing start, channel pins update.
3. Domain yang paling sering dipakai bot SA-MP/open.mp: message history, bulk delete, pin, invite, permission overwrite, timeout member, thread/forum, webhook, emoji/sticker guild, scheduled event, auto-moderation.
4. Interaction lengkap: autocomplete, update message, followup, original response, command edit/bulk/permission, context menu command, option type mentionable/number/attachment.
5. Domain sisanya sampai ledger 100%: audit log, template, onboarding/welcome/widget/vanity/prune, stage, soundboard, poll, monetisasi, application emoji/identities, lobby/activity, computed permissions, channel info.

## Sumber

- Kode plugin: `discord-connector.inc.in`, `src/natives.hpp`, `src/natives.cpp`, `src/main.cpp`, `src/Bot.cpp`, `src/WebSocket.hpp`, `src/WebSocket.cpp`, `src/Channel.cpp`, `src/Guild.cpp`, `src/Message.cpp`, `src/User.cpp`, `src/Command.cpp`, `src/CommandInteraction.cpp`, `src/Http.cpp` pada repo lokal di atas.
- Discord Developer Docs, Gateway: https://docs.discord.com/developers/events/gateway
- Discord Developer Docs, Gateway Events: https://docs.discord.com/developers/events/gateway-events
- Discord Developer Docs, Opcodes and Status Codes: https://docs.discord.com/developers/topics/opcodes-and-status-codes
- Discord Developer Docs, Audit Logs Resource: https://docs.discord.com/developers/resources/audit-log
- discord-api-types (main) RoutesDeclarations, dipakai untuk enumerasi method+path REST v10: https://discord.js.org/docs/packages/discord-api-types/main/v10/RoutesDeclarations:Interface
- discord-api-types (main) GatewayDispatchEvents, disilangkan dengan daftar receive event di docs resmi: https://discord.js.org/docs/packages/discord-api-types/main/GatewayDispatchEvents:Enum

Catatan sumber: enumerasi REST mengikuti `Routes` discord-api-types cabang main yang ter-crawl 20 Desember 2026, ditambah pemisahan operasi yang di docs Discord diperlakukan berbeda pada path yang sama. Bila harness memilih target versi discord.js tertentu, ledger ini perlu dibekukan ke versi itu dan baris yang lebih baru dari target ditandai sebagai di luar target, bukan BELUM.
