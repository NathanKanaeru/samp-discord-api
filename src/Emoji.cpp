#include "Emoji.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <set>
#include <utility>

// Thread model (audit-threading #2): every cache in EmojiManager
// is only mutated and read on the main SA-MP thread. Gateway
// handlers below extract/validate fields on the WebSocket thread
// and Dispatch() the cache mutation + Pawn forward; dispatched
// lambdas re-resolve the manager via Peek() instead of capturing
// a raw `this`, so work queued before a teardown/rebuild cannot
// touch a destroyed manager (and never resurrects one via Get()).

namespace
{
	// Cache bounds. Discord's own caps are far below these (emoji
	// 50-250 per guild by boost tier, stickers 5-60, sounds ~8);
	// the caps only stop a malformed/hostile payload from growing
	// the caches without limit.
	constexpr std::size_t kMaxCachedEmojisPerGuild = 2000;
	constexpr std::size_t kMaxCachedEmojisPerApplication = 2000;
	constexpr std::size_t kMaxCachedStickersPerGuild = 1000;
	constexpr std::size_t kMaxCachedSoundsPerGuild = 1000;
	constexpr std::size_t kMaxCachedStickersById = 10000;
	constexpr std::size_t kMaxCachedNameLength = 128;
	constexpr std::size_t kMaxCachedTextLength = 512;
	// CHANNEL_INFO forward body cap, same 64 KiB as REST bodies.
	constexpr std::size_t kMaxChannelInfoJson = 64 * 1024;

	bool GetSnowflakeField(json const &data, const char *key,
		Snowflake_t &dest)
	{
		return utils::TryGetJsonString(data, key, dest)
			&& utils::IsValidSnowflake(dest);
	}

	std::string CappedString(std::string value, std::size_t cap)
	{
		if (value.size() > cap)
			value.resize(cap);
		return value;
	}

	// Optional string field, capped; absent/mistyped keeps `dest`.
	void UpdateCappedString(json const &data, const char *key,
		std::string &dest, std::size_t cap)
	{
		std::string value;
		if (utils::TryGetJsonString(data, key, value))
			dest = CappedString(std::move(value), cap);
	}

	void UpdateBoolField(json const &data, const char *key, bool &dest)
	{
		bool value = false;
		if (utils::TryGetJsonBool(data, key, value))
			dest = value;
	}

	void UpdateIntField(json const &data, const char *key, int &dest)
	{
		std::int64_t value = 0;
		if (utils::TryGetJsonInt(data, key, value)
			&& value >= -1000000000LL && value <= 1000000000LL)
			dest = static_cast<int>(value);
	}

	void DispatchToMain(std::function<void()> &&func, const char *what)
	{
		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr || !dispatcher->Dispatch(std::move(func)))
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"{} dispatch dropped (dispatcher full/stopped)", what);
	}

	// Parse one sticker object into `out` (merged over its
	// previous value). False = no usable snowflake id.
	bool ParseSticker(json const &data,
		Snowflake_t const &guild_id_hint, CachedSticker &out)
	{
		Snowflake_t id;
		if (!GetSnowflakeField(data, "id", id))
			return false;
		out.id = id;
		Snowflake_t guild_id;
		if (GetSnowflakeField(data, "guild_id", guild_id))
			out.guild_id = guild_id;
		else if (!guild_id_hint.empty())
			out.guild_id = guild_id_hint;
		Snowflake_t pack_id;
		if (GetSnowflakeField(data, "pack_id", pack_id))
			out.pack_id = pack_id;
		UpdateCappedString(data, "name", out.name,
			kMaxCachedNameLength);
		UpdateCappedString(data, "description", out.description,
			kMaxCachedTextLength);
		UpdateCappedString(data, "tags", out.tags,
			kMaxCachedTextLength);
		UpdateIntField(data, "format_type", out.format_type);
		UpdateIntField(data, "type", out.type);
		UpdateBoolField(data, "available", out.available);
		return true;
	}

	// Parse one soundboard sound object into `out` (merged over
	// its previous value). False = no usable snowflake id.
	bool ParseSound(json const &data, CachedSoundboardSound &out)
	{
		Snowflake_t id;
		if (!GetSnowflakeField(data, "sound_id", id)
			&& !GetSnowflakeField(data, "id", id))
			return false;
		out.id = id;
		// guild_id is null for default sounds. An explicit null
		// moves the sound to the default bucket, a valid
		// snowflake moves it into that guild, absence keeps the
		// previous bucket.
		auto const guild_id_it = data.find("guild_id");
		if (guild_id_it != data.end())
		{
			Snowflake_t guild_id;
			out.guild_id = GetSnowflakeField(data, "guild_id",
				guild_id) ? guild_id : Snowflake_t();
		}
		UpdateCappedString(data, "name", out.name,
			kMaxCachedNameLength);
		double volume = 0.0;
		if (utils::TryGetJsonDouble(data, "volume", volume)
			&& volume >= 0.0 && volume <= 1.0)
			out.volume = volume;
		// emoji_id / emoji_name are nullable; an explicit null
		// clears the stored value, absence keeps it.
		auto const emoji_id_it = data.find("emoji_id");
		if (emoji_id_it != data.end())
		{
			Snowflake_t emoji_id;
			out.emoji_id = GetSnowflakeField(data, "emoji_id",
				emoji_id) ? emoji_id : Snowflake_t();
		}
		auto const emoji_name_it = data.find("emoji_name");
		if (emoji_name_it != data.end())
		{
			std::string emoji_name;
			out.emoji_name = utils::TryGetJsonString(data,
				"emoji_name", emoji_name)
				? CappedString(std::move(emoji_name),
					kMaxCachedNameLength)
				: std::string();
		}
		UpdateBoolField(data, "available", out.available);
		return true;
	}
} // namespace

