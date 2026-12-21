#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>

#include <json.hpp>

using json = nlohmann::json;
static CommandOption_t InvalidCommandOption;
static Command_t InvalidCommand;

enum class COMMAND_OPTION_TYPE : int
{
	OPTION_INVALID = 0, // unset; never sent to Discord
	OPTION_SUB_COMMAND = 1,
	OPTION_SUB_COMMAND_GROUP = 2,
	OPTION_STRING = 3,
	OPTION_INTEGER = 4,
	OPTION_BOOLEAN = 5,
	OPTION_USER = 6,
	OPTION_CHANNEL = 7,
	OPTION_ROLE = 8,
	// API v10 additions (additive; existing values unchanged), mirrored
	// in discord-connector.inc.in / DCC_AddCommandOption.
	OPTION_MENTIONABLE = 9,
	OPTION_NUMBER = 10,
	OPTION_ATTACHMENT = 11
};

class CommandOption
{
private:
	Command_t & m_CommandParent = InvalidCommand;
	CommandOption_t & m_OptionParent = InvalidCommandOption;
	COMMAND_OPTION_TYPE m_Type = COMMAND_OPTION_TYPE::OPTION_INVALID;
	// Insertion order matters: Discord rejects required options
	// after optional ones, so options must serialize in add order.
	std::vector<std::pair<std::string, CommandOption_t>> m_ChildOptions;
	std::string m_Name;
	std::string m_Description;
	bool m_Required = true;
public:
	CommandOption() {};

	void SetType(COMMAND_OPTION_TYPE type)
	{
		m_Type = type;
	}

	void AddOption(std::string const & name, CommandOption_t & option)
	{
		m_ChildOptions.emplace_back(name, std::move(option));
	}

	void SetName(std::string name)
	{
		m_Name = name;
	}

	void SetDescription(std::string description)
	{
		m_Description = description;
	}

	void SetRequired(bool required)
	{
		m_Required = required;
	}

	COMMAND_OPTION_TYPE GetType()
	{
		return m_Type;
	}

	std::vector<std::pair<std::string, CommandOption_t>> & GetChildOptions()
	{
		return m_ChildOptions;
	}

	std::string const & GetName()
	{
		return m_Name;
	}

	std::string const & GetDescription()
	{
		return m_Description;
	}

	bool IsRequired()
	{
		return m_Required;
	}

	CommandOption_t const & GetOptionParent()
	{
		return m_OptionParent;
	}
};


class Command
{
public:
	Command(Snowflake_t const& id, std::string const& name, std::string const& description, GuildId_t guild);
	~Command() = default;

	void AddOption(std::string const & name, CommandOption_t & option)
	{
		m_Options.emplace_back(name, std::move(option));
	}

	std::string const& GetName()
	{
		return m_Name;
	}

	GuildId_t const & GetGuild()
	{
		return m_Guild;
	}

	std::string const& GetCallback()
	{
		return m_Callback;
	}

	nlohmann::json DumpToJson();
	void DumpOptionToJson(CommandOption_t & option, nlohmann::json& command_json);
	void HandleNewCreation();
	void SetCallback(std::string const& callback);
	void SetGuild(const GuildId_t guild) {
		m_Guild = guild;
	}

	void AllowEveryone(bool allow) {
		m_DefaultEveryone = allow;
	}
	/*void SetPermission(RoleId_t role, bool permission) {
		m_Permissions.emplace(role, permission);
	}*/
	void DeleteFromDiscord();

	// Pawn id of this command inside CommandManager (INVALID until the
	// manager assigns one). Lets async HTTP completions find the command
	// again on the main thread instead of capturing a raw `this`.
	CommandId_t GetPawnId() const { return m_PawnId; }
	void SetPawnId(CommandId_t id) { m_PawnId = id; }
	Snowflake_t const &GetId() const { return m_ID; }
	void SetId(Snowflake_t const &id) { m_ID = id; }
	bool IsValid() const { return m_Valid; }
private:
	Snowflake_t m_ID;
	std::string m_Name;
	std::string m_Description;
	GuildId_t m_Guild = INVALID_GUILD_ID;
	bool m_DefaultEveryone = true;
	std::vector<std::pair<std::string, CommandOption_t>> m_Options;
	//std::map<RoleId_t, bool> m_Permissions;
	std::string m_Callback;
	bool m_Valid = false;
	CommandId_t m_PawnId = INVALID_COMMAND_ID;
};

class CommandManager : public Singleton<CommandManager>
{
	friend class Singleton<CommandManager>;
private:
	CommandManager() = default;
	~CommandManager() = default;

private:
	std::map<CommandId_t, Command_t> m_Commands;
	const unsigned int m_InitValue = 1;
	std::atomic<unsigned int> m_Initialized{ 0 };
	std::atomic<bool> m_HandlersRegistered{ false };
	// READY application flags (wave D1): application.flags from
	// the READY dispatch (Command.cpp handler in this slice),
	// refreshed on every READY and also filled from the
	// /oauth2/applications/@me fetch chain. Written on the
	// WebSocket/HTTP thread, read by DCC_GetBotApplicationFlags
	// on the main thread, hence atomic. m_HasApplicationFlags
	// distinguishes "not ready yet" from a genuine flags == 0.
	// The application id itself stays in ThisBot
	// (SetApplicationID in the same READY handler).
	std::atomic<std::uint64_t> m_ApplicationFlags{ 0 };
	std::atomic<bool> m_HasApplicationFlags{ false };
	// Monotonic pawn ids (audit-threading #12), main thread only.
	CommandId_t m_NextCommandId = 1;
public:
	void Initialize();
	void ParseOptionData(Command_t& command, nlohmann::json& option_json, CommandOption_t & parent_option = InvalidCommandOption);
	void ParseCommandCreationData(nlohmann::json& command, GuildId_t guild = INVALID_GUILD_ID);
	Command_t & AddCommandInternal(Snowflake_t const& snowflake, std::string const& name, std::string const& description, GuildId_t guild);
	CommandId_t AddCommand(std::string const & name, std::string const & description);
	bool DeleteCommand(CommandId_t id);
	Command_t const & FindCommand(CommandId_t command);
	CommandId_t const & FindCommandIdByName(std::string const& name, GuildId_t guild = INVALID_GUILD_ID);

	bool IsInitialized()
	{
		return m_Initialized.load() >= m_InitValue;
	}
	// Called on the main thread when the READY command fetch chain
	// finishes (successfully or not, so init never hangs).
	void MarkInitialized();
	// READY application flags (see m_ApplicationFlags above).
	void SetApplicationFlags(std::uint64_t flags)
	{
		m_ApplicationFlags.store(flags, std::memory_order_relaxed);
		m_HasApplicationFlags.store(true, std::memory_order_relaxed);
	}
	// False until the first READY (or application fetch) lands.
	bool GetApplicationFlags(std::uint64_t &flags) const
	{
		if (!m_HasApplicationFlags.load(std::memory_order_relaxed))
			return false;
		flags = m_ApplicationFlags.load(std::memory_order_relaxed);
		return true;
	}
};	