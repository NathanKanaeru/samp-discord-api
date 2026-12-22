<h1 align="center">samp-discord-api</h1>

<p align="center">
  <em>The full Discord API v10, from Pawn. A SA-MP / open.mp plugin that bridges
  your gamemode to Discord — messages, slash commands, buttons, select menus,
  modals, automod, scheduled events, polls, lobbies — with every enumerated
  endpoint, gateway event, opcode, and intent accounted for.</em>
</p>

<p align="center">
  <a href="https://github.com/NathanKanaeru/samp-discord-api/actions/workflows/build.yml"><img src="https://github.com/NathanKanaeru/samp-discord-api/actions/workflows/build.yml/badge.svg?branch=master" alt="Build"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/Discord%20API-v10-5865F2.svg" alt="Discord API v10">
  <img src="https://img.shields.io/badge/SA--MP%200.3.7%20%7C%20open.mp-yellow.svg" alt="SA-MP 0.3.7 | open.mp">
  <img src="https://img.shields.io/badge/natives-574-brightgreen.svg" alt="574 natives">
  <img src="https://img.shields.io/badge/forwards-83-brightgreen.svg" alt="83 forwards">
  <img src="https://img.shields.io/badge/API%20ledger-349%2F349%20(100%25)-brightgreen.svg" alt="API ledger 349/349 (100%)">
  <img src="https://img.shields.io/badge/live%20QA-549%20PASS%20%2F%200%20FAIL-brightgreen.svg" alt="Live QA 549 PASS / 0 FAIL">
</p>

---

## By the numbers

| Metric | Value | Source |
|---|---:|---|
| Pawn natives | **574** | [`discord-connector.inc.in`](discord-connector.inc.in) |
| Pawn forwards | **83** | [`discord-connector.inc.in`](discord-connector.inc.in) |
| Discord API v10 ledger coverage | **349 / 349 (100%)** — 237 REST endpoints, 79 gateway dispatch events, 8 gateway send events, 4 receive opcodes, 21 intents | [docs/API-COVERAGE.md](docs/API-COVERAGE.md) |
| Live QA, final run (22 Dec 2026) | **549 PASS / 0 FAIL / 128 SKIP** across 9 test domains against a real bot in a testing guild | [docs/QA-RESULTS.md](docs/QA-RESULTS.md) |
| QA matrix over the 349 ledger targets | **229 verified live / 0 failed / 120 cannot-test** (each with a stated reason) | [docs/QA-RESULTS.md](docs/QA-RESULTS.md) |
| Forwards proven firing live | **44 / 83** with a handler receiving arguments (642 fires total) | [docs/QA-RESULTS.md](docs/QA-RESULTS.md) |
| Plugin bugs found by QA and fixed + re-verified live | **8** (including the plugin failing to load and 388 natives never registering) | [docs/QA-RESULTS.md](docs/QA-RESULTS.md) |

