#pragma once

// Phase-2 emoji / sticker / soundboard natives
// (docs/API-COVERAGE.md: emoji guild, sticker, soundboard, plus
// the op 31 / op 4 / op 43 gateway sends). Implemented in
// natives_emoji.cpp with the same AMX_DEFINE_NATIVE_IMPL guard
// pattern as natives.cpp; declared here instead of natives.hpp so
// the domain slice stays self-contained. The coordinator merges
// emoji_native_list into the plugin's native table (main.cpp),
// adds natives_emoji.cpp to the build, pastes
// src/inc/emoji.inc.txt into discord-connector.inc.in, and calls
// EmojiManager::Get()->Initialize() BEFORE
// GuildManager::Get()->Initialize() (see Emoji.hpp). Nothing here
// changes an existing native: DCC_CreateEmoji / DCC_DeleteEmoji /
// DCC_GetEmojiName keep their signatures, and DCC_DeleteEmoji
// only gains a refusal for guild-cached emoji (gateway-owned
// cache entries).
//
// Conventions for every REST native below (identical to the
// message domain):
//  * Objects are addressed by snowflake string, not pawn id, so
//    uncached guilds/emoji/stickers/sounds work.
//  * The Pawn callback runs on the main thread as
//        public Callback(status, const body[], <format arguments...>)
//    exactly like DCC_SendRestRequest: status is the HTTP status
//    (0 = never sent / network failure / local file error), body
//    is the raw JSON response truncated to 64 KiB. An empty
//    callback name is fire-and-forget (failures are only logged).
//  * The native returns false on invalid arguments (nothing is
//    sent, no callback). Once it returns true, a given callback
//    is invoked exactly once, including on HTTP/local failure --
//    unless the script unloads first or the dispatcher queue is
//    full/stopped, which is logged.
//  * Successful (2xx) responses also refresh the EmojiManager
//    caches before the callback runs, so the DCC_GetCached*
//    getters already see the new state inside the callback.
//  * audit_reason, where present, is sent as X-Audit-Log-Reason
//    ("" for none, max 512 chars, no control characters).
//  * The three gateway natives (DCC_RequestSoundboardSounds,
//    DCC_UpdateVoiceState, DCC_RequestChannelInfo) have no
//    callback: they return false on invalid arguments or when
//    the payload could not be queued, true once queued. Answers
//    arrive as forwards (DCC_OnSoundboardSounds,
//    DCC_OnChannelInfo, voice-state forwards) or not at all when
//    the gateway is disconnected / rate-limited.

#include "natives.hpp"

namespace Native
{
	// Application emoji (wave C3; application_id "" = this
	// bot's application, resolved after READY like the automod
	// domain; before that the callback fires once with status 0)
	AMX_DECLARE_NATIVE(DCC_FetchApplicationEmojis);
	AMX_DECLARE_NATIVE(DCC_CreateApplicationEmoji);
	AMX_DECLARE_NATIVE(DCC_FetchApplicationEmoji);
	AMX_DECLARE_NATIVE(DCC_ModifyApplicationEmoji);
	AMX_DECLARE_NATIVE(DCC_DeleteApplicationEmoji);

	// Guild emoji
	AMX_DECLARE_NATIVE(DCC_FetchGuildEmojis);
	AMX_DECLARE_NATIVE(DCC_CreateGuildEmoji);
	AMX_DECLARE_NATIVE(DCC_FetchGuildEmoji);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildEmoji);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildEmoji);

	// Stickers (guild + standard / Nitro packs)
	AMX_DECLARE_NATIVE(DCC_FetchGuildStickers);
	AMX_DECLARE_NATIVE(DCC_CreateGuildSticker);
	AMX_DECLARE_NATIVE(DCC_FetchGuildSticker);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildSticker);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildSticker);
	AMX_DECLARE_NATIVE(DCC_FetchSticker);
	AMX_DECLARE_NATIVE(DCC_FetchStickerPacks);
	AMX_DECLARE_NATIVE(DCC_FetchStickerPack);

	// Soundboard
	AMX_DECLARE_NATIVE(DCC_FetchSoundboardDefaultSounds);
	AMX_DECLARE_NATIVE(DCC_FetchGuildSoundboardSounds);
	AMX_DECLARE_NATIVE(DCC_CreateGuildSoundboardSound);
	AMX_DECLARE_NATIVE(DCC_FetchGuildSoundboardSound);
	AMX_DECLARE_NATIVE(DCC_ModifyGuildSoundboardSound);
	AMX_DECLARE_NATIVE(DCC_DeleteGuildSoundboardSound);
	AMX_DECLARE_NATIVE(DCC_SendSoundboardSound);

	// Gateway sends (op 31 / op 4 / op 43)
	AMX_DECLARE_NATIVE(DCC_RequestSoundboardSounds);
	AMX_DECLARE_NATIVE(DCC_UpdateVoiceState);
	AMX_DECLARE_NATIVE(DCC_RequestChannelInfo);

	// Cache getters (EmojiManager; no request is sent)
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildEmojiCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildEmoji);
	AMX_DECLARE_NATIVE(DCC_GetCachedApplicationEmojiCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedApplicationEmoji);
	AMX_DECLARE_NATIVE(DCC_GetEmojiId);
	AMX_DECLARE_NATIVE(DCC_IsEmojiAnimated);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildStickerCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildSticker);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildSoundCount);
	AMX_DECLARE_NATIVE(DCC_GetCachedGuildSound);
}

// Null-terminated {name, function} table for the natives above,
// defined in natives_emoji.cpp. Merge into main.cpp's
// native_list (copy the entries, or register this table alongside
// it with amx_Register(amx, emoji_native_list, -1)).
extern const AMX_NATIVE_INFO emoji_native_list[];
