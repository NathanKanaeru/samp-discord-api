#include "Command.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Callback.hpp"
#include "Logger.hpp"
#include "utils.hpp"
#include "Bot.hpp"
#include "Guild.hpp"
#include "CommandInteraction.hpp"
#include "User.hpp"
#include "Role.hpp"
#include "SampConfigReader.hpp"

#include <limits>
#include <memory>


// Threading model (audit-threading #2): the command/interaction/user
// caches are only mutated on the main thread. Gateway handlers run on
// the WebSocket thread and HTTP completions on the HTTP thread; both
// validate/extract/parse there and Dispatch() the mutation + Pawn
// callback to the main thread. No async lambda captures a raw `this`
// or a Command*; singletons are re-fetched and objects re-found by
// pawn id on the main thread, so a deleted command cannot be touched
// by a late HTTP response.

namespace
{
	// RAII slot for DCC_GetCurrentInteraction()-style access: restores
	// the previous value instead of blindly resetting to INVALID, so
	// nested callbacks cannot clobber each other (audit-threading #14).
	struct CurrentInteractionSlot
	{
		CommandInteractionId_t m_Previous;
		explicit CurrentInteractionSlot(CommandInteractionId_t id) :
			m_Previous(CommandInteractionManager::Get()->m_CurrentInteractionID)
		{
			CommandInteractionManager::Get()->m_CurrentInteractionID = id;
		}
		~CurrentInteractionSlot()
		{
			CommandInteractionManager::Get()->m_CurrentInteractionID = m_Previous;
		}
		CurrentInteractionSlot(CurrentInteractionSlot const &) = delete;
		CurrentInteractionSlot &operator=(CurrentInteractionSlot const &) = delete;
	};

	// State of the READY -> fetch application -> fetch commands chain.
	// Only ever touched inside dispatched (main-thread) lambdas; HTTP
	// callbacks merely parse and dispatch. Held by shared_ptr so the
	// chain survives independently of any manager instance.
	struct CommandInitState
	{
		json global_commands; // parsed array, once received
		bool have_global = false;
		int pending_guilds = 0;
		bool finished = false;
	};

	void MaybeFinishCommandInit(std::shared_ptr<CommandInitState> const &state)
	{
		if (state->finished || !state->have_global || state->pending_guilds > 0)
			return;
		state->finished = true;

		if (state->global_commands.is_array())
		{
			for (auto const &command : state->global_commands)
				CommandManager::Get()->ParseCommandCreationData(
					const_cast<json &>(command));
		}
		CommandManager::Get()->MarkInitialized();
	}

	// Same truthy spellings as main.cpp's ParseConfigBool, so
	// every discord_* server.cfg switch reads alike.
	bool ParseConfigBoolValue(std::string const &value)
	{
		std::string v;
		for (std::size_t i = 0; i < value.size(); ++i)
		{
			char c = value[i];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
				continue;
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
			v.push_back(c);
		}
		return v == "1" || v == "true" || v == "yes" || v == "on";
	}

	// Extract the invoking user object from an interaction payload.
	// Guild interactions carry member.user, DM interactions carry user.
	bool ExtractInteractionUser(json const &data, json &user_json)
	{
		json member;
		if (utils::TryGetJsonObject(data, "member", member)
			&& utils::TryGetJsonObject(member, "user", user_json))
			return true;
		return utils::TryGetJsonObject(data, "user", user_json);
	}
}

Command::Command(Snowflake_t const& id, std::string const& name, std::string const& description, GuildId_t guild) :
	m_ID(id),
	m_Name(name),
	m_Description(description),
	m_Guild(guild),
	m_Valid(true)
{
}

nlohmann::json Command::DumpToJson()
{
	nlohmann::json dump_json;

	dump_json["name"] = m_Name;
	dump_json["description"] = m_Description;

	if (GetGuild() != INVALID_GUILD_ID && !m_DefaultEveryone) {
		dump_json["default_member_permissions"] = "0";
	}

	if (m_Options.size())
	{
		dump_json["options"] = json::array();
		for (auto& option : m_Options)
		{
			if (option.second)
				DumpOptionToJson(option.second, dump_json);
		}
	}
	return dump_json;
}

