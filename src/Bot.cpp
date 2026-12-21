#include "Bot.hpp"

#include "Network.hpp"
#include "Http.hpp"
#include "WebSocket.hpp"
#include "PawnDispatcher.hpp"
#include "User.hpp"
#include "Channel.hpp"
#include "Guild.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <json.hpp>
#include <fmt/format.h>

#include <limits>
#include <map>


// Threading model (audit-threading #2, audit-network S-5): ThisBot
// state (presence, created-channel slot, application id) is only
// touched on the main thread. HTTP completions run on the HTTP thread:
// they parse/validate there and Dispatch() cache mutation + the Pawn
// callback to the main thread. No async lambda captures a raw `this`;
// the singleton is re-fetched via ThisBot::Get() on the main thread.

ThisBot::CreatedChannelSlot::CreatedChannelSlot(ChannelId_t channel_id) :
	m_Previous(ThisBot::Get()->m_CreatedChannelId)
{
	ThisBot::Get()->m_CreatedChannelId = channel_id;
}

ThisBot::CreatedChannelSlot::~CreatedChannelSlot()
{
	ThisBot::Get()->m_CreatedChannelId = m_Previous;
}

void ThisBot::ScheduleCreatedChannelCallback(
	pawn_cb::Callback_t callback, ChannelId_t channel_id)
{
	if (!callback)
		return;
	if (!PawnDispatcher::Get()->Dispatch([callback, channel_id]()
	{
		CreatedChannelSlot slot(channel_id);
		callback->Execute();
	}))
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"private channel callback dispatch dropped (dispatcher full/stopped)");
	}
}

void ThisBot::TriggerTypingIndicator(Channel_t const &channel)
{
	if (!channel || channel->GetId().empty())
		return;
	Network::Get()->Http().Post(fmt::format("/channels/{:s}/typing", channel->GetId()), "");
}

void ThisBot::SetNickname(Guild_t const &guild, std::string const &nickname)
{
	if (!guild || guild->GetId().empty())
		return;

	json data = {
		{ "nick", nickname },
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		return;
	}

	Network::Get()->Http().Patch(
		fmt::format("/guilds/{:s}/members/@me/nick", guild->GetId()), json_str);
}

bool ThisBot::CreatePrivateChannel(User_t const &user, pawn_cb::Callback_t &&callback)
{
	if (!user || user->GetId().empty())
	{
		// The callback must still run (with INVALID_CHANNEL_ID) so a
		// gamemode waiting on it does not hang (audit-threading #13).
		ScheduleCreatedChannelCallback(std::move(callback), INVALID_CHANNEL_ID);
		return false;
	}

	json data = {
		{ "recipient_id", user->GetId() },
	};

	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		ScheduleCreatedChannelCallback(std::move(callback), INVALID_CHANNEL_ID);
		return false;
	}

	Network::Get()->Http().Post("/users/@me/channels", json_str,
		[callback](Http::Response r)
	{
		// HTTP thread. Never log the DM response body (S-5/R-2);
		// status alone is enough to diagnose.
		Logger::Get()->Log(samplog_LogLevel::DEBUG,
			"DM channel create response: status {}", r.status);

		json channel_json;
		bool const ok = (r.status / 100 == 2)
			&& !(channel_json = utils::ParseJsonSafe(r.body)).is_discarded()
			&& channel_json.is_object()
			&& utils::IsValidJson(channel_json, "id", json::value_t::string);

		if (!ok)
		{
			if (r.status / 100 != 2)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"can't create private channel: HTTP status {}", r.status);
			}
			else
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"can't create private channel: invalid JSON response");
			}
			// Failure is always scheduled too (non-2xx, status 0 =
			// never sent, malformed JSON): DCC_GetCreatedPrivateChannel()
			// reads INVALID_CHANNEL_ID inside the callback.
			ScheduleCreatedChannelCallback(callback, INVALID_CHANNEL_ID);
			return;
		}

		// Cache mutation + callback on the main thread only.
		if (!PawnDispatcher::Get()->Dispatch([callback, channel_json]()
		{
			ChannelId_t const channel_id =
				ChannelManager::Get()->AddChannel(channel_json);
			if (!callback)
				return;
			CreatedChannelSlot slot(channel_id);
			callback->Execute();
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"private channel dispatch dropped (dispatcher full/stopped)");
		}
	});

	return true;
}

