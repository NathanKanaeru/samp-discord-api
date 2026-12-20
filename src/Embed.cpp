#include "Embed.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <limits>


Embed::Embed(std::string const& title, std::string const& description, std::string const& url, std::string const& timestamp, std::string const& footer_text, std::string const& footer_icon_url,
	std::string const& thumbnail_url, std::string const& image_url, int color) :
	_title(title),
	_description(description),
	_url(url),
	_timestamp(timestamp),
	_footer_text(footer_text),
	_footer_icon_url(footer_icon_url),
	_thumbnail_url(thumbnail_url),
	_image_url(image_url),
	_color(color),
	_fields({})
{
}

EmbedId_t EmbedManager::AddEmbed(std::string const& title, std::string const& description, std::string const& url, std::string const& timestamp, int color, std::string const& footer_text, std::string const& footer_icon_url,
	std::string const& thumbnail_url, std::string const& image_url)
{
	// Monotonic pawn id (audit-threading #12): a deleted embed's id is
	// not reused until wrap, so a stale id cannot alias a new embed.
	EmbedId_t id = INVALID_EMBED_ID;
	for (int attempt = 0; attempt < 2 && id == INVALID_EMBED_ID; ++attempt)
	{
		while (m_NextEmbedId > 0
			&& m_NextEmbedId < std::numeric_limits<EmbedId_t>::max())
		{
			EmbedId_t const candidate = m_NextEmbedId++;
			if (m_Embeds.find(candidate) == m_Embeds.end())
			{
				id = candidate;
				break;
			}
		}
		if (id == INVALID_EMBED_ID)
			m_NextEmbedId = 1; // wrapped: reuse only ids that are free
	}
	if (id == INVALID_EMBED_ID)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create embed: no free pawn id");
		return INVALID_EMBED_ID;
	}

	auto inserted = m_Embeds.emplace(id, Embed_t(new Embed(title, description, url, timestamp, footer_text, footer_icon_url, thumbnail_url, image_url,
		color)));
	if (!inserted.second || !inserted.first->second)
	{
		m_Embeds.erase(id);
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create embed: duplicate key '{}'", id);
		return INVALID_EMBED_ID;
	}

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully created embed with id '{}'", id);
	return id;
}

bool EmbedManager::DeleteEmbed(EmbedId_t id)
{
	if (m_Embeds.find(id) == m_Embeds.end())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING, "attempted to delete embed with id '{}' but it does not exist", id);
		return false;
	}

	m_Embeds.erase(id);
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully deleted embed with id '{}'", id);
	return true;
}

Embed_t const & EmbedManager::FindEmbed(EmbedId_t id)
{
	static Embed_t invalid_embed;
	auto it = m_Embeds.find(id);
	if (it == m_Embeds.end() || !it->second)
		return invalid_embed;
	return it->second;
}