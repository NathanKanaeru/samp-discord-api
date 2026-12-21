#pragma once

#include "Singleton.hpp"
#include "types.hpp"

#include <atomic>
#include <cstddef>
#include <map>
#include <string>
#include <vector>
#include <json.hpp>

using json = nlohmann::json;

// One emoji object. The original pair (snowflake, name) is what
// DCC_CreateEmoji / reactions / components use; the remaining
// fields are filled for guild emoji cached from GUILD_CREATE /
// GUILD_EMOJIS_UPDATE / the typed REST natives in
// natives_emoji.cpp and stay at their defaults for locally
// created (unicode or ad-hoc custom) emoji.
class Emoji
{
public:
	Emoji(Snowflake_t const & id, std::string const & name);
	~Emoji() = default;

	// Merge a Discord emoji object into this entry. Type-strict:
	// absent or mistyped fields keep their previous value, so a
	// partial payload never wipes known data. guild_id is the
	// owning guild ("" when unknown / not a guild emoji); a
	// non-empty guild_id in the payload itself ("guild_id" is
	// present on some REST responses) wins over the argument.
	// Returns false when the object carries no usable snowflake
	// id and nothing was merged.
	bool Update(json const & data, Snowflake_t const & guild_id);

	inline Snowflake_t const& GetSnowflake() const
	{
		return _id;
	}
	inline std::string const& GetName() const
	{
		return _name;
	}
	inline Snowflake_t const& GetGuildId() const
	{
		return _guild_id;
	}
	// Owning application for application emoji cached from the
	// /applications/{id}/emojis natives ("" otherwise). A cached
	// emoji is guild-owned xor application-owned.
	inline Snowflake_t const& GetApplicationId() const
	{
		return _application_id;
	}
	inline void SetApplicationId(Snowflake_t const & application_id)
	{
		_application_id = application_id;
	}
	inline bool IsAnimated() const
	{
		return _animated;
	}
	inline bool IsAvailable() const
	{
		return _available;
	}
	inline bool IsManaged() const
	{
		return _managed;
	}
	inline bool RequireColons() const
	{
		return _require_colons;
	}
	// Role snowflakes the emoji is restricted to (empty = usable
	// by everyone). Only filled from guild payloads.
	inline std::vector<Snowflake_t> const& GetRoles() const
	{
		return _roles;
	}
private:
	// Strings/vectors are default-initialised and the bools have
	// in-class initialisers; Emoji has no POD field that could be
	// read uninitialised (audit-threading #7).
	Snowflake_t _id;
	std::string _name;
	Snowflake_t _guild_id;
	Snowflake_t _application_id;
	bool _animated = false;
	bool _available = true;
	bool _managed = false;
	bool _require_colons = true;
	std::vector<Snowflake_t> _roles;
};

// Cached sticker (guild sticker, or a standard/pack sticker seen
// through GET /stickers/{id} or the sticker-pack endpoints).
// Plain value type: stickers have no pawn handle, Pawn reads the
// cache by guild + offset or by snowflake (natives_emoji.cpp).
struct CachedSticker
{
	Snowflake_t id;
	Snowflake_t guild_id; // "" for standard (Nitro pack) stickers
	Snowflake_t pack_id;  // "" for guild stickers
	std::string name;
	std::string description;
	std::string tags;
	int format_type = 0; // DCC_STICKER_FORMAT_* (1 PNG .. 4 GIF)
	int type = 0;        // DCC_STICKER_TYPE_* (1 standard, 2 guild)
	bool available = true;
};

// Cached soundboard sound (guild sound, or a default sound when
// guild_id is empty).
struct CachedSoundboardSound
{
	Snowflake_t id;
	Snowflake_t guild_id; // "" for default sounds
	std::string name;
	double volume = 1.0;
	Snowflake_t emoji_id;   // "" when emoji_name is used / none
	std::string emoji_name; // unicode emoji, "" when emoji_id used
	bool available = true;
};

