#include "Command.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"
#include "Bot.hpp"
#include "Guild.hpp"
#include "CommandInteraction.hpp"
#include "Channel.hpp"
#include "User.hpp"
#include "Embed.hpp"
#include "Http.hpp"
#include "Component.hpp"
#include "Modal.hpp"
#include <json.hpp>
#include <limits>
#include <regex>
#include <utility>


// Constructed and used on the main thread only (CommandManager
// dispatches INTERACTION_CREATE there); every gateway field is
// validated before use so a malformed payload yields an invalid
// interaction instead of an exception or a null deref
// (audit-threading #8/#9).
namespace
{
	std::string GetInteractionOptionValue(const json& value)
	{
		if (value.is_string())
			return value.get<std::string>();

		std::string dumped;
		if (!utils::TryDumpJson(value, dumped))
			return std::string();
		return dumped;
	}

	const int kMaxOptionDepth = 8;
}

const std::size_t CommandInteraction::kMaxDataJsonBytes;
const std::chrono::minutes CommandInteractionManager::kRetention(15);

bool CommandInteraction::IsExpired(
	std::chrono::steady_clock::time_point now) const
{
	return now - m_CreatedAt >= CommandInteractionManager::kRetention;
}

CommandInteraction::CommandInteraction(CommandInteractionId_t id, UserId_t user,
	nlohmann::json const& interaction_json,
	bool initial_response_queued) :
	m_ID(id),
	m_InteractionJson(interaction_json),
	m_InteractionUser(user),
	m_Responded(initial_response_queued)
{
	std::int64_t type_value = 0;
	if (!interaction_json.is_object()
		|| !utils::TryGetJsonString(interaction_json, "id", m_IDSnowflake)
		|| !utils::TryGetJsonString(interaction_json, "token", m_Token)
		|| !utils::TryGetJsonInt(interaction_json, "type", type_value))
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"ignoring interaction with missing id/token/type");
		return;
	}
	m_Valid = true;
	int const type = static_cast<int>(type_value);
	m_Type = type;

	// Wave D1: cache the raw "data" object as JSON text (see
	// GetDataJson in the header). Capped like the REST response
	// bodies (64 KiB); an oversize data object (huge resolved
	// sets) is not cached and the getters report it instead of
	// handing Pawn a truncated, unparseable prefix. The
	// interaction itself stays fully usable either way.
	{
		json data_obj;
		if (utils::TryGetJsonObject(interaction_json, "data",
				data_obj))
		{
			std::string dumped;
			if (utils::TryDumpJson(data_obj, dumped))
			{
				if (dumped.size() <= kMaxDataJsonBytes)
					m_DataJson = std::move(dumped);
				else
					m_DataJsonOversize = true;
			}
		}
	}
	utils::TryGetJsonString(interaction_json, "application_id",
		m_ApplicationId);
	if (!utils::IsValidSnowflake(m_ApplicationId))
		m_ApplicationId.clear();

	// guild_id lives at the top level of the interaction object
	// (older code looked inside "data", where Discord does not put
	// it, so guild commands never matched their guild). Fall back to
	// data.guild_id for robustness.
	std::string guild_str;
	if (!utils::TryGetJsonString(interaction_json, "guild_id", guild_str))
	{
		json data_obj;
		if (utils::TryGetJsonObject(interaction_json, "data", data_obj))
			utils::TryGetJsonString(data_obj, "guild_id", guild_str);
	}
	if (!guild_str.empty())
	{
		Guild_t const &guild = GuildManager::Get()->FindGuildById(guild_str);
		if (guild)
			m_Guild = guild->GetPawnId();
	}

	if (type == 4 /*autocomplete*/)
	{
		// No automatic ack: the script answers with
		// DCC_SendInteractionAutocomplete (callback type 8) inside
		// DCC_OnAutocomplete. Options carry the partial value and
		// the focused flag.
		ParseOptions(interaction_json, guild_str);
	}

	if (type == 2 /*application command*/)
	{
		// m_Responded already reflects whether CommandManager
		// sent the automatic defer; with auto-defer off the
		// script owns the initial response (3-second window).

		json data_obj;
		std::string name;
		if (utils::TryGetJsonObject(interaction_json, "data", data_obj)
			&& utils::TryGetJsonString(data_obj, "name", name))
		{
			CommandId_t const command_id = CommandManager::Get()
				->FindCommandIdByName(name, m_Guild);
			Command_t const &command =
				CommandManager::Get()->FindCommand(command_id);
			if (!command)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"received a command interaction for command {} (guild {}) "
					"but no such command is cached", name, guild_str);
			}
		}
		ParseOptions(interaction_json, guild_str);
	}

	std::string channel_str;
	if (utils::TryGetJsonString(interaction_json, "channel_id", channel_str)
		&& !channel_str.empty())
	{
		Channel_t const &channel =
			ChannelManager::Get()->FindChannelById(channel_str);
		if (channel)
		{
			m_Channel = channel->GetPawnId();
		}
		else if (m_Guild == INVALID_GUILD_ID)
		{
			ChannelId_t const cid =
				ChannelManager::Get()->AddDMChannel(interaction_json);
			Channel_t const &dm_channel =
				ChannelManager::Get()->FindChannel(cid);
			if (dm_channel)
				m_Channel = dm_channel->GetPawnId();
		}
	}
}

void CommandInteraction::ParseOptions(nlohmann::json const& interaction_json, std::string const & guildid)
{
	json data_obj;
	if (!utils::TryGetJsonObject(interaction_json, "data", data_obj))
		return;

	json options;
	if (!utils::TryGetJsonArray(data_obj, "options", options))
		return;

	for (auto const &option_json : options)
		ParseOption(option_json, guildid);
}

void CommandInteraction::ParseOption(nlohmann::json const& option_json, std::string const& guildid, std::string const& parent_path)
{
	ParseOptionDepth(option_json, guildid, parent_path, 0);
}

void CommandInteraction::ParseOptionDepth(nlohmann::json const& option_json, std::string const& guildid, std::string const& parent_path, int depth)
{
	if (depth > kMaxOptionDepth || !option_json.is_object())
		return;

	std::int64_t type_value = 0;
	std::string name;
	if (!utils::TryGetJsonInt(option_json, "type", type_value)
		|| type_value < static_cast<std::int64_t>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND)
		|| type_value > static_cast<std::int64_t>(COMMAND_OPTION_TYPE::OPTION_ATTACHMENT)
		|| !utils::TryGetJsonString(option_json, "name", name))
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"skipping interaction option with invalid type/name");
		return;
	}

	CommandInteractionOption tmpoption;
	tmpoption.m_Type = static_cast<COMMAND_OPTION_TYPE>(type_value);
	tmpoption.m_Name = name;
	tmpoption.m_FullName = parent_path.empty() ? tmpoption.m_Name : fmt::format("{}.{:s}", parent_path, tmpoption.m_Name);

	json const *value = utils::FindJsonValue(option_json, "value");
	if (value != nullptr)
		tmpoption.m_Value = GetInteractionOptionValue(*value);

	bool focused = false;
	if (utils::TryGetJsonBool(option_json, "focused", focused))
		tmpoption.m_Focused = focused;

	if (tmpoption.m_Type == COMMAND_OPTION_TYPE::OPTION_STRING && !tmpoption.m_Value.empty() && !guildid.empty())
	{
		static const std::regex mentions("<@!\\s*(\\d+)\\s*>");
		auto mentions_begin = std::sregex_iterator(tmpoption.m_Value.begin(), tmpoption.m_Value.end(), mentions);
		auto mentions_end = std::sregex_iterator();

		for (std::sregex_iterator i = mentions_begin; i != mentions_end; ++i)
		{
			std::string match = (*i)[1].str();
			User_t const &user = UserManager::Get()->FindUserById(match);
			if (user && user->IsValid())
				m_Mentions.push_back(user->GetPawnId());
		}
	}

	std::string const full_name = tmpoption.m_FullName;
	CommandInteractionOption_t option = std::unique_ptr<CommandInteractionOption>(new CommandInteractionOption(std::move(tmpoption)));
	AddInteractionOption(option);

	json child_options;
	if (utils::TryGetJsonArray(option_json, "options", child_options))
	{
		for (auto const &child_option : child_options)
			ParseOptionDepth(child_option, guildid, full_name, depth + 1);
	}
}

void CommandInteraction::AddInteractionOption(CommandInteractionOption_t & option)
{
	if (option)
		m_InteractionOptions.push_back(std::move(option));
}

CommandInteractionOption const * CommandInteraction::GetOption(std::size_t offset) const
{
	if (offset >= m_InteractionOptions.size())
		return nullptr;

	return m_InteractionOptions[offset].get();
}

std::string CommandInteraction::GetContent() const
{
	for (const auto& option : m_InteractionOptions)
	{
		if (option && !option->m_Value.empty())
			return option->m_Value;
	}

	for (const auto& option : m_InteractionOptions)
	{
		if (option)
			return option->m_FullName;
	}

	return "";
}