void Command::DumpOptionToJson(CommandOption_t& option, nlohmann::json& command_json)
{
	if (!option)
		return;
	if (!command_json.is_object())
		return;
	if (command_json.find("options") == command_json.end()
		|| !command_json["options"].is_array())
		command_json["options"] = json::array();

	json option_json = json::object();
	option_json["type"] = static_cast<int>(option->GetType());
	option_json["name"] = option->GetName();
	option_json["description"] = option->GetDescription();
	option_json["required"] = option->IsRequired();

	if (option->GetChildOptions().size())
	{
		option_json["options"] = json::array();
		for (auto & options : option->GetChildOptions())
		{
			if (options.second)
				DumpOptionToJson(options.second, option_json);
		}
	}

	command_json["options"].push_back(option_json);
}

void Command::HandleNewCreation()
{
	std::string api;
	Snowflake_t const app_id = ThisBot::Get()->GetApplicationID();
	if (app_id.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command '{}': application id not known yet", m_Name);
		return;
	}

	if (GetGuild() != INVALID_GUILD_ID)
	{
		Guild_t const &guild = GuildManager::Get()->FindGuild(GetGuild());
		if (!guild || guild->GetId().empty())
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"can't create command '{}': guild {} not cached",
				m_Name, GetGuild());
			return;
		}
		api = fmt::format("/applications/{:s}/guilds/{:s}/commands", app_id, guild->GetId());
	}
	else
	{
		api = fmt::format("/applications/{:s}/commands", app_id);
	}

	auto data = DumpToJson();
	std::string json_str;
	if (!utils::TryDumpJson(data, json_str))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR, "can't serialize JSON: {}", json_str);
		return;
	}

	// Capture values, not `this`: the command may be deleted before
	// Discord answers. It is re-found by pawn id on the main thread.
	CommandId_t const pawn_id = m_PawnId;
	std::string const name = m_Name;
	GuildId_t const guild_id = m_Guild;
	Network::Get()->Http().Post(api, json_str,
		[pawn_id, name, guild_id](Http::Response r)
	{
		// HTTP thread: parse + validate only.
		Snowflake_t command_id;
		bool const ok = (r.status / 100 == 2)
			&& utils::TryGetJsonString(
				utils::ParseJsonSafe(r.body), "id", command_id)
			&& utils::IsValidSnowflake(command_id);
		if (!ok)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"can't create command '{}': HTTP status {}", name, r.status);
			return;
		}

		if (!PawnDispatcher::Get()->Dispatch([pawn_id, name, guild_id, command_id]()
		{
			CommandId_t id = pawn_id;
			if (id == INVALID_COMMAND_ID)
				id = CommandManager::Get()->FindCommandIdByName(name, guild_id);
			Command_t const &command = CommandManager::Get()->FindCommand(id);
			if (!command)
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"created command '{}' ({}) no longer cached; dropping id",
					name, command_id);
				return;
			}
			command->SetId(command_id);
			Logger::Get()->Log(samplog_LogLevel::INFO,
				"successfully got a created response from discord for command '{:s}'",
				name);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"command creation dispatch dropped (dispatcher full/stopped)");
		}
	});
}

void Command::SetCallback(std::string const& callback)
{
	m_Callback = callback;
}

void Command::DeleteFromDiscord()
{
	if (m_ID.empty())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"can't delete command '{}' from Discord: no snowflake id yet", m_Name);
		return;
	}

	std::string delete_url;
	if (GetGuild() != INVALID_GUILD_ID)
	{
		auto const & guild = GuildManager::Get()->FindGuild(GetGuild());
		if (!guild || guild->GetId().empty())
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"can't delete command '{}' from Discord: guild {} not cached",
				m_Name, GetGuild());
			return;
		}
		delete_url = fmt::format("/applications/{}/guilds/{}/commands/{}", ThisBot::Get()->GetApplicationID(), guild->GetId(), m_ID);
	}
	else
	{
		delete_url = fmt::format("/applications/{}/commands/{}", ThisBot::Get()->GetApplicationID(), m_ID);
	}
	Network::Get()->Http().Delete(delete_url);
}

// Manager
void CommandManager::MarkInitialized()
{
	m_Initialized.store(m_InitValue);
}

