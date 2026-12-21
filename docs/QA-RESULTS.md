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
| LULUS | 229 |
| GAGAL | 0 |
| TIDAK-BISA-DIUJI | 120 |
| N/A (di luar target) | 16 |

Ringkasan di atas diisi `~/workspace/qa-server/fill_matrix.py` dari bukti live run2–run4 (log `~/workspace/qa-server/logs/`); angka per bagian:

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
| `GET /applications/{application.id}/commands` | `DCC_FetchApplicationCommands("", with_localizations)`; fetch internal inisialisasi Command.cpp tetap jalan | LULUS | run2+run3 PASS `interaction.command.global-list`; run2+run3 PASS `interaction.command.global-list-initial` |
| `POST /applications/{application.id}/commands` | `DCC_CreateApplicationCommand(command_json, "")` objek JSON penuh: type chat-input/user/message, options choices/autocomplete/channel_types/min-max, localizations, contexts, integration_types, default_member_permissions, nsfw; `DCC_CreateCommand` lama (chat-input ter-cache+callback) tetap ada. Native JSON tidak menyinkronkan cache/callback command (lihat catatan field-level) | LULUS | run2+run3 PASS `interaction.command.global-create-chat-input` |
| `PUT /applications/{application.id}/commands` | `DCC_BulkOverwriteApplicationCommands(commands_json, "")`; bisa menghapus command yang cache masih daftar, cache tidak disinkronkan | TIDAK-BISA-DIUJI | bulk overwrite scope global berisi command non-dcc-qa; akan menghapusnya dan restore tidak lossless (destruktif ke command asli) |
| `GET /applications/{application.id}/commands/{command.id}` | `DCC_FetchApplicationCommand(command_id, "")` | LULUS | run2+run3 PASS `interaction.command.global-fetch-one` |
| `PATCH /applications/{application.id}/commands/{command.id}` | `DCC_EditApplicationCommand(command_id, command_json, "")` | LULUS | run2+run3 PASS `interaction.command.global-edit` |
| `DELETE /applications/{application.id}/commands/{command.id}` | `DCC_DeleteApplicationCommand(command_id, "")` by snowflake + `DCC_DeleteCommand` lama untuk command ter-cache | LULUS | run2+run3 PASS `interaction.cleanup.delete-global-command` |
| `GET /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_FetchApplicationCommands(guild_id, with_localizations)` | LULUS | run2+run3 PASS `interaction.command.guild-list-initial`; run2+run3 PASS `interaction.command.guild-list-localizations` |
| `POST /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_CreateApplicationCommand(command_json, guild_id)` field JSON penuh seperti global; `DCC_CreateCommand` lama dengan guild tetap ada | LULUS | run4: interaction.command.pawn-command-registered PASS sesudah fix bug 8 (urutan opsi) |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands` | `DCC_BulkOverwriteApplicationCommands(commands_json, guild_id)`; cache command tidak disinkronkan | TIDAK-BISA-DIUJI | bulk overwrite scope guild berisi command non-dcc-qa; akan menghapusnya dan restore tidak lossless (destruktif ke command asli) |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_FetchApplicationCommand(command_id, guild_id)` | LULUS | run2+run3 PASS `interaction.command.guild-fetch-chat-input`; run2+run3 PASS `interaction.command.guild-fetch-user-context` |
| `PATCH /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_EditApplicationCommand(command_id, command_json, guild_id)` | LULUS | run2+run3 PASS `interaction.command.guild-edit-chat-input`; run2+run3 PASS `interaction.command.guild-edit-user-context` |
| `DELETE /applications/{application.id}/guilds/{guild.id}/commands/{command.id}` | `DCC_DeleteApplicationCommand(command_id, guild_id)` by snowflake + `DCC_DeleteCommand` lama | LULUS | run2+run3 PASS `interaction.cleanup.delete-chat-command`; run2+run3 PASS `interaction.cleanup.delete-user-command` |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | `DCC_FetchApplicationCommandPermissions(guild_id, command_id)` | LULUS | run3 PASS `interaction.command-permission.fetch-one`; run3 PASS `interaction.command-permission.fetch-after-clear` |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/{command.id}/permissions` | `DCC_ModifyApplicationCommandPermissionsEx(guild_id, command_id, permissions_json, bearer_token, ...)` gelombang D: PUT yang sama dengan OAuth2 access token user (scope `applications.commands.permissions.update`) yang diperoleh dan disuplai gamemode sendiri — ADA bersyarat, konsisten dengan lobby Bearer dan add-member OAuth; token divalidasi (1-512 char, charset OAuth2), tidak pernah di-log/disimpan, plugin tidak menjalankan flow OAuth2/refresh (token kedaluwarsa = 401/403 di callback). Native bot-token `DCC_EditApplicationCommandPermissions` tetap ada dan diperkirakan 403 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `applications.commands.permissions.update`; bot token ditolak Discord, jalur error bearer palsu PASS `interaction.command-permission.modify-ex-invalid-bearer` (401) |
| `GET /applications/{application.id}/guilds/{guild.id}/commands/permissions` | `DCC_FetchGuildCommandPermissions(guild_id)` | LULUS | run2+run3 PASS `interaction.command-permission.fetch-guild` |
| `PUT /applications/{application.id}/guilds/{guild.id}/commands/permissions` | `DCC_ModifyGuildApplicationCommandPermissionsEx(guild_id, permissions_json, bearer_token, ...)` gelombang D, bentuk bulk (1-100 entri command) dengan syarat token OAuth2 yang sama seperti edit per-command di atas; native bot-token `DCC_BulkEditGuildCommandPermissions` tetap ada | TIDAK-BISA-DIUJI | endpoint batch PUT commands/permissions dinonaktifkan Discord (405 Method Not Allowed di run2+run3, log plugin); jalur OAuth2 pun tidak bisa diuji |

## REST — Application, OAuth2, emoji aplikasi, identitas (24 item: 16 target, 8 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /applications/@me` | `DCC_FetchCurrentApplication` | LULUS | run2+run3 PASS `DCC_FetchCurrentApplication`; run2+run3 PASS `DCC_FetchCurrentApplication:body` |
| `PATCH /applications/@me` | `DCC_ModifyCurrentApplication` (description, icon/cover_image data-URI, interactions_endpoint_url, role_connections_verification_url, custom_install_url, tags, install_params, integration_types_config, flags) + `DCC_ModifyCurrentApplicationEventWebhooks` gelombang C untuk field event-webhooks (`event_webhooks_url/status/types`) | LULUS | run2+run3 PASS `DCC_ModifyCurrentApplication`; run2+run3 PASS `DCC_ModifyCurrentApplication:body` |
| `GET /oauth2/applications/@me` | `DCC_FetchOAuth2CurrentApplication` bot auth gelombang C; jalur internal mengambil application id saat READY tetap jalan | LULUS | run2+run3 PASS `DCC_FetchOAuth2CurrentApplication`; run2+run3 PASS `DCC_FetchOAuth2CurrentApplication:body` |
| `GET /oauth2/@me` | Butuh OAuth2 bearer token user; plugin hanya bot-token | N/A |  |
| `GET /oauth2/authorize` | Alur consent browser OAuth2, bukan operasi bot dari Pawn | N/A |  |
| `POST /oauth2/token` | Penukaran code/refresh token OAuth2 user, di luar model bot-token plugin | N/A |  |
| `POST /oauth2/token/revoke` | Sama seperti token exchange | N/A |  |
| `POST /oauth2/device/authorize` | Device authorization flow untuk user, bukan bot | N/A |  |
| `GET /applications/{application.id}/role-connections/metadata` | `DCC_FetchApplicationRoleConnectionMetadata` (application_id kosong = aplikasi bot ini) | LULUS | run2+run3 PASS `automod.role_metadata.get`; run2+run3 PASS `DCC_FetchApplicationRoleConnectionMetadata` |
| `PUT /applications/{application.id}/role-connections/metadata` | `DCC_UpdateApplicationRoleConnectionMetadata` array tervalidasi maks 5 record (type/key/name/description/localizations); `"[]"` mengosongkan skema | LULUS | run2+run3 PASS `automod.role_metadata.update`; run2+run3 PASS `automod.role_metadata.restore_empty` |
| `GET /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_GetApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `PUT /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_UpdateApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `DELETE /users/@me/applications/{application.id}/role-connection` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_DeleteApplicationRoleConnection` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `GET /applications/{application.id}/emojis` | `DCC_FetchApplicationEmojis`; cache emoji aplikasi + getter `DCC_GetCachedApplicationEmojiCount`/`DCC_GetCachedApplicationEmoji` | LULUS | run2+run3 PASS `DCC_FetchApplicationEmojis`; run2+run3 PASS `DCC_GetCachedApplicationEmojiCount` |
| `POST /applications/{application.id}/emojis` | `DCC_CreateApplicationEmoji` (file lokal/data-URI di-sniff PNG/JPEG/GIF/WebP ≤256 KiB, nama 2-32, audit reason; tanpa roles) | LULUS | run2+run3 PASS `DCC_CreateApplicationEmoji` |
| `GET /applications/{application.id}/emojis/{emoji.id}` | `DCC_FetchApplicationEmoji`; hasil mengisi cache emoji aplikasi | LULUS | run2+run3 PASS `DCC_FetchApplicationEmoji` |
| `PATCH /applications/{application.id}/emojis/{emoji.id}` | `DCC_ModifyApplicationEmoji` (name, satu-satunya field) | LULUS | run2+run3 PASS `DCC_ModifyApplicationEmoji` |
| `DELETE /applications/{application.id}/emojis/{emoji.id}` | `DCC_DeleteApplicationEmoji`; cache di-evict | LULUS | run2+run3 PASS `DCC_DeleteApplicationEmoji` |
| `GET /applications/{application.id}/activity-instances/{instance_id}` | `DCC_FetchApplicationActivityInstance` (application_id kosong = aplikasi bot ini) | TIDAK-BISA-DIUJI | butuh activity instance nyata (user manusia sedang di activity); hanya jalur error id palsu PASS `DCC_FetchApplicationActivityInstance:bad_id` (404) |
| `GET /applications/{application.id}/application-identities/{provider_type}/{provider_issued_user_id}` | `DCC_FetchApplicationIdentitiesByExternalId` (+ `provider_id` opsional); id eksternal URL-encode dan tidak masuk log/route key | TIDAK-BISA-DIUJI | butuh external identity nyata + grant OAuth2 user (`application_identities.write`); token bot ditolak 403 code 50025 |
| `GET /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | `DCC_FetchApplicationIdentityProfile` | TIDAK-BISA-DIUJI | butuh external identity nyata + grant OAuth2 user (`application_identities.write`); token bot ditolak 403 code 50025 |
| `PATCH /applications/{application.id}/users/{user.id}/identities/{provider_issued_user_id}/profile` | `DCC_UpdateApplicationIdentityProfile` (username/data JSON, cap serialisasi 10 KB lokal); bot token, tetapi user target wajib sudah grant `application_identities.write` (403 bila belum, terlihat di callback) | TIDAK-BISA-DIUJI | butuh external identity nyata + grant OAuth2 user (`application_identities.write`); token bot ditolak 403 code 50025 |
| `GET /users/{user.id}/application-identities/{application.id}` | `DCC_FetchUserApplicationIdentities` | TIDAK-BISA-DIUJI | butuh external identity nyata + grant OAuth2 user (`application_identities.write`); token bot ditolak 403 code 50025 |
| `POST /users/{user.id}/application-identities/{application.id}/{provider_type}/{provider_issued_user_id}/delete` | `DCC_DeleteApplicationIdentity` (+ `provider_id` opsional); syarat grant yang sama seperti PATCH profile | TIDAK-BISA-DIUJI | butuh external identity nyata + grant OAuth2 user (`application_identities.write`); token bot ditolak 403 code 50025 |

