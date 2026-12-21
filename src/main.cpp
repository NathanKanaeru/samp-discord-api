#include "sdk.hpp"
#include "natives.hpp"
#include "natives_message.hpp"
#include "natives_guild.hpp"
#include "natives_channel.hpp"
#include "natives_member.hpp"
#include "natives_emoji.hpp"
#include "natives_webhook.hpp"
#include "natives_interaction.hpp"
#include "natives_automod.hpp"
#include "natives_application.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "Network.hpp"
#include "Guild.hpp"
#include "User.hpp"
#include "Channel.hpp"
#include "Message.hpp"
#include "Command.hpp"
#include "CommandInteraction.hpp"
#include "Component.hpp"
#include "Modal.hpp"
#include "Role.hpp"
#include "Emoji.hpp"
#include "Embed.hpp"
#include "Bot.hpp"
#include "SampConfigReader.hpp"
#include "Logger.hpp"
#include "version.hpp"

#include <samplog/samplog.hpp>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <fstream>
#include <json.hpp>

extern void	*pAMXFunctions;
logprintf_t logprintf;

// Discord gateway intents (docs/API-COVERAGE.md, tabel gateway intent).
// The old default 131071 covered bits 0-16 only; auto-moderation and
// message-poll intents (bits 20, 21, 24, 25) were missing.
namespace discord_intents
{
	constexpr int GUILDS = 1 << 0;
	constexpr int GUILD_MEMBERS = 1 << 1; // privileged
	constexpr int GUILD_MODERATION = 1 << 2;
	constexpr int GUILD_EXPRESSIONS = 1 << 3;
	constexpr int GUILD_INTEGRATIONS = 1 << 4;
	constexpr int GUILD_WEBHOOKS = 1 << 5;
	constexpr int GUILD_INVITES = 1 << 6;
	constexpr int GUILD_VOICE_STATES = 1 << 7;
	constexpr int GUILD_PRESENCES = 1 << 8; // privileged
	constexpr int GUILD_MESSAGES = 1 << 9;
	constexpr int GUILD_MESSAGE_REACTIONS = 1 << 10;
	constexpr int GUILD_MESSAGE_TYPING = 1 << 11;
	constexpr int DIRECT_MESSAGES = 1 << 12;
	constexpr int DIRECT_MESSAGE_REACTIONS = 1 << 13;
	constexpr int DIRECT_MESSAGE_TYPING = 1 << 14;
	constexpr int MESSAGE_CONTENT = 1 << 15; // privileged
	constexpr int GUILD_SCHEDULED_EVENTS = 1 << 16;
	constexpr int AUTO_MODERATION_CONFIGURATION = 1 << 20;
	constexpr int AUTO_MODERATION_EXECUTION = 1 << 21;
	constexpr int GUILD_MESSAGE_POLLS = 1 << 24;
	constexpr int DIRECT_MESSAGE_POLLS = 1 << 25;

	constexpr int ALL =
		GUILDS | GUILD_MEMBERS | GUILD_MODERATION | GUILD_EXPRESSIONS
		| GUILD_INTEGRATIONS | GUILD_WEBHOOKS | GUILD_INVITES
		| GUILD_VOICE_STATES | GUILD_PRESENCES | GUILD_MESSAGES
		| GUILD_MESSAGE_REACTIONS | GUILD_MESSAGE_TYPING
		| DIRECT_MESSAGES | DIRECT_MESSAGE_REACTIONS
		| DIRECT_MESSAGE_TYPING | MESSAGE_CONTENT
		| GUILD_SCHEDULED_EVENTS | AUTO_MODERATION_CONFIGURATION
		| AUTO_MODERATION_EXECUTION | GUILD_MESSAGE_POLLS
		| DIRECT_MESSAGE_POLLS;
	static_assert(ALL == 53608447, "ALL_INTENTS must match the ledger value");
}
#define ALL_INTENTS discord_intents::ALL

namespace
{
	// Serializes Initialize/Destroy/retry-rebuild and AmxLoad/AmxUnload
	// so a rebuild can never run while a script is (un)loading.
	std::mutex g_InitMutex;
	std::atomic<bool> g_Initialized{ false }; // current generation is up
	std::atomic<bool> g_InitEverSucceeded{ false };
	std::atomic<bool> g_Stopping{ false };
	std::atomic<bool> g_Loaded{ false };
	std::thread g_RetryThread;
	std::atomic<bool> g_RetryStop{ false };