void CommandManager::Initialize()
{
	// The event map is a multimap with no unregister: registering
	// twice would fire DCC_OnInteraction twice per interaction.
	if (m_HandlersRegistered.exchange(true))
		return;

	// server.cfg: discord_auto_defer_commands 0 disables the
	// automatic type-5 defer for application commands, leaving
	// the initial response (e.g. an ephemeral reply or a modal)
	// to the script, which must then answer within Discord's
	// 3-second window. Absent = on, the historical behaviour.
	// DCC_SetAutoDeferCommands overrides this at runtime.
	{
		std::string auto_defer_str;
		if (SampConfigReader::Get()->GetVar(
				"discord_auto_defer_commands", auto_defer_str))
		{
			bool const enabled = ParseConfigBoolValue(auto_defer_str);
			CommandInteractionManager::Get()
				->SetAutoDeferCommands(enabled);
			Logger::Get()->Log(samplog_LogLevel::INFO,
				"discord_auto_defer_commands={}: application "
				"commands {} auto-deferred", enabled ? 1 : 0,
				enabled ? "are" : "are not");
		}
	}

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::READY, [](json const& data)
	{
		(void)data;
		// Start the fetch chain on the main thread so every cache
		// read/write below happens there.
		if (!PawnDispatcher::Get()->Dispatch([]()
		{
			auto state = std::make_shared<CommandInitState>();
			Network::Get()->Http().Get("/api/oauth2/applications/@me",
				[state](Http::Response r)
			{
				Snowflake_t app_id;
				json const application_json =
					utils::ParseJsonSafe(r.body);
				bool const ok = (r.status / 100 == 2)
					&& utils::TryGetJsonString(
						application_json, "id", app_id)
					&& utils::IsValidSnowflake(app_id);
				// Wave D1: the application object also
				// carries "flags"; cache it for
				// DCC_GetBotApplicationFlags as a fallback
				// for a READY payload without flags.
				std::uint64_t application_flags = 0;
				bool const have_flags = ok
					&& utils::TryGetJsonUInt(application_json,
						"flags", application_flags);
				if (!ok)
				{
					Logger::Get()->Log(samplog_LogLevel::WARNING,
						"can't fetch application id: HTTP status {}; "
						"command cache stays empty", r.status);
					// Do not hang initialization forever on failure.
					PawnDispatcher::Get()->Dispatch([state]()
					{
						state->have_global = true;
						MaybeFinishCommandInit(state);
					});
					return;
				}

				PawnDispatcher::Get()->Dispatch(
					[state, app_id, application_flags, have_flags]()
				{
					ThisBot::Get()->SetApplicationID(app_id);
					if (have_flags)
						CommandManager::Get()
							->SetApplicationFlags(
								application_flags);

					std::vector<GuildId_t> const guilds =
						GuildManager::Get()->GetGuilds();
					state->pending_guilds = static_cast<int>(guilds.size());

					for (GuildId_t const guild : guilds)
					{
						Guild_t const &guild_obj =
							GuildManager::Get()->FindGuild(guild);
						if (!guild_obj || guild_obj->GetId().empty())
						{
							state->pending_guilds--;
							continue;
						}
						Network::Get()->Http().Get(
							fmt::format("/applications/{:s}/guilds/{:s}/commands",
								app_id, guild_obj->GetId()),
							[state, guild](Http::Response guild_command)
						{
							json commands = utils::ParseJsonSafe(guild_command.body);
							bool const guild_ok =
								(guild_command.status / 100 == 2)
								&& commands.is_array();
							if (!guild_ok)
							{
								Logger::Get()->Log(samplog_LogLevel::WARNING,
									"can't fetch guild commands: HTTP status {}",
									guild_command.status);
								commands = json::array();
							}
							PawnDispatcher::Get()->Dispatch(
								[state, guild, commands]()
							{
								for (auto const &command : commands)
								{
									CommandManager::Get()->ParseCommandCreationData(
										const_cast<json &>(command), guild);
								}
								state->pending_guilds--;
								MaybeFinishCommandInit(state);
							});
						});
					}

					Network::Get()->Http().Get(
						fmt::format("/applications/{:s}/commands", app_id),
						[state](Http::Response commandr)
					{
						json commands = utils::ParseJsonSafe(commandr.body);
						bool const global_ok = (commandr.status / 100 == 2)
							&& commands.is_array();
						if (!global_ok)
						{
							Logger::Get()->Log(samplog_LogLevel::WARNING,
								"can't fetch global commands: HTTP status {}",
								commandr.status);
							commands = json::array();
						}
						PawnDispatcher::Get()->Dispatch([state, commands]()
						{
							state->global_commands = commands;
							state->have_global = true;
							MaybeFinishCommandInit(state);
						});
					});

					MaybeFinishCommandInit(state);
				});
			}, false);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"READY command-init dispatch dropped (dispatcher full/stopped)");
		}
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::INTERACTION_CREATE, [](const json& data)
	{
		// WebSocket thread: validate + extract, then dispatch all
		// cache mutation and the Pawn forward to the main thread.
		std::int64_t type_value = 0;
		Snowflake_t interaction_id;
		std::string token;
		if (!utils::TryGetJsonInt(data, "type", type_value)
			|| !utils::TryGetJsonString(data, "id", interaction_id)
			|| !utils::TryGetJsonString(data, "token", token))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring INTERACTION_CREATE with missing type/id/token");
			return;
		}
		int const type = static_cast<int>(type_value);

		if (type == 2 /*application command*/)
		{
			json data_obj;
			std::string command_name;
			json user_json;
			if (!utils::TryGetJsonObject(data, "data", data_obj)
				|| !utils::TryGetJsonString(data_obj, "name", command_name)
				|| !ExtractInteractionUser(data, user_json))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"ignoring application command interaction with "
					"missing data.name/user");
				return;
			}

			// Deferred ack must go out immediately (3s deadline),
			// before the main thread gets a tick -- unless
			// auto-defer is off, in which case the script owns
			// the initial response and must send it (any type,
			// ephemeral included) within that same 3 seconds.
			bool const auto_deferred = CommandInteractionManager::Get()
				->IsAutoDeferCommands();
			if (auto_deferred)
			{
				std::string json_str;
				if (utils::TryDumpJson(json{ { "type", 5 } }, json_str))
				{
					Network::Get()->Http().Post(
						fmt::format("/interactions/{:s}/{:s}/callback",
							interaction_id, token), json_str);
				}
			}

			if (!PawnDispatcher::Get()->Dispatch(
				[data, user_json, command_name, auto_deferred]()
			{
				UserId_t const userid = UserManager::Get()->AddUser(user_json);
				CommandInteractionId_t const interactionid =
					CommandInteractionManager::Get()->AddCommandInteraction(
						userid, data, auto_deferred);
				CommandInteraction_t const &interaction =
					CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
				if (!interaction || !interaction->IsValid() || userid == INVALID_USER_ID)
				{
					if (interaction)
						CommandInteractionManager::Get()->DeleteCommandInteraction(interactionid);
					return;
				}

				// Generic forward first, for EVERY interaction:
				// commands created via the typed JSON natives
				// have no cached callback, and this is how the
				// script still receives the interaction id.
				// forward DCC_OnInteractionCreate(DCC_Interaction:interaction, DCC_User:user, type, const command_name[]);
				{
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error,
						"DCC_OnInteractionCreate",
						interaction->GetPawnId(), userid, 2,
						command_name.c_str());
				}

				CommandId_t const command_id = CommandManager::Get()
					->FindCommandIdByName(command_name, interaction->GetGuildID());
				Command_t const &command =
					CommandManager::Get()->FindCommand(command_id);
				if (command && !command->GetCallback().empty())
				{
					// forward CallbackName(DCC_Interaction:interaction, DCC_User:user);
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error,
						command->GetCallback().c_str(),
						interaction->GetPawnId(), userid);
				}
				else
				{
					Logger::Get()->Log(samplog_LogLevel::WARNING,
						"no cached command/callback for interaction command '{}'",
						command_name);
				}
				// No delete: the interaction stays in the
				// registry for 15 minutes (token lifetime) so
				// followup/original natives also work from
				// timers and REST callbacks.
			}))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"interaction dispatch dropped (dispatcher full/stopped)");
			}
		}
		else if (type == 4 /*autocomplete*/)
		{
			json data_obj;
			std::string command_name;
			json user_json;
			if (!utils::TryGetJsonObject(data, "data", data_obj)
				|| !utils::TryGetJsonString(data_obj, "name", command_name)
				|| !ExtractInteractionUser(data, user_json))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"ignoring autocomplete interaction with "
					"missing data.name/user");
				return;
			}

			// No automatic ack (unlike type 2): the script must
			// answer inside the forward with
			// DCC_SendInteractionAutocomplete, within Discord's
			// 3-second window.
			if (!PawnDispatcher::Get()->Dispatch([data, user_json, command_name]()
			{
				UserId_t const userid = UserManager::Get()->AddUser(user_json);
				CommandInteractionId_t const interactionid =
					CommandInteractionManager::Get()->AddCommandInteraction(userid, data);
				CommandInteraction_t const &interaction =
					CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
				if (!interaction || !interaction->IsValid() || userid == INVALID_USER_ID)
				{
					if (interaction)
						CommandInteractionManager::Get()->DeleteCommandInteraction(interactionid);
					return;
				}

				{
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error,
						"DCC_OnInteractionCreate",
						interaction->GetPawnId(), userid, 4,
						command_name.c_str());
				}

				// forward DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user, const command_name[]);
				{
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error, "DCC_OnAutocomplete",
						interaction->GetPawnId(), userid, command_name.c_str());
				}
				// Retained for 15 minutes like every interaction
				// (see the command branch); the autocomplete
				// answer itself is still due within 3 seconds.
			}))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"autocomplete dispatch dropped (dispatcher full/stopped)");
			}
		}
		else if (type == 3 /*message component*/ || type == 5 /*modal submit*/)
		{
			json data_obj;
			std::string custom_id;
			json user_json;
			if (!utils::TryGetJsonObject(data, "data", data_obj)
				|| !utils::TryGetJsonString(data_obj, "custom_id", custom_id)
				|| !ExtractInteractionUser(data, user_json))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"ignoring component/modal interaction with "
					"missing data.custom_id/user");
				return;
			}
			std::int64_t component_type = 0;
			utils::TryGetJsonInt(data_obj, "component_type", component_type);

			if (!PawnDispatcher::Get()->Dispatch(
				[data, user_json, custom_id, type, component_type]()
			{
				UserId_t const userid = UserManager::Get()->AddUser(user_json);
				CommandInteractionId_t const interactionid =
					CommandInteractionManager::Get()->AddCommandInteraction(userid, data);
				CommandInteraction_t const &interaction =
					CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
				if (!interaction || !interaction->IsValid() || userid == INVALID_USER_ID)
				{
					if (interaction)
						CommandInteractionManager::Get()->DeleteCommandInteraction(interactionid);
					return;
				}

				// Buttons (2) and select menus (3-8) and modal submits
				// all surface through the same forward, as before.
				{
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error,
						"DCC_OnInteractionCreate",
						interaction->GetPawnId(), userid, type,
						custom_id.c_str());
				}

				// forward DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user, DCC_InteractionType:type, const custom_id[]);
				{
					CurrentInteractionSlot slot(interaction->GetPawnId());
					pawn_cb::Error error;
					pawn_cb::Callback::CallFirst(error, "DCC_OnInteraction",
						interaction->GetPawnId(), userid, type, custom_id.c_str());
				}
				(void)component_type;
				// Retained for 15 minutes (see the command
				// branch): a component interaction can be
				// answered/followed up from a timer or REST
				// callback, not only inside this forward.
			}))
			{
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"interaction dispatch dropped (dispatcher full/stopped)");
			}
		}
		// Other interaction types (1 ping, ...) are not surfaced
		// to Pawn: ping only arrives over HTTP interactions, which
		// this plugin does not serve.
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::APPLICATION_COMMAND_PERMISSIONS_UPDATE,
		[](json const &data)
	{
		// Payload: {id (command id), application_id, guild_id,
		// permissions: [{id, type, permission}, ...]}.
		Snowflake_t command_id;
		Snowflake_t guild_id;
		json permissions;
		if (!utils::TryGetJsonString(data, "id", command_id)
			|| !utils::IsValidSnowflake(command_id)
			|| !utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::IsValidSnowflake(guild_id)
			|| !utils::TryGetJsonArray(data, "permissions", permissions))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring APPLICATION_COMMAND_PERMISSIONS_UPDATE "
				"with missing/invalid id, guild_id or permissions");
			return;
		}
		std::string permissions_json;
		if (!utils::TryDumpJson(permissions, permissions_json)
			|| permissions_json.size() > 64 * 1024)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring APPLICATION_COMMAND_PERMISSIONS_UPDATE "
				"with unserialisable/oversize permissions");
			return;
		}

		if (!PawnDispatcher::Get()->Dispatch(
			[command_id, guild_id, permissions_json]()
		{
			// forward DCC_OnApplicationCommandPermissionsUpdate(const command_id[], const guild_id[], const permissions_json[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnApplicationCommandPermissionsUpdate",
				command_id.c_str(), guild_id.c_str(),
				permissions_json.c_str());
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"command permissions update dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	// Gateway lifecycle forwards. These live here (not in
	// WebSocket) because the forwards are a Pawn-surface concern
	// and CommandManager::Initialize is where the other
	// interaction-adjacent handlers register; the event map is
	// a multimap, so they run alongside the internal READY /
	// GUILD_MEMBERS_CHUNK cache handlers, exactly once per
	// dispatch. Fields are extracted/validated on the
	// WebSocket thread; the forward itself runs on the main
	// thread via PawnDispatcher, like every other forward.
	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::READY,
		[](json const &data)
	{
		// READY: {session_id, resume_gateway_url,
		// application: {id, flags}, user, guilds, ...}.
		// session_id is not a credential (resume also needs
		// the bot token), so it may reach Pawn; it is still
		// never logged here.
		std::string session_id;
		std::string resume_gateway_url;
		Snowflake_t application_id;
		utils::TryGetJsonString(data, "session_id", session_id);
		utils::TryGetJsonString(data, "resume_gateway_url",
			resume_gateway_url);
		json application;
		if (utils::TryGetJsonObject(data, "application", application))
		{
			utils::TryGetJsonString(application, "id",
				application_id);
			// Wave D1: cache application.flags for
			// DCC_GetBotApplicationFlags. Stored here on
			// the WebSocket thread (atomic in the
			// manager) so the getter works even if the
			// DCC_OnReady dispatch below is dropped.
			// A READY without flags leaves the previous
			// value in place.
			std::uint64_t application_flags = 0;
			if (utils::TryGetJsonUInt(application, "flags",
					application_flags))
				CommandManager::Get()->SetApplicationFlags(
					application_flags);
		}
		if (!utils::IsValidSnowflake(application_id))
			application_id.clear();

		if (!PawnDispatcher::Get()->Dispatch(
			[session_id, resume_gateway_url, application_id]()
		{
			// The READY payload is authoritative for the
			// application id; publishing it now lets the
			// application-command/interaction natives work
			// before the REST fetch chain above lands (that
			// chain sets the same value again).
			if (!application_id.empty())
				ThisBot::Get()->SetApplicationID(application_id);
			// forward DCC_OnReady(const session_id[], const resume_gateway_url[], const application_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnReady",
				session_id.c_str(), resume_gateway_url.c_str(),
				application_id.c_str());
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"DCC_OnReady dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	Network::Get()->WebSocket().RegisterEvent(WebSocket::Event::RESUMED,
		[](json const &data)
	{
		(void)data; // RESUMED carries an empty object
		if (!PawnDispatcher::Get()->Dispatch([]()
		{
			// forward DCC_OnResumed();
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnResumed");
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"DCC_OnResumed dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::RATE_LIMITED, [](json const &data)
	{
		// RATE_LIMITED (exact Discord dispatch name): the
		// gateway throttled one of our send opcodes.
		// Payload: {opcode, retry_after (seconds, float),
		// meta: {guild_id} -- meta only for opcode 8}.
		std::int64_t opcode = 0;
		if (!utils::TryGetJsonInt(data, "opcode", opcode))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring RATE_LIMITED with missing/invalid opcode");
			return;
		}
		double retry_after = 0.0;
		utils::TryGetJsonDouble(data, "retry_after", retry_after);
		if (retry_after < 0.0)
			retry_after = 0.0;
		Snowflake_t guild_id;
		json meta;
		if (utils::TryGetJsonObject(data, "meta", meta))
			utils::TryGetJsonString(meta, "guild_id", guild_id);
		if (!utils::IsValidSnowflake(guild_id))
			guild_id.clear();

		if (!PawnDispatcher::Get()->Dispatch(
			[opcode, retry_after, guild_id]()
		{
			// forward DCC_OnRateLimited(opcode, Float:retry_after, const guild_id[]);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error, "DCC_OnRateLimited",
				static_cast<int>(opcode),
				static_cast<float>(retry_after), guild_id.c_str());
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"DCC_OnRateLimited dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::GUILD_MEMBERS_CHUNK, [](json const &data)
	{
		// GUILD_MEMBERS_CHUNK: {guild_id, members[], chunk_index,
		// chunk_count, not_found[]?, presences[]?, nonce?}.
		// The member cache fill is GuildManager's handler; this
		// one only surfaces the chunk bookkeeping so a script
		// can correlate a DCC_RequestGuildMembers nonce and
		// know when the last chunk landed. Counts come from
		// the payload, not the cache, so handler order does
		// not matter.
		Snowflake_t guild_id;
		if (!utils::TryGetJsonString(data, "guild_id", guild_id)
			|| !utils::IsValidSnowflake(guild_id))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"ignoring GUILD_MEMBERS_CHUNK with "
				"missing/invalid guild_id");
			return;
		}
		std::int64_t chunk_index = 0;
		std::int64_t chunk_count = 0;
		utils::TryGetJsonInt(data, "chunk_index", chunk_index);
		utils::TryGetJsonInt(data, "chunk_count", chunk_count);
		std::string nonce;
		utils::TryGetJsonString(data, "nonce", nonce);
		json members;
		int member_count = 0;
		if (utils::TryGetJsonArray(data, "members", members))
			member_count = static_cast<int>(members.size());

		if (!PawnDispatcher::Get()->Dispatch(
			[guild_id, chunk_index, chunk_count, nonce, member_count]()
		{
			// forward DCC_OnGuildMembersChunk(const guild_id[], chunk_index, chunk_count, const nonce[], member_count);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnGuildMembersChunk", guild_id.c_str(),
				static_cast<int>(chunk_index),
				static_cast<int>(chunk_count), nonce.c_str(),
				member_count);
		}))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"DCC_OnGuildMembersChunk dispatch dropped "
				"(dispatcher full/stopped)");
		}
	});
}

namespace
{
	// Discord nests options at most sub-command-group > sub-command >
	// leaf; cap recursion well above that so a hostile/buggy payload
	// cannot exhaust the stack.
	const int kMaxOptionDepth = 8;

	void ParseOptionDataDepth(Command_t &command, json &option_json,
		CommandOption_t &parent_option, int depth)
	{
		if (!command || depth > kMaxOptionDepth || !option_json.is_object())
			return;

		std::int64_t type_value = 0;
		std::string name;
		std::string description;
		if (!utils::TryGetJsonInt(option_json, "type", type_value)
			|| type_value < static_cast<std::int64_t>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND)
			|| type_value > static_cast<std::int64_t>(COMMAND_OPTION_TYPE::OPTION_ATTACHMENT)
			|| !utils::TryGetJsonString(option_json, "name", name)
			|| !utils::TryGetJsonString(option_json, "description", description))
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"skipping command option with invalid type/name/description");
			return;
		}

		CommandOption tmpoption;
		tmpoption.SetType(static_cast<COMMAND_OPTION_TYPE>(type_value));
		tmpoption.SetName(name);
		tmpoption.SetDescription(description);

		bool required = true;
		if (utils::TryGetJsonBool(option_json, "required", required))
			tmpoption.SetRequired(required);

		CommandOption_t option = std::unique_ptr<CommandOption>(new CommandOption(std::move(tmpoption)));

		json child_options;
		if (utils::TryGetJsonArray(option_json, "options", child_options))
		{
			for (auto &child : child_options)
				ParseOptionDataDepth(command, child, option, depth + 1);
		}

		if (parent_option)
			parent_option->AddOption(option->GetName(), option);
		else
			command->AddOption(option->GetName(), option);
	}
}

void CommandManager::ParseOptionData(Command_t& command, nlohmann::json& option_json, CommandOption_t & parent_option)
{
	ParseOptionDataDepth(command, option_json, parent_option, 0);
}

void CommandManager::ParseCommandCreationData(nlohmann::json& command_json, GuildId_t guild)
{
	Snowflake_t id;
	std::string name;
	std::string description;
	if (!command_json.is_object()
		|| !utils::TryGetJsonString(command_json, "id", id)
		|| !utils::TryGetJsonString(command_json, "name", name)
		|| !utils::TryGetJsonString(command_json, "description", description))
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING,
			"skipping command with invalid id/name/description");
		return;
	}

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "creating command from discord {} for guild {}", name, guild);

	Command_t & command = AddCommandInternal(id, name, description, guild);
	if (!command)
		return;

	json options;
	if (utils::TryGetJsonArray(command_json, "options", options))
	{
		for (auto &option : options)
			ParseOptionData(command, option, InvalidCommandOption);
	}
}