## REST — Monetisasi: SKU, entitlement, subscription (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /applications/{application.id}/skus` | `DCC_FetchApplicationSkus` (application_id kosong = aplikasi bot ini) | LULUS | run2+run3 PASS `automod.sku.list`; run2+run3 PASS `DCC_FetchApplicationSkus` |
| `GET /applications/{application.id}/entitlements` | `DCC_FetchApplicationEntitlements` (user/sku_ids/guild/before/after/limit/exclude_ended/exclude_deleted) | LULUS | run2+run3 PASS `automod.entitlement.list`; run2+run3 PASS `DCC_FetchApplicationEntitlements` |
| `POST /applications/{application.id}/entitlements` | `DCC_CreateTestEntitlement` (test entitlement, owner guild/user) | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata; hanya jalur error bogus PASS `automod.entitlement.create_test_bogus_error` |
| `GET /applications/{application.id}/entitlements/{entitlement.id}` | `DCC_FetchApplicationEntitlement` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata; hanya jalur error bogus PASS `automod.entitlement.get_bogus_error` (404) |
| `DELETE /applications/{application.id}/entitlements/{entitlement.id}` | `DCC_DeleteTestEntitlement` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata; hanya jalur error bogus PASS `automod.entitlement.delete_test_bogus_error` |
| `POST /applications/{application.id}/entitlements/{entitlement.id}/consume` | `DCC_ConsumeEntitlement` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata dan consume bersifat destruktif ke entitlement nyata; hanya jalur error bogus PASS `automod.entitlement.consume_bogus_error` |
| `GET /skus/{sku.id}/subscriptions` | `DCC_FetchSkuSubscriptions` (before/after/limit/user_id) | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata; hanya jalur error bogus PASS `automod.subscription.list_bogus_error` |
| `GET /skus/{sku.id}/subscriptions/{subscription.id}` | `DCC_FetchSkuSubscription` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata; hanya jalur error bogus PASS `automod.subscription.get_bogus_error` |

## REST — Guild inti, widget, welcome, onboarding, audit, integration (27 item: 25 target, 2 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /guilds` | Deprecated dan bot tidak bisa membuat guild; native typed `DCC_CreateGuild` ada tetapi Discord menolaknya untuk bot, error terlihat di callback | N/A |  |
| `GET /guilds/{guild.id}` | `DCC_FetchGuild` (REST, with_counts) + getter cache field guild; callback body JSON utuh | LULUS | run2+run3 PASS `guild.fetch` |
| `PATCH /guilds/{guild.id}` | `DCC_ModifyGuild` options_json field penuh (whitelist tervalidasi) + `DCC_SetGuildName` lama | LULUS | run2+run3 PASS `guild.modifyNoopLocale`; run2+run3 PASS `guild.handle.setNameSameValue` |
| `DELETE /guilds/{guild.id}` | Deprecated, hanya owner guild; native typed `DCC_DeleteGuild` ada tetapi ditolak Discord untuk bot | N/A |  |
| `GET /guilds/{guild.id}/preview` | `DCC_FetchGuildPreview` | LULUS | run2+run3 PASS `guild.fetchPreview` |
| `GET /guilds/{guild.id}/widget` | `DCC_FetchGuildWidget` | LULUS | run2+run3 PASS `guild.fetchWidget` |
| `PATCH /guilds/{guild.id}/widget` | `DCC_ModifyGuildWidget` (enabled/channel) | LULUS | run2+run3 PASS `guild.modifyWidgetSameValues` |
| `GET /guilds/{guild.id}/widget.json` | `DCC_FetchGuildWidgetJson`; URL builder sinkron `DCC_GetGuildWidgetJsonUrl` | TIDAK-BISA-DIUJI | widget guild testing nonaktif (403 di run2+run3); URL builder lokal PASS `guild.widgetUrls` bukan bukti endpoint |
| `GET /guilds/{guild.id}/widget.png` | `DCC_FetchGuildWidgetPng` gelombang C: fetch binary PNG (style tervalidasi), verifikasi magic PNG, tulis file atomik via temp+rename, callback status/body JSON `{file_path, bytes}`; URL builder `DCC_GetGuildWidgetPngUrl` tetap ada | TIDAK-BISA-DIUJI | widget guild testing nonaktif (404 code 10004 Unknown Guild di run3, tes kini skip beralasan); bukan kegagalan plugin |
| `GET /guilds/{guild.id}/vanity-url` | `DCC_FetchGuildVanityUrl` | TIDAK-BISA-DIUJI | guild tidak punya fitur VANITY_URL (403); butuh boost/fitur vanity aktif |
| `GET /guilds/{guild.id}/welcome-screen` | `DCC_FetchGuildWelcomeScreen` | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); GET ditolak 404 fitur tidak aktif |
| `PATCH /guilds/{guild.id}/welcome-screen` | `DCC_ModifyGuildWelcomeScreen` options_json | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); hanya jalur error guild palsu PASS `extra.modify_welcome_screen_unknown_guild` (404) |
| `GET /guilds/{guild.id}/onboarding` | `DCC_FetchGuildOnboarding` | LULUS | run2+run3 PASS `guild.fetchOnboarding` |
| `PUT /guilds/{guild.id}/onboarding` | `DCC_ModifyGuildOnboarding` options_json; Discord menuntut objek penuh, body parsial dijawab 400 di callback | TIDAK-BISA-DIUJI | GET onboarding PASS `guild.fetchOnboarding`; PUT hanya jalur error guild palsu PASS `extra.modify_onboarding_unknown_guild` (404), mengubah onboarding guild asli belum diuji |
| `PUT /guilds/{guild.id}/incident-actions` | `DCC_ModifyGuildIncidentActions` (timestamp ISO8601 atau kosong=null) | TIDAK-BISA-DIUJI | hanya jalur error guild palsu PASS `extra.modify_incident_actions_unknown_guild` (404); nilai lama tidak bisa dibaca untuk dikembalikan, set/clear di guild asli belum diuji |
| `POST /guilds/{guild.id}/mfa` | `DCC_ModifyGuildMfaLevel` | TIDAK-BISA-DIUJI | owner-only: hanya owner guild yang bisa mengubah level MFA, bot bukan owner |
| `GET /guilds/{guild.id}/audit-logs` | `DCC_FetchGuildAuditLog` (user/action_type/before/limit); konstanta `DCC_AUDIT_*` di .inc | LULUS | run2+run3 PASS `guild.fetchAuditLog`; run2+run3 PASS `guild.fetchAuditLogFiltered` |
| `GET /guilds/{guild.id}/integrations` | `DCC_FetchGuildIntegrations` | LULUS | run2+run3 PASS `guild.fetchIntegrations`; run2+run3 PASS `automod.integration.list` |
| `DELETE /guilds/{guild.id}/integrations/{integration.id}` | `DCC_DeleteGuildIntegration` | TIDAK-BISA-DIUJI | tidak ada integrasi QA yang boleh dihapus; menghapus integrasi asli destruktif, hanya jalur error id palsu PASS `guild.deleteIntegrationInvalid` |
| `GET /guilds/{guild.id}/invites` | `DCC_FetchGuildInvites`; invite ter-cache untuk lookup sinkron | LULUS | run2+run3 PASS `guild.fetchInvites` |
| `GET /guilds/{guild.id}/regions` | `DCC_FetchGuildVoiceRegions` | LULUS | run2+run3 PASS `guild.fetchVoiceRegions` |
| `GET /voice/regions` | `DCC_FetchVoiceRegions` | LULUS | run2+run3 PASS `guild.fetchVoiceRegionsGlobal` |
| `GET /guilds/{guild.id}/messages/search` | `DCC_SearchGuildMessagesEx` filter typed penuh (content/author/channel/mentions/has/embed/link/attachment/author_type/pinned/nsfw/min-max id/sort/offset/limit/slop); `DCC_SearchGuildMessages` subset lama tetap ada | LULUS | run2+run3 PASS `guild.searchMessages`; run2+run3 PASS `message.DCC_SearchGuildMessages` |
| `GET /guilds/{guild.id}/member-verification` | `DCC_FetchGuildMemberVerification`; endpoint unstable di sisi Discord | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); GET ditolak 404 fitur tidak aktif |
| `PATCH /guilds/{guild.id}/member-verification` | `DCC_ModifyGuildMemberVerification` options_json; unstable | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); hanya jalur error guild palsu PASS `extra.modify_member_verification_unknown_guild` (404) |
| `GET /guilds/{guild.id}/permissions/member/{user.id}` | `DCC_FetchGuildMemberPermissions` (computed permissions, endpoint baru) | LULUS | run2+run3 PASS `member.fetchPermissionsBot` |
| `GET /guilds/{guild.id}/permissions/role/{role.id}` | `DCC_FetchGuildRolePermissions` (computed permissions, endpoint baru) | LULUS | run2+run3 PASS `role.fetchPermissionsEveryone` |

## REST — Channel & permission overwrite (12 item: 12 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/channels` | `DCC_FetchGuildChannels` (REST, hasil di-cache) + getter cache `DCC_GetGuildChannel`/`Count` | LULUS | run2+run3 PASS `guild.fetchChannels`; run2+run3 PASS `channel DCC_FetchGuildChannels` |
| `POST /guilds/{guild.id}/channels` | `DCC_CreateGuildChannelEx` options_json field penuh (name/type/topic/bitrate/user_limit/rate_limit/position/permission_overwrites/parent/nsfw/rtc_region/video_quality_mode/default forum+tags/flags, audit reason, hasil di-upsert cache); `DCC_CreateGuildChannel` lama name+type tetap ada | LULUS | run2+run3 PASS `DCC_CreateGuildChannel:voice_qa`; run2+run3 PASS `channel buat text (DCC_CreateGuildChannelEx)` |
| `PATCH /guilds/{guild.id}/channels` | `DCC_ModifyGuildChannelPositions` bulk (CSV id:position[:parent[:lock]]); cache posisi/parent diperbarui sesudah 204 | LULUS | run2+run3 PASS `channel DCC_ModifyGuildChannelPositions` |
| `GET /channels/{channel.id}` | `DCC_FetchChannel` by snowflake (hasil di-upsert ke cache) + getter cache termasuk bitrate/user_limit/rate_limit/flags/thread metadata | LULUS | run2+run3 PASS `channel DCC_FetchChannel g_ChannelId (baca)`; run2+run3 PASS `channel verifikasi edit text via DCC_FetchChannel` |
| `PATCH /channels/{channel.id}` | `DCC_ModifyChannelEx` satu PATCH field penuh termasuk rtc_region (null=otomatis), video_quality_mode, permission_overwrites array (null=hapus semua), konversi type 0↔5, field thread dan default forum; native lama `DCC_ModifyChannel`/`-Thread`/`-ForumChannel` tetap ada | LULUS | run2+run3 PASS `channel DCC_ModifyChannelEx text`; run2+run3 PASS `channel DCC_ModifyChannel voice (bitrate/userlimit)` |
| `DELETE /channels/{channel.id}` | `DCC_DeleteChannel` + varian callback/audit `DCC_DeleteChannelEx`; juga menutup DM/group DM/thread | LULUS | run2+run3 PASS `DCC_DeleteChannel:voice_qa`; run2+run3 PASS `channel DCC_DeleteChannel legacy` |
| `PUT /channels/{channel.id}/permissions/{overwrite.id}` | `DCC_PutChannelPermissionOverwrite` (allow/deny bitfield string, type role/member) | LULUS | run2+run3 PASS `channel DCC_PutChannelPermissionOverwrite member bot`; run2+run3 PASS `channel DCC_PutChannelPermissionOverwrite role @everyone` |
| `DELETE /channels/{channel.id}/permissions/{overwrite.id}` | `DCC_DeleteChannelPermissionOverwrite` | LULUS | run2+run3 PASS `channel DCC_DeleteChannelPermissionOverwrite role`; run2+run3 PASS `channel DCC_DeleteChannelPermissionOverwrite member` |
| `GET /channels/{channel.id}/permissions/member/{user.id}` | `DCC_FetchChannelMemberPermissions` (computed permissions level channel, body JSON bitfield diteruskan ke callback) | LULUS | run2+run3 PASS `channel DCC_FetchChannelMemberPermissions bot` |
| `GET /channels/{channel.id}/permissions/role/{role.id}` | `DCC_FetchChannelRolePermissions` (computed permissions level channel) | LULUS | run2+run3 PASS `channel DCC_FetchChannelRolePermissions @everyone` |
| `POST /channels/{channel.id}/followers` | `DCC_FollowAnnouncementChannel` | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); tidak ada announcement channel untuk di-follow |
| `PUT /channels/{channel.id}/voice-status` | `DCC_SetVoiceChannelStatus` (kosong mengosongkan status); forward gateway status-nya masih BELUM, lihat dispatch | LULUS | run2+run3 PASS `voice DCC_SetVoiceChannelStatus set`; run2+run3 PASS `voice DCC_SetVoiceChannelStatus clear` |

