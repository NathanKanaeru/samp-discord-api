# Hasil QA Live — samp-discord-api

**Tujuan:** memverifikasi secara live (bot Discord sungguhan di guild testing) seluruh permukaan plugin yang di ledger [API-COVERAGE.md](API-COVERAGE.md) berstatus ADA — 349 item target (REST endpoint, gateway dispatch/send/receive, intent). Ledger itu hasil pembacaan kode + build hijau, bukan uji live; dokumen ini adalah bukti uji live-nya, satu baris per item ledger.

- **Tanggal mulai QA:** 22 Desember 2026
- **Lingkungan:** server open.mp 1.6.7 (Linux x86) dijalankan di bawah qemu-i386 karena VM memblokir eksekusi biner 32-bit secara native; plugin `discord-connector.so` hasil build lokal dari repo ini; gamemode uji Pawn khusus QA; bot testing di guild testing khusus (objek uji berprefix `dcc-qa-` dan dibersihkan sesudahnya). Token bot tidak dicatat di dokumen ini.
- **Sumber matriks:** digenerate dari tabel [API-COVERAGE.md](API-COVERAGE.md) oleh `~/workspace/qa-server/make_qa_matrix.py`. Sesudah QA berjalan, status dan bukti diisi manual di file ini — jangan generate ulang tanpa sadar (skrip menolak menimpa baris LULUS/GAGAL tanpa `--force`).

## Cara membaca status QA

- **LULUS** — item teruji live dan berperilaku sesuai pemetaan ledger; kolom Bukti menyebut cara uji + hasil teramati (status HTTP callback, forward yang fire, isi cache, dsb).
- **GAGAL** — item teruji live dan tidak berperilaku sesuai pemetaan; kolom Bukti menyebut gejala + tautan/nomor entri di bagian "Bug ditemukan selama QA". Status kembali LULUS hanya sesudah fix teruji ulang live.
- **BELUM** — item target belum teruji live (status awal semua item target).
- **TIDAK-BISA-DIUJI** — item target tidak bisa diuji di lingkungan QA ini (mis. butuh OAuth2 user, SKU/entitlement produksi, atau aksi destruktif di luar guild testing); kolom Bukti wajib menyebut alasannya. Item ini tetap target ledger, bukan N/A.
- **N/A** — item di luar target ledger (di luar model bot-token / deprecated ber-pengganti, alasan di kolom pemetaan); tidak diuji dan dikeluarkan dari penyebut.

## Ringkasan angka

Total item ledger 365; N/A 16 terpisah; **target QA 349 item**.

| Status QA | Jumlah |
|---|---:|
| LULUS | 0 |
| GAGAL | 0 |
| BELUM | 349 |
| TIDAK-BISA-DIUJI | 0 |
| N/A (di luar target) | 16 |

Ringkasan awal di atas diperbarui manual seiring QA berjalan; angka per bagian:

| Bagian | Item | Target | N/A |
|---|---:|---:|---:|
| REST — Application command & permission | 16 | 16 | 0 |
| REST — Application, OAuth2, emoji aplikasi, identitas | 24 | 16 | 8 |
| REST — Monetisasi: SKU, entitlement, subscription | 8 | 8 | 0 |
| REST — Guild inti, widget, welcome, onboarding, audit, integration | 27 | 25 | 2 |
| REST — Channel & permission overwrite | 12 | 12 | 0 |
| REST — Member, role, ban, prune | 27 | 26 | 1 |
| REST — Message, reaction, pin, poll | 18 | 18 | 0 |
| REST — Thread, forum, media | 12 | 12 | 0 |
| REST — Invite | 11 | 11 | 0 |
| REST — Emoji guild, sticker, soundboard | 20 | 20 | 0 |
| REST — Webhook | 15 | 15 | 0 |
| REST — Interaction: callback, original response, followup | 8 | 8 | 0 |
| REST — Auto-moderation, scheduled event, stage instance, voice state | 19 | 19 | 0 |
| REST — User, DM, group DM, typing | 9 | 8 | 1 |
| REST — Guild template, gateway REST, lobby/activity | 24 | 23 | 1 |
| REST — Alias deprecated (dihitung terpisah, bukan target implementasi) | 3 | 0 | 3 |
| Gateway dispatch event | 79 | 79 | 0 |
| Gateway send event | 8 | 8 | 0 |
| Gateway receive opcode (non-dispatch) | 4 | 4 | 0 |
| Gateway intent | 21 | 21 | 0 |
| **Total** | **365** | **349** | **16** |

## REST — Application command & permission (16 item: 16 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /applications/{application.id}/commands` | `DCC_FetchApplicationCommands("", with_localizations)`; fetch internal inisialisasi Command.cpp tetap jalan | BELUM |  |
| `POST /applications/{application.id}/commands` | `DCC_CreateApplicationCommand(command_json, "")` objek JSON penuh: type chat-input/user/message, options choices/autocomplete/channel_types/min-max, localizations, contexts, integration_types, default_member_permissions, nsfw; `DCC_CreateCommand` lama (chat-input ter-cache+callback) tetap ada. Native JSON tidak menyinkronkan cache/callback command (lihat catatan field-level) | BELUM |  |
| `PUT /applications/{application.id}/commands` | `DCC_BulkOverwriteApplicationCommands(commands_json, "")`; bisa menghapus command yang cache masih daftar, cache tidak disinkronkan | BELUM |  |
| `GET /applications/{application.id}/commands/{command.id}` | `DCC_FetchApplicationCommand(command_id, "")` | BELUM |  |
| `PATCH /applications/{application.id}/commands/{command.id}` | `DCC_EditApplicationCommand(command_id, command_json, "")` | BELUM |  |
| `DELETE /applications/{application.id}/commands/{command.id}` | `DCC_DeleteApplicationCommand(command_id, "")` by snowflake + `DCC_DeleteCommand` lama untuk command ter-cache | BELUM |  |
| `GET /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_FetchApplicationCommands(guild_id, with_localizations)` | BELUM |  |
| `POST /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_CreateApplicationCommand(command_json, guild_id)` field JSON penuh seperti global; `DCC_CreateCommand` lama dengan guild tetap ada | BELUM |  |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_BulkOverwriteApplicationCommands(commands_json, guild_id)`; cache command tidak disinkronkan | BELUM |  |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_FetchApplicationCommand(command_id, guild_id)` | BELUM |  |
| `PATCH /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_EditApplicationCommand(command_id, command_json, guild_id)` | BELUM |  |
| `DELETE /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_DeleteApplicationCommand(command_id, guild_id)` by snowflake + `DCC_DeleteCommand` lama | BELUM |  |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | `DCC_FetchApplicationCommandPermissions(guild_id, command_id)` | BELUM |  |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | `DCC_ModifyApplicationCommandPermissionsEx(guild_id, command_id, permissions_json, bearer_token, ...)` gelombang D: PUT yang sama dengan OAuth2 access token user (scope `applications.commands.permissions.update`) yang diperoleh dan disuplai gamemode sendiri — ADA bersyarat, konsisten dengan lobby Bearer dan add-member OAuth; token divalidasi (1-512 char, charset OAuth2), tidak pernah di-log/disimpan, plugin tidak menjalankan flow OAuth2/refresh (token kedaluwarsa = 401/403 di callback). Native bot-token `DCC_EditApplicationCommandPermissions` tetap ada dan diperkirakan 403 | BELUM |  |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/permissions` | `DCC_FetchGuildCommandPermissions(guild_id)` | BELUM |  |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/permissions` | `DCC_ModifyGuildApplicationCommandPermissionsEx(guild_id, permissions_json, bearer_token, ...)` gelombang D, bentuk bulk (1-100 entri command) dengan syarat token OAuth2 yang sama seperti edit per-command di atas; native bot-token `DCC_BulkEditGuildCommandPermissions` tetap ada | BELUM |  |

