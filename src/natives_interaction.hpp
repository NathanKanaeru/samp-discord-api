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
//    id is only valid while the forward that delivered it
//    (command callback, DCC_OnInteraction, DCC_OnAutocomplete) is
//    running, exactly like DCC_SendInteractionMessage: queue the
//    response/followup calls synchronously inside that forward.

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
