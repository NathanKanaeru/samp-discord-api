#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "Callback.hpp"

#include <cstdint>
#include <string>


class ThisBot : public Singleton<ThisBot>
{
	friend class Singleton<ThisBot>;
public:
	enum class PresenceStatus : int
	{
		INVALID = 0,
		ONLINE,
		IDLE,
		DO_NOT_DISTURB,
		INVISIBLE,
		OFFLINE
	};

	// Discord activity types (gateway op 3 "activities" entry).
	enum class ActivityType : int
	{
		PLAYING = 0,
		STREAMING = 1,
		LISTENING = 2,
		WATCHING = 3,
		CUSTOM = 4,
		COMPETING = 5
	};

	// Full activity as requested through DCC_SetBotActivityEx.
	// Empty name+state = no activity. Timestamps are unix
	// seconds here; the gateway payload carries milliseconds.
	struct Activity
	{
		ActivityType type = ActivityType::PLAYING;
		std::string name;
		std::string state;
		std::string url; // streaming only
		std::string emoji_name;
		std::string emoji_id; // snowflake, "" = unicode emoji
		std::int64_t start_ts = 0;
		std::int64_t end_ts = 0;

		bool operator==(Activity const &other) const
		{
			return type == other.type && name == other.name
				&& state == other.state && url == other.url
				&& emoji_name == other.emoji_name
				&& emoji_id == other.emoji_id
				&& start_ts == other.start_ts
				&& end_ts == other.end_ts;
		}
		bool operator!=(Activity const &other) const
		{
			return !(*this == other);
		}
	};

private:
	ThisBot() = default;
	~ThisBot() = default;

	ThisBot(ThisBot const &) = delete;
	ThisBot &operator=(ThisBot const &) = delete;

private:
	// Last presence requested by the gamemode. ThisBot is the single
	// source of truth on this side of the Bot/WebSocket boundary: every
	// change goes through SendPresence() exactly once, and WebSocket
	// stores the resulting payload and replays it after READY/RESUMED
	// (wave 1), so Bot must not re-send on reconnect itself.
	PresenceStatus m_PresenceStatus = PresenceStatus::ONLINE;
	Activity m_Activity;
	bool m_HasPresence = false; // nothing sent yet; first send always goes out
	ChannelId_t m_CreatedChannelId = INVALID_CHANNEL_ID;
	Snowflake_t m_ApplicationID;

	// RAII slot for DCC_GetCreatedPrivateChannel(): saves the previous
	// value and restores it (not just INVALID) so a nested callback
	// cannot clobber the outer one, even if Execute() throws (#14).
	struct CreatedChannelSlot
	{
		ChannelId_t m_Previous;
		explicit CreatedChannelSlot(ChannelId_t channel_id);
		~CreatedChannelSlot();
		CreatedChannelSlot(CreatedChannelSlot const &) = delete;
		CreatedChannelSlot &operator=(CreatedChannelSlot const &) = delete;
	};

	void SendPresence();
	static void ScheduleCreatedChannelCallback(
		pawn_cb::Callback_t callback, ChannelId_t channel_id);
public:
	void TriggerTypingIndicator(Channel_t const &channel);
	void SetNickname(Guild_t const &guild, std::string const &nickname);

	bool CreatePrivateChannel(User_t const &user, pawn_cb::Callback_t &&callback);
	ChannelId_t GetCreatedPrivateChannelId() const
	{
		return m_CreatedChannelId;
	}

	bool SetPresenceStatus(PresenceStatus status);
	PresenceStatus GetPresenceStatus() const
	{
		return m_PresenceStatus;
	}

	// Legacy name-only activity: type PLAYING, everything else
	// cleared ("" clears the activity). Kept for
	// DCC_SetBotActivity / DCC_ClearBotActivity.
	void SetActivity(std::string const &name);
	std::string const &GetActivityName() const
	{
		return m_Activity.name;
	}
	Activity const &GetActivity() const
	{
		return m_Activity;
	}

	// Full activity + optional status change in one presence
	// update. status INVALID keeps the current status. Returns
	// false (nothing sent, previous presence kept) on invalid
	// input: type outside 0..5, missing name (custom status
	// needs state instead), url on a non-streaming type or
	// without http(s)://, emoji_id without emoji_name or not a
	// snowflake, negative timestamps or end before start, or
	// overlong fields. An activity with empty name and state
	// clears the activity.
	bool SetActivityEx(Activity const &activity,
		PresenceStatus status = PresenceStatus::INVALID);

	void SetApplicationID(Snowflake_t id)
	{
		m_ApplicationID = id;
	}

	Snowflake_t const GetApplicationID()
	{
		return m_ApplicationID;
	}
};