// Cache ownership/threading (audit-threading #2): every cache in
// this manager is only touched on the main thread -- natives run
// there, gateway handlers extract their payload on the network
// thread and Dispatch() the mutation, and REST response hooks run
// on the main thread before the Pawn callback. No locking.
//
// Guild emoji live in the same m_Emojis table as locally created
// emoji, so a cached guild emoji has a stable DCC_Emoji pawn id
// (DCC_GetEmojiName / DCC_GetEmojiId / reactions work on it) for
// as long as the guild keeps the emoji. m_GuildEmojis indexes
// guild snowflake -> emoji snowflake -> pawn id. Locally created
// emoji are deliberately not indexed: unicode emoji have an
// empty snowflake and the same custom emoji is created per
// reaction, so snowflake -> id is not a function for them.
//
// DCC_DeleteEmoji refuses guild-cached and application-cached
// emoji (the gateway / REST cache owns those entries; guild
// entries disappear on GUILD_EMOJIS_UPDATE / GUILD_DELETE / a
// successful DCC_DeleteGuildEmoji, application entries on a
// successful DCC_DeleteApplicationEmoji or a list replace).
// That also
// makes passing a cached emoji to DCC_CreateReaction safe: the
// reaction native's consume-and-delete step becomes a no-op for
// it instead of evicting the cache entry.
class EmojiManager : public Singleton<EmojiManager>
{
	friend class Singleton<EmojiManager>;
private:
	EmojiManager() = default;
	~EmojiManager() = default;

private:
	std::map<EmojiId_t, Emoji_t> m_Emojis;
	// Monotonic pawn-id allocation (audit-threading #12): emoji are
	// created/deleted per reaction, so smallest-free-id reuse made a
	// stale DCC_Emoji silently point at a different emoji. Ids are
	// now not reused until wrap past INT32_MAX; O(1) amortised.
	EmojiId_t m_NextEmojiId = 1;

	// guild snowflake -> emoji snowflake -> pawn id (in m_Emojis)
	std::map<Snowflake_t, std::map<Snowflake_t, EmojiId_t>>
		m_GuildEmojis;
	// application snowflake -> emoji snowflake -> pawn id.
	// Application emoji have no gateway events; this cache is
	// filled only by the typed REST natives in natives_emoji.cpp
	// (list/get/create/modify refresh, delete evicts).
	std::map<Snowflake_t, std::map<Snowflake_t, EmojiId_t>>
		m_ApplicationEmojis;
	// guild snowflake -> sticker snowflake -> sticker
	std::map<Snowflake_t, std::map<Snowflake_t, CachedSticker>>
		m_GuildStickers;
	// Every sticker seen, by snowflake (guild + standard/pack).
	std::map<Snowflake_t, CachedSticker> m_StickersById;
	// guild snowflake -> sound snowflake -> sound; the empty key
	// holds the default sounds (GET /soundboard-default-sounds).
	std::map<Snowflake_t,
		std::map<Snowflake_t, CachedSoundboardSound>>
		m_GuildSounds;

	// Initialize() idempotence, same pattern as GuildManager:
	// a second call must not register every handler twice.
	std::atomic<bool> m_HandlersRegistered{ false };

	EmojiId_t AllocateEmojiId();
	// Erase a guild emoji from m_Emojis + the guild index.
	// Internal: bypasses the DeleteEmoji guild-cache guard.
	void EraseGuildEmoji(Snowflake_t const & guild_id,
		Snowflake_t const & emoji_id);
	void EraseApplicationEmoji(Snowflake_t const & application_id,
		Snowflake_t const & emoji_id);

public:
	// Register the gateway handlers for this domain
	// (GUILD_CREATE / GUILD_DELETE cache fill+evict,
	// GUILD_EMOJIS_UPDATE / GUILD_STICKERS_UPDATE cache refresh
	// -- the DCC_OnGuildEmojisUpdate / DCC_OnGuildStickersUpdate
	// forwards stay GuildManager's and are not duplicated here,
	// the GUILD_SOUNDBOARD_* + SOUNDBOARD_SOUNDS forwards, and
	// DCC_OnChannelInfo). Call once from main.cpp next to the
	// other manager Initialize() calls, BEFORE
	// GuildManager::Initialize() so this manager's cache-refresh
	// dispatch is queued ahead of GuildManager's count forwards
	// and the cache is already current inside
	// DCC_OnGuildEmojisUpdate / DCC_OnGuildStickersUpdate.
	// Idempotent.
	void Initialize();

