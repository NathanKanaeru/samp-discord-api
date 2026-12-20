#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Command.hpp"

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
};

class CommandInteraction
{
public:
	CommandInteraction(CommandInteractionId_t id, UserId_t user, nlohmann::json const& interaction_json);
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
	nlohmann::json const& GetInteractionData() const { return m_InteractionJson; }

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
	json m_InteractionJson;
	ChannelId_t m_Channel = INVALID_CHANNEL_ID;
	GuildId_t m_Guild = INVALID_GUILD_ID;
	UserId_t m_InteractionUser = INVALID_USER_ID;
	std::vector<CommandInteractionOption_t> m_InteractionOptions;
	std::vector<UserId_t> m_Mentions;
	bool m_Responded = false;
	bool m_Valid = false;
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
public:
	CommandInteraction_t const& FindCommandInteraction(CommandInteractionId_t interaction);
	CommandInteractionId_t AddCommandInteraction(UserId_t user, nlohmann::json const& interaction_json);
	bool DeleteCommandInteraction(CommandInteractionId_t interaction);

	CommandInteractionId_t m_CurrentInteractionID = 0;
};