#pragma once

// Phase-2 channel domain natives (channel / thread / forum / media /
// stage instance / voice-channel status / channel invites / group DM
// recipients). Implemented in natives_channel.cpp; the Pawn surface
// is declared in src/inc/channel.inc.txt (fragment for the
// integrator to merge into discord-connector.inc.in).
//
// Every REST native here follows the generic-REST callback contract:
//   public Callback(status, const body[], <format arguments...>)
// status is the HTTP status (0 = never sent / network failure), body
// is the raw response JSON truncated to 64 KiB. An empty callback
// name is fire-and-forget (cache side effects still happen, failures
// are only logged). Invalid arguments return false synchronously and
// the callback is not called; once a request is accepted the
// callback fires exactly once on the main thread (unless the script
// unloads first, in which case it is dropped like every other
// callback in this plugin).
//
// Registration: the integrator registers channel_native_list next to
// the existing native_list in main.cpp (amx_Register(amx,
// channel_native_list, -1)) and adds natives_channel.cpp to
// src/CMakeLists.txt. Existing natives keep their names/signatures;
// nothing here renames or replaces them (DCC_DeleteChannelEx and
// DCC_TriggerChannelTyping are the callback/audit-reason variants of
// DCC_DeleteChannel / DCC_TriggerBotTypingIndicator).

#include "natives.hpp"

namespace Native
{
	// Channel REST
	AMX_DECLARE_NATIVE(DCC_FetchChannel);
	AMX_DECLARE_NATIVE(DCC_ModifyChannel);
	AMX_DECLARE_NATIVE(DCC_ModifyThread);
	AMX_DECLARE_NATIVE(DCC_ModifyForumChannel);
	AMX_DECLARE_NATIVE(DCC_DeleteChannelEx);
	AMX_DECLARE_NATIVE(DCC_PutChannelPermissionOverwrite);
	AMX_DECLARE_NATIVE(DCC_DeleteChannelPermissionOverwrite);
	AMX_DECLARE_NATIVE(DCC_GetChannelInvites);
	AMX_DECLARE_NATIVE(DCC_CreateChannelInvite);
	AMX_DECLARE_NATIVE(DCC_FollowAnnouncementChannel);
	AMX_DECLARE_NATIVE(DCC_TriggerChannelTyping);
	AMX_DECLARE_NATIVE(DCC_AddGroupDmRecipient);
	AMX_DECLARE_NATIVE(DCC_RemoveGroupDmRecipient);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildChannelPositions);
	AMX_DECLARE_NATIVE(DCC_SetVoiceChannelStatus);

	// Threads / forum / media
	AMX_DECLARE_NATIVE(DCC_CreateThreadFromMessage);
	AMX_DECLARE_NATIVE(DCC_CreateThread);
	AMX_DECLARE_NATIVE(DCC_CreateForumThread);
	AMX_DECLARE_NATIVE(DCC_JoinThread);
	AMX_DECLARE_NATIVE(DCC_LeaveThread);
	AMX_DECLARE_NATIVE(DCC_AddThreadMember);
	AMX_DECLARE_NATIVE(DCC_RemoveThreadMember);
	AMX_DECLARE_NATIVE(DCC_GetThreadMember);
	AMX_DECLARE_NATIVE(DCC_ListThreadMembers);
	AMX_DECLARE_NATIVE(DCC_ListPublicArchivedThreads);
	AMX_DECLARE_NATIVE(DCC_ListPrivateArchivedThreads);
	AMX_DECLARE_NATIVE(DCC_ListJoinedPrivateArchivedThreads);
	AMX_DECLARE_NATIVE(DCC_ListActiveGuildThreads);

	// Stage instances
	AMX_DECLARE_NATIVE(DCC_CreateStageInstance);
	AMX_DECLARE_NATIVE(DCC_GetStageInstance);
	AMX_DECLARE_NATIVE(DCC_ModifyStageInstance);
	AMX_DECLARE_NATIVE(DCC_DeleteStageInstance);

	// Cache getters (synchronous, no REST)
	AMX_DECLARE_NATIVE(DCC_GetCreatedChannel);
	AMX_DECLARE_NATIVE(DCC_GetChannelBitrate);
	AMX_DECLARE_NATIVE(DCC_GetChannelUserLimit);
	AMX_DECLARE_NATIVE(DCC_GetChannelRateLimitPerUser);
	AMX_DECLARE_NATIVE(DCC_GetChannelFlags);
	AMX_DECLARE_NATIVE(DCC_IsChannelArchived);
	AMX_DECLARE_NATIVE(DCC_IsChannelLocked);
	AMX_DECLARE_NATIVE(DCC_GetChannelOwnerId);
	AMX_DECLARE_NATIVE(DCC_GetChannelParentId);
	AMX_DECLARE_NATIVE(DCC_GetStageInstanceTopic);
	AMX_DECLARE_NATIVE(DCC_GetStageInstancePrivacyLevel);

	// Wave C2: full create/PATCH channel via options_json
	// (rtc_region, video_quality_mode, permission_overwrites
	// array, forum defaults, thread fields) and computed
	// channel permissions for a member / role.
	AMX_DECLARE_NATIVE(DCC_CreateGuildChannelEx);
	AMX_DECLARE_NATIVE(DCC_ModifyChannelEx);
	AMX_DECLARE_NATIVE(DCC_FetchChannelMemberPermissions);
	AMX_DECLARE_NATIVE(DCC_FetchChannelRolePermissions);
}

// Null-terminated, for amx_Register(amx, channel_native_list, -1).
extern const AMX_NATIVE_INFO channel_native_list[];