	// server.cfg boolean: "1"/"true"/"yes"/"on" (any case, padded
	// with spaces) is true, everything else -- including a missing
	// key -- is false.
	bool ParseConfigBool(std::string const &value)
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

	// Raw gateway events (opt-in, server.cfg
	// "discord_raw_gateway_events 1", default off).
	//
	// Runs on the WebSocket network thread for every dispatch:
	// dump "d" to JSON, cap it, and queue
	//   forward DCC_OnRawGatewayEvent(const event[], const payload[]);
	// on the main thread via PawnDispatcher. Typed handlers have
	// already run by the time this fires (see WebSocket), so the
	// raw forward is queued after the typed forward for the same
	// dispatch. Payloads over the cap are truncated mid-JSON --
	// Pawn receives a prefix, not valid JSON -- and the truncation
	// is logged (sampled: big GUILD_CREATEs would otherwise spam).
	// When the config is off no hook is installed at all and the
	// gateway path pays nothing.
	void OnRawGatewayEvent(std::string const &event, nlohmann::json const &data)
	{
		static const std::size_t kMaxRawPayloadBytes = 64 * 1024;
		std::string payload;
		try
		{
			// error_handler replace: invalid UTF-8 from the wire
			// must not throw the event away.
			payload = data.dump(-1, ' ', false,
				nlohmann::json::error_handler_t::replace);
		}
		catch (std::exception const &e)
		{
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"raw gateway event '{}': cannot dump payload: {}",
				event, e.what());
			return;
		}
		if (payload.size() > kMaxRawPayloadBytes)
		{
			static std::atomic<unsigned long long> truncated{ 0 };
			unsigned long long const count =
				truncated.fetch_add(1, std::memory_order_relaxed) + 1;
			if (count <= 4 || (count % 256) == 0)
				Logger::Get()->Log(samplog_LogLevel::WARNING,
					"raw gateway event '{}': payload {} bytes truncated "
					"to {} for DCC_OnRawGatewayEvent (total {})",
					event, payload.size(), kMaxRawPayloadBytes, count);
			payload.resize(kMaxRawPayloadBytes);
		}

		// Peek, not Get: during teardown the dispatcher is stopped
		// and destroyed before Network, and a late dispatch must
		// drop its forward instead of resurrecting the dispatcher.
		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr)
			return;
		dispatcher->Dispatch(
			[event, payload = std::move(payload)]() mutable
		{
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnRawGatewayEvent",
				event.c_str(), payload.c_str());
		});
	}

	// Caller must hold g_InitMutex. Idempotent: a second call while
	// this generation is up is a no-op, so manager Initialize()
	// (which asserts / re-registers gateway handlers) and
	// Network::Initialize() (which spawns threads) never run twice
	// on the same instances.
	void InitializeEverythingLocked(std::string const &bot_token, int intents,
		bool raw_gateway_events)
	{
		if (g_Initialized.load(std::memory_order_acquire))
			return;
		// Managers register gateway handlers on Network's WebSocket,
		// so the Network object must exist first; connecting
		// (Network::Initialize) happens last.
		(void)Network::Get();
		if (raw_gateway_events)
		{
			// Installed before connecting; the setter posts to the
			// WebSocket strand ahead of the connect, so even READY
			// is forwarded.
			Network::Get()->WebSocket().SetRawGatewayEventCallback(
				&OnRawGatewayEvent);
			logprintf(" >> discord-connector: raw gateway events enabled "
				"(DCC_OnRawGatewayEvent)");
		}
		EmojiManager::Get()->Initialize(); // before Guild: emoji cache current inside guild forwards
		InitializeAutomodHandlers();
		// RoleManager must exist before GUILD_CREATE is processed,
		// otherwise Guild::Update drops the whole roles[] array.
		(void)RoleManager::Get();
		GuildManager::Get()->Initialize();
		UserManager::Get()->Initialize();
		ChannelManager::Get()->Initialize();
		MessageManager::Get()->Initialize();
		CommandManager::Get()->Initialize();
		ComponentManager::Get()->Initialize();
		ModalManager::Get()->Initialize();
		Network::Get()->Initialize(bot_token, intents);
		g_Initialized.store(true, std::memory_order_release);
	}

	// Caller must hold g_InitMutex.
	// Order matters:
	//  1. PawnDispatcher first: Stop() refuses new work, waits for
	//     a callback batch in flight on the main thread to finish
	//     its current item, and drops the queue (lambdas capturing
	//     manager `this` pointers and AMX callbacks of this
	//     generation must not run during/after teardown). Network
	//     handlers that Dispatch() from here on are dropped safely.
	//  2. Network: destroying it disconnects and joins the
	//     WebSocket/HTTP threads, so no handler can touch a manager
	//     (or resurrect one via Get()) after this point. Managers
	//     stay alive during the join for in-flight handlers.
	//  3. Every manager singleton, including the ones the old code
	//     leaked across rebuilds (Command/CommandInteraction/Role/
	//     Emoji/Embed/ThisBot/DebugInfo/SampConfigReader), so no
	//     stale cache or duplicate handler registration survives.
	// Logger is deliberately not destroyed here: the retry path
	// still logs, and Unload() destroys it last.
	void DestroyEverythingLocked()
	{
		// 0. Raw gateway hook first: no new DCC_OnRawGatewayEvent
		//    work may be queued while teardown runs. The clear is
		//    posted to the WebSocket strand, so a dispatch already
		//    in flight may still call OnRawGatewayEvent once; it
		//    drops its forward when the dispatcher is gone/stopped,
		//    and ShutdownOnStrand clears the hook again before the
		//    network thread joins.
		if (Network *network = Network::Peek())
			network->WebSocket().SetRawGatewayEventCallback(nullptr);

		if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
			dispatcher->Stop();
		PawnDispatcher::Singleton::Destroy();

		Network::Singleton::Destroy();

		CommandInteractionManager::Singleton::Destroy();
		CommandManager::Singleton::Destroy();
		ComponentManager::Singleton::Destroy();
		ModalManager::Singleton::Destroy();
		EmbedManager::Singleton::Destroy();
		EmojiManager::Singleton::Destroy();
		RoleManager::Singleton::Destroy();
		MessageManager::Singleton::Destroy();
		ChannelManager::Singleton::Destroy();
		UserManager::Singleton::Destroy();
		GuildManager::Singleton::Destroy();
		ThisBot::Singleton::Destroy();
		DebugInfoManager::Singleton::Destroy();
		SampConfigReader::Singleton::Destroy();

		g_Initialized.store(false, std::memory_order_release);
	}
}