std::string const &GetPresenceStatusString(ThisBot::PresenceStatus status)
{
	static const std::map<ThisBot::PresenceStatus, std::string> mapping{
		{ ThisBot::PresenceStatus::ONLINE, "online" },
		{ ThisBot::PresenceStatus::DO_NOT_DISTURB, "dnd" },
		{ ThisBot::PresenceStatus::IDLE, "idle" },
		{ ThisBot::PresenceStatus::INVISIBLE, "invisible" },
		{ ThisBot::PresenceStatus::OFFLINE, "offline" },
	};
	static std::string invalid;

	auto it = mapping.find(status);
	if (it == mapping.end())
		return invalid;

	return it->second;
}

namespace
{
	bool HasControlChars(std::string const &text)
	{
		for (unsigned char const c : text)
		{
			if (c < 0x20 || c == 0x7F)
				return true;
		}
		return false;
	}

	bool IsHttpUrl(std::string const &url)
	{
		return url.compare(0, 7, "http://") == 0
			|| url.compare(0, 8, "https://") == 0;
	}

	// True when no rich-presence field is set; an activity
	// with empty name+state only clears when this holds.
	bool HasNoExtraFields(ThisBot::Activity const &a)
	{
		return a.details.empty() && a.url.empty()
			&& a.emoji_name.empty() && a.emoji_id.empty()
			&& !a.emoji_animated && a.start_ts == 0
			&& a.end_ts == 0 && a.start_ms == 0 && a.end_ms == 0
			&& a.application_id.empty() && a.large_image.empty()
			&& a.large_text.empty() && a.small_image.empty()
			&& a.small_text.empty() && a.party_id.empty()
			&& a.party_current < 0 && a.party_max < 0
			&& a.secret_join.empty() && a.secret_spectate.empty()
			&& a.secret_match.empty() && a.button1_label.empty()
			&& a.button1_url.empty() && a.button2_label.empty()
			&& a.button2_url.empty() && a.flags == 0
			&& !a.instance;
	}