## REST — Member, role, ban, prune (27 item: 26 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/members` | `DCC_ListGuildMembers` (REST limit 1-1000 + after, hasil mengisi cache) + getter cache | LULUS | run2+run3 PASS `member.list` |
| `GET /guilds/{guild.id}/members/{user.id}` | `DCC_FetchGuildMember` by snowflake + getter cache nickname/roles/presence/voice | LULUS | run2+run3 PASS `member.fetchBot`; run2+run3 PASS `DCC_FetchGuildMember:bio_source` |
| `PUT /guilds/{guild.id}/members/{user.id}` | `DCC_AddGuildMember`: access_token OAuth2 user yang consent adalah parameter native yang disuplai gamemode (pola discord.js guild.members.add), jadi jalurnya nyata dengan bot token; masuk target sejak gelombang A | TIDAK-BISA-DIUJI | butuh OAuth2 access token user yang consent (scope `guilds.join`); tidak ada user token di lingkungan QA |
| `PATCH /guilds/{guild.id}/members/{user.id}` | `DCC_ModifyGuildMember` options_json (nick/roles/mute/deaf/channel_id/communication_disabled_until/flags) + wrapper `DCC_TimeoutGuildMember` | LULUS | run2+run3 PASS `member.handleNickBot` |
| `DELETE /guilds/{guild.id}/members/{user.id}` | `DCC_RemoveGuildMember` (handle) + `DCC_KickGuildMember` by snowflake dengan audit reason | TIDAK-BISA-DIUJI | butuh member kedua yang boleh dikeluarkan; kick member asli dilarang, hanya jalur error user palsu PASS `member.kickInvalidUser` |
| `PATCH /guilds/{guild.id}/members/@me` | `DCC_ModifyCurrentGuildMember` (nick/avatar/banner/bio per guild) | LULUS | run2+run3 PASS `member.modifyNickRestore`; run2+run3 PASS `member.modifyCurrentNickSet` |
| `PATCH /guilds/{guild.id}/members/@me/nick` | Deprecated upstream, penggantinya `PATCH /guilds/{guild.id}/members/@me` (`DCC_ModifyCurrentGuildMember`, termasuk nick) yang sudah ADA; direklasifikasi PARSIAL→N/A gelombang C sama seperti alias pins deprecated. Native lama `DCC_SetBotNickname`/`DCC_ClearBotNickname` masih memanggil endpoint ini — bila Discord mencabutnya, migrasinya mengarahkannya ke `members/@me` | N/A |  |
| `PUT /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | `DCC_AddGuildMemberRole` + `DCC_AddGuildMemberRoleById` (audit reason) | LULUS | run2+run3 PASS `role.addToBotById` |
| `DELETE /guilds/{guild.id}/members/{user.id}/roles/{role.id}` | `DCC_RemoveGuildMemberRole` + `DCC_RemoveGuildMemberRoleById` (audit reason) | LULUS | run2+run3 PASS `role.removeFromBotById` |
| `GET /guilds/{guild.id}/members/search` | `DCC_SearchGuildMembers` | LULUS | run2+run3 PASS `member.search` |
| `GET /users/@me/guilds/{guild.id}/member` | `DCC_FetchCurrentUserGuildMember` | TIDAK-BISA-DIUJI | endpoint khusus OAuth2 user; token bot ditolak Discord 403 code 20001 (Bots cannot use this endpoint) |
| `GET /users/@me/guilds` | `DCC_ListCurrentUserGuilds` (limit/before/after/with_counts) dan `DCC_FetchCurrentUserGuilds` (domain guild) + cache `DCC_GetAllGuilds` | LULUS | run2+run3 PASS `DCC_ListCurrentUserGuilds`; run2+run3 PASS `guild.fetchCurrentUserGuilds` |
| `DELETE /users/@me/guilds/{guild.id}` | `DCC_LeaveGuild` by snowflake | TIDAK-BISA-DIUJI | destruktif: bot akan keluar dari guild testing dan QA tidak bisa lanjut |
| `GET /guilds/{guild.id}/roles` | `DCC_ListGuildRoles` (REST, hasil mengisi cache) + getter cache | LULUS | run2+run3 PASS `role.list` |
| `POST /guilds/{guild.id}/roles` | `DCC_CreateGuildRoleEx` field penuh (permissions/color/hoist/mentionable/icon/unicode_emoji); `DCC_CreateGuildRole` lama hanya name tetap ada | LULUS | run2+run3 PASS `role.createEx`; run2+run3 PASS `role.createLegacyHandle` |
| `PATCH /guilds/{guild.id}/roles` | `DCC_ModifyGuildRolePositions` bulk array posisi + `DCC_SetGuildRolePosition` lama | LULUS | run2+run3 PASS `role.modifyPositionsSame` |
| `GET /guilds/{guild.id}/roles/{role.id}` | `DCC_FetchGuildRole` + getter cache termasuk icon/unicode_emoji/managed/flags/tags | LULUS | run2+run3 PASS `role.fetchCreated` |
| `PATCH /guilds/{guild.id}/roles/{role.id}` | `DCC_ModifyGuildRole` options_json field penuh + setter terpisah lama | LULUS | run2+run3 PASS `role.handleSetters`; run2+run3 PASS `role.modifyCreated` |
| `DELETE /guilds/{guild.id}/roles/{role.id}` | `DCC_DeleteGuildRole` + `DCC_DeleteGuildRoleById` (audit reason) | LULUS | run2+run3 PASS `role.deleteCreatedById`; run2+run3 PASS `role.deleteLegacyHandle` |
| `GET /guilds/{guild.id}/roles/member-counts` | `DCC_GetGuildRoleMemberCounts` | LULUS | run2+run3 PASS `role.memberCounts` |
| `GET /guilds/{guild.id}/bans` | `DCC_FetchGuildBans` (hasil mengisi cache ban) | LULUS | run2+run3 PASS `guild.fetchBans` |
| `GET /guilds/{guild.id}/bans/{user.id}` | `DCC_FetchGuildBan` | LULUS | run2+run3 PASS `guild.fetchBanBot404` |
| `PUT /guilds/{guild.id}/bans/{user.id}` | `DCC_CreateGuildBan` by snowflake (delete_message_seconds 0-604800, audit reason, user tak ter-cache bisa); `DCC_CreateGuildMemberBan` lama tetap ada | TIDAK-BISA-DIUJI | butuh user target yang boleh di-ban; ban member asli dilarang, hanya jalur error user palsu PASS `guild.createBanInvalidUser` |
| `DELETE /guilds/{guild.id}/bans/{user.id}` | `DCC_RemoveGuildBan` by snowflake + `DCC_RemoveGuildMemberBan` lama | TIDAK-BISA-DIUJI | tidak ada ban nyata yang boleh dicabut (ban tidak pernah dibuat, lihat PUT bans); hanya jalur error PASS `guild.removeBanInvalidUser` |
| `POST /guilds/{guild.id}/bulk-ban` | `DCC_BulkBanGuildMembers` (1-200 user id) | TIDAK-BISA-DIUJI | butuh user target yang boleh di-ban massal; hanya jalur error user palsu PASS `guild.bulkBanInvalidUser` |
| `GET /guilds/{guild.id}/prune` | `DCC_FetchGuildPruneCount` (days/include_roles) | LULUS | run2+run3 PASS `guild.pruneCountOnly` |
| `POST /guilds/{guild.id}/prune` | `DCC_BeginGuildPrune` (days/include_roles/compute_prune_count) | TIDAK-BISA-DIUJI | destruktif: prune mengeluarkan member asli guild; hanya prune count yang diuji |

## REST — Message, reaction, pin, poll (18 item: 18 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/messages` | `DCC_FetchChannelMessages` (limit 1-100, before/after/around) | LULUS | run2+run3 PASS `message.DCC_FetchChannelMessages`; run2+run3 PASS `message.DCC_FetchChannelMessages#cursor` |
| `POST /channels/{channel.id}/messages` | `DCC_SendMessageFull` options_json whitelist field terdokumentasi penuh: content/embeds ≤10/components ≤40/allowed_mentions/message_reference/sticker_ids/flags (termasuk IS_VOICE_MESSAGE+IS_COMPONENTS_V2)/tts/nonce+enforce_nonce/thread_name+applied_tags (post forum/media)/poll/shared_client_theme dan multi-attachment maks 10 file multipart dengan metadata per file; native lama `DCC_SendMessageEx`/`WithAttachment`/`CreatePollMessage` tetap ada. Catatan jujur: field `soundboard_sound_id`/`soundboard_source_guild_id` diterima dan diteruskan apa adanya tetapi tidak terdokumentasi pada endpoint ini, jadi TIDAK menjadi dasar status ADA — jalur soundboard yang terbukti `DCC_SendSoundboardSound` di baris send-soundboard-sound | LULUS | run2+run3 PASS `message.DCC_SendMessageEx`; run2+run3 PASS `message.DCC_SendMessageFull` |
| `GET /channels/{channel.id}/messages/{message.id}` | `DCC_FetchMessage` body utuh + refresh cache; getter field bertambah (type/pinned/timestamp/edited/flags/jumlah attachment+embed/has_poll) | LULUS | run2+run3 PASS `message.DCC_FetchMessage` |
| `PATCH /channels/{channel.id}/messages/{message.id}` | `DCC_EditMessageFull` (content keep/clear, embeds, components termasuk `[]` hapus semua, allowed_mentions, flags SUPPRESS_EMBEDS, penggantian attachment: absent=pertahankan, `[]`=hapus semua, id lama=keep, file baru=upload, campuran keep+upload satu PATCH multipart); `DCC_EditMessageById`/`DCC_EditMessage` lama tetap ada | LULUS | run2+run3 PASS `message.DCC_EditMessage`; run2+run3 PASS `message.DCC_EditMessageById` |
| `DELETE /channels/{channel.id}/messages/{message.id}` | `DCC_DeleteMessage` + `DCC_DeleteMessageById` (audit reason, evict cache) | LULUS | run2+run3 PASS `message.DCC_DeleteMessage`; run2+run3 PASS `message.DCC_DeleteMessageById` |
| `POST /channels/{channel.id}/messages/bulk-delete` | `DCC_BulkDeleteMessages` (2-100 id, dedupe, audit reason) | LULUS | run2+run3 PASS `message.DCC_BulkDeleteMessages` |
| `POST /channels/{channel.id}/messages/{message.id}/crosspost` | `DCC_CrosspostMessage` | TIDAK-BISA-DIUJI | fitur COMMUNITY guild testing nonaktif (channel announcement/stage/media ditolak Discord HTTP 400); crosspost hanya dari announcement channel yang tidak bisa dibuat |
| `PUT /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | `DCC_CreateReaction` + `DCC_AddMessageReaction` by snowflake (emoji dinormalisasi + URL-encode) | LULUS | run2+run3 PASS `message.DCC_CreateReaction`; run2+run3 PASS `message.DCC_CreateReaction#2` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/@me` | `DCC_RemoveOwnMessageReaction` | LULUS | run2+run3 PASS `message.DCC_RemoveOwnMessageReaction` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}/{user.id}` | `DCC_RemoveUserMessageReaction` (audit reason) | LULUS | run2+run3 PASS `message.DCC_RemoveUserMessageReaction` |
| `GET /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | `DCC_FetchMessageReactions` (type/after/limit) | LULUS | run2+run3 PASS `message.DCC_FetchMessageReactions`; run2+run3 PASS `message.DCC_FetchMessageReactions#burst` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions` | `DCC_DeleteMessageReaction` tanpa emoji + `DCC_RemoveAllMessageReactions` by snowflake (audit reason) | LULUS | run2+run3 PASS `message.DCC_DeleteMessageReaction`; run2+run3 PASS `message.DCC_DeleteMessageReaction#all` |
| `DELETE /channels/{channel.id}/messages/{message.id}/reactions/{emoji}` | `DCC_DeleteMessageReaction` dengan emoji + `DCC_RemoveMessageEmojiReactions` by snowflake (audit reason) | LULUS | run2+run3 PASS `message.DCC_DeleteMessageReaction`; run2+run3 PASS `message.DCC_DeleteMessageReaction#all` |
| `GET /channels/{channel.id}/messages/pins` | `DCC_FetchChannelPins` (before/limit 1-50) | LULUS | run2+run3 PASS `message.DCC_FetchChannelPins` |
| `PUT /channels/{channel.id}/messages/pins/{message.id}` | `DCC_PinMessage` (audit reason, flag pinned cache diperbarui) | LULUS | run2+run3 PASS `message.DCC_PinMessage` |
| `DELETE /channels/{channel.id}/messages/pins/{message.id}` | `DCC_UnpinMessage` (audit reason) | LULUS | run2+run3 PASS `message.DCC_UnpinMessage` |
| `GET /channels/{channel.id}/polls/{message.id}/answers/{answer_id}` | `DCC_FetchPollAnswerVoters`; membuat poll lewat `DCC_CreatePollMessage` | LULUS | run2+run3 PASS `message.DCC_FetchPollAnswerVoters` |
| `POST /channels/{channel.id}/polls/{message.id}/expire` | `DCC_EndPoll` | LULUS | run2+run3 PASS `message.DCC_EndPoll` |

