#pragma once

// Phase-2 interaction/command-domain natives (docs/API-COVERAGE.md:
// application command & permission, interaction callback/original/
// followup, components V2). Implemented in natives_interaction.cpp
// with the same AMX_DEFINE_NATIVE_IMPL guard pattern as
// natives.cpp; declared here instead of natives.hpp so the domain
// slice stays self-contained. The coordinator merges
// interaction_native_list into the plugin's native table (main.cpp)
// and adds natives_interaction.cpp to the build; nothing here
// changes an existing native (DCC_CreateCommand, DCC_DeleteCommand,
// DCC_SendInteractionMessage/Embed/Modal keep their signatures).
//
// Conventions, identical to the message domain
// (natives_message.hpp):
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    status is the HTTP status (0 = never sent / network failure),
//    body is the raw JSON response truncated to 64 KiB. An empty
//    callback name is fire-and-forget (failures are only logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback is
//    invoked exactly once, including on HTTP failure -- unless the
//    script unloads first or the dispatcher queue is full/stopped,
//    which is logged.
//  * Application commands are addressed by snowflake string;
//    guild_id "" means the global scope. The application id comes
//    from ThisBot (fetched at READY), never from Pawn.
//  * Interactions are addressed by their pawn DCC_Interaction id.
//    The interaction token is copied into the request path
//    internally; it is never exposed to Pawn and never logged
//    (log lines carry only the redacted route template). The pawn
//    id stays valid for 15 minutes after the delivering forward
//    (command callback, DCC_OnInteraction, DCC_OnAutocomplete),
//    matching the token lifetime, so response/followup natives
//    also work later from a timer or a REST callback; after that
//    (or registry-cap eviction) the id is invalid again.
//  * Application commands are auto-deferred (type 5) before
//    their callback unless disabled via server.cfg
//    discord_auto_defer_commands 0 or DCC_SetAutoDeferCommands;
//    with auto-defer off the script owns the initial response
//    and must send it within Discord's 3-second window.
//  * The gateway natives at the bottom (DCC_RequestGuildMembers,
//    DCC_SetBotActivityEx, auto-defer toggle) live in this list
//    because it is the registered table this slice owns; they
//    are not REST natives and have no (status, body) callback.

#include "natives.hpp"

namespace Native
{
	// Application commands (guild_id "" = global)
	AMX_DECLARE_NATIVE(DCC_FetchApplicationCommands);
	AMX_DECLARE_NATIVE(DCC_CreateApplicationCommand);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationCommand);
	AMX_DECLARE_NATIVE(DCC_EditApplicationCommand);
	AMX_DECLARE_NATIVE(DCC_DeleteApplicationCommand);
	AMX_DECLARE_NATIVE(DCC_BulkOverwriteApplicationCommands);

	// Application command permissions (guild scope)
	AMX_DECLARE_NATIVE(DCC_FetchGuildCommandPermissions);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationCommandPermissions);
	AMX_DECLARE_NATIVE(DCC_EditApplicationCommandPermissions);
	AMX_DECLARE_NATIVE(DCC_BulkEditGuildCommandPermissions);
	// Wave D1 bearer twins of the two PUTs above: Discord
	// requires an OAuth2 bearer token with the
	// applications.commands.permissions.update scope here, a
	// plain bot token may get 403.
	AMX_DECLARE_NATIVE(DCC_ModifyApplicationCommandPermissionsEx);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildApplicationCommandPermissionsEx);

	// Interaction response / original response / followup
	AMX_DECLARE_NATIVE(DCC_CreateInteractionResponse);
	AMX_DECLARE_NATIVE(DCC_DeferInteractionResponse);
	AMX_DECLARE_NATIVE(DCC_DeferInteractionUpdate);
	AMX_DECLARE_NATIVE(DCC_UpdateInteractionMessage);
	AMX_DECLARE_NATIVE(DCC_SendInteractionAutocomplete);
	AMX_DECLARE_NATIVE(DCC_SendInteractionModalJson);
	AMX_DECLARE_NATIVE(DCC_GetOriginalInteractionResponse);
	AMX_DECLARE_NATIVE(DCC_EditOriginalInteractionResponse);
	AMX_DECLARE_NATIVE(DCC_DeleteOriginalInteractionResponse);
	AMX_DECLARE_NATIVE(DCC_CreateInteractionFollowup);
	AMX_DECLARE_NATIVE(DCC_GetInteractionFollowup);
	AMX_DECLARE_NATIVE(DCC_EditInteractionFollowup);
	AMX_DECLARE_NATIVE(DCC_DeleteInteractionFollowup);

	// Interaction field getters (phase-2 fields)
	AMX_DECLARE_NATIVE(DCC_GetInteractionType);
	AMX_DECLARE_NATIVE(DCC_GetInteractionId);
	AMX_DECLARE_NATIVE(DCC_GetInteractionFocusedOption);
	AMX_DECLARE_NATIVE(DCC_GetInteractionLocale);
	AMX_DECLARE_NATIVE(DCC_GetInteractionResolved);
	AMX_DECLARE_NATIVE(DCC_GetInteractionEntitlements);
	AMX_DECLARE_NATIVE(DCC_GetInteractionAuthorizingOwners);
	// Wave D1: raw interaction "data" object as JSON text
	// (options/resolved/...; never the token).
	AMX_DECLARE_NATIVE(DCC_GetInteractionDataJson);
	AMX_DECLARE_NATIVE(DCC_GetInteractionCommandJson);
	// Wave D1: READY application flags (CommandManager cache).
	AMX_DECLARE_NATIVE(DCC_GetBotApplicationFlags);
	// Wave D1: typed autocomplete choice builders (the send
	// native DCC_SendInteractionAutocomplete already existed).
	AMX_DECLARE_NATIVE(DCC_BuildAutocompleteChoice);
	AMX_DECLARE_NATIVE(DCC_BuildAutocompleteChoiceInt);

	// Gateway / presence / auto-defer (wave C1)
	AMX_DECLARE_NATIVE(DCC_SetAutoDeferCommands);
	AMX_DECLARE_NATIVE(DCC_GetAutoDeferCommands);
	AMX_DECLARE_NATIVE(DCC_RequestGuildMembers);
	AMX_DECLARE_NATIVE(DCC_SetBotActivityEx);

	// Components V2 JSON builders (write component JSON to dest)
	AMX_DECLARE_NATIVE(DCC_BuildTextDisplayComponent);
	AMX_DECLARE_NATIVE(DCC_BuildSeparatorComponent);
	AMX_DECLARE_NATIVE(DCC_BuildThumbnailComponent);
	AMX_DECLARE_NATIVE(DCC_BuildMediaGalleryComponent);
	AMX_DECLARE_NATIVE(DCC_BuildFileComponent);
	AMX_DECLARE_NATIVE(DCC_BuildSectionComponent);
	AMX_DECLARE_NATIVE(DCC_BuildContainerComponent);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_interaction.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, interaction_native_list, -1)).
extern const AMX_NATIVE_INFO interaction_native_list[];
