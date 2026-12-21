#pragma once

// Member / role / user domain natives (phase 2, typed surface).
//
// Integrator wiring (this header is not included anywhere yet):
//   1. add src/natives_member.cpp + src/natives_member.hpp to
//      src/CMakeLists.txt SOURCES,
//   2. #include "natives_member.hpp" in src/main.cpp and register
//      member_native_list next to native_list in AmxLoad()
//      (amx_Register(amx, member_native_list, -1) after the existing
//      call, or merge the two tables),
//   3. paste src/inc/member.inc.txt into discord-connector.inc.in.
//
// Conventions shared by every REST native below (mirrors the generic
// DCC_SendRestRequest contract in natives.cpp):
//   * ids are Discord snowflakes as decimal strings, so objects that
//     are not in the cache can still be addressed; the older
//     handle-based natives (DCC_RemoveGuildMember, ...) are unchanged.
//   * the trailing (callback, format, ...) triple is optional:
//     callback == "" is fire-and-forget (failures are only logged).
//     Otherwise the public runs on the main thread as
//         public Callback(status, const body[], <format arguments...>)
//     with status = HTTP status (0 = never sent / network failure)
//     and body = raw JSON response, truncated to 64 KiB (logged).
//     Format specifiers follow the usual callback rules (d, i, f, b,
//     s, a+size); "r" is rejected because a reference cannot be held
//     across the asynchronous request.
//   * the native returns false when the arguments are invalid and
//     nothing was queued -- the callback is then NOT called. It
//     returns true once queued; the callback then runs exactly once
//     unless the script unloads first or the dispatcher is stopped
//     (both are logged, same as the generic REST natives).
//   * audit_reason (where present) is sent as X-Audit-Log-Reason;
//     "" means none. Maximum 512 chars, no control characters.
//   * options_json parameters are JSON objects whose keys/types are
//     validated against the endpoint's field set before anything is
//     sent; unknown keys are rejected. An absent key leaves the field
//     unchanged, an explicit JSON null clears nullable fields
//     (nick, channel_id, communication_disabled_until, avatar, ...).
//   * on a 2xx response the relevant cache (user / role / guild
//     member / DM channel) is refreshed on the main thread BEFORE
//     the callback runs, so handle-based getters already see the
//     new state inside the callback.

#include "natives.hpp"

namespace Native
{
	// --- guild members -------------------------------------------------
	AMX_DECLARE_NATIVE(DCC_FetchGuildMember);
	AMX_DECLARE_NATIVE(DCC_ListGuildMembers);
	AMX_DECLARE_NATIVE(DCC_SearchGuildMembers);
	AMX_DECLARE_NATIVE(DCC_AddGuildMember);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildMember);
	AMX_DECLARE_NATIVE(DCC_TimeoutGuildMember);
	AMX_DECLARE_NATIVE(DCC_ModifyCurrentGuildMember);
	AMX_DECLARE_NATIVE(DCC_FetchCurrentUserGuildMember);
	AMX_DECLARE_NATIVE(DCC_KickGuildMember);
	AMX_DECLARE_NATIVE(DCC_AddGuildMemberRoleById);
	AMX_DECLARE_NATIVE(DCC_RemoveGuildMemberRoleById);
	AMX_DECLARE_NATIVE(DCC_GetGuildVoiceState);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildVoiceState);

	// --- guild roles ---------------------------------------------------
	AMX_DECLARE_NATIVE(DCC_ListGuildRoles);
	AMX_DECLARE_NATIVE(DCC_FetchGuildRole);
	AMX_DECLARE_NATIVE(DCC_CreateGuildRoleEx);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildRole);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildRoleById);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildRolePositions);
	AMX_DECLARE_NATIVE(DCC_GetGuildRoleMemberCounts);
	// cache getters for role fields the original surface did not expose
	AMX_DECLARE_NATIVE(DCC_IsRoleManaged);
	AMX_DECLARE_NATIVE(DCC_GetRoleIcon);
	AMX_DECLARE_NATIVE(DCC_GetRoleUnicodeEmoji);
	AMX_DECLARE_NATIVE(DCC_GetRoleFlags);
	AMX_DECLARE_NATIVE(DCC_GetRoleTags);

	// --- users / DM / group DM / application role connection -----------
	AMX_DECLARE_NATIVE(DCC_FetchUser);
	AMX_DECLARE_NATIVE(DCC_FetchCurrentUser);
	AMX_DECLARE_NATIVE(DCC_ModifyCurrentUser);
	AMX_DECLARE_NATIVE(DCC_ListCurrentUserGuilds);
	AMX_DECLARE_NATIVE(DCC_LeaveGuild);
	AMX_DECLARE_NATIVE(DCC_CreateDMChannel);
	AMX_DECLARE_NATIVE(DCC_CreateGroupDMChannel);
	AMX_DECLARE_NATIVE(DCC_AddGroupDMRecipient);
	AMX_DECLARE_NATIVE(DCC_RemoveGroupDMRecipient);
	AMX_DECLARE_NATIVE(DCC_ListCurrentUserConnections);
	AMX_DECLARE_NATIVE(DCC_GetApplicationRoleConnection);
	AMX_DECLARE_NATIVE(DCC_UpdateApplicationRoleConnection);
	AMX_DECLARE_NATIVE(DCC_DeleteApplicationRoleConnection);
	// cache getters for user fields the original surface did not expose
	AMX_DECLARE_NATIVE(DCC_GetUserGlobalName);
	AMX_DECLARE_NATIVE(DCC_GetUserAvatar);
	AMX_DECLARE_NATIVE(DCC_GetUserBanner);
	AMX_DECLARE_NATIVE(DCC_GetUserAccentColor);
	AMX_DECLARE_NATIVE(DCC_GetUserFlags);
	AMX_DECLARE_NATIVE(DCC_GetUserPublicFlags);
	AMX_DECLARE_NATIVE(DCC_GetUserPremiumType);

	// --- permission bitfield helpers (synchronous) ---------------------
	// A Pawn cell is 32 bit, a Discord permission bitfield is 64 bit.
	// Permissions therefore travel as a decimal string (as Discord
	// sends them) and/or as a (low, high) pair of cells holding the
	// low/high 32 bits. See src/inc/member.inc.txt for the
	// DCC_PERMISSION_*_LO / *_HI constants. Note the argument order
	// here is (low, high); the pre-existing DCC_GetRolePermissions
	// uses (high, low) and is left untouched for compatibility.
	AMX_DECLARE_NATIVE(DCC_PermissionHas);
	AMX_DECLARE_NATIVE(DCC_PermissionHasAny);
	AMX_DECLARE_NATIVE(DCC_PermissionsToString);
	AMX_DECLARE_NATIVE(DCC_PermissionsFromString);

	// --- wave C4: member/user cache fields + CDN URL builders -------
	AMX_DECLARE_NATIVE(DCC_GetUserBannerColor);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberAvatar);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberBanner);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberFlags);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberJoinedAt);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberPremiumSince);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberCommunicationDisabledUntil);
	AMX_DECLARE_NATIVE(DCC_IsGuildMemberMuted);
	AMX_DECLARE_NATIVE(DCC_IsGuildMemberDeafened);
	AMX_DECLARE_NATIVE(DCC_IsGuildMemberPending);
	// CDN builders: format "" = auto (a_ hash -> gif, else png),
	// else png/jpg/webp/gif; size 0 = none, else a power of two
	// between 16 and 4096. Synchronous, no request sent.
	AMX_DECLARE_NATIVE(DCC_GetUserAvatarCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetUserBannerCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetDefaultAvatarCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetMemberAvatarCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetMemberBannerCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetRoleIconCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedUserAvatarUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedUserBannerUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedMemberAvatarUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedMemberBannerUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedRoleIconUrl);

	// --- wave D2: full bot presence, member presence cache,
	// shard info. Synchronous gateway natives (op 3), no
	// REST, no callback: false = invalid input, nothing
	// sent, previous presence kept. The last presence set
	// through any presence native is stored and replayed
	// after READY/RESUMED and reused as the identify
	// presence, so reconnects keep it. See
	// src/inc/member.inc.txt for the field contract.
	AMX_DECLARE_NATIVE(DCC_SetBotPresenceJson);
	AMX_DECLARE_NATIVE(DCC_SetBotActivityFull);
	AMX_DECLARE_NATIVE(DCC_GetMemberPresenceStatus);
	AMX_DECLARE_NATIVE(DCC_GetMemberPresenceJson);
	AMX_DECLARE_NATIVE(DCC_GetShardInfo);
}

// NULL-terminated registration table for the natives above, in the
// same shape as native_list in main.cpp.
extern const AMX_NATIVE_INFO member_native_list[];