	EmojiId_t AddEmoji(Snowflake_t const & snowflake, std::string const & name);
	bool DeleteEmoji(EmojiId_t id);
	Emoji_t const& FindEmoji(EmojiId_t id);

	// ---- guild emoji cache (main thread only) ----
	// Replace the guild's whole emoji set (GUILD_CREATE,
	// GUILD_EMOJIS_UPDATE, GET /guilds/{id}/emojis). Emoji that
	// survive keep their pawn id; vanished ones are erased.
	void ReplaceGuildEmojis(Snowflake_t const & guild_id,
		json const & emojis);
	// Insert/refresh one emoji object; returns its pawn id or
	// INVALID_EMOJI_ID when the object has no usable id.
	EmojiId_t UpsertGuildEmoji(Snowflake_t const & guild_id,
		json const & emoji);
	void RemoveGuildEmoji(Snowflake_t const & guild_id,
		Snowflake_t const & emoji_id);
	std::size_t CachedGuildEmojiCount(
		Snowflake_t const & guild_id) const;
	// Pawn id of the offset-th cached emoji of the guild
	// (ordered by snowflake), INVALID_EMOJI_ID out of range.
	EmojiId_t CachedGuildEmojiAt(Snowflake_t const & guild_id,
		std::size_t offset) const;
	EmojiId_t FindGuildEmoji(Snowflake_t const & guild_id,
		Snowflake_t const & emoji_id) const;

	// ---- application emoji cache (main thread only) ----
	// Same shape as the guild cache above, keyed by application
	// snowflake. Replace* is the list endpoint, Upsert* the
	// get/create/modify object, Remove* a successful delete.
	void ReplaceApplicationEmojis(
		Snowflake_t const & application_id, json const & emojis);
	EmojiId_t UpsertApplicationEmoji(
		Snowflake_t const & application_id, json const & emoji);
	void RemoveApplicationEmoji(
		Snowflake_t const & application_id,
		Snowflake_t const & emoji_id);
	std::size_t CachedApplicationEmojiCount(
		Snowflake_t const & application_id) const;
	EmojiId_t CachedApplicationEmojiAt(
		Snowflake_t const & application_id, std::size_t offset) const;
	EmojiId_t FindApplicationEmoji(
		Snowflake_t const & application_id,
		Snowflake_t const & emoji_id) const;

	// ---- sticker cache (main thread only) ----
	void ReplaceGuildStickers(Snowflake_t const & guild_id,
		json const & stickers);
	// Insert/refresh one sticker object. guild_id is a hint for
	// payloads that omit it (guild sticker endpoints); the
	// object's own guild_id/pack_id win when present. Returns
	// false when the object has no usable id.
	bool UpsertSticker(json const & sticker,
		Snowflake_t const & guild_id_hint);
	void RemoveGuildSticker(Snowflake_t const & guild_id,
		Snowflake_t const & sticker_id);
	std::size_t CachedGuildStickerCount(
		Snowflake_t const & guild_id) const;
	bool CachedGuildStickerAt(Snowflake_t const & guild_id,
		std::size_t offset, CachedSticker & out) const;
	bool FindCachedSticker(Snowflake_t const & sticker_id,
		CachedSticker & out) const;

	// ---- soundboard cache (main thread only) ----
	// guild_id "" replaces the default-sounds set.
	void ReplaceGuildSounds(Snowflake_t const & guild_id,
		json const & sounds);
	// Insert/refresh one sound object (its guild_id decides the
	// bucket; absent/null guild_id = default sound). Returns
	// false when the object has no usable id.
	bool UpsertSound(json const & sound);
	void RemoveGuildSound(Snowflake_t const & guild_id,
		Snowflake_t const & sound_id);
	std::size_t CachedGuildSoundCount(
		Snowflake_t const & guild_id) const;
	bool CachedGuildSoundAt(Snowflake_t const & guild_id,
		std::size_t offset, CachedSoundboardSound & out) const;

	// Drop every cached emoji/sticker/sound of a guild
	// (GUILD_DELETE when the bot left / was removed).
	void EvictGuild(Snowflake_t const & guild_id);
};