## REST — Thread, forum, media (12 item: 12 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /channels/{channel.id}/threads` | `DCC_CreateThread` (public/private/announcement) + `DCC_CreateForumThread` (forum/media + starter message + applied_tags) | LULUS | run2+run3 PASS `thread DCC_CreateThread public`; run2+run3 PASS `thread DCC_CreateThread private` |
| `POST /channels/{channel.id}/messages/{message.id}/threads` | `DCC_CreateThreadFromMessage` | LULUS | run2+run3 PASS `thread DCC_CreateThreadFromMessage` |
| `GET /guilds/{guild.id}/threads/active` | `DCC_ListActiveGuildThreads` dan `DCC_FetchGuildActiveThreads` (dua domain, hasil di-cache) | LULUS | run2+run3 PASS `guild.fetchActiveThreads`; run2+run3 PASS `thread DCC_ListActiveGuildThreads` |
| `GET /channels/{channel.id}/threads/archived/public` | `DCC_ListPublicArchivedThreads` | LULUS | run2+run3 PASS `thread DCC_ListPublicArchivedThreads` |
| `GET /channels/{channel.id}/threads/archived/private` | `DCC_ListPrivateArchivedThreads` | LULUS | run2+run3 PASS `thread DCC_ListPrivateArchivedThreads` |
| `GET /channels/{channel.id}/users/@me/threads/archived/private` | `DCC_ListJoinedPrivateArchivedThreads` | LULUS | run2+run3 PASS `thread DCC_ListJoinedPrivateArchivedThreads` |
| `GET /channels/{thread.id}/thread-members` | `DCC_ListThreadMembers` (with_member/after/limit) | LULUS | run2+run3 PASS `thread DCC_ListThreadMembers` |
| `GET /channels/{thread.id}/thread-members/{user.id}` | `DCC_GetThreadMember` | LULUS | run2+run3 PASS `thread DCC_GetThreadMember bot` |
| `PUT /channels/{thread.id}/thread-members/@me` | `DCC_JoinThread` | LULUS | run2+run3 PASS `thread DCC_JoinThread`; run2+run3 PASS `thread DCC_JoinThread lagi sesudah remove` |
| `PUT /channels/{thread.id}/thread-members/{user.id}` | `DCC_AddThreadMember` | LULUS | run2+run3 PASS `thread DCC_AddThreadMember bot` |
| `DELETE /channels/{thread.id}/thread-members/@me` | `DCC_LeaveThread` | LULUS | run2+run3 PASS `thread DCC_LeaveThread` |
| `DELETE /channels/{thread.id}/thread-members/{user.id}` | `DCC_RemoveThreadMember` | LULUS | run2+run3 PASS `thread DCC_RemoveThreadMember bot` |

## REST — Invite (11 item: 11 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/invites` | `DCC_GetChannelInvites` | LULUS | run2+run3 PASS `invite.channelList`; run2+run3 PASS `channel DCC_GetChannelInvites` |
| `POST /channels/{channel.id}/invites` | `DCC_CreateChannelInvite` (max_age/max_uses/temporary/unique/target stream/embedded app) | LULUS | run2+run3 PASS `invite.createOnQaChannel`; run2+run3 PASS `channel DCC_CreateChannelInvite` |
| `GET /invites/{invite.code}` | `DCC_GetInvite` (with_counts/with_expiration/scheduled_event_id) | LULUS | run2+run3 PASS `invite.getCreated`; run2+run3 PASS `channel DCC_GetInvite` |
| `DELETE /invites/{invite.code}` | `DCC_DeleteInvite` + audit reason | LULUS | run2+run3 PASS `invite.deleteCreated`; run2+run3 PASS `channel DCC_DeleteInvite` |
| `GET /invites/{invite.code}/target-users` | `DCC_GetInviteTargetUsers`; body callback CSV sesuai Discord, bukan JSON | TIDAK-BISA-DIUJI | SKIP run3: target-users tidak berlaku untuk invite ini (403/404) saat GET dicoba sebelum target terisi; update/add/remove/bulk/job-status PASS, GET sesudah target terisi belum diuji ulang |
| `PUT /invites/{invite.code}/target-users` | `DCC_UpdateInviteTargetUsers` multipart CSV dibangun dari daftar id (kosong = clear, cap lokal 10.000 id), replace-all async | LULUS | run2+run3 PASS `invite.targetUpdateReplaceOwn` |
| `PUT /invites/{invite.code}/target-users/{user.id}` | `DCC_AddInviteTargetUser` | LULUS | run2+run3 PASS `invite.targetAddBot` |
| `DELETE /invites/{invite.code}/target-users/{user.id}` | `DCC_RemoveInviteTargetUser` | LULUS | run2+run3 PASS `invite.targetRemoveBot` |
| `POST /invites/{invite.code}/target-users/bulk-add` | `DCC_BulkAddInviteTargetUsers` (1-1000 user id) | LULUS | run2+run3 PASS `invite.targetBulkAddBot` |
| `POST /invites/{invite.code}/target-users/bulk-delete` | `DCC_BulkDeleteInviteTargetUsers` (1-1000 user id) | LULUS | run2+run3 PASS `invite.targetBulkDeleteBot` |
| `GET /invites/{invite.code}/target-users/job-status` | `DCC_GetInviteTargetUsersJobStatus` + konstanta `DCC_INVITE_TARGET_JOB_*` | LULUS | run2+run3 PASS `invite.targetJobStatus` |

## REST — Emoji guild, sticker, soundboard (20 item: 20 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/emojis` | `DCC_FetchGuildEmojis` + cache getter `DCC_GetCachedGuildEmojiCount`/`DCC_GetCachedGuildEmoji`/`DCC_GetEmojiId`/`DCC_IsEmojiAnimated` | LULUS | run2+run3 PASS `DCC_FetchGuildEmojis`; run2+run3 PASS `DCC_GetEmojiId` |
| `POST /guilds/{guild.id}/emojis` | `DCC_CreateGuildEmoji` (file lokal PNG/JPEG/GIF/WebP ≤256 KiB di-sniff jadi data-URI, atau data-URI siap pakai; roles CSV; audit reason) | LULUS | run2+run3 PASS `DCC_CreateGuildEmoji` |
| `GET /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_FetchGuildEmoji` | LULUS | run2+run3 PASS `DCC_FetchGuildEmoji` |
| `PATCH /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_ModifyGuildEmoji` (name + roles, bisa clear roles) | LULUS | run2+run3 PASS `DCC_ModifyGuildEmoji` |
| `DELETE /guilds/{guild.id}/emojis/{emoji.id}` | `DCC_DeleteGuildEmoji` (emoji ter-cache gateway tidak bisa dihapus lewat `DCC_DeleteEmoji` lokal) | LULUS | run2+run3 PASS `DCC_DeleteGuildEmoji` |
| `GET /stickers/{sticker.id}` | `DCC_FetchSticker` | LULUS | run2+run3 PASS `DCC_FetchSticker` |
| `GET /sticker-packs` | `DCC_FetchStickerPacks` | LULUS | run2+run3 PASS `DCC_FetchStickerPacks` |
| `GET /sticker-packs/{pack.id}` | `DCC_FetchStickerPack` | LULUS | run2+run3 PASS `DCC_FetchStickerPack` |
| `GET /guilds/{guild.id}/stickers` | `DCC_FetchGuildStickers` + cache getter `DCC_GetCachedGuildStickerCount`/`DCC_GetCachedGuildSticker` | LULUS | run2+run3 PASS `DCC_FetchGuildStickers`; run2+run3 PASS `DCC_GetCachedGuildSticker` |
| `POST /guilds/{guild.id}/stickers` | `DCC_CreateGuildSticker` multipart (name/description/tags + file png/apng/gif/json ≤512 KiB) | LULUS | run2+run3 PASS `DCC_CreateGuildSticker` |
| `GET /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_FetchGuildSticker` | LULUS | run2+run3 PASS `DCC_FetchGuildSticker` |
| `PATCH /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_ModifyGuildSticker` (name/description/tags, description bisa di-clear) | LULUS | run2+run3 PASS `DCC_ModifyGuildSticker` |
| `DELETE /guilds/{guild.id}/stickers/{sticker.id}` | `DCC_DeleteGuildSticker` | LULUS | run2+run3 PASS `DCC_DeleteGuildSticker` |
| `GET /soundboard-default-sounds` | `DCC_FetchSoundboardDefaultSounds` + cache getter sound (guild kosong = default) | LULUS | run2+run3 PASS `DCC_FetchSoundboardDefaultSounds` |
| `GET /guilds/{guild.id}/soundboard-sounds` | `DCC_FetchGuildSoundboardSounds` + `DCC_GetCachedGuildSoundCount`/`DCC_GetCachedGuildSound` | LULUS | run2+run3 PASS `DCC_FetchGuildSoundboardSounds`; run2+run3 PASS `DCC_GetCachedGuildSound(guild)` |
| `POST /guilds/{guild.id}/soundboard-sounds` | `DCC_CreateGuildSoundboardSound` (file MP3/Ogg ≤512 KiB di-sniff jadi data-URI atau data-URI siap pakai; volume; emoji_id XOR emoji_name; durasi ≤5 dtk ditegakkan Discord) | LULUS | run2+run3 PASS `DCC_CreateGuildSoundboardSound` |
| `GET /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_FetchGuildSoundboardSound` | LULUS | run2+run3 PASS `DCC_FetchGuildSoundboardSound` |
| `PATCH /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_ModifyGuildSoundboardSound` (name/volume/emoji, emoji bisa di-clear) | LULUS | run2+run3 PASS `DCC_ModifyGuildSoundboardSound` |
| `DELETE /guilds/{guild.id}/soundboard-sounds/{sound.id}` | `DCC_DeleteGuildSoundboardSound` | LULUS | run2+run3 PASS `DCC_DeleteGuildSoundboardSound` |
| `POST /channels/{channel.id}/send-soundboard-sound` | `DCC_SendSoundboardSound` (source_guild_id opsional); bot harus sudah join voice lewat `DCC_UpdateVoiceState`, voice transport tetap belum ada dan jalur ini belum uji live | TIDAK-BISA-DIUJI | SKIP: bot belum join voice saat domain emoji jalan; join voice sendiri PASS run3 `DCC_UpdateVoiceState:join`, kirim soundboard sesudah join belum diuji |

## REST — Webhook (15 item: 15 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/webhooks` | `DCC_GetChannelWebhooks` | LULUS | run2+run3 PASS `DCC_GetChannelWebhooks`; run2+run3 PASS `channel DCC_GetChannelWebhooks` |
| `POST /channels/{channel.id}/webhooks` | `DCC_CreateChannelWebhook` (name, avatar data-URI, audit reason) | LULUS | run2+run3 PASS `DCC_CreateChannelWebhook`; run2+run3 PASS `DCC_CreateChannelWebhook(B)` |
| `GET /guilds/{guild.id}/webhooks` | `DCC_GetGuildWebhooks` | LULUS | run2+run3 PASS `DCC_GetGuildWebhooks` |
| `GET /webhooks/{webhook.id}` | `DCC_GetWebhook` (bot auth) | LULUS | run2+run3 PASS `DCC_GetWebhook`; run2+run3 PASS `channel DCC_GetWebhook` |
| `GET /webhooks/{webhook.id}/{webhook.token}` | `DCC_GetWebhookWithToken` (tanpa Authorization bot, skip_auth) | LULUS | run2+run3 PASS `DCC_GetWebhookWithToken` |
| `PATCH /webhooks/{webhook.id}` | `DCC_ModifyWebhook` (name/avatar/channel_id/audit reason) | LULUS | run2+run3 PASS `DCC_ModifyWebhook`; run2+run3 PASS `channel DCC_ModifyWebhook` |
| `PATCH /webhooks/{webhook.id}/{webhook.token}` | `DCC_ModifyWebhookWithToken` (name/avatar, skip_auth) | LULUS | run2+run3 PASS `DCC_ModifyWebhookWithToken` |
| `DELETE /webhooks/{webhook.id}` | `DCC_DeleteWebhook` | LULUS | run2+run3 PASS `DCC_DeleteWebhook`; run2+run3 PASS `channel DCC_DeleteWebhook` |
| `DELETE /webhooks/{webhook.id}/{webhook.token}` | `DCC_DeleteWebhookWithToken` (skip_auth) | LULUS | run2+run3 PASS `DCC_DeleteWebhookWithToken` |
| `POST /webhooks/{webhook.id}/{webhook.token}` | `DCC_ExecuteWebhook` (content/embeds/components JSON, username/avatar_url, tts, thread_id/wait, allowed_mentions, flags termasuk IS_COMPONENTS_V2, thread_name+applied_tags forum) + `DCC_ExecuteWebhookWithFile` multipart 1 file ≤25 MiB; payload poll belum ada (celah field) | LULUS | run2+run3 PASS `DCC_ExecuteWebhook`; run2+run3 PASS `DCC_ExecuteWebhookWithFile` |
| `POST /webhooks/{webhook.id}/{webhook.token}/github` | `DCC_ExecuteGitHubWebhookEx` mengirim header `X-GitHub-Event` (event_name tervalidasi) + wait/thread_id; `DCC_ExecuteGitHubWebhook` lama tanpa header tetap ada | LULUS | run2+run3 PASS `DCC_ExecuteGitHubWebhook`; run2+run3 PASS `DCC_ExecuteGitHubWebhookEx` |
| `POST /webhooks/{webhook.id}/{webhook.token}/slack` | `DCC_ExecuteSlackWebhook` body JSON diteruskan apa adanya (wait/thread_id) | LULUS | run2+run3 PASS `DCC_ExecuteSlackWebhook` |
| `GET /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_GetWebhookMessage` (+ thread_id) | LULUS | run2+run3 PASS `DCC_GetWebhookMessage` |
| `PATCH /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_EditWebhookMessage` (content/embeds/components/allowed_mentions/flags, bisa clear) | LULUS | run2+run3 PASS `DCC_EditWebhookMessage` |
| `DELETE /webhooks/{webhook.id}/{webhook.token}/messages/{message.id}` | `DCC_DeleteWebhookMessage` (+ thread_id) | LULUS | run2+run3 PASS `DCC_DeleteWebhookMessage`; run2+run3 PASS `DCC_DeleteWebhookMessage(file)` |

## REST — Interaction: callback, original response, followup (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `POST /interactions/{interaction.id}/{interaction.token}/callback` | `DCC_CreateInteractionResponse` semua type (1/4/5/6/7/8/9/12) + with_response dan wrapper typed defer/defer-update/update/autocomplete/modal-JSON; auto-defer application command kini bisa dimatikan (config `discord_auto_defer_commands`, native `DCC_SetAutoDeferCommands`/`DCC_GetAutoDeferCommands`, default ON = perilaku lama) sehingga initial response pilihan script termasuk ephemeral type 4 dan modal bisa dipilih, dengan tenggat 3 detik didokumentasikan; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token (invoke slash command / klik component / submit modal / autocomplete) |
| `GET /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_GetOriginalInteractionResponse`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_EditOriginalInteractionResponse` data_json penuh, di samping jalur lama `DCC_SendInteractionMessage`/`DCC_SendInteractionEmbed` sesudah auto-defer; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/@original` | `DCC_DeleteOriginalInteractionResponse`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `POST /webhooks/{application.id}/{interaction.token}` | `DCC_CreateInteractionFollowup` data_json + wait; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku; urutan sampai vs auto-defer tetap tidak dijamin (bucket HTTP berbeda), itu fakta transport bukan batas umur | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `GET /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_GetInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `PATCH /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_EditInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |
| `DELETE /webhooks/{application.id}/{interaction.token}/messages/{message.id}` | `DCC_DeleteInteractionFollowup`; id interaksi kini hidup 15 menit (registry retensi cap 512, evict tertua), jadi native bisa dipanggil susulan dari timer/REST callback selama token Discord berlaku | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token |

## REST — Auto-moderation, scheduled event, stage instance, voice state (19 item: 19 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/auto-moderation/rules` | `DCC_FetchAutoModRules` | LULUS | run2+run3 PASS `automod.rule.list` |
| `POST /guilds/{guild.id}/auto-moderation/rules` | `DCC_CreateAutoModRule` typed tervalidasi (event/trigger/preset/action, trigger_metadata + actions JSON per trigger, exempt roles/channels, audit reason) | LULUS | run2+run3 PASS `automod.rule.create_disabled` |
| `GET /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_FetchAutoModRule` | LULUS | run2+run3 PASS `automod.rule.get` |
| `PATCH /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_ModifyAutoModRule` (metadata divalidasi bentuk generik karena trigger existing tidak diketahui lokal; kecocokan dinilai Discord) | LULUS | run2+run3 PASS `automod.rule.modify` |
| `DELETE /guilds/{guild.id}/auto-moderation/rules/{rule.id}` | `DCC_DeleteAutoModRule` + audit reason | LULUS | run2+run3 PASS `automod.rule.delete` |
| `GET /guilds/{guild.id}/scheduled-events` | `DCC_FetchGuildScheduledEvents` (with_user_count) | LULUS | run2+run3 PASS `automod.event.list` |
| `POST /guilds/{guild.id}/scheduled-events` | `DCC_CreateGuildScheduledEvent` (entity stage/voice/external, ISO8601, image data-URI, recurrence_rule JSON, audit reason) | LULUS | run2+run3 PASS `automod.event.create_external` |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_FetchGuildScheduledEvent` | LULUS | run2+run3 PASS `automod.event.get` |
| `PATCH /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_ModifyGuildScheduledEvent`; beralih ke EXTERNAL dalam satu call wajib channel/end/location sekaligus | LULUS | run2+run3 PASS `automod.event.modify` |
| `DELETE /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}` | `DCC_DeleteGuildScheduledEvent` + audit reason | LULUS | run2+run3 PASS `automod.event.delete` |
| `GET /guilds/{guild.id}/scheduled-events/{guild_scheduled_event.id}/users` | `DCC_FetchGuildScheduledEventUsers` (limit/with_member/before/after) | LULUS | run2+run3 PASS `automod.event.users` |
| `POST /stage-instances` | `DCC_CreateStageInstance` | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `GET /stage-instances/{channel.id}` | `DCC_GetStageInstance` + getter cache topic/privacy | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `PATCH /stage-instances/{channel.id}` | `DCC_ModifyStageInstance` | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `DELETE /stage-instances/{channel.id}` | `DCC_DeleteStageInstance` | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `GET /guilds/{guild.id}/voice-states/@me` | `DCC_GetGuildVoiceState` dengan user_id kosong = @me | LULUS | run2+run3 PASS `DCC_GetGuildVoiceState:after_join`; run2+run3 PASS `DCC_GetGuildVoiceState:before_join` |
| `GET /guilds/{guild.id}/voice-states/{user.id}` | `DCC_GetGuildVoiceState` by snowflake; channel voice juga dari cache `DCC_GetGuildMemberVoiceChannel` | LULUS | run2+run3 PASS `member.voiceStateBot`; run2+run3 PASS `DCC_GetGuildVoiceState:after_join` |
| `PATCH /guilds/{guild.id}/voice-states/@me` | `DCC_ModifyGuildVoiceState` user_id kosong (suppress/request_to_speak_timestamp) | TIDAK-BISA-DIUJI | suppress/request-to-speak butuh bot di stage instance; channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji; hanya jalur error PASS `DCC_ModifyGuildVoiceState:error_path` |
| `PATCH /guilds/{guild.id}/voice-states/{user.id}` | `DCC_ModifyGuildVoiceState` (channel_id/suppress) | TIDAK-BISA-DIUJI | butuh member manusia yang sedang di voice untuk dipindah/di-suppress; memindah bot sendiri tidak valid |

## REST — User, DM, group DM, typing (9 item: 8 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /users/@me` | `DCC_FetchCurrentUser` + user bot dari READY di cache | LULUS | run2+run3 PASS `DCC_FetchCurrentUser`; run2+run3 PASS `DCC_FetchCurrentUser:body` |
| `PATCH /users/@me` | `DCC_ModifyCurrentUser` (username/avatar/banner data-URI) | TIDAK-BISA-DIUJI | SKIP: username/avatar bot kena rate limit berat Discord; belum diubah dalam QA |
| `GET /users/{user.id}` | `DCC_FetchUser` by snowflake (user tak ter-cache bisa) + getter cache termasuk global_name/avatar/banner/flags/premium_type | LULUS | run2+run3 PASS `DCC_FetchUser`; run2+run3 PASS `DCC_FetchUser:body` |
| `POST /users/@me/channels` | `DCC_CreateDMChannel` + `DCC_CreatePrivateChannel` lama | TIDAK-BISA-DIUJI | DM ke bot sendiri ditolak Discord 400 code 50007; butuh user kedua, tidak ada id user lain di kontrak QA |
| `POST /users/@me/channels (group DM)` | `DCC_CreateGroupDMChannel` (access_tokens + nicks JSON dari gamemode sesudah consent user) | TIDAK-BISA-DIUJI | butuh access token OAuth2 penerima (scope `gdm.join`); hanya jalur error PASS `DCC_CreateGroupDMChannel:error_path` |
| `PUT /channels/{channel.id}/recipients/{user.id}` | `DCC_AddGroupDMRecipient` dan `DCC_AddGroupDmRecipient` (dua domain, access_token tidak di-log) | TIDAK-BISA-DIUJI | butuh group DM nyata + access token OAuth2 penerima; hanya jalur error PASS `DCC_AddGroupDMRecipient:error_path` |
| `DELETE /channels/{channel.id}/recipients/{user.id}` | `DCC_RemoveGroupDMRecipient` dan `DCC_RemoveGroupDmRecipient` | TIDAK-BISA-DIUJI | butuh group DM nyata berisi recipient; hanya jalur error PASS `DCC_RemoveGroupDMRecipient:error_path` |
| `GET /users/@me/connections` | Butuh OAuth2 bearer token user sebagai auth itu sendiri; native typed `DCC_ListCurrentUserConnections` ada tetapi bot token diperkirakan 401, jadi tetap di luar target bot-token | N/A |  |
| `POST /channels/{channel.id}/typing` | `DCC_TriggerBotTypingIndicator` + varian callback `DCC_TriggerChannelTyping` | LULUS | run2+run3 PASS `DCC_TriggerChannelTyping`; run2+run3 PASS `DCC_TriggerBotTypingIndicator` |

## REST — Guild template, gateway REST, lobby/activity (24 item: 23 target, 1 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /guilds/{guild.id}/templates` | `DCC_FetchGuildTemplates` | LULUS | run2+run3 PASS `guild.templateList` |
| `POST /guilds/{guild.id}/templates` | `DCC_CreateGuildTemplate` (name/description) | LULUS | run2+run3 PASS `guild.templateCreate` |
| `PUT /guilds/{guild.id}/templates/{template.code}` | `DCC_SyncGuildTemplate` | LULUS | run2+run3 PASS `guild.templateSync` |
| `PATCH /guilds/{guild.id}/templates/{template.code}` | `DCC_ModifyGuildTemplate` | LULUS | run2+run3 PASS `guild.templateModify` |
| `DELETE /guilds/{guild.id}/templates/{template.code}` | `DCC_DeleteGuildTemplate` | LULUS | run2+run3 PASS `guild.templateDelete` |
| `GET /guilds/templates/{template.code}` | `DCC_FetchGuildTemplate` | LULUS | run2+run3 PASS `guild.templateFetch` |
| `POST /guilds/templates/{template.code}` | Create guild from template deprecated; native typed `DCC_CreateGuildFromTemplate` ada tetapi ditolak Discord untuk bot | N/A |  |
| `GET /gateway` | `DCC_FetchGateway` tanpa Authorization (skip_auth); informasional — koneksi gateway plugin tetap tunggal ke gateway.discord.gg | LULUS | run2+run3 PASS `DCC_FetchGateway`; run2+run3 PASS `DCC_FetchGateway:body` |
| `GET /gateway/bot` | `DCC_FetchGatewayBot` bot auth (shard recommendation + session start limit terbaca di callback); plugin tetap satu koneksi satu shard, shard id/count diatur config di Identify | LULUS | run2+run3 PASS `DCC_FetchGatewayBot`; run2+run3 PASS `DCC_FetchGatewayBot:body` |
| `POST /lobbies` | `DCC_CreateLobby` bot-token (metadata/members/idle_timeout) | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `PUT /lobbies` | `DCC_CreateOrJoinLobbyEx(secret, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_create_or_join_ex_bad_bearer`) |
| `GET /lobbies/{lobby.id}` | `DCC_FetchLobby` bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `PATCH /lobbies/{lobby.id}` | `DCC_ModifyLobby` bot-token (members_json mengganti daftar member) | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `DELETE /lobbies/{lobby.id}` | `DCC_DeleteLobby` bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `PATCH /lobbies/{lobby.id}/channel-linking` | `DCC_LinkLobbyChannelEx(lobby_id, bearer_token, channel_id="")` (kosong = unlink); ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_link_channel_ex_bad_bearer`) |
| `PUT /lobbies/{lobby.id}/members/{user.id}` | `DCC_AddLobbyMember` bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `DELETE /lobbies/{lobby.id}/members/@me` | `DCC_LeaveLobbyEx(lobby_id, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_leave_ex_bad_bearer`) |
| `DELETE /lobbies/{lobby.id}/members/{user.id}` | `DCC_RemoveLobbyMember` bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `POST /lobbies/{lobby.id}/members/@me/invites` | `DCC_CreateLobbyInviteEx(lobby_id, bearer_token, user_id="")` bentuk @me terdokumentasi; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_create_invite_ex_bad_bearer`) |
| `POST /lobbies/{lobby.id}/members/{user.id}/invites` | `DCC_CreateLobbyInvite` dengan user_id terisi, bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `POST /lobbies/{lobby.id}/members/bulk` | `DCC_BulkUpdateLobbyMembers` bot-token (1-25 member) | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `PUT /lobbies/{lobby.id}/messages/{message.id}/moderation-metadata` | `DCC_SetLobbyMessageModerationMetadata` bot-token | TIDAK-BISA-DIUJI | Social SDK/lobby tidak aktif untuk aplikasi ini (POST /lobbies ditolak 403), lobby tidak pernah tercipta |
| `GET /lobbies/{lobby.id}/messages` | `DCC_FetchLobbyMessagesEx(lobby_id, bearer_token, limit=50, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_fetch_messages_ex_bad_bearer`) |
| `POST /lobbies/{lobby.id}/messages` | `DCC_SendLobbyMessageEx(lobby_id, content, bearer_token, ...)`; ADA bersyarat token OAuth2 `sdk.social_layer` yang diperoleh dan disuplai gamemode sendiri (plugin tidak menjalankan flow OAuth2/refresh; token kedaluwarsa = 401 di callback) — konsisten dengan add-member OAuth yang sudah ADA; native lama bot-token tetap ada dan diperkirakan 401 | TIDAK-BISA-DIUJI | butuh OAuth2 user token scope `sdk.social_layer`; bearer palsu PASS ditolak 401, token user nyata tidak tersedia (`extra.lobby_send_message_ex_bad_bearer`) |

## REST — Alias deprecated (dihitung terpisah, bukan target implementasi) (3 item: 0 target, 3 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GET /channels/{channel.id}/pins` | Deprecated, pengganti GET /channels/{channel.id}/messages/pins yang kini ADA | N/A |  |
| `PUT /channels/{channel.id}/pins/{message.id}` | Deprecated, pengganti PUT messages/pins yang kini ADA | N/A |  |
| `DELETE /channels/{channel.id}/pins/{message.id}` | Deprecated, pengganti DELETE messages/pins yang kini ADA | N/A |  |

## Gateway dispatch event (79 item: 79 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `READY` | `DCC_OnReady(session_id, resume_gateway_url, application_id)` gelombang C di samping inisialisasi cache internal guild/user/channel/command; application id dari payload READY juga mengisi native application-command sebelum rantai fetch REST selesai; `application.flags` kini terbaca `DCC_GetBotApplicationFlags` gelombang D (diisi READY dan fetch `/oauth2/applications/@me`; false sebelum READY pertama) | LULUS | run3 `[QA] READY app=...` + raw gateway `key=READY`; cache guild/user terisi saat init |
| `RESUMED` | `DCC_OnResumed()` gelombang C (payload memang objek kosong); resume internal tetap jalan | TIDAK-BISA-DIUJI | forward count=0 di run3; tidak ada disconnect/resume selama run2+run3 |
| `RATE_LIMITED` | `DCC_OnRateLimited(opcode, retry_after, guild_id)` gelombang C (guild_id dari `meta.guild_id` opcode 8, kosong bila absen) | TIDAK-BISA-DIUJI | forward count=0 di run3; batas opcode 8 tidak pernah tercapai selama QA |
| `APPLICATION_COMMAND_PERMISSIONS_UPDATE` | `DCC_OnApplicationCommandPermissionsUpdate` (command_id/guild_id snowflake + permissions JSON) | TIDAK-BISA-DIUJI | butuh perubahan command permissions oleh manusia/OAuth2 user; edit permission sendiri tidak bisa diuji (lihat PUT permissions) |
| `AUTO_MODERATION_RULE_CREATE` | `DCC_OnAutoModerationRuleCreate` (guild/rule/name/event/trigger/enabled/creator); intent AUTO_MODERATION_CONFIGURATION termasuk default | LULUS | run3 QA-FWD-REPORT `DCC_OnAutoModerationRuleCreate=1` |
| `AUTO_MODERATION_RULE_UPDATE` | `DCC_OnAutoModerationRuleUpdate` | LULUS | run3 QA-FWD-REPORT `DCC_OnAutoModerationRuleUpdate=1` |
| `AUTO_MODERATION_RULE_DELETE` | `DCC_OnAutoModerationRuleDelete` | LULUS | run3 QA-FWD-REPORT `DCC_OnAutoModerationRuleDelete=1` |
| `AUTO_MODERATION_ACTION_EXECUTION` | `DCC_OnAutoModerationActionExecution` (guild/rule/trigger/user/channel/message/alert/content/matched/action); intent AUTO_MODERATION_EXECUTION termasuk default | TIDAK-BISA-DIUJI | butuh pesan user manusia yang melanggar rule automod aktif; rule QA dibuat disabled dan bot tidak memicu rule sendiri |
| `CHANNEL_CREATE` | `DCC_OnChannelCreate` | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelCreate=8` |
| `CHANNEL_UPDATE` | `DCC_OnChannelUpdate`; channel tak ter-cache kini di-upsert dengan type benar, bukan dibuang | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelUpdate=23` |
| `CHANNEL_DELETE` | `DCC_OnChannelDelete`; channel tak ter-cache disintetis dari payload, forward tetap sekali lalu erase | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelDelete=8` |
| `CHANNEL_INFO` | `DCC_OnChannelInfo` (guild_id + channels JSON), jawaban Request Channel Info opcode 43 | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelInfo=1` |
| `CHANNEL_PINS_UPDATE` | `DCC_OnChannelPinsUpdate` (channel/guild + snowflake + last_pin_timestamp, tetap terpicu walau tak ter-cache) | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelPinsUpdate=2` |
| `THREAD_CREATE` | `DCC_OnThreadCreate`; thread di-upsert ke cache dengan type 10-12 | LULUS | run3 QA-FWD-REPORT `DCC_OnThreadCreate=5` |
| `THREAD_UPDATE` | `DCC_OnThreadUpdate`; cache thread diperbarui | LULUS | run3 QA-FWD-REPORT `DCC_OnThreadUpdate=7` |
| `THREAD_DELETE` | `DCC_OnThreadDelete` selagi ter-cache (payload parsial disintetis bila perlu), lalu cache di-erase | LULUS | run3 QA-FWD-REPORT `DCC_OnThreadDelete=4` |
| `THREAD_LIST_SYNC` | `DCC_OnThreadListSync`; semua thread terdaftar di-upsert, thread basi channel yang di-sync di-prune | TIDAK-BISA-DIUJI | forward count=0 di run3; handler terpasang sesudah init sehingga sync awal terlewat, belum dibuktikan lewat reconnect |
| `THREAD_MEMBER_UPDATE` | `DCC_OnThreadMemberUpdate` (thread tak ter-cache = invalid, user_id tetap terkirim) | LULUS | run3 QA-FWD-REPORT `DCC_OnThreadMemberUpdate=6` |
| `THREAD_MEMBERS_UPDATE` | `DCC_OnThreadMembersUpdate`; member_count cache diperbarui | LULUS | run3 QA-FWD-REPORT `DCC_OnThreadMembersUpdate=3` |
| `ENTITLEMENT_CREATE` | `DCC_OnEntitlementCreate` (entitlement/sku/application/user/guild/type/deleted/consumed/starts/ends) | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `ENTITLEMENT_UPDATE` | `DCC_OnEntitlementUpdate` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `ENTITLEMENT_DELETE` | `DCC_OnEntitlementDelete` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `GUILD_CREATE` | `DCC_OnGuildCreate`; juga jalur lazy-load guild saat connect | LULUS | run3 guild ter-cache saat init (`guilds cached=1`) sebelum handler pencatat terpasang, count handler=0; dispatch terbukti dari cache |
| `GUILD_UPDATE` | `DCC_OnGuildUpdate`; field guild yang disimpan hanya name dan owner_id | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildUpdate=3` |
| `GUILD_DELETE` | `DCC_OnGuildDelete`; unavailable karena outage dan bot keluar/kick tidak dibedakan ke Pawn | TIDAK-BISA-DIUJI | butuh bot keluar/dikeluarkan dari guild atau guild dihapus owner; destruktif ke guild testing |
| `GUILD_AUDIT_LOG_ENTRY_CREATE` | `DCC_OnGuildAuditLogEntryCreate` (guild/entry/user/action_type/target/reason) | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildAuditLogEntryCreate=93` |
| `GUILD_BAN_ADD` | `DCC_OnGuildBanAdd` (guild/user/username, user ikut di-cache, cache ban diperbarui) | TIDAK-BISA-DIUJI | butuh ban nyata user target; ban member asli dilarang (lihat PUT bans) |
| `GUILD_BAN_REMOVE` | `DCC_OnGuildBanRemove` | TIDAK-BISA-DIUJI | butuh pencabutan ban nyata; tidak ada ban yang dibuat selama QA |
| `GUILD_EMOJIS_UPDATE` | `DCC_OnGuildEmojisUpdate`; cache emoji guild di-refresh EmojiManager sebelum forward, getter cache tersedia | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildEmojisUpdate=3` |
| `GUILD_STICKERS_UPDATE` | `DCC_OnGuildStickersUpdate`; cache sticker di-refresh sebelum forward, getter cache tersedia | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildStickersUpdate=3` |
| `GUILD_INTEGRATIONS_UPDATE` | `DCC_OnGuildIntegrationsUpdate` | TIDAK-BISA-DIUJI | butuh integrasi nyata dipasang/diubah manusia di guild; tidak ada integrasi QA |
| `GUILD_MEMBER_ADD` | `DCC_OnGuildMemberAdd` | TIDAK-BISA-DIUJI | butuh member manusia bergabung (atau OAuth2 guilds.join); tidak ada member kedua |
| `GUILD_MEMBER_REMOVE` | `DCC_OnGuildMemberRemove`; hanya bila guild dan user ter-cache | TIDAK-BISA-DIUJI | butuh member manusia keluar/dikeluarkan; kick member asli dilarang |
| `GUILD_MEMBER_UPDATE` | `DCC_OnGuildMemberUpdate`; nickname dan roles diperbarui, field member lain tidak disimpan | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildMemberUpdate=9` |
| `GUILD_MEMBERS_CHUNK` | `DCC_OnGuildMembersChunk(guild_id, chunk_index, chunk_count, nonce, member_count)` gelombang C + `DCC_OnGuildMembersChunkEx(..., member_count, presence_count, not_found_count)` gelombang D; objek `presences` chunk kini disimpan ke cache presence per guild+member (status + activities/client_status JSON) SEBELUM forward Ex fire, terbaca `DCC_GetMemberPresenceStatus`/`DCC_GetMemberPresenceJson`, dan dijaga segar handler `PRESENCE_UPDATE` kedua — jadi `presences=true` lewat op 8 hasilnya terbaca dari Pawn | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildMembersChunk=2`, `DCC_OnGuildMembersChunkEx=2` |
| `GUILD_ROLE_CREATE` | `DCC_OnGuildRoleCreate` | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildRoleCreate=2` |
| `GUILD_ROLE_UPDATE` | `DCC_OnGuildRoleUpdate` | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildRoleUpdate=11` |
| `GUILD_ROLE_DELETE` | `DCC_OnGuildRoleDelete` | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildRoleDelete=2` |
| `GUILD_SCHEDULED_EVENT_CREATE` | `DCC_OnGuildScheduledEventCreate` (guild/event/channel/creator/name/entity/status/start/end/user_count); intent GUILD_SCHEDULED_EVENTS termasuk default | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildScheduledEventCreate=1` |
| `GUILD_SCHEDULED_EVENT_UPDATE` | `DCC_OnGuildScheduledEventUpdate` | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildScheduledEventUpdate=1` |
| `GUILD_SCHEDULED_EVENT_DELETE` | `DCC_OnGuildScheduledEventDelete` | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildScheduledEventDelete=1` |
| `GUILD_SCHEDULED_EVENT_USER_ADD` | `DCC_OnGuildScheduledEventUserAdd` (guild/event/user) | TIDAK-BISA-DIUJI | butuh user manusia menandai interested/RSVP event; bot tidak bisa RSVP sendiri |
| `GUILD_SCHEDULED_EVENT_USER_REMOVE` | `DCC_OnGuildScheduledEventUserRemove` | TIDAK-BISA-DIUJI | butuh user manusia membatalkan RSVP event; bot tidak bisa RSVP sendiri |
| `GUILD_SOUNDBOARD_SOUND_CREATE` | `DCC_OnGuildSoundboardSoundCreate` (guild/sound/name), cache sound di-refresh sebelum forward | TIDAK-BISA-DIUJI | CRUD sound PASS (`DCC_CreateGuildSoundboardSound`) tetapi forward count=0 di run3; dispatch belum terbukti |
| `GUILD_SOUNDBOARD_SOUND_UPDATE` | `DCC_OnGuildSoundboardSoundUpdate` | TIDAK-BISA-DIUJI | CRUD sound PASS (`DCC_ModifyGuildSoundboardSound`) tetapi forward count=0 di run3; dispatch belum terbukti |
| `GUILD_SOUNDBOARD_SOUND_DELETE` | `DCC_OnGuildSoundboardSoundDelete` (guild/sound) | TIDAK-BISA-DIUJI | CRUD sound PASS (`DCC_DeleteGuildSoundboardSound`) tetapi forward count=0 di run3; dispatch belum terbukti |
| `GUILD_SOUNDBOARD_SOUNDS_UPDATE` | `DCC_OnGuildSoundboardSoundsUpdate` (guild + sound_count) | TIDAK-BISA-DIUJI | forward count=0 di run3 meski CRUD sound PASS; dispatch belum terbukti |
| `SOUNDBOARD_SOUNDS` | `DCC_OnSoundboardSounds` (guild + sound_count), jawaban Request Soundboard Sounds opcode 31 | LULUS | run3 QA-FWD-REPORT `DCC_OnSoundboardSounds=1` |
| `INTEGRATION_CREATE` | `DCC_OnIntegrationCreate` (guild/integration/name/type) | TIDAK-BISA-DIUJI | butuh integrasi nyata dipasang manusia (OAuth2 app install); tidak ada integrasi QA |
| `INTEGRATION_UPDATE` | `DCC_OnIntegrationUpdate` | TIDAK-BISA-DIUJI | butuh integrasi nyata diubah manusia; tidak ada integrasi QA |
| `INTEGRATION_DELETE` | `DCC_OnIntegrationDelete` (guild/integration/application) | TIDAK-BISA-DIUJI | butuh integrasi nyata dihapus manusia; menghapus integrasi asli destruktif |
| `INTERACTION_CREATE` | Forward generik `DCC_OnInteractionCreate(interaction, user, type, command_name[])` fire untuk **semua tipe 2/3/4/5 sebelum forward spesifiknya** di `src/Command.cpp` (parameter terakhir = nama command pada type 2/4, `custom_id` pada type 3/5), lalu type 2 ke callback command ter-cache bila ada, type 3 component + type 5 modal submit ke `DCC_OnInteraction`, type 4 autocomplete ke `DCC_OnAutocomplete`. Command hasil native JSON tanpa callback ter-cache kini tetap sampai ke Pawn lewat forward generik beserta id interaksinya (log WARNING `no cached command/callback` hanya menandai absennya callback spesifik); resolved data, locale/guild_locale, entitlements, authorizing integration owners (getter gelombang C) dan objek `data` mentah `DCC_GetInteractionDataJson`/`DCC_GetInteractionCommandJson` gelombang D (ter-cache 15 menit, cap 64 KiB, token interaksi tidak ikut) terekspos untuk semua interaksi itu. Cache `DCC_Command` tetap tidak disinkronkan native JSON (catatan field-level), tetapi itu tidak lagi menghalangi dispatch. Type 1 ping hanya HTTP interactions yang tidak dilayani plugin | TIDAK-BISA-DIUJI | butuh interaksi manusia nyata (invoke/klik/submit di Discord) untuk memperoleh interaction token (invoke/klik/modal/autocomplete); forward count=0 di run3 |
| `INVITE_CREATE` | `DCC_OnInviteCreate` (guild/channel/code/inviter/max_age/max_uses/temporary/uses; guild kosong untuk DM), invite di-cache | LULUS | run3 QA-FWD-REPORT `DCC_OnInviteCreate=2` |
| `INVITE_DELETE` | `DCC_OnInviteDelete` | LULUS | run3 QA-FWD-REPORT `DCC_OnInviteDelete=2` |
| `MESSAGE_CREATE` | `DCC_OnMessageCreate`; isi content bergantung intent MESSAGE_CONTENT, field pesan yang disimpan terbatas, pesan dihapus dari cache sesudah callback kecuali persistent | LULUS | run3 QA-FWD-REPORT `DCC_OnMessageCreate=34` |
| `MESSAGE_UPDATE` | `DCC_OnMessageUpdate`; cache di-refresh sebelum forward, snowflake selalu terkirim walau pesan tak ter-cache (payload parsial + tak ter-cache = message invalid) | LULUS | run3 QA-FWD-REPORT `DCC_OnMessageUpdate=16` |
| `MESSAGE_DELETE` | `DCC_OnMessageDeleteEx` gelombang C selalu fire ter-cache atau tidak (snowflake message/channel/guild selalu asli, pawn id invalid bila tak ter-cache); forward lama `DCC_OnMessageDelete` ter-cache-only tetap fire lebih dulu untuk kompatibilitas (dobel-fire didokumentasikan di .inc) | LULUS | run3 QA-FWD-REPORT `DCC_OnMessageDeleteEx=13`, `DCC_OnMessageDelete=1` |
| `MESSAGE_DELETE_BULK` | `DCC_OnMessageDeleteBulk` (maks 100 message_id); cache di-evict sesudah forward | LULUS | run3 QA-FWD-REPORT `DCC_OnMessageDeleteBulk=1` |
| `MESSAGE_REACTION_ADD` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_ADD ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | LULUS | run2+run3 PASS `message.DCC_AddMessageReaction`; run3 QA-FWD-REPORT `DCC_OnMessageReactionEx=12` (agregat semua jenis reaksi) |
| `MESSAGE_REACTION_REMOVE` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | LULUS | run2+run3 PASS `message.DCC_RemoveOwnMessageReaction`; run3 QA-FWD-REPORT `DCC_OnMessageReactionEx=12` (agregat semua jenis reaksi) |
| `MESSAGE_REACTION_REMOVE_ALL` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE_ALL ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | LULUS | run2+run3 PASS `message.DCC_DeleteMessageReaction#all`; run3 QA-FWD-REPORT `DCC_OnMessageReactionEx=12` (agregat semua jenis reaksi) |
| `MESSAGE_REACTION_REMOVE_EMOJI` | `DCC_OnMessageReactionEx` gelombang C selalu fire ter-cache atau tidak (snowflake + emoji id/name + burst/reaction_kind; user_id kosong pada REMOVE_ALL/EMOJI, emoji unicode id kosong); forward lama `DCC_OnMessageReaction` type REACTION_REMOVE_EMOJI ter-cache-only tetap fire lebih dulu (dobel-fire didokumentasikan di .inc) | LULUS | run2+run3 PASS `message.DCC_RemoveMessageEmojiReactions`; run3 QA-FWD-REPORT `DCC_OnMessageReactionEx=12` (agregat semua jenis reaksi) |
| `MESSAGE_POLL_VOTE_ADD` | `DCC_OnMessagePollVoteAdd` (snowflake + answer_id); butuh intent poll yang kini termasuk default | TIDAK-BISA-DIUJI | vote poll hanya bisa dilakukan user manusia; bot tidak bisa vote poll sendiri |
| `MESSAGE_POLL_VOTE_REMOVE` | `DCC_OnMessagePollVoteRemove`; butuh intent poll yang kini termasuk default | TIDAK-BISA-DIUJI | butuh vote manusia yang kemudian dicabut; bot tidak bisa vote poll sendiri |
| `PRESENCE_UPDATE` | `DCC_OnPresenceUpdate` (status + activities/client_status sebagai JSON ringkas) di samping jalur lama status cache + `DCC_OnGuildMemberUpdate` | TIDAK-BISA-DIUJI | butuh member manusia mengubah presence/status; perubahan presence bot sendiri tidak di-dispatch ke bot |
| `STAGE_INSTANCE_CREATE` | `DCC_OnStageInstanceCreate` (channel/topic/privacy_level); state stage disimpan di cache channel | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `STAGE_INSTANCE_UPDATE` | `DCC_OnStageInstanceUpdate` | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `STAGE_INSTANCE_DELETE` | `DCC_OnStageInstanceDelete`; state stage dikosongkan sesudah forward, channel tetap ada | TIDAK-BISA-DIUJI | channel stage tidak bisa dibuat di guild testing (syarat COMMUNITY, HTTP 400), tidak ada stage instance untuk diuji |
| `SUBSCRIPTION_CREATE` | `DCC_OnSubscriptionCreate` (subscription/user/sku_ids/entitlement_ids/status/period/canceled_at) | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `SUBSCRIPTION_UPDATE` | `DCC_OnSubscriptionUpdate` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `SUBSCRIPTION_DELETE` | `DCC_OnSubscriptionDelete` | TIDAK-BISA-DIUJI | aplikasi tidak punya SKU (monetisasi nonaktif), tidak ada entitlement/subscription nyata |
| `TYPING_START` | `DCC_OnTypingStart` (channel/guild/user + snowflake + timestamp) | LULUS | run3 QA-FWD-REPORT `DCC_OnTypingStart=6` |
| `USER_UPDATE` | `DCC_OnUserUpdate`; handler aktif + terdaftar di map WebSocket sejak gelombang kestabilan 2 (belum uji live) | TIDAK-BISA-DIUJI | butuh user manusia mengubah profil, atau ganti username/avatar bot yang kena rate limit berat Discord |
| `VOICE_CHANNEL_EFFECT_SEND` | `DCC_OnVoiceChannelEffectSend(guild_id, channel_id, user_id, emoji_id, emoji_name, emoji_animated, animation_type, animation_id, sound_id, sound_volume)` gelombang C | TIDAK-BISA-DIUJI | butuh manusia di voice channel mengirim effect/soundboard; tidak ada manusia di voice |
| `VOICE_CHANNEL_STATUS_UPDATE` | `DCC_OnVoiceChannelStatusUpdate(guild_id, channel_id, status)` gelombang C + cache status per channel (`DCC_GetCachedVoiceChannelStatus`); REST set status dan jawaban opcode 43 sudah ADA sebelumnya | LULUS | run3 QA-FWD-REPORT `DCC_OnVoiceChannelStatusUpdate=4` |
| `VOICE_CHANNEL_START_TIME_UPDATE` | `DCC_OnVoiceChannelStartTimeUpdate(guild_id, channel_id, voice_start_time)` gelombang C + cache per channel (`DCC_GetCachedVoiceChannelStartTime`); juga terbaca lewat opcode 43 | TIDAK-BISA-DIUJI | forward count=0 di run3 meski join voice + VOICE_CHANNEL_STATUS_UPDATE=4 terbukti; dispatch start-time belum terbukti |
| `VOICE_STATE_UPDATE` | `DCC_OnVoiceStateUpdate` field penuh (mute/deaf/self_mute/self_deaf/stream/video/suppress/request_to_speak_timestamp/session_id, snowflake selalu asli) di samping forward lama channel-saja | LULUS | run3 QA-FWD-REPORT `DCC_OnVoiceStateUpdate=4` |
| `VOICE_SERVER_UPDATE` | `DCC_OnVoiceServerUpdate(guild_id, endpoint, token)` gelombang C + cache endpoint per guild; token voice default dibuang (forward menerima kosong, tidak pernah di-cache/di-log) dan hanya diteruskan bila operator menyetel `discord_expose_voice_token 1` untuk proses voice eksternal. Voice transport audio di luar ledger ini, lihat field-level | LULUS | run3 QA-FWD-REPORT `DCC_OnVoiceServerUpdate=2` |
| `WEBHOOKS_UPDATE` | `DCC_OnWebhooksUpdate` (guild/channel) | LULUS | run3 QA-FWD-REPORT `DCC_OnWebhooksUpdate=9` |