Emoji::Emoji(Snowflake_t const& id, std::string const& name) :
	_id(id),
	_name(name)
{
}

bool Emoji::Update(json const &data, Snowflake_t const &guild_id)
{
	Snowflake_t id;
	if (!GetSnowflakeField(data, "id", id))
		return false;
	_id = id;
	UpdateCappedString(data, "name", _name, kMaxCachedNameLength);
	Snowflake_t payload_guild_id;
	if (GetSnowflakeField(data, "guild_id", payload_guild_id))
		_guild_id = payload_guild_id;
	else if (!guild_id.empty())
		_guild_id = guild_id;
	UpdateBoolField(data, "animated", _animated);
	UpdateBoolField(data, "available", _available);
	UpdateBoolField(data, "managed", _managed);
	UpdateBoolField(data, "require_colons", _require_colons);
	if (utils::IsValidJson(data, "roles", json::value_t::array))
	{
		_roles.clear();
		for (auto const &role : data["roles"])
		{
			if (_roles.size() >= 250)
				break;
			if (role.is_string()
				&& utils::IsValidSnowflake(role.get<std::string>()))
				_roles.push_back(role.get<std::string>());
		}
	}
	return true;
}

EmojiId_t EmojiManager::AllocateEmojiId()
{
	EmojiId_t id = m_NextEmojiId;
	while (id == INVALID_EMOJI_ID || m_Emojis.find(id) != m_Emojis.end())
		id = (id == std::numeric_limits<EmojiId_t>::max()) ? 1 : id + 1;
	m_NextEmojiId = (id == std::numeric_limits<EmojiId_t>::max()) ? 1 : id + 1;
	return id;
}

EmojiId_t EmojiManager::AddEmoji(Snowflake_t const & snowflake, std::string const & name)
{
	EmojiId_t id = AllocateEmojiId();

	if (!m_Emojis.emplace(id, Emoji_t(new Emoji(snowflake, name))).second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create emoji: duplicate key '{}'", id);
		return INVALID_EMOJI_ID;
	}

	Logger::Get()->Log(samplog_LogLevel::INFO, "successfully created emoji with id '{}'", id);
	return id;
}

bool EmojiManager::DeleteEmoji(EmojiId_t id)
{
	auto const it = m_Emojis.find(id);
	if (it == m_Emojis.end())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING, "attempted to delete emoji with id '{}' but it does not exist", id);
		return false;
	}

	// Guild-cached emoji belong to the gateway cache (see the
	// class comment in Emoji.hpp): refuse instead of leaving a
	// dangling guild index entry. DCC_CreateReaction's
	// consume-and-delete lands here too and becomes a no-op.
	Snowflake_t const &guild_id = it->second->GetGuildId();
	if (!guild_id.empty()
		&& FindGuildEmoji(guild_id, it->second->GetSnowflake()) == id)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"emoji '{}' is a cached guild emoji and cannot be "
			"deleted locally; use DCC_DeleteGuildEmoji", id);
		return false;
	}
	Snowflake_t const &application_id =
		it->second->GetApplicationId();
	if (!application_id.empty()
		&& FindApplicationEmoji(application_id,
			it->second->GetSnowflake()) == id)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"emoji '{}' is a cached application emoji and cannot "
			"be deleted locally; use DCC_DeleteApplicationEmoji",
			id);
		return false;
	}

	m_Emojis.erase(it);
	Logger::Get()->Log(samplog_LogLevel::INFO, "successfully deleted emoji with id '{}'", id);
	return true;
}