namespace
{
	bool DumpOrLog(json const &payload, std::string &json_str)
	{
		if (!utils::TryDumpJson(payload, json_str))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"can't serialize JSON: {}", json_str);
			return false;
		}
		return true;
	}
}

void CommandInteraction::SendEmbed(EmbedId_t embedid, const std::string message, std::vector<ActionRowId_t> const &rows, bool ephemeral)
{
	if (!m_Valid)
		return;
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"can't send interaction embed: embed {} not cached", embedid);
		return;
	}

	json data = {
		{ "embeds", {
			json::object()
		}}
	};
	if (!message.empty())
		data["content"] = message;

	data["embeds"][0] = json::object({
			{ "title", embed->GetTitle() },
			{ "description", embed->GetDescription() },
			{ "url", embed->GetUrl() },
			{ "timestamp", embed->GetTimestamp() },
			{ "color", embed->GetColor() },
			{ "footer", {
				{"text", embed->GetFooterText()},
				{"icon_url", embed->GetFooterIconUrl()},
			} },
			{ "thumbnail", json::object() },
			{ "image", json::object() }
		});

	if (!embed->GetThumbnailUrl().empty())
		data["embeds"][0]["thumbnail"]["url"] = embed->GetThumbnailUrl();

	if (!embed->GetImageUrl().empty())
		data["embeds"][0]["image"]["url"] = embed->GetImageUrl();

	if (embed->GetFields().size())
	{
		json field_array = json::array();
		for (const auto& i : embed->GetFields())
		{
			field_array.push_back({
				{"name", i._name},
				{"value", i._value},
				{"inline", i._inline_}
			});
		}
		data["embeds"][0]["fields"] = field_array;
	}

	if (!rows.empty())
	{
		json components = json::array();
		for (auto row_id : rows)
		{
			auto const& row = ComponentManager::Get()->FindActionRow(row_id);
			if (row)
				components.push_back(row->ToJson());
		}
		data["components"] = components;
	}

	if (!m_Responded)
	{
		if (ephemeral)
			data["flags"] = 64; // EPHEMERAL

		json payload = {
			{ "type", 4 }, // CHANNEL_MESSAGE_WITH_SOURCE
			{ "data", data }
		};

		std::string json_str;
		if (!DumpOrLog(payload, json_str))
			return;

		Network::Get()->Http().Post(fmt::format("/interactions/{:s}/{:s}/callback", m_IDSnowflake, m_Token), json_str);
		m_Responded = true;
	}
	else
	{
		if (ephemeral)
			data["flags"] = 64; // EPHEMERAL

		std::string json_str;
		if (!DumpOrLog(data, json_str))
			return;

		/*/webhooks/{application.id}/{interaction.token}/messages/@original*/
		Network::Get()->Http().Patch(fmt::format("/webhooks/{:s}/{:s}/messages/@original", ThisBot::Get()->GetApplicationID(), m_Token), json_str);
	}
}

void CommandInteraction::SendInteractionMessage(const std::string message, std::vector<ActionRowId_t> const &rows, bool ephemeral)
{
	if (!m_Valid)
		return;

	json data_content = json::object();
	if (!message.empty())
		data_content["content"] = message;

	if (!rows.empty())
	{
		json components = json::array();
		for (auto row_id : rows)
		{
			auto const& row = ComponentManager::Get()->FindActionRow(row_id);
			if (row)
				components.push_back(row->ToJson());
		}
		data_content["components"] = components;
	}

	if (!m_Responded)
	{
		if (ephemeral)
			data_content["flags"] = 64; // EPHEMERAL

		json data = {
			{ "type", 4 }, // CHANNEL_MESSAGE_WITH_SOURCE
			{ "data", data_content }
		};

		std::string json_str;
		if (!DumpOrLog(data, json_str))
			return;

		Network::Get()->Http().Post(fmt::format("/interactions/{:s}/{:s}/callback", m_IDSnowflake, m_Token), json_str);
		m_Responded = true;
	}
	else
	{
		if (ephemeral)
			data_content["flags"] = 64; // EPHEMERAL

		std::string json_str;
		if (!DumpOrLog(data_content, json_str))
			return;

		/*/webhooks/{application.id}/{interaction.token}/messages/@original*/
		Network::Get()->Http().Patch(fmt::format("/webhooks/{:s}/{:s}/messages/@original", ThisBot::Get()->GetApplicationID(), m_Token), json_str);
	}
}