	// One gateway "activities" entry with every field the
	// Pawn/JSON surface can express. Caller guarantees the
	// activity is validated and not the clearing form.
	json BuildActivityJson(ThisBot::Activity const &activity)
	{
		json entry = {
			{ "name", activity.name },
			{ "type", static_cast<int>(activity.type) },
		};
		if (!activity.state.empty())
			entry["state"] = activity.state;
		if (!activity.details.empty())
			entry["details"] = activity.details;
		if (!activity.url.empty())
			entry["url"] = activity.url;
		if (!activity.emoji_name.empty())
		{
			json emoji = { { "name", activity.emoji_name } };
			if (!activity.emoji_id.empty())
				emoji["id"] = activity.emoji_id;
			if (activity.emoji_animated)
				emoji["animated"] = true;
			entry["emoji"] = emoji;
		}
		std::int64_t const start_ms = activity.start_ms > 0
			? activity.start_ms : activity.start_ts * 1000;
		std::int64_t const end_ms = activity.end_ms > 0
			? activity.end_ms : activity.end_ts * 1000;
		if (start_ms > 0 || end_ms > 0)
		{
			json timestamps = json::object();
			if (start_ms > 0)
				timestamps["start"] = start_ms;
			if (end_ms > 0)
				timestamps["end"] = end_ms;
			entry["timestamps"] = timestamps;
		}
		if (!activity.application_id.empty())
			entry["application_id"] = activity.application_id;
		if (!activity.large_image.empty()
			|| !activity.small_image.empty())
		{
			json assets = json::object();
			if (!activity.large_image.empty())
				assets["large_image"] = activity.large_image;
			if (!activity.large_text.empty())
				assets["large_text"] = activity.large_text;
			if (!activity.small_image.empty())
				assets["small_image"] = activity.small_image;
			if (!activity.small_text.empty())
				assets["small_text"] = activity.small_text;
			entry["assets"] = assets;
		}
		if (!activity.party_id.empty() || activity.party_current >= 0)
		{
			json party = json::object();
			if (!activity.party_id.empty())
				party["id"] = activity.party_id;
			if (activity.party_current >= 0)
				party["size"] = json::array(
					{ activity.party_current, activity.party_max });
			entry["party"] = party;
		}
		if (!activity.secret_join.empty()
			|| !activity.secret_spectate.empty()
			|| !activity.secret_match.empty())
		{
			json secrets = json::object();
			if (!activity.secret_join.empty())
				secrets["join"] = activity.secret_join;
			if (!activity.secret_spectate.empty())
				secrets["spectate"] = activity.secret_spectate;
			if (!activity.secret_match.empty())
				secrets["match"] = activity.secret_match;
			entry["secrets"] = secrets;
		}
		if (!activity.button1_label.empty())
		{
			json buttons = json::array({ json{
				{ "label", activity.button1_label },
				{ "url", activity.button1_url } } });
			if (!activity.button2_label.empty())
				buttons.push_back(json{
					{ "label", activity.button2_label },
					{ "url", activity.button2_url } });
			entry["buttons"] = buttons;
		}
		if (activity.flags != 0)
			entry["flags"] = activity.flags;
		if (activity.instance)
			entry["instance"] = true;
		return entry;
	}

	json BuildActivitiesJson(ThisBot::Activity const &activity)
	{
		if (activity.name.empty() && activity.state.empty())
			return json::array();
		return json::array({ BuildActivityJson(activity) });
	}