Emoji_t const& EmojiManager::FindEmoji(EmojiId_t id)
{
	static Emoji_t invalid_emoji;
	auto it = m_Emojis.find(id);
	if (it == m_Emojis.end())
		return invalid_emoji;
	return it->second;
}

// ---------------------------------------------------------------------------
// Guild emoji cache
// ---------------------------------------------------------------------------

void EmojiManager::EraseGuildEmoji(Snowflake_t const &guild_id,
	Snowflake_t const &emoji_id)
{
	auto const guild_it = m_GuildEmojis.find(guild_id);
	if (guild_it == m_GuildEmojis.end())
		return;
	auto const emoji_it = guild_it->second.find(emoji_id);
	if (emoji_it == guild_it->second.end())
		return;
	m_Emojis.erase(emoji_it->second);
	guild_it->second.erase(emoji_it);
	if (guild_it->second.empty())
		m_GuildEmojis.erase(guild_it);
}

EmojiId_t EmojiManager::UpsertGuildEmoji(
	Snowflake_t const &guild_id, json const &emoji)
{
	Snowflake_t emoji_id;
	if (!utils::IsValidSnowflake(guild_id)
		|| !GetSnowflakeField(emoji, "id", emoji_id))
		return INVALID_EMOJI_ID;

	auto &guild_emojis = m_GuildEmojis[guild_id];
	auto const existing = guild_emojis.find(emoji_id);
	if (existing != guild_emojis.end())
	{
		auto const pawn_it = m_Emojis.find(existing->second);
		if (pawn_it != m_Emojis.end() && pawn_it->second)
		{
			pawn_it->second->Update(emoji, guild_id);
			return existing->second;
		}
		// Index pointed at a vanished entry; rebuild it below.
		guild_emojis.erase(existing);
	}
	if (guild_emojis.size() >= kMaxCachedEmojisPerGuild)
		return INVALID_EMOJI_ID;

	EmojiId_t const pawn_id = AllocateEmojiId();
	Emoji_t entry(new Emoji(emoji_id, std::string()));
	if (!entry->Update(emoji, guild_id))
		return INVALID_EMOJI_ID;
	if (!m_Emojis.emplace(pawn_id, std::move(entry)).second)
		return INVALID_EMOJI_ID;
	guild_emojis.emplace(emoji_id, pawn_id);
	return pawn_id;
}

void EmojiManager::ReplaceGuildEmojis(Snowflake_t const &guild_id,
	json const &emojis)
{
	if (!utils::IsValidSnowflake(guild_id) || !emojis.is_array())
		return;

	std::set<Snowflake_t> seen;
	for (auto const &emoji : emojis)
	{
		Snowflake_t emoji_id;
		if (!GetSnowflakeField(emoji, "id", emoji_id))
			continue;
		if (seen.size() >= kMaxCachedEmojisPerGuild
			&& seen.count(emoji_id) == 0)
			break;
		seen.insert(emoji_id);
		UpsertGuildEmoji(guild_id, emoji);
	}

	// Erase cached emoji the replacement set no longer carries.
	auto const guild_it = m_GuildEmojis.find(guild_id);
	if (guild_it == m_GuildEmojis.end())
		return;
	std::vector<Snowflake_t> vanished;
	for (auto const &pair : guild_it->second)
	{
		if (seen.count(pair.first) == 0)
			vanished.push_back(pair.first);
	}
	for (auto const &emoji_id : vanished)
		EraseGuildEmoji(guild_id, emoji_id);
}

void EmojiManager::RemoveGuildEmoji(Snowflake_t const &guild_id,
	Snowflake_t const &emoji_id)
{
	EraseGuildEmoji(guild_id, emoji_id);
}

std::size_t EmojiManager::CachedGuildEmojiCount(
	Snowflake_t const &guild_id) const
{
	auto const it = m_GuildEmojis.find(guild_id);
	return it == m_GuildEmojis.end() ? 0 : it->second.size();
}

