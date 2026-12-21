#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "Callback.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>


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

	// Full activity as requested through DCC_SetBotActivityEx /
	// DCC_SetBotActivityFull / DCC_SetBotPresenceJson (wave D2).
	// Empty name+state = no activity (only valid when every
	// other field is empty too). start_ts/end_ts are unix
	// seconds (Pawn parameters); start_ms/end_ms are the wire
	// form (unix milliseconds, from presence JSON) and win
	// when set. party_current/party_max -1 = unset.
	struct Activity
	{
		ActivityType type = ActivityType::PLAYING;
		std::string name;
		std::string state;
		std::string details;
		std::string url; // streaming only
		std::string emoji_name;
		std::string emoji_id; // snowflake, "" = unicode emoji
		bool emoji_animated = false;
		std::int64_t start_ts = 0;
		std::int64_t end_ts = 0;
		std::int64_t start_ms = 0;
		std::int64_t end_ms = 0;
		// Rich-presence fields (wave D2). application_id is the
		// Discord application that owns the asset keys below;
		// without it Discord cannot resolve large/small_image.
		std::string application_id;
		std::string large_image;
		std::string large_text;
		std::string small_image;
		std::string small_text;
		std::string party_id;
		int party_current = -1;
		int party_max = -1;
		std::string secret_join;
		std::string secret_spectate;
		std::string secret_match;
		// At most two buttons; each needs label AND url, and
		// button 2 requires button 1.
		std::string button1_label;
		std::string button1_url;
		std::string button2_label;
		std::string button2_url;
		int flags = 0; // DCC_ACTIVITY_FLAG_* bitfield, 0 = unset
		bool instance = false;

		bool operator==(Activity const &other) const
		{
			return type == other.type && name == other.name
				&& state == other.state
				&& details == other.details && url == other.url
				&& emoji_name == other.emoji_name
				&& emoji_id == other.emoji_id
				&& emoji_animated == other.emoji_animated
				&& start_ts == other.start_ts
				&& end_ts == other.end_ts
				&& start_ms == other.start_ms
				&& end_ms == other.end_ms
				&& application_id == other.application_id
				&& large_image == other.large_image
				&& large_text == other.large_text
				&& small_image == other.small_image
				&& small_text == other.small_text
				&& party_id == other.party_id
				&& party_current == other.party_current
				&& party_max == other.party_max
				&& secret_join == other.secret_join
				&& secret_spectate == other.secret_spectate
				&& secret_match == other.secret_match
				&& button1_label == other.button1_label
				&& button1_url == other.button1_url
				&& button2_label == other.button2_label
				&& button2_url == other.button2_url
				&& flags == other.flags
				&& instance == other.instance;
		}
		bool operator!=(Activity const &other) const
		{
			return !(*this == other);
		}
	};

	// One member's last known presence (wave D2), keyed by
	// (guild_id, member_id) snowflakes. Filled from
	// GUILD_MEMBERS_CHUNK "presences" and kept fresh by
	// PRESENCE_UPDATE; read through DCC_GetMemberPresenceStatus
	// / DCC_GetMemberPresenceJson. activities/client_status
	// are compact JSON text ("[]"/"{}" when absent).
	struct MemberPresence
	{
		std::string status;
		std::string activities_json = "[]";
		std::string client_status_json = "{}";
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
	Activity m_Activity; // mirror of the first activity, if any
	// Normalized op-3 "d" object as compact JSON: the single
	// authoritative presence state (status + since + afk + up
	// to 5 activities). Every setter builds a candidate,
	// compares it against this string (dedup), and only then
	// hands it to WebSocket, which stores the wrapped payload
	// and replays it after READY/RESUMED and reuses its "d"
	// as the identify presence -- so the last presence set
	// through ANY native (legacy, Ex, Full, Json, status-only)
	// is exactly what reconnects replay. "" = nothing set yet.
	std::string m_PresenceJson;
	bool m_HasPresence = false; // nothing sent yet; first send always goes out
	// Member presence cache (wave D2), main thread only like
	// the rest of ThisBot. Key: guild_id + "/" + member_id.
	// Bounded: at the cap the whole cache is cleared (logged)
	// rather than growing without limit on huge guilds;
	// entries are re-learned from the next chunk/update.
	std::unordered_map<std::string, MemberPresence>
		m_MemberPresences;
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

	// Single funnel for presence changes: presence_json is a
	// normalized op-3 "d" object (compact JSON text). Dedups
	// against m_PresenceJson, updates the status/activity
	// mirrors, and hands the payload to WebSocket exactly
	// once per distinct presence. False only when the text
	// does not parse back (internal error; nothing sent).
	bool ApplyPresence(std::string const &presence_json,
		PresenceStatus status, Activity const &first_activity);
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

	// Full presence from JSON (DCC_SetBotPresenceJson, wave
	// D2): a gateway presence object
	// {since, activities[], status, afk} with patch
	// semantics -- absent keys keep their current values, so
	// {"status":"idle"} changes only the status and
	// {"activities":[]} clears the activity. Each activity
	// is validated field by field (assets/party/secrets/
	// buttons/flags/instance/application_id included);
	// unknown keys anywhere reject the whole update and the
	// previous presence is kept. Timestamps inside the JSON
	// are unix milliseconds (the wire form). At most 5
	// activities. Returns false on any invalid input.
	bool SetPresenceJson(std::string const &presence_json);

	// Member presence cache (wave D2). Main thread only.
	// Note* is called from the GUILD_MEMBERS_CHUNK /
	// PRESENCE_UPDATE handlers WebSocket::Initialize
	// registers; Get* backs the Pawn getters and returns
	// false when nothing is known for that pair yet.
	void NoteMemberPresence(std::string const &guild_id,
		std::string const &member_id,
		MemberPresence const &presence);
	bool GetMemberPresence(std::string const &guild_id,
		std::string const &member_id,
		MemberPresence &out) const;

	void SetApplicationID(Snowflake_t id)
	{
		m_ApplicationID = id;
	}

	Snowflake_t const GetApplicationID()
	{
		return m_ApplicationID;
	}
};
