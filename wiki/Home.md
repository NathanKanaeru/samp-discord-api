# Welcome to samp-discord-api

[`NathanKanaeru/samp-discord-api`](https://github.com/NathanKanaeru/samp-discord-api)
is a SA-MP / open.mp plugin that bridges your game server with the Discord
API v10. It keeps a persistent gateway connection so your gamemode can react
to Discord events, and a REST client so it can send messages, build
interactive UIs, manage guilds and members, and run slash commands — all
from Pawn.

There are two layers, and both are first-class:

* **Handle-based natives** — cached `DCC_Channel:` / `DCC_Guild:` /
  `DCC_User:` / `DCC_Role:` / `DCC_Message:` objects with simple getters and
  setters. This is the layer most gamemodes use day to day.
* **Typed REST natives** — snowflake-id-addressed natives for the rest of
  the Discord v10 surface (threads, stage instances, audit log, AutoMod,
  webhooks, lobbies, application management, …), plus a generic
  REST + JSON escape hatch. See [[Extended API]].

## Key numbers

| | |
|---|---|
| Pawn natives | **574** declarations in `discord-connector.inc` |
| Pawn forwards | **83** |
| Discord API v10 ledger | **349 / 349** target items covered (REST endpoints, gateway dispatch/send/receive, intents); 16 further items are explicitly out of scope (N/A). See `docs/API-COVERAGE.md` in the repository. |
| Live QA | **22 December 2026**, real testing bot in a testing guild, open.mp 1.6.7 (Linux x86) under qemu-i386: final run **549 PASS / 0 FAIL / 128 SKIP**; per ledger item **229 LULUS / 0 GAGAL / 120 TIDAK-BISA-DIUJI**, each untested item with its reason in `docs/QA-RESULTS.md`. |

### Honest limits

Read the numbers above with these boundaries; they are part of the claim,
not fine print:

* 120 of the 349 ledger items could not be exercised in the QA environment
  (they need a user OAuth2 token, production SKU/entitlement state, or a
  destructive action outside the testing guild). They are implemented and
  ledger-covered, but **not live-verified**; each one is listed with its
  reason in `docs/QA-RESULTS.md`.
* **Voice audio transport is out of scope.** Voice *state* events and
  voice-channel management are covered; joining a voice channel and
  sending/receiving audio (voice gateway, UDP/RTP, Opus, DAVE) is not.
* Signed CDN attachment URLs cannot be minted locally (the `ex`/`is`/`hm`
  parameters pass through the CDN builders, they are not generated).
* A few endpoints only accept a **user OAuth2 bearer token** (lobby `*Ex`
  variants, application-command permission PUTs). Those natives take the
  token from your gamemode; the plugin does not run an OAuth2 flow or
  refresh tokens for you.
* The QA build was Linux. The **Windows build is not yet verified**, and no
  publish/release of this coverage work has been cut yet — build from
  source ([[Getting Started]]) until a release exists.
* JSON application-command natives (`DCC_CreateApplicationCommand` and
  friends) manage the Discord side only; they do not bind a Pawn callback
  or refresh the cached command list. Use `DCC_CreateCommand` for commands
  your gamemode handles (see [[Slash Commands]]).

## Documentation map

* [[Getting Started]] — build/install, full `server.cfg` reference, a
  minimal working gamemode, and verification steps.
* [[Extended API]] — typed REST domains, generic REST/JSON, bearer-token
  natives, CDN builders, extra `server.cfg` keys.
* **Discord objects**
  * [[Channels]] — find / create / edit / delete channels, threads, stage
    instances, permission overwrites.
  * [[Messages]] — post, edit, cache, and listen to messages.
  * [[Users]] — user identity, current-user natives, DMs, presence.
  * [[Roles]] — inspect, create, and update roles; permission helpers.
  * [[Guilds]] — guilds, members, bans, moderation, audit log, templates.
  * [[Bot]] — the bot user itself: presence, activity, nickname, typing,
    application and gateway natives.
  * [[Emojis and Reactions]] — emoji, stickers, soundboard, reactions.
  * [[Embeds]] — build rich embeds with fields, footer, thumbnail, image.
* **Interactivity**
  * [[Slash Commands]] — register `/commands` with typed options and
    sub-commands.
  * [[Message Components]] — buttons and select menus.
  * [[Modals]] — pop-up forms with text inputs, select menus, file uploads.
  * [[Interactions]] — read and respond to every kind of interaction event.
* **Reference**
  * [[Callbacks]] — every `forward` the plugin can fire.
  * [[Constants]] — enums and `#define`s exported by the include file.
  * [[API Reference]] — every native, grouped by topic, with signatures.
  * [[Troubleshooting]] — diagnose silent failures and Discord 4xx errors.

## Requirements

* **Server** — SA-MP 0.3.7 R2/R3 or open.mp.
* **Architecture** — 32-bit (i386 / x86) plugin matching the server runtime.
* **Discord bot** — created at the
  [Discord Developer Portal](https://discord.com/developers/applications).
  The default intents mask is *all 21 intents* (`53608447`, `DCC_INTENT_ALL`),
  which includes the three privileged intents. Either enable them in the
  portal or set a narrower mask (see [[Getting Started]]), otherwise
  Discord closes the gateway with code 4014:
  * **Server Members Intent** — member add/update/remove events and a
    complete member cache.
  * **Message Content Intent** — reading user-typed message text.
  * **Presence Intent** — member presence/status.

## Installing (short version)

No release of this coverage work has been published yet, so build from
source — the full walkthrough, including every `server.cfg` key, is in
[[Getting Started]]:

```bash
git clone --recursive https://github.com/NathanKanaeru/samp-discord-api
cd samp-discord-api
./setup-build.sh        # deps + configure + build (Linux)
```

Then copy `build/artifact/plugins/discord-connector.so` (`.dll` on Windows)
into your server's `plugins/`, `build/artifact/pawno/include/discord-connector.inc`
into `pawno/include/`, and configure `server.cfg`:

```cfg
plugins discord-connector
discord_bot_token YOUR_BOT_TOKEN
```

On a successful start the server log shows the banner ending in
`Status: Successfully loaded and ready!`. If instead you see
`bot token not specified in environment variable or server config.`, the
token was not found — [[Getting Started]] lists every place the plugin
looks for it, in order.

Invite the bot with at least the `bot` and `applications.commands` scopes
and the *View Channels*, *Send Messages*, *Read Message History*,
*Add Reactions*, and *Use Application Commands* permissions, plus whatever
else your gamemode actually does (kick, ban, manage roles/channels, …).

## A 30-second sanity check

```pawn
#include <a_samp>
#include <discord-connector>

public OnGameModeInit()
{
    SetGameModeText("Discord-connected RP");
    new DCC_Channel:ch = DCC_FindChannelByName("general");
    if (ch != DCC_INVALID_CHANNEL)
        DCC_SendChannelMessage(ch, "Server is online.");
    return 1;
}

public DCC_OnMessageCreate(DCC_Message:message)
{
    new DCC_User:author;
    DCC_GetMessageAuthor(message, author);
    new bool:is_bot;
    DCC_IsUserBot(author, is_bot);
    if (is_bot)
        return 1;   // never react to bots, including ourselves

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
```

If `Server is online.` appears in `#general` and `!ping` answers with
`pong!`, the plugin is wired up correctly. (Reading `!ping` needs the
Message Content Intent.) From there, [[Getting Started]] walks through
slash commands, buttons, and modals, or pick the topic you need from the
documentation map above.
