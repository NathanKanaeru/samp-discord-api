#pragma once

// Phase-2 message-domain natives (docs/API-COVERAGE.md: message /
// reaction / pin / poll). Implemented in natives_message.cpp with
// the same AMX_DEFINE_NATIVE_IMPL guard pattern as natives.cpp;
// declared here instead of natives.hpp so the domain slice stays
// self-contained. The coordinator merges message_native_list into
// the plugin's native table (main.cpp) and adds natives_message.cpp
// to the build; nothing here changes an existing native.
//
// Conventions for every REST native below:
//  * Objects are addressed by snowflake string (fetch-by-id), not
//    by pawn id, so uncached messages/channels work. The cached-
//    object natives (DCC_DeleteMessage, DCC_EditMessage,
//    DCC_CreateReaction, ...) keep their existing signatures.
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    exactly like DCC_SendRestRequest: status is the HTTP status
//    (0 = never sent / network failure / local file error), body is
//    the raw JSON response truncated to 64 KiB. An empty callback
//    name is fire-and-forget (failures are only logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback is
//    invoked exactly once, including on HTTP/local failure --
//    unless the script unloads first or the dispatcher queue is
//    full/stopped, which is logged (same rule as the generic REST
//    natives).
//  * audit_reason, where present, is sent as X-Audit-Log-Reason
//    ("" for none, max 512 chars, no control characters).

#include "natives.hpp"

namespace Native
{
	// Fetch / history
	AMX_DECLARE_NATIVE(DCC_FetchMessage);
	AMX_DECLARE_NATIVE(DCC_FetchChannelMessages);

	// Send (reply reference / allowed mentions / stickers / file / poll)
	AMX_DECLARE_NATIVE(DCC_SendMessageEx);
	AMX_DECLARE_NATIVE(DCC_SendMessageWithAttachment);
	AMX_DECLARE_NATIVE(DCC_CreatePollMessage);

	// Edit / delete / crosspost
	AMX_DECLARE_NATIVE(DCC_EditMessageById);
	AMX_DECLARE_NATIVE(DCC_DeleteMessageById);
	AMX_DECLARE_NATIVE(DCC_BulkDeleteMessages);
	AMX_DECLARE_NATIVE(DCC_CrosspostMessage);

	// Pins
	AMX_DECLARE_NATIVE(DCC_PinMessage);
	AMX_DECLARE_NATIVE(DCC_UnpinMessage);
	AMX_DECLARE_NATIVE(DCC_FetchChannelPins);

	// Reactions
	AMX_DECLARE_NATIVE(DCC_AddMessageReaction);
	AMX_DECLARE_NATIVE(DCC_RemoveOwnMessageReaction);
	AMX_DECLARE_NATIVE(DCC_RemoveUserMessageReaction);
	AMX_DECLARE_NATIVE(DCC_RemoveAllMessageReactions);
	AMX_DECLARE_NATIVE(DCC_RemoveMessageEmojiReactions);
	AMX_DECLARE_NATIVE(DCC_FetchMessageReactions);

	// Polls
	AMX_DECLARE_NATIVE(DCC_FetchPollAnswerVoters);
	AMX_DECLARE_NATIVE(DCC_EndPoll);

	// Cached-message field getters (phase-2 fields)
	AMX_DECLARE_NATIVE(DCC_GetMessageType);
	AMX_DECLARE_NATIVE(DCC_IsMessagePinned);
	AMX_DECLARE_NATIVE(DCC_GetMessageTimestamp);
	AMX_DECLARE_NATIVE(DCC_GetMessageEditedTimestamp);
	AMX_DECLARE_NATIVE(DCC_GetMessageFlags);
	AMX_DECLARE_NATIVE(DCC_GetMessageAttachmentCount);
	AMX_DECLARE_NATIVE(DCC_GetMessageEmbedCount);
	AMX_DECLARE_NATIVE(DCC_HasMessagePoll);

	// Wave C2: full create/edit (options_json + multi-attachment
	// multipart), full guild message search, widget PNG fetch.
	// Search/widget sit in this domain because natives_guild.cpp
	// was outside the wave's edit scope; see natives_message.cpp.
	AMX_DECLARE_NATIVE(DCC_SendMessageFull);
	AMX_DECLARE_NATIVE(DCC_EditMessageFull);
	AMX_DECLARE_NATIVE(DCC_SearchGuildMessagesEx);
	AMX_DECLARE_NATIVE(DCC_FetchGuildWidgetPng);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_message.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, message_native_list, -1)).
extern const AMX_NATIVE_INFO message_native_list[];
