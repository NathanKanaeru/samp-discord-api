#include "Emoji.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <limits>


Emoji::Emoji(Snowflake_t const& id, std::string const& name) :
	_id(id),
	_name(name)
{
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
	if (m_Emojis.find(id) == m_Emojis.end())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING, "attempted to delete emoji with id '{}' but it does not exist", id);
		return false;
	}

	m_Emojis.erase(id);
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
