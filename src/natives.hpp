#pragma once

#include "sdk.hpp"

#define AMX_DECLARE_NATIVE(native) \
	cell AMX_NATIVE_CALL native(AMX *amx, cell *params)

#define AMX_DEFINE_NATIVE(native) \
	{#native, Native::native},

// Crash guard for the Pawn boundary (audit-threading #8/#17). Every native
// definition in natives.cpp goes through AMX_DEFINE_NATIVE_IMPL, which
// generates the public Native::DCC_* entry point as a thin wrapper around
// the real body (a static *_impl function):
//   * CHECK_PARAMS validates params[0] (argument count in bytes) against
//     the minimum the body actually reads, so a gamemode compiled against
//     an older/newer include returns 0 instead of reading past the
//     arguments it sent. The minimum counts defaulted arguments too,
//     because the bodies read them unconditionally and the Pawn compiler
//     always sends defaults from the current include; variadic callback
//     arguments are not counted (Callback::Prepare validates those).
//   * Any C++ exception escaping the body is caught, logged (sampled) and
//     turned into a 0 return instead of unwinding through the plugin ABI
//     into the server. Side effects already performed before the throw
//     are not rolled back.
// Signatures of the original 143 natives are unchanged; the generic
// REST / JSON natives added in phase 2 follow the same pattern.
namespace NativeGuard
{
	typedef cell (*ImplFn)(AMX *amx, cell *params);
	bool CheckParams(const char *native_name, int min_params, cell *params);
	cell Run(const char *native_name, int min_params, ImplFn impl,
		AMX *amx, cell *params);
}

// Expects a `cell *params` in scope; returns 0 from the enclosing
// function when fewer than min_params arguments were sent.
#define CHECK_PARAMS(native_name, min_params) \
	do { \
		if (!NativeGuard::CheckParams(native_name, min_params, params)) \
			return 0; \
	} while (0)

#define AMX_DEFINE_NATIVE_IMPL(native, min_params) \
	static cell native##_impl(AMX *amx, cell *params); \
	cell AMX_NATIVE_CALL Native::native(AMX *amx, cell *params) \
	{ \
		return NativeGuard::Run(#native, min_params, &native##_impl, amx, params); \
	} \
	static cell native##_impl(AMX *amx, cell *params)


namespace Native
{
	//AMX_DECLARE_NATIVE(native_name);
	AMX_DECLARE_NATIVE(DCC_FindChannelByName);
	AMX_DECLARE_NATIVE(DCC_FindChannelById);
	AMX_DECLARE_NATIVE(DCC_GetChannelId);
	AMX_DECLARE_NATIVE(DCC_GetChannelType);
	AMX_DECLARE_NATIVE(DCC_GetChannelGuild);
	AMX_DECLARE_NATIVE(DCC_GetChannelName);
	AMX_DECLARE_NATIVE(DCC_GetChannelTopic);
	AMX_DECLARE_NATIVE(DCC_GetChannelPosition);
	AMX_DECLARE_NATIVE(DCC_IsChannelNsfw);
	AMX_DECLARE_NATIVE(DCC_GetChannelParentCategory);
	AMX_DECLARE_NATIVE(DCC_SendChannelMessage);
	AMX_DECLARE_NATIVE(DCC_SetChannelName);
	AMX_DECLARE_NATIVE(DCC_SetChannelTopic);
	AMX_DECLARE_NATIVE(DCC_SetChannelPosition);
	AMX_DECLARE_NATIVE(DCC_SetChannelNsfw);
	AMX_DECLARE_NATIVE(DCC_SetChannelParentCategory);
	AMX_DECLARE_NATIVE(DCC_DeleteChannel);

	AMX_DECLARE_NATIVE(DCC_GetMessageId);
	AMX_DECLARE_NATIVE(DCC_GetMessageChannel);
	AMX_DECLARE_NATIVE(DCC_GetMessageAuthor);
	AMX_DECLARE_NATIVE(DCC_GetMessageContent);
	AMX_DECLARE_NATIVE(DCC_IsMessageTts);
	AMX_DECLARE_NATIVE(DCC_IsMessageMentioningEveryone);
	AMX_DECLARE_NATIVE(DCC_GetMessageUserMentionCount);
	AMX_DECLARE_NATIVE(DCC_GetMessageUserMention);
	AMX_DECLARE_NATIVE(DCC_GetMessageRoleMentionCount);
	AMX_DECLARE_NATIVE(DCC_GetMessageRoleMention);
	AMX_DECLARE_NATIVE(DCC_DeleteMessage);
	AMX_DECLARE_NATIVE(DCC_GetCreatedMessage);

	AMX_DECLARE_NATIVE(DCC_FindUserByName);
	AMX_DECLARE_NATIVE(DCC_FindUserById);
	AMX_DECLARE_NATIVE(DCC_GetUserId);
	AMX_DECLARE_NATIVE(DCC_GetUserName);
	AMX_DECLARE_NATIVE(DCC_GetUserDiscriminator);
	AMX_DECLARE_NATIVE(DCC_IsUserBot);
	AMX_DECLARE_NATIVE(DCC_IsUserVerified);

	AMX_DECLARE_NATIVE(DCC_FindRoleByName);
	AMX_DECLARE_NATIVE(DCC_FindRoleById);
	AMX_DECLARE_NATIVE(DCC_GetRoleId);
	AMX_DECLARE_NATIVE(DCC_GetRoleName);
	AMX_DECLARE_NATIVE(DCC_GetRoleColor);
	AMX_DECLARE_NATIVE(DCC_GetRolePermissions);
	AMX_DECLARE_NATIVE(DCC_IsRoleHoist);
	AMX_DECLARE_NATIVE(DCC_GetRolePosition);
	AMX_DECLARE_NATIVE(DCC_IsRoleMentionable);

	AMX_DECLARE_NATIVE(DCC_FindGuildByName);
	AMX_DECLARE_NATIVE(DCC_FindGuildById);
	AMX_DECLARE_NATIVE(DCC_GetGuildId);
	AMX_DECLARE_NATIVE(DCC_GetGuildName);
	AMX_DECLARE_NATIVE(DCC_GetGuildOwnerId);
	AMX_DECLARE_NATIVE(DCC_GetGuildRole);
	AMX_DECLARE_NATIVE(DCC_GetGuildRoleCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildMember);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberCount);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberVoiceChannel);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberNickname);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberRole);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberRoleCount);
	AMX_DECLARE_NATIVE(DCC_HasGuildMemberRole);
	AMX_DECLARE_NATIVE(DCC_GetGuildMemberStatus);
	AMX_DECLARE_NATIVE(DCC_GetGuildChannel);
	AMX_DECLARE_NATIVE(DCC_GetGuildChannelCount);
	AMX_DECLARE_NATIVE(DCC_GetAllGuilds);
	AMX_DECLARE_NATIVE(DCC_SetGuildName);
	AMX_DECLARE_NATIVE(DCC_CreateGuildChannel);
	AMX_DECLARE_NATIVE(DCC_GetCreatedGuildChannel);
	AMX_DECLARE_NATIVE(DCC_SetGuildMemberNickname);
	AMX_DECLARE_NATIVE(DCC_SetGuildMemberVoiceChannel);
	AMX_DECLARE_NATIVE(DCC_AddGuildMemberRole);
	AMX_DECLARE_NATIVE(DCC_RemoveGuildMemberRole);
	AMX_DECLARE_NATIVE(DCC_RemoveGuildMember);
	AMX_DECLARE_NATIVE(DCC_CreateGuildMemberBan);
	AMX_DECLARE_NATIVE(DCC_RemoveGuildMemberBan);
	AMX_DECLARE_NATIVE(DCC_SetGuildRolePosition);
	AMX_DECLARE_NATIVE(DCC_SetGuildRoleName);
	AMX_DECLARE_NATIVE(DCC_SetGuildRolePermissions);
	AMX_DECLARE_NATIVE(DCC_SetGuildRoleColor);
	AMX_DECLARE_NATIVE(DCC_SetGuildRoleHoist);
	AMX_DECLARE_NATIVE(DCC_SetGuildRoleMentionable);
	AMX_DECLARE_NATIVE(DCC_CreateGuildRole);
	AMX_DECLARE_NATIVE(DCC_GetCreatedGuildRole);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildRole);

	AMX_DECLARE_NATIVE(DCC_GetBotPresenceStatus);
	AMX_DECLARE_NATIVE(DCC_TriggerBotTypingIndicator);
	AMX_DECLARE_NATIVE(DCC_SetBotNickname);
	AMX_DECLARE_NATIVE(DCC_CreatePrivateChannel);
	AMX_DECLARE_NATIVE(DCC_GetCreatedPrivateChannel);
	AMX_DECLARE_NATIVE(DCC_SetBotPresenceStatus);
	AMX_DECLARE_NATIVE(DCC_SetBotActivity);

	AMX_DECLARE_NATIVE(DCC_EscapeMarkdown);

	AMX_DECLARE_NATIVE(DCC_CreateEmbed);
	AMX_DECLARE_NATIVE(DCC_DeleteEmbed);
	AMX_DECLARE_NATIVE(DCC_SendChannelEmbedMessage);
	AMX_DECLARE_NATIVE(DCC_AddEmbedField);
	AMX_DECLARE_NATIVE(DCC_SetEmbedTitle);
	AMX_DECLARE_NATIVE(DCC_SetEmbedDescription);
	AMX_DECLARE_NATIVE(DCC_SetEmbedUrl);
	AMX_DECLARE_NATIVE(DCC_SetEmbedTimestamp);
	AMX_DECLARE_NATIVE(DCC_SetEmbedColor);
	AMX_DECLARE_NATIVE(DCC_SetEmbedFooter);
	AMX_DECLARE_NATIVE(DCC_SetEmbedThumbnail);
	AMX_DECLARE_NATIVE(DCC_SetEmbedImage);

	AMX_DECLARE_NATIVE(DCC_DeleteInternalMessage);

	AMX_DECLARE_NATIVE(DCC_CreateEmoji);
	AMX_DECLARE_NATIVE(DCC_DeleteEmoji);
	AMX_DECLARE_NATIVE(DCC_GetEmojiName);

	AMX_DECLARE_NATIVE(DCC_CreateReaction);
	AMX_DECLARE_NATIVE(DCC_DeleteMessageReaction);

	AMX_DECLARE_NATIVE(DCC_EditMessage);
	AMX_DECLARE_NATIVE(DCC_SetMessagePersistent);
	AMX_DECLARE_NATIVE(DCC_CacheChannelMessage);

	AMX_DECLARE_NATIVE(DCC_CreateCommand);
	AMX_DECLARE_NATIVE(DCC_AddCommandOption);
	AMX_DECLARE_NATIVE(DCC_GetInteractionOptionCount);
	AMX_DECLARE_NATIVE(DCC_GetInteractionOption);
	AMX_DECLARE_NATIVE(DCC_GetInteractionMentionCount);
	AMX_DECLARE_NATIVE(DCC_GetInteractionMention);
	AMX_DECLARE_NATIVE(DCC_GetInteractionContent);
	AMX_DECLARE_NATIVE(DCC_GetInteractionChannel);
	AMX_DECLARE_NATIVE(DCC_GetInteractionGuild);
	AMX_DECLARE_NATIVE(DCC_SendInteractionEmbed);
	AMX_DECLARE_NATIVE(DCC_SendInteractionMessage);
	AMX_DECLARE_NATIVE(DCC_DeleteCommand);

	AMX_DECLARE_NATIVE(DCC_CreateButton);
	AMX_DECLARE_NATIVE(DCC_CreateSelectMenu);
	AMX_DECLARE_NATIVE(DCC_AddSelectMenuOption);
	AMX_DECLARE_NATIVE(DCC_CreateTextInput);
	AMX_DECLARE_NATIVE(DCC_CreateFileUpload);
	AMX_DECLARE_NATIVE(DCC_CreateActionRow);
	AMX_DECLARE_NATIVE(DCC_AddComponentToActionRow);

	AMX_DECLARE_NATIVE(DCC_CreateModal);
	AMX_DECLARE_NATIVE(DCC_AddModalInput);
	AMX_DECLARE_NATIVE(DCC_AddModalComponent);
	AMX_DECLARE_NATIVE(DCC_SendInteractionModal);

	AMX_DECLARE_NATIVE(DCC_SendChannelMessageEx);

	AMX_DECLARE_NATIVE(DCC_GetInteractionMenuValue);
	AMX_DECLARE_NATIVE(DCC_GetInteractionMenuCount);
	AMX_DECLARE_NATIVE(DCC_GetModalInputValue);
	AMX_DECLARE_NATIVE(DCC_GetModalSelectCount);
	AMX_DECLARE_NATIVE(DCC_GetModalSelectValue);
	AMX_DECLARE_NATIVE(DCC_GetModalAttachmentCount);
	AMX_DECLARE_NATIVE(DCC_GetModalAttachmentId);
	AMX_DECLARE_NATIVE(DCC_GetModalAttachmentUrl);

	// Generic REST foundation (phase 2): any Discord API v10 route plus
	// JSON helpers for processing the response body in Pawn.
	AMX_DECLARE_NATIVE(DCC_SendRestRequest);
	AMX_DECLARE_NATIVE(DCC_SendRestRequestEx);
	AMX_DECLARE_NATIVE(DCC_UploadRestFile);
	AMX_DECLARE_NATIVE(DCC_JsonGetString);
	AMX_DECLARE_NATIVE(DCC_JsonGetInt);
	AMX_DECLARE_NATIVE(DCC_JsonGetFloat);
	AMX_DECLARE_NATIVE(DCC_JsonGetBool);
	AMX_DECLARE_NATIVE(DCC_JsonHas);
	AMX_DECLARE_NATIVE(DCC_JsonArraySize);
	AMX_DECLARE_NATIVE(DCC_JsonGetRaw);
}
