#pragma once

#include "Singleton.hpp"
#include "types.hpp"

#include <map>
#include <string>
#include <atomic>
#include <vector>
#include <json.hpp>

using json = nlohmann::json;

class Emoji
{
public:
	Emoji(Snowflake_t const & id, std::string const & name);
	~Emoji() = default;

	inline Snowflake_t const& GetSnowflake() const
	{
		return _id;
	}
	inline std::string const& GetName() const
	{
		return _name;
	}
private:
	// Both members are strings (default-initialised); Emoji has no
	// POD field that could be read uninitialised (audit-threading #7).
	Snowflake_t _id;
	std::string _name;

};

// Cache ownership/threading (audit-threading #2): m_Emojis is only
// touched on the main thread -- AddEmoji/DeleteEmoji are called from
// natives and from dispatched reaction handlers in Message.cpp.
// No snowflake index here: unicode emoji have an empty snowflake and
// the same custom emoji is intentionally created per reaction, so
// snowflake -> id is not a function for emoji.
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

	EmojiId_t AllocateEmojiId();
public:
	EmojiId_t AddEmoji(Snowflake_t const & snowflake, std::string const & name);
	bool DeleteEmoji(EmojiId_t id);
	Emoji_t const& FindEmoji(EmojiId_t id);
};
