#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Command.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

#include <json.hpp>
#include <boost/variant.hpp>

using json = nlohmann::json;
static CommandInteractionOption_t InvalidCommandInteractionChildOption;

struct CommandInteractionOption
{
	COMMAND_OPTION_TYPE m_Type = COMMAND_OPTION_TYPE::OPTION_INVALID;
	std::string m_Name;
	std::string m_FullName;
	std::string m_Value;
	// Autocomplete (interaction type 4): the option the user is
	// currently typing in. Always false for other interaction types.
	bool m_Focused = false;
};

class CommandInteraction
{
public:
	// initial_response_queued: true when the automatic type-5
	// defer for an application command was already sent before
	// this object was created (see discord_auto_defer_commands);
	// false leaves the initial response to the script, which must
	// then answer within Discord's 3-second window.
	CommandInteraction(CommandInteractionId_t id, UserId_t user,
		nlohmann::json const& interaction_json,
		bool initial_response_queued = false);
	~CommandInteraction() = default;
	void ParseOptions(nlohmann::json const& interaction_json, std::string const& guildid);
	void ParseOption(nlohmann::json const& option_json, std::string const& guildid, std::string const& parent_path = "");
	void AddInteractionOption(CommandInteractionOption_t &option);
	std::string GetContent() const;

	CommandInteractionId_t GetPawnId()
	{
		return m_ID;
	}

	GuildId_t GetGuildID()
	{
		return m_Guild;
	}

	ChannelId_t GetChannelID()
	{
		return m_Channel;
	}

	std::vector<UserId_t> const& GetMentions()
	{
		return m_Mentions;
	}

	std::vector<CommandInteractionOption_t> const& GetOptions()
	{
		return m_InteractionOptions;
	}

	CommandInteractionOption const * GetOption(std::size_t offset) const;
	// False when the gateway payload lacked a usable id/token; such an
	// interaction must not be handed to Pawn callbacks.
	bool IsValid() const { return m_Valid; }
	UserId_t GetUserID() const { return m_InteractionUser; }
	// Discord interaction type: 1 ping, 2 application command,
	// 3 message component, 4 autocomplete, 5 modal submit.
	int GetType() const { return m_Type; }
	Snowflake_t const &GetSnowflakeId() const { return m_IDSnowflake; }
	// application_id from the gateway payload ("" if absent; callers
	// fall back to ThisBot::GetApplicationID()).
	Snowflake_t const &GetApplicationId() const { return m_ApplicationId; }
	// True once an initial response (or the automatic type-5 defer
	// for application commands) has been queued. A second initial
	// response is rejected by Discord, so the typed response
	// natives refuse locally instead of queueing a doomed request.
	bool IsResponded() const { return m_Responded; }
	void MarkResponded() { m_Responded = true; }
	// Internal only: the interaction token is a credential. It is
	// never exposed to Pawn and must never be logged; natives copy
	// it into the request path and log only the redacted route.
	Snowflake_t const &GetToken() const { return m_Token; }
	// Full gateway payload, token included: internal use only.
	// Pawn getters pick individual fields out of it; the whole
	// object must never be serialised towards Pawn or a log.
	nlohmann::json const& GetInteractionData() const { return m_InteractionJson; }
	// Wave D1: the interaction's "data" object serialised once
	// at construction (options/resolved for commands, custom_id/
	// values/components for components and modal submits), for
	// DCC_GetInteractionDataJson / DCC_GetInteractionCommandJson.
	// The token is a top-level field, never inside "data", so
	// this text is safe to hand to Pawn. Empty when the payload
	// had no data object or it exceeded kMaxDataJsonBytes (see
	// IsDataJsonOversize); retained with the interaction for the
	// same 15 minutes as the registry entry.
	static const std::size_t kMaxDataJsonBytes = 64 * 1024;
	std::string const &GetDataJson() const { return m_DataJson; }
	bool IsDataJsonOversize() const { return m_DataJsonOversize; }
	// Discord keeps an interaction token valid for 15 minutes;
	// the registry mirrors that lifetime (see the manager below).
	std::chrono::steady_clock::time_point GetCreatedAt() const
	{
		return m_CreatedAt;
	}
	bool IsExpired(std::chrono::steady_clock::time_point now) const;