## REST — Application, OAuth2, emoji aplikasi, identitas (24 item: 16 target, 8 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /applications/@me` | `DCC_FetchCurrentApplication` | BELUM |  |
| `PATCH /applications/@me` | `DCC_ModifyCurrentApplication` (description, icon/cover_image data-URI, interactions_endpoint_url, role_connections_verification_url, custom_install_url, tags, install_params, integration_types_config, flags) + `DCC_ModifyCurrentApplicationEventWebhooks` gelombang C untuk field event-webhooks (`event_webhooks_url/status/types`) | BELUM |  |
| `GET /oauth2/applications/@me` | `DCC_FetchOAuth2CurrentApplication` bot auth gelombang C; jalur internal mengambil application id saat READY tetap jalan | BELUM |  |
| `GET /oauth2/@me` | Butuh OAuth2 bearer token user; plugin hanya bot-token | N/A |  |
| `GET /oauth2/authorize` | Alur consent browser OAuth2, bukan operasi bot dari Pawn | N/A |  |
| `POST /oauth2/token` | Penukaran code/refresh token OAuth2 user, di luar model bot-token plugin | N/A |  |
| `POST /oauth2/token/revoke` | Sama seperti token exchange | N/A |  |
| `POST /oauth2/device/authorize` | Device authorization flow untuk user, bukan bot | N/A |  |
| `GET /applications/{application.id}/role-connections/metadata` | `DCC_FetchApplicationRoleConnectionMetadata` (application_id kosong = aplikasi bot ini) | BELUM |  |
| `PUT /applications/{application.id}/role-connections/metadata` | `DCC_UpdateApplicationRoleConnectionMetadata` array tervalidasi maks 5 record (type/key/name/description/localizations); `"[]"` mengosongkan skema | BELUM |  |
| `GET /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_GetApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `PUT /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_UpdateApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `DELETE /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_DeleteApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `GET /applications/{application.id}/emojis` | `DCC_FetchApplicationEmojis`; cache emoji aplikasi + getter `DCC_GetCachedApplicationEmojiCount`/`DCC_GetCachedApplicationEmoji` | BELUM |  |
| `POST /applications/{application.id}/emojis` | `DCC_CreateApplicationEmoji` (file lokal/data-URI di-sniff PNG/JPEG/GIF/WebP ≤256 KiB, nama 2-32, audit reason; tanpa roles) | BELUM |  |
| `GET /applications/{application.id}/emojis/{emoji.id}` | `DCC_FetchApplicationEmoji`; hasil mengisi cache emoji aplikasi | BELUM |  |
| `PATCH /applications/{application.id}/emojis/{emoji.id}` | `DCC_ModifyApplicationEmoji` (name, satu-satunya field) | BELUM |  |
| `DELETE /applications/{application.id}/emojis/{emoji.id}` | `DCC_DeleteApplicationEmoji`; cache di-evict | BELUM |  |
| `GET /applications/{application.id}/activity-instances/{instance_id}` | `DCC_FetchApplicationActivityInstance` (application_id kosong = aplikasi bot ini) | BELUM |  |
| `GET /applications/{application.id}/application-identities/{provider_type}/{provider_issued_user_id}` | `DCC_FetchApplicationIdentitiesByExternalId` (+ `provider_id` opsional); id eksternal URL-encode dan tidak masuk log/route key | BELUM |  |
| `GET /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | `DCC_FetchApplicationIdentityProfile` | BELUM |  |
| `PATCH /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | `DCC_UpdateApplicationIdentityProfile` (username/data JSON, cap serialisasi 10 KB lokal); bot token, tetapi user target wajib sudah grant `application_identities.write` (403 bila belum, terlihat di callback) | BELUM |  |
| `GET /users/{user.id}/application-identities/{application.id}` | `DCC_FetchUserApplicationIdentities` | BELUM |  |
| `POST /users/{user.id}/application-identities/{application.id}/{provider_type}/{provider_issued_user_id}/delete` | `DCC_DeleteApplicationIdentity` (+ `provider_id` opsional); syarat grant yang sama seperti PATCH profile | BELUM |  |

## REST — Monetisasi: SKU, entitlement, subscription (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /applications/{application.id}/skus` | `DCC_FetchApplicationSkus` (application_id kosong = aplikasi bot ini) | BELUM |  |
| `GET /applications/{application.id}/entitlements` | `DCC_FetchApplicationEntitlements` (user/sku_ids/guild/before/after/limit/exclude_ended/exclude_deleted) | BELUM |  |
| `POST /applications/{application.id}/entitlements` | `DCC_CreateTestEntitlement` (test entitlement, owner guild/user) | BELUM |  |
| `GET /applications/{application.id}/entitlements/{entitlement.id}` | `DCC_FetchApplicationEntitlement` | BELUM |  |
| `DELETE /applications/{application.id}/entitlements/{entitlement.id}` | `DCC_DeleteTestEntitlement` | BELUM |  |
| `POST /applications/{application.id}/entitlements/{entitlement.id}/consume` | `DCC_ConsumeEntitlement` | BELUM |  |
| `GET /skus/{sku.id}/subscriptions` | `DCC_FetchSkuSubscriptions` (before/after/limit/user_id) | BELUM |  |
| `GET /skus/{sku.id}/subscriptions/{subscription.id}` | `DCC_FetchSkuSubscription` | BELUM |  |

## REST — Guild inti, widget, welcome, onboarding, audit, integration (27 item: 25 target, 2 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /guilds` | Deprecated dan bot tidak bisa membuat guild; native typed `DCC_CreateGuild` ada tetapi Discord menolaknya untuk bot, error terlihat di callback | N/A |  |
| `GET /guilds/{guild.id}` | `DCC_FetchGuild` (REST, with_counts) + getter cache field guild; callback body JSON utuh | BELUM |  |
| `PATCH /guilds/{guild.id}` | `DCC_ModifyGuild` options_json field penuh (whitelist tervalidasi) + `DCC_SetGuildName` lama | BELUM |  |
| `DELETE /guilds/{guild.id}` | Deprecated, hanya owner guild; native typed `DCC_DeleteGuild` ada tetapi ditolak Discord untuk bot | N/A |  |
| `GET /guilds/{guild.id}/preview` | `DCC_FetchGuildPreview` | BELUM |  |
| `GET /guilds/{guild.id}/widget` | `DCC_FetchGuildWidget` | BELUM |  |
| `PATCH /guilds/{guild.id}/widget` | `DCC_ModifyGuildWidget` (enabled/channel) | BELUM |  |
| `GET /guilds/{guild.id}/widget.json` | `DCC_FetchGuildWidgetJson`; URL builder sinkron `DCC_GetGuildWidgetJsonUrl` | BELUM |  |
| `GET /guilds/{guild.id}/widget.png` | `DCC_FetchGuildWidgetPng` gelombang C: fetch binary PNG (style tervalidasi), verifikasi magic PNG, tulis file atomik via temp+rename, callback status/body JSON `{file_path, bytes}`; URL builder `DCC_GetGuildWidgetPngUrl` tetap ada | BELUM |  |
| `GET /guilds/{guild.id}/vanity-url` | `DCC_FetchGuildVanityUrl` | BELUM |  |
| `GET /guilds/{guild.id}/welcome-screen` | `DCC_FetchGuildWelcomeScreen` | BELUM |  |
| `PATCH /guilds/{guild.id}/welcome-screen` | `DCC_ModifyGuildWelcomeScreen` options_json | BELUM |  |
| `GET /guilds/{guild.id}/onboarding` | `DCC_FetchGuildOnboarding` | BELUM |  |
| `PUT /guilds/{guild.id}/onboarding` | `DCC_ModifyGuildOnboarding` options_json; Discord menuntut objek penuh, body parsial dijawab 400 di callback | BELUM |  |
| `PUT /guilds/{guild.id}/incident-actions` | `DCC_ModifyGuildIncidentActions` (timestamp ISO8601 atau kosong=null) | BELUM |  |
| `POST /guilds/{guild.id}/mfa` | `DCC_ModifyGuildMfaLevel` | BELUM |  |
| `GET /guilds/{guild.id}/audit-logs` | `DCC_FetchGuildAuditLog` (user/action_type/before/limit); konstanta `DCC_AUDIT_*` di .inc | BELUM |  |
| `GET /guilds/{guild.id}/integrations` | `DCC_FetchGuildIntegrations` | BELUM |  |
| `DELETE /guilds/{guild.id}/integrations/{integration.id}` | `DCC_DeleteGuildIntegration` | BELUM |  |
| `GET /guilds/{guild.id}/invites` | `DCC_FetchGuildInvites`; invite ter-cache untuk lookup sinkron | BELUM |  |
| `GET /guilds/{guild.id}/regions` | `DCC_FetchGuildVoiceRegions` | BELUM |  |
| `GET /voice/regions` | `DCC_FetchVoiceRegions` | BELUM |  |
| `GET /guilds/{guild.id}/messages/search` | `DCC_SearchGuildMessagesEx` filter typed penuh (content/author/channel/mentions/has/embed/link/attachment/author_type/pinned/nsfw/min-max id/sort/offset/limit/slop); `DCC_SearchGuildMessages` subset lama tetap ada | BELUM |  |
| `GET /guilds/{guild.id}/member-verification` | `DCC_FetchGuildMemberVerification`; endpoint unstable di sisi Discord | BELUM |  |
| `PATCH /guilds/{guild.id}/member-verification` | `DCC_ModifyGuildMemberVerification` options_json; unstable | BELUM |  |
| `GET /guilds/{guild.id}/permissions/member/{user.id}` | `DCC_FetchGuildMemberPermissions` (computed permissions, endpoint baru) | BELUM |  |
| `GET /guilds/{guild.id}/permissions/role/{role.id}` | `DCC_FetchGuildRolePermissions` (computed permissions, endpoint baru) | BELUM |  |

## REST — Channel & permission overwrite (12 item: 12 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/channels` | `DCC_FetchGuildChannels` (REST, hasil di-cache) + getter cache `DCC_GetGuildChannel`/`Count` | BELUM |  |
| `POST /guilds/{guild.id}/channels` | `DCC_CreateGuildChannelEx` options_json field penuh (name/type/topic/bitrate/user_limit/rate_limit/position/permission_overwrites/parent/nsfw/rtc_region/video_quality_mode/default forum+tags/flags, audit reason, hasil di-upsert cache); `DCC_CreateGuildChannel` lama name+type tetap ada | BELUM |  |
| `PATCH /guilds/{guild.id}/channels` | `DCC_ModifyGuildChannelPositions` bulk (CSV id:position[:parent[:lock]]); cache posisi/parent diperbarui sesudah 204 | BELUM |  |
| `GET /channels/{channel.id}` | `DCC_FetchChannel` by snowflake (hasil di-upsert ke cache) + getter cache termasuk bitrate/user_limit/rate_limit/flags/thread metadata | BELUM |  |
| `PATCH /channels/{channel.id}` | `DCC_ModifyChannelEx` satu PATCH field penuh termasuk rtc_region (null=otomatis), video_quality_mode, permission_overwrites array (null=hapus semua), konversi type 0↔5, field thread dan default forum; native lama `DCC_ModifyChannel`/`-Thread`/`-ForumChannel` tetap ada | BELUM |  |
| `DELETE /channels/{channel.id}` | `DCC_DeleteChannel` + varian callback/audit `DCC_DeleteChannelEx`; juga menutup DM/group DM/thread | BELUM |  |
| `PUT /channels/{channel.id}/permissions/{overwrite.id}` | `DCC_PutChannelPermissionOverwrite` (allow/deny bitfield string, type role/member) | BELUM |  |
| `DELETE /channels/{channel.id}/permissions/{overwrite.id}` | `DCC_DeleteChannelPermissionOverwrite` | BELUM |  |
| `GET /channels/{channel.id}/permissions/member/{user.id}` | `DCC_FetchChannelMemberPermissions` (computed permissions level channel, body JSON bitfield diteruskan ke callback) | BELUM |  |
| `GET /channels/{channel.id}/permissions/role/{role.id}` | `DCC_FetchChannelRolePermissions` (computed permissions level channel) | BELUM |  |
| `POST /channels/{channel.id}/followers` | `DCC_FollowAnnouncementChannel` | BELUM |  |
| `PUT /channels/{channel.id}/voice-status` | `DCC_SetVoiceChannelStatus` (kosong mengosongkan status); forward gateway status-nya masih BELUM, lihat dispatch | BELUM |  |