namespace
{
	// Next monotonic pawn id, wrapping to a free-id scan instead of
	// overflowing signed cell (audit-threading #12).
	template <typename Id_t, typename Map_t>
	Id_t NextMonotonicId(Id_t &counter, Map_t const &map)
	{
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			while (counter > 0
				&& counter < std::numeric_limits<Id_t>::max())
			{
				Id_t const candidate = counter++;
				if (map.find(candidate) == map.end())
					return candidate;
			}
			counter = 1; // wrapped: reuse only ids that are free
		}
		return 0;
	}
}

Command_t & CommandManager::AddCommandInternal(Snowflake_t const& snowflake, std::string const& name, std::string const& description, GuildId_t guild)
{
	static Command_t invalid_command;
	CommandId_t const id = NextMonotonicId(m_NextCommandId, m_Commands);
	if (id == INVALID_COMMAND_ID)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command: no free pawn id");
		return invalid_command;
	}

	auto inserted = m_Commands.emplace(id,
		Command_t(new Command(snowflake, name, description, guild)));
	if (!inserted.second || !inserted.first->second)
	{
		m_Commands.erase(id);
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command: duplicate key '{}'", id);
		return invalid_command;
	}
	inserted.first->second->SetPawnId(id);

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully created command with id '{}'", id);
	return inserted.first->second;
}

