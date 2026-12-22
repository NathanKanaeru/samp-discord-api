# Troubleshooting

When something does not behave as expected, the connector exposes its internal state via two log destinations:

1. **`dc-connector.log`** — written in the SA-MP working directory by the plugin.
2. **`server_log.txt`** — captures everything `Logger::LogToAll` writes, plus the rest of the SA-MP server logging.

`WARNING` and `ERROR` lines are always written, even at the default log level. Bring up the log first when diagnosing — most issues spell themselves out there.

* [The plugin fails to load](#the-plugin-fails-to-load)
* ["Function not registered" for domain natives](#function-not-registered-for-domain-natives)
* [The plugin loads but never connects](#the-plugin-loads-but-never-connects)
* [Rate limits (429)](#rate-limits-429)
* [Buttons or select menus don't show up](#buttons-or-select-menus-dont-show-up)
* [Slash commands don't appear](#slash-commands-dont-appear)
* [Modal submission values are empty](#modal-submission-values-are-empty)
* ["could not prepare callback"](#could-not-prepare-callback)
* [Member events never fire](#member-events-never-fire)
* [Build issues](#build-issues)

---

## The plugin fails to load

Symptoms in `server_log.txt`: `Loading plugin: discord-connector` followed
by `Failed.` — the gamemode then fails with "Function not registered"
for every `DCC_*` native. Work through, in order:

1. **Wrong architecture.** The plugin is a 32-bit shared library
   (`.so` on Linux, `.dll` on Windows) matching the SA-MP/open.mp
   server. A 64-bit build will not load into the 32-bit server.
2. **Missing runtime dependencies** on the host (OpenSSL and friends).
   Run `ldd discord-connector.so` (Linux) and install whatever shows as
   `not found`.
3. **Undefined symbol at load time** (seen in live QA on 2026-12-22 with
   an older build: `undefined symbol: WebSocket::MAX_READ_MESSAGE_BYTES`
   etc.). That build linked but failed when the loader resolved symbols;
   it is fixed and the plugin now links with `--no-undefined` so this
   class of bug fails at build time. If you see it, you are running a
   stale `.so` — rebuild/replace it and make sure `server.cfg` points at
   the new file.
4. **File not found / not executable** — check the `plugins` line in
   `server.cfg` and file permissions.

The line you want is `discord-connector: <version> successfully loaded.`

## "Function not registered" for domain natives

If the plugin loads but the gamemode fails with many
`Function not registered` errors for typed natives
(`DCC_FetchMessage`, `DCC_CreateAutoModRule`, …) while core natives
work, the `.inc` and the plugin binary are from different builds — or
you are on the pre-fix build from live QA (2026-12-22) where native
registration chained per domain list and silently skipped every list
after the first, leaving 388 domain natives unregistered. Update the
plugin and `discord-connector.inc` together from the same release of
[NathanKanaeru/samp-discord-api](https://github.com/NathanKanaeru/samp-discord-api);
registration failures are now logged per list in `server_log.txt`.
Current surface: 574 natives / 83 forwards.

---

## The plugin loads but never connects

* Make sure `DCC_BOT_TOKEN` (env var) **or** `discord_bot_token` (in `server.cfg`) is set, and that the value is for an *application bot*, not a user token.
* **Gateway closes with code 4014** — a privileged intent is requested but not enabled for the bot in the Developer Portal. The default mask (`discord_bot_intents`, default `DCC_INTENT_ALL` = 53608447) includes the three privileged intents: **Server Members**, **Presence**, and **Message Content**. Either enable all three in the portal (Bot → Privileged Gateway Intents) or set a narrower `discord_bot_intents` / `DCC_BOT_INTENTS` mask built from the `DCC_INTENT_*` constants.
* Verify the bot has not been disabled in the Developer Portal.
* Allow outbound HTTPS to:
  * `discord.com:443` (REST API)
  * `gateway.discord.gg:443` (gateway WebSocket)
* If the host runs behind a proxy or restrictive firewall, whitelist those.

The startup log line you want to see is:

```
discord-connector: <version> successfully loaded.
```

If you only see `timeout while initializing data.`, the WebSocket handshake failed — check your network egress and the bot token.

---

## Rate limits (429)

REST 429 responses are retried automatically after Discord's
`retry_after` (clamped to 900 s). Two consequences seen in live QA:

* A heavily limited bucket (e.g. channel edits: 2 per 10 minutes) can
  hold its queue for minutes. The retry is correct behaviour, but
  requests queued behind it wait too — do not fire bursts of edits and
  expect them to land immediately.
* The callback still fires exactly once, with the final status. If you
  pass no callback, a final failure is only in the log (`WARNING` line
  with method, path, and Discord's body).

Gateway send opcodes can also be throttled: `DCC_OnRateLimited(opcode,
retry_after, guild_id)` fires (e.g. opcode 8 Request Guild Members,
opcode 4 voice state — voice-state updates are limited far below other
gateway traffic, do not spam `DCC_UpdateVoiceState`). Wait
`retry_after` seconds before sending that opcode again. Lobby creation
has its own development limits (100 per 2 hours per application).

---

## Buttons or select menus don't show up

After the modal/component refactor, every component is validated locally before the message is posted. Check the log for lines such as:

```
button 3: must have either a label or an emoji
button 7: non-link buttons require a non-empty custom_id
button 7: link buttons require a non-empty URL
button 7: custom_id is longer than the 100 char limit
action row 2: buttons and select menus cannot coexist
action row 2: at most 5 buttons per row, got 7
select menu 4: string select must have at least one option
modal 1: must contain at least one component
```

If the local validation passes but Discord still rejects the payload, the `WARNING` line shows the HTTP method, path, and Discord's body verbatim:

```
POST /channels/<id>/messages --> 400 Bad Request: {"code":50035,"errors":{...}}
```

Decode the `errors` object — Discord points exactly at the offending field.

The single biggest cause in older builds was that 4xx responses were silently dropped. They are now logged at `WARNING` level by default — keep `samplog` log level at `WARNING` or higher.

---

## Slash commands don't appear

* **Global commands take up to one hour to propagate the first time.** During development, register guild-scoped commands by passing a real `DCC_Guild:` to `DCC_CreateCommand` — they appear instantly.
* The bot must have the `applications.commands` scope when invited. If you only granted `bot`, kick the bot and re-invite with both scopes.
* Watch for `WARNING ... received a command interaction for command X but no command exists` — it means Discord delivered an interaction for a command that has no cached callback locally (e.g. registered through the JSON natives, or deleted on Discord's side). The interaction is not lost: it still arrives through the generic `DCC_OnInteractionCreate` forward.
* **Options missing or in the wrong order** — options must be added with `DCC_AddCommandOption` **before** `DCC_CreateCommand`; Create consumes the pending options and registers immediately, so options added afterwards leak into the *next* command. Add required options before optional ones (Discord rejects required-after-optional with 400). Insertion order is preserved (an older build sorted options alphabetically and broke required-first registration — fixed and verified live 2026-12-22; update if you see it).
* **Command replies cannot be ephemeral / modal will not open** — the automatic defer already answered. Set `discord_auto_defer_commands 0` or call `DCC_SetAutoDeferCommands(false)`, then answer within Discord's 3-second window yourself.
* **Bulk command-permission edit returns 405** — expected: Discord disabled the batch `PUT .../commands/permissions` endpoint (verified live 2026-12-22). `DCC_BulkEditGuildCommandPermissions` and `DCC_ModifyGuildApplicationCommandPermissionsEx` are deprecated; edit per command with `DCC_ModifyApplicationCommandPermissionsEx` (user OAuth2 token). A 403 on the bot-token permission edit likewise means Discord wants the OAuth2 form.

---

## Modal submission values are empty

* The `custom_id` you pass to `DCC_GetModalInputValue` / `DCC_GetModalSelectValue` / `DCC_GetModalAttachmentUrl` must match exactly what you used when **building** the modal. Case-sensitive.
* For modals that mix text inputs and select / file uploads (V2 layout) the connector now walks both `data.components[].components[]` and `data.components[].component`. If a value still comes back empty, check that the user actually filled the field — `min_values` of 0 makes a select / file-upload optional.

---

## "could not prepare callback"

```
DCC_SendChannelMessage: could not prepare callback
```

The `callback` and `format` arguments do not match the variadic args you passed. Either:

* Pass `""` for `callback` (and `""` for `format`) when you do not want a callback, or
* Make sure `format` has one specifier per variadic argument — `d`/`i` for integers, `s` for strings, `f` for floats, `b` for bools, `r` for references, `a` for arrays followed by a `d` for the size. See [[Callbacks#format-string-spec]] for the full list.

---

## Member events never fire

`DCC_OnGuildMemberAdd` / `Update` / `Remove` and `DCC_GetGuildMemberStatus` rely on **privileged intents** that you must explicitly enable in the Discord Developer Portal:

* **Server Members Intent** — for `Add` / `Update` / `Remove`.
* **Presence Intent** — for `DCC_GetGuildMemberStatus` and the status fields of `Update`.
* **Message Content Intent** — for `DCC_GetMessageContent` to return real text on messages that don't mention the bot.

Bots that exceed a certain server count (≥ 100 guilds, in Discord's words) need verification before the privileged intents become available. Remember the default intent mask requests all three privileged intents: if any is disabled in the portal the gateway closes with 4014 and nothing connects at all (see above) — narrow `discord_bot_intents` if you do not need them.

---

## Build issues

### `Conan: Invalid setting '15' is not a valid 'settings.compiler.version' value`

Conan 1.x does not yet recognise gcc 15. Two paths:

* Install `gcc-14` and `g++-14` and pass them explicitly:
  ```bash
  cmake -S . -B build \
        -DCMAKE_C_COMPILER=gcc-14 \
        -DCMAKE_CXX_COMPILER=g++-14 \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS=-m32 \
        -DCMAKE_CXX_FLAGS=-m32
  ```
* Or upgrade to Conan 2 with the appropriate cmake-conan integration.

### `cannot find Scrt1.o` / `cannot find -lgcc` when adding `-m32`

Multilib libraries are missing. On Debian / Ubuntu:

```bash
sudo apt install gcc-multilib g++-multilib libc6-dev-i386
```

### `error: 'uint16_t' was not declared`

A vendored library (typically `yaml-cpp` 0.7.0 from `log-core`) misses `<cstdint>` includes when built with gcc 15+. Build with gcc-14 (see the first item above) or patch the vendored source to add the missing include.

## New `server.cfg` keys behave unexpectedly

* **`discord_gateway_compress 1`** — enables zlib-stream transport
  compression (gateway URL gains `&compress=zlib-stream`, binary frames
  are inflated per connection; the log confirms it at connect). It is
  off by default, like discord.js. The Identify payload still sends
  `"compress": false` — that field is the separate legacy per-payload
  compression, not the transport setting.
* **Shard config ignored / duplicate events** — an invalid
  `discord_shard_id`/`discord_shard_count` pair (need
  `0 <= id < count`, count 1–10000) logs an error and identifies
  unsharded `[0, 1]`. One process is one shard; every process must use
  the same count and a distinct id.
* **`DCC_OnVoiceServerUpdate` token is empty** — by design. Set
  `discord_expose_voice_token 1` only if your script connects to voice,
  and treat the token as a secret.
* **Slash command cannot reply ephemerally / open a modal first** — the
  automatic defer already answered. Set `discord_auto_defer_commands 0`
  or call `DCC_SetAutoDeferCommands(false)`, then answer within
  Discord's 3-second window yourself.
* **Interaction natives return `false` minutes later** — the handle
  expired: interactions are retained for 15 minutes (registry cap 512,
  oldest evicted under spam), matching Discord's token lifetime.
  Response/followup calls inside that window work from timers and REST
  callbacks; after it they cannot.
* **`DCC_OnRawGatewayEvent` never fires / payload is invalid JSON** —
  it is opt-in (`discord_raw_gateway_events 1`), and payloads over
  64 KiB are truncated to a JSON prefix. Use the typed forwards for
  large events such as `GUILD_CREATE`.
* **Message handler never fires** — the forward is
  `DCC_OnMessageCreate` (there is no `DCC_OnChannelMessage`), and
  reading message text needs the privileged Message Content intent.

See [[Extended API]] for the full config table.

---

## Still stuck?

1. Read `dc-connector.log` first: local validation failures, HTTP
   method/path/status, and Discord's rejection body are logged at
   `WARNING`/`ERROR` by default. For typed REST natives, also check the
   callback `status` (`0` = never sent/network, `401/403` = auth/scope,
   `404` = unknown snowflake, `405` = endpoint disabled by Discord,
   `429` = rate limited) and `body`.
2. Increase verbosity: set the `samplog` level to `DEBUG` to see every HTTP request and gateway frame the plugin processes. `discord_raw_gateway_events 1` additionally fires `DCC_OnRawGatewayEvent` for every dispatch if you suspect an event is not reaching a typed forward.
3. Reproduce with a minimal gamemode — strip everything except the failing flow.
4. Open an issue on the [GitHub repository](https://github.com/NathanKanaeru/samp-discord-api/issues) with the `WARNING` / `ERROR` lines from `dc-connector.log`, your plugin version, and whether the `.inc` matches it. The exact Discord rejection body is the most useful piece of information you can attach. Never attach bot or user tokens.
