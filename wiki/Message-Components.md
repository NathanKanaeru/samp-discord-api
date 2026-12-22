# Message Components

Message Components are the interactive elements that sit at the bottom of Discord messages: buttons and select menus. They live inside *Action Rows*, and a message can carry up to 5 Action Rows. For layout-only Components V2 (text displays, sections, containers, …) see [Components V2](#components-v2-json-builders) below. Clicks and picks arrive through `DCC_OnInteractionCreate` (generic) and then `DCC_OnInteraction` — see [[Interactions]].

* [Buttons](#buttons) — five styles, link or action.
* [Select menus](#select-menus) — string options + 4 dynamic types (user, role, mentionable, channel).
* [Action Rows](#action-rows) — layout container.
* [Sending components](#sending-components) — channels and interaction replies.
* [Validation and limits](#validation-and-limits)
* [Disabling components](#disabling-components)
* [Reference](#reference)

## Buttons

```pawn
// Action button — fires DCC_OnInteraction(custom_id="apply_btn")
new DCC_Component:apply = DCC_CreateButton(
    "Apply Now",            // label (max 80)
    DCC_STYLE_SUCCESS,      // PRIMARY / SECONDARY / SUCCESS / DANGER / LINK
    "apply_btn");           // custom_id (max 100, required for non-LINK)

// Link button — opens a URL in the browser, no callback
new DCC_Component:wiki = DCC_CreateButton(
    "Read the Wiki",
    DCC_STYLE_LINK,
    "",                     // custom_id is unused for LINK
    "https://example.com/wiki");

// Disabled button with an emoji
new DCC_Emoji:lock = DCC_CreateEmoji("🔒");
new DCC_Component:locked = DCC_CreateButton(
    "Locked",
    DCC_STYLE_SECONDARY,
    "locked_btn",
    "",
    true,                   // disabled
    lock);                  // emoji decoration
```

Style reference:

| Constant              | Color          | Typical use                       |
|-----------------------|----------------|-----------------------------------|
| `DCC_STYLE_PRIMARY`   | Blue (blurple) | Default action ("Submit").        |
| `DCC_STYLE_SECONDARY` | Grey           | Cancel / secondary action.        |
| `DCC_STYLE_SUCCESS`   | Green          | Confirm / accept.                 |
| `DCC_STYLE_DANGER`    | Red            | Destructive ("Delete").           |
| `DCC_STYLE_LINK`      | Grey + arrow   | External URL — no callback fired. |

## Select menus

```pawn
new DCC_Component:job = DCC_CreateSelectMenu(
    DCC_COMPONENT_STRING_SELECT,
    "job_pick",            // custom_id
    "Choose a job…",       // placeholder
    1, 1,                  // min / max selectable
    false);                // disabled

DCC_AddSelectMenuOption(job, "Police Officer", "pd", "Join LSPD");
DCC_AddSelectMenuOption(job, "Medic",          "md", "Join Hospital");
DCC_AddSelectMenuOption(job, "Mechanic",       "mc", "Service vehicles");
```

`min_values` / `max_values` set how many entries the user must / can pick. Set both to 1 for a single-pick dropdown, or `min=0, max=N` for an optional multi-select.

Discord-populated lists (do **not** call `AddSelectMenuOption`):

| Component constant              | What it lists  |
|---------------------------------|----------------|
| `DCC_COMPONENT_USER_SELECT`     | Guild members  |
| `DCC_COMPONENT_ROLE_SELECT`     | Guild roles    |
| `DCC_COMPONENT_MENTION_SELECT`  | Users + roles  |
| `DCC_COMPONENT_CHANNEL_SELECT`  | Guild channels |

```pawn
new DCC_Component:user_pick = DCC_CreateSelectMenu(
    DCC_COMPONENT_USER_SELECT, "report_user", "Pick a user to report", 1, 1);
```

## Action Rows

```pawn
new DCC_ActionRow:row1 = DCC_CreateActionRow();
DCC_AddComponentToActionRow(row1, btn1);
DCC_AddComponentToActionRow(row1, btn2);

new DCC_ActionRow:row2 = DCC_CreateActionRow();
DCC_AddComponentToActionRow(row2, job);
```

## Sending components

To a channel:

```pawn
new DCC_ActionRow:rows[2] = { row1, row2 };
DCC_SendChannelMessageEx(channel, "Pick an action:",
    DCC_INVALID_EMBED, rows, 2);
```

As an interaction reply, components travel as JSON in the response
`data_json` (the handle-based responders have no rows parameter):

```pawn
// Initial response (auto-defer off) or original-response edit:
DCC_EditOriginalInteractionResponse(interaction,
    "{\"content\":\"Pick one:\",\"components\":[{\"type\":1,\"components\":[{\"type\":2,\"style\":1,\"label\":\"Apply\",\"custom_id\":\"apply_btn\"}]}]}");

// Or as a followup message:
DCC_CreateInteractionFollowup(interaction,
    "{\"content\":\"Pick one:\",\"components\":[...]}", true, "OnFollowup");
```

`DCC_SendMessageFull` / `DCC_EditMessageFull` accept the same
`"components"` array (max 40) for channel messages — see [[Messages]].
To acknowledge a click without changing the message use
`DCC_DeferInteractionUpdate`; to replace the message the component sits
on use `DCC_UpdateInteractionMessage` (see [[Interactions]]).

## Validation and limits

The connector validates components locally before sending. Violations are logged at `ERROR` level and the message is **not** posted. Common rules:

* Max 5 Action Rows per message.
* Max 5 buttons per Action Row.
* Max 1 select menu per Action Row, alone.
* Buttons and select menus cannot share a row.
* Non-LINK buttons require a non-empty `custom_id` (≤100 chars).
* LINK buttons require a non-empty `url`.
* Every button needs a label OR an emoji.
* String selects need at least one option.

Look at `dc-connector.log` for the exact message — see [[Troubleshooting]].

## Disabling components

```pawn
// Buttons created as disabled
DCC_CreateButton("Soon™", DCC_STYLE_PRIMARY, "soon_btn", "", true);

// Select menu created as disabled
DCC_CreateSelectMenu(DCC_COMPONENT_STRING_SELECT, "ro", "Read-only",
    1, 1, true);
```

To toggle later, build a new component with the new `disabled` flag and edit the message (handle-based edit, or `DCC_EditMessageFull` with a fresh `"components"` array; `"components":[]` removes them all).

## Components V2 (JSON builders)

Layout components have no Pawn handles; each builder writes one component
object as JSON text into `dest` (false on invalid input or a too-small
buffer). Compose arrays by string splicing and send them as
`"components"` together with `DCC_MESSAGE_FLAG_COMPONENTS_V2` (32768).
Content and embeds cannot be combined with V2 layout. Discord validates
the whole tree on send (40 components per message, text displays share a
4000-char budget). File components only reference an `attachment://`
upload, so the bytes need a multipart send (`DCC_UploadRestFile` /
`DCC_SendMessageFull` files).

```pawn
native bool:DCC_BuildTextDisplayComponent(const content[], dest[], max_size = sizeof dest);
native bool:DCC_BuildSeparatorComponent(bool:divider = true, spacing = DCC_SEPARATOR_SPACING_SMALL, dest[], max_size = sizeof dest);
native bool:DCC_BuildThumbnailComponent(const url[], const description[] = "", bool:spoiler = false, dest[], max_size = sizeof dest);
native bool:DCC_BuildMediaGalleryComponent(const items_json[], dest[], max_size = sizeof dest);   // 1-10 items
native bool:DCC_BuildFileComponent(const url[], bool:spoiler = false, dest[], max_size = sizeof dest); // attachment:// only
native bool:DCC_BuildSectionComponent(const components_json[], const accessory_json[], dest[], max_size = sizeof dest); // 1-3 text displays + thumbnail/button
native bool:DCC_BuildContainerComponent(const components_json[], accent_color = -1, bool:spoiler = false, dest[], max_size = sizeof dest); // containers cannot nest
```

Component type constants: `DCC_COMPONENT_SECTION` (9),
`DCC_COMPONENT_TEXT_DISPLAY` (10), `DCC_COMPONENT_THUMBNAIL` (11),
`DCC_COMPONENT_MEDIA_GALLERY` (12), `DCC_COMPONENT_FILE` (13),
`DCC_COMPONENT_SEPARATOR` (14), `DCC_COMPONENT_CONTAINER` (17), plus
the handle-based `DCC_COMPONENT_ACTION_ROW/BUTTON/STRING_SELECT/
TEXT_INPUT/USER_SELECT/ROLE_SELECT/MENTION_SELECT/CHANNEL_SELECT`
(1–8), `DCC_COMPONENT_LABEL` (18) and `DCC_COMPONENT_FILE_UPLOAD` (19)
for modals ([[Modals]]).

## Reference

```pawn
DCC_Component:DCC_CreateButton(const text[], DCC_ButtonStyle:style,
                               const custom_id[],
                               const url[]="",
                               bool:disabled = false,
                               DCC_Emoji:emoji = DCC_Emoji:0);

DCC_Component:DCC_CreateSelectMenu(DCC_ComponentType:type, const custom_id[],
                                   const placeholder[]="",
                                   min_values = 1, max_values = 1,
                                   bool:disabled = false);
bool:DCC_AddSelectMenuOption(DCC_Component:menu,
                             const label[], const value[],
                             const description[]="",
                             DCC_Emoji:emoji = DCC_Emoji:0,
                             bool:is_default = false);

DCC_ActionRow:DCC_CreateActionRow();
bool:DCC_AddComponentToActionRow(DCC_ActionRow:row, DCC_Component:component);

// sending
DCC_SendChannelMessageEx(DCC_Channel:ch, const message[],
                         DCC_Embed:embed,
                         DCC_ActionRow:rows[], rows_size,
                         const callback[]="", const format[]="", {Float,_}:...);
```

For reading what the user clicked / picked, see [[Interactions]].