EmojiId_t EmojiManager::CachedGuildEmojiAt(
	Snowflake_t const &guild_id, std::size_t offset) const
{
	auto const it = m_GuildEmojis.find(guild_id);
	if (it == m_GuildEmojis.end() || offset >= it->second.size())
		return INVALID_EMOJI_ID;
	auto emoji_it = it->second.begin();
	std::advance(emoji_it, static_cast<std::ptrdiff_t>(offset));
	return emoji_it->second;
}

EmojiId_t EmojiManager::FindGuildEmoji(Snowflake_t const &guild_id,
	Snowflake_t const &emoji_id) const
{
	auto const guild_it = m_GuildEmojis.find(guild_id);
	if (guild_it == m_GuildEmojis.end())
		return INVALID_EMOJI_ID;
	auto const emoji_it = guild_it->second.find(emoji_id);
	return emoji_it == guild_it->second.end()
		? INVALID_EMOJI_ID : emoji_it->second;
}

// ---------------------------------------------------------------------------
// Application emoji cache (REST-only; no gateway events)
// ---------------------------------------------------------------------------

void EmojiManager::EraseApplicationEmoji(
	Snowflake_t const &application_id, Snowflake_t const &emoji_id)
{
	auto const app_it = m_ApplicationEmojis.find(application_id);
	if (app_it == m_ApplicationEmojis.end())
		return;
	auto const emoji_it = app_it->second.find(emoji_id);
	if (emoji_it == app_it->second.end())
		return;
	m_Emojis.erase(emoji_it->second);
	app_it->second.erase(emoji_it);
	if (app_it->second.empty())
		m_ApplicationEmojis.erase(app_it);
}

EmojiId_t EmojiManager::UpsertApplicationEmoji(
	Snowflake_t const &application_id, json const &emoji)
{
	Snowflake_t emoji_id;
	if (!utils::IsValidSnowflake(application_id)
		|| !GetSnowflakeField(emoji, "id", emoji_id))
		return INVALID_EMOJI_ID;

	auto &app_emojis = m_ApplicationEmojis[application_id];
	auto const existing = app_emojis.find(emoji_id);
	if (existing != app_emojis.end())
	{
		auto const pawn_it = m_Emojis.find(existing->second);
		if (pawn_it != m_Emojis.end() && pawn_it->second)
		{
			// Empty guild hint: an application emoji payload
			// carries no guild_id, so Update() leaves the
			// (empty) guild id alone.
			pawn_it->second->Update(emoji, Snowflake_t());
			pawn_it->second->SetApplicationId(application_id);
			return existing->second;
		}
		app_emojis.erase(existing);
	}
	if (app_emojis.size() >= kMaxCachedEmojisPerApplication)
		return INVALID_EMOJI_ID;

	EmojiId_t const pawn_id = AllocateEmojiId();
	Emoji_t entry(new Emoji(emoji_id, std::string()));
	if (!entry->Update(emoji, Snowflake_t()))
		return INVALID_EMOJI_ID;
	entry->SetApplicationId(application_id);
	if (!m_Emojis.emplace(pawn_id, std::move(entry)).second)
		return INVALID_EMOJI_ID;
	app_emojis.emplace(emoji_id, pawn_id);
	return pawn_id;
}

void EmojiManager::ReplaceApplicationEmojis(
	Snowflake_t const &application_id, json const &emojis)
{
	if (!utils::IsValidSnowflake(application_id)
		|| !emojis.is_array())
		return;

	std::set<Snowflake_t> seen;
	for (auto const &emoji : emojis)
	{
		Snowflake_t emoji_id;
		if (!GetSnowflakeField(emoji, "id", emoji_id))
			continue;
		if (seen.size() >= kMaxCachedEmojisPerApplication
			&& seen.count(emoji_id) == 0)
			break;
		seen.insert(emoji_id);
		UpsertApplicationEmoji(application_id, emoji);
	}

	auto const app_it = m_ApplicationEmojis.find(application_id);
	if (app_it == m_ApplicationEmojis.end())
		return;
	std::vector<Snowflake_t> vanished;
	for (auto const &pair : app_it->second)
	{
		if (seen.count(pair.first) == 0)
			vanished.push_back(pair.first);
	}
	for (auto const &emoji_id : vanished)
		EraseApplicationEmoji(application_id, emoji_id);
}

void EmojiManager::RemoveApplicationEmoji(
	Snowflake_t const &application_id, Snowflake_t const &emoji_id)
{
	EraseApplicationEmoji(application_id, emoji_id);
}

