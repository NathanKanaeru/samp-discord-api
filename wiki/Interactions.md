# Interactions

An *interaction* is a single user action that originates inside Discord and lands in your gamemode: a slash command run, a button click, a select-menu pick, an autocomplete request, or a modal submission. Every interaction comes with a `DCC_Interaction:` handle that lets you read the data the user sent and respond. The handle (and the interaction token, which never reaches Pawn and is never logged) stays valid for **15 minutes** after delivery — the registry keeps at most 512 interactions and evicts the oldest under spam — so response and followup natives also work later from a timer or a REST callback if you pass the handle along (e.g. through the callback `format`, `"d"`).

This page is the cookbook for everything you can do with that handle.

* [Interaction types](#interaction-types)
* [Forwards: generic first, then specific](#forwards-generic-first-then-specific)
* [Autocomplete](#autocomplete)
* [Reading the context](#reading-the-context) — channel, guild, content.
* [Reading slash command options](#reading-slash-command-options)
* [Reading select menu picks (in messages)](#reading-select-menu-picks-in-messages)
* [Reading modal submissions](#reading-modal-submissions)
* [Responding](#responding) — text, embed, modal, components.
* [Reference](#reference)

## Interaction types

```pawn
enum DCC_InteractionType
{
    DCC_INTERACTION_COMMAND      = 2,   // a slash command
    DCC_INTERACTION_COMPONENT    = 3,   // a button click or a select menu pick
    DCC_INTERACTION_MODAL_SUBMIT = 5    // a modal was submitted
};
// Additive defines for the remaining Discord types:
#define DCC_INTERACTION_PING         (1)   // HTTP interactions only; not delivered
#define DCC_INTERACTION_AUTOCOMPLETE (4)   // option autocomplete request
```

## Forwards: generic first, then specific

Every interaction (types 2/3/4/5) fires the generic forward **first**,
then its type-specific one:

```pawn
forward DCC_OnInteractionCreate(DCC_Interaction:interaction, DCC_User:user,
                                type, const command_name[]);
```

`command_name` holds the command name for types 2/4 and the `custom_id`
for types 3/5. This is also how commands created through the typed JSON
natives (`DCC_CreateApplicationCommand`, `DCC_BulkOverwriteApplicationCommands`)
reach Pawn: they have no cached `DCC_Command`/callback, so without the
generic forward the interaction would be lost. If you implement both the
generic and a specific forward you receive both, generic first — respond
in only one of them.

| Type | Specific forward |
|---|---|
| 2 command | the callback named in `DCC_CreateCommand` (if the command is cached) |
| 3 component | `DCC_OnInteraction` |
| 4 autocomplete | `DCC_OnAutocomplete` |
| 5 modal submit | `DCC_OnInteraction` |

## The OnInteraction forward (components and modal submits)

```pawn
forward DCC_OnInteractionCreate(DCC_Interaction:interaction, DCC_User:user,
                                type, const command_name[]); // generic, fires first
forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                          DCC_InteractionType:type, const custom_id[]);
forward DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user,
                           const command_name[]);
forward DCC_OnApplicationCommandPermissionsUpdate(const command_id[],
                          const guild_id[], const permissions_json[]);
```

* `interaction` — handle for reading data and responding.
* `user` — the Discord user who triggered the interaction.
* `type` — see the enum above.
* `custom_id` — the id you assigned when creating the button / select menu / modal. For slash commands it is the command name.

Switch on `type` first, then on `custom_id`:

```pawn
public DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                         DCC_InteractionType:type, const custom_id[])
{
    switch (type)
    {
        case DCC_INTERACTION_COMPONENT:    HandleComponent(interaction, user, custom_id);
        case DCC_INTERACTION_MODAL_SUBMIT: HandleModalSubmit(interaction, user, custom_id);
        case DCC_INTERACTION_COMMAND:      /* usually goes via the command callback */;
    }
    return 1;
}
```

## Autocomplete

Options marked `"autocomplete":true` (only expressible through the JSON
command natives — see [[Slash Commands]]) fire:

```pawn
forward DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user,
                           const command_name[]);

public DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user,
                          const command_name[])
{
    new path[64], partial[128];
    new DCC_CommandOptionType:type;
    DCC_GetInteractionFocusedOption(interaction, path, partial, type);

    // Build up to 25 choices without hand-escaping JSON:
    new choice[256], choices[1024] = "[";
    DCC_BuildAutocompleteChoice("Los Santos", "ls", choice);
    strcat(choices, choice); strcat(choices, "]");
    // or DCC_BuildAutocompleteChoiceInt(name, value, dest) for integers
    DCC_SendInteractionAutocomplete(interaction, choices);
    return 1;
}
```

Answer inside the forward — Discord's window is 3 seconds and no
automatic defer is sent for autocomplete. Every option (focused or not)
is also readable via `DCC_GetInteractionOption`.

## Reading the context

Every interaction exposes its origin:

```pawn
new DCC_Channel:ch;
new DCC_Guild  :guild;
new content[256];

DCC_GetInteractionChannel(interaction, ch);
DCC_GetInteractionGuild  (interaction, guild);
DCC_GetInteractionContent(interaction, content);  // first option value (commands)
```

`DCC_GetInteractionGuild` returns `DCC_INVALID_GUILD` for DM interactions.

More context getters:

```pawn
native bool:DCC_GetInteractionType(DCC_Interaction:interaction, &DCC_InteractionType:type);
native bool:DCC_GetInteractionId(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
native bool:DCC_GetInteractionLocale(DCC_Interaction:interaction, locale[], guild_locale[], locale_size = sizeof locale, guild_locale_size = sizeof guild_locale);
native bool:DCC_GetInteractionResolved(DCC_Interaction:interaction, const kind[], const id[], dest[], max_size = sizeof dest);
native bool:DCC_GetInteractionEntitlements(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
native bool:DCC_GetInteractionAuthorizingOwners(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
// Raw "data" object exactly as Discord sent it (token never included),
// cached for the 15-minute lifetime; false when absent, over the 64 KiB
// cache cap, or dest is too small (never truncated — size dest generously).
native bool:DCC_GetInteractionDataJson(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
native bool:DCC_GetInteractionCommandJson(DCC_Interaction:interaction, dest[], max_size = sizeof dest); // types 2/4 only
```

`DCC_GetInteractionResolved` kinds are `"user"`, `"member"`, `"role"`,
`"channel"`, `"message"`, `"attachment"`. Entitlements/authorizing
owners come back as JSON text (`"[]"` / `"{}"` when absent).

## Reading slash command options

```pawn
new opt_count;
DCC_GetInteractionOptionCount(interaction, opt_count);

new path[64], value[256];
new DCC_CommandOptionType:type;

for (new i = 0; i < opt_count; i++)
{
    DCC_GetInteractionOption(interaction, i, path, value, type);
    printf("[option %d] %s = %s (type %d)", i, path, value, _:type);
}
```

`path` is the dotted path through any sub-command groups (e.g. `player.kick.reason`). For `OPTION_USER` / `OPTION_CHANNEL` / `OPTION_ROLE`, `value` is the snowflake of the picked entity — feed it to `DCC_FindUserById` / `DCC_FindChannelById` / `DCC_FindRoleById`.

Mentions inside string options:

```pawn
new mention_count;
DCC_GetInteractionMentionCount(interaction, mention_count);
for (new i = 0; i < mention_count; i++)
{
    new DCC_User:u;
    DCC_GetInteractionMention(interaction, i, u);
}
```

See [[Slash Commands]] for the full registration / option-tree story.

## Reading select menu picks (in messages)

When a user picks one or more entries from a message-bound select menu, `DCC_OnInteraction` fires with `type == DCC_INTERACTION_COMPONENT` and `custom_id` set to the menu id.

```pawn
new count;
DCC_GetInteractionMenuCount(interaction, count);

new value[64];
for (new i = 0; i < count; i++)
{
    DCC_GetInteractionMenuValue(interaction, i, value);
    printf("picked: %s", value);
}
```

For a `STRING_SELECT`, `value` is the per-option `value` you passed to `DCC_AddSelectMenuOption`.
For `USER_SELECT` / `ROLE_SELECT` / `MENTION_SELECT` / `CHANNEL_SELECT`, `value` is the snowflake of the picked entity.

## Reading modal submissions

Modal submissions arrive as `type == DCC_INTERACTION_MODAL_SUBMIT`. Use the field-specific natives keyed by the `custom_id` you set when building the modal:

```pawn
// Text input
new bio[2001];
DCC_GetModalInputValue(interaction, "biography", bio);

// Select menu inside the modal (1 or more values)
new pick_count, pick[64];
DCC_GetModalSelectCount(interaction, "rank_pref", pick_count);
if (pick_count > 0)
    DCC_GetModalSelectValue(interaction, "rank_pref", 0, pick);

// File upload (1 or more attachments)
new attach_count;
DCC_GetModalAttachmentCount(interaction, "proof", attach_count);
for (new i = 0; i < attach_count; i++)
{
    new id[DCC_ID_SIZE], url[256];
    DCC_GetModalAttachmentId (interaction, "proof", i, id);
    DCC_GetModalAttachmentUrl(interaction, "proof", i, url);
}
```

The connector walks both V1 (Action Row > Text Input) and V2 (Label > component) payload shapes, so the same call works regardless of how the modal was built.

## Responding

The **initial** response must reach Discord within 3 seconds. By
default (`discord_auto_defer_commands` on) application commands are
auto-deferred (callback type 5, "bot is thinking…") before your callback
runs, so your first `DCC_SendInteractionMessage`/`Embed` edits that
deferred message and you may take longer than 3 seconds. The trade-off:
an auto-deferred command cannot answer ephemerally or open a modal as its
first response. Disable the defer with `discord_auto_defer_commands 0`
in `server.cfg` or `DCC_SetAutoDeferCommands(false)` (read it back with
`DCC_GetAutoDeferCommands()`); your script then owns the 3-second
deadline. Component and modal-submit interactions are never auto-deferred.

There are three mutually exclusive handle-based ways to respond:

```pawn
// 1. Plain text
DCC_SendInteractionMessage(interaction, "Done.");

// 2. Embed
DCC_SendInteractionEmbed(interaction, my_embed);
DCC_SendInteractionEmbed(interaction, my_embed, "Optional text on top.");

// 3. Modal — only allowed for COMMAND (auto-defer off) or COMPONENT types
DCC_SendInteractionModal(interaction, my_modal);
```

Typed initial-response natives give full payload control (refused when
an initial response is already queued, including the auto-defer):

```pawn
native bool:DCC_CreateInteractionResponse(DCC_Interaction:interaction, response_type, const data_json[] = "", bool:with_response = false, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeferInteractionResponse(DCC_Interaction:interaction, bool:ephemeral = false, const callback[] = "", const format[] = "", {Float, _}:...); // type 5
native bool:DCC_DeferInteractionUpdate(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);   // type 6, ack component
native bool:DCC_UpdateInteractionMessage(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...); // type 7
native bool:DCC_SendInteractionAutocomplete(DCC_Interaction:interaction, const choices_json[], const callback[] = "", const format[] = "", {Float, _}:...); // type 8
native bool:DCC_SendInteractionModalJson(DCC_Interaction:interaction, const modal_json[], const callback[] = "", const format[] = "", {Float, _}:...); // type 9
```

Callback types: `DCC_CALLBACK_PONG` (1), `DCC_CALLBACK_CHANNEL_MESSAGE`
(4), `DCC_CALLBACK_DEFERRED_MESSAGE` (5), `DCC_CALLBACK_DEFERRED_UPDATE`
(6), `DCC_CALLBACK_UPDATE_MESSAGE` (7),
`DCC_CALLBACK_AUTOCOMPLETE_RESULT` (8), `DCC_CALLBACK_MODAL` (9),
`DCC_CALLBACK_LAUNCH_ACTIVITY` (12). In `data_json`,
`"flags":64` (`DCC_MESSAGE_FLAG_EPHEMERAL`) makes a reply ephemeral and
`DCC_MESSAGE_FLAG_COMPONENTS_V2` (32768) enables Components V2 layout
(see [[Message Components]]).


After the first response, subsequent handle-based calls **edit** the
original message:

```pawn
DCC_SendInteractionMessage(interaction, "Working on it…");
// ... a few hundred ms later (handle valid for 15 minutes)
DCC_SendInteractionMessage(interaction, "All done!");
```

Original-response and followup natives (full `data_json` control;
followups are new messages, `"flags":64` for ephemeral):

```pawn
native bool:DCC_GetOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EditOriginalInteractionResponse(DCC_Interaction:interaction, const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteOriginalInteractionResponse(DCC_Interaction:interaction, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CreateInteractionFollowup(DCC_Interaction:interaction, const data_json[], bool:wait = false, const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_GetInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_EditInteractionFollowup(DCC_Interaction:interaction, const message_id[], const data_json[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteInteractionFollowup(DCC_Interaction:interaction, const message_id[], const callback[] = "", const format[] = "", {Float, _}:...);
```

## Reference

```pawn
// context
DCC_GetInteractionChannel(DCC_Interaction:i, &DCC_Channel:channel);
DCC_GetInteractionGuild  (DCC_Interaction:i, &DCC_Guild:guild);
DCC_GetInteractionContent(DCC_Interaction:i, dest[], max_size = sizeof dest);

// command options
DCC_GetInteractionOptionCount(DCC_Interaction:i, &count);
DCC_GetInteractionOption     (DCC_Interaction:i, offset,
                              path[], value[], &DCC_CommandOptionType:type,
                              path_size = sizeof path,
                              value_size = sizeof value);
DCC_GetInteractionMentionCount(DCC_Interaction:i, &count);
DCC_GetInteractionMention     (DCC_Interaction:i, offset, &DCC_User:user);

// component select menus (in messages)
DCC_GetInteractionMenuCount(DCC_Interaction:i, &count);
DCC_GetInteractionMenuValue(DCC_Interaction:i, offset, dest[], max_size = sizeof dest);

// modal submissions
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

// respond (set `ephemeral` to true to show the message only to the invoking user)
DCC_SendInteractionMessage(DCC_Interaction:i, const message[] = "", bool:ephemeral = false);
DCC_SendInteractionEmbed  (DCC_Interaction:i, DCC_Embed:embed, const message[] = "", bool:ephemeral = false);
DCC_SendInteractionModal  (DCC_Interaction:i, DCC_Modal:modal);

forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
                          DCC_InteractionType:type, const custom_id[]);
```

## Command permissions

Fetch overwrites with `DCC_FetchGuildCommandPermissions(guild_id)` /
`DCC_FetchApplicationCommandPermissions(guild_id, command_id)`. Editing
requires a user OAuth2 token with the
`applications.commands.permissions.update` scope, supplied by your
gamemode (never logged or stored by the plugin):

```pawn
native bool:DCC_ModifyApplicationCommandPermissionsEx(const guild_id[], const command_id[], const permissions_json[], const bearer_token[], const callback[] = "", const format[] = "", {Float, _}:...);
```

> **Deprecated:** the bulk/batch permission edit is dead — Discord
> disabled the batch `PUT .../commands/permissions` endpoint (405,
> verified live 2026-12-22), so both `DCC_BulkEditGuildCommandPermissions`
> and its bearer-token twin `DCC_ModifyGuildApplicationCommandPermissionsEx`
> will fail. Edit permissions per command instead. The bot-token
> `DCC_EditApplicationCommandPermissions` remains declared but Discord
> may answer 403; prefer the per-command `*Ex` bearer form above.

Permission entry types: `DCC_COMMAND_PERMISSION_ROLE` (1), `_USER` (2),
`_CHANNEL` (3). Changes fire `DCC_OnApplicationCommandPermissionsUpdate`.

## Extended (typed REST) natives

Application-command CRUD and the remaining typed natives are covered in
[[Slash Commands]] and [[Extended API]]; Components-V2 JSON builders
(`DCC_BuildTextDisplayComponent` … `DCC_BuildContainerComponent`) in
[[Message Components]].