The 100% is the enumerated endpoint/event/opcode/intent ledger — every item is
marked present / partial / missing in
[docs/API-COVERAGE.md](docs/API-COVERAGE.md), and the generic REST escape
hatch (`DCC_SendRestRequest`) deliberately does **not** count toward raising
any row: a row only counts with a typed native/forward surface. It is not a
claim of voice-audio parity; the [honest limits](#honest-limits) below stand.

## Table of contents

- [Features by domain](#features-by-domain)
- [Architecture](#architecture)
- [Quick start](#quick-start)
  - [1. Build and install](#1-build-and-install)
  - [2. Configure](#2-configure)
  - [3. First gamemode](#3-first-gamemode)
- [Configuration reference](#configuration-reference)
- [Cookbook](#cookbook)
- [Documentation](#documentation)
- [Honest limits](#honest-limits)
- [Troubleshooting](#troubleshooting)
- [Compatibility](#compatibility)
- [Project structure](#project-structure)
- [Contributing](#contributing)
- [Credits](#credits)
- [License](#license)

---

## Features by domain

574 natives and 83 forwards, grouped by domain. Full signatures are in
[`discord-connector.inc.in`](discord-connector.inc.in); per-native docs are in
the [wiki](wiki/Home.md); endpoint-by-endpoint accounting is in
[docs/API-COVERAGE.md](docs/API-COVERAGE.md).

| Domain | What you get from Pawn |
|---|---|
| **Messages** | Full-field send/edit (embeds, Components V2, polls, stickers, allowed mentions, reply references, forum thread name/tags, up to 10 multipart attachments), reactions, pins, crosspost, bulk delete, message search with full filters, typing indicator, message cache + persistent messages |
| **Channels** | Create/modify with every documented field, permission overwrites, computed permissions (guild + channel level), threads / forum / media channels, stage instances, voice-channel status & start-time, bulk position updates |
| **Guilds, members, roles** | Guild modify / widget / welcome screen / onboarding / templates / audit log / integrations, member fetch / list / search / kick / ban / bulk-ban / prune / timeout, role CRUD + positions + member counts, presence cache from member chunks and presence updates |
| **Interactions, commands, components, modals** | Slash / user / message commands (builder API and full-JSON natives, guild or global), buttons (all 5 styles), 5 select-menu types, modals with text inputs, selects, and file upload, autocomplete, deferred / update / modal responses, followups and original-response fetch/edit/delete, 15-minute interaction lifetime, optional auto-defer, resolved-data / locale / entitlements / raw `data` JSON getters, generic `DCC_OnInteractionCreate` forward for every interaction type 2/3/4/5 |
| **Emoji, stickers, soundboard** | Guild emoji and application emoji CRUD, sticker CRUD + sticker packs, soundboard sound CRUD and send, reaction events |
| **Webhooks & invites** | Webhook CRUD + execute (including GitHub/Slack flavours, file upload, forum threads), invite create/get/delete and invite target-users |
| **Auto-moderation** | Automod rule CRUD and action-execution events |
| **Scheduled events & stage** | Guild scheduled event CRUD + user add/remove events, stage instance create/update/delete |
| **Polls** | Poll creation in messages, poll vote add/remove forwards, poll answer voters |
| **Application, lobby, Bearer-token** | Application fetch/modify (including event webhooks), identities, role-connections metadata, SKUs / entitlements / subscriptions, lobby/activity endpoints, and `*Ex` natives that take a gamemode-supplied OAuth2 Bearer token where Discord requires one (lobby, command-permission edits, add-member) |
| **CDN & flags** | CDN URL builders (avatars, icons, banners, emoji, stickers, …), permission / intent / flag constants and helpers, generic REST escape hatch (`DCC_SendRestRequest`, `DCC_UploadRestFile`) and JSON helpers |
| **Gateway intents & events** | Persistent WebSocket, all 21 intents as `DCC_INTENT_*` constants (default = all), resume via `resume_gateway_url`, heartbeat zombie detection, sharding (one shard per process, `DCC_GetShardInfo`), opt-in zlib-stream transport compression, opt-in raw gateway event forward, READY / RESUMED / RATE_LIMITED forwards, full bot presence (status, activity type/state/details, URL, emoji, timestamps, assets, party, secrets, buttons) |

Payloads are validated before they are sent, with a precise log line naming
the problem, and non-2xx Discord responses are always logged with Discord's
error body — silent 400s are the enemy.

## Architecture

```mermaid
flowchart LR
    subgraph Server["SA-MP / open.mp server (32-bit)"]
        GM["Pawn gamemode<br/>(.amx)"]
        subgraph Plugin["discord-connector plugin (.so / .dll)"]
            NAT["574 natives<br/>(AMX interface)"]
            FWD["83 forwards<br/>(callbacks into Pawn)"]
            CACHE["Object cache<br/>guilds · channels · members<br/>roles · messages · presence"]
            DISP["PawnDispatcher<br/>main-thread callback queue"]
            VAL["Payload validation<br/>+ error logging"]
        end
        GM -->|"native calls"| NAT
        FWD -->|"public callbacks"| GM
        NAT --- CACHE
        NAT --- VAL
        DISP --> FWD
    end

    subgraph Discord["Discord API v10"]
        GW["Gateway WSS<br/>gateway.discord.gg<br/>intents · resume · heartbeat<br/>optional zlib-stream"]
        REST["REST HTTPS<br/>discord.com/api/v10<br/>rate-limit aware queue"]
    end

    NAT -->|"REST requests"| REST
    REST -->|"responses → callbacks"| DISP
    GW -->|"dispatch events"| CACHE
    GW -->|"dispatch events"| DISP
    NAT -->|"gateway sends<br/>(presence, voice state,<br/>member requests, …)"| GW
```

Network work happens off the server's main thread; everything that touches
Pawn or the cache is marshalled back through the dispatcher, so natives and
forwards always run in gamemode context.

---

## Quick start

### 1. Build and install

There is **no published release yet** — build from source. The full recipe
(dependencies, OpenSSL options, proxy notes) is in
[docs/BUILDING.md](docs/BUILDING.md); the short version on Linux:

```bash
git clone --recursive https://github.com/NathanKanaeru/samp-discord-api
cd samp-discord-api
./setup-build.sh            # installs deps into a local venv, configures, builds
```

That produces:

- `build/artifact/plugins/discord-connector.so` — 32-bit ELF plugin
  (`.dll` on Windows; see [docs/BUILDING.md](docs/BUILDING.md))
- `build/artifact/pawno/include/discord-connector.inc` — the Pawn include

Copy the plugin into your server's `plugins/` directory and the `.inc` into
`pawno/include/`, then register the plugin in `server.cfg`:

```cfg
plugins discord-connector
```

> Both binaries are 32-bit (i386 / x86) because SA-MP plugins must match the
> server's architecture.

### 2. Configure

Only the bot token is required. Create the bot in the
[Discord Developer Portal](https://discord.com/developers/applications),
invite it with the `bot` and `applications.commands` scopes, and put the
token in `server.cfg`:

```cfg
plugins discord-connector

discord_bot_token YOUR_BOT_TOKEN

# Optional (defaults shown in the configuration reference below):
# discord_bot_intents 53608447     ; all 21 intents (DCC_INTENT_ALL)
# discord_shard_id 0               ; one shard per server process
# discord_shard_count 1
# discord_gateway_compress 1       ; opt-in zlib-stream transport (default off)
# discord_auto_defer_commands 0    ; script owns the initial response (default on)
# discord_raw_gateway_events 1     ; DCC_OnRawGatewayEvent for every dispatch (default off)
# discord_expose_voice_token 1     ; pass voice token to DCC_OnVoiceServerUpdate (default off)
```

> **Privileged intents:** the default mask includes the three privileged
> intents (`GUILD_MEMBERS`, `GUILD_PRESENCES`, `MESSAGE_CONTENT`). Enable
> them for your bot in the Developer Portal, or set a narrower
> `discord_bot_intents` — otherwise Discord closes the gateway with code
> 4014. Without the Message Content intent, `DCC_GetMessageContent` returns
> an empty string for most user messages.

### 3. First gamemode

Send a message, answer `!ping` in Discord chat, and register a `/players`
slash command:

```pawn
#include <a_samp>
#include <discord-connector>

public OnGameModeInit()
{
    SetGameModeText("Discord-connected RP");

    // Slash command options are added FIRST: DCC_CreateCommand consumes
    // the pending options and registers the command with Discord
    // immediately, so options added afterwards would not be included.
    DCC_AddCommandOption("detailed", "Show extra detail",
                         DCC_OPTION_BOOLEAN, false);
    DCC_CreateCommand("players", "Show who is online", "OnPlayersCommand");

    new DCC_Channel:ch = DCC_FindChannelByName("announcements");
    if (ch != DCC_INVALID_CHANNEL)
        DCC_SendChannelMessage(ch, "Server is online. Type !ping or /players.");
    return 1;
}

// Fires for every message the bot can see.
public DCC_OnMessageCreate(DCC_Message:message)
{
    new DCC_User:author;
    DCC_GetMessageAuthor(message, author);

    new bool:is_bot;
    DCC_IsUserBot(author, is_bot);
    if (is_bot)
        return 1; // ignore other bots and our own posts

    new content[256];
    DCC_GetMessageContent(message, content);

    if (!strcmp(content, "!ping"))
    {
        new DCC_Channel:ch;
        DCC_GetMessageChannel(message, ch);
        DCC_SendChannelMessage(ch, "pong!");
    }
    return 1;
}

forward OnPlayersCommand(DCC_Interaction:interaction, DCC_User:user);
public OnPlayersCommand(DCC_Interaction:interaction, DCC_User:user)
{
    new reply[64];
    format(reply, sizeof reply, "Players online: %d / %d",
           GetPlayerPoolSize() + 1, GetMaxPlayers());
    DCC_SendInteractionMessage(interaction, reply);
}
```

Notes:

- Global slash commands can take up to an hour to propagate the first time;
  pass a guild as the last `DCC_CreateCommand` argument for a guild-scoped
  command that appears instantly.
- Every interaction also fires the generic
  `DCC_OnInteractionCreate(interaction, user, type, command_name[])` forward
  first (types 2/3/4/5), so commands created through the JSON natives
  without a cached Pawn callback still reach your script.
- Component clicks and modal submits land in
  `DCC_OnInteraction(interaction, user, type, custom_id[])` — see the
  [cookbook](#cookbook).

## Configuration reference

Read from `server.cfg` at plugin load (one `key value` per line). Only the
token is required.

| `server.cfg` key | Purpose | Default |
|---|---|---|
| `discord_bot_token` | Discord bot token | — (required) |
| `discord_bot_intents` | Gateway intents bitmask (`DCC_INTENT_*` constants in the `.inc`) | `53608447` (all 21, incl. privileged) |
| `discord_shard_id` | Shard id sent in Identify (`0 <= id < count`) | `0` |
| `discord_shard_count` | Total shard count; run one server process per shard id, all with the same count | `1` |
| `discord_gateway_compress` | `1` = zlib-stream transport compression on the gateway connection | off (like discord.js) |
| `discord_auto_defer_commands` | `0` = the script owns the initial interaction response and must answer within Discord's 3-second window (overridable at runtime with `DCC_SetAutoDeferCommands`) | on |
| `discord_raw_gateway_events` | `1` = fire `DCC_OnRawGatewayEvent` for every gateway dispatch | off |
| `discord_expose_voice_token` | `1` = pass the real voice token to `DCC_OnVoiceServerUpdate` instead of an empty string | off |

Environment variables take precedence over `server.cfg` (useful for CI and
containers, where you do not want the token in a file):

| Variable | Purpose |
|---|---|
| `DCC_BOT_TOKEN` | Discord bot token (overrides `discord_bot_token`) |
| `DCC_BOT_INTENTS` | Gateway intents bitmask (overrides `discord_bot_intents`) |
| `SAMP_DISCORD_BOT_TOKEN` | Deprecated alias of `DCC_BOT_TOKEN`; logs a deprecation warning |

Token fallbacks, in order, if neither the environment nor `server.cfg`
provides one: a `config.json` next to the server binary containing
`{"discord_bot_token": "..."}` (see [examples/config.json](examples/config.json)),
then a `dc-token.cfg` file containing a `discord_bot_token <token>` line.

**Bot invite:** scopes `bot` + `applications.commands`, and at minimum the
permissions *View Channels*, *Send Messages*, *Read Message History*,
*Add Reactions*, *Use Application Commands* — plus whatever else your
gamemode actually does (kick, ban, manage roles, …).

---

## Cookbook

<details>
<summary><strong>Buttons and select menus</strong></summary>

```pawn
public OnGameModeInit()
{
    new DCC_Component:btn = DCC_CreateButton("Verify Me",
        DCC_STYLE_SUCCESS, "verify_btn");

    new DCC_Component:job = DCC_CreateSelectMenu(
        DCC_COMPONENT_STRING_SELECT, "job_pick", "Choose a job...", 1, 1);
    DCC_AddSelectMenuOption(job, "Police Officer", "pd", "Join LSPD");
    DCC_AddSelectMenuOption(job, "Medic",          "md", "Join Hospital");

    // Buttons and select menus cannot share an action row.
    new DCC_ActionRow:row_btn = DCC_CreateActionRow();
    DCC_AddComponentToActionRow(row_btn, btn);
    new DCC_ActionRow:row_job = DCC_CreateActionRow();
    DCC_AddComponentToActionRow(row_job, job);

    new DCC_ActionRow:rows[2] = { row_btn, row_job };
    new DCC_Channel:ch = DCC_FindChannelByName("verification");
    DCC_SendChannelMessageEx(ch, "Verify, then pick a job.",
                             DCC_INVALID_EMBED, rows, 2);
    return 1;
}

public DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                         DCC_InteractionType:type, const custom_id[])
{
    if (type == DCC_INTERACTION_COMPONENT && !strcmp(custom_id, "job_pick"))
    {
        new count, value[32];
        DCC_GetInteractionMenuCount(interaction, count);
        if (count > 0)
            DCC_GetInteractionMenuValue(interaction, 0, value);

        new msg[64];
        format(msg, sizeof msg, "You picked: %s", value);
        DCC_SendInteractionMessage(interaction, msg);
    }
    return 1;
}
```

Button styles: `DCC_STYLE_PRIMARY / SECONDARY / SUCCESS / DANGER / LINK`
(link buttons take a URL instead of a `custom_id`). Discord-populated select
menus need no options: `DCC_COMPONENT_USER_SELECT`, `DCC_COMPONENT_ROLE_SELECT`,
`DCC_COMPONENT_MENTION_SELECT`, `DCC_COMPONENT_CHANNEL_SELECT`. Layout
limits (max 5 action rows, max 5 buttons per row) are enforced locally with
a clear log line.

</details>

<details>
<summary><strong>Modals — text inputs, selects, file upload</strong></summary>

```pawn
new DCC_Modal:g_ApplyModal;

public OnGameModeInit()
{
    g_ApplyModal = DCC_CreateModal("Faction Application", "fac_app");

    DCC_AddModalInput(g_ApplyModal, "reason", DCC_TEXT_STYLE_PARAGRAPH,
                      "Why do you want to join?", 30, 500, true);

    new DCC_Component:rank = DCC_CreateSelectMenu(
        DCC_COMPONENT_STRING_SELECT, "rank_pref", "Pick a preferred rank", 1, 1);
    DCC_AddSelectMenuOption(rank, "Cadet",     "1");
    DCC_AddSelectMenuOption(rank, "Officer",   "2");
    DCC_AddSelectMenuOption(rank, "Detective", "3");
    DCC_AddModalComponent(g_ApplyModal, rank, "Preferred Rank");

    new DCC_Component:proof = DCC_CreateFileUpload("evidence", 1, 3, true);
    DCC_AddModalComponent(g_ApplyModal, proof, "Proof of Identity",
                          "PNG / PDF, up to 3 files");
    return 1;
}

// From a button handler: DCC_SendInteractionModal(interaction, g_ApplyModal);

public DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                         DCC_InteractionType:type, const custom_id[])
{
    if (type == DCC_INTERACTION_MODAL_SUBMIT && !strcmp(custom_id, "fac_app"))
    {
        new reason[501];
        DCC_GetModalInputValue(interaction, "reason", reason);

        new file_count;
        DCC_GetModalAttachmentCount(interaction, "evidence", file_count);

        DCC_SendInteractionMessage(interaction,
            "Thanks! Your application has been received.", true);
    }
    return 1;
}
```

A modal holds up to 5 components; `DCC_AddModalComponent` wraps each in the
correct Discord container (action row for text inputs, Components V2 label
for selects / file uploads).

</details>

<details>
<summary><strong>Embeds</strong></summary>

```pawn
new DCC_Embed:e = DCC_CreateEmbed(
    "Server status",        // title
    "All systems nominal",  // description
    "https://example.com",  // url
    "",                     // ISO 8601 timestamp
    0x57F287                // color
);
DCC_AddEmbedField(e, "Players online", "42", true);
DCC_AddEmbedField(e, "Uptime",         "3d", true);
DCC_SetEmbedFooter(e, "Updated automatically");

new DCC_Channel:ch = DCC_FindChannelByName("status");
DCC_SendChannelEmbedMessage(ch, e);
```

</details>

More, per domain, in [`examples/`](examples/): [message.pwn](examples/message.pwn),
[channel.pwn](examples/channel.pwn), [guild.pwn](examples/guild.pwn),
[member.pwn](examples/member.pwn), [emoji.pwn](examples/emoji.pwn),
[webhook.pwn](examples/webhook.pwn), [interaction.pwn](examples/interaction.pwn),
[automod.pwn](examples/automod.pwn), and a feature-test gamemode in
[test.pwn](examples/test.pwn). Replace the placeholder snowflakes with ids
from your guild.

---

## Documentation

| Document | What it covers |
|---|---|
| [docs/API-COVERAGE.md](docs/API-COVERAGE.md) | The Discord API v10 ledger: all 365 enumerated items (349 targets + 16 N/A) with their native/forward mapping — the source of the 100% figure |
| [docs/QA-RESULTS.md](docs/QA-RESULTS.md) | Live QA evidence per ledger item (229 verified / 0 failed / 120 cannot-test), run notes, and the 8 bugs QA found and fixed |
| [docs/FUTURE-QA.md](docs/FUTURE-QA.md) | What the 120 cannot-test items need to become verified, and how to run that QA |
| [docs/BUILDING.md](docs/BUILDING.md) | Building from source: toolchain, `setup-build.sh`, OpenSSL options, verified recipe |
| [docs/TESTING.md](docs/TESTING.md) | Automated tests (`tests/run-tests.sh`), the mock gateway, and what they do and do not cover |
| [wiki/Home.md](wiki/Home.md) | Wiki home — index of all wiki pages (also published to the GitHub Wiki) |
| [wiki/Getting-Started.md](wiki/Getting-Started.md) | End-to-end walkthrough: install, configure, first message, slash command, button, modal |
| [examples/](examples/) | Per-domain example gamemodes |

Wiki reference pages: [API Reference](wiki/API-Reference.md) ·
[Extended API](wiki/Extended-API.md) · [Callbacks](wiki/Callbacks.md) ·
[Constants](wiki/Constants.md) · [Channels](wiki/Channels.md) ·
[Messages](wiki/Messages.md) · [Embeds](wiki/Embeds.md) ·
[Guilds](wiki/Guilds.md) · [Roles](wiki/Roles.md) · [Users](wiki/Users.md) ·
[Bot](wiki/Bot.md) · [Emojis and Reactions](wiki/Emojis-and-Reactions.md) ·
[Slash Commands](wiki/Slash-Commands.md) ·
[Message Components](wiki/Message-Components.md) · [Modals](wiki/Modals.md) ·
[Interactions](wiki/Interactions.md) · [Troubleshooting](wiki/Troubleshooting.md)

## Honest limits

Stated plainly, so the numbers above are not read as more than they are:

- **Voice audio transport is outside the ledger and not implemented** —
  voice gateway, UDP/RTP, Opus, transport encryption/DAVE, and the audio
  pipeline (the equivalent of the separate `@discordjs/voice` package).
  Voice signalling, voice-state/server/status/start-time events, and
  soundboard requests are covered.
- **120 of the 349 ledger targets are not yet verified live.** They are
  implemented and counted in the ledger, but the QA environment could not
  exercise them (OAuth2 user tokens, human-only interactions, a second
  member, owner-only or destructive actions, production entitlements,
  disabled guild features, an endpoint Discord has disabled). Each has a
  stated reason in [docs/QA-RESULTS.md](docs/QA-RESULTS.md); what each one
  needs is tracked in [docs/FUTURE-QA.md](docs/FUTURE-QA.md).
- **Windows is not live-verified.** CI builds Windows and Linux
  (Debug + Release), but the live QA ran the Linux build; the Windows
  `.dll` has not been through the same live test.
- **QA ran under emulation.** The live QA server was open.mp 1.6.7 (Linux
  x86) under `qemu-i386`, because the dev VM blocks native 32-bit
  execution — not a native 32-bit server. Behaviour that depends on native
  timing or threading could differ.
- **No release/publish yet.** Build from source (above) until a release is
  cut.
- **Signed attachment CDN URLs** (`ex`/`is`/`hm`) cannot be minted locally;
  the CDN builder reconstructs signed URLs from values Discord issued
  instead of creating new ones.
- **Bearer-token natives need a token from your gamemode.** Where Discord
  requires an OAuth2 user token (lobby, command-permission edits), the
  plugin takes the token as a parameter and does not run the OAuth2 flow or
  refresh; an expired token answers 401 in the callback.

## Troubleshooting

> **My buttons / select menus don't show up in Discord.**
> Open `dc-connector.log` (created in the server working directory) and look
> for `WARNING` or `ERROR` lines. Payloads are validated before posting and
> the precise reason is logged — most commonly a missing label/emoji, a
> non-link button without `custom_id`, buttons and a select menu sharing an
> action row, or Discord's own error body on a non-2xx response.

> **The plugin loads but never connects.**
> Check that a token is actually configured (`DCC_BOT_TOKEN` or
> `discord_bot_token`), that it is an *application bot* token (not a user
> token), that the privileged intents in your mask are enabled in the
> Developer Portal (otherwise the gateway closes with 4014), and that the
> server can reach `discord.com:443` and `gateway.discord.gg:443`.

> **Message content is always empty.**
> Enable the **Message Content Intent** in the Developer Portal and keep
> `MESSAGE_CONTENT` in your intents mask.

> **Slash commands don't appear in the guild.**
> Global commands take up to an hour to propagate. For development, register
> guild-scoped commands by passing a guild to `DCC_CreateCommand` — those
> appear instantly. Also check the option order: add options **before**
> `DCC_CreateCommand`, required options before optional ones.

> **`could not prepare callback` when sending a message.**
> Your callback name and format string don't match the variadic arguments.
> Pass an empty callback name for no callback, or make `format` carry one
> specifier per argument (`d`, `s`, `i`, `f`, `b`).

More in [wiki/Troubleshooting.md](wiki/Troubleshooting.md).

## Compatibility

- **Server**: SA-MP 0.3.7 R2/R3, open.mp.
- **Architecture**: 32-bit only (matches the SA-MP server runtime).
- **OS**: Linux x86 (i386), Windows x86 — Windows built by CI, not yet
  live-verified (see [honest limits](#honest-limits)).
- **Discord API**: v10 (modern interactions, Components V2 modal layout).

## Project structure

```
samp-discord-api/
├── src/                      # plugin sources (natives per domain, gateway, REST, cache, dispatcher)
├── libs/                     # vendored dependencies (samp-sdk, samp-log-core, fmt, json, date)
├── docs/                     # coverage ledger, QA results, building, testing
├── wiki/                     # markdown docs published to the GitHub Wiki
├── examples/                 # per-domain example gamemodes
├── tests/                    # host-side unit tests + mock gateway
├── discord-connector.inc.in  # template for the Pawn include (574 natives, 83 forwards)
├── setup-build.sh            # one-command Linux build
├── CMakeLists.txt            # top-level build script (CMake + Conan 1.x)
├── Earthfile                 # reproducible Linux build pipeline
└── .github/workflows/        # GitHub Actions CI (Linux + Windows, Debug + Release)
```

## Contributing

Pull requests are welcome. A few guidelines:

- Match the existing code style (tab indentation, `m_` member prefix,
  `snake_case` for free functions, `PascalCase` for classes).
- New natives come with a Pawn declaration in `discord-connector.inc.in`, a
  wiki page, and a ledger row update in `docs/API-COVERAGE.md` — coverage
  claims must stay countable.
- If you change the wire protocol or component layout, add a validation rule
  that fails fast with a clear log line; that is the single best defence
  against silent Discord 400 errors.
- Build the plugin and load it in a test gamemode before opening the PR.

For larger changes, please open an issue first to discuss the approach.

## Credits

- **maddinat0r** — author of the original
  [`samp-discord-connector`](https://github.com/maddinat0r/samp-discord-connector)
  plugin this project is forked from.
- **NathanKanaeru** — lead developer of this fork: full API v10 coverage,
  slash commands, components, modals, validation, and tooling.
- Contributors: AGraber, ghost, seanny, Southclaws.
- The **SA-MP** and **open.mp** teams — for the platform.

## License

Released under the [MIT License](LICENSE).
