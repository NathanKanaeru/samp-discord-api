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

void ThisBot::SendPresence()
{
	// Single funnel for presence changes. The last requested
	// status/activity live in m_PresenceStatus/m_ActivityName;
	// WebSocket::UpdateStatus stores the payload and replays it after
	// READY/RESUMED (wave 1), including when set while disconnected,
	// so Bot sends each distinct presence exactly once and never
	// re-sends on reconnect (no double presence).
	//
	// NOTE for the WebSocket slice: UpdateStatus still builds the
	// deprecated "game" field; API v10 wants
	//   "activities": [{ "name": <activity>, "type": 0 }]
	// (empty array when no activity). The payload is constructed
	// inside WebSocket::UpdateStatus, so that change cannot be made
	// from Bot.cpp -- see the worker report.
	Network::Get()->WebSocket().UpdateStatus(
		GetPresenceStatusString(m_PresenceStatus), m_ActivityName);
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
	if (m_HasPresence && name == m_ActivityName)
		return; // unchanged; WebSocket replay covers reconnects

	m_ActivityName = name;
	SendPresence();
}