void InitializeEverything(std::string const &bot_token, int intents,
	bool raw_gateway_events)
{
	std::lock_guard<std::mutex> lock(g_InitMutex);
	InitializeEverythingLocked(bot_token, intents, raw_gateway_events);
}

void DestroyEverything()
{
	std::lock_guard<std::mutex> lock(g_InitMutex);
	DestroyEverythingLocked();
}

bool WaitForInitialization()
{
	unsigned int const
		SLEEP_TIME_MS = 20,
		LOG_INTERVAL_MS = 5 * 1000,
		TIMEOUT_TIME_MS = 60 * 1000;
	unsigned int waited_time = 0;
	unsigned int last_log_time = 0;
	while (true)
	{
		if (g_Stopping.load(std::memory_order_acquire))
			return false;
		if (GuildManager::Get()->IsInitialized()
			&& UserManager::Get()->IsInitialized()
			&& ChannelManager::Get()->IsInitialized()
			&& CommandManager::Get()->IsInitialized())
		{
			return true;
		}

		std::this_thread::sleep_for(std::chrono::milliseconds(SLEEP_TIME_MS));
		waited_time += SLEEP_TIME_MS;
		if (waited_time - last_log_time >= LOG_INTERVAL_MS)
		{
			last_log_time = waited_time;
			logprintf(" >> discord-connector: waiting for discord data... (%ds/%ds)",
				waited_time / 1000, TIMEOUT_TIME_MS / 1000);
			Logger::Get()->Log(samplog_LogLevel::DEBUG,
				"initialization progress: guilds={} users={} channels={} commands={}",
				GuildManager::Get()->IsInitialized() ? "ready" : "pending",
				UserManager::Get()->IsInitialized() ? "ready" : "pending",
				ChannelManager::Get()->IsInitialized() ? "ready" : "pending",
				CommandManager::Get()->IsInitialized() ? "ready" : "pending");
		}
		if (waited_time > TIMEOUT_TIME_MS)
			break;
	}
	return false;
}

std::string GetEnvironmentVar(const char *key)
{
	const char *value = getenv(key);
	return value != nullptr ? std::string(value) : std::string();
}

PLUGIN_EXPORT unsigned int PLUGIN_CALL Supports()
{
	return SUPPORTS_VERSION | SUPPORTS_AMX_NATIVES | SUPPORTS_PROCESS_TICK;
}

