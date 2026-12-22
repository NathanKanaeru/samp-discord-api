# Getting Started

This page takes you from nothing to a running bot: create the Discord
application, build and install the plugin, configure `server.cfg` (every
key, with defaults), compile a minimal gamemode that answers a chat command
and a slash command, and verify each step. After that, the rest of the wiki
is reference: [[Channels]], [[Messages]], [[Slash Commands]],
[[Message Components]], [[Modals]], [[Interactions]], [[Extended API]],
[[Callbacks]], [[API Reference]], [[Troubleshooting]].

## 1. Create the Discord bot

1. At the [Discord Developer Portal](https://discord.com/developers/applications),
   create an application and add a **Bot** user. Copy the bot token — it is
   a secret; never commit it or paste it into a public gamemode.
2. Under **Bot → Privileged Gateway Intents**, enable the ones you need.
   The plugin's default intents mask requests all 21 intents, including
   these three, so either enable all three or set a narrower
   `discord_bot_intents` mask (section 3) — otherwise Discord closes the
   gateway with code **4014**:
   * **Server Members Intent** — member events + complete member cache.
   * **Message Content Intent** — reading user-typed message text
     (without it, `DCC_GetMessageContent` returns empty for most messages).
   * **Presence Intent** — member presence/status.
3. Invite the bot to your guild with at least the `bot` and
   `applications.commands` scopes and the *View Channels*,
   *Send Messages*, *Read Message History*, *Add Reactions*, and
   *Use Application Commands* permissions. Add whatever else your gamemode
   does (kick, ban, manage roles/channels, …) — a missing permission shows
   up later as a Discord `403` in the log, not at invite time.

## 2. Build and install the plugin

No publish/release of the current coverage work (574 natives / 83 forwards)
has been cut yet, so build from source. The authoritative recipe is
`docs/BUILDING.md` in the repository; the short version for Linux
(Debian/Ubuntu) is:

```bash
git clone --recursive https://github.com/NathanKanaeru/samp-discord-api
cd samp-discord-api
./setup-build.sh            # install deps + configure + build
# or, if the dependencies are already present:
./setup-build.sh --build --force-conan-openssl
```

Notes that save debugging time (all from `docs/BUILDING.md`):

* The plugin is **32-bit**: you need multilib C *and* C++
  (`gcc-multilib` + `g++-multilib`); without 32-bit libstdc++ the CMake
  configure step fails its compiler test.
* Dependencies come from Conan 1.x (Boost 1.79 header-only, fmt 7.1.3,
  OpenSSL 3.0.13). `setup-build.sh` installs Conan into a `.venv-build/`
  venv because Ubuntu 23.04+ rejects `pip install --user` (PEP 668).
* `--force-conan-openssl` uses the Conan OpenSSL x86 build; without it CMake
  looks for a system OpenSSL, which must be the i386 variant
  (`libssl-dev:i386`) — a 64-bit OpenSSL cannot link into a 32-bit plugin.
* Behind a TLS-intercepting proxy, Conan needs the proxy CA:
  `CONAN_CACERT_PATH=/path/to/ca-bundle.pem`.
* The first build compiles OpenSSL + fmt from Conan and takes a while
  (~12 minutes in the verified recipe); later builds reuse the Conan cache
  in `~/.conan` and are much faster.

Artifacts:

* `build/artifact/plugins/discord-connector.so` (ELF 32-bit;
  `discord-connector.dll` on Windows — the Windows build is not yet
  verified, see [[Home]])
* `build/artifact/pawno/include/discord-connector.inc`

Install them into your server:

1. Plugin binary → `plugins/` in the server directory.
2. `discord-connector.inc` → `pawno/include/` (next to `a_samp.inc`), so
   `#include <discord-connector>` resolves. Keep the `.inc` and the binary
   from the **same build** — the include declares all 574 natives.
3. Register the plugin in `server.cfg` (next section) and restart.

## 3. Configure `server.cfg`

Only the token is required; everything else has a default. This is the
complete set of keys the plugin reads:

```cfg
plugins discord-connector

discord_bot_token YOUR_BOT_TOKEN

# Optional (defaults shown):
# discord_bot_intents 53608447    ; all 21 intents (DCC_INTENT_ALL)
# discord_shard_id 0              ; one shard per server process
# discord_shard_count 1
# discord_gateway_compress 0      ; 1 = zlib-stream transport compression
# discord_auto_defer_commands 1   ; 0 = script owns the initial response
# discord_raw_gateway_events 0    ; 1 = DCC_OnRawGatewayEvent for every dispatch
# discord_expose_voice_token 0    ; 1 = real voice token in DCC_OnVoiceServerUpdate
```

| Key | Default | Meaning |
|---|---|---|
| `discord_bot_token` | — (required) | Discord bot token. |
| `discord_bot_intents` | `53608447` | Gateway intents bitmask. The default is all 21 intents including the three privileged ones; build a narrower mask from the `DCC_INTENT_*` defines in the include (see [[Constants]]). A negative or unparsable value falls back to the default. |
| `discord_shard_id` / `discord_shard_count` | `0` / `1` | Gateway sharding: one server process per shard id, every process with the same count (`0 <= id < count`, count 1–10000). An invalid combination logs an error and identifies unsharded `[0, 1]` — fix the config, that fallback can duplicate shard 0 across processes. |
| `discord_gateway_compress` | off | Opt-in zlib-stream transport compression (`&compress=zlib-stream` on the gateway URL). Default off, matching discord.js. |
| `discord_auto_defer_commands` | on | Application commands are automatically deferred (callback type 5) before your callback runs, so you answer by editing the original response / sending followups. Set `0` to own the initial response yourself — you must then answer within Discord's 3-second window (e.g. an ephemeral reply or a modal). Runtime override: `DCC_SetAutoDeferCommands` / `DCC_GetAutoDeferCommands`. |
| `discord_raw_gateway_events` | off | Fire `DCC_OnRawGatewayEvent(event[], payload[])` for **every** gateway dispatch, after the typed forward. `payload` is the dispatch `d` object as JSON, truncated to 64 KiB (a truncated payload is a JSON prefix, not valid JSON). |
| `discord_expose_voice_token` | off | Pass the real voice `token` to `DCC_OnVoiceServerUpdate`; by default that argument is `""`. Only enable it if your script actually connects to voice, and treat the token as a secret. |

Boolean keys accept `1`, `true`, `yes`, `on` (case-insensitive); anything
else is off.

How the config reader parses the file (worth knowing before you debug a
"token not found"):

* Each key must start at the **beginning of its line**, followed by a space
  and the value. The value is the **rest of the line** — so do not put an
  inline comment after the token, it would become part of the token.
* The **first** matching line wins; later duplicates are ignored.

### Environment variables and token fallbacks

Environment variables take precedence over `server.cfg` (useful for CI /
Docker / systemd, where you do not want secrets in a file):

| Variable | Overrides |
|---|---|
| `DCC_BOT_TOKEN` | `discord_bot_token` |
| `DCC_BOT_INTENTS` | `discord_bot_intents` |

The token is searched in this order, first hit wins:

1. `DCC_BOT_TOKEN` environment variable,
2. `SAMP_DISCORD_BOT_TOKEN` environment variable (**deprecated**, logs a
   warning; migrate to `DCC_BOT_TOKEN`),
3. `discord_bot_token` in `server.cfg`,
4. `"discord_bot_token"` string in a `config.json` next to the server,
5. a `dc-token.cfg` file next to the server (a `discord_bot_token <value>`
   line, or just the token on its own line).

If none is found, the plugin refuses to load and logs
`bot token not specified in environment variable or server config.`

## 4. A minimal gamemode

This gamemode does three things: announces itself in `#general`, answers
`!ping` in chat, and registers a guild slash command `/players` with one
optional boolean option. Replace the guild id with your own (right-click
the guild icon in Discord with Developer Mode on → Copy Server ID).
Guild-scoped commands appear instantly; global commands (omit the guild)
can take up to an hour to propagate the first time.

```pawn
#include <a_samp>
#include <discord-connector>

#define GUILD_ID "123456789012345678"

main() { print("Discord-connected gamemode"); }

public OnGameModeInit()
{
    SetGameModeText("Discord-connected RP");

    new DCC_Channel:ch = DCC_FindChannelByName("general");
    if (ch != DCC_INVALID_CHANNEL)
        DCC_SendChannelMessage(ch, "Server is online.");

    // Register /players in one guild.
    // IMPORTANT ORDER: add every option FIRST, then create the command.
    // DCC_AddCommandOption queues options for the next DCC_CreateCommand
    // call, so options added after creation would land on the *next*
    // command you register instead of this one.
    DCC_AddCommandOption("detailed", "Show the player count in detail",
                         DCC_OPTION_BOOLEAN, false);
    DCC_CreateCommand("players", "Show how many players are online",
                      "OnPlayersCommand", true,
                      DCC_FindGuildById(GUILD_ID));
    return 1;
}

// Chat command: needs the Message Content Intent to see "!ping".
public DCC_OnMessageCreate(DCC_Message:message)
{
    new DCC_User:author;
    DCC_GetMessageAuthor(message, author);
    new bool:is_bot;
    DCC_IsUserBot(author, is_bot);
    if (is_bot)
        return 1;   // ignore bots, including ourselves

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

// Slash command callback named in DCC_CreateCommand above.
forward OnPlayersCommand(DCC_Interaction:interaction, DCC_User:user);
public OnPlayersCommand(DCC_Interaction:interaction, DCC_User:user)
{
    #pragma unused user
    new bool:detailed = false;
    new option_count;
    DCC_GetInteractionOptionCount(interaction, option_count);
    for (new i = 0; i < option_count; i++)
    {
        new path[32], value[32], DCC_CommandOptionType:type;
        DCC_GetInteractionOption(interaction, i, path, value, type);
        if (!strcmp(path, "detailed"))
            detailed = (value[0] == '1' || !strcmp(value, "true", true));
    }

    new reply[128];
    if (detailed)
        format(reply, sizeof reply, "Players online: %d / %d",
               GetPlayerPoolSize() + 1, GetMaxPlayers());
    else
        format(reply, sizeof reply, "%d player(s) online.",
               GetPlayerPoolSize() + 1);
    DCC_SendInteractionMessage(interaction, reply);
}
```

Things to notice:

* **Option order matters.** `DCC_AddCommandOption(name, description, type,
  required, parent_option = 0)` queues an option; the next
  `DCC_CreateCommand(name, description, callback, allow_everyone = true,
  guild = DCC_INVALID_GUILD)` consumes the whole queue. So the pattern is
  always: add all options for command A, create A, add all options for
  command B, create B. Never interleave.
* `DCC_FindChannelByName` / `DCC_FindGuildById` read the plugin's cache,
  which is filled during plugin load, before `OnGameModeInit`. Always
  check handles against `DCC_INVALID_CHANNEL` / `DCC_INVALID_GUILD` /
  `DCC_INVALID_USER` / `DCC_INVALID_ROLE` before use.
* With the default `discord_auto_defer_commands 1`, the interaction is
  already deferred when your callback runs and
  `DCC_SendInteractionMessage` answers through that defer. See
  [[Interactions]] for ephemeral replies, followups, and the
  auto-defer-off flow.
* Option values arrive as strings (`path` is the option path, e.g.
  `"detailed"` or `"sub.option"`); convert with `strval` / `floatstr` as
  needed. Typed option kinds are the `DCC_OPTION_*` constants — see
  [[Slash Commands]] and [[Constants]].

Compile with `pawncc` (the `.inc` from the same build must be on the
include path) and put the `.amx` in `gamemodes/` as usual.

## 5. Verify it works

Work through this list in order; each step isolates one layer:

1. **Plugin loads.** Server log shows the banner ending in
   `Status: Successfully loaded and ready!`. If you instead get
   `bot token not specified in environment variable or server config.`,
   re-check section 3 (key at line start, no inline comment after the
   token, environment variable actually exported to the server process).
   A `timeout while initializing data.` line means the gateway/REST
   bootstrap did not finish in time; the plugin keeps retrying in the
   background — check network access to `discord.com:443` and the gateway,
   and read `dc-connector.log` next to the server binary.
2. **Gateway connects.** No repeated disconnect/reconnect lines in
   `dc-connector.log`. Close code **4014** = a privileged intent is
   requested in the mask but not enabled in the Developer Portal.
3. **Cache is populated.** `Server is online.` appears in `#general`. If
   not, the channel name does not match (lookup is by exact name, first
   match across guilds — prefer `DCC_FindChannelById`), or the bot cannot
   see that channel (permissions).
4. **Chat round-trip.** Type `!ping` in a channel the bot can read; expect
   `pong!`. Silence usually means the Message Content Intent is off, so
   the content arrives empty.
5. **Slash command.** `/players` shows up in the guild (guild commands are
   instant) and answers. If it is missing, check `dc-connector.log` for a
   `WARNING` with Discord's `400` body — payloads are validated locally
   and Discord's rejection reason is logged, not swallowed.
6. **Logs stay clean.** `WARNING` lines in the server log /
   `dc-connector.log` name the failing native and Discord's error body;
   [[Troubleshooting]] maps the common ones to fixes.

## 6. Next patterns

* **Embeds** — `DCC_CreateEmbed(title, description, url, timestamp, color,
  …)`, `DCC_AddEmbedField(embed, name, value, inline)`, then
  `DCC_SendChannelEmbedMessage(channel, embed)`. See [[Embeds]].
* **Buttons / select menus** — build components, put them in an action row
  (`DCC_CreateActionRow`, `DCC_AddComponentToActionRow`), send with
  `DCC_SendChannelMessageEx(channel, message, embed, rows, rows_size)`,
  handle clicks in `DCC_OnInteraction`. See [[Message Components]].
* **Modals** — `DCC_CreateModal(title, custom_id)`,
  `DCC_AddModalInput(…)`, show with `DCC_SendInteractionModal`, read the
  submission with `DCC_GetModalInputValue`. See [[Modals]].
* **Everything else in the Discord API** — typed REST natives by snowflake
  id with `(status, body[], …)` callbacks, the generic
  `DCC_SendRestRequest` + `DCC_Json*` escape hatch, and CDN URL builders:
  [[Extended API]].
* **Events** — all 83 forwards, including `DCC_OnReady`,
  `DCC_OnInteractionCreate` (fires for every interaction type before the
  specific forward), and the opt-in `DCC_OnRawGatewayEvent`:
  [[Callbacks]].
