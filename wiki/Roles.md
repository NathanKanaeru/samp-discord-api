# Roles

`DCC_Role:` represents a guild role. Roles are cached per guild and gateway
updates keep them fresh. Use them to gate gamemode features, decorate
names, or grant staff permissions. Creating/editing roles needs a guild
handle, so those natives live with [[Guilds]]; typed REST natives by
snowflake id cover listing, positions, and member counts. Full signatures:
[[API Reference]]; events: [[Callbacks]].

* [Lookup](#lookup)
* [Reading role data](#reading-role-data)
* [Permissions](#permissions)
* [Creating, modifying, and deleting](#creating-modifying-and-deleting)
* [Granting / revoking on a member](#granting--revoking-on-a-member)
* [Typed REST role natives](#typed-rest-role-natives)
* [Async REST pattern](#async-rest-pattern)
* [Role events](#role-events)
* [Reference](#reference)

## Lookup

```pawn
new DCC_Role:moderator = DCC_FindRoleByName(guild, "Moderator");
new DCC_Role:by_id     = DCC_FindRoleById  ("123456789012345678");
```

`DCC_FindRoleByName` needs a `DCC_Guild:` because role names are not unique
across servers. Both return `DCC_INVALID_ROLE` on no match — check before
use. To enumerate a guild's roles use `DCC_GetGuildRoleCount` /
`DCC_GetGuildRole` (see [[Guilds]]), or the REST list below.

## Reading role data

```pawn
new id[DCC_ID_SIZE], name[64];
new color, position, perm_high, perm_low;
new bool:hoist, bool:mentionable;

DCC_GetRoleId          (role, id);
DCC_GetRoleName        (role, name);
DCC_GetRoleColor       (role, color);            // alias: DCC_GetRoleColour
DCC_GetRolePosition    (role, position);
DCC_GetRolePermissions (role, perm_high, perm_low);
DCC_IsRoleHoist        (role, hoist);            // shown separately in member list
DCC_IsRoleMentionable  (role, mentionable);
```

Cached-field getters (`bool`-returning, `false` when not cached):
`DCC_IsRoleManaged` (integration/bot-managed role — Discord will not let
you edit or delete it), `DCC_GetRoleIcon` (hash), `DCC_GetRoleUnicodeEmoji`,
`DCC_GetRoleFlags` (low/high cells), and `DCC_GetRoleTags` (JSON). The icon
URL builder is `DCC_GetRoleIconCdnUrl(role_id, icon_hash, format, size,
dest)` with the cached shortcut `DCC_GetCachedRoleIconUrl` (see
[[Extended API]]).

## Permissions

Discord permissions are a 64-bit bitmask; Pawn cells are 32-bit, so the
plugin splits it into two halves (`perm_high`, `perm_low`). To check one
flag in the low half:

```pawn
const PERM_KICK_MEMBERS = 0x00000002;
new perm_high, perm_low;
DCC_GetRolePermissions(role, perm_high, perm_low);
if (perm_low & PERM_KICK_MEMBERS) { /* role can kick */ }
```

For anything beyond a single low-half flag, use the string helpers — they
work on Discord's decimal-string form of the bitmask and handle all 64
bits:

```pawn
new perms[32];
DCC_PermissionsToString(perm_low, perm_high, perms);
if (DCC_PermissionHas(perms, PERM_KICK_MEMBERS, 0)) { /* can kick */ }

new low, high;
DCC_PermissionsFromString(perms, low, high);   // back to two cells
```

`DCC_PermissionHas(permissions, permission_low, permission_high)` checks
that all given bits are present; `DCC_PermissionHasAny` checks for any.
Computed permissions for a member/role in a guild or channel are REST
reads: `DCC_FetchGuildMemberPermissions`, `DCC_FetchGuildRolePermissions`,
`DCC_FetchChannelMemberPermissions`, `DCC_FetchChannelRolePermissions`
(see [[Guilds]] / [[Channels]]).

## Creating, modifying, and deleting

```pawn
DCC_CreateGuildRole(guild, "Beta Tester", "OnRoleCreated");

forward OnRoleCreated();
public  OnRoleCreated()
{
    new DCC_Role:r = DCC_GetCreatedGuildRole();
    DCC_SetGuildRoleColor(g_PrimaryGuild, r, 0x00FF00);
    DCC_SetGuildRoleHoist(g_PrimaryGuild, r, true);
}

// later, editing an existing role:
DCC_SetGuildRoleName       (guild, role, "VIP");
DCC_SetGuildRoleColor      (guild, role, 0xFF5733);
DCC_SetGuildRolePosition   (guild, role, 4);
DCC_SetGuildRolePermissions(guild, role, perm_high, perm_low);
DCC_SetGuildRoleHoist      (guild, role, true);
DCC_SetGuildRoleMentionable(guild, role, false);

DCC_DeleteGuildRole(guild, role);
```

The bot needs *Manage Roles*, and hierarchy applies: it cannot create,
edit, delete, or grant roles at or above its own highest role, and managed
roles (`DCC_IsRoleManaged`) are read-only. The `@everyone` role (id equal
to the guild id) cannot be deleted.

## Granting / revoking on a member

```pawn
DCC_AddGuildMemberRole   (guild, user, role);
DCC_RemoveGuildMemberRole(guild, user, role);

new bool:has_vip;
DCC_HasGuildMemberRole(guild, user, vip_role, has_vip);
```

By-id REST twins with audit reasons and HTTP results:
`DCC_AddGuildMemberRoleById` / `DCC_RemoveGuildMemberRoleById`. Member
role iteration is in [[Guilds]].

## Typed REST role natives

All async with the [[Extended API]] conventions (`bool` return, callback
`(status, body[], …)`), addressed by snowflake id:

* `DCC_ListGuildRoles(guild_id, …)` — every role in the guild as JSON.
* `DCC_FetchGuildRole(guild_id, role_id, …)` — one role.
* `DCC_CreateGuildRoleEx(guild_id, options_json, audit_reason, …)` —
  create with full fields (name, permissions string, color, hoist,
  mentionable, icon/unicode emoji) in one call.
* `DCC_ModifyGuildRole(guild_id, role_id, options_json, audit_reason, …)`.
* `DCC_DeleteGuildRoleById(guild_id, role_id, audit_reason, …)`.
* `DCC_ModifyGuildRolePositions(guild_id, positions_json, audit_reason,
  …)` — reorder several roles at once.
* `DCC_GetGuildRoleMemberCounts(guild_id, …)` — member count per role.
  (Deriving *which* members hold a role is a `DCC_ListGuildMembers` job;
  see [[Guilds]].)

Modify options follow the [[Extended API]] convention: omitted/`""`/`-1`
fields stay unchanged, `"-"`/`"null"` clears a nullable field, and
`audit_reason` is sent as `X-Audit-Log-Reason`.

## Async REST pattern

Typed REST natives return `bool` immediately (`false` = invalid arguments,
nothing sent, no callback) and report through
`public Callback(status, const body[], <format arguments...>)` — HTTP
status (`0` = never sent / network failure) plus the raw JSON body
(truncated to 64 KiB; read it with `DCC_Json*`, consider
`#pragma dynamic`). An empty callback name is fire-and-forget.

```pawn
forward OnRolesListed(status, const body[]);
public  OnRolesListed(status, const body[])
{
    if (status / 100 != 2)
        return printf("list roles failed: HTTP %d", status);
    new count = DCC_JsonArraySize(body);
    for (new i = 0; i < count; i++)
    {
        new path[32], name[64];
        format(path, sizeof path, "%d.name", i);
        DCC_JsonGetString(body, path, name);
        printf("role #%d: %s", i, name);
    }
}

DCC_ListGuildRoles(guild_id, "OnRolesListed");
```

## Role events

```pawn
forward DCC_OnGuildRoleCreate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleUpdate(DCC_Guild:guild, DCC_Role:role);
forward DCC_OnGuildRoleDelete(DCC_Guild:guild, DCC_Role:role);
```

Member role changes surface as `DCC_OnGuildMemberUpdate` (see [[Guilds]]);
all 83 forwards are listed in [[Callbacks]].

## Reference

```pawn
// lookup (cache)
native DCC_Role:DCC_FindRoleByName(DCC_Guild:guild, const role_name[]);
native DCC_Role:DCC_FindRoleById  (const role_id[]);

// cached fields
native DCC_GetRoleId         (DCC_Role:role, dest[DCC_ID_SIZE],
    max_size = sizeof dest);
native DCC_GetRoleName       (DCC_Role:role, dest[],
    max_size = sizeof dest);
native DCC_GetRoleColor      (DCC_Role:role, &color);
native DCC_GetRoleColour     (DCC_Role:role, &colour) = DCC_GetRoleColor;
native DCC_GetRolePermissions(DCC_Role:role, &perm_high, &perm_low);
native DCC_IsRoleHoist       (DCC_Role:role, &bool:is_hoist);
native DCC_GetRolePosition   (DCC_Role:role, &position);
native DCC_IsRoleMentionable (DCC_Role:role, &bool:is_mentionable);
native bool:DCC_IsRoleManaged(DCC_Role:role, &bool:is_managed);
native bool:DCC_GetRoleIcon  (DCC_Role:role, dest[],
    max_size = sizeof dest);
native bool:DCC_GetRoleUnicodeEmoji(DCC_Role:role, dest[],
    max_size = sizeof dest);
native bool:DCC_GetRoleFlags (DCC_Role:role, &flags_low, &flags_high);
native bool:DCC_GetRoleTags  (DCC_Role:role, dest[],
    max_size = sizeof dest);
native bool:DCC_GetRoleIconCdnUrl(const role_id[], const icon_hash[],
    const format[] = "", size = 0, dest[], max_size = sizeof dest);

// permission helpers (decimal-string bitmask)
native bool:DCC_PermissionHas   (const permissions[], permission_low,
    permission_high);
native bool:DCC_PermissionHasAny(const permissions[], permission_low,
    permission_high);
native bool:DCC_PermissionsToString(permission_low, permission_high,
    dest[], max_size = sizeof dest);
native bool:DCC_PermissionsFromString(const permissions[],
    &permission_low, &permission_high);

// create / edit / delete / grant (guild handle, see [[Guilds]])
native DCC_CreateGuildRole      (DCC_Guild:guild, const name[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native DCC_Role:DCC_GetCreatedGuildRole();
native DCC_DeleteGuildRole      (DCC_Guild:guild, DCC_Role:role);
native DCC_SetGuildRoleName     (DCC_Guild:guild, DCC_Role:role,
    const name[]);
native DCC_SetGuildRoleColor    (DCC_Guild:guild, DCC_Role:role, color);
native DCC_SetGuildRolePosition (DCC_Guild:guild, DCC_Role:role, position);
native DCC_SetGuildRolePermissions(DCC_Guild:guild, DCC_Role:role,
    perm_high, perm_low);
native DCC_SetGuildRoleHoist    (DCC_Guild:guild, DCC_Role:role,
    bool:hoist);
native DCC_SetGuildRoleMentionable(DCC_Guild:guild, DCC_Role:role,
    bool:mentionable);
native DCC_AddGuildMemberRole   (DCC_Guild:guild, DCC_User:user,
    DCC_Role:role);
native DCC_RemoveGuildMemberRole(DCC_Guild:guild, DCC_User:user,
    DCC_Role:role);

// typed REST (async, see [[Extended API]])
native bool:DCC_ListGuildRoles(const guild_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_FetchGuildRole(const guild_id[], const role_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_CreateGuildRoleEx(const guild_id[],
    const options_json[] = "", const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_ModifyGuildRole(const guild_id[], const role_id[],
    const options_json[], const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_DeleteGuildRoleById(const guild_id[], const role_id[],
    const audit_reason[] = "", const callback[] = "",
    const format[] = "", {Float, _}:...);
native bool:DCC_ModifyGuildRolePositions(const guild_id[],
    const positions_json[], const audit_reason[] = "",
    const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_GetGuildRoleMemberCounts(const guild_id[],
    const callback[] = "", const format[] = "", {Float, _}:...);
```

The `.inc` shipped with your build is authoritative; [[API Reference]]
mirrors it grouped by topic.