std::size_t EmojiManager::CachedApplicationEmojiCount(
	Snowflake_t const &application_id) const
{
	auto const it = m_ApplicationEmojis.find(application_id);
	return it == m_ApplicationEmojis.end() ? 0 : it->second.size();
}

EmojiId_t EmojiManager::CachedApplicationEmojiAt(
	Snowflake_t const &application_id, std::size_t offset) const
{
	auto const it = m_ApplicationEmojis.find(application_id);
	if (it == m_ApplicationEmojis.end()
		|| offset >= it->second.size())
		return INVALID_EMOJI_ID;
	auto emoji_it = it->second.begin();
	std::advance(emoji_it, static_cast<std::ptrdiff_t>(offset));
	return emoji_it->second;
}

EmojiId_t EmojiManager::FindApplicationEmoji(
	Snowflake_t const &application_id,
	Snowflake_t const &emoji_id) const
{
	auto const app_it = m_ApplicationEmojis.find(application_id);
	if (app_it == m_ApplicationEmojis.end())
		return INVALID_EMOJI_ID;
	auto const emoji_it = app_it->second.find(emoji_id);
	return emoji_it == app_it->second.end()
		? INVALID_EMOJI_ID : emoji_it->second;
}

// ---------------------------------------------------------------------------
// Sticker cache
// ---------------------------------------------------------------------------

bool EmojiManager::UpsertSticker(json const &sticker,
	Snowflake_t const &guild_id_hint)
{
	Snowflake_t sticker_id;
	if (!GetSnowflakeField(sticker, "id", sticker_id))
		return false;

	CachedSticker parsed;
	auto const existing = m_StickersById.find(sticker_id);
	if (existing != m_StickersById.end())
		parsed = existing->second;
	Snowflake_t const previous_guild_id = parsed.guild_id;
	if (!ParseSticker(sticker, guild_id_hint, parsed))
		return false;
	if (!previous_guild_id.empty()
		&& previous_guild_id != parsed.guild_id)
	{
		// Moved buckets: drop the stale copy from the old guild.
		auto const old_it = m_GuildStickers.find(previous_guild_id);
		if (old_it != m_GuildStickers.end())
		{
			old_it->second.erase(sticker_id);
			if (old_it->second.empty())
				m_GuildStickers.erase(old_it);
		}
	}

	if (existing == m_StickersById.end()
		&& m_StickersById.size() >= kMaxCachedStickersById)
	{
		// Bound the by-id index; guild buckets below are capped
		// separately and stay authoritative for guild stickers.
		m_StickersById.clear();
	}
	m_StickersById[sticker_id] = parsed;

	if (!parsed.guild_id.empty())
	{
		auto &guild_stickers = m_GuildStickers[parsed.guild_id];
		if (guild_stickers.count(sticker_id) != 0
			|| guild_stickers.size() < kMaxCachedStickersPerGuild)
			guild_stickers[sticker_id] = parsed;
	}
	return true;
}

void EmojiManager::ReplaceGuildStickers(
	Snowflake_t const &guild_id, json const &stickers)
{
	if (!utils::IsValidSnowflake(guild_id) || !stickers.is_array())
		return;

	std::set<Snowflake_t> seen;
	for (auto const &sticker : stickers)
	{
		Snowflake_t sticker_id;
		if (!GetSnowflakeField(sticker, "id", sticker_id))
			continue;
		if (seen.size() >= kMaxCachedStickersPerGuild
			&& seen.count(sticker_id) == 0)
			break;
		seen.insert(sticker_id);
		UpsertSticker(sticker, guild_id);
	}

	auto const guild_it = m_GuildStickers.find(guild_id);
	if (guild_it == m_GuildStickers.end())
		return;
	std::vector<Snowflake_t> vanished;
	for (auto const &pair : guild_it->second)
	{
		if (seen.count(pair.first) == 0)
			vanished.push_back(pair.first);
	}
	for (auto const &sticker_id : vanished)
		RemoveGuildSticker(guild_id, sticker_id);
}

void EmojiManager::RemoveGuildSticker(Snowflake_t const &guild_id,
	Snowflake_t const &sticker_id)
{
	auto const guild_it = m_GuildStickers.find(guild_id);
	if (guild_it != m_GuildStickers.end())
	{
		guild_it->second.erase(sticker_id);
		if (guild_it->second.empty())
			m_GuildStickers.erase(guild_it);
	}
	auto const by_id_it = m_StickersById.find(sticker_id);
	if (by_id_it != m_StickersById.end()
		&& by_id_it->second.guild_id == guild_id)
		m_StickersById.erase(by_id_it);
}

