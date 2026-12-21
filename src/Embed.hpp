#pragma once

#include "Singleton.hpp"
#include "types.hpp"

#include <string>
#include <atomic>
#include <vector>
#include <json.hpp>

using json = nlohmann::json;

struct EmbedField
{
	EmbedField(std::string const& name, std::string const& value, bool inline_ = false) :
		_name(name),
		_value(value),
		_inline_(inline_)
	{
	}
	std::string const _name;
	std::string const _value;
	bool _inline_ = false;
};

class Embed
{
public:
	Embed(std::string const& title, std::string const& description, std::string const& url, std::string const & timestamp, std::string const& footer_text, std::string const& footer_icon_url,
		std::string const& thumbnail_url, std::string const& image_url, int color);
	~Embed() = default;

	bool AddField(std::string const& name, std::string const& value, bool inline_ = false)
	{
		// Discord rejects embeds with more than 25 fields.
		if (_fields.size() >= 25)
			return false;
		_fields.emplace_back(name, value, inline_);
		return true;
	}

	void SetTitle(std::string const & title)
	{
		_title = title;
	}

	void SetDescription(std::string const & description)
	{
		_description = description;
	}

	void SetUrl(std::string const& url)
	{
		_url = url;
	}

	void SetFooterText(std::string const& footer_text)
	{
		_footer_text = footer_text;
	}

	void SetFooterIconUrl(std::string const& footer_icon_url)
	{
		_footer_icon_url = footer_icon_url;
	}

	void SetThumbnailUrl(std::string const& thumbnail_url)
	{
		_thumbnail_url = thumbnail_url;
	}

	void SetImageUrl(std::string const& image_url)
	{
		_image_url = image_url;
	}

	void SetTimestamp(std::string const& timestamp)
	{
		_timestamp = timestamp;
	}

	void SetColor(int color)
	{
		_color = color;
	}

	inline std::string const& GetTitle()
	{
		return _title;
	}
	inline std::string const& GetDescription()
	{
		return _description;
	}
	inline std::string const& GetUrl()
	{
		return _url;
	}
	inline std::string const& GetFooterText()
	{
		return _footer_text;
	}
	inline std::string const& GetFooterIconUrl()
	{
		return _footer_icon_url;
	}
	inline std::string const& GetThumbnailUrl()
	{
		return _thumbnail_url;
	}
	inline std::string const& GetImageUrl()
	{
		return _image_url;
	}
	inline std::string const& GetTimestamp()
	{
		return _timestamp;
	}

	inline int GetColor()
	{
		return _color;
	}
	inline std::vector<EmbedField>& GetFields()
	{
		return _fields;
	}

	// API v10 embed object; empty fields are omitted (Discord
	// rejects "" urls/timestamps and {} thumbnail/image).
	json ToJson()
	{
		json obj = json::object();
		if (!_title.empty()) obj["title"] = _title;
		if (!_description.empty()) obj["description"] = _description;
		if (!_url.empty()) obj["url"] = _url;
		if (!_timestamp.empty()) obj["timestamp"] = _timestamp;
		obj["color"] = _color;
		if (!_footer_text.empty() || !_footer_icon_url.empty())
		{
			obj["footer"] = json::object();
			if (!_footer_text.empty()) obj["footer"]["text"] = _footer_text;
			if (!_footer_icon_url.empty()) obj["footer"]["icon_url"] = _footer_icon_url;
		}
		if (!_thumbnail_url.empty()) obj["thumbnail"] = {{"url", _thumbnail_url}};
		if (!_image_url.empty()) obj["image"] = {{"url", _image_url}};
		if (!_fields.empty())
		{
			json arr = json::array();
			for (auto const &f : _fields)
				arr.push_back({{"name", f._name}, {"value", f._value}, {"inline", f._inline_}});
			obj["fields"] = arr;
		}
		return obj;
	}
private:
	std::string _title, _description, _url, _timestamp, _footer_text, _footer_icon_url, _thumbnail_url, _image_url;
	int _color = 0;
	std::vector<EmbedField> _fields;
};


class EmbedManager : public Singleton<EmbedManager>
{
	friend class Singleton<EmbedManager>;
private:
	EmbedManager() = default;
	~EmbedManager() = default;

private:
	const unsigned int m_InitValue = 1;
	std::atomic<unsigned int> m_Initialized{ 0 };
	std::map<EmbedId_t, Embed_t> m_Embeds;
	// Monotonic pawn ids (audit-threading #12), main thread only.
	EmbedId_t m_NextEmbedId = 1;
public:
	EmbedId_t AddEmbed(std::string const & title, std::string const & description, std::string const & url, std::string const& timestamp, int color, std::string const & footer_text, std::string const & footer_icon_url,
		std::string const & thumbnail_url, std::string const & image_url);
	bool DeleteEmbed(EmbedId_t id);
	Embed_t const & FindEmbed(EmbedId_t id);
};
