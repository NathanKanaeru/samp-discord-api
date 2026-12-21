#pragma once

// Phase-2 automod / scheduled-event / application-domain natives
// (docs/API-COVERAGE.md: auto-moderation, guild scheduled events,
// application + activity instance, SKU / entitlement / subscription,
// lobby). Implemented in natives_automod.cpp with the same
// AMX_DEFINE_NATIVE_IMPL guard pattern as natives.cpp; declared here
// instead of natives.hpp so the domain slice stays self-contained.
// The coordinator merges automod_native_list into the plugin's
// native table (main.cpp), adds natives_automod.cpp to the build and
// calls InitializeAutomodHandlers() next to the manager
// Initialize() calls (before Network::Initialize); nothing here
// changes an existing native.
//
// Conventions for every REST native below (identical to the message
// domain, see natives_message.hpp):
//  * Objects are addressed by snowflake string, not pawn id, so
//    uncached guilds/rules/events work.
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    exactly like DCC_SendRestRequest: status is the HTTP status
//    (0 = never sent / network failure / application id not known
//    yet), body is the raw JSON response truncated to 64 KiB. An
//    empty callback name is fire-and-forget (failures are only
//    logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback is
//    invoked exactly once, including on HTTP/local failure --
//    unless the script unloads first or the dispatcher queue is
//    full/stopped, which is logged (same rule as the generic REST
//    natives).
//  * audit_reason, where present, is sent as X-Audit-Log-Reason
//    ("" for none, max 512 chars, no control characters).
//  * Modify natives use sentinels: "" / -1 leaves a field
//    unchanged; "-" (or the JSON literal "null" for JSON fields)
//    clears a nullable field. At least one field must be given.
//  * application_id parameters accept "" for "this bot's
//    application" (resolved from the id learned at READY); when it
//    is not known yet the callback fires once with status 0.
//
// Auth honesty (lobby): most lobby endpoints are server-side Bot
// token endpoints, but CreateOrJoinLobby, LeaveLobby,
// LinkLobbyChannel, FetchLobbyMessages, SendLobbyMessage and
// CreateLobbyInvite with user_id="" are documented by Discord as
// Bearer (user OAuth2, sdk.social_layer scope) endpoints. The
// plain natives still send the bot token (expected 401, visible
// in the callback status); since wave C3 each has an *Ex twin
// taking the user's OAuth2 access token as bearer_token, sent
// as Authorization: Bearer instead of the bot token
// (Http::RequestOptions::bearer_token; never logged, censored
// in the DEBUG native-call log, and a Bearer 401 does not trip
// the bot-token circuit breaker). The plugin does not run the
// OAuth2 flow itself: obtaining/refreshing user tokens is the
// gamemode's job. See src/inc/automod.inc.txt.

#include "natives.hpp"

namespace Native
{
	// Auto-moderation rules
	AMX_DECLARE_NATIVE(DCC_FetchAutoModRules);
	AMX_DECLARE_NATIVE(DCC_FetchAutoModRule);
	AMX_DECLARE_NATIVE(DCC_CreateAutoModRule);
	AMX_DECLARE_NATIVE(DCC_ModifyAutoModRule);
	AMX_DECLARE_NATIVE(DCC_DeleteAutoModRule);

	// Guild scheduled events
	AMX_DECLARE_NATIVE(DCC_FetchGuildScheduledEvents);
	AMX_DECLARE_NATIVE(DCC_CreateGuildScheduledEvent);
	AMX_DECLARE_NATIVE(DCC_FetchGuildScheduledEvent);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildScheduledEvent);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildScheduledEvent);
	AMX_DECLARE_NATIVE(DCC_FetchGuildScheduledEventUsers);

	// Application
	AMX_DECLARE_NATIVE(DCC_FetchCurrentApplication);
	AMX_DECLARE_NATIVE(DCC_ModifyCurrentApplication);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationActivityInstance);

	// SKU / entitlement / subscription (monetization)
	AMX_DECLARE_NATIVE(DCC_FetchApplicationSkus);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationEntitlements);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationEntitlement);
	AMX_DECLARE_NATIVE(DCC_CreateTestEntitlement);
	AMX_DECLARE_NATIVE(DCC_DeleteTestEntitlement);
	AMX_DECLARE_NATIVE(DCC_ConsumeEntitlement);
	AMX_DECLARE_NATIVE(DCC_FetchSkuSubscriptions);
	AMX_DECLARE_NATIVE(DCC_FetchSkuSubscription);

	// Lobby (Activities / social layer)
	AMX_DECLARE_NATIVE(DCC_CreateLobby);
	AMX_DECLARE_NATIVE(DCC_CreateOrJoinLobby);
	AMX_DECLARE_NATIVE(DCC_CreateOrJoinLobbyEx);
	AMX_DECLARE_NATIVE(DCC_FetchLobby);
	AMX_DECLARE_NATIVE(DCC_ModifyLobby);
	AMX_DECLARE_NATIVE(DCC_DeleteLobby);
	AMX_DECLARE_NATIVE(DCC_LinkLobbyChannel);
	AMX_DECLARE_NATIVE(DCC_LinkLobbyChannelEx);
	AMX_DECLARE_NATIVE(DCC_AddLobbyMember);
	AMX_DECLARE_NATIVE(DCC_RemoveLobbyMember);
	AMX_DECLARE_NATIVE(DCC_LeaveLobby);
	AMX_DECLARE_NATIVE(DCC_LeaveLobbyEx);
	AMX_DECLARE_NATIVE(DCC_CreateLobbyInvite);
	AMX_DECLARE_NATIVE(DCC_CreateLobbyInviteEx);
	AMX_DECLARE_NATIVE(DCC_BulkUpdateLobbyMembers);
	AMX_DECLARE_NATIVE(DCC_FetchLobbyMessages);
	AMX_DECLARE_NATIVE(DCC_FetchLobbyMessagesEx);
	AMX_DECLARE_NATIVE(DCC_SendLobbyMessage);
	AMX_DECLARE_NATIVE(DCC_SendLobbyMessageEx);
	AMX_DECLARE_NATIVE(DCC_SetLobbyMessageModerationMetadata);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_automod.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, automod_native_list, -1)).
extern const AMX_NATIVE_INFO automod_native_list[];

// Registers the gateway dispatch handlers for this domain
// (AUTO_MODERATION_*, GUILD_SCHEDULED_EVENT_*, ENTITLEMENT_*,
// SUBSCRIPTION_*) and forwards them to Pawn on the main thread:
//   DCC_OnAutoModerationRuleCreate/Update/Delete
//   DCC_OnAutoModerationActionExecution
//   DCC_OnGuildScheduledEventCreate/Update/Delete/UserAdd/UserRemove
//   DCC_OnEntitlementCreate/Update/Delete
//   DCC_OnSubscriptionCreate/Update/Delete
// Idempotent (second and later calls are no-ops, same rule as the
// manager Initialize() functions). The coordinator calls this from
// main.cpp next to the manager Initialize() calls, before
// Network::Initialize(); RegisterEvent posts onto the WebSocket
// strand, so calling it later is also safe as long as the network
// layer has not been torn down.
void InitializeAutomodHandlers();
