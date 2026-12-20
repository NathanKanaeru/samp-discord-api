#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "Callback.hpp"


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
	std::string m_ActivityName;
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

	void SetActivity(std::string const &name);
	std::string const &GetActivityName() const
	{
		return m_ActivityName;
	}

	void SetApplicationID(Snowflake_t id)
	{
		m_ApplicationID = id;
	}

	Snowflake_t const GetApplicationID()
	{
		return m_ApplicationID;
	}
};