std::size_t EmojiManager::CachedGuildStickerCount(
	Snowflake_t const &guild_id) const
{
	auto const it = m_GuildStickers.find(guild_id);
	return it == m_GuildStickers.end() ? 0 : it->second.size();
}

bool EmojiManager::CachedGuildStickerAt(
	Snowflake_t const &guild_id, std::size_t offset,
	CachedSticker &out) const
{
	auto const it = m_GuildStickers.find(guild_id);
	if (it == m_GuildStickers.end() || offset >= it->second.size())
		return false;
	auto sticker_it = it->second.begin();
	std::advance(sticker_it, static_cast<std::ptrdiff_t>(offset));
	out = sticker_it->second;
	return true;
}

bool EmojiManager::FindCachedSticker(Snowflake_t const &sticker_id,
	CachedSticker &out) const
{
	auto const it = m_StickersById.find(sticker_id);
	if (it == m_StickersById.end())
		return false;
	out = it->second;
	return true;
}

// ---------------------------------------------------------------------------
// Soundboard cache
// ---------------------------------------------------------------------------

bool EmojiManager::UpsertSound(json const &sound)
{
	CachedSoundboardSound parsed;
	// Merge over the previous entry when we can find it: the
	// bucket is decided by the payload's guild_id, so look there
	// first, then in the default bucket.
	Snowflake_t sound_id;
	Snowflake_t guild_id;
	GetSnowflakeField(sound, "guild_id", guild_id);
	if (GetSnowflakeField(sound, "sound_id", sound_id)
		|| GetSnowflakeField(sound, "id", sound_id))
	{
		auto const guild_it = m_GuildSounds.find(guild_id);
		if (guild_it != m_GuildSounds.end())
		{
			auto const sound_it = guild_it->second.find(sound_id);
			if (sound_it != guild_it->second.end())
				parsed = sound_it->second;
		}
	}
	if (!ParseSound(sound, parsed))
		return false;

	auto &guild_sounds = m_GuildSounds[parsed.guild_id];
	if (guild_sounds.count(parsed.id) == 0
		&& guild_sounds.size() >= kMaxCachedSoundsPerGuild)
		return false;
	guild_sounds[parsed.id] = parsed;
	return true;
}

void EmojiManager::ReplaceGuildSounds(Snowflake_t const &guild_id,
	json const &sounds)
{
	if ((!guild_id.empty() && !utils::IsValidSnowflake(guild_id))
		|| !sounds.is_array())
		return;

	std::set<Snowflake_t> seen;
	for (auto const &sound : sounds)
	{
		Snowflake_t sound_id;
		if (!GetSnowflakeField(sound, "sound_id", sound_id)
			&& !GetSnowflakeField(sound, "id", sound_id))
			continue;
		if (seen.size() >= kMaxCachedSoundsPerGuild
			&& seen.count(sound_id) == 0)
			break;
		seen.insert(sound_id);
		// The bucket key is authoritative for list payloads
		// (default sounds carry guild_id null, guild lists may
		// omit it), so stamp it before upserting.
		json stamped = sound;
		if (guild_id.empty())
			stamped["guild_id"] = nullptr;
		else
			stamped["guild_id"] = guild_id;
		UpsertSound(stamped);
	}

	auto const guild_it = m_GuildSounds.find(guild_id);
	if (guild_it == m_GuildSounds.end())
		return;
	std::vector<Snowflake_t> vanished;
	for (auto const &pair : guild_it->second)
	{
		if (seen.count(pair.first) == 0)
			vanished.push_back(pair.first);
	}
	for (auto const &sound_id : vanished)
		RemoveGuildSound(guild_id, sound_id);
}

void EmojiManager::RemoveGuildSound(Snowflake_t const &guild_id,
	Snowflake_t const &sound_id)
{
	auto const guild_it = m_GuildSounds.find(guild_id);
	if (guild_it == m_GuildSounds.end())
		return;
	guild_it->second.erase(sound_id);
	if (guild_it->second.empty())
		m_GuildSounds.erase(guild_it);
}

std::size_t EmojiManager::CachedGuildSoundCount(
	Snowflake_t const &guild_id) const
{
	auto const it = m_GuildSounds.find(guild_id);
	return it == m_GuildSounds.end() ? 0 : it->second.size();
}