	void SendEmbed(EmbedId_t embedid, const std::string message = "", std::vector<ActionRowId_t> const &rows = {}, bool ephemeral = false);
	void SendInteractionMessage(const std::string message, std::vector<ActionRowId_t> const &rows = {}, bool ephemeral = false);
	void SendModal(ModalId_t modalid);

private:
	// Depth-capped worker for ParseOption (nested sub-command options
	// come from the network; unbounded recursion is a stack risk).
	void ParseOptionDepth(nlohmann::json const& option_json,
		std::string const& guildid, std::string const& parent_path, int depth);

	CommandInteractionId_t m_ID = INVALID_COMMAND_INTERACTION_ID;
	Snowflake_t m_IDSnowflake;
	Snowflake_t m_Token;
	Snowflake_t m_ApplicationId;
	int m_Type = 0;
	json m_InteractionJson;
	std::string m_DataJson;
	bool m_DataJsonOversize = false;
	ChannelId_t m_Channel = INVALID_CHANNEL_ID;
	GuildId_t m_Guild = INVALID_GUILD_ID;
	UserId_t m_InteractionUser = INVALID_USER_ID;
	std::vector<CommandInteractionOption_t> m_InteractionOptions;
	std::vector<UserId_t> m_Mentions;
	bool m_Responded = false;
	bool m_Valid = false;
	std::chrono::steady_clock::time_point m_CreatedAt =
		std::chrono::steady_clock::now();
};

class CommandInteractionManager : public Singleton<CommandInteractionManager>
{
	friend class Singleton<CommandInteractionManager>;
private:
	CommandInteractionManager() = default;
	~CommandInteractionManager() = default;

private:
	std::map<CommandInteractionId_t, CommandInteraction_t> m_Interactions;
	// Monotonic pawn ids (audit-threading #12), main thread only.
	CommandInteractionId_t m_NextInteractionId = 1;
	// Automatic type-5 defer for application commands. Read on
	// the WebSocket thread (the defer must beat Discord's
	// 3-second initial-response deadline, before the main
	// thread gets a tick), written from the main thread
	// (server.cfg at load, DCC_SetAutoDeferCommands at runtime),
	// hence atomic. Default true = the historical behaviour.
	std::atomic<bool> m_AutoDeferCommands{ true };

	// Main thread only. Drops expired entries, then, while the
	// registry is at/over the cap, evicts the oldest entries.
	// The interaction whose forward is currently running
	// (m_CurrentInteractionID) is never evicted from under it.
	void PruneInteractions(std::chrono::steady_clock::time_point now);
public:
	// Retention: an interaction (and its token, which never
	// leaves C++) stays addressable by its pawn id for
	// kRetention after the delivering forward, matching the
	// 15-minute token lifetime, so response/followup natives
	// can be called later from a timer or a REST callback.
	// Expired entries are pruned lazily on add/lookup (no timer
	// thread); the cap bounds memory under interaction spam,
	// evicting oldest-first. Ids are stable for the whole
	// lifetime and are not reused while an entry lives.
	static const std::chrono::minutes kRetention;
	static const std::size_t kMaxRetainedInteractions = 512;

	// Main thread only. An expired id is pruned and reported
	// invalid, exactly like an unknown id.
	CommandInteraction_t const& FindCommandInteraction(CommandInteractionId_t interaction);
	CommandInteractionId_t AddCommandInteraction(UserId_t user,
		nlohmann::json const& interaction_json,
		bool initial_response_queued = false);
	bool DeleteCommandInteraction(CommandInteractionId_t interaction);
	std::size_t RetainedCount() const { return m_Interactions.size(); }

	bool IsAutoDeferCommands() const
	{
		return m_AutoDeferCommands.load(std::memory_order_relaxed);
	}
	void SetAutoDeferCommands(bool enabled)
	{
		m_AutoDeferCommands.store(enabled, std::memory_order_relaxed);
	}

	CommandInteractionId_t m_CurrentInteractionID = 0;
};