#pragma once

// Phase-2 guild-domain natives (guild core, bans, prune, widget,
// welcome screen, onboarding, templates, integrations, audit log,
// vanity URL, incident actions, MFA, voice regions, guild invites,
// message search, member verification, computed permissions).
//
// Integrator wiring (not done here, these files belong to other
// slices): add natives_guild.cpp to src/CMakeLists.txt SOURCES,
// #include "natives_guild.hpp" in src/main.cpp and merge
// guild_native_list into AmxLoad's amx_Register call (it is
// NULL-terminated, so register it as its own list), and paste
// src/inc/guild.inc.txt into discord-connector.inc.in.
//
// Conventions (same as the generic REST foundation in natives.cpp):
//  * Guild/user/role/integration ids are snowflake strings, so the
//    natives also work for guilds that are not in the object cache.
//  * Async natives return bool: true = request accepted/queued,
//    false = invalid arguments (nothing sent, no callback).
//  * The optional callback runs exactly once on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    with status = HTTP status (0 = never sent / network failure)
//    and body = raw JSON, truncated to 64 KiB. An empty callback
//    name is fire-and-forget (failures are only logged).
//  * audit_reason is sent as X-Audit-Log-Reason ("" for none).
//  * Existing handle-based natives (DCC_SetGuildName,
//    DCC_CreateGuildChannel, DCC_CreateGuildMemberBan, ...) are
//    unchanged; nothing here replaces or renames them.

#include "natives.hpp"

namespace Native
{
	// Guild core
	AMX_DECLARE_NATIVE(DCC_CreateGuild);
	AMX_DECLARE_NATIVE(DCC_FetchGuild);
	AMX_DECLARE_NATIVE(DCC_ModifyGuild);
	AMX_DECLARE_NATIVE(DCC_DeleteGuild);
	AMX_DECLARE_NATIVE(DCC_FetchGuildPreview);
	AMX_DECLARE_NATIVE(DCC_FetchGuildChannels);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildChannelPositions);
	AMX_DECLARE_NATIVE(DCC_FetchGuildActiveThreads);
	AMX_DECLARE_NATIVE(DCC_LeaveGuild);
	AMX_DECLARE_NATIVE(DCC_FetchCurrentUserGuilds);

	// Bans and prune
	AMX_DECLARE_NATIVE(DCC_FetchGuildBans);
	AMX_DECLARE_NATIVE(DCC_FetchGuildBan);
	AMX_DECLARE_NATIVE(DCC_CreateGuildBan);
	AMX_DECLARE_NATIVE(DCC_RemoveGuildBan);
	AMX_DECLARE_NATIVE(DCC_BulkBanGuildMembers);
	AMX_DECLARE_NATIVE(DCC_FetchGuildPruneCount);
	AMX_DECLARE_NATIVE(DCC_BeginGuildPrune);

	// Widget, vanity, welcome screen, onboarding
	AMX_DECLARE_NATIVE(DCC_FetchGuildVanityUrl);
	AMX_DECLARE_NATIVE(DCC_FetchGuildWidget);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildWidget);
	AMX_DECLARE_NATIVE(DCC_FetchGuildWidgetJson);
	AMX_DECLARE_NATIVE(DCC_FetchGuildWelcomeScreen);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildWelcomeScreen);
	AMX_DECLARE_NATIVE(DCC_FetchGuildOnboarding);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildOnboarding);

	// Templates
	AMX_DECLARE_NATIVE(DCC_CreateGuildTemplate);
	AMX_DECLARE_NATIVE(DCC_FetchGuildTemplates);
	AMX_DECLARE_NATIVE(DCC_FetchGuildTemplate);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildTemplate);
	AMX_DECLARE_NATIVE(DCC_SyncGuildTemplate);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildTemplate);
	AMX_DECLARE_NATIVE(DCC_CreateGuildFromTemplate);

	// Integrations, audit log, MFA, incident actions
	AMX_DECLARE_NATIVE(DCC_FetchGuildIntegrations);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildIntegration);
	AMX_DECLARE_NATIVE(DCC_FetchGuildAuditLog);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildMfaLevel);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildIncidentActions);

	// Invites, regions, search, verification, computed permissions
	AMX_DECLARE_NATIVE(DCC_FetchGuildInvites);
	AMX_DECLARE_NATIVE(DCC_FetchGuildVoiceRegions);
	AMX_DECLARE_NATIVE(DCC_FetchVoiceRegions);
	AMX_DECLARE_NATIVE(DCC_SearchGuildMessages);
	AMX_DECLARE_NATIVE(DCC_FetchGuildMemberVerification);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildMemberVerification);
	AMX_DECLARE_NATIVE(DCC_FetchGuildMemberPermissions);
	AMX_DECLARE_NATIVE(DCC_FetchGuildRolePermissions);

	// Synchronous helpers / cache getters
	AMX_DECLARE_NATIVE(DCC_GetGuildWidgetJsonUrl);
	AMX_DECLARE_NATIVE(DCC_GetGuildWidgetPngUrl);
	AMX_DECLARE_NATIVE(DCC_GetGuildDescription);
	AMX_DECLARE_NATIVE(DCC_GetGuildIcon);
	AMX_DECLARE_NATIVE(DCC_GetGuildBanner);
	AMX_DECLARE_NATIVE(DCC_GetGuildVanityUrlCode);
	AMX_DECLARE_NATIVE(DCC_GetGuildSystemChannelId);
	AMX_DECLARE_NATIVE(DCC_GetGuildVerificationLevel);
	AMX_DECLARE_NATIVE(DCC_GetGuildMfaLevel);
	AMX_DECLARE_NATIVE(DCC_GetGuildPremiumTier);
	AMX_DECLARE_NATIVE(DCC_GetGuildCachedMemberCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildEmojiCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildStickerCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildFeatureCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildFeature);
	AMX_DECLARE_NATIVE(DCC_IsGuildUserBanned);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildBanCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedInviteCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedInviteGuild);
	AMX_DECLARE_NATIVE(DCC_GetCachedInviteChannel);

	// Wave C4: remaining cached guild fields + features string
	AMX_DECLARE_NATIVE(DCC_GetGuildSplash);
	AMX_DECLARE_NATIVE(DCC_GetGuildDiscoverySplash);
	AMX_DECLARE_NATIVE(DCC_GetGuildPreferredLocale);
	AMX_DECLARE_NATIVE(DCC_GetGuildRulesChannelId);
	AMX_DECLARE_NATIVE(DCC_GetGuildPublicUpdatesChannelId);
	AMX_DECLARE_NATIVE(DCC_GetGuildAfkChannelId);
	AMX_DECLARE_NATIVE(DCC_GetGuildWidgetChannelId);
	AMX_DECLARE_NATIVE(DCC_GetGuildNsfwLevel);
	AMX_DECLARE_NATIVE(DCC_GetGuildExplicitContentFilter);
	AMX_DECLARE_NATIVE(DCC_GetGuildDefaultMessageNotifications);
	AMX_DECLARE_NATIVE(DCC_GetGuildAfkTimeout);
	AMX_DECLARE_NATIVE(DCC_GetGuildSystemChannelFlags);
	AMX_DECLARE_NATIVE(DCC_GetGuildApproximateMemberCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildApproximatePresenceCount);
	AMX_DECLARE_NATIVE(DCC_IsGuildWidgetEnabled);
	AMX_DECLARE_NATIVE(DCC_IsGuildPremiumProgressBarEnabled);
	AMX_DECLARE_NATIVE(DCC_GetGuildFeatures);
	AMX_DECLARE_NATIVE(DCC_HasGuildFeature);

	// Wave C4: CDN URL builders (synchronous, no request sent).
	// format "" = auto (a_ hash -> gif, else png), else
	// png/jpg/webp/gif; size 0 = none, else power of two 16..4096.
	AMX_DECLARE_NATIVE(DCC_GetGuildIconCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetGuildSplashCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetGuildDiscoverySplashCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetGuildBannerCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildIconUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildSplashUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildDiscoverySplashUrl);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildBannerUrl);
	AMX_DECLARE_NATIVE(DCC_GetEmojiCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetStickerCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetApplicationIconCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetApplicationCoverCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetTeamIconCdnUrl);
	AMX_DECLARE_NATIVE(DCC_GetAttachmentCdnUrl);

	// Wave C4: voice cache getters (filled by the voice dispatch
	// handlers in Guild.cpp; the voice token is never cached).
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceServerEndpoint);
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceChannelStatus);
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceChannelStartTime);
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceChannelId);
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceStateFlags);
	AMX_DECLARE_NATIVE(DCC_GetCachedVoiceRequestToSpeak);
}

// NULL-terminated registration list for the natives above.
extern const AMX_NATIVE_INFO guild_native_list[];