bool EmojiManager::CachedGuildSoundAt(Snowflake_t const &guild_id,
	std::size_t offset, CachedSoundboardSound &out) const
{
	auto const it = m_GuildSounds.find(guild_id);
	if (it == m_GuildSounds.end() || offset >= it->second.size())
		return false;
	auto sound_it = it->second.begin();
	std::advance(sound_it, static_cast<std::ptrdiff_t>(offset));
	out = sound_it->second;
	return true;
}

void EmojiManager::EvictGuild(Snowflake_t const &guild_id)
{
	auto const emoji_it = m_GuildEmojis.find(guild_id);
	if (emoji_it != m_GuildEmojis.end())
	{
		for (auto const &pair : emoji_it->second)
			m_Emojis.erase(pair.second);
		m_GuildEmojis.erase(emoji_it);
	}
	auto const sticker_it = m_GuildStickers.find(guild_id);
	if (sticker_it != m_GuildStickers.end())
	{
		for (auto const &pair : sticker_it->second)
		{
			auto const by_id_it = m_StickersById.find(pair.first);
			if (by_id_it != m_StickersById.end()
				&& by_id_it->second.guild_id == guild_id)
				m_StickersById.erase(by_id_it);
		}
		m_GuildStickers.erase(sticker_it);
	}
	m_GuildSounds.erase(guild_id);
}

// ---------------------------------------------------------------------------
// Gateway handlers
// ---------------------------------------------------------------------------

void EmojiManager::Initialize()
{
	// Idempotent: a second Initialize() on the same instance must
	// not register every gateway handler twice (audit-threading
	// #6, same guard as GuildManager).
	if (m_HandlersRegistered.exchange(true))
		return;

	// GUILD_CREATE carries the guild's full emoji + sticker
	// arrays. Only those subtrees are copied for the dispatch;
	// the (potentially huge) member/channel payload is not.
	// No forward here: DCC_OnGuildCreate stays GuildManager's.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_CREATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "id", guild_id))
			return;
		json emojis = json::array();
		json stickers = json::array();
		if (utils::IsValidJson(data, "emojis", json::value_t::array))
			emojis = data["emojis"];
		if (utils::IsValidJson(data, "stickers", json::value_t::array))
			stickers = data["stickers"];
		DispatchToMain([guild_id, emojis, stickers]()
		{
			EmojiManager *mgr = EmojiManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->ReplaceGuildEmojis(guild_id, emojis);
			mgr->ReplaceGuildStickers(guild_id, stickers);
		}, "GUILD_CREATE (emoji/sticker cache)");
	});

	// Evict on a real leave/remove; an unavailable guild (outage)
	// keeps its cache and is refreshed by the GUILD_CREATE that
	// follows when it comes back.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_DELETE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "id", guild_id))
			return;
		bool unavailable = false;
		utils::TryGetJsonBool(data, "unavailable", unavailable);
		if (unavailable)
			return;
		DispatchToMain([guild_id]()
		{
			if (EmojiManager *mgr = EmojiManager::Peek())
				mgr->EvictGuild(guild_id);
		}, "GUILD_DELETE (emoji/sticker/sound cache)");
	});

	// Cache refresh only: GuildManager already forwards
	// DCC_OnGuildEmojisUpdate(guild_id, emoji_count) for this
	// dispatch. Registering this manager first (see Initialize()
	// in Emoji.hpp) queues the refresh ahead of that forward.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_EMOJIS_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data, "emojis", json::value_t::array))
			return;
		json const emojis = data["emojis"];
		DispatchToMain([guild_id, emojis]()
		{
			if (EmojiManager *mgr = EmojiManager::Peek())
				mgr->ReplaceGuildEmojis(guild_id, emojis);
		}, "GUILD_EMOJIS_UPDATE (emoji cache)");
	});

	// Same split as emojis: DCC_OnGuildStickersUpdate is
	// GuildManager's forward, this handler only refreshes.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_STICKERS_UPDATE, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !utils::IsValidJson(data, "stickers", json::value_t::array))
			return;
		json const stickers = data["stickers"];
		DispatchToMain([guild_id, stickers]()
		{
			if (EmojiManager *mgr = EmojiManager::Peek())
				mgr->ReplaceGuildStickers(guild_id, stickers);
		}, "GUILD_STICKERS_UPDATE (sticker cache)");
	});

	// Soundboard single-sound create/update: payload is the
	// sound object itself (with guild_id). Cache first, then
	// forward, so the getters already see the new state inside
	// the forward.
	auto const register_sound_event =
		[](WebSocket::Event event, const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			Snowflake_t guild_id;
			Snowflake_t sound_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| (!GetSnowflakeField(data, "sound_id", sound_id)
					&& !GetSnowflakeField(data, "id", sound_id)))
				return;
			std::string name;
			UpdateCappedString(data, "name", name,
				kMaxCachedNameLength);
			json const sound = data;
			DispatchToMain([guild_id, sound_id, name, sound,
				forward_name]()
			{
				EmojiManager *mgr = EmojiManager::Peek();
				if (mgr == nullptr)
					return;
				mgr->UpsertSound(sound);
				// forward DCC_OnGuildSoundboardSoundCreate(
				//     const guild_id[], const sound_id[],
				//     const name[]);
				// forward DCC_OnGuildSoundboardSoundUpdate(
				//     const guild_id[], const sound_id[],
				//     const name[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), sound_id.c_str(),
					name.c_str());
			}, forward_name);
		});
	};
	register_sound_event(WebSocket::Event::GUILD_SOUNDBOARD_SOUND_CREATE,
		"DCC_OnGuildSoundboardSoundCreate");
	register_sound_event(WebSocket::Event::GUILD_SOUNDBOARD_SOUND_UPDATE,
		"DCC_OnGuildSoundboardSoundUpdate");

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_SOUNDBOARD_SOUND_DELETE,
		[](json const &data)
	{
		Snowflake_t guild_id;
		Snowflake_t sound_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "sound_id", sound_id))
			return;
		DispatchToMain([guild_id, sound_id]()
		{
			EmojiManager *mgr = EmojiManager::Peek();
			if (mgr == nullptr)
				return;
			mgr->RemoveGuildSound(guild_id, sound_id);
			// forward DCC_OnGuildSoundboardSoundDelete(
			//     const guild_id[], const sound_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnGuildSoundboardSoundDelete",
				guild_id.c_str(), sound_id.c_str());
		}, "GUILD_SOUNDBOARD_SOUND_DELETE");
	});

	// Full-set sound updates: GUILD_SOUNDBOARD_SOUNDS_UPDATE is
	// pushed by Discord, SOUNDBOARD_SOUNDS answers an op 31
	// DCC_RequestSoundboardSounds. Both carry
	// {guild_id, soundboard_sounds: [...]} and replace the
	// guild's cached set before forwarding the count.
	auto const register_sounds_event =
		[](WebSocket::Event event, const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			Snowflake_t guild_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| !utils::IsValidJson(data, "soundboard_sounds",
					json::value_t::array))
				return;
			json const sounds = data["soundboard_sounds"];
			int const sound_count =
				static_cast<int>(sounds.size());
			DispatchToMain([guild_id, sounds, sound_count,
				forward_name]()
			{
				EmojiManager *mgr = EmojiManager::Peek();
				if (mgr == nullptr)
					return;
				mgr->ReplaceGuildSounds(guild_id, sounds);
				// forward DCC_OnGuildSoundboardSoundsUpdate(
				//     const guild_id[], sound_count);
				// forward DCC_OnSoundboardSounds(
				//     const guild_id[], sound_count);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), sound_count);
			}, forward_name);
		});
	};
	register_sounds_event(
		WebSocket::Event::GUILD_SOUNDBOARD_SOUNDS_UPDATE,
		"DCC_OnGuildSoundboardSoundsUpdate");
	register_sounds_event(WebSocket::Event::SOUNDBOARD_SOUNDS,
		"DCC_OnSoundboardSounds");

	// Answer to op 43 DCC_RequestChannelInfo:
	// {guild_id, channels: [{id, status, voice_start_time}]}.
	// The channels array is forwarded as JSON text (parse with
	// the DCC_Json* helpers), capped like a REST body.
	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::CHANNEL_INFO, [](json const &data)
	{
		Snowflake_t guild_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id))
			return;
		std::string channels_json = "[]";
		if (utils::IsValidJson(data, "channels", json::value_t::array))
		{
			std::string dumped;
			if (utils::TryDumpJson(data["channels"], dumped))
				channels_json = std::move(dumped);
		}
		if (channels_json.size() > kMaxChannelInfoJson)
			channels_json.resize(kMaxChannelInfoJson);
		DispatchToMain([guild_id, channels_json]()
		{
			// forward DCC_OnChannelInfo(const guild_id[],
			//     const channels_json[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnChannelInfo",
				guild_id.c_str(), channels_json.c_str());
		}, "CHANNEL_INFO");
	});
}
