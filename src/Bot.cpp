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
	// Gateway "activities" array for the stored activity: one
	// entry with every field the Pawn parameters can express
	// (name/type/state/url/emoji/timestamps), or an empty
	// array when no activity is set. Assets/party/secrets/
	// buttons have no Pawn parameters and stay unset.
	json BuildActivitiesJson(ThisBot::Activity const &activity)
	{
		if (activity.name.empty() && activity.state.empty())
			return json::array();

		json entry = {
			{ "name", activity.name },
			{ "type", static_cast<int>(activity.type) },
		};
		if (!activity.state.empty())
			entry["state"] = activity.state;
		if (!activity.url.empty())
			entry["url"] = activity.url;
		if (!activity.emoji_name.empty())
		{
			json emoji = { { "name", activity.emoji_name } };
			if (!activity.emoji_id.empty())
				emoji["id"] = activity.emoji_id;
			entry["emoji"] = emoji;
		}
		if (activity.start_ts > 0 || activity.end_ts > 0)
		{
			// Discord timestamps are unix milliseconds; the
			// Pawn parameters are unix seconds.
			json timestamps = json::object();
			if (activity.start_ts > 0)
				timestamps["start"] = activity.start_ts * 1000;
			if (activity.end_ts > 0)
				timestamps["end"] = activity.end_ts * 1000;
			entry["timestamps"] = timestamps;
		}
		return json::array({ entry });
	}

	bool ValidateActivity(ThisBot::Activity const &activity)
	{
		int const type = static_cast<int>(activity.type);
		if (type < 0 || type > 5)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivityEx: activity type must be 0..5 "
				"(playing/streaming/listening/watching/custom/"
				"competing), got {}", type);
			return false;
		}
		// Clearing is always valid.
		if (activity.name.empty() && activity.state.empty())
			return true;
		// Discord caps name/state at 128 characters.
		if (activity.name.size() > 128 || activity.state.size() > 128
			|| activity.url.size() > 512
			|| activity.emoji_name.size() > 64)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivityEx: field too long (name/state "
				"max 128, url max 512, emoji_name max 64)");
			return false;
		}
		if (activity.type == ThisBot::ActivityType::CUSTOM)
		{
			if (activity.state.empty())
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotActivityEx: custom status (type 4) "
					"needs a non-empty state");
				return false;
			}
		}
		else if (activity.name.empty())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivityEx: activity name must not be "
				"empty (empty name+state clears the activity)");
			return false;
		}
		if (!activity.url.empty())
		{
			if (activity.type != ThisBot::ActivityType::STREAMING)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotActivityEx: url is only valid for "
					"streaming (type 1)");
				return false;
			}
			if (activity.url.compare(0, 7, "http://") != 0
				&& activity.url.compare(0, 8, "https://") != 0)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"SetBotActivityEx: url must start with "
					"http:// or https://");
				return false;
			}
		}
		if (!activity.emoji_id.empty()
			&& (activity.emoji_name.empty()
				|| !utils::IsValidSnowflake(activity.emoji_id)))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivityEx: emoji_id needs an emoji_name "
				"and must be a snowflake");
			return false;
		}
		if (activity.start_ts < 0 || activity.end_ts < 0
			|| (activity.start_ts > 0 && activity.end_ts > 0
				&& activity.end_ts < activity.start_ts))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"SetBotActivityEx: timestamps must be unix "
				"seconds >= 0 with end >= start");
			return false;
		}
		return true;
	}
}

void ThisBot::SendPresence()
{
	// Single funnel for presence changes. The last requested
	// status/activity live in m_PresenceStatus/m_Activity;
	// WebSocket::UpdatePresence stores the payload and replays it
	// after READY/RESUMED, including when set while disconnected,
	// so Bot sends each distinct presence exactly once and never
	// re-sends on reconnect (no double presence).
	Network::Get()->WebSocket().UpdatePresence(
		GetPresenceStatusString(m_PresenceStatus),
		BuildActivitiesJson(m_Activity));
	m_HasPresence = true;
}

bool ThisBot::SetPresenceStatus(PresenceStatus status)
{
	auto const &status_str = GetPresenceStatusString(status);
	if (status_str.empty())
		return false; // invalid status passed

	if (m_HasPresence && status == m_PresenceStatus)
		return true; // already the current presence; don't spam gateway

	m_PresenceStatus = status;
	SendPresence();
	return true;
}

void ThisBot::SetActivity(std::string const &name)
{
	Activity activity;
	activity.type = ActivityType::PLAYING;
	activity.name = name;
	if (m_HasPresence && activity == m_Activity)
		return; // unchanged; WebSocket replay covers reconnects

	m_Activity = activity;
	SendPresence();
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
			"SetBotActivityEx: invalid presence status {}",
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
	if (m_HasPresence && normalized == m_Activity
		&& new_status == m_PresenceStatus)
		return true; // unchanged; WebSocket replay covers reconnects

	m_Activity = normalized;
	m_PresenceStatus = new_status;
	SendPresence();
	return true;
}