	bool ValidateActivity(ThisBot::Activity const &activity)
	{
		auto fail = [](const char *what)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivity: {}", what);
			return false;
		};
		int const type = static_cast<int>(activity.type);
		if (type < 0 || type > 5)
			return fail("activity type must be 0..5 "
				"(playing/streaming/listening/watching/custom/"
				"competing)");
		// Clearing is valid only as a plain empty activity;
		// assets/buttons/etc. without a name are ambiguous.
		if (activity.name.empty() && activity.state.empty())
		{
			if (!HasNoExtraFields(activity))
				return fail("empty name+state clears the "
					"activity, so no other activity field "
					"may be set");
			return true;
		}
		// Discord caps name/state/details at 128 characters.
		if (activity.name.size() > 128 || activity.state.size() > 128
			|| activity.details.size() > 128
			|| activity.url.size() > 512
			|| activity.emoji_name.size() > 64)
			return fail("field too long (name/state/details "
				"max 128, url max 512, emoji_name max 64)");
		if (activity.type == ThisBot::ActivityType::CUSTOM)
		{
			if (activity.state.empty())
				return fail("custom status (type 4) needs a "
					"non-empty state");
		}
		else if (activity.name.empty())
			return fail("activity name must not be empty "
				"(empty name+state clears the activity)");
		if (!activity.url.empty())
		{
			if (activity.type != ThisBot::ActivityType::STREAMING)
				return fail("url is only valid for streaming "
					"(type 1)");
			if (!IsHttpUrl(activity.url))
				return fail("url must start with http:// or "
					"https://");
		}
		if (!activity.emoji_id.empty()
			&& (activity.emoji_name.empty()
				|| !utils::IsValidSnowflake(activity.emoji_id)))
			return fail("emoji_id needs an emoji_name and must "
				"be a snowflake");
		if (activity.emoji_animated && activity.emoji_id.empty())
			return fail("emoji animated needs a custom "
				"emoji_id");
		std::int64_t const start_ms = activity.start_ms > 0
			? activity.start_ms : activity.start_ts * 1000;
		std::int64_t const end_ms = activity.end_ms > 0
			? activity.end_ms : activity.end_ts * 1000;
		if (activity.start_ts < 0 || activity.end_ts < 0
			|| activity.start_ms < 0 || activity.end_ms < 0
			|| (start_ms > 0 && end_ms > 0 && end_ms < start_ms))
			return fail("timestamps must be >= 0 with "
				"end >= start");
		// Rich presence (wave D2).
		if (!activity.application_id.empty()
			&& !utils::IsValidSnowflake(activity.application_id))
			return fail("application_id must be a snowflake");
		if (activity.large_image.size() > 512
			|| activity.small_image.size() > 512
			|| activity.large_text.size() > 128
			|| activity.small_text.size() > 128
			|| HasControlChars(activity.large_image)
			|| HasControlChars(activity.small_image))
			return fail("assets field too long or has control "
				"characters (image max 512, text max 128)");
		if ((!activity.large_text.empty()
				&& activity.large_image.empty())
			|| (!activity.small_text.empty()
				&& activity.small_image.empty()))
			return fail("assets large_text/small_text need "
				"their large_image/small_image");
		if (activity.party_id.size() > 128
			|| HasControlChars(activity.party_id))
			return fail("party_id max 128 characters, no "
				"control characters");
		if ((activity.party_current < 0)
				!= (activity.party_max < 0)
			|| activity.party_current > 1000000
			|| activity.party_max > 1000000
			|| (activity.party_current >= 0
				&& (activity.party_max < 1
					|| activity.party_current
						> activity.party_max)))
			return fail("party size needs both current and "
				"max (or neither) with 0 <= current <= max, "
				"max >= 1");
		if (activity.secret_join.size() > 128
			|| activity.secret_spectate.size() > 128
			|| activity.secret_match.size() > 128
			|| HasControlChars(activity.secret_join)
			|| HasControlChars(activity.secret_spectate)
			|| HasControlChars(activity.secret_match))
			return fail("secrets max 128 characters each, no "
				"control characters");
		auto check_button = [](std::string const &label,
			std::string const &url, const char *which)
		{
			if (label.empty() && url.empty())
				return true;
			if (label.empty() || url.empty())
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotActivity: {} needs both label "
					"and url", which);
				return false;
			}
			if (label.size() > 32 || url.size() > 512
				|| HasControlChars(label) || !IsHttpUrl(url))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotActivity: {} label max 32, url "
					"max 512 and http(s)://", which);
				return false;
			}
			return true;
		};
		if (!check_button(activity.button1_label,
				activity.button1_url, "button 1")
			|| !check_button(activity.button2_label,
				activity.button2_url, "button 2"))
			return false;
		if (!activity.button2_label.empty()
			&& activity.button1_label.empty())
			return fail("button 2 needs button 1");
		// Known activity flag bits 0..8 (instance, join,
		// spectate, join_request, sync, play,
		// party_privacy_friends, party_privacy_voice_channel,
		// embedded); unknown bits reject instead of sending
		// a payload Discord may close on.
		if (activity.flags < 0 || activity.flags > 0x1FF)
			return fail("flags must be a DCC_ACTIVITY_FLAG_* "
				"bitfield (bits 0..8)");
		return true;
	}

	// Normalized op-3 "d" object text for a fresh presence
	// (since null, afk false), as every non-JSON setter sends.
	std::string BuildPresenceJson(ThisBot::PresenceStatus status,
		json const &activities)
	{
		json presence = {
			{ "since", nullptr },
			{ "activities", activities },
			{ "status", GetPresenceStatusString(status) },
			{ "afk", false },
		};
		std::string text;
		utils::TryDumpJson(presence, text);
		return text;
	}

	bool PresenceStatusFromString(std::string const &text,
		ThisBot::PresenceStatus &out)
	{
		static const std::map<std::string,
			ThisBot::PresenceStatus> mapping{
			{ "online", ThisBot::PresenceStatus::ONLINE },
			{ "idle", ThisBot::PresenceStatus::IDLE },
			{ "dnd", ThisBot::PresenceStatus::DO_NOT_DISTURB },
			{ "invisible", ThisBot::PresenceStatus::INVISIBLE },
			{ "offline", ThisBot::PresenceStatus::OFFLINE },
		};
		auto it = mapping.find(text);
		if (it == mapping.end())
			return false;
		out = it->second;
		return true;
	}

	// --- presence JSON parsing (wave D2) -------------------
	// Strict field validation: unknown keys reject, wrong
	// types reject, nothing is silently dropped. nlohmann in
	// this build predates json.contains(); count() is used.

	bool RejectUnknownKeys(json const &obj,
		std::vector<const char *> const &allowed,
		const char *where)
	{
		for (auto it = obj.begin(); it != obj.end(); ++it)
		{
			bool known = false;
			for (const char *key : allowed)
			{
				if (it.key() == key)
				{
					known = true;
					break;
				}
			}
			if (!known)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotPresenceJson: unknown key \"{}\" "
					"in {}", it.key(), where);
				return false;
			}
		}
		return true;
	}

	// Optional string field: absent leaves dest, present must
	// be a string (null is not accepted; use "" to unset).
	bool JsonOptString(json const &obj, const char *key,
		std::string &dest, const char *where)
	{
		if (obj.count(key) == 0)
			return true;
		if (!obj[key].is_string())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: \"{}\" in {} must be a "
				"string", key, where);
			return false;
		}
		dest = obj[key].get<std::string>();
		return true;
	}

	bool JsonOptBool(json const &obj, const char *key, bool &dest,
		const char *where)
	{
		if (obj.count(key) == 0)
			return true;
		if (!obj[key].is_boolean())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: \"{}\" in {} must be a "
				"boolean", key, where);
			return false;
		}
		dest = obj[key].get<bool>();
		return true;
	}

	bool JsonOptInt(json const &obj, const char *key,
		std::int64_t &dest, const char *where)
	{
		if (obj.count(key) == 0)
			return true;
		if (!obj[key].is_number_integer()
			&& !obj[key].is_number_unsigned())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: \"{}\" in {} must be an "
				"integer", key, where);
			return false;
		}
		if (obj[key].is_number_unsigned()
			&& obj[key].get<std::uint64_t>()
				> static_cast<std::uint64_t>(
					std::numeric_limits<std::int64_t>::max()))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: \"{}\" in {} is too "
				"large", key, where);
			return false;
		}
		dest = obj[key].get<std::int64_t>();
		return true;
	}

	bool ParseActivityJson(json const &obj,
		ThisBot::Activity &out)
	{
		if (!obj.is_object())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: each activity must be "
				"an object");
			return false;
		}
		if (!RejectUnknownKeys(obj,
				{ "name", "type", "state", "details", "url",
					"emoji", "timestamps", "application_id",
					"assets", "party", "secrets", "buttons",
					"flags", "instance" },
				"activity"))
			return false;
		ThisBot::Activity a;
		std::int64_t type = 0;
		std::int64_t flags = 0;
		if (!JsonOptString(obj, "name", a.name, "activity")
			|| !JsonOptString(obj, "state", a.state, "activity")
			|| !JsonOptString(obj, "details", a.details,
				"activity")
			|| !JsonOptString(obj, "url", a.url, "activity")
			|| !JsonOptString(obj, "application_id",
				a.application_id, "activity")
			|| !JsonOptInt(obj, "type", type, "activity")
			|| !JsonOptInt(obj, "flags", flags, "activity")
			|| !JsonOptBool(obj, "instance", a.instance,
				"activity"))
			return false;
		a.type = static_cast<ThisBot::ActivityType>(type);
		if (flags < 0 || flags > 0x1FF)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: activity flags must be "
				"a DCC_ACTIVITY_FLAG_* bitfield (bits 0..8)");
			return false;
		}
		a.flags = static_cast<int>(flags);
		if (obj.count("emoji") > 0)
		{
			json const &emoji = obj["emoji"];
			if (!emoji.is_object()
				|| !RejectUnknownKeys(emoji,
					{ "name", "id", "animated" }, "emoji")
				|| !JsonOptString(emoji, "name", a.emoji_name,
					"emoji")
				|| !JsonOptString(emoji, "id", a.emoji_id,
					"emoji")
				|| !JsonOptBool(emoji, "animated",
					a.emoji_animated, "emoji"))
				return false;
			if (a.emoji_name.empty())
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotPresenceJson: emoji needs a name");
				return false;
			}
		}
		if (obj.count("timestamps") > 0)
		{
			json const &ts = obj["timestamps"];
			if (!ts.is_object()
				|| !RejectUnknownKeys(ts, { "start", "end" },
					"timestamps")
				|| !JsonOptInt(ts, "start", a.start_ms,
					"timestamps")
				|| !JsonOptInt(ts, "end", a.end_ms,
					"timestamps"))
				return false;
		}
		if (obj.count("assets") > 0)
		{
			json const &assets = obj["assets"];
			if (!assets.is_object()
				|| !RejectUnknownKeys(assets,
					{ "large_image", "large_text",
						"small_image", "small_text" },
					"assets")
				|| !JsonOptString(assets, "large_image",
					a.large_image, "assets")
				|| !JsonOptString(assets, "large_text",
					a.large_text, "assets")
				|| !JsonOptString(assets, "small_image",
					a.small_image, "assets")
				|| !JsonOptString(assets, "small_text",
					a.small_text, "assets"))
				return false;
		}
		if (obj.count("party") > 0)
		{
			json const &party = obj["party"];
			if (!party.is_object()
				|| !RejectUnknownKeys(party, { "id", "size" },
					"party")
				|| !JsonOptString(party, "id", a.party_id,
					"party"))
				return false;
			if (party.count("size") > 0)
			{
				json const &size = party["size"];
				if (!size.is_array() || size.size() != 2
					|| (!size[0].is_number_integer()
						&& !size[0].is_number_unsigned())
					|| (!size[1].is_number_integer()
						&& !size[1].is_number_unsigned()))
				{
					Logger::Get()->Log(
						samplog_LogLevel::WARNING,
						"SetBotPresenceJson: party size must "
						"be [current, max] integers");
					return false;
				}
				std::int64_t const cur =
					size[0].get<std::int64_t>();
				std::int64_t const max =
					size[1].get<std::int64_t>();
				if (cur < 0 || cur > 1000000 || max < 0
					|| max > 1000000)
				{
					Logger::Get()->Log(
						samplog_LogLevel::WARNING,
						"SetBotPresenceJson: party size out "
						"of range");
					return false;
				}
				a.party_current = static_cast<int>(cur);
				a.party_max = static_cast<int>(max);
			}
		}
		if (obj.count("secrets") > 0)
		{
			json const &secrets = obj["secrets"];
			if (!secrets.is_object()
				|| !RejectUnknownKeys(secrets,
					{ "join", "spectate", "match" }, "secrets")
				|| !JsonOptString(secrets, "join",
					a.secret_join, "secrets")
				|| !JsonOptString(secrets, "spectate",
					a.secret_spectate, "secrets")
				|| !JsonOptString(secrets, "match",
					a.secret_match, "secrets"))
				return false;
		}
		if (obj.count("buttons") > 0)
		{
			json const &buttons = obj["buttons"];
			if (!buttons.is_array() || buttons.size() > 2)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotPresenceJson: buttons must be an "
					"array of at most 2");
				return false;
			}
			for (std::size_t i = 0; i < buttons.size(); ++i)
			{
				json const &button = buttons[i];
				std::string &label = i == 0
					? a.button1_label : a.button2_label;
				std::string &url = i == 0
					? a.button1_url : a.button2_url;
				if (!button.is_object()
					|| !RejectUnknownKeys(button,
						{ "label", "url" }, "button")
					|| !JsonOptString(button, "label", label,
						"button")
					|| !JsonOptString(button, "url", url,
						"button"))
					return false;
			}
		}
		// An entry inside the array must be a real activity;
		// clearing is "activities": [].
		if (a.name.empty() && a.state.empty())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: activity needs a name "
				"(or state for custom); use "
				"\"activities\":[] to clear");
			return false;
		}
		if (a.type == ThisBot::ActivityType::CUSTOM
			&& a.name.empty())
			a.name = "Custom Status";
		if (!ValidateActivity(a))
			return false;
		out = a;
		return true;
	}
}

bool ThisBot::ApplyPresence(std::string const &presence_json,
	PresenceStatus status, Activity const &first_activity)
{
	if (m_HasPresence && presence_json == m_PresenceJson)
		return true; // unchanged; WebSocket replay covers reconnects
	json presence = utils::ParseJsonSafe(presence_json);
	if (presence.is_discarded() || !presence.is_object())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"ApplyPresence: normalized presence does not parse");
		return false;
	}
	m_PresenceJson = presence_json;
	m_PresenceStatus = status;
	m_Activity = first_activity;
	m_HasPresence = true;
	// WebSocket stores the wrapped op-3 payload and replays
	// it after READY/RESUMED (and reuses its "d" as the
	// identify presence), including when set while
	// disconnected, so Bot sends each distinct presence
	// exactly once and never re-sends on reconnect itself.
	Network::Get()->WebSocket().UpdatePresenceFull(presence);
	return true;
}

bool ThisBot::SetPresenceStatus(PresenceStatus status)
{
	auto const &status_str = GetPresenceStatusString(status);
	if (status_str.empty())
		return false; // invalid status passed

	// Patch only the status: activities/since/afk from the
	// last presence (however it was set) are preserved.
	json presence = m_PresenceJson.empty()
		? json{ { "since", nullptr },
			{ "activities", BuildActivitiesJson(m_Activity) },
			{ "status", status_str }, { "afk", false } }
		: utils::ParseJsonSafe(m_PresenceJson);
	if (presence.is_discarded() || !presence.is_object())
		presence = json{ { "since", nullptr },
			{ "activities", json::array() },
			{ "status", status_str }, { "afk", false } };
	presence["status"] = status_str;
	std::string text;
	if (!utils::TryDumpJson(presence, text))
		return false;
	return ApplyPresence(text, status, m_Activity);
}

void ThisBot::SetActivity(std::string const &name)
{
	Activity activity;
	activity.type = ActivityType::PLAYING;
	activity.name = name;
	ApplyPresence(
		BuildPresenceJson(m_PresenceStatus,
			BuildActivitiesJson(activity)),
		m_PresenceStatus, activity);
}

bool ThisBot::SetActivityEx(Activity const &activity,
	PresenceStatus status)
{
	if (!ValidateActivity(activity))
		return false;
	if (status != PresenceStatus::INVALID
		&& GetPresenceStatusString(status).empty())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"SetBotActivity: invalid presence status {}",
			static_cast<int>(status));
		return false;
	}

	Activity normalized = activity;
	if (normalized.type == ActivityType::CUSTOM
		&& normalized.name.empty() && !normalized.state.empty())
	{
		// Discord's activity object requires a name; clients
		// send this literal for custom statuses and show the
		// state text.
		normalized.name = "Custom Status";
	}

	PresenceStatus const new_status = status == PresenceStatus::INVALID
		? m_PresenceStatus : status;
	return ApplyPresence(
		BuildPresenceJson(new_status,
			BuildActivitiesJson(normalized)),
		new_status, normalized);
}

bool ThisBot::SetPresenceJson(std::string const &presence_json)
{
	if (presence_json.empty() || presence_json.size() > 16384)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"SetBotPresenceJson: presence_json must be "
			"1..16384 characters");
		return false;
	}
	json input = utils::ParseJsonSafe(presence_json);
	if (input.is_discarded() || !input.is_object())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"SetBotPresenceJson: presence_json must be a "
			"JSON object {{since, activities, status, afk}}");
		return false;
	}
	if (!RejectUnknownKeys(input,
			{ "since", "activities", "status", "afk" },
			"presence"))
		return false;

	// Patch semantics: start from the current presence and
	// override only the keys present.
	json presence = m_PresenceJson.empty()
		? json{ { "since", nullptr },
			{ "activities", json::array() },
			{ "status",
				GetPresenceStatusString(m_PresenceStatus) },
			{ "afk", false } }
		: utils::ParseJsonSafe(m_PresenceJson);
	if (presence.is_discarded() || !presence.is_object())
		return false;
	PresenceStatus status = m_PresenceStatus;
	Activity first_activity = m_Activity;

	if (input.count("status") > 0)
	{
		std::string status_str;
		if (!JsonOptString(input, "status", status_str,
				"presence")
			|| !PresenceStatusFromString(status_str, status))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: status must be "
				"online/idle/dnd/invisible/offline");
			return false;
		}
		presence["status"] = status_str;
	}
	if (input.count("since") > 0)
	{
		json const &since = input["since"];
		if (!since.is_null()
			&& !since.is_number_unsigned()
			&& !(since.is_number_integer()
				&& since.get<std::int64_t>() >= 0))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: since must be null or "
				"a unix-milliseconds integer >= 0");
			return false;
		}
		presence["since"] = since;
	}
	if (input.count("afk") > 0)
	{
		bool afk = false;
		if (!JsonOptBool(input, "afk", afk, "presence"))
			return false;
		presence["afk"] = afk;
	}
	if (input.count("activities") > 0)
	{
		json const &activities = input["activities"];
		if (!activities.is_array() || activities.size() > 5)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotPresenceJson: activities must be an "
				"array of at most 5");
			return false;
		}
		json built = json::array();
		first_activity = Activity();
		for (std::size_t i = 0; i < activities.size(); ++i)
		{
			Activity activity;
			if (!ParseActivityJson(activities[i], activity))
				return false;
			if (i == 0)
				first_activity = activity;
			built.push_back(BuildActivityJson(activity));
		}
		presence["activities"] = built;
	}

	std::string text;
	if (!utils::TryDumpJson(presence, text))
		return false;
	return ApplyPresence(text, status, first_activity);
}

void ThisBot::NoteMemberPresence(std::string const &guild_id,
	std::string const &member_id, MemberPresence const &presence)
{
	// Bounded cache: a bot in very many large guilds must
	// not grow this without limit. Clearing wholesale (and
	// re-learning from the next chunk/update) is simpler
	// and safer than an eviction policy here.
	static const std::size_t kMaxMemberPresences = 100000;
	std::string const key = guild_id + "/" + member_id;
	if (m_MemberPresences.size() >= kMaxMemberPresences
		&& m_MemberPresences.count(key) == 0)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"member presence cache full ({} entries); "
			"clearing it", m_MemberPresences.size());
		m_MemberPresences.clear();
	}
	m_MemberPresences[key] = presence;
}

bool ThisBot::GetMemberPresence(std::string const &guild_id,
	std::string const &member_id, MemberPresence &out) const
{
	auto it = m_MemberPresences.find(guild_id + "/" + member_id);
	if (it == m_MemberPresences.end())
		return false;
	out = it->second;
	return true;
}