void CommandInteraction::SendModal(ModalId_t modalid)
{
	if (!m_Valid)
		return;
	if (m_Responded)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "Cannot send modal: Interaction has already been responded to.");
		return;
	}

	auto const& modal = ModalManager::Get()->FindModal(modalid);
	if (!modal)
		return;

	json data = {
		{ "type", 9 }, // MODAL
		{ "data", modal->ToJson() }
	};

	std::string json_str;
	if (!DumpOrLog(data, json_str))
		return;

	// Modals must be a primary response to the interaction.
	Network::Get()->Http().Post(fmt::format("/interactions/{:s}/{:s}/callback", m_IDSnowflake, m_Token), json_str);
	m_Responded = true;
}

void CommandInteractionManager::PruneInteractions(
	std::chrono::steady_clock::time_point now)
{
	for (auto it = m_Interactions.begin(); it != m_Interactions.end();)
	{
		if (it->first != m_CurrentInteractionID
			&& (!it->second || it->second->IsExpired(now)))
			it = m_Interactions.erase(it);
		else
			++it;
	}

	// Cap: evict oldest-first (by creation time; pawn ids are
	// monotonic but wrap, timestamps do not). The currently
	// executing forward's interaction is exempt, so the size
	// can exceed the cap by at most that one entry.
	while (m_Interactions.size() >= kMaxRetainedInteractions)
	{
		auto oldest = m_Interactions.end();
		for (auto it = m_Interactions.begin();
			it != m_Interactions.end(); ++it)
		{
			if (it->first == m_CurrentInteractionID || !it->second)
				continue;
			if (oldest == m_Interactions.end()
				|| it->second->GetCreatedAt()
					< oldest->second->GetCreatedAt())
				oldest = it;
		}
		if (oldest == m_Interactions.end())
			break;
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"interaction registry full ({} retained); evicting "
			"oldest interaction '{}' before its 15 minutes are up",
			m_Interactions.size(), oldest->first);
		m_Interactions.erase(oldest);
	}
}

CommandInteraction_t const & CommandInteractionManager::FindCommandInteraction(CommandInteractionId_t interaction)
{
	static CommandInteraction_t invalid_command_interaction;
	auto it = m_Interactions.find(interaction);
	if (it == m_Interactions.end() || !it->second)
		return invalid_command_interaction;
	if (interaction != m_CurrentInteractionID
		&& it->second->IsExpired(std::chrono::steady_clock::now()))
	{
		// Token lifetime is over; forget it (token included)
		// instead of queueing a request Discord would reject.
		m_Interactions.erase(it);
		return invalid_command_interaction;
	}
	return it->second;
}

CommandInteractionId_t CommandInteractionManager::AddCommandInteraction(UserId_t user,
	nlohmann::json const& interaction_json,
	bool initial_response_queued)
{
	PruneInteractions(std::chrono::steady_clock::now());

	// Monotonic id, wrapping to a free-id scan instead of overflowing
	// signed cell (audit-threading #12).
	CommandInteractionId_t id = INVALID_COMMAND_INTERACTION_ID;
	for (int attempt = 0; attempt < 2 && id == INVALID_COMMAND_INTERACTION_ID; ++attempt)
	{
		while (m_NextInteractionId > 0
			&& m_NextInteractionId < std::numeric_limits<CommandInteractionId_t>::max())
		{
			CommandInteractionId_t const candidate = m_NextInteractionId++;
			if (m_Interactions.find(candidate) == m_Interactions.end())
			{
				id = candidate;
				break;
			}
		}
		if (id == INVALID_COMMAND_INTERACTION_ID)
			m_NextInteractionId = 1;
	}
	if (id == INVALID_COMMAND_INTERACTION_ID)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command interaction: no free pawn id");
		return INVALID_COMMAND_INTERACTION_ID;
	}

	auto inserted = m_Interactions.emplace(id,
		CommandInteraction_t(new CommandInteraction(id, user,
			interaction_json, initial_response_queued)));
	if (!inserted.second || !inserted.first->second)
	{
		m_Interactions.erase(id);
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command interaction: duplicate key '{}'", id);
		return INVALID_COMMAND_INTERACTION_ID;
	}

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully created command interaction with id '{}'", id);
	return id;
}

bool CommandInteractionManager::DeleteCommandInteraction(CommandInteractionId_t interaction)
{
	if (m_Interactions.find(interaction) == m_Interactions.end())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING, "attempted to delete command interaction with id '{}' but it does not exist", interaction);
		return false;
	}

	m_Interactions.erase(interaction);
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully deleted command interaction with id '{}'", interaction);
	return true;
}