namespace
{
	// Background retry after an initial-init timeout.
	//
	// The old version detached a thread that every minute destroyed
	// and recreated every singleton while the server was live:
	// natives and queued callbacks holding manager pointers became
	// use-after-free, and Get() during a destructor resurrected a
	// second Network. A full rebuild is now only allowed while it
	// is provably safe:
	//  - initialization has never succeeded, and
	//  - no AMX script is loaded (so no native/callback can be
	//    holding manager state), checked under g_InitMutex, which
	//    AmxLoad/AmxUnload also take, so a script cannot slip in
	//    mid-rebuild.
	// Once a script is loaded the thread exits for good: recovery
	// from a dropped gateway is the WebSocket's own reconnect with
	// backoff, which does not touch the managers. The thread is
	// joinable and is stopped+joined in Unload(), so it can never
	// touch the plugin after unload.
	void RetryInitThread(std::string bot_token, int intents,
		bool raw_gateway_events)
	{
		while (!g_RetryStop.load(std::memory_order_acquire)
			&& !g_Stopping.load(std::memory_order_acquire)
			&& !g_InitEverSucceeded.load(std::memory_order_acquire))
		{
			// Interruptible 1-minute wait.
			for (int i = 0; i < 600
				&& !g_RetryStop.load(std::memory_order_acquire)
				&& !g_Stopping.load(std::memory_order_acquire); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			if (g_RetryStop.load(std::memory_order_acquire)
				|| g_Stopping.load(std::memory_order_acquire)
				|| g_InitEverSucceeded.load(std::memory_order_acquire))
				break;

			{
				std::lock_guard<std::mutex> lock(g_InitMutex);
				if (g_Stopping.load(std::memory_order_acquire)
					|| g_InitEverSucceeded.load(std::memory_order_acquire))
					break;
				if (pawn_cb::AmxCount() != 0)
				{
					logprintf(" >> discord-connector: initial data still "
						"pending, but scripts are loaded; not rebuilding "
						"plugin state under a live server. Gateway "
						"reconnect continues in the background.");
					break;
				}
				logprintf(" >> discord-connector: retrying initialization...");
				DestroyEverythingLocked();
				InitializeEverythingLocked(bot_token, intents,
					raw_gateway_events);
			}
			if (WaitForInitialization())
			{
				g_InitEverSucceeded.store(true, std::memory_order_release);
				logprintf(" >> discord-connector: initialization succeeded "
					"on retry; plugin is ready.");
				break;
			}
		}
	}
}

PLUGIN_EXPORT bool PLUGIN_CALL Load(void **ppData)
{
	pAMXFunctions = ppData[PLUGIN_DATA_AMX_EXPORTS];
	logprintf = (logprintf_t)ppData[PLUGIN_DATA_LOGPRINTF];

	if (g_Loaded.exchange(true, std::memory_order_acq_rel))
		return true; // idempotent: second Load() is a no-op
	g_Stopping.store(false, std::memory_order_release);

	Logger::Get()->Initialize("dc-connector.log");

	bool ret_val = true;
	int intents = ALL_INTENTS;
	auto bot_intentsStr = GetEnvironmentVar("DCC_BOT_INTENTS");
	if (bot_intentsStr.empty())
		SampConfigReader::Get()->GetVar("discord_bot_intents", bot_intentsStr);
	if (!bot_intentsStr.empty())
	{
		try
		{
			int const parsed = std::stoi(bot_intentsStr);
			intents = parsed >= 0 ? parsed : ALL_INTENTS;
		}
		catch (...)
		{
			intents = ALL_INTENTS;
		}
	}

	// Opt-in raw gateway forwarding; default off (see
	// OnRawGatewayEvent). server.cfg: discord_raw_gateway_events 1
	bool raw_gateway_events = false;
	{
		std::string raw_str;
		if (SampConfigReader::Get()->GetVar(
				"discord_raw_gateway_events", raw_str))
			raw_gateway_events = ParseConfigBool(raw_str);
	}

	auto bot_token = GetEnvironmentVar("DCC_BOT_TOKEN");
	if (bot_token.empty())
	{
		bot_token = GetEnvironmentVar("SAMP_DISCORD_BOT_TOKEN");
		if (!bot_token.empty())
		{
			logprintf(" >> discord-connector: Usage of environmental variable SAMP_DISCORD_BOT_TOKEN is deprecated for DCC_BOT_TOKEN");
			logprintf(" >> discord-connector: This environmental variable will be removed in a later release.");
		}
	}
	if (bot_token.empty())
		SampConfigReader::Get()->GetVar("discord_bot_token", bot_token);

	if (bot_token.empty())
	{
		std::ifstream cfg_json("config.json");
		if (cfg_json.is_open())
		{
			try {
				nlohmann::json j;
				cfg_json >> j;
				if (j.count("discord_bot_token") && j["discord_bot_token"].is_string())
					bot_token = j["discord_bot_token"].get<std::string>();
			} catch (...) {}
		}
	}

	if (bot_token.empty())
	{
		std::ifstream dc_cfg("dc-token.cfg");
		if (dc_cfg.is_open())
		{
			std::string line;
			while (std::getline(dc_cfg, line))
			{
				size_t pos = line.find("discord_bot_token");
				if (pos != std::string::npos)
				{
					size_t val_pos = line.find_first_not_of(" \t\r\n", pos + 17);
					if (val_pos != std::string::npos)
						bot_token = line.substr(val_pos);
				}
				else if (!line.empty() && line.find_first_not_of(" \t\r\n") != std::string::npos && bot_token.empty())
				{
					size_t val_pos = line.find_first_not_of(" \t\r\n");
					bot_token = line.substr(val_pos);
				}
			}
			if (!bot_token.empty())
			{
				size_t endpos = bot_token.find_last_not_of(" \t\r\n");
				if (endpos != std::string::npos)
					bot_token.erase(endpos + 1);
			}
		}
	}

	if (!bot_token.empty())
	{
		InitializeEverything(bot_token, intents, raw_gateway_events);

		if (WaitForInitialization())
		{
			g_InitEverSucceeded.store(true, std::memory_order_release);
			logprintf(" ========================================");
			logprintf("  Discord Connector Extended");
			logprintf("  Version: " PLUGIN_VERSION);
			logprintf("  Author: NathanKanaeru");
			logprintf("  Status: Successfully loaded and ready!");
			logprintf(" ========================================");
		}
		else
		{
			logprintf(" >> discord-connector: timeout while initializing data.");

			g_RetryStop.store(false, std::memory_order_release);
			g_RetryThread = std::thread(RetryInitThread, bot_token, intents,
				raw_gateway_events);

			logprintf("                         plugin will proceed to retry connecting in the background.");
		}
	}
	else
	{
		logprintf(" >> discord-connector: bot token not specified in environment variable or server config.");
		g_Loaded.store(false, std::memory_order_release);
		ret_val = false;
	}
	return ret_val;
}

PLUGIN_EXPORT void PLUGIN_CALL Unload()
{
	if (g_Stopping.exchange(true, std::memory_order_acq_rel))
		return; // idempotent
	logprintf("discord-connector: Unloading plugin...");

	// 1. Stop and join the retry thread first, so it cannot rebuild
	//    state while (or after) everything is being destroyed. Its
	//    wait and WaitForInitialization() both abort on g_Stopping.
	g_RetryStop.store(true, std::memory_order_release);
	if (g_RetryThread.joinable()
		&& g_RetryThread.get_id() != std::this_thread::get_id())
		g_RetryThread.join();

	// 2. Network threads, dispatcher queue, then all managers
	//    (see DestroyEverythingLocked for the order rationale).
	DestroyEverything();

	// 3. Logger last: destructors above log through it.
	Logger::Singleton::Destroy();

	samplog::Api::Destroy();

	g_Loaded.store(false, std::memory_order_release);
	logprintf("discord-connector: Plugin unloaded.");
}

PLUGIN_EXPORT void PLUGIN_CALL ProcessTick()
{
	if (g_Stopping.load(std::memory_order_acquire))
		return;
	// Peek, not Get: a tick after unload/rebuild must not resurrect
	// an empty dispatcher just to drain nothing.
	if (PawnDispatcher *dispatcher = PawnDispatcher::Peek())
		dispatcher->Process();
}


extern "C" const AMX_NATIVE_INFO native_list[] =
{
	//AMX_DEFINE_NATIVE(native_name)
	AMX_DEFINE_NATIVE(DCC_FindChannelByName)
	AMX_DEFINE_NATIVE(DCC_FindChannelById)
	AMX_DEFINE_NATIVE(DCC_GetChannelId)
	AMX_DEFINE_NATIVE(DCC_GetChannelType)
	AMX_DEFINE_NATIVE(DCC_GetChannelGuild)
	AMX_DEFINE_NATIVE(DCC_GetChannelName)
	AMX_DEFINE_NATIVE(DCC_GetChannelTopic)
	AMX_DEFINE_NATIVE(DCC_GetChannelPosition)
	AMX_DEFINE_NATIVE(DCC_IsChannelNsfw)
	AMX_DEFINE_NATIVE(DCC_GetChannelParentCategory)
	AMX_DEFINE_NATIVE(DCC_SendChannelMessage)
	AMX_DEFINE_NATIVE(DCC_SetChannelName)
	AMX_DEFINE_NATIVE(DCC_SetChannelTopic)
	AMX_DEFINE_NATIVE(DCC_SetChannelPosition)
	AMX_DEFINE_NATIVE(DCC_SetChannelNsfw)
	AMX_DEFINE_NATIVE(DCC_SetChannelParentCategory)
	AMX_DEFINE_NATIVE(DCC_DeleteChannel)

	AMX_DEFINE_NATIVE(DCC_GetMessageId)
	AMX_DEFINE_NATIVE(DCC_GetMessageChannel)
	AMX_DEFINE_NATIVE(DCC_GetMessageAuthor)
	AMX_DEFINE_NATIVE(DCC_GetMessageContent)
	AMX_DEFINE_NATIVE(DCC_IsMessageTts)
	AMX_DEFINE_NATIVE(DCC_IsMessageMentioningEveryone)
	AMX_DEFINE_NATIVE(DCC_GetMessageUserMentionCount)
	AMX_DEFINE_NATIVE(DCC_GetMessageUserMention)
	AMX_DEFINE_NATIVE(DCC_GetMessageRoleMentionCount)
	AMX_DEFINE_NATIVE(DCC_GetMessageRoleMention)
	AMX_DEFINE_NATIVE(DCC_DeleteMessage)
	AMX_DEFINE_NATIVE(DCC_GetCreatedMessage)

	AMX_DEFINE_NATIVE(DCC_FindUserByName)
	AMX_DEFINE_NATIVE(DCC_FindUserById)
	AMX_DEFINE_NATIVE(DCC_GetUserId)
	AMX_DEFINE_NATIVE(DCC_GetUserName)
	AMX_DEFINE_NATIVE(DCC_GetUserDiscriminator)
	AMX_DEFINE_NATIVE(DCC_IsUserBot)
	AMX_DEFINE_NATIVE(DCC_IsUserVerified)

	AMX_DEFINE_NATIVE(DCC_FindRoleByName)
	AMX_DEFINE_NATIVE(DCC_FindRoleById)
	AMX_DEFINE_NATIVE(DCC_GetRoleId)
	AMX_DEFINE_NATIVE(DCC_GetRoleName)
	AMX_DEFINE_NATIVE(DCC_GetRoleColor)
	AMX_DEFINE_NATIVE(DCC_GetRolePermissions)
	AMX_DEFINE_NATIVE(DCC_IsRoleHoist)
	AMX_DEFINE_NATIVE(DCC_GetRolePosition)
	AMX_DEFINE_NATIVE(DCC_IsRoleMentionable)

	AMX_DEFINE_NATIVE(DCC_FindGuildByName)
	AMX_DEFINE_NATIVE(DCC_FindGuildById)
	AMX_DEFINE_NATIVE(DCC_GetGuildId)
	AMX_DEFINE_NATIVE(DCC_GetGuildName)
	AMX_DEFINE_NATIVE(DCC_GetGuildOwnerId)
	AMX_DEFINE_NATIVE(DCC_GetGuildRole)
	AMX_DEFINE_NATIVE(DCC_GetGuildRoleCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildMember)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberVoiceChannel)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberNickname)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberRole)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberRoleCount)
	AMX_DEFINE_NATIVE(DCC_HasGuildMemberRole)
	AMX_DEFINE_NATIVE(DCC_GetGuildMemberStatus)
	AMX_DEFINE_NATIVE(DCC_GetGuildChannel)
	AMX_DEFINE_NATIVE(DCC_GetGuildChannelCount)
	AMX_DEFINE_NATIVE(DCC_GetAllGuilds)
	AMX_DEFINE_NATIVE(DCC_SetGuildName)
	AMX_DEFINE_NATIVE(DCC_CreateGuildChannel)
	AMX_DEFINE_NATIVE(DCC_GetCreatedGuildChannel)
	AMX_DEFINE_NATIVE(DCC_SetGuildMemberNickname)
	AMX_DEFINE_NATIVE(DCC_SetGuildMemberVoiceChannel)
	AMX_DEFINE_NATIVE(DCC_AddGuildMemberRole)
	AMX_DEFINE_NATIVE(DCC_RemoveGuildMemberRole)
	AMX_DEFINE_NATIVE(DCC_RemoveGuildMember)
	AMX_DEFINE_NATIVE(DCC_CreateGuildMemberBan)
	AMX_DEFINE_NATIVE(DCC_RemoveGuildMemberBan)
	AMX_DEFINE_NATIVE(DCC_SetGuildRolePosition)
	AMX_DEFINE_NATIVE(DCC_SetGuildRoleName)
	AMX_DEFINE_NATIVE(DCC_SetGuildRolePermissions)
	AMX_DEFINE_NATIVE(DCC_SetGuildRoleColor)
	AMX_DEFINE_NATIVE(DCC_SetGuildRoleHoist)
	AMX_DEFINE_NATIVE(DCC_SetGuildRoleMentionable)
	AMX_DEFINE_NATIVE(DCC_CreateGuildRole)
	AMX_DEFINE_NATIVE(DCC_GetCreatedGuildRole)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildRole)

	AMX_DEFINE_NATIVE(DCC_GetBotPresenceStatus)
	AMX_DEFINE_NATIVE(DCC_TriggerBotTypingIndicator)
	AMX_DEFINE_NATIVE(DCC_SetBotNickname)
	AMX_DEFINE_NATIVE(DCC_CreatePrivateChannel)
	AMX_DEFINE_NATIVE(DCC_GetCreatedPrivateChannel)
	AMX_DEFINE_NATIVE(DCC_SetBotPresenceStatus)
	AMX_DEFINE_NATIVE(DCC_SetBotActivity)

	AMX_DEFINE_NATIVE(DCC_EscapeMarkdown)

	AMX_DEFINE_NATIVE(DCC_CreateEmbed)
	AMX_DEFINE_NATIVE(DCC_DeleteEmbed)
	AMX_DEFINE_NATIVE(DCC_SendChannelEmbedMessage)
	AMX_DEFINE_NATIVE(DCC_AddEmbedField)
	AMX_DEFINE_NATIVE(DCC_SetEmbedTitle)
	AMX_DEFINE_NATIVE(DCC_SetEmbedDescription)
	AMX_DEFINE_NATIVE(DCC_SetEmbedUrl)
	AMX_DEFINE_NATIVE(DCC_SetEmbedTimestamp)
	AMX_DEFINE_NATIVE(DCC_SetEmbedColor)
	AMX_DEFINE_NATIVE(DCC_SetEmbedFooter)
	AMX_DEFINE_NATIVE(DCC_SetEmbedThumbnail)
	AMX_DEFINE_NATIVE(DCC_SetEmbedImage)

	AMX_DEFINE_NATIVE(DCC_DeleteInternalMessage)

	AMX_DEFINE_NATIVE(DCC_CreateEmoji)
	AMX_DEFINE_NATIVE(DCC_DeleteEmoji)
	AMX_DEFINE_NATIVE(DCC_GetEmojiName)

	AMX_DEFINE_NATIVE(DCC_CreateReaction)
	AMX_DEFINE_NATIVE(DCC_DeleteMessageReaction)

	AMX_DEFINE_NATIVE(DCC_EditMessage)
	AMX_DEFINE_NATIVE(DCC_SetMessagePersistent)
	AMX_DEFINE_NATIVE(DCC_CacheChannelMessage)

	AMX_DEFINE_NATIVE(DCC_CreateCommand)
	AMX_DEFINE_NATIVE(DCC_AddCommandOption)
	AMX_DEFINE_NATIVE(DCC_GetInteractionOptionCount)
	AMX_DEFINE_NATIVE(DCC_GetInteractionOption)
	AMX_DEFINE_NATIVE(DCC_GetInteractionMentionCount)
	AMX_DEFINE_NATIVE(DCC_GetInteractionMention)
	AMX_DEFINE_NATIVE(DCC_GetInteractionContent)
	AMX_DEFINE_NATIVE(DCC_GetInteractionChannel)
	AMX_DEFINE_NATIVE(DCC_GetInteractionGuild)
	AMX_DEFINE_NATIVE(DCC_SendInteractionEmbed)
	AMX_DEFINE_NATIVE(DCC_SendInteractionMessage)
	AMX_DEFINE_NATIVE(DCC_DeleteCommand)

	AMX_DEFINE_NATIVE(DCC_CreateButton)
	AMX_DEFINE_NATIVE(DCC_CreateSelectMenu)
	AMX_DEFINE_NATIVE(DCC_AddSelectMenuOption)
	AMX_DEFINE_NATIVE(DCC_CreateTextInput)
	AMX_DEFINE_NATIVE(DCC_CreateFileUpload)
	AMX_DEFINE_NATIVE(DCC_CreateActionRow)
	AMX_DEFINE_NATIVE(DCC_AddComponentToActionRow)

	AMX_DEFINE_NATIVE(DCC_CreateModal)
	AMX_DEFINE_NATIVE(DCC_AddModalInput)
	AMX_DEFINE_NATIVE(DCC_AddModalComponent)
	AMX_DEFINE_NATIVE(DCC_SendInteractionModal)

	AMX_DEFINE_NATIVE(DCC_SendChannelMessageEx)

	AMX_DEFINE_NATIVE(DCC_GetInteractionMenuValue)
	AMX_DEFINE_NATIVE(DCC_GetInteractionMenuCount)
	AMX_DEFINE_NATIVE(DCC_GetModalInputValue)
	AMX_DEFINE_NATIVE(DCC_GetModalSelectCount)
	AMX_DEFINE_NATIVE(DCC_GetModalSelectValue)
	AMX_DEFINE_NATIVE(DCC_GetModalAttachmentCount)
	AMX_DEFINE_NATIVE(DCC_GetModalAttachmentId)
	AMX_DEFINE_NATIVE(DCC_GetModalAttachmentUrl)

	AMX_DEFINE_NATIVE(DCC_SendRestRequest)
	AMX_DEFINE_NATIVE(DCC_SendRestRequestEx)
	AMX_DEFINE_NATIVE(DCC_UploadRestFile)
	AMX_DEFINE_NATIVE(DCC_JsonGetString)
	AMX_DEFINE_NATIVE(DCC_JsonGetInt)
	AMX_DEFINE_NATIVE(DCC_JsonGetFloat)
	AMX_DEFINE_NATIVE(DCC_JsonGetBool)
	AMX_DEFINE_NATIVE(DCC_JsonHas)
	AMX_DEFINE_NATIVE(DCC_JsonArraySize)
	AMX_DEFINE_NATIVE(DCC_JsonGetRaw)
	{ NULL, NULL }
};

PLUGIN_EXPORT int PLUGIN_CALL AmxLoad(AMX *amx)
{
	// Serialized with init/rebuild: a script must not register (and
	// start calling natives from OnGameModeInit) in the middle of a
	// retry rebuild that is destroying the managers. Removing the
	// AMX from pawn_cb on unload is what invalidates its pending
	// callbacks (see Callback.hpp generation check).
	std::lock_guard<std::mutex> lock(g_InitMutex);
	samplog::Api::Get()->RegisterAmx(amx);
	pawn_cb::AddAmx(amx);
	// Register every list unconditionally: amx_Register reports an
	// error when a listed native is not used by this script, and
	// chaining on AMX_ERR_NONE would silently skip all remaining
	// domain lists (388 natives never registered in live QA).
	struct NamedList { const char *name; const AMX_NATIVE_INFO *list; };
	static const NamedList lists[] = {
		{ "core", native_list },
		{ "message", message_native_list },
		{ "guild", guild_native_list },
		{ "channel", channel_native_list },
		{ "member", member_native_list },
		{ "emoji", emoji_native_list },
		{ "webhook", webhook_native_list },
		{ "interaction", interaction_native_list },
		{ "automod", automod_native_list },
		{ "application", application_native_list },
	};
	for (const auto &entry : lists)
	{
		int result = amx_Register(amx, entry.list, -1);
		if (result != AMX_ERR_NONE)
			logprintf(" >> discord-connector: amx_Register(%s) -> %d",
				entry.name, result);
	}
	return AMX_ERR_NONE;
}

PLUGIN_EXPORT int PLUGIN_CALL AmxUnload(AMX *amx)
{
	std::lock_guard<std::mutex> lock(g_InitMutex);
	samplog::Api::Get()->EraseAmx(amx);
	pawn_cb::RemoveAmx(amx);
	return AMX_ERR_NONE;
}


#if defined LINUX
// stop GLIBC 2.25, thanks. :)
extern "C" __attribute__((visibility("default"))) int getentropy(void* buffer, size_t length)
{
	errno = ENOSYS;
	return -1;
}
#endif