## REST — Member, role, ban, prune (27 item: 26 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/members` | `DCC_ListGuildMembers` (REST limit 1-1000 + after, hasil mengisi cache) + getter cache | BELUM |  |
| `GET /guilds/{guild.id}/members/{user.id}` | `DCC_FetchGuildMember` by snowflake + getter cache nickname/roles/presence/voice | BELUM |  |
| `PUT /guilds/{guild.id}/members/{user.id}` | `DCC_AddGuildMember`: access_token OAuth2 user yang consent adalah parameter native yang disuplai gamemode (pola discord.js guild.members.add), jadi jalurnya nyata dengan bot token; masuk target sejak gelombang A | BELUM |  |
| `PATCH /guilds/{guild.id}/members/{user.id}` | `DCC_ModifyGuildMember` options_json (nick/roles/mute/deaf/channel_id/communication_disabled_until/flags) + wrapper `DCC_TimeoutGuildMember` | BELUM |  |
| `DELETE /guilds/{guild.id}/members/{user.id}` | `DCC_RemoveGuildMember` (handle) + `DCC_KickGuildMember` by snowflake dengan audit reason | BELUM |  |
| `PATCH /guilds/{guild.id}/members/@me` | `DCC_ModifyCurrentGuildMember` (nick/avatar/banner/bio per guild) | BELUM |  |
| `PATCH /guilds/{guild.id}/members/@me/nick` | Deprecated upstream, penggantinya `PATCH /guilds/{guild.id}/members/@me` (`DCC_ModifyCurrentGuildMember`, termasuk nick) yang sudah ADA; direklasifikasi PARSIAL→N/A gelombang C sama seperti alias pins deprecated. Native lama `DCC_SetBotNickname`/`DCC_ClearBotNickname` masih memanggil endpoint ini — bila Discord mencabutnya, migrasinya mengarahkannya ke `members/@me` | N/A |  |
| `PUT /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | `DCC_AddGuildMemberRole` + `DCC_AddGuildMemberRoleById` (audit reason) | BELUM |  |
| `DELETE /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | `DCC_RemoveGuildMemberRole` + `DCC_RemoveGuildMemberRoleById` (audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/members/search` | `DCC_SearchGuildMembers` | BELUM |  |
| `GET /users/@me/guilds/{guild.id}/member` | `DCC_FetchCurrentUserGuildMember` | BELUM |  |
| `GET /users/@me/guilds` | `DCC_ListCurrentUserGuilds` (limit/before/after/with_counts) dan `DCC_FetchCurrentUserGuilds` (domain guild) + cache `DCC_GetAllGuilds` | BELUM |  |
| `DELETE /users/@me/guilds/{guild.id}` | `DCC_LeaveGuild` by snowflake | BELUM |  |
| `GET /guilds/{guild.id}/roles` | `DCC_ListGuildRoles` (REST, hasil mengisi cache) + getter cache | BELUM |  |
| `POST /guilds/{guild.id}/roles` | `DCC_CreateGuildRoleEx` field penuh (permissions/color/hoist/mentionable/icon/unicode_emoji); `DCC_CreateGuildRole` lama hanya name tetap ada | BELUM |  |
| `PATCH /guilds/{guild.id}/roles` | `DCC_ModifyGuildRolePositions` bulk array posisi + `DCC_SetGuildRolePosition` lama | BELUM |  |
| `GET /guilds/{guild.id}/roles/{role.id}` | `DCC_FetchGuildRole` + getter cache termasuk icon/unicode_emoji/managed/flags/tags | BELUM |  |
| `PATCH /guilds/{guild.id}/roles/{role.id}` | `DCC_ModifyGuildRole` options_json field penuh + setter terpisah lama | BELUM |  |
| `DELETE /guilds/{guild.id}/roles/{role.id}` | `DCC_DeleteGuildRole` + `DCC_DeleteGuildRoleById` (audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/roles/member-counts` | `DCC_GetGuildRoleMemberCounts` | BELUM |  |
| `GET /guilds/{guild.id}/bans` | `DCC_FetchGuildBans` (hasil mengisi cache ban) | BELUM |  |
| `GET /guilds/{guild.id}/bans/{user.id}` | `DCC_FetchGuildBan` | BELUM |  |
| `PUT /guilds/{guild.id}/bans/{user.id}` | `DCC_CreateGuildBan` by snowflake (delete_message_seconds 0-604800, audit reason, user tak ter-cache bisa); `DCC_CreateGuildMemberBan` lama tetap ada | BELUM |  |
| `DELETE /guilds/{guild.id}/bans/{user.id}` | `DCC_RemoveGuildBan` by snowflake + `DCC_RemoveGuildMemberBan` lama | BELUM |  |
| `POST /guilds/{guild.id}/bulk-ban` | `DCC_BulkBanGuildMembers` (1-200 user id) | BELUM |  |
| `GET /guilds/{guild.id}/prune` | `DCC_FetchGuildPruneCount` (days/include_roles) | BELUM |  |
| `POST /guilds/{guild.id}/prune` | `DCC_BeginGuildPrune` (days/include_roles/compute_prune_count) | BELUM |  |

## REST — Message, reaction, pin, poll (18 item: 18 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/messages` | `DCC_FetchChannelMessages` (limit 1-100, before/after/around) | BELUM |  |
| `POST /channels/{channel.id}/messages` | `DCC_SendMessageFull` options_json whitelist field terdokumentasi penuh: content/embeds ≤10/components ≤40/allowed_mentions/message_reference/sticker_ids/flags (termasuk IS_VOICE_MESSAGE+IS_COMPONENTS_V2)/tts/nonce+enforce_nonce/thread_name+applied_tags (post forum/media)/poll/shared_client_theme dan multi-attachment maks 10 file multipart dengan metadata per file; native lama `DCC_SendMessageEx`/`WithAttachment`/`CreatePollMessage` tetap ada. Catatan jujur: field `soundboard_sound_id`/`soundboard_source_guild_id` diterima dan diteruskan apa adanya tetapi tidak terdokumentasi pada endpoint ini, jadi TIDAK menjadi dasar status ADA — jalur soundboard yang terbukti `DCC_SendSoundboardSound` di baris send-soundboard-sound | BELUM |  |
| `GET /channels/{channel.id}/messages/{message.id}` | `DCC_FetchMessage` body utuh + refresh cache; getter field bertambah (type/pinned/timestamp/edited/flags/jumlah attachment+embed/has_poll) | BELUM |  |
| `PATCH /channels/{channel.id}/messages/{message.id}` | `DCC_EditMessageFull` (content keep/clear, embeds, components termasuk `[]` hapus semua, allowed_mentions, flags SUPPRESS_EMBEDS, penggantian attachment: absent=pertahankan, `[]`=hapus semua, id lama=keep, file baru=upload, campuran keep+upload satu PATCH multipart); `DCC_EditMessageById`/`DCC_EditMessage` lama tetap ada | BELUM |  |
| `DELETE /channels/{channel.id}/messages/{message.id}` | `DCC_DeleteMessage` + `DCC_DeleteMessageById` (audit reason, evict cache) | BELUM |  |
| `POST /channels/{channel.id}/messages/bulk-delete` | `DCC_BulkDeleteMessages` (2-100 id, dedupe, audit reason) | BELUM |  |
| `POST /channels/{channel.id}/messages/{message.id}/crosspost` | `DCC_CrosspostMessage` | BELUM |  |
| `PUT /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | `DCC_CreateReaction` + `DCC_AddMessageReaction` by snowflake (emoji dinormalisasi + URL-encode) | BELUM |  |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | `DCC_RemoveOwnMessageReaction` | BELUM |  |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/{user.id}` | `DCC_RemoveUserMessageReaction` (audit reason) | BELUM |  |
| `GET /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | `DCC_FetchMessageReactions` (type/after/limit) | BELUM |  |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions` | `DCC_DeleteMessageReaction` tanpa emoji + `DCC_RemoveAllMessageReactions` by snowflake (audit reason) | BELUM |  |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | `DCC_DeleteMessageReaction` dengan emoji + `DCC_RemoveMessageEmojiReactions` by snowflake (audit reason) | BELUM |  |
| `GET /channels/{channel.id}/messages/pins` | `DCC_FetchChannelPins` (before/limit 1-50) | BELUM |  |
| `PUT /channels/{channel.id}/messages/pins/{message.id}` | `DCC_PinMessage` (audit reason, flag pinned cache diperbarui) | BELUM |  |
| `DELETE /channels/{channel.id}/messages/pins/{message.id}` | `DCC_UnpinMessage` (audit reason) | BELUM |  |
| `GET /channels/{channel.id}/polls/{message.id}/answers/{answer_id}` | `DCC_FetchPollAnswerVoters`; membuat poll lewat `DCC_CreatePollMessage` | BELUM |  |
| `POST /channels/{channel.id}/polls/{message.id}/expire` | `DCC_EndPoll` | BELUM |  |

## REST — Thread, forum, media (12 item: 12 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /channels/{channel.id}/threads` | `DCC_CreateThread` (public/private/announcement) + `DCC_CreateForumThread` (forum/media + starter message + applied_tags) | BELUM |  |
| `POST /channels/{channel.id}/messages/{message.id}/threads` | `DCC_CreateThreadFromMessage` | BELUM |  |
| `GET /guilds/{guild.id}/threads/active` | `DCC_ListActiveGuildThreads` dan `DCC_FetchGuildActiveThreads` (dua domain, hasil di-cache) | BELUM |  |
| `GET /channels/{channel.id}/threads/archived/public` | `DCC_ListPublicArchivedThreads` | BELUM |  |
| `GET /channels/{channel.id}/threads/archived/private` | `DCC_ListPrivateArchivedThreads` | BELUM |  |
| `GET /channels/{channel.id}/users/@me/threads/archived/private` | `DCC_ListJoinedPrivateArchivedThreads` | BELUM |  |
| `GET /channels/{thread.id}/thread-members` | `DCC_ListThreadMembers` (with_member/after/limit) | BELUM |  |
| `GET /channels/{thread.id}/thread-members/{user.id}` | `DCC_GetThreadMember` | BELUM |  |
| `PUT /channels/{thread.id}/thread-members/@me` | `DCC_JoinThread` | BELUM |  |
| `PUT /channels/{thread.id}/thread-members/{user.id}` | `DCC_AddThreadMember` | BELUM |  |
| `DELETE /channels/{thread.id}/thread-members/@me` | `DCC_LeaveThread` | BELUM |  |
| `DELETE /channels/{thread.id}/thread-members/{user.id}` | `DCC_RemoveThreadMember` | BELUM |  |

## REST — Invite (11 item: 11 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/invites` | `DCC_GetChannelInvites` | BELUM |  |
| `POST /channels/{channel.id}/invites` | `DCC_CreateChannelInvite` (max_age/max_uses/temporary/unique/target stream/embedded app) | BELUM |  |
| `GET /invites/{invite.code}` | `DCC_GetInvite` (with_counts/with_expiration/scheduled_event_id) | BELUM |  |
| `DELETE /invites/{invite.code}` | `DCC_DeleteInvite` + audit reason | BELUM |  |
| `GET /invites/{invite.code}/target-users` | `DCC_GetInviteTargetUsers`; body callback CSV sesuai Discord, bukan JSON | BELUM |  |
| `PUT /invites/{invite.code}/target-users` | `DCC_UpdateInviteTargetUsers` multipart CSV dibangun dari daftar id (kosong = clear, cap lokal 10.000 id), replace-all async | BELUM |  |
| `PUT /invites/{invite.code}/target-users/{user.id}` | `DCC_AddInviteTargetUser` | BELUM |  |
| `DELETE /invites/{invite.code}/target-users/{user.id}` | `DCC_RemoveInviteTargetUser` | BELUM |  |
| `POST /invites/{invite.code}/target-users/bulk-add` | `DCC_BulkAddInviteTargetUsers` (1-1000 user id) | BELUM |  |
| `POST /invites/{invite.code}/target-users/bulk-delete` | `DCC_BulkDeleteInviteTargetUsers` (1-1000 user id) | BELUM |  |
| `GET /invites/{invite.code}/target-users/job-status` | `DCC_GetInviteTargetUsersJobStatus` + konstanta `DCC_INVITE_TARGET_JOB_*` | BELUM |  |

## REST — Emoji guild, sticker, soundboard (20 item: 20 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/emojis` | `DCC_FetchGuildEmojis` + cache getter `DCC_GetCachedGuildEmojiCount`/`DCC_GetCachedGuildEmoji`/`DCC_GetEmojiId`/`DCC_IsEmojiAnimated` | BELUM |  |
| `POST /guilds/{guild.id}/emojis` | `DCC_CreateGuildEmoji` (file lokal PNG/JPEG/GIF/WebP ≤256 KiB di-sniff jadi data-URI, atau data-URI siap pakai; roles CSV; audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_FetchGuildEmoji` | BELUM |  |
| `PATCH /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_ModifyGuildEmoji` (name + roles, bisa clear roles) | BELUM |  |
| `DELETE /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_DeleteGuildEmoji` (emoji ter-cache gateway tidak bisa dihapus lewat `DCC_DeleteEmoji` lokal) | BELUM |  |
| `GET /stickers/{sticker.id}` | `DCC_FetchSticker` | BELUM |  |
| `GET /sticker-packs` | `DCC_FetchStickerPacks` | BELUM |  |
| `GET /sticker-packs/{pack.id}` | `DCC_FetchStickerPack` | BELUM |  |
| `GET /guilds/{guild.id}/stickers` | `DCC_FetchGuildStickers` + cache getter `DCC_GetCachedGuildStickerCount`/`DCC_GetCachedGuildSticker` | BELUM |  |
| `POST /guilds/{guild.id}/stickers` | `DCC_CreateGuildSticker` multipart (name/description/tags + file png/apng/gif/json ≤512 KiB) | BELUM |  |
| `GET /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_FetchGuildSticker` | BELUM |  |
| `PATCH /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_ModifyGuildSticker` (name/description/tags, description bisa di-clear) | BELUM |  |
| `DELETE /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_DeleteGuildSticker` | BELUM |  |
| `GET /soundboard-default-sounds` | `DCC_FetchSoundboardDefaultSounds` + cache getter sound (guild kosong = default) | BELUM |  |
| `GET /guilds/{guild.id}/soundboard-sounds` | `DCC_FetchGuildSoundboardSounds` + `DCC_GetCachedGuildSoundCount`/`DCC_GetCachedGuildSound` | BELUM |  |
| `POST /guilds/{guild.id}/soundboard-sounds` | `DCC_CreateGuildSoundboardSound` (file MP3/Ogg ≤512 KiB di-sniff jadi data-URI atau data-URI siap pakai; volume; emoji_id XOR emoji_name; durasi ≤5 dtk ditegakkan Discord) | BELUM |  |
| `GET /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_FetchGuildSoundboardSound` | BELUM |  |
| `PATCH /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_ModifyGuildSoundboardSound` (name/volume/emoji, emoji bisa di-clear) | BELUM |  |
| `DELETE /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_DeleteGuildSoundboardSound` | BELUM |  |
| `POST /channels/{channel.id}/send-soundboard-sound` | `DCC_SendSoundboardSound` (source_guild_id opsional); bot harus sudah join voice lewat `DCC_UpdateVoiceState`, voice transport tetap belum ada dan jalur ini belum uji live | BELUM |  |

## REST — Webhook (15 item: 15 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/webhooks` | `DCC_GetChannelWebhooks` | BELUM |  |
| `POST /channels/{channel.id}/webhooks` | `DCC_CreateChannelWebhook` (name, avatar data-URI, audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/webhooks` | `DCC_GetGuildWebhooks` | BELUM |  |
| `GET /webhooks/{webhook.id}` | `DCC_GetWebhook` (bot auth) | BELUM |  |
| `GET /webhooks/{webhook.id}/{webhook.token}` | `DCC_GetWebhookWithToken` (tanpa Authorization bot, skip_auth) | BELUM |  |
| `PATCH /webhooks/{webhook.id}` | `DCC_ModifyWebhook` (name/avatar/channel_id/audit reason) | BELUM |  |
| `PATCH /webhooks/{webhook.id}/{webhook.token}` | `DCC_ModifyWebhookWithToken` (name/avatar, skip_auth) | BELUM |  |
| `DELETE /webhooks/{webhook.id}` | `DCC_DeleteWebhook` | BELUM |  |
| `DELETE /webhooks/{webhook.id}/{webhook.token}` | `DCC_DeleteWebhookWithToken` (skip_auth) | BELUM |  |
| `POST /webhooks/{webhook.id}/{webhook.token}` | `DCC_ExecuteWebhook` (content/embeds/components JSON, username/avatar_url, tts, thread_id/wait, allowed_mentions, flags termasuk IS_COMPONENTS_V2, thread_name+applied_tags forum) + `DCC_ExecuteWebhookWithFile` multipart 1 file ≤25 MiB; payload poll belum ada (celah field) | BELUM |  |
| `POST /webhooks/{webhook.id}/{webhook.token}/github` | `DCC_ExecuteGitHubWebhookEx` mengirim header `X-GitHub-Event` (event_name tervalidasi) + wait/thread_id; `DCC_ExecuteGitHubWebhook` lama tanpa header tetap ada | BELUM |  |
| `POST /webhooks/{webhook.id}/{webhook.token}/slack` | `DCC_ExecuteSlackWebhook` body JSON diteruskan apa adanya (wait/thread_id) | BELUM |  |
| `GET /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_GetWebhookMessage` (+ thread_id) | BELUM |  |
| `PATCH /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_EditWebhookMessage` (content/embeds/components/allowed_mentions/flags, bisa clear) | BELUM |  |
| `DELETE /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_DeleteWebhookMessage` (+ thread_id) | BELUM |  |

## REST — Interaction: callback, original response, followup (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /interactions/{interaction.id}/{interaction.token}/callback` | `DCC_CreateInteractionResponse` semua type (1/4/5/6/7/8/9/12) + with_response dan wrapper typed defer/defer-update/update/autocomplete/modal-JSON; auto-defer application command kini bisa dimatikan (config `discord_auto_defer_commands`, native `DCC_SetAutoDeferCommands`/`DCC_GetAutoDeferCommands`, default ON = perilaku lama) sehingga initial response pilihan script termasuk ephemeral type 4 dan modal bisa dipilih, dengan tenggat 3 detik didokumentasikan; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `GET /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_GetOriginalInteractionResponse`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_EditOriginalInteractionResponse` data_json penuh, di samping jalur lama `DCC_SendInteractionMessage`/`DCC_SendInteractionEmbed` sesudah auto-defer; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_DeleteOriginalInteractionResponse`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `POST /webhooks/{application.id}/{interaction.token}` | `DCC_CreateInteractionFollowup` data_json + wait; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku; urutan sampai vs auto-defer tetap tidak dijamin (bucket HTTP berbeda), itu fakta transport bukan batas umur | BELUM |  |
| `GET /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_GetInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_EditInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_DeleteInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | BELUM |  |

## REST — Auto-moderation, scheduled event, stage instance, voice state (19 item: 19 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/auto-moderation/rules` | `DCC_FetchAutoModRules` | BELUM |  |
| `POST /guilds/{guild.id}/auto-moderation/rules` | `DCC_CreateAutoModRule` typed tervalidasi (event/trigger/preset/action, trigger_metadata + actions JSON per trigger, exempt roles/channels, audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_FetchAutoModRule` | BELUM |  |
| `PATCH /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_ModifyAutoModRule` (metadata divalidasi bentuk generik karena trigger existing tidak diketahui lokal; kecocokan dinilai Discord) | BELUM |  |
| `DELETE /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_DeleteAutoModRule` + audit reason | BELUM |  |
| `GET /guilds/{guild.id}/scheduled-events` | `DCC_FetchGuildScheduledEvents` (with_user_count) | BELUM |  |
| `POST /guilds/{guild.id}/scheduled-events` | `DCC_CreateGuildScheduledEvent` (entity stage/voice/external, ISO8601, image data-URI, recurrence_rule JSON, audit reason) | BELUM |  |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_FetchGuildScheduledEvent` | BELUM |  |
| `PATCH /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_ModifyGuildScheduledEvent`; beralih ke EXTERNAL dalam satu call wajib channel/end/location sekaligus | BELUM |  |
| `DELETE /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_DeleteGuildScheduledEvent` + audit reason | BELUM |  |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}/users` | `DCC_FetchGuildScheduledEventUsers` (limit/with_member/before/after) | BELUM |  |
| `POST /stage-instances` | `DCC_CreateStageInstance` | BELUM |  |
| `GET /stage-instances/{channel.id}` | `DCC_GetStageInstance` + getter cache topic/privacy | BELUM |  |
| `PATCH /stage-instances/{channel.id}` | `DCC_ModifyStageInstance` | BELUM |  |
| `DELETE /stage-instances/{channel.id}` | `DCC_DeleteStageInstance` | BELUM |  |
| `GET /guilds/{guild.id}/voice-states/@me` | `DCC_GetGuildVoiceState` dengan user_id kosong = @me | BELUM |  |
| `GET /guilds/{guild.id}/voice-states/{user.id}` | `DCC_GetGuildVoiceState` by snowflake; channel voice juga dari cache `DCC_GetGuildMemberVoiceChannel` | BELUM |  |
| `PATCH /guilds/{guild.id}/voice-states/@me` | `DCC_ModifyGuildVoiceState` user_id kosong (suppress/request_to_speak_timestamp) | BELUM |  |
| `PATCH /guilds/{guild.id}/voice-states/{user.id}` | `DCC_ModifyGuildVoiceState` (channel_id/suppress) | BELUM |  |

## REST — User, DM, group DM, typing (9 item: 8 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /users/@me` | `DCC_FetchCurrentUser` + user bot dari READY di cache | BELUM |  |
| `PATCH /users/@me` | `DCC_ModifyCurrentUser` (username/avatar/banner data-URI) | BELUM |  |
| `GET /users/{user.id}` | `DCC_FetchUser` by snowflake (user tak ter-cache bisa) + getter cache termasuk global_name/avatar/banner/flags/premium_type | BELUM |  |
| `POST /users/@me/channels` | `DCC_CreateDMChannel` + `DCC_CreatePrivateChannel` lama | BELUM |  |
| `POST /users/@me/channels (group DM)` | `DCC_CreateGroupDMChannel` (access_tokens + nicks JSON dari gamemode sesudah consent user) | BELUM |  |
| `PUT /channels/{channel.id}/recipients/{user.id}` | `DCC_AddGroupDMRecipient` dan `DCC_AddGroupDmRecipient` (dua domain, access_token tidak di-log) | BELUM |  |
| `DELETE /channels/{channel.id}/recipients/{user.id}` | `DCC_RemoveGroupDMRecipient` dan `DCC_RemoveGroupDmRecipient` | BELUM |  |
| `GET /users/@me/connections` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_ListCurrentUserConnections` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `POST /channels/{channel.id}/typing` | `DCC_TriggerBotTypingIndicator` + varian callback `DCC_TriggerChannelTyping` | BELUM |  |

## REST — Guild template, gateway REST, lobby/activity (24 item: 23 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/templates` | `DCC_FetchGuildTemplates` | BELUM |  |
| `POST /guilds/{guild.id}/templates` | `DCC_CreateGuildTemplate` (name/description) | BELUM |  |
| `PUT /guilds/{guild.id}/templates/{template.code}` | `DCC_SyncGuildTemplate` | BELUM |  |
| `PATCH /guilds/{guild.id}/templates/{template.code}` | `DCC_ModifyGuildTemplate` | BELUM |  |
| `DELETE /guilds/{guild.id}/templates/{template.code}` | `DCC_DeleteGuildTemplate` | BELUM |  |
| `GET /guilds/templates/{template.code}` | `DCC_FetchGuildTemplate` | BELUM |  |
| `POST /guilds/templates/{template.code}` | Create guild from template deprecated; native typed `DCC_CreateGuildFromTemplate` ada tetapi ditolak Discord untuk bot | N/A |  |
| `GET /gateway` | `DCC_FetchGateway` tanpa Authorization (skip_auth); informasional — koneksi gateway plugin tetap tunggal ke gateway.discord.gg | BELUM |  |
| `GET /gateway/bot` | `DCC_FetchGatewayBot` bot auth (shard recommendation + session start limit terbaca di callback); plugin tetap satu koneksi satu shard, shard id/count diatur config di Identify | BELUM |  |
| `POST /lobbies` | `DCC_CreateLobby` bot-token (metadata/members/idle_timeout) | BELUM |  |
| `PUT /lobbies` | `DCC_CreateOrJoinLobbyEx(secret, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |
| `GET /lobbies/{lobby.id}` | `DCC_FetchLobby` bot-token | BELUM |  |
| `PATCH /lobbies/{lobby.id}` | `DCC_ModifyLobby` bot-token (members_json mengganti daftar member) | BELUM |  |
| `DELETE /lobbies/{lobby.id}` | `DCC_DeleteLobby` bot-token | BELUM |  |
| `PATCH /lobbies/{lobby.id}/channel-linking` | `DCC_LinkLobbyChannelEx(lobby_id, bearer_token, channel_id="")` (kosong = unlink); ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |
| `PUT /lobbies/{lobby.id}/members/{user.id}` | `DCC_AddLobbyMember` bot-token | BELUM |  |
| `DELETE /lobbies/{lobby.id}/members/@me` | `DCC_LeaveLobbyEx(lobby_id, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |
| `DELETE /lobbies/{lobby.id}/members/{user.id}` | `DCC_RemoveLobbyMember` bot-token | BELUM |  |
| `POST /lobbies/{lobby.id}/members/@me/invites` | `DCC_CreateLobbyInviteEx(lobby_id, bearer_token, user_id="")` bentuk @me terdokumentasi; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |
| `POST /lobbies/{lobby.id}/members/{user.id}/invites` | `DCC_CreateLobbyInvite` dengan user_id terisi, bot-token | BELUM |  |
| `POST /lobbies/{lobby.id}/members/bulk` | `DCC_BulkUpdateLobbyMembers` bot-token (1-25 member) | BELUM |  |
| `PUT /lobbies/{lobby.id}/messages/{message.id}/moderation-metadata` | `DCC_SetLobbyMessageModerationMetadata` bot-token | BELUM |  |
| `GET /lobbies/{lobby.id}/messages` | `DCC_FetchLobbyMessagesEx(lobby_id, bearer_token, limit=50, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |
| `POST /lobbies/{lobby.id}/messages` | `DCC_SendLobbyMessageEx(lobby_id, content, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | BELUM |  |

## REST — Alias deprecated (dihitung terpisah, bukan target implementasi) (3 item: 0 target, 3 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/pins` | Deprecated, pengganti GET /channels/{channel.id}/messages/pins yang kini ADA | N/A |  |
| `PUT /channels/{channel.id}/pins/{message.id}` | Deprecated, pengganti PUT messages/pins yang kini ADA | N/A |  |
| `DELETE /channels/{channel.id}/pins/{message.id}` | Deprecated, pengganti DELETE messages/pins yang kini ADA | N/A |  |

## Gateway dispatch event (79 item: 79 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `READY` | `DCC_OnReady(session_id, resume_gateway_url, application_id)` gelombang C di samping inisialisasi cache internal guild/user/channel/command; application id dari payload READY juga mengisi native application-command sebelum rantai fetch REST selesai; `application.flags` kini terbaca `DCC_GetBotApplicationFlags` gelombang D (diisi READY dan fetch `/oauth2/applications/@me`; false sebelum READY pertama) | BELUM |  |
| `RESUMED` | `DCC_OnResumed()` gelombang C (payload memang objek kosong); resume internal tetap jalan | BELUM |  |
| `RATE_LIMITED` | `DCC_OnRateLimited(opcode, retry_after, guild_id)` gelombang C (guild_id dari `meta.guild_id` opcode 8, kosong bila absen) | BELUM |  |
| `APPLICATION_COMMAND_PERMISSIONS_UPDATE` | `DCC_OnApplicationCommandPermissionsUpdate` (command_id/guild_id snowflake + permissions JSON) | BELUM |  |
| `AUTO_MODERATION_RULE_CREATE` | `DCC_OnAutoModerationRuleCreate` (guild/rule/name/event/trigger/enabled/creator); intent AUTO_MODERATION_CONFIGURATION termasuk default | BELUM |  |
| `AUTO_MODERATION_RULE_UPDATE` | `DCC_OnAutoModerationRuleUpdate` | BELUM |  |
| `AUTO_MODERATION_RULE_DELETE` | `DCC_OnAutoModerationRuleDelete` | BELUM |  |
| `AUTO_MODERATION_ACTION_EXECUTION` | `DCC_OnAutoModerationActionExecution` (guild/rule/trigger/user/channel/message/alert/content/matched/action); intent AUTO_MODERATION_EXECUTION termasuk default | BELUM |  |
| `CHANNEL_CREATE` | `DCC_OnChannelCreate` | BELUM |  |
| `CHANNEL_UPDATE` | `DCC_OnChannelUpdate`; channel tak ter-cache kini di-upsert dengan type benar, bukan dibuang | BELUM |  |
| `CHANNEL_DELETE` | `DCC_OnChannelDelete`; channel tak ter-cache disintetis dari payload, forward tetap sekali lalu erase | BELUM |  |
| `CHANNEL_INFO` | `DCC_OnChannelInfo` (guild_id + channels JSON), jawaban Request Channel Info opcode 43 | BELUM |  |
| `CHANNEL_PINS_UPDATE` | `DCC_OnChannelPinsUpdate` (channel/guild + snowflake + last_pin_timestamp, tetap terpicu walau tak ter-cache) | BELUM |  |
| `THREAD_CREATE` | `DCC_OnThreadCreate`; thread di-upsert ke cache dengan type 10-12 | BELUM |  |
| `THREAD_UPDATE` | `DCC_OnThreadUpdate`; cache thread diperbarui | BELUM |  |
| `THREAD_DELETE` | `DCC_OnThreadDelete` selagi ter-cache (payload parsial disintetis bila perlu), lalu cache di-erase | BELUM |  |
| `THREAD_LIST_SYNC` | `DCC_OnThreadListSync`; semua thread terdaftar di-upsert, thread basi channel yang di-sync di-prune | BELUM |  |
| `THREAD_MEMBER_UPDATE` | `DCC_OnThreadMemberUpdate` (thread tak ter-cache = invalid, user_id tetap terkirim) | BELUM |  |
| `THREAD_MEMBERS_UPDATE` | `DCC_OnThreadMembersUpdate`; member_count cache diperbarui | BELUM |  |
| `ENTITLEMENT_CREATE` | `DCC_OnEntitlementCreate` (entitlement/sku/application/user/guild/type/deleted/consumed/starts/ends) | BELUM |  |
| `ENTITLEMENT_UPDATE` | `DCC_OnEntitlementUpdate` | BELUM |  |
| `ENTITLEMENT_DELETE` | `DCC_OnEntitlementDelete` | BELUM |  |
| `GUILD_CREATE` | `DCC_OnGuildCreate`; juga jalur lazy-load guild saat connect | BELUM |  |
| `GUILD_UPDATE` | `DCC_OnGuildUpdate`; field guild yang disimpan hanya name dan owner_id | BELUM |  |
| `GUILD_DELETE` | `DCC_OnGuildDelete`; unavailable karena outage dan bot keluar/kick tidak dibedakan ke Pawn | BELUM |  |
| `GUILD_AUDIT_LOG_ENTRY_CREATE` | `DCC_OnGuildAuditLogEntryCreate` (guild/entry/user/action_type/target/reason) | BELUM |  |
| `GUILD_BAN_ADD` | `DCC_OnGuildBanAdd` (guild/user/username, user ikut di-cache, cache ban diperbarui) | BELUM |  |
| `GUILD_BAN_REMOVE` | `DCC_OnGuildBanRemove` | BELUM |  |
| `GUILD_EMOJIS_UPDATE` | `DCC_OnGuildEmojisUpdate`; cache emoji guild di-refresh EmojiManager sebelum forward, getter cache tersedia | BELUM |  |
| `GUILD_STICKERS_UPDATE` | `DCC_OnGuildStickersUpdate`; cache sticker di-refresh sebelum forward, getter cache tersedia | BELUM |  |
| `GUILD_INTEGRATIONS_UPDATE` | `DCC_OnGuildIntegrationsUpdate` | BELUM |  |
| `GUILD_MEMBER_ADD` | `DCC_OnGuildMemberAdd` | BELUM |  |
| `GUILD_MEMBER_REMOVE` | `DCC_OnGuildMemberRemove`; hanya bila guild dan user ter-cache | BELUM |  |
| `GUILD_MEMBER_UPDATE` | `DCC_OnGuildMemberUpdate`; nickname dan roles diperbarui, field member lain tidak disimpan | BELUM |  |
| `GUILD_MEMBERS_CHUNK` | `DCC_OnGuildMembersChunk(guild_id, chunk_index, chunk_count, nonce, member_count)` gelombang C + `DCC_OnGuildMembersChunkEx(..., member_count, presence_count, not_found_count)` gelombang D; objek `presences` chunk kini disimpan ke cache presence per guild+member (status + activities/client_status JSON) SEBELUM forward Ex fire, terbaca `DCC_GetMemberPresenceStatus`/`DCC_GetMemberPresenceJson`, dan dijaga segar handler `PRESENCE_UPDATE` kedua — jadi `presences=true` lewat op 8 hasilnya terbaca dari Pawn | BELUM |  |
| `GUILD_ROLE_CREATE` | `DCC_OnGuildRoleCreate` | BELUM |  |
| `GUILD_ROLE_UPDATE` | `DCC_OnGuildRoleUpdate` | BELUM |  |
| `GUILD_ROLE_DELETE` | `DCC_OnGuildRoleDelete` | BELUM |  |
| `GUILD_SCHEDULED_EVENT_CREATE` | `DCC_OnGuildScheduledEventCreate` (guild/event/channel/creator/name/entity/status/start/end/user_count); intent GUILD_SCHEDULED_EVENTS termasuk default | BELUM |  |
| `GUILD_SCHEDULED_EVENT_UPDATE` | `DCC_OnGuildScheduledEventUpdate` | BELUM |  |
| `GUILD_SCHEDULED_EVENT_DELETE` | `DCC_OnGuildScheduledEventDelete` | BELUM |  |
| `GUILD_SCHEDULED_EVENT_USER_ADD` | `DCC_OnGuildScheduledEventUserAdd` (guild/event/user) | BELUM |  |
| `GUILD_SCHEDULED_EVENT_USER_REMOVE` | `DCC_OnGuildScheduledEventUserRemove` | BELUM |  |
| `GUILD_SOUNDBOARD_SOUND_CREATE` | `DCC_OnGuildSoundboardSoundCreate` (guild/sound/name), cache sound di-refresh sebelum forward | BELUM |  |
| `GUILD_SOUNDBOARD_SOUND_UPDATE` | `DCC_OnGuildSoundboardSoundUpdate` | BELUM |  |
| `GUILD_SOUNDBOARD_SOUND_DELETE` | `DCC_OnGuildSoundboardSoundDelete` (guild/sound) | BELUM |  |
| `GUILD_SOUNDBOARD_SOUNDS_UPDATE` | `DCC_OnGuildSoundboardSoundsUpdate` (guild + sound_count) | BELUM |  |
| `SOUNDBOARD_SOUNDS` | `DCC_OnSoundboardSounds` (guild + sound_count), jawaban Request Soundboard Sounds opcode 31 | BELUM |  |
| `INTEGRATION_CREATE` | `DCC_OnIntegrationCreate` (guild/integration/name/type) | BELUM |  |
| `INTEGRATION_UPDATE` | `DCC_OnIntegrationUpdate` | BELUM |  |
| `INTEGRATION_DELETE` | `DCC_OnIntegrationDelete` (guild/integration/application) | BELUM |  |
| `INTERACTION_CREATE` | Forward generik `DCC_OnInteractionCreate(interaction, user, type, command_name[])` fire untuk **semua tipe 2/3/4/5 sebelum forward spesifiknya** di `src/Command.cpp` (parameter terakhir = nama command pada type 2/4, `custom_id` pada type 3/5), lalu type 2 ke callback command ter-cache bila ada, type 3 component + type 5 modal submit ke `DCC_OnInteraction`, type 4 autocomplete ke `DCC_OnAutocomplete`. Command hasil native JSON tanpa callback ter-cache kini tetap sampai ke Pawn lewat forward generik beserta id interaksinya (log WARNING `no cached command/callback` hanya menandai absennya callback spesifik); resolved data, locale/guild_locale, entitlements, authorizing integration owners (getter gelombang C) dan objek `data` mentah `DCC_GetInteractionDataJson`/`DCC_GetInteractionCommandJson` gelombang D (ter-cache 15 menit, cap 64 KiB, token interaksi tidak ikut) terekspos untuk semua interaksi itu. Cache `DCC_Command` tetap tidak disinkronkan native JSON (catatan field-level), tetapi itu tidak lagi menghalangi dispatch. Type 1 ping hanya HTTP interactions yang tidak dilayani plugin | BELUM |  |
| `INVITE_CREATE` | `DCC_OnInviteCreate` (guild/channel/code/inviter/max_age/max_uses/temporary/uses; guild kosong untuk DM), invite di-cache | BELUM |  |
| `INVITE_DELETE` | `DCC_OnInviteDelete` | BELUM |  |
| `MESSAGE_CREATE` | `DCC_OnMessageCreate`; isi content bergantung intent MESSAGE_CONTENT, field pesan yang disimpan terbatas, pesan dihapus dari cache sesudah callback kecuali persistent | BELUM |  |
| `MESSAGE_UPDATE` | `DCC_OnMessageUpdate`; cache di-refresh sebelum forward, snowflake selalu terkirim walau pesan tak ter-cache (payload parsial + tak ter-cache = message invalid) | BELUM |  |
| `MESSAGE_DELETE` | `DCC_OnMessageDeleteEx` gelombang C selalu fire ter-cache atau tidak (snowflake message/channel/guild selalu asli, pawn id invalid bila tak ter-cache); forward lama `DCC_OnMessageDelete` ter-cache-only tetap fire lebih dulu untuk kompatibilitas (dobel-fire didokumentasikan di .inc) | BELUM |  |
| `MESSAGE_DELETE_BULK` | `DCC_OnMessageDeleteBulk` (maks 100 message_id); cache di-evict sesudah forward | BELUM |  |
| `MESSAGE_REACTION_ADD` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_ADD ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | BELUM |  |
| `MESSAGE_REACTION_REMOVE` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | BELUM |  |
| `MESSAGE_REACTION_REMOVE_ALL` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE_ALL ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | BELUM |  |
| `MESSAGE_REACTION_REMOVE_EMOJI` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE_EMOJI ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | BELUM |  |
| `MESSAGE_POLL_VOTE_ADD` | `DCC_OnMessagePollVoteAdd` (snowflake + answer_id); butuh intent poll yang kini termasuk default | BELUM |  |
| `MESSAGE_POLL_VOTE_REMOVE` | `DCC_OnMessagePollVoteRemove`; butuh intent poll yang kini termasuk default | BELUM |  |
| `PRESENCE_UPDATE` | `DCC_OnPresenceUpdate` (status + activities/client_status sebagai JSON ringkas) di samping jalur lama status cache + `DCC_OnGuildMemberUpdate` | BELUM |  |
| `STAGE_INSTANCE_CREATE` | `DCC_OnStageInstanceCreate` (channel/topic/privacy_level); state stage disimpan di cache channel | BELUM |  |
| `STAGE_INSTANCE_UPDATE` | `DCC_OnStageInstanceUpdate` | BELUM |  |
| `STAGE_INSTANCE_DELETE` | `DCC_OnStageInstanceDelete`; state stage dikosongkan sesudah forward, channel tetap ada | BELUM |  |
| `SUBSCRIPTION_CREATE` | `DCC_OnSubscriptionCreate` (subscription/user/sku_ids/entitlement_ids/status/period/canceled_at) | BELUM |  |
| `SUBSCRIPTION_UPDATE` | `DCC_OnSubscriptionUpdate` | BELUM |  |
| `SUBSCRIPTION_DELETE` | `DCC_OnSubscriptionDelete` | BELUM |  |
| `TYPING_START` | `DCC_OnTypingStart` (channel/guild/user + snowflake + timestamp) | BELUM |  |
| `USER_UPDATE` | `DCC_OnUserUpdate`; handler aktif + terdaftar di map WebSocket sejak gelombang kestabilan 2 (belum uji live) | BELUM |  |
| `VOICE_CHANNEL_EFFECT_SEND` | `DCC_OnVoiceChannelEffectSend(guild_id, channel_id, user_id, emoji_id, emoji_name, emoji_animated, animation_type, animation_id, sound_id, sound_volume)` gelombang C | BELUM |  |
| `VOICE_CHANNEL_STATUS_UPDATE` | `DCC_OnVoiceChannelStatusUpdate(guild_id, channel_id, status)` gelombang C + cache status per channel (`DCC_GetCachedVoiceChannelStatus`); REST set status dan jawaban opcode 43 sudah ADA sebelumnya | BELUM |  |
| `VOICE_CHANNEL_START_TIME_UPDATE` | `DCC_OnVoiceChannelStartTimeUpdate(guild_id, channel_id, voice_start_time)` gelombang C + cache per channel (`DCC_GetCachedVoiceChannelStartTime`); juga terbaca lewat opcode 43 | BELUM |  |
| `VOICE_STATE_UPDATE` | `DCC_OnVoiceStateUpdate` field penuh (mute/deaf/self_mute/self_deaf/stream/video/suppress/request_to_speak_timestamp/session_id, snowflake selalu asli) di samping forward lama channel-saja | BELUM |  |
| `VOICE_SERVER_UPDATE` | `DCC_OnVoiceServerUpdate(guild_id, endpoint, token)` gelombang C + cache endpoint per guild; token voice default dibuang (forward menerima kosong, tidak pernah di-cache/di-log) dan hanya diteruskan bila operator menyetel `discord_expose_voice_token 1` untuk proses voice eksternal. Voice transport audio di luar ledger ini, lihat field-level | BELUM |  |
| `WEBHOOKS_UPDATE` | `DCC_OnWebhooksUpdate` (guild/channel) | BELUM |  |

## Gateway send event (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| Heartbeat (op 1) | Internal berkala; heartbeat request dari Discord juga dijawab lewat jalur yang sama | BELUM |  |
| Identify (op 2) | Token, intents dari env/config, large_threshold 100, properties modern `{os, browser, device}` tanpa awalan dolar, shard `[id, count]` dari config `discord_shard_id`/`discord_shard_count` (default `[0,1]`, invalid = log ERROR + fallback; terbaca `DCC_GetShardInfo`), presence awal dari payload op 3 terakhir. Transport zlib-stream gelombang D: opt-in `discord_gateway_compress 1` menambah `&compress=zlib-stream` ke URL gateway (termasuk resume URL) dan frame biner di-inflate di `WebSocket::OnRead` dengan satu z_stream shared-context per koneksi (akumulasi sampai suffix flush `0x0000FFFF`, cap hasil inflate, konteks direset tiap koneksi; zlib statis Conan). Penilaian jujur: default mati sama seperti default discord.js (kompresi di sana juga opt-in), jadi opt-in bukan kekurangan; field `compress: false` di payload adalah kompresi per-payload legacy terpisah dari transport; `capabilities` adalah field client pengguna tak terdokumentasi untuk bot dan discord.js juga tidak mengirimnya pada Identify bot, jadi ketiadaannya tidak menghalangi ADA; native Pawn khusus identify tidak ada (identify berjalan internal dengan benar, setara discord.js yang tidak mengekspos identify mentah), satu proses satu shard | BELUM |  |
| Resume (op 6) | Internal session_id+seq, resume_gateway_url dari READY dipakai, hanya sesudah Hello | BELUM |  |
| Request Guild Members (op 8) | `DCC_RequestGuildMembers(guild_id, query, limit, presences, nonce, user_ids_csv)` gelombang C (maks 100 user id, nonce ≤32 byte; antre lokal, drop+log bila gateway belum Ready); jalur internal lama delegasi ke bentuk wire yang sama. Jawaban chunk lihat dispatch `GUILD_MEMBERS_CHUNK` (presences chunk kini ke Pawn lewat `DCC_OnGuildMembersChunkEx` + getter presence gelombang D) | BELUM |  |
| Request Soundboard Sounds (op 31) | `DCC_RequestSoundboardSounds` native Pawn (CSV 1-100 guild); jawaban lewat `DCC_OnSoundboardSounds` | BELUM |  |
| Request Channel Info (op 43) | `DCC_RequestChannelInfo` native Pawn (fields status/voice_start_time); jawaban lewat `DCC_OnChannelInfo` | BELUM |  |
| Update Voice State (op 4) | `DCC_UpdateVoiceState` native Pawn (join/move/leave signalling, self mute/deaf); voice transport UDP/Opus tetap belum ada, itu subsistem tersendiri bukan item opcode ini | BELUM |  |
| Update Presence (op 3) | `DCC_SetBotActivityFull(...)` gelombang D: semua tipe activity 0-5, name/state/details/url/emoji/timestamps, assets (large/small image+text), party (id + size current/max), secrets (join/spectate/match), maks 2 buttons (label+url), flags, instance, application_id, status dalam satu update; `DCC_SetBotPresenceJson(presence_json)` bentuk JSON penuh tervalidasi (status/since/afk + array activities dengan field yang sama); `DCC_SetBotActivityEx` gelombang C dan `DCC_SetBotPresenceStatus`/`DCC_SetBotActivity` lama tetap ada. Presence terakhir ikut di Identify saat reconnect | BELUM |  |

## Gateway receive opcode (non-dispatch) (4 item: 4 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| Hello (op 10) | Internal, heartbeat_interval dipakai | BELUM |  |
| Reconnect (op 7) | Internal, disconnect dan reconnect/resume | BELUM |  |
| Invalid Session (op 9) | d=true resume; d=false jeda acak 1-5 dtk + session dibersihkan + identify | BELUM |  |
| Heartbeat ACK (op 11) | Internal + deteksi zombie (ACK hilang -> tutup 4000 + resume) | BELUM |  |

## Gateway intent (21 item: 21 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GUILDS` | Bit `1<<0` (nilai 1, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_MEMBERS` | Bit `1<<1` (nilai 2, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal | BELUM |  |
| `GUILD_MODERATION` | Bit `1<<2` (nilai 4, -) — Termasuk default; nama lama GUILD_BANS | BELUM |  |
| `GUILD_EXPRESSIONS` | Bit `1<<3` (nilai 8, -) — Termasuk default; nama lama GUILD_EMOJIS_AND_STICKERS | BELUM |  |
| `GUILD_INTEGRATIONS` | Bit `1<<4` (nilai 16, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_WEBHOOKS` | Bit `1<<5` (nilai 32, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_INVITES` | Bit `1<<6` (nilai 64, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_VOICE_STATES` | Bit `1<<7` (nilai 128, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_PRESENCES` | Bit `1<<8` (nilai 256, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal | BELUM |  |
| `GUILD_MESSAGES` | Bit `1<<9` (nilai 512, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_MESSAGE_REACTIONS` | Bit `1<<10` (nilai 1024, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `GUILD_MESSAGE_TYPING` | Bit `1<<11` (nilai 2048, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `DIRECT_MESSAGES` | Bit `1<<12` (nilai 4096, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `DIRECT_MESSAGE_REACTIONS` | Bit `1<<13` (nilai 8192, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `DIRECT_MESSAGE_TYPING` | Bit `1<<14` (nilai 16384, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `MESSAGE_CONTENT` | Bit `1<<15` (nilai 32768, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal, bukan event melainkan akses field content/embeds/attachments/components/poll | BELUM |  |
| `GUILD_SCHEDULED_EVENTS` | Bit `1<<16` (nilai 65536, -) — Termasuk default ALL_INTENTS 53608447 | BELUM |  |
| `AUTO_MODERATION_CONFIGURATION` | Bit `1<<20` (nilai 1048576, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | BELUM |  |
| `AUTO_MODERATION_EXECUTION` | Bit `1<<21` (nilai 2097152, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | BELUM |  |
| `GUILD_MESSAGE_POLLS` | Bit `1<<24` (nilai 16777216, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | BELUM |  |
| `DIRECT_MESSAGE_POLLS` | Bit `1<<25` (nilai 33554432, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | BELUM |  |

## Bug ditemukan selama QA

Entri awal di bawah sudah terbukti sebelum matriks ini dibuat (saat menyiapkan gamemode uji dan memuat plugin di server QA); keduanya sudah diperbaiki, dicatat di sini agar riwayat QA utuh. Bug berikutnya ditambah sebagai entri bernomor lanjut dengan gejala, item ledger terkait, perbaikan, dan hasil uji ulang.

### Bug 1 — `state` adalah kata kunci Pawn di deklarasi native activity

- **Gejala:** gamemode uji tidak bisa compile: deklarasi native `DCC_SetBotActivityEx`/`DCC_SetBotActivityFull` di `discord-connector.inc` memakai nama parameter `state`, yang merupakan kata kunci bahasa Pawn, sehingga pawncc menolak include-nya.
- **Item terkait:** gateway send Update Presence (op 3).
- **Perbaikan:** parameter diganti nama menjadi `state_text` di deklarasi native tersebut.

### Bug 2 — plugin .so gagal load: static const odr-used tanpa definisi

- **Gejala:** plugin gagal dimuat server QA dengan undefined symbol `WebSocket::MAX_READ_MESSAGE_BYTES`, `WebSocket::MAX_QUEUED_WRITES`, dan `CommandInteraction::kMaxDataJsonBytes` — static const yang odr-used (diambil referensinya) tetapi tidak punya definisi out-of-line, sehingga lolos link shared library tetapi gagal saat loader menyelesaikan simbol.
- **Item terkait:** seluruh permukaan plugin (plugin tidak termuat sama sekali).
- **Perbaikan:** definisi ketiga konstanta ditambahkan, dan link plugin ditambah `--no-undefined` agar simbol tak terdefinisi gagal di waktu build, bukan di waktu load.

### Bug 3 — 388 native domain tidak pernah terdaftar ke script

- **Gejala:** gamemode uji yang memakai native domain (message/guild/channel/member/emoji/webhook/interaction/automod/application) gagal load dengan 388 "Function not registered". `AmxLoad` merantai `amx_Register` per daftar native dengan syarat `AMX_ERR_NONE`; daftar domain pertama mengembalikan error 19 (native terdaftar yang tidak dipakai script), sehingga semua daftar berikutnya diam-diam dilewati. Hanya 154 native inti yang terdaftar.
- **Item terkait:** seluruh native di luar daftar inti.
- **Perbaikan:** semua daftar didaftarkan tanpa syarat dan kegagalan per daftar dicatat di log server. Terverifikasi live: run berikutnya 0 "Function not registered".

## Catatan run QA

### Run 1 — 22 Des 2026 (open.mp 1.6.7 qemu-i386, guild testing)

Gamemode uji 8 domain (message, channel, guild, emoji, interaction, automod, user, error): **429 PASS / 20 FAIL / 90 SKIP** dari uji yang terekseskusi. Domain interaction hang sesudah uji builder lokal (diinvestigasi), automod terlewat akibat bug watchdog gamemode uji (bukan plugin), keduanya diulang di run berikutnya. 20 FAIL ditriase per domain; status item matriks diperbarui sesudah uji ulang, bukan dari run ini saja. Catatan lingkungan: bucket PATCH channel Discord (2 edit/10 menit) dan widget.json membuat antrean REST plugin menunggu retry 429 sampai 120 detik per percobaan — perilaku retry benar, tetapi memblokir antrean di belakangnya.

### Bug 4 — edit pesan legacy mengirim field `embed` singular

- **Gejala:** `DCC_EditMessage` dengan embed: PATCH sukses untuk content, embed tidak pernah terpasang karena plugin mengirim `embed` (singular) yang diabaikan API v10.
- **Perbaikan:** satu serializer `Embed::ToJson()` (field kosong diomit) dipakai edit pesan, kirim embed channel, dan embed interaction; ketiganya kini mengirim `embeds` array.

### Bug 5 — `DCC_CreateReaction` menghapus handle emoji pemanggil

- **Gejala:** handle emoji yang sama tidak valid lagi untuk `DCC_DeleteMessageReaction`/`DCC_DeleteEmoji` sesudah `DCC_CreateReaction`, bertentangan dengan contoh wiki repo sendiri.
- **Perbaikan:** handle emoji tetap milik pemanggil sampai `DCC_DeleteEmoji`.

### Bug 6 — RoleManager tidak dibuat sebelum gateway connect

- **Gejala:** `roles[]` dari GUILD_CREATE dibuang, role count 0, `@everyone` tidak ter-cache sampai ada fetch role REST.
- **Perbaikan:** `RoleManager::Get()` dibuat di inisialisasi sebelum `GuildManager`.

### Bug 7 — cache soundboard guild tidak terisi + retry 429 terpotong 120 detik

- **Gejala:** `GET /guilds/{id}/soundboard-sounds` berbentuk `{"items":[...]}` tetapi hook cache hanya menerima array root; `retry_after` 429 di-clamp 120 detik padahal bucket edit channel ±600 detik, sehingga retry prematur membakar kuota retry.
- **Perbaikan:** hook menerima kedua bentuk; clamp retry_after dinaikkan ke 900 detik.

### Catatan run live 2 (2026-12-22, HEAD cb5953b)

- 8 domain tuntas dalam ±3 menit: **527 PASS / 5 FAIL / 126 SKIP**
  (message 89/1/10, channel 85/0/21, guild 76/0/25, emoji 59/0/6,
  interaction 48/4/10, automod 28/0/22, user 101/0/32, error 41/0/0).
- Bug 4–7 terverifikasi live: embed edit, reaksi hapus-satu, cache role,
  soundboard, GitHub webhook, sticker packs semuanya lulus di run ini.
- Sisa 5 FAIL: bulk-delete verify (message) dan 4 interaction
  (command permissions 404/405 ×3, pawn command registration) —
  sedang ditriase.

### Bug 8 — opsi slash command terserialisasi alfabetis, bukan urutan tambah

- **Gejala:** `DCC_CreateCommand` dengan leaf required `text` lalu optional
  `count` ditolak Discord 400 (required sesudah optional) karena opsi
  disimpan di `std::map` berkunci nama dan pending options di
  `unordered_map`.
- **Perbaikan:** opsi command/child disimpan `vector` urutan tambah;
  pending options `std::map` berkunci id monoton (iterasi = urutan tambah).

### Catatan run live 3 (2026-12-22, HEAD bee8e78)

- 9 domain (extra baru): **548 PASS / 2 FAIL / 127 SKIP**.
- Handler pencatat forward terpasang: **44/83 forward terbukti fire**
  dengan handler menerima argumen (43 + OnReady), 642 fire total.
- Sisa FAIL: pawn-command-registered (bug 8) dan widget.png 404
  code 10004 (widget guild nonaktif; tes kini skip beralasan).
- Native terpanggil modul uji: 536/574 sebelum domain extra; extra
  menutup upload file, widget png, getter CDN, error-path legacy
  ban/kick, welcome/onboarding/incident/member-verification invalid,
  dan 6 lobby Ex bearer palsu.
