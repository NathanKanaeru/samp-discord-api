#pragma once

// Phase-2 webhook + invite domain natives (docs/API-COVERAGE.md:
// Webhook 15 item, Invite 11 item). Implemented in
// natives_webhook.cpp with the same AMX_DEFINE_NATIVE_IMPL guard
// pattern as natives.cpp / natives_message.cpp; declared here
// instead of natives.hpp so the domain slice stays self-contained.
// The coordinator merges webhook_native_list into the plugin's
// native table (main.cpp), adds natives_webhook.cpp to the build,
// and pastes src/inc/webhook.inc.txt into the include; nothing here
// changes an existing native. Channel invite create/list already
// exist in the channel domain (DCC_CreateChannelInvite /
// DCC_GetChannelInvites) and guild invite list in the guild domain
// (DCC_FetchGuildInvites); they are not duplicated here.
//
// Conventions for every REST native below (same as message domain):
//  * Objects are addressed by snowflake string, not pawn id.
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    status is the HTTP status (0 = never sent / network failure /
//    local file error), body is the raw response truncated to
//    64 KiB (JSON, except DCC_GetInviteTargetUsers whose body is
//    the CSV Discord returns). An empty callback name is
//    fire-and-forget (failures are only logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback is
//    invoked exactly once, including on HTTP/local failure --
//    unless the script unloads first or the dispatcher queue is
//    full/stopped, which is logged.
//  * audit_reason, where present, is sent as X-Audit-Log-Reason
//    ("" for none, max 512 chars, no control characters).
//  * Webhook tokens and invite codes are credentials: they are
//    charset-validated, censored ('*') in the DEBUG native-call
//    log, and never written to any log line by this file (log
//    paths use the templated "/webhooks/{id}/{token}" form; Http
//    likewise logs only its templated RouteKey). Token routes are
//    sent without the bot Authorization header
//    (Http::RequestOptions::skip_auth), as Discord requires.

#include "natives.hpp"

namespace Native
{
	// Webhook CRUD (bot auth)
	AMX_DECLARE_NATIVE(DCC_CreateChannelWebhook);
	AMX_DECLARE_NATIVE(DCC_GetChannelWebhooks);
	AMX_DECLARE_NATIVE(DCC_GetGuildWebhooks);
	AMX_DECLARE_NATIVE(DCC_GetWebhook);
	AMX_DECLARE_NATIVE(DCC_ModifyWebhook);
	AMX_DECLARE_NATIVE(DCC_DeleteWebhook);

	// Webhook CRUD (token auth, no bot Authorization header)
	AMX_DECLARE_NATIVE(DCC_GetWebhookWithToken);
	AMX_DECLARE_NATIVE(DCC_ModifyWebhookWithToken);
	AMX_DECLARE_NATIVE(DCC_DeleteWebhookWithToken);

	// Execute (token auth)
	AMX_DECLARE_NATIVE(DCC_ExecuteWebhook);
	AMX_DECLARE_NATIVE(DCC_ExecuteWebhookWithFile);
	AMX_DECLARE_NATIVE(DCC_ExecuteSlackWebhook);
	AMX_DECLARE_NATIVE(DCC_ExecuteGitHubWebhook);
	AMX_DECLARE_NATIVE(DCC_ExecuteGitHubWebhookEx);

	// Webhook messages (token auth)
	AMX_DECLARE_NATIVE(DCC_GetWebhookMessage);
	AMX_DECLARE_NATIVE(DCC_EditWebhookMessage);
	AMX_DECLARE_NATIVE(DCC_DeleteWebhookMessage);

	// Invite (bot auth; create/list live in channel/guild domains)
	AMX_DECLARE_NATIVE(DCC_GetInvite);
	AMX_DECLARE_NATIVE(DCC_DeleteInvite);
	AMX_DECLARE_NATIVE(DCC_GetInviteTargetUsers);
	AMX_DECLARE_NATIVE(DCC_UpdateInviteTargetUsers);
	AMX_DECLARE_NATIVE(DCC_AddInviteTargetUser);
	AMX_DECLARE_NATIVE(DCC_RemoveInviteTargetUser);
	AMX_DECLARE_NATIVE(DCC_BulkAddInviteTargetUsers);
	AMX_DECLARE_NATIVE(DCC_BulkDeleteInviteTargetUsers);
	AMX_DECLARE_NATIVE(DCC_GetInviteTargetUsersJobStatus);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_webhook.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, webhook_native_list, -1)).
extern const AMX_NATIVE_INFO webhook_native_list[];
