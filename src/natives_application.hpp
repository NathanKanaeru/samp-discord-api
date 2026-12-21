#pragma once

// Wave-C3 application-domain natives (docs/API-COVERAGE.md:
// application identities, role-connections metadata,
// GET /oauth2/applications/@me, the event-webhooks fields of
// PATCH /applications/@me, and gateway REST). Implemented in
// natives_application.cpp with the same AMX_DEFINE_NATIVE_IMPL
// guard pattern as natives.cpp; declared here instead of
// natives.hpp so the domain slice stays self-contained. The
// coordinator merges application_native_list into the plugin's
// native table (main.cpp), adds natives_application.cpp to the
// build, and pastes src/inc/application.inc.txt into
// discord-connector.inc.in. Nothing here changes an existing
// native: DCC_FetchCurrentApplication /
// DCC_ModifyCurrentApplication (automod domain) keep their
// signatures; the event-webhooks fields get their own native
// because appending parameters before the callback would break
// existing scripts.
//
// Conventions for every REST native below (identical to the
// automod domain):
//  * Objects are addressed by snowflake string, not pawn id.
//    application_id "" means this bot's application (resolved
//    from the id learned at READY); when it is not known yet
//    the callback fires once with status 0.
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    status is the HTTP status (0 = never sent / network
//    failure / application id not known yet), body is the raw
//    JSON response truncated to 64 KiB. An empty callback name
//    is fire-and-forget (failures are only logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback
//    is invoked exactly once, including on HTTP/local failure --
//    unless the script unloads first or the dispatcher queue is
//    full/stopped, which is logged.
//  * Modify natives use sentinels: "" / -1 leaves a field
//    unchanged; "-" (or the JSON literal "null" for JSON
//    fields) clears a nullable field. At least one field must
//    be given.
//
// Auth notes: the identity endpoints use the BOT token, but the
// target user must have authorized the application with the
// application_identities.write OAuth2 scope or Discord answers
// 403. GET /gateway is public (sent without any Authorization
// header); GET /gateway/bot needs the bot token.

#include "natives.hpp"

namespace Native
{
	// Application identities (bot token; target user must have
	// granted application_identities.write)
	AMX_DECLARE_NATIVE(DCC_FetchApplicationIdentitiesByExternalId);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationIdentityProfile);
	AMX_DECLARE_NATIVE(DCC_UpdateApplicationIdentityProfile);
	AMX_DECLARE_NATIVE(DCC_FetchUserApplicationIdentities);
	AMX_DECLARE_NATIVE(DCC_DeleteApplicationIdentity);

	// Role-connections metadata (linked roles schema)
	AMX_DECLARE_NATIVE(DCC_FetchApplicationRoleConnectionMetadata);
	AMX_DECLARE_NATIVE(DCC_UpdateApplicationRoleConnectionMetadata);

	// Current application (OAuth2 view + event webhooks)
	AMX_DECLARE_NATIVE(DCC_FetchOAuth2CurrentApplication);
	AMX_DECLARE_NATIVE(DCC_ModifyCurrentApplicationEventWebhooks);

	// Gateway REST
	AMX_DECLARE_NATIVE(DCC_FetchGateway);
	AMX_DECLARE_NATIVE(DCC_FetchGatewayBot);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_application.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, application_native_list, -1)).
extern const AMX_NATIVE_INFO application_native_list[];