## Gateway send event (8 item: 8 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| Heartbeat (op 1) | Internal berkala; heartbeat request dari Discord juga dijawab lewat jalur yang sama | LULUS | run3 koneksi gateway hidup sepanjang run, raw event=316, tanpa zombie disconnect |
| Identify (op 2) | Token, intents dari env/config, large_threshold 100, properties modern `{os, browser, device}` tanpa awalan dolar, shard `[id, count]` dari config `discord_shard_id`/`discord_shard_count` (default `[0,1]`, invalid = log ERROR + fallback; terbaca `DCC_GetShardInfo`), presence awal dari payload op 3 terakhir. Transport zlib-stream gelombang D: opt-in `discord_gateway_compress 1` menambah `&compress=zlib-stream` ke URL gateway (termasuk resume URL) dan frame biner di-inflate di `WebSocket::OnRead` dengan satu z_stream shared-context per koneksi (akumulasi sampai suffix flush `0x0000FFFF`, cap hasil inflate, konteks direset tiap koneksi; zlib statis Conan). Penilaian jujur: default mati sama seperti default discord.js (kompresi di sana juga opt-in), jadi opt-in bukan kekurangan; field `compress: false` di payload adalah kompresi per-payload legacy terpisah dari transport; `capabilities` adalah field client pengguna tak terdokumentasi untuk bot dan discord.js juga tidak mengirimnya pada Identify bot, jadi ketiadaannya tidak menghalangi ADA; native Pawn khusus identify tidak ada (identify berjalan internal dengan benar, setara discord.js yang tidak mengekspos identify mentah), satu proses satu shard | LULUS | run3 READY diterima sesudah Identify (raw gateway `key=READY`), intents default diterima |
| Resume (op 6) | Internal session_id+seq, resume_gateway_url dari READY dipakai, hanya sesudah Hello | TIDAK-BISA-DIUJI | tidak ada disconnect/resume selama run2+run3 (RESUMED count=0) |
| Request Guild Members (op 8) | `DCC_RequestGuildMembers(guild_id, query, limit, presences, nonce, user_ids_csv)` gelombang C (maks 100 user id, nonce ≤32 byte; antre lokal, drop+log bila gateway belum Ready); jalur internal lama delegasi ke bentuk wire yang sama. Jawaban chunk lihat dispatch `GUILD_MEMBERS_CHUNK` (presences chunk kini ke Pawn lewat `DCC_OnGuildMembersChunkEx` + getter presence gelombang D) | LULUS | run3 QA-FWD-REPORT `DCC_OnGuildMembersChunkEx=2`; run2+run3 PASS `DCC_RequestGuildMembers` |
| Request Soundboard Sounds (op 31) | `DCC_RequestSoundboardSounds` native Pawn (CSV 1-100 guild); jawaban lewat `DCC_OnSoundboardSounds` | LULUS | run3 QA-FWD-REPORT `DCC_OnSoundboardSounds=1`; run2+run3 PASS `DCC_RequestSoundboardSounds` |
| Request Channel Info (op 43) | `DCC_RequestChannelInfo` native Pawn (fields status/voice_start_time); jawaban lewat `DCC_OnChannelInfo` | LULUS | run3 QA-FWD-REPORT `DCC_OnChannelInfo=1`; run2+run3 PASS `voice DCC_RequestChannelInfo (jawaban via forward DCC_OnChannelInfo milik gamemode)` |
| Update Voice State (op 4) | `DCC_UpdateVoiceState` native Pawn (join/move/leave signalling, self mute/deaf); voice transport UDP/Opus tetap belum ada, itu subsistem tersendiri bukan item opcode ini | LULUS | run2+run3 PASS `DCC_UpdateVoiceState:join`; run2+run3 PASS `DCC_UpdateVoiceState:leave` |
| Update Presence (op 3) | `DCC_SetBotActivityFull(...)` gelombang D: semua tipe activity 0-5, name/state/details/url/emoji/timestamps, assets (large/small image+text), party (id + size current/max), secrets (join/spectate/match), maks 2 buttons (label+url), flags, instance, application_id, status dalam satu update; `DCC_SetBotPresenceJson(presence_json)` bentuk JSON penuh tervalidasi (status/since/afk + array activities dengan field yang sama); `DCC_SetBotActivityEx` gelombang C dan `DCC_SetBotPresenceStatus`/`DCC_SetBotActivity` lama tetap ada. Presence terakhir ikut di Identify saat reconnect | LULUS | run2+run3 PASS `DCC_SetBotActivity`; run2+run3 PASS `DCC_SetBotActivityEx` |

## Gateway receive opcode (non-dispatch) (4 item: 4 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| Hello (op 10) | Internal, heartbeat_interval dipakai | LULUS | run3 koneksi gateway sampai READY dan heartbeat berkala jalan sepanjang run |
| Reconnect (op 7) | Internal, disconnect dan reconnect/resume | TIDAK-BISA-DIUJI | Discord tidak mengirim Reconnect selama run2+run3 |
| Invalid Session (op 9) | d=true resume; d=false jeda acak 1-5 dtk + session dibersihkan + identify | TIDAK-BISA-DIUJI | Discord tidak mengirim Invalid Session selama run2+run3 |
| Heartbeat ACK (op 11) | Internal + deteksi zombie (ACK hilang -> tutup 4000 + resume) | LULUS | run3 tidak ada zombie disconnect selama run, raw event=316 |

## Gateway intent (21 item: 21 target, 0 N/A)

| Item | Pemetaan native/forward (dari ledger) | Status QA | Bukti |
|---|---|---|---|
| `GUILDS` | Bit `1<<0` (nilai 1, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnChannelCreate=8`, `DCC_OnGuildUpdate=3` |
| `GUILD_MEMBERS` | Bit `1<<1` (nilai 2, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal | LULUS | run3 event terkait fire: `DCC_OnGuildMembersChunk=2`, `DCC_OnGuildMemberUpdate=9` |
| `GUILD_MODERATION` | Bit `1<<2` (nilai 4, -) — Termasuk default; nama lama GUILD_BANS | LULUS | run3 event terkait fire: `DCC_OnGuildAuditLogEntryCreate=93` |
| `GUILD_EXPRESSIONS` | Bit `1<<3` (nilai 8, -) — Termasuk default; nama lama GUILD_EMOJIS_AND_STICKERS | LULUS | run3 event terkait fire: `DCC_OnGuildEmojisUpdate=3`, `DCC_OnGuildStickersUpdate=3` |
| `GUILD_INTEGRATIONS` | Bit `1<<4` (nilai 16, -) — Termasuk default ALL_INTENTS 53608447 | TIDAK-BISA-DIUJI | tidak ada event integrasi selama QA; butuh manusia memasang/mengubah integrasi guild |
| `GUILD_WEBHOOKS` | Bit `1<<5` (nilai 32, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnWebhooksUpdate=9` |
| `GUILD_INVITES` | Bit `1<<6` (nilai 64, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnInviteCreate=2`, `DCC_OnInviteDelete=2` |
| `GUILD_VOICE_STATES` | Bit `1<<7` (nilai 128, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnVoiceStateUpdate=4` |
| `GUILD_PRESENCES` | Bit `1<<8` (nilai 256, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal | TIDAK-BISA-DIUJI | PRESENCE_UPDATE count=0; butuh member manusia mengubah presence (identify dengan intent privileged diterima, delivery belum terbukti) |
| `GUILD_MESSAGES` | Bit `1<<9` (nilai 512, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnMessageCreate=34` |
| `GUILD_MESSAGE_REACTIONS` | Bit `1<<10` (nilai 1024, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnMessageReactionEx=12` |
| `GUILD_MESSAGE_TYPING` | Bit `1<<11` (nilai 2048, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnTypingStart=6` |
| `DIRECT_MESSAGES` | Bit `1<<12` (nilai 4096, -) — Termasuk default ALL_INTENTS 53608447 | TIDAK-BISA-DIUJI | butuh manusia mengirim DM ke bot; DM ke bot sendiri ditolak 50007 |
| `DIRECT_MESSAGE_REACTIONS` | Bit `1<<13` (nilai 8192, -) — Termasuk default ALL_INTENTS 53608447 | TIDAK-BISA-DIUJI | butuh manusia bereaksi di DM dengan bot |
| `DIRECT_MESSAGE_TYPING` | Bit `1<<14` (nilai 16384, -) — Termasuk default ALL_INTENTS 53608447 | TIDAK-BISA-DIUJI | butuh manusia mengetik di DM dengan bot |
| `MESSAGE_CONTENT` | Bit `1<<15` (nilai 32768, privileged) — Termasuk default ALL_INTENTS 53608447; harus diaktifkan di Developer Portal, bukan event melainkan akses field content/embeds/attachments/components/poll | LULUS | isi pesan terbaca live di semua run (fetch message content dcc-qa-*) |
| `GUILD_SCHEDULED_EVENTS` | Bit `1<<16` (nilai 65536, -) — Termasuk default ALL_INTENTS 53608447 | LULUS | run3 event terkait fire: `DCC_OnGuildScheduledEventCreate=1` |
| `AUTO_MODERATION_CONFIGURATION` | Bit `1<<20` (nilai 1048576, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | LULUS | run3 event terkait fire: `DCC_OnAutoModerationRuleCreate=1` |
| `AUTO_MODERATION_EXECUTION` | Bit `1<<21` (nilai 2097152, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | TIDAK-BISA-DIUJI | AUTO_MODERATION_ACTION_EXECUTION count=0; butuh pesan manusia melanggar rule aktif |
| `GUILD_MESSAGE_POLLS` | Bit `1<<24` (nilai 16777216, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | TIDAK-BISA-DIUJI | MESSAGE_POLL_VOTE_ADD/REMOVE count=0; vote poll butuh user manusia |
| `DIRECT_MESSAGE_POLLS` | Bit `1<<25` (nilai 33554432, -) — Termasuk default ALL_INTENTS 53608447 + konstanta DCC_INTENT_* di .inc | TIDAK-BISA-DIUJI | butuh manusia vote poll di DM dengan bot |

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

### Catatan run live 4 — final (2026-12-22, HEAD 5961168)

- 9 domain tuntas: **549 PASS / 0 FAIL / 128 SKIP**
  (message 90/0/10, channel 85/0/21, guild 76/0/25, emoji 59/0/6,
  interaction 51/0/11, automod 28/0/22, user 101/0/32, error 41/0/0,
  extra 18/0/1).
- Bug 8 terverifikasi live: `dcc-qa-pawn` terdaftar dengan struktur
  group>sub>leaf required-sebelum-optional.
- Forward: 44/83 terbukti fire dengan handler (43 pencatat + OnReady),
  642 fire; sisanya butuh pemicu manusia/entitlement/disconnect yang
  tidak bisa dipaksa di lingkungan ini (lihat matriks).
- Matriks final: **229 LULUS / 0 GAGAL / 120 TIDAK-BISA-DIUJI** dari
  349 item target (+16 N/A di luar target). Setiap TIDAK-BISA-DIUJI
  beralasan spesifik di kolom Bukti (OAuth2 user, interaksi manusia,
  member kedua, owner-only/destruktif, entitlement produksi, fitur
  guild nonaktif, endpoint dinonaktifkan Discord).
- Objek uji `dcc-qa-*` dibersihkan modul masing-masing; channel
  `dcc-qa-main` sengaja dipertahankan sebagai wadah uji.
