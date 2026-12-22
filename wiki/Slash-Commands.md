# Slash Commands

Slash commands are how modern Discord clients invoke bots. They appear in the auto-complete menu, validate parameters before delivery, and route to a single Pawn callback per command.

* [Lifecycle and scope](#lifecycle-and-scope)
* [Registering a command](#registering-a-command)
* [Adding options](#adding-options)
* [Sub-commands and groups](#sub-commands-and-groups)
* [Receiving the interaction](#receiving-the-interaction)
* [Reading typed options](#reading-typed-options)
* [Mentions inside string options](#mentions-inside-string-options)
* [Replying to the command](#replying-to-the-command)
* [Deleting a command](#deleting-a-command)
* [Reference](#reference)

## Lifecycle and scope

A slash command can be **global** or **guild-scoped**:

* **Guild-scoped** — appears only in the specified guild, updates instantly. Best for development and per-server features.
* **Global** — appears in every guild the bot is in, but Discord may take up to one hour to propagate the first time.

Pass `DCC_INVALID_GUILD` (or omit the argument) for global, or a real `DCC_Guild:` for guild-scoped.

## Registering a command

```pawn
public OnGameModeInit()
{
    new DCC_Guild:guild = DCC_FindGuildById("123456789012345678");

    // 1) Queue the options FIRST (see "Adding options" below).
    DCC_AddCommandOption("playerid", "Target player ID", DCC_OPTION_INTEGER, true);
    DCC_AddCommandOption("reason",   "Reason",           DCC_OPTION_STRING,  false);

    // 2) Create LAST: this consumes the pending options and registers
    //    the command with Discord immediately.
    DCC_CreateCommand(
        "kick",                            // name (max 32 chars, lowercase, [a-z0-9_-])
        "Kick a player",                   // description (see size note below)
        "OnSlashKick",                     // Pawn callback for this command
        true,                              // allow_everyone — false = hide from non-admins
        guild);                            // omit / DCC_INVALID_GUILD = global

    return 1;
}
```

The fourth argument (`allow_everyone`) is only meaningful for guild-scoped commands. Setting it to `false` requires the user to have administrator permission to see the command (it sends `default_member_permissions: "0"`).

> Size note: the handle-based `DCC_CreateCommand` description parameter is `DCC_COMMAND_DESCRIPTION_SIZE` (32+1 cells) in the `.inc`, well under Discord's 100-char limit. For longer descriptions — and for choices, autocomplete, channel-type filters, min/max, localizations, contexts, integration types, `default_member_permissions`, nsfw, and user/message context commands — register through the JSON natives (`DCC_CreateApplicationCommand`, see below).

## Adding options

```pawn
DCC_AddCommandOption("playerid",  "Target player ID", DCC_OPTION_INTEGER, true);
DCC_AddCommandOption("reason",    "Reason",           DCC_OPTION_STRING,  false);
```

Options must be added **before** `DCC_CreateCommand`: `DCC_AddCommandOption` queues pending options and the next `DCC_CreateCommand` consumes them and registers the command with Discord immediately. Options added after `DCC_CreateCommand` would leak into the *next* command created. Add required options before optional ones (Discord rejects required-after-optional).

### Option types

```pawn
enum DCC_CommandOptionType
{
    DCC_OPTION_SUB_COMMAND       = 1,
    DCC_OPTION_SUB_COMMAND_GROUP = 2,
    DCC_OPTION_STRING            = 3,
    DCC_OPTION_INTEGER           = 4,
    DCC_OPTION_BOOLEAN           = 5,
    DCC_OPTION_USER              = 6,
    DCC_OPTION_CHANNEL           = 7,
    DCC_OPTION_ROLE              = 8,
    DCC_OPTION_MENTIONABLE       = 9,   // user or role picker
    DCC_OPTION_NUMBER            = 10,  // floating point
    DCC_OPTION_ATTACHMENT        = 11   // file attachment (value = attachment id)
};
```

For `OPTION_USER`, `OPTION_CHANNEL`, `OPTION_ROLE`, `OPTION_MENTIONABLE`: Discord renders a picker UI and delivers the selected snowflake as the option value. `OPTION_NUMBER` delivers a decimal string (parse with `floatstr`), `OPTION_ATTACHMENT` the attachment snowflake (resolve it via `DCC_GetInteractionResolved(interaction, "attachment", id, ...)`).

Options are registered in the order you add them, and Discord requires required options before optional ones — the connector preserves insertion order, so add them in display order.

## Sub-commands and groups

Discord groups commands into a 2-level tree at most:

```
/admin player kick playerid:42 reason:Spamming
^^^^^ ^^^^^^^ ^^^^ ^^^^^^^^^^^^^^^^^^^^^^^^^^^^
 root   group  sub  options
```

Build it like this:

```pawn
// Group: admin player ...
new DCC_Option:player_group = DCC_AddCommandOption(
    "player", "Player management",
    DCC_OPTION_SUB_COMMAND_GROUP, false);

// Sub-command: admin player kick ...
new DCC_Option:kick_sub = DCC_AddCommandOption(
    "kick", "Kick a player",
    DCC_OPTION_SUB_COMMAND, false, player_group);

// Options of the kick sub-command
DCC_AddCommandOption("playerid", "Target ID", DCC_OPTION_INTEGER, true,  kick_sub);
DCC_AddCommandOption("reason",   "Reason",    DCC_OPTION_STRING,  false, kick_sub);

// Create last: consumes the pending options above.
new DCC_Command:cmd = DCC_CreateCommand("admin",
    "Admin commands", "OnAdminCommand", true, guild);
```

Pass the parent `DCC_Option:` as the fifth argument when nesting.

## Receiving the interaction

Each command routes to **two** places when invoked, generic first:

1. `DCC_OnInteractionCreate(interaction, user, type, command_name)` — fires for every interaction type before the specific forward. Commands created through the JSON natives have no cached callback, so this generic forward is the only place they arrive.
2. The dedicated callback you specified in `DCC_CreateCommand` (e.g. `OnSlashKick`), when the command is cached.

(`DCC_OnInteraction` is for component and modal-submit interactions, not commands.) Respond in only one place. The interaction handle stays valid for 15 minutes.

You will usually use the dedicated callback because it carries the typed parameters in a clean way:

```pawn
forward OnSlashKick(DCC_Interaction:interaction, DCC_User:user);
public  OnSlashKick(DCC_Interaction:interaction, DCC_User:user)
{
    // user is the Discord user who ran the command.
    DCC_SendInteractionMessage(interaction, "Kicking…");
}
```

## Reading typed options

`DCC_GetInteractionOption` walks the option tree as a flat list, exposing the *full path* (e.g. `player.kick.reason`) and the value as a string:

```pawn
public OnAdminCommand(DCC_Interaction:interaction, DCC_User:user)
{
    new option_count;
    DCC_GetInteractionOptionCount(interaction, option_count);

    new path[64], value[256];
    new DCC_CommandOptionType:type;
    new playerid = -1, reason[128];

    for (new i = 0; i < option_count; i++)
    {
        DCC_GetInteractionOption(interaction, i, path, value, type);

        if (!strcmp(path, "player.kick.playerid"))
            playerid = strval(value);
        else if (!strcmp(path, "player.kick.reason"))
            strcat(reason, value, sizeof reason);
    }
    /* ... */
}
```

For a `DCC_OPTION_USER` option, `value` is the user's snowflake (you can pass it to `DCC_FindUserById`). Same for `DCC_OPTION_CHANNEL` and `DCC_OPTION_ROLE`.

## Mentions inside string options

When a user passes a `<@!user_id>` mention inside a `DCC_OPTION_STRING`, the connector parses it and exposes the mentioned users via:

```pawn
new mention_count;
DCC_GetInteractionMentionCount(interaction, mention_count);

for (new i = 0; i < mention_count; i++)
{
    new DCC_User:u;
    DCC_GetInteractionMention(interaction, i, u);
}
```

You can also retrieve the channel and guild context of the interaction:

```pawn
new DCC_Channel:ch;
new DCC_Guild  :guild;
DCC_GetInteractionChannel(interaction, ch);
DCC_GetInteractionGuild  (interaction, guild);

new content[256];
DCC_GetInteractionContent(interaction, content);   // first option value, fallback to name
```

## Replying to the command

```pawn
// Plain text (second argument: ephemeral = only the invoking user sees it)
DCC_SendInteractionMessage(interaction, "Kicked.", true);

// Embed
new DCC_Embed:e = DCC_CreateEmbed("Kick result", "Player removed", "", "", 0xED4245);
DCC_SendInteractionEmbed(interaction, e, "", true);

// Pop-up modal (cannot be combined with the responses above)
DCC_SendInteractionModal(interaction, my_modal);
```

By default application commands are auto-deferred before your callback
runs (`discord_auto_defer_commands` on), so the first send above edits
the "bot is thinking…" placeholder and may take longer than Discord's
3-second initial-response window — but an auto-deferred command cannot
answer ephemerally or open a modal first. Disable the defer
(`discord_auto_defer_commands 0` or `DCC_SetAutoDeferCommands(false)`)
to choose the initial response yourself; you then own the 3-second
deadline. Followups and original-response edits work for 15 minutes —
see [[Interactions]].

## Deleting a command

```pawn
DCC_DeleteCommand(cmd);   // removes from Discord and frees the handle
```

## Reference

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

// receive
DCC_GetInteractionOptionCount (DCC_Interaction:i, &option_count);
DCC_GetInteractionOption      (DCC_Interaction:i, offset,
                               path[], value[],
                               &DCC_CommandOptionType:type,
                               path_size = sizeof path,
                               value_size = sizeof value);
DCC_GetInteractionMentionCount(DCC_Interaction:i, &mention_count);
DCC_GetInteractionMention     (DCC_Interaction:i, offset, &DCC_User:user);
DCC_GetInteractionContent     (DCC_Interaction:i, dest[], max_size = sizeof dest);
DCC_GetInteractionChannel     (DCC_Interaction:i, &DCC_Channel:channel);
DCC_GetInteractionGuild       (DCC_Interaction:i, &DCC_Guild:guild);

// respond
DCC_SendInteractionMessage(DCC_Interaction:i, const message[] = "", bool:ephemeral = false);
DCC_SendInteractionEmbed  (DCC_Interaction:i, DCC_Embed:embed, const message[] = "", bool:ephemeral = false);
DCC_SendInteractionModal  (DCC_Interaction:i, DCC_Modal:modal);
```

## Extended (typed REST) natives

Beyond the handle-based registration above, typed natives manage
application commands over REST by snowflake (`guild_id ""` = global
scope). The command object is full Discord JSON, so this is the path for
user/message context commands (`DCC_COMMAND_TYPE_USER` /
`DCC_COMMAND_TYPE_MESSAGE`; chat-input is `DCC_COMMAND_TYPE_CHAT_INPUT`),
choices, `"autocomplete":true` options, channel-type filters, min/max,
localizations, contexts, integration types,
`default_member_permissions`, and nsfw:

```pawn
native bool:DCC_FetchApplicationCommands(const guild_id[] = "", bool:with_localizations = false, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CreateApplicationCommand(const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_FetchApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EditApplicationCommand(const command_id[], const command_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteApplicationCommand(const command_id[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
// PUT a JSON array replacing the ENTIRE scope: commands missing from the
// array are deleted on Discord ("[]" deletes all). The cached DCC_Command
// list is not refreshed by this call.
native bool:DCC_BulkOverwriteApplicationCommands(const commands_json[], const guild_id[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
```

JSON-registered commands bind no Pawn callback and no cached
`DCC_Command`; their interactions arrive through the generic
`DCC_OnInteractionCreate` forward (and `DCC_OnAutocomplete` for
autocomplete options — answer with `DCC_SendInteractionAutocomplete`,
building choices with `DCC_BuildAutocompleteChoice` /
`DCC_BuildAutocompleteChoiceInt`). See [[Interactions]].

Command permissions: fetch with `DCC_FetchGuildCommandPermissions` /
`DCC_FetchApplicationCommandPermissions`; edit per command with the
bearer-token `DCC_ModifyApplicationCommandPermissionsEx` (user OAuth2
token with `applications.commands.permissions.update`, supplied by the
gamemode, never logged/stored).

> **Deprecated:** bulk command-permission edits are dead — Discord
> disabled the batch `PUT .../commands/permissions` endpoint (405,
> verified live 2026-12-22). `DCC_BulkEditGuildCommandPermissions` and
> `DCC_ModifyGuildApplicationCommandPermissionsEx` will fail; edit
> permissions per command instead.