CommandId_t CommandManager::AddCommand(std::string const& name, std::string const & description)
{
	CommandId_t const id = NextMonotonicId(m_NextCommandId, m_Commands);
	if (id == INVALID_COMMAND_ID)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command: no free pawn id");
		return INVALID_COMMAND_ID;
	}

	auto inserted = m_Commands.emplace(id,
		Command_t(new Command("", name, description, INVALID_GUILD_ID)));
	if (!inserted.second || !inserted.first->second)
	{
		m_Commands.erase(id);
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create command: duplicate key '{}'", id);
		return INVALID_COMMAND_ID;
	}
	inserted.first->second->SetPawnId(id);

	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully created command with id '{}'", id);
	return id;
}

bool CommandManager::DeleteCommand(CommandId_t id)
{
	if (m_Commands.find(id) == m_Commands.end())
	{
		Logger::Get()->Log(samplog_LogLevel::WARNING, "attempted to delete command with id '{}' but it does not exist", id);
		return false;
	}

	m_Commands.erase(id);
	Logger::Get()->Log(samplog_LogLevel::DEBUG, "successfully deleted command with id '{}'", id);
	return true;
}

Command_t const & CommandManager::FindCommand(CommandId_t id)
{
	static Command_t invalid_command;
	auto it = m_Commands.find(id);
	if (it == m_Commands.end() || !it->second)
		return invalid_command;
	return it->second;
}

CommandId_t const & CommandManager::FindCommandIdByName(std::string const& name, GuildId_t guild)
{
	for (const auto& command : m_Commands)
	{
		if (command.second
			&& name == command.second->GetName()
			&& guild == command.second->GetGuild())
		{
			return command.first;
		}
	}
	return INVALID_COMMAND_ID;
}
