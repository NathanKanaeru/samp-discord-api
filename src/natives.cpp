#include "natives.hpp"
#include "Network.hpp"
#include "Channel.hpp"
#include "Message.hpp"
#include "User.hpp"
#include "Role.hpp"
#include "Guild.hpp"
#include "Bot.hpp"
#include "misc.hpp"
#include "types.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "Embed.hpp"
#include "Emoji.hpp"
#include "Command.hpp"
#include "CommandInteraction.hpp"
#include "Component.hpp"
#include "Modal.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"
#include <fmt/printf.h>
#include <unordered_map>
#include <map>
#include <functional>
#include <atomic>
#include <exception>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#ifdef ERROR
#undef ERROR
#endif

namespace
{
	// std::map: ids increase monotonically, so iteration is add
	// order (required options must precede optional ones).
	std::map<cell, CommandOption_t> g_PendingCommandOptions;
	std::unordered_map<cell, CommandOption*> g_PendingCommandOptionIndex;
	cell g_NextCommandOptionId = 1;

	void ClearPendingCommandOptions()
	{
		g_PendingCommandOptions.clear();
		g_PendingCommandOptionIndex.clear();
		g_NextCommandOptionId = 1;
	}

	// Sampled logging for guard failures: a gamemode calling a native
	// wrongly in a timer must not flood the log. First 4, then 1 in 256
	// (same policy as PawnDispatcher).
	bool ShouldLogSampled(std::atomic<unsigned long long> &counter)
	{
		unsigned long long const n = counter.fetch_add(1) + 1;
		return n <= 4 || n % 256 == 0;
	}

	// Destination sizes come from Pawn as signed cells but amx_SetCppString
	// takes size_t: a negative max_size would become a huge bound and the
	// string write would overrun the destination array in AMX memory.
	// Clamp every array-out size argument through here (audit #17).
	cell ClampDestSize(cell size)
	{
		return size < 0 ? 0 : size;
	}
}

namespace NativeGuard
{
	bool CheckParams(const char *native_name, int min_params, cell *params)
	{
		static std::atomic<unsigned long long> s_Failures{0};
		if (params != nullptr
			&& params[0] >= static_cast<cell>(min_params * sizeof(cell)))
			return true;

		if (ShouldLogSampled(s_Failures))
		{
			try
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"{}: called with {} argument(s), expected at least {} "
					"(include/plugin version mismatch?)",
					native_name,
					params != nullptr
						? static_cast<long long>(params[0] / sizeof(cell))
						: -1LL,
					min_params);
			}
			catch (...)
			{
			}
		}
		return false;
	}

	cell Run(const char *native_name, int min_params, ImplFn impl,
		AMX *amx, cell *params)
	{
		if (amx == nullptr)
			return 0;
		CHECK_PARAMS(native_name, min_params);
		try
		{
			return impl(amx, params);
		}
		catch (std::exception const &e)
		{
			static std::atomic<unsigned long long> s_Exceptions{0};
			if (ShouldLogSampled(s_Exceptions))
			{
				try
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"{}: unhandled exception: {}", native_name, e.what());
				}
				catch (...)
				{
				}
			}
			return 0;
		}
		catch (...)
		{
			static std::atomic<unsigned long long> s_Exceptions{0};
			if (ShouldLogSampled(s_Exceptions))
			{
				try
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"{}: unhandled unknown exception", native_name);
				}
				catch (...)
				{
				}
			}
			return 0;
		}
	}
}
/*
// native native_name(...);
AMX_DEFINE_NATIVE_IMPL(native_name, 2) // 2 = minimum argument count read
{
	ScopedDebugInfo dbg_info(amx, "native_name", params, "sd");



	cell ret_val = ;
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}
*/

// native DCC_Channel:DCC_FindChannelByName(const channel_name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindChannelByName, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindChannelByName", params, "s");

	std::string const channel_name = amx_GetCppString(amx, params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannelByName(channel_name);

	cell ret_val = channel ? channel->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Channel:DCC_FindChannelById(const channel_id[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindChannelById, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindChannelById", params, "s");

	Snowflake_t const channel_id = amx_GetCppString(amx, params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannelById(channel_id);

	cell ret_val = channel ? channel->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetChannelId(DCC_Channel:channel, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelId", params, "drd");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], channel->GetId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetChannelType(DCC_Channel:channel, &DCC_ChannelType:type);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelType, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelType", params, "dr");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(channel->GetType());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetChannelGuild(DCC_Channel:channel, &DCC_Guild:guild);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelGuild, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelGuild", params, "dr");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(channel->GetGuildId());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetChannelName(DCC_Channel:channel, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelName", params, "drd");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], channel->GetName(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetChannelTopic(DCC_Channel:channel, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelTopic, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelTopic", params, "drd");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], channel->GetTopic(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetChannelPosition(DCC_Channel:channel, &position);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelPosition, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelPosition", params, "dr");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(channel->GetPosition());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_IsChannelNsfw(DCC_Channel:channel, &bool:is_nsfw);
AMX_DEFINE_NATIVE_IMPL(DCC_IsChannelNsfw, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsChannelNsfw", params, "dr");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	if (channel->GetType() != Channel::Type::GUILD_TEXT)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid channel type; must be guild text channel");
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(channel->IsNsfw() ? 1 : 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetChannelParentCategory(DCC_Channel:channel, &DCC_Channel:category);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelParentCategory, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelParentCategory", params, "dr");

	ChannelId_t channelid = params[1];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = channel->GetParentId();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SendChannelMessage(DCC_Channel:channel, const message[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendChannelMessage, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendChannelMessage", params, "ds");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	auto message = amx_GetCppString(amx, params[2]);
	if (message.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[3]),
		cb_format = amx_GetCppString(amx, params[4]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 5, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}


	channel->SendMessage(std::move(message), std::move(cb));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetChannelName(DCC_Channel:channel, const name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetChannelName, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetChannelName", params, "ds");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	auto name = amx_GetCppString(amx, params[2]);
	if (name.length() < 2 || name.length() > 100)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"name must be between 2 and 100 characters in length");
		return 0;
	}

	channel->SetChannelName(name);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetChannelTopic(DCC_Channel:channel, const topic[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetChannelTopic, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetChannelTopic", params, "ds");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	if (channel->GetType() != Channel::Type::GUILD_TEXT)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid channel type; must be guild text channel");
		return 0;
	}

	auto topic = amx_GetCppString(amx, params[2]);
	if (topic.length() > 1024)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"topic must be between 0 and 1024 characters in length");
		return 0;
	}

	channel->SetChannelTopic(topic);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetChannelPosition(DCC_Channel:channel, position);
AMX_DEFINE_NATIVE_IMPL(DCC_SetChannelPosition, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetChannelPosition", params, "dd");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	channel->SetChannelPosition(static_cast<int>(params[2]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetChannelNsfw(DCC_Channel:channel, bool:is_nsfw);
AMX_DEFINE_NATIVE_IMPL(DCC_SetChannelNsfw, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetChannelNsfw", params, "dd");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	channel->SetChannelNsfw(params[2] != 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetChannelParentCategory(DCC_Channel:channel, DCC_Channel:parent_category);
AMX_DEFINE_NATIVE_IMPL(DCC_SetChannelParentCategory, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetChannelParentCategory", params, "dd");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	ChannelId_t parent_channelid = static_cast<ChannelId_t>(params[2]);
	Channel_t const &parent_channel = ChannelManager::Get()->FindChannel(parent_channelid);
	if (!parent_channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid parent channel id '{}'",
			parent_channelid);
		return 0;
	}

	if (parent_channel->GetType() != Channel::Type::GUILD_CATEGORY)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid channel type; must be guild category channel");
		return 0;
	}

	channel->SetChannelParentCategory(parent_channel);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_DeleteChannel(DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteChannel, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteChannel", params, "d");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	channel->DeleteChannel();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageId(DCC_Message:message, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageId", params, "drd");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], msg->GetId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetMessageChannel(DCC_Message:message, &DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageChannel, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageChannel", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->GetChannel());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageAuthor(DCC_Message:message, &DCC_User:author);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageAuthor, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageAuthor", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->GetAuthor());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageContent(DCC_Message:message, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageContent, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageContent", params, "drd");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell ret_val = amx_SetCppString(
		amx, params[2], msg->GetContent(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_IsMessageTts(DCC_Message:message, &bool:is_tts);
AMX_DEFINE_NATIVE_IMPL(DCC_IsMessageTts, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsMessageTts", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->IsTts() ? 1 : 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_IsMessageMentioningEveryone(DCC_Message:message, &bool:mentions_everyone);
AMX_DEFINE_NATIVE_IMPL(DCC_IsMessageMentioningEveryone, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsMessageMentioningEveryone", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->MentionsEveryone() ? 1 : 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageUserMentionCount(DCC_Message:message, &mentioned_user_count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageUserMentionCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageUserMentionCount", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->GetUserMentions().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageUserMention(DCC_Message:message, offset, &DCC_User:mentioned_user);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageUserMention, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageUserMention", params, "ddr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	auto const offset = static_cast<unsigned int>(params[2]);
	auto const &mentions = msg->GetUserMentions();
	if (offset >= mentions.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, mentions.size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(mentions[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageRoleMentionCount(DCC_Message:message, &mentioned_role_count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageRoleMentionCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageRoleMentionCount", params, "dr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(msg->GetRoleMentions().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetMessageRoleMention(DCC_Message:message, offset, &DCC_Role:mentioned_role);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageRoleMention, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageRoleMention", params, "ddr");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	auto const offset = static_cast<unsigned int>(params[2]);
	auto const &mentions = msg->GetRoleMentions();
	if (offset >= mentions.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, mentions.size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(mentions[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_DeleteMessage(DCC_Message:message);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteMessage, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteMessage", params, "d");

	MessageId_t id = params[1];
	Message_t const &msg = MessageManager::Get()->Find(id);
	if (!msg)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", id);
		return 0;
	}

	msg->DeleteMessage();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Message:DCC_GetCreatedMessage();
AMX_DEFINE_NATIVE_IMPL(DCC_GetCreatedMessage, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCreatedMessage", params);

	auto ret_val = static_cast<cell>(MessageManager::Get()->GetCreatedMessageId());
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{:d}'", ret_val);
	return ret_val;
}

// native DCC_User:DCC_FindUserByName(const user_name[], const user_discriminator[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindUserByName, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindUserByName", params, "ss");

	std::string const
		user_name = amx_GetCppString(amx, params[1]),
		discriminator = amx_GetCppString(amx, params[2]);
	User_t const &user = UserManager::Get()->FindUserByName(user_name, discriminator);

	cell ret_val = user ? user->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_User:DCC_FindUserById(const user_id[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindUserById, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindUserById", params, "s");

	Snowflake_t const user_id = amx_GetCppString(amx, params[1]);
	User_t const &user = UserManager::Get()->FindUserById(user_id);

	cell ret_val = user ? user->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetUserId(DCC_User:user, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserId", params, "drd");

	UserId_t userid = params[1];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], user->GetId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetUserName(DCC_User:user, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserName", params, "drd");

	UserId_t userid = params[1];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], user->GetUsername(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetUserDiscriminator(DCC_User:user, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserDiscriminator, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserDiscriminator", params, "drd");

	UserId_t userid = params[1];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], user->GetDiscriminator(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_IsUserBot(DCC_User:user, &bool:is_bot);
AMX_DEFINE_NATIVE_IMPL(DCC_IsUserBot, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsUserBot", params, "dr");

	UserId_t userid = params[1];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = user->IsBot() ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_IsUserVerified(DCC_User:user, &bool:is_verified);
AMX_DEFINE_NATIVE_IMPL(DCC_IsUserVerified, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsUserVerified", params, "dr");

	UserId_t userid = params[1];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = user->IsVerified() ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Role:DCC_FindRoleByName(DCC_Guild:guild, const role_name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindRoleByName, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindRoleByName", params, "ds");

	GuildId_t guildid = params[1];
	std::string const role_name = amx_GetCppString(amx, params[2]);

	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return INVALID_ROLE_ID;
	}

	cell ret_val = INVALID_ROLE_ID;
	for (auto const &r : guild->GetRoles())
	{
		Role_t const &role = RoleManager::Get()->FindRole(r);
		if (!role)
			continue;

		if (role->GetName() == role_name)
		{
			ret_val = role->GetPawnId();
			break;
		}
	}

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Role:DCC_FindRoleById(const role_id[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindRoleById, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindRoleById", params, "s");

	Snowflake_t const role_id = amx_GetCppString(amx, params[1]);
	Role_t const &role = RoleManager::Get()->FindRoleById(role_id);

	cell ret_val = role ? role->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetRoleId(DCC_Role:role, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleId", params, "drd");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], role->GetId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetRoleName(DCC_Role:role, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleName", params, "drd");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], role->GetName(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetRoleColor(DCC_Role:role, &color);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleColor, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleColor", params, "dr");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(role->GetColor());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetRolePermissions(DCC_Role:role, &perm_high, &perm_low);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRolePermissions, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRolePermissions", params, "drr");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference for 'perm_high'");
		return 0;
	}

	*dest = static_cast<cell>((role->GetPermissions() >> 32) & 0xFFFFFFFF);

	dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference for 'perm_low'");
		return 0;
	}

	*dest = static_cast<cell>(role->GetPermissions() & 0xFFFFFFFF);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_IsRoleHoist(DCC_Role:role, &bool:is_hoist);
AMX_DEFINE_NATIVE_IMPL(DCC_IsRoleHoist, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsRoleHoist", params, "dr");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = role->IsHoist() ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetRolePosition(DCC_Role:role, &position);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRolePosition, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRolePosition", params, "dr");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(role->GetPosition());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_IsRoleMentionable(DCC_Role:role, &bool:is_mentionable);
AMX_DEFINE_NATIVE_IMPL(DCC_IsRoleMentionable, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsRoleMentionable", params, "dr");

	RoleId_t roleid = params[1];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = role->IsMentionable() ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Guild:DCC_FindGuildByName(const guild_name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindGuildByName, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindGuildByName", params, "s");

	std::string const guild_name = amx_GetCppString(amx, params[1]);
	Guild_t const &guild = GuildManager::Get()->FindGuildByName(guild_name);

	cell ret_val = guild ? guild->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Guild:DCC_FindGuildById(const guild_id[]);
AMX_DEFINE_NATIVE_IMPL(DCC_FindGuildById, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FindGuildById", params, "s");

	Snowflake_t const guild_id = amx_GetCppString(amx, params[1]);
	Guild_t const &guild = GuildManager::Get()->FindGuildById(guild_id);

	cell ret_val = guild ? guild->GetPawnId() : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetGuildId(DCC_Guild:guild, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildId", params, "drd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], guild->GetId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetGuildName(DCC_Guild:guild, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildName", params, "drd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], guild->GetName(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetGuildOwnerId(DCC_Guild:guild, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildOwnerId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildOwnerId", params, "drd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[2], guild->GetOwnerId(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetGuildRole(DCC_Guild:guild, offset, &DCC_Role:role);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildRole, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildRole", params, "ddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto offset = static_cast<unsigned int>(params[2]);
	auto const &roles = guild->GetRoles();
	if (offset >= roles.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, roles.size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(roles[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildRoleCount(DCC_Guild:guild, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildRoleCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildRoleCount", params, "dr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(guild->GetRoles().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildMember(DCC_Guild:guild, offset, &DCC_User:user);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMember, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMember", params, "ddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto offset = static_cast<unsigned int>(params[2]);
	auto const &members = guild->GetMembers();
	if (offset >= members.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, members.size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(members[offset].UserId);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildMemberCount(DCC_Guild:guild, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberCount", params, "dr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(guild->GetMembers().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, &DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberVoiceChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberVoiceChannel", params, "ddr");

	GuildId_t guild_id = params[1];
	auto const &guild = GuildManager::Get()->FindGuild(guild_id);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guild_id);
		return 0;
	}

	UserId_t user_id = params[2];

	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != user_id)
			continue;

		cell *dest = nullptr;
		if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
			return 0;
		}

		*dest = static_cast<cell>(m.GetVoiceChannel());
		Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
		return 1;
	}

	Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", user_id);
	return 0;
}

// native DCC_GetGuildMemberNickname(DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberNickname, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberNickname", params, "ddrd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	std::string nick;
	bool member_found = false;
	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != userid)
			continue;

		nick = m.Nickname;
		member_found = true;
		break;
	}

	if (!member_found)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user specified");
		return 0;
	}

	cell ret_val = amx_SetCppString(amx, params[3], nick, ClampDestSize(params[4])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetGuildMemberRole(DCC_Guild:guild, DCC_User:user, offset, &DCC_Role:role);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberRole, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberRole", params, "dddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	std::vector<RoleId_t> const *roles = nullptr;
	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != userid)
			continue;

		roles = &m.Roles;
		break;
	}

	if (roles == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user specified");
		return 0;
	}

	auto offset = static_cast<unsigned int>(params[3]);
	if (offset >= roles->size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, roles->size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[4], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>((*roles)[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildMemberRoleCount(DCC_Guild:guild, DCC_User:user, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberRoleCount, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberRoleCount", params, "ddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	std::vector<RoleId_t> const *roles = nullptr;
	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != userid)
			continue;

		roles = &m.Roles;
		break;
	}

	if (roles == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user specified");
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(roles->size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_HasGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role, &bool:has_role);
AMX_DEFINE_NATIVE_IMPL(DCC_HasGuildMemberRole, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_HasGuildMemberRole", params, "dddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	std::vector<RoleId_t> const *roles = nullptr;
	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != userid)
			continue;

		roles = &m.Roles;
		break;
	}

	if (roles == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user specified");
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[4], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	RoleId_t roleid = params[3];
	bool res = false;
	for (auto &r : *roles)
	{
		if (r == roleid)
		{
			res = true;
			break;
		}
	}

	*dest = res ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildMemberStatus(DCC_Guild:guild, DCC_User:user, &DCC_UserPresenceStatus:status);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberStatus, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberStatus", params, "ddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	auto status = Guild::Member::PresenceStatus::INVALID;
	for (auto &m : guild->GetMembers())
	{
		if (m.UserId != userid)
			continue;

		status = m.Status;
		break;
	}

	if (status == Guild::Member::PresenceStatus::INVALID)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user specified");
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(status);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildChannel(DCC_Guild:guild, offset, &DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildChannel", params, "ddr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto offset = static_cast<unsigned int>(params[2]);
	auto const &channels = guild->GetChannels();
	if (offset >= channels.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, channels.size());
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(channels[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetGuildChannelCount(DCC_Guild:guild, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildChannelCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildChannelCount", params, "dr");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(guild->GetChannels().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetAllGuilds(DCC_Guild:dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetAllGuilds, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetAllGuilds", params, "rd");

	cell *dest = nullptr;
	if (amx_GetAddr(amx, params[1], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	auto guild_ids = GuildManager::Get()->GetAllGuildIds();

	cell const
		max_dest_size = ClampDestSize(params[2]),
		guilds_count = static_cast<cell>(guild_ids.size());

	if (guilds_count > max_dest_size)
	{
		Logger::Get()->LogNative(samplog_LogLevel::WARNING,
			"destination array is too small (should be at least '{}' cells)",
			guilds_count);
	}

	cell const count = std::min(max_dest_size, guilds_count);
	for (cell i = 0; i < count; ++i)
		dest[i] = guild_ids[static_cast<size_t>(i)];

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", count);
	return count;
}

// native DCC_SetGuildName(DCC_Guild:guild, const name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildName, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildName", params, "ds");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto name = amx_GetCppString(amx, params[2]);
	if (name.length() < 2 || name.length() > 100)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"name must be between 2 and 100 characters in length");
		return 0;
	}

	guild->SetGuildName(name);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_CreateGuildChannel(DCC_Guild:guild, const name[], DCC_ChannelType:type,
//     const callback[], const format[], {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildChannel, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildChannel", params, "dsdss");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto name = amx_GetCppString(amx, params[2]);
	if (name.length() < 2 || name.length() > 100)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"name must be between 2 and 100 characters in length");
		return 0;
	}

	auto type = static_cast<Channel::Type>(params[3]);
	if (type != Channel::Type::GUILD_CATEGORY
		&& type != Channel::Type::GUILD_TEXT
		&& type != Channel::Type::GUILD_VOICE)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel type");
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[4]),
		cb_format = amx_GetCppString(amx, params[5]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 6, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	ChannelManager::Get()->CreateGuildChannel(guild, name, type, std::move(cb));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Channel:DCC_GetCreatedGuildChannel();
AMX_DEFINE_NATIVE_IMPL(DCC_GetCreatedGuildChannel, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCreatedGuildChannel", params);
	return ChannelManager::Get()->GetCreatedGuildChannelId();
}

// native DCC_SetGuildMemberNickname(DCC_Guild:guild, DCC_User:user, const nickname[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildMemberNickname, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildMemberNickname", params, "dds");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	guild->SetMemberNickname(user, amx_GetCppString(amx, params[3]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildMemberVoiceChannel(DCC_Guild:guild, DCC_User:user, DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildMemberVoiceChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildMemberVoiceChannel", params, "ddd");

	GuildId_t guild_id = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guild_id);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guild_id);
		return 0;
	}

	UserId_t user_id = params[2];
	User_t const &user = UserManager::Get()->FindUser(user_id);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", user_id);
		return 0;
	}

	ChannelId_t channel_id = params[3];
	Channel_t const &channel = ChannelManager::Get()->FindChannel(channel_id);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channel_id);
		return 0;
	}
	guild->SetMemberVoiceChannel(user, channel->GetId());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_AddGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role);
AMX_DEFINE_NATIVE_IMPL(DCC_AddGuildMemberRole, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddGuildMemberRole", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	RoleId_t roleid = params[3];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->AddMemberRole(user, role);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_RemoveGuildMemberRole(DCC_Guild:guild, DCC_User:user, DCC_Role:role);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGuildMemberRole, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGuildMemberRole", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	RoleId_t roleid = params[3];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->RemoveMemberRole(user, role);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_RemoveGuildMember(DCC_Guild:guild, DCC_User:user);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGuildMember, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGuildMember", params, "dd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	guild->KickMember(user);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_CreateGuildMemberBan(DCC_Guild:guild, DCC_User:user, const reason[] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildMemberBan, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildMemberBan", params, "dds");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	guild->CreateMemberBan(user, amx_GetCppString(amx, params[3]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_RemoveGuildMemberBan(DCC_Guild:guild, DCC_User:user);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGuildMemberBan, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGuildMemberBan", params, "dd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	UserId_t userid = params[2];
	User_t const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	guild->RemoveMemberBan(user);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRolePosition(DCC_Guild:guild, DCC_Role:role, position);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRolePosition, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRolePosition", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->SetRolePosition(role, static_cast<int>(params[3]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRoleName(DCC_Guild:guild, DCC_Role:role, const name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRoleName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRoleName", params, "dds");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->SetRoleName(role, amx_GetCppString(amx, params[3]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRolePermissions(DCC_Guild:guild, DCC_Role:role, perm_high, perm_low);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRolePermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRolePermissions", params, "dddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	unsigned long long
		perm_high = static_cast<unsigned long long>(params[3]) << 32,
		perm_low = static_cast<unsigned long long>(params[4]),
		permissions = perm_high & perm_low;

	guild->SetRolePermissions(role, permissions);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRoleColor(DCC_Guild:guild, DCC_Role:role, color);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRoleColor, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRoleColor", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->SetRoleColor(role, static_cast<unsigned int>(params[3]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRoleHoist(DCC_Guild:guild, DCC_Role:role, bool:hoist);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRoleHoist, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRoleColor", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->SetRoleHoist(role, params[3] != 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetGuildRoleMentionable(DCC_Guild:guild, DCC_Role:role, bool:mentionable);
AMX_DEFINE_NATIVE_IMPL(DCC_SetGuildRoleMentionable, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetGuildRoleColor", params, "ddd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->SetRoleMentionable(role, params[3] != 0);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_CreateGuildRole(DCC_Guild:guild, const name[],
//     const callback[], const format[], {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildRole, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildRole", params, "dsss");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto name = amx_GetCppString(amx, params[2]);
	if (name.length() < 2 || name.length() > 100)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"name must be between 2 and 100 characters in length");
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[3]),
		cb_format = amx_GetCppString(amx, params[4]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 5, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	GuildManager::Get()->CreateGuildRole(guild, name, std::move(cb));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Role:DCC_GetCreatedGuildRole();
AMX_DEFINE_NATIVE_IMPL(DCC_GetCreatedGuildRole, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCreatedGuildRole", params);
	return GuildManager::Get()->GetCreatedRoleChannelId();
}

// native DCC_DeleteGuildRole(DCC_Guild:guild, DCC_Role:role);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildRole, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildRole", params, "dd");

	GuildId_t guildid = params[1];
	Guild_t const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	RoleId_t roleid = params[2];
	Role_t const &role = RoleManager::Get()->FindRole(roleid);
	if (!role)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid role id '{}'", roleid);
		return 0;
	}

	guild->DeleteRole(role);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_BotPresenceStatus:DCC_GetBotPresenceStatus();
AMX_DEFINE_NATIVE_IMPL(DCC_GetBotPresenceStatus, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetBotPresenceStatus", params);
	return static_cast<cell>(ThisBot::Get()->GetPresenceStatus());
}

// native DCC_TriggerBotTypingIndicator(DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_TriggerBotTypingIndicator, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_TriggerBotTypingIndicator", params, "d");

	auto channelid = static_cast<ChannelId_t>(params[1]);
	auto const &channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	ThisBot::Get()->TriggerTypingIndicator(channel);
	return 1;
}

// native DCC_SetBotNickname(DCC_Guild:guild, const nickname[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotNickname, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotNickname", params, "ds");

	auto guildid = static_cast<GuildId_t>(params[1]);
	auto const &guild = GuildManager::Get()->FindGuild(guildid);
	if (!guild)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid guild id '{}'", guildid);
		return 0;
	}

	auto nickname = amx_GetCppString(amx, params[2]);
	if (!nickname.empty()) // if nickname is empty it gets resetted/removed
	{
		// see https://discordapp.com/developers/docs/resources/user#usernames-and-nicknames
		if (nickname.length() < 2 || nickname.length() > 32
			|| nickname == "discordtag" || nickname == "everyone" || nickname == "here"
			|| nickname.front() == '@' || nickname.front() == '#' || nickname.front() == ':'
			|| nickname.find("```") == 0)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid nickname '{:s}'", nickname);
			return 0;
		}
	}

	ThisBot::Get()->SetNickname(guild, nickname);
	return 1;
}

// native DCC_CreatePrivateChannel(DCC_User:user, const callback[] = "",
//		const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_CreatePrivateChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreatePrivateChannel", params, "dss");

	auto userid = static_cast<UserId_t>(params[1]);
	auto const &user = UserManager::Get()->FindUser(userid);
	if (!user)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid user id '{}'", userid);
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[2]),
		cb_format = amx_GetCppString(amx, params[3]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 4, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	ThisBot::Get()->CreatePrivateChannel(user, std::move(cb));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Channel:DCC_GetCreatedPrivateChannel();
AMX_DEFINE_NATIVE_IMPL(DCC_GetCreatedPrivateChannel, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCreatedPrivateChannel", params);
	return ThisBot::Get()->GetCreatedPrivateChannelId();
}

// native DCC_SetBotPresenceStatus(DCC_BotPresenceStatus:status);
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotPresenceStatus, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotPresenceStatus", params, "d");

	bool ret_val = ThisBot::Get()->SetPresenceStatus(
		static_cast<ThisBot::PresenceStatus>(params[1]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_SetBotActivity(const name[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotActivity, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotActivity", params, "s");

	ThisBot::Get()->SetActivity(amx_GetCppString(amx, params[1]));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_EscapeMarkdown(const src[], dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_EscapeMarkdown, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EscapeMarkdown", params, "drs");

	auto const src = amx_GetCppString(amx, params[1]);
	std::string dest;
	dest.reserve(src.length());

	static const std::unordered_set<char> markdown_chars{
		'_', '*', '~', '`', '|'
	};

	bool skip = false;
	for (auto it = src.begin(); it != src.end(); ++it)
	{
		auto ch = *it;

		if (ch == '\\')
		{
			skip = true; // skip next escape
		}
		else if (markdown_chars.find(ch) != markdown_chars.end())
		{
			if (skip)
				skip = false;
			else
				dest.push_back('\\');
		}

		dest.push_back(ch);
	}

	if (amx_SetCppString(amx, params[2], dest, ClampDestSize(params[3])) != AMX_ERR_NONE)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "couldn't set destination string");
		return -1;
	}

	auto ret_val = static_cast<cell>(dest.length());
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_CreateEmbedMessage(const title[] = "", const description[] = "", const url[] = "", const timestamp[] = "", int color = 0, const footer_text[] = "", const footer_icon_url[] = "",
//		const thumbnail_url[] = "", const image_url[] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_CreateEmbed, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateEmbed", params, "ssssdssss");
	auto const title = amx_GetCppString(amx, params[1]);
	auto const description = amx_GetCppString(amx, params[2]);
	auto const url = amx_GetCppString(amx, params[3]);
	auto const timestamp = amx_GetCppString(amx, params[4]);
	auto const color = static_cast<int>(params[5]);
	auto const footer_text = amx_GetCppString(amx, params[6]);
	auto const footer_icon_url = amx_GetCppString(amx, params[7]);
	auto const thumbnail_url = amx_GetCppString(amx, params[8]);
	auto const image_url = amx_GetCppString(amx, params[9]);

	EmbedId_t id = EmbedManager::Get()->AddEmbed(title, description, url, timestamp, color, footer_text, footer_icon_url, thumbnail_url, image_url);
	if (!id)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "failed to create embed");
		return 0;
	}
	return id;
}

// native DCC_DeleteEmbed(DCC_Embed:embed);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteEmbed, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteEmbed", params, "d");
	EmbedId_t embedid = static_cast<EmbedId_t>(params[1]);
	Embed_t const& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	EmbedManager::Get()->DeleteEmbed(embedid);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SendChannelEmbedMessage(DCC_Channel:channel, DCC_Embed:embed, const message[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendChannelEmbedMessage, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendChannelEmbedMessage", params, "ddsss");

	ChannelId_t channelid = static_cast<ChannelId_t>(params[1]);
	Channel_t const& channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	EmbedId_t embedid = static_cast<EmbedId_t>(params[2]);
	Embed_t const& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto message = amx_GetCppString(amx, params[3]);
	if (message.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[4]),
		cb_format = amx_GetCppString(amx, params[5]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 6, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	channel->SendEmbeddedMessage(embed, std::move(message), std::move(cb));
	EmbedManager::Get()->DeleteEmbed(embedid);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_AddEmbedField(DCC_Embed:embed, const name[], const value[], bool:embed = false);
AMX_DEFINE_NATIVE_IMPL(DCC_AddEmbedField, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddEmbeddedField", params, "dssd");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const name = amx_GetCppString(amx, params[2]);
	auto const value = amx_GetCppString(amx, params[3]);
	auto const inline_ = static_cast<bool>(params[4]);
	embed->AddField(name, value, inline_);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedTitle(DCC_Embed:embed, const title[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedTitle, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedTitle", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const title = amx_GetCppString(amx, params[2]);
	embed->SetTitle(title);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedDescription(DCC_Embed:embed, const description[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedDescription, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedDescription", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const description = amx_GetCppString(amx, params[2]);
	embed->SetDescription(description);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedUrl(DCC_Embed:embed, const url[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedUrl, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedUrl", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const url = amx_GetCppString(amx, params[2]);
	embed->SetUrl(url);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedTimestamp(DCC_Embed:embed, const timestamp[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedTimestamp, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedTimestamp", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const timestamp = amx_GetCppString(amx, params[2]);
	embed->SetTimestamp(timestamp);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedColor(DCC_Embed:embed, color);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedColor, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedColor", params, "dd");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const color = static_cast<int>(params[2]);
	embed->SetColor(color);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedFooter(DCC_Embed:embed, const footer_text[], const footer_icon_url[] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedFooter, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedFooter", params, "dss");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const text = amx_GetCppString(amx, params[2]);
	auto const icon_url = amx_GetCppString(amx, params[3]);
	embed->SetFooterText(text);
	embed->SetFooterIconUrl(icon_url);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedThumbnail(DCC_Embed:embed, const thumbnail_url[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedThumbnail, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedThumbnail", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const url = amx_GetCppString(amx, params[2]);
	embed->SetThumbnailUrl(url);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SetEmbedImage(DCC_Embed:embed, const image_url[]);
AMX_DEFINE_NATIVE_IMPL(DCC_SetEmbedImage, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetEmbedImage", params, "ds");
	auto embedid = static_cast<EmbedId_t>(params[1]);
	auto& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto const url = amx_GetCppString(amx, params[2]);
	embed->SetImageUrl(url);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_DeleteInternalMessage(DCC_Message:message);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteInternalMessage, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteInternalMessage", params, "d");
	auto messageid = static_cast<MessageId_t>(params[1]);
	auto& message = MessageManager::Get()->Find(messageid);
	if (!message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", messageid);
		return 0;
	}
	MessageManager::Get()->Delete(messageid);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_Emoji:DCC_CreateEmoji(const name[DCC_EMOJI_NAME_SIZE], const snowflake[64] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_CreateEmoji, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateEmoji", params, "ss");
	const auto& name = amx_GetCppString(amx, params[1]);
	const auto& snowflake = amx_GetCppString(amx, params[2]);

	EmojiId_t id = EmojiManager::Get()->AddEmoji(snowflake, name);
	if (!id)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "failed to create emoji");
		return 0;
	}
	return id;
}

// native DCC_DeleteEmoji(DCC_Emoji:emoji);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteEmoji, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteEmoji", params, "d");
	const auto& emojid = static_cast<EmojiId_t>(params[1]);
	const auto& emoji = EmojiManager::Get()->FindEmoji(emojid);
	if (!emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid emoji id '{}'", emojid);
		return 0;
	}

	EmojiManager::Get()->DeleteEmoji(emojid);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetEmojiName(DCC_Emoji:emoji, dest[DCC_EMOJI_NAME_SIZE], maxlen = DCC_EMOJI_NAME_SIZE);
AMX_DEFINE_NATIVE_IMPL(DCC_GetEmojiName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetEmojiName", params, "dsd");
	std::string dest;

	auto emojid = static_cast<EmojiId_t>(params[1]);
	auto& emoji = EmojiManager::Get()->FindEmoji(emojid);
	if (!emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid emoji id '{}'", emojid);
		return 0;
	}

	dest = emoji->GetName();
	if (amx_SetCppString(amx, params[2], dest, ClampDestSize(params[3])) != AMX_ERR_NONE)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "couldn't set destination string");
		return -1;
	}

	return dest.length();
}

// native DCC_CreateReaction(DCC_Message:message, DCC_Emoji:reaction_emoji);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateReaction, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateReaction", params, "dd");
	const auto& messageid = static_cast<MessageId_t>(params[1]);
	const auto& message = MessageManager::Get()->Find(messageid);
	if (!message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", messageid);
		return 0;
	}

	const auto& emojid = static_cast<EmojiId_t>(params[2]);
	const auto& emoji = EmojiManager::Get()->FindEmoji(emojid);
	if (!emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid emoji id '{}'", emojid);
		return 0;
	}

	message->AddReaction(emoji);
	// The emoji handle stays owned by the caller (until
	// DCC_DeleteEmoji), matching the wiki example that reuses
	// the same handle for DCC_DeleteMessageReaction.
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_DeleteMessageReaction(DCC_Message:message, DCC_Emoji:emoji = 0);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteMessageReaction, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteMessageReactions", params, "dd");
	const auto& messageid = static_cast<MessageId_t>(params[1]);
	const auto& message = MessageManager::Get()->Find(messageid);
	if (!message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", messageid);
		return 0;
	}

	const auto& emojid = static_cast<EmojiId_t>(params[2]);
	cell retval = static_cast<cell>(message->DeleteReaction(emojid));
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", retval);
	return retval;
}

// native DCC_EditMessage(DCC_Message:message, const message[], DCC_Embed:embed = 0);
AMX_DEFINE_NATIVE_IMPL(DCC_EditMessage, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditMessage", params, "dsd");
	const auto& messageid = static_cast<MessageId_t>(params[1]);
	const auto& message = MessageManager::Get()->Find(messageid);
	if (!message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", messageid);
		return 0;
	}

	const auto content = amx_GetCppString(amx, params[2]);
	if (content.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	const auto& embedid = static_cast<EmbedId_t>(params[3]);
	cell retval = static_cast<cell>(message->EditMessage(content, embedid));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", retval);
	return retval;
}

// native DCC_SetMessage(DCC_Message:message, bool persistent);
AMX_DEFINE_NATIVE_IMPL(DCC_SetMessagePersistent, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetMessagePersistent", params, "dd");
	const auto& messageid = static_cast<MessageId_t>(params[1]);
	const auto& message = MessageManager::Get()->Find(messageid);
	bool persistent = static_cast<bool>(params[2]);
	if (!message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid message id '{}'", messageid);
		return 0;
	}

	message->SetPresistent(persistent);
	Logger::Get()->LogNative(samplog_LogLevel::INFO, "return value: '1'");
	return 1;
}

// native DCC_CacheChannelMessage(const channel_id[DCC_ID_SIZE], const message_id[DCC_ID_SIZE], const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_CacheChannelMessage, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CacheChannelMessage", params, "ssss");
	const auto& channel_snowflake = amx_GetCppString(amx, params[1]);
	const auto& message_snowflake = amx_GetCppString(amx, params[2]);

	if (!channel_snowflake.length() || !message_snowflake.length())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel/message length '{} {}'", channel_snowflake, message_snowflake);
		return 0;
	}

	if (!ChannelManager::Get()->FindChannelById(channel_snowflake))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel snowflake '{}'", channel_snowflake);
		return 0;
	}
	else if(MessageManager::Get()->FindById(message_snowflake))
	{
		Logger::Get()->LogNative(samplog_LogLevel::INFO, "message is already in cache! '{}'", message_snowflake);
		return 0;
	}

	auto
		cb_name = amx_GetCppString(amx, params[3]),
		cb_format = amx_GetCppString(amx, params[4]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(
		amx, cb_name.c_str(), cb_format.c_str(), params, 5, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	MessageManager::Get()->CreateFromSnowflake(channel_snowflake, message_snowflake, std::move(cb));
	Logger::Get()->LogNative(samplog_LogLevel::INFO, "return value: '1'");
	return 1;
}

// native DCC_Command:DCC_CreateCommand(const command_name[DCC_COMMAND_SIZE], const description[DCC_COMMAND_DESCRIPTION_SIZE], const callback[], bool:allow_everyone = true, DCC_Guild:guild = DCC_INVALID_GUILD);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateCommand, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateCommand", params, "sssii");
	const auto& name = amx_GetCppString(amx, params[1]);
	const auto& description = amx_GetCppString(amx, params[2]);
	const auto& callback = amx_GetCppString(amx, params[3]);
	const auto& allow_everyone = static_cast<bool>(params[4]);
	const auto& guild = static_cast<GuildId_t>(params[5]);
	//const auto& permissions_size = static_cast<size_t>(params[6]);

	if (!GuildManager::Get()->FindGuild(guild) && guild != INVALID_GUILD_ID) {
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "passed invalid guild id '{}'", guild);
		return 0;
	}

	CommandId_t id = CommandManager::Get()->FindCommandIdByName(name, guild);
	if (id == INVALID_COMMAND_ID)
	{
		// New command!
		id = CommandManager::Get()->AddCommand(name, description);
		auto & command = CommandManager::Get()->FindCommand(id);
		if (!command)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"failed to create command '{}'", name);
			return 0;
		}
		command->SetCallback(callback);

		/*if (options_size)
		{
			cell* array = nullptr;
			if (amx_GetAddr(amx, params[4], &array) != AMX_ERR_NONE)
			{
				Logger::Get()->LogNative(samplog_LogLevel::INFO, "unable to find the array for options");
				return 0;
			}

			for (size_t i = 0; i < options_size; i++)
			{
				// TODO: find option and assign it
			}
		}
		else
		{
			Logger::Get()->LogNative(samplog_LogLevel::INFO, "command '{:s}' created with NO options!", name);
		}
		*/

		/*if (permissions_size)
		{
			cell* array = nullptr;

			if (amx_GetAddr(amx, params[4], &array) != AMX_ERR_NONE)
			{
				Logger::Get()->LogNative(samplog_LogLevel::INFO, "unable to find the array for permissions");
				return 0;
			}

			int location = 0;
			size_t i = permissions_size - 2; ignore default ""
			for (; i != 0;)
			{
				int len;
				amx_StrLen(&array[location], &len);
				std::string string(len, ' ');
				amx_GetString(&string[0], &array[location], 0, len + 1);
				i -= len;
				location += len + 1;

				if (string.length())
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR, "role {} {}", string, i);
					auto const& role = RoleManager::Get()->FindRoleById(string);
					if (role) {
						command->SetPermission(role->GetPawnId(), true);
					}
				}
			}
		}
		else
		{
			Logger::Get()->LogNative(samplog_LogLevel::INFO, "command '{:s}' created with NO permissions!", name);
		}*/
		command->AllowEveryone(allow_everyone);
		if (g_PendingCommandOptions.empty())
		{
			CommandOption_t option = std::unique_ptr<CommandOption>(new CommandOption());
			option->SetType(COMMAND_OPTION_TYPE::OPTION_STRING);
			option->SetName("arguments");
			option->SetRequired(false);
			option->SetDescription("just type");
			command->AddOption("arguments", option);
		}
		else
		{
			for (auto & pending_option : g_PendingCommandOptions)
			{
				command->AddOption(pending_option.second->GetName(), pending_option.second);
			}
			ClearPendingCommandOptions();
		}
		command->SetGuild(guild);
		command->HandleNewCreation();
	}
	else
	{
		if (!g_PendingCommandOptions.empty())
		{
			Logger::Get()->LogNative(
				samplog_LogLevel::WARNING,
				"command '{}' already exists; pending options were ignored",
				name);
			ClearPendingCommandOptions();
		}
		auto & command = CommandManager::Get()->FindCommand(id);
		if (!command)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"invalid command id '{}'", id);
			return 0;
		}
		command->SetCallback(callback);
	}
	return id;
}

// native DCC_GetInteractionOptionCount(DCC_Interaction:interaction, &option_count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionOptionCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionOptionCount", params, "dr");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(interaction->GetOptions().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionOption(DCC_Interaction:interaction, offset, path[], value[], &DCC_CommandOptionType:type, path_size = sizeof path, value_size = sizeof value);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionOption, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionOption", params, "ddssrdd");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	auto const offset = static_cast<unsigned int>(params[2]);
	auto const* option = interaction->GetOption(offset);
	if (option == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, interaction->GetOptions().size());
		return 0;
	}

	cell* type_dest = nullptr;
	if (amx_GetAddr(amx, params[5], &type_dest) != AMX_ERR_NONE || type_dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	if (amx_SetCppString(amx, params[3], option->m_FullName, ClampDestSize(params[6])) != AMX_ERR_NONE)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid path output buffer");
		return 0;
	}

	if (amx_SetCppString(amx, params[4], option->m_Value, ClampDestSize(params[7])) != AMX_ERR_NONE)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid value output buffer");
		return 0;
	}

	*type_dest = static_cast<cell>(option->m_Type);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionMentionCount(DCC_Interaction:interaction, &mentioned_user_count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionMentionCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionMentionCount", params, "dr");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(interaction->GetMentions().size());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionMention(DCC_Interaction:interaction, offset, &DCC_User:mentioned_user);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionMention, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionMention", params, "ddr");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	auto const offset = static_cast<unsigned int>(params[2]);
	auto const& mentions = interaction->GetMentions();
	if (offset >= mentions.size())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid offset '{}', max size is '{}'",
			offset, mentions.size());
		return 0;
	}

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(mentions[offset]);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionContent(DCC_Interaction:interaction, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionContent, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageContent", params, "drd");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	cell ret_val = amx_SetCppString(
		amx, params[2], interaction->GetContent(), ClampDestSize(params[3])) == AMX_ERR_NONE;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_GetInteractionChannel(DCC_Interaction:interaction, &DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionChannel, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionChannel", params, "dr");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}


	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(interaction->GetChannelID());

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionGuild(DCC_Interaction:interaction, &DCC_Channel:channel);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionGuild, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionGuild", params, "dr");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid reference");
		return 0;
	}

	*dest = static_cast<cell>(interaction->GetGuildID());
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SendInteractionEmbed(DCC_Interaction:interaction, DCC_Embed:embed, const message[] = "", bool:ephemeral = false);
AMX_DEFINE_NATIVE_IMPL(DCC_SendInteractionEmbed, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendInteractionEmbed", params, "ddsb");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	EmbedId_t embedid = static_cast<EmbedId_t>(params[2]);
	Embed_t const& embed = EmbedManager::Get()->FindEmbed(embedid);
	if (!embed)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid embed id '{}'", embedid);
		return 0;
	}

	auto message = amx_GetCppString(amx, params[3]);
	if (message.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	bool ephemeral = static_cast<bool>(params[4]);

	interaction->SendEmbed(embedid, message, {}, ephemeral);
	EmbedManager::Get()->DeleteEmbed(embedid);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_SendInteractionMessage(DCC_Interaction:interaction, const message[] = "", bool:ephemeral = false);
AMX_DEFINE_NATIVE_IMPL(DCC_SendInteractionMessage, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendInteractionMessage", params, "dsb");

	CommandInteractionId_t id = params[1];
	CommandInteraction_t const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(id);
	if (!interaction)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid interaction id '{}'", id);
		return 0;
	}

	auto message = amx_GetCppString(amx, params[2]);
	if (message.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	bool ephemeral = static_cast<bool>(params[3]);

	interaction->SendInteractionMessage(message, {}, ephemeral);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_DeleteCommand(DCC_Command:command);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteCommand, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteCommand", params, "d");

	CommandId_t id = params[1];
	Command_t const& command = CommandManager::Get()->FindCommand(id);
	if (!command)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid command id '{}'", id);
		return 0;
	}

	command->DeleteFromDiscord();
	CommandManager::Get()->DeleteCommand(id);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

AMX_DEFINE_NATIVE_IMPL(DCC_AddCommandOption, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddCommandOption", params, "ssiii");
	const auto& name = amx_GetCppString(amx, params[1]);
	const auto& description = amx_GetCppString(amx, params[2]);
	const int type = static_cast<int>(params[3]);
	bool required = static_cast<bool>(params[4]);
	const cell parent_option_id = params[5];

	if (name.empty() || description.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "name/description must not be empty");
		return 0;
	}

	if (type < static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND) ||
		type > static_cast<int>(COMMAND_OPTION_TYPE::OPTION_ATTACHMENT))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid option type '{}'", type);
		return 0;
	}

	if (type == static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND) ||
		type == static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND_GROUP))
	{
		required = false;
	}

	CommandOption_t option = std::unique_ptr<CommandOption>(new CommandOption());
	option->SetType(static_cast<COMMAND_OPTION_TYPE>(type));
	option->SetName(name);
	option->SetDescription(description);
	option->SetRequired(required);

	cell id = g_NextCommandOptionId++;
	if (id == 0)
	{
		id = g_NextCommandOptionId++;
	}

	g_PendingCommandOptionIndex.emplace(id, option.get());

	if (parent_option_id != 0)
	{
		auto parent_it = g_PendingCommandOptionIndex.find(parent_option_id);
		if (parent_it == g_PendingCommandOptionIndex.end() || parent_it->second == nullptr)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid parent option '{}'", parent_option_id);
			g_PendingCommandOptionIndex.erase(id);
			return 0;
		}

		COMMAND_OPTION_TYPE parent_type = parent_it->second->GetType();
		if (parent_type == COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND_GROUP &&
			type != static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND))
		{
			Logger::Get()->LogNative(
				samplog_LogLevel::ERROR,
				"sub-command groups may only contain sub-commands");
			g_PendingCommandOptionIndex.erase(id);
			return 0;
		}

		if (parent_type == COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND &&
			(type == static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND) ||
				type == static_cast<int>(COMMAND_OPTION_TYPE::OPTION_SUB_COMMAND_GROUP)))
		{
			Logger::Get()->LogNative(
				samplog_LogLevel::ERROR,
				"sub-commands may not contain sub-commands or sub-command groups");
			g_PendingCommandOptionIndex.erase(id);
			return 0;
		}

		parent_it->second->AddOption(option->GetName(), option);
	}
	else
	{
		g_PendingCommandOptions.emplace(id, std::move(option));
	}

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", id);
	return id;
}

// native DCC_SetCommandPermission(DCC_Command:command, DCC_Role:role, bool:enable);
/*AMX_DECLARE_NATIVE(Native::DCC_SetCommandPermission)
{
	return 1;
}*/
// native DCC_Component:DCC_CreateButton(const text[], DCC_ButtonStyle:style, const custom_id[], const url[], bool:disabled, DCC_Emoji:emoji);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateButton, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateButton", params, "sdssdd");

	auto text = amx_GetCppString(amx, params[1]);
	auto style = static_cast<ButtonStyle>(params[2]);
	auto custom_id = amx_GetCppString(amx, params[3]);
	auto url = amx_GetCppString(amx, params[4]);
	auto disabled = params[5] != 0;
	auto emoji = static_cast<EmojiId_t>(params[6]);

	cell ret_val = ComponentManager::Get()->CreateButton(text, style, custom_id, url, disabled, emoji);

	// Validate eagerly so misconfiguration shows up here instead of as a
	// silent 400 once the message is sent. Validation only logs - the
	// component is still created so callers can patch and retry.
	auto const& comp = ComponentManager::Get()->FindComponent(ret_val);
	if (comp)
		(void)comp->Validate();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Component:DCC_CreateSelectMenu(DCC_ComponentType:type, const custom_id[], const placeholder[], min_values, max_values, bool:disabled);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateSelectMenu, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateSelectMenu", params, "dssddd");

	auto type = static_cast<ComponentType>(params[1]);
	auto custom_id = amx_GetCppString(amx, params[2]);
	auto placeholder = amx_GetCppString(amx, params[3]);
	auto min_values = static_cast<int>(params[4]);
	auto max_values = static_cast<int>(params[5]);
	auto disabled = params[6] != 0;

	cell ret_val = ComponentManager::Get()->CreateSelectMenu(type, custom_id, placeholder, min_values, max_values, disabled);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_AddSelectMenuOption(DCC_Component:menu, const label[], const value[], const description[], DCC_Emoji:emoji, bool:is_default);
AMX_DEFINE_NATIVE_IMPL(DCC_AddSelectMenuOption, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddSelectMenuOption", params, "dsssdd");

	auto menu = static_cast<ComponentId_t>(params[1]);
	auto label = amx_GetCppString(amx, params[2]);
	auto value = amx_GetCppString(amx, params[3]);
	auto description = amx_GetCppString(amx, params[4]);
	auto emoji = static_cast<EmojiId_t>(params[5]);
	auto is_default = params[6] != 0;

	cell ret_val = ComponentManager::Get()->AddSelectMenuOption(menu, label, value, description, emoji, is_default) ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Component:DCC_CreateTextInput(const custom_id[], DCC_TextInputStyle:style, const label[], min_length = -1, max_length = -1, bool:required = true, const value[] = "", const placeholder[] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_CreateTextInput, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateTextInput", params, "sdsdddss");

	auto custom_id  = amx_GetCppString(amx, params[1]);
	auto style      = static_cast<TextInputStyle>(params[2]);
	auto label      = amx_GetCppString(amx, params[3]);
	auto min_length = static_cast<int>(params[4]);
	auto max_length = static_cast<int>(params[5]);
	auto required   = params[6] != 0;
	auto value      = amx_GetCppString(amx, params[7]);
	auto placeholder= amx_GetCppString(amx, params[8]);

	cell ret_val = ComponentManager::Get()->CreateTextInput(
		custom_id, style, label, min_length, max_length, required, value, placeholder);

	auto const& comp = ComponentManager::Get()->FindComponent(ret_val);
	if (comp)
		(void)comp->Validate();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Component:DCC_CreateFileUpload(const custom_id[], min_values = 1, max_values = 1, bool:required = true);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateFileUpload, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateFileUpload", params, "sddd");

	auto custom_id = amx_GetCppString(amx, params[1]);
	auto min_v     = static_cast<int>(params[2]);
	auto max_v     = static_cast<int>(params[3]);
	auto required  = params[4] != 0;

	cell ret_val = ComponentManager::Get()->CreateFileUpload(custom_id, min_v, max_v, required);

	auto const& comp = ComponentManager::Get()->FindComponent(ret_val);
	if (comp)
		(void)comp->Validate();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_ActionRow:DCC_CreateActionRow();
AMX_DEFINE_NATIVE_IMPL(DCC_CreateActionRow, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateActionRow", params);

	cell ret_val = ComponentManager::Get()->CreateActionRow();

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_AddComponentToActionRow(DCC_ActionRow:row, DCC_Component:component);
AMX_DEFINE_NATIVE_IMPL(DCC_AddComponentToActionRow, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddComponentToActionRow", params, "dd");

	auto row = static_cast<ActionRowId_t>(params[1]);
	auto comp = static_cast<ComponentId_t>(params[2]);

	cell ret_val = ComponentManager::Get()->AddComponentToActionRow(row, comp) ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_Modal:DCC_CreateModal(const title[], const custom_id[]);
AMX_DEFINE_NATIVE_IMPL(DCC_CreateModal, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateModal", params, "ss");

	auto title = amx_GetCppString(amx, params[1]);
	auto custom_id = amx_GetCppString(amx, params[2]);

	cell ret_val = ModalManager::Get()->CreateModal(title, custom_id);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_AddModalInput(DCC_Modal:modal, const custom_id[], DCC_TextInputStyle:style, const label[], min_length, max_length, bool:required, const value[], const placeholder[]);
AMX_DEFINE_NATIVE_IMPL(DCC_AddModalInput, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddModalInput", params, "dsdsdddss");

	auto modal = static_cast<ModalId_t>(params[1]);
	auto custom_id = amx_GetCppString(amx, params[2]);
	auto style = static_cast<TextInputStyle>(params[3]);
	auto label = amx_GetCppString(amx, params[4]);
	auto min_length = static_cast<int>(params[5]);
	auto max_length = static_cast<int>(params[6]);
	auto required = params[7] != 0;
	auto value = amx_GetCppString(amx, params[8]);
	auto placeholder = amx_GetCppString(amx, params[9]);

	cell ret_val = ModalManager::Get()->AddModalInput(modal, custom_id, style, label, min_length, max_length, required, value, placeholder) ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_AddModalComponent(DCC_Modal:modal, DCC_Component:component, const label[] = "", const description[] = "");
//
// Adds any input-style component (text input, select menu, file upload) to a
// modal. The `label` / `description` arguments only apply to non-text-input
// components - they are surfaced as the visible Label wrapper text. Pass empty
// strings to keep the historic Action Row layout (text inputs only).
AMX_DEFINE_NATIVE_IMPL(DCC_AddModalComponent, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddModalComponent", params, "ddss");

	auto modal     = static_cast<ModalId_t>(params[1]);
	auto component = static_cast<ComponentId_t>(params[2]);
	auto label     = amx_GetCppString(amx, params[3]);
	auto description = amx_GetCppString(amx, params[4]);

	cell ret_val = ModalManager::Get()->AddModalComponent(modal, component,
		std::move(label), std::move(description)) ? 1 : 0;

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '{}'", ret_val);
	return ret_val;
}

// native DCC_SendInteractionModal(DCC_Interaction:interaction, DCC_Modal:modal);
AMX_DEFINE_NATIVE_IMPL(DCC_SendInteractionModal, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendInteractionModal", params, "dd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto modalid = static_cast<ModalId_t>(params[2]);

	auto const& modal = ModalManager::Get()->FindModal(modalid);
	if (!modal)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"invalid modal id '{}'", modalid);
		return 0;
	}
	if (!modal->Validate())
		return 0;

	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (interaction)
	{
		interaction->SendModal(modalid);
		return 1;
	}

	Logger::Get()->LogNative(samplog_LogLevel::ERROR,
		"invalid interaction id '{}'", interactionid);
	return 0;
}

// native DCC_SendChannelMessageEx(DCC_Channel:channel, const message[], DCC_Embed:embed, DCC_ActionRow:rows[], rows_size, const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendChannelMessageEx, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendChannelMessageEx", params, "dsdadss");

	auto channelid = static_cast<ChannelId_t>(params[1]);
	auto const& channel = ChannelManager::Get()->FindChannel(channelid);
	if (!channel)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "invalid channel id '{}'", channelid);
		return 0;
	}

	auto message = amx_GetCppString(amx, params[2]);
	if (message.length() > 2000)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"message must be shorter than 2000 characters");
		return 0;
	}

	auto embedid = static_cast<EmbedId_t>(params[3]);

	cell* rows_ptr = nullptr;
	amx_GetAddr(amx, params[4], &rows_ptr);
	int rows_size = static_cast<int>(params[5]);

	std::vector<ActionRowId_t> rows;
	if (rows_ptr && rows_size > 0)
	{
		if (rows_size > 5)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"a message can only carry up to 5 action rows, got {}", rows_size);
			return 0;
		}

		for (int i = 0; i < rows_size; ++i)
		{
			ActionRowId_t row_id = static_cast<ActionRowId_t>(rows_ptr[i]);
			auto const& row = ComponentManager::Get()->FindActionRow(row_id);
			if (!row)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"invalid action row id '{}' at index {}", row_id, i);
				return 0;
			}
			if (!row->Validate())
			{
				// Validate() already logs the precise reason. Refuse to send so
				// the caller can fix the payload instead of guessing why their
				// button never appeared.
				return 0;
			}
			rows.push_back(row_id);
		}
	}

	auto cb_name   = amx_GetCppString(amx, params[6]);
	auto cb_format = amx_GetCppString(amx, params[7]);

	pawn_cb::Error cb_error;
	auto cb = pawn_cb::Callback::Prepare(amx, cb_name.c_str(), cb_format.c_str(),
		params, 8, cb_error);
	if (cb_error && cb_error.get() != pawn_cb::Error::Type::EMPTY_NAME)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "could not prepare callback");
		return 0;
	}

	channel->SendMessage(std::move(message), std::move(cb), embedid, rows);

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// native DCC_GetInteractionMenuValue(DCC_Interaction:interaction, offset, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionMenuValue, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionMenuValue", params, "ddrd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	auto const& data = interaction->GetInteractionData();
	auto const data_it = data.find("data");
	if (data_it == data.end() || !data_it->is_object())
		return 0;
	auto const values_it = data_it->find("values");
	if (values_it == data_it->end() || !values_it->is_array())
		return 0;

	auto const& values = *values_it;
	int offset = static_cast<int>(params[2]);
	if (offset < 0 || offset >= static_cast<int>(values.size())
		|| !values[offset].is_string())
		return 0;

	return amx_SetCppString(amx, params[3], values[offset].get<std::string>(), ClampDestSize(params[4])) == AMX_ERR_NONE;
}

// native DCC_GetInteractionMenuCount(DCC_Interaction:interaction, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionMenuCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionMenuCount", params, "dr");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	auto const& data = interaction->GetInteractionData();
	auto const data_it = data.find("data");
	if (data_it == data.end() || !data_it->is_object())
		return 0;
	auto const values_it = data_it->find("values");
	if (values_it == data_it->end() || !values_it->is_array())
		return 0;

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE || dest == nullptr)
		return 0;

	*dest = static_cast<cell>(values_it->size());
	return 1;
}

// native DCC_GetModalInputValue(DCC_Interaction:interaction, const custom_id[], dest[], max_size = sizeof dest);
//
// Walks the modal submission payload looking for a component matching
// `custom_id`. Supports both the V1 layout (Action Row > Text Input) and the
// V2 layout (Label > component) so it keeps working when the modal also hosts
// selects or file uploads.
namespace
{
	// Returns a pointer to the first component within the modal submission
	// whose custom_id matches `target`, or nullptr if no match was found.
	json const* FindModalSubmissionComponent(json const& data, std::string const& target)
	{
		auto data_it = data.find("data");
		if (data_it == data.end())
			return nullptr;

		auto comps_it = data_it->find("components");
		if (comps_it == data_it->end() || !comps_it->is_array())
			return nullptr;

		// Recursively walk component trees: action rows expose `components[]`
		// while label wrappers expose either `component` (singular) or
		// `components[]` depending on the API revision in flight.
		std::function<json const*(json const&)> walk = [&](json const& node) -> json const* {
			auto cid_it = node.find("custom_id");
			if (cid_it != node.end() && cid_it->is_string()
				&& cid_it->get<std::string>() == target)
			{
				return &node;
			}

			auto inner_arr = node.find("components");
			if (inner_arr != node.end() && inner_arr->is_array())
			{
				for (auto const& child : *inner_arr)
				{
					if (auto* hit = walk(child))
						return hit;
				}
			}

			auto inner_one = node.find("component");
			if (inner_one != node.end() && inner_one->is_object())
			{
				if (auto* hit = walk(*inner_one))
					return hit;
			}

			return nullptr;
		};

		for (auto const& row : *comps_it)
		{
			if (auto* hit = walk(row))
				return hit;
		}
		return nullptr;
	}
}

AMX_DEFINE_NATIVE_IMPL(DCC_GetModalInputValue, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalInputValue", params, "dsrd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);

	json const* hit = FindModalSubmissionComponent(interaction->GetInteractionData(), custom_id);
	if (!hit)
		return 0;

	auto val_it = hit->find("value");
	if (val_it == hit->end() || !val_it->is_string())
		return 0;

	return amx_SetCppString(amx, params[3], val_it->get<std::string>(), ClampDestSize(params[4])) == AMX_ERR_NONE;
}

// native DCC_GetModalSelectCount(DCC_Interaction:interaction, const custom_id[], &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetModalSelectCount, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalSelectCount", params, "dsr");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);
	json const* hit = FindModalSubmissionComponent(interaction->GetInteractionData(), custom_id);
	if (!hit)
		return 0;

	auto values = hit->find("values");
	if (values == hit->end() || !values->is_array())
		return 0;

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
		return 0;

	*dest = static_cast<cell>(values->size());
	return 1;
}

// native DCC_GetModalSelectValue(DCC_Interaction:interaction, const custom_id[], offset, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetModalSelectValue, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalSelectValue", params, "dsdrd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);
	int offset = static_cast<int>(params[3]);

	json const* hit = FindModalSubmissionComponent(interaction->GetInteractionData(), custom_id);
	if (!hit)
		return 0;

	auto values = hit->find("values");
	if (values == hit->end() || !values->is_array())
		return 0;
	if (offset < 0 || offset >= static_cast<int>(values->size())
		|| !(*values)[offset].is_string())
		return 0;

	return amx_SetCppString(amx, params[4],
		(*values)[offset].get<std::string>(), ClampDestSize(params[5])) == AMX_ERR_NONE;
}

// native DCC_GetModalAttachmentCount(DCC_Interaction:interaction, const custom_id[], &count);
//
// Returns the number of attachments that were uploaded for the file-upload
// component identified by `custom_id`.
AMX_DEFINE_NATIVE_IMPL(DCC_GetModalAttachmentCount, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalAttachmentCount", params, "dsr");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);
	json const* hit = FindModalSubmissionComponent(interaction->GetInteractionData(), custom_id);
	if (!hit)
		return 0;

	// File upload submissions carry a `values` array of attachment ids and
	// the resolved attachments live under `data.resolved.attachments`.
	auto values = hit->find("values");
	if (values == hit->end() || !values->is_array())
		return 0;

	cell* dest = nullptr;
	if (amx_GetAddr(amx, params[3], &dest) != AMX_ERR_NONE || dest == nullptr)
		return 0;

	*dest = static_cast<cell>(values->size());
	return 1;
}

namespace
{
	// Looks up the attachment object referenced by the `offset`-th value of
	// the file-upload component identified by `custom_id`. Returns nullptr if
	// any step of the lookup fails.
	json const* FindModalAttachment(json const& data, std::string const& custom_id, int offset)
	{
		json const* hit = FindModalSubmissionComponent(data, custom_id);
		if (!hit)
			return nullptr;

		auto values = hit->find("values");
		if (values == hit->end() || !values->is_array())
			return nullptr;
		if (offset < 0 || offset >= static_cast<int>(values->size())
			|| !(*values)[offset].is_string())
			return nullptr;

		std::string id = (*values)[offset].get<std::string>();

		auto data_it = data.find("data");
		if (data_it == data.end())
			return nullptr;
		auto resolved = data_it->find("resolved");
		if (resolved == data_it->end())
			return nullptr;
		auto attachments = resolved->find("attachments");
		if (attachments == resolved->end() || !attachments->is_object())
			return nullptr;

		auto att_it = attachments->find(id);
		if (att_it == attachments->end() || !att_it->is_object())
			return nullptr;

		return &(*att_it);
	}
}

// native DCC_GetModalAttachmentId(DCC_Interaction:interaction, const custom_id[], offset, dest[DCC_ID_SIZE], max_size = DCC_ID_SIZE);
AMX_DEFINE_NATIVE_IMPL(DCC_GetModalAttachmentId, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalAttachmentId", params, "dsdrd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);
	int offset = static_cast<int>(params[3]);

	json const* att = FindModalAttachment(interaction->GetInteractionData(), custom_id, offset);
	if (!att)
		return 0;

	auto id_it = att->find("id");
	if (id_it == att->end() || !id_it->is_string())
		return 0;

	return amx_SetCppString(amx, params[4],
		id_it->get<std::string>(), ClampDestSize(params[5])) == AMX_ERR_NONE;
}

// native DCC_GetModalAttachmentUrl(DCC_Interaction:interaction, const custom_id[], offset, dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetModalAttachmentUrl, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetModalAttachmentUrl", params, "dsdrd");

	auto interactionid = static_cast<CommandInteractionId_t>(params[1]);
	auto const& interaction = CommandInteractionManager::Get()->FindCommandInteraction(interactionid);
	if (!interaction)
		return 0;

	std::string custom_id = amx_GetCppString(amx, params[2]);
	int offset = static_cast<int>(params[3]);

	json const* att = FindModalAttachment(interaction->GetInteractionData(), custom_id, offset);
	if (!att)
		return 0;

	auto url_it = att->find("url");
	if (url_it == att->end() || !url_it->is_string())
		return 0;

	return amx_SetCppString(amx, params[4],
		url_it->get<std::string>(), ClampDestSize(params[5])) == AMX_ERR_NONE;
}

// ---------------------------------------------------------------------------
// Generic REST foundation (phase 2) + JSON helpers.
//
// DCC_SendRestRequest / DCC_SendRestRequestEx / DCC_UploadRestFile are the
// escape hatch for every Discord API v10 route without a dedicated native.
// The Pawn callback is invoked on the main thread (via PawnDispatcher) as
//     public Callback(status, const body[], <format arguments...>)
// i.e. (status, body) are prepended to the caller's format arguments.
//
// pawn_cb::Callback has no API to prepend parameters to a prepared
// callback (its Param list is private and immutable after Prepare), so
// this is implemented entirely here:
//   1. At native-call time the user callback is validated with the normal
//      Callback::Prepare(amx, name, format, params, offset, error) and
//      the format arguments are snapshotted into RestUserArg values
//      (cells / strings / arrays; 'r' references are rejected because a
//      raw cell* into the AMX data segment cannot be held safely across
//      the asynchronous request).
//   2. When the HTTP response arrives it is dispatched to the main
//      thread, where the arguments are materialised in AMX heap memory
//      (amx_Allot) and a synthetic Callback is Prepared with format
//      "is" + user_format over a fabricated params array. Prepare copies
//      every value, so the allotment is released before Execute().
// Known limitation versus a prepared-at-request Callback: the generation
// check in Execute() then covers the registration alive at response
// time. If the script unloaded, pawn_cb::IsValidAmx drops the callback;
// if a new script reused the same AMX address in the meantime (ABA) and
// implements the same public, it receives the callback with the
// snapshotted arguments. No dangling pointers are involved. The clean
// long-term fix is a prepend/prefix API in Callback.hpp.
// ---------------------------------------------------------------------------
namespace
{
	constexpr std::size_t kRestMaxResponseBody = 64 * 1024;
	constexpr std::size_t kRestMaxRequestBody = 1024 * 1024;
	constexpr std::size_t kRestMaxUploadSize = 25 * 1024 * 1024;
	constexpr std::size_t kRestMaxPathLength = 2048;
	constexpr std::size_t kRestMaxAuditReasonLength = 512;
	constexpr std::size_t kRestMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kRestMaxFormatLength = 64;
	constexpr std::size_t kJsonMaxInputLength = 1024 * 1024;
	constexpr std::size_t kJsonMaxPathLength = 512;
	constexpr std::size_t kJsonMaxPathDepth = 64;

	struct RestUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct RestCallback
	{
		AMX *amx = nullptr;
		std::string name;
		std::string format;
		// One entry per format character, in order. An 'a' entry holds
		// the array copy; the following 'd'/'i' entry holds its size,
		// exactly as Callback::Prepare consumes them.
		std::vector<RestUserArg> args;
	};
	using RestCallback_t = std::shared_ptr<RestCallback>;

	bool HasControlChars(std::string const &text)
	{
		for (unsigned char const c : text)
		{
			if (c < 0x20 || c == 0x7F)
				return true;
		}
		return false;
	}

	bool NormalizeRestMethod(std::string &method, const char *native_name)
	{
		for (char &c : method)
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		if (method == "GET" || method == "POST" || method == "PUT"
			|| method == "PATCH" || method == "DELETE")
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: invalid HTTP method '{}' (expected GET/POST/PUT/PATCH/DELETE)",
			native_name, method);
		return false;
	}

	// Path relative to the API v10 base: "/channels/{id}/messages".
	// A leading "/api/v10" is stripped so both spellings work; anything
	// that could escape the API base or inject into the request line
	// (absolute URLs, "//host", backslashes, fragments, whitespace or
	// control characters, ".." segments) is rejected.
	bool ValidateRestPath(std::string &path, const char *native_name)
	{
		static const std::string kApiPrefix = "/api/v10";
		if (path.compare(0, kApiPrefix.size(), kApiPrefix) == 0
			&& (path.size() == kApiPrefix.size()
				|| path[kApiPrefix.size()] == '/'
				|| path[kApiPrefix.size()] == '?'))
		{
			path = path.substr(kApiPrefix.size());
			if (path.empty() || path[0] == '?')
				path = "/" + path;
		}
		bool const ok = !path.empty()
			&& path.size() <= kRestMaxPathLength
			&& path[0] == '/'
			&& path.compare(0, 2, "//") != 0
			&& path.compare(0, 5, "/api/") != 0
			&& path.find('\\') == std::string::npos
			&& path.find('#') == std::string::npos
			&& path.find(' ') == std::string::npos
			&& !HasControlChars(path)
			&& path.find("/../") == std::string::npos
			&& path.compare(path.size() >= 3 ? path.size() - 3 : 0,
				std::string::npos, "/..") != 0;
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid API path '{}' (expected a path relative to "
				"API v10, e.g. \"/channels/{{id}}/messages\")",
				native_name, utils::TruncateForLog(path, 128));
			return false;
		}
		return true;
	}

	bool ValidateRestJsonBody(std::string const &body,
		const char *native_name, const char *what)
	{
		if (body.empty())
			return true;
		if (body.size() > kRestMaxRequestBody)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is {} bytes, maximum is {}",
				native_name, what, body.size(), kRestMaxRequestBody);
			return false;
		}
		if (utils::ParseJsonSafe(body).is_discarded())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is not valid JSON", native_name, what);
			return false;
		}
		return true;
	}

	bool ValidateAuditReason(std::string const &audit_reason,
		const char *native_name)
	{
		if (audit_reason.size() <= kRestMaxAuditReasonLength
			&& !HasControlChars(audit_reason))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: audit reason must be at most {} characters without "
			"control characters", native_name, kRestMaxAuditReasonLength);
		return false;
	}

	// Validate + snapshot the user callback. An empty name means
	// fire-and-forget (out stays nullptr, returns true).
	bool PrepareRestCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, RestCallback_t &out)
	{
		out = nullptr;
		if (cb_name.empty())
			return true;
		if (cb_format.size() > kRestMaxFormatLength)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: callback format is too long (maximum {} specifiers)",
				native_name, kRestMaxFormatLength);
			return false;
		}
		if (cb_format.find('r') != std::string::npos)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: 'r' (reference) is not supported in REST callback "
				"formats; pass the value with 'd'/'i'/'f'/'b' instead",
				native_name);
			return false;
		}

		// Full validation (public exists, format/count/array sizes sane)
		// through the same code path as every other callback native.
		pawn_cb::Error cb_error;
		auto validated = pawn_cb::Callback::Prepare(amx, cb_name.c_str(),
			cb_format.c_str(), params, param_offset, cb_error);
		if (cb_error || !validated)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: could not prepare callback '{}'",
				native_name, cb_name);
			return false;
		}

		auto cb = std::make_shared<RestCallback>();
		cb->amx = amx;
		cb->name = cb_name;
		cb->format = cb_format;
		cb->args.reserve(cb_format.size());

		for (std::size_t i = 0; i < cb_format.size(); ++i)
		{
			cell const param = params[param_offset + static_cast<cell>(i)];
			RestUserArg arg;
			switch (cb_format[i])
			{
			case 'd':
			case 'i':
			case 'f':
			case 'b':
			{
				cell *address = nullptr;
				if (amx_GetAddr(amx, param, &address) != AMX_ERR_NONE
					|| address == nullptr)
					return false;
				arg.kind = RestUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = RestUserArg::Kind::String;
				arg.string_value = amx_GetCppString(amx, param);
				if (arg.string_value.size() > kRestMaxCallbackStringArg)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: callback string argument is too long "
						"(maximum {} characters)",
						native_name, kRestMaxCallbackStringArg);
					return false;
				}
				break;
			case 'a':
			{
				// Prepare() already verified the next specifier is the
				// 'd'/'i' size and that it is within 1..2^20.
				cell *array_address = nullptr;
				cell *size_address = nullptr;
				if (i + 1 >= cb_format.size()
					|| amx_GetAddr(amx, param, &array_address) != AMX_ERR_NONE
					|| array_address == nullptr
					|| amx_GetAddr(amx,
						params[param_offset + static_cast<cell>(i) + 1],
						&size_address) != AMX_ERR_NONE
					|| size_address == nullptr
					|| *size_address <= 0 || *size_address > (1 << 20))
					return false;
				arg.kind = RestUserArg::Kind::Array;
				arg.array_value.assign(array_address,
					array_address + *size_address);
				break;
			}
			default:
				return false; // unreachable: Prepare() validated the format
			}
			cb->args.push_back(std::move(arg));
		}

		out = std::move(cb);
		return true;
	}

	// Main thread only. Builds (status, body, user-args...) and executes
	// the Pawn callback; see the design note at the top of this section.
	void DeliverRestCallback(RestCallback_t const &cb, unsigned int status,
		std::string body)
	{
		if (!cb)
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping REST callback '{}' for unloaded script",
					cb->name);
			return;
		}
		if (body.size() > kRestMaxResponseBody)
			body.resize(kRestMaxResponseBody);

		std::string const format = "is" + cb->format;

		// Materialise every argument in AMX heap memory. If the heap is
		// too small for the body (scripts need #pragma dynamic room for
		// large responses), halve the body and retry instead of losing
		// the callback entirely.
		cell allot_addr = -1;
		cell *phys = nullptr;
		std::vector<cell> fake_params;
		while (true)
		{
			std::size_t cells = 1 + body.size() + 1;
			for (auto const &arg : cb->args)
			{
				switch (arg.kind)
				{
				case RestUserArg::Kind::Cell:
					cells += 1;
					break;
				case RestUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case RestUserArg::Kind::Array:
					cells += arg.array_value.size();
					break;
				}
			}
			if (cells <= static_cast<std::size_t>(
					std::numeric_limits<int>::max())
				&& amx_Allot(cb->amx, static_cast<int>(cells),
					&allot_addr, &phys) == AMX_ERR_NONE
				&& phys != nullptr)
				break;
			if (body.size() <= 1024)
			{
				static std::atomic<unsigned long long> s_Failed{0};
				if (ShouldLogSampled(s_Failed))
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"REST callback '{}': AMX heap too small for the "
						"callback arguments (consider #pragma dynamic)",
						cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"REST callback '{}': response body truncated to {} "
					"bytes to fit the AMX heap (consider #pragma dynamic)",
					cb->name, body.size());
		}

		fake_params.assign(format.size() + 1, 0);
		fake_params[0] = static_cast<cell>(format.size() * sizeof(cell));
		std::size_t cursor = 0;
		auto put_cell = [&](cell value) {
			phys[cursor] = value;
			return allot_addr
				+ static_cast<cell>(cursor++ * sizeof(cell));
		};
		auto put_string = [&](std::string const &value) {
			cell const addr = allot_addr
				+ static_cast<cell>(cursor * sizeof(cell));
			amx_SetString(phys + cursor, value.c_str(), 0, 0,
				value.size() + 1);
			cursor += value.size() + 1;
			return addr;
		};

		fake_params[1] = put_cell(static_cast<cell>(status));
		fake_params[2] = put_string(body);
		for (std::size_t i = 0; i < cb->args.size(); ++i)
		{
			auto const &arg = cb->args[i];
			switch (arg.kind)
			{
			case RestUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case RestUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case RestUserArg::Kind::Array:
			{
				cell const addr = allot_addr
					+ static_cast<cell>(cursor * sizeof(cell));
				for (cell const value : arg.array_value)
					phys[cursor++] = value;
				fake_params[3 + i] = addr;
				break;
			}
			}
		}

		pawn_cb::Error cb_error;
		auto prepared = pawn_cb::Callback::Prepare(cb->amx, cb->name.c_str(),
			format.c_str(), fake_params.data(), 1, cb_error);
		// Prepare() copied every value; the allotment can go now, which
		// also frees the heap for Execute()'s own string pushes.
		amx_Release(cb->amx, allot_addr);
		if (cb_error || !prepared)
		{
			static std::atomic<unsigned long long> s_Failed{0};
			if (ShouldLogSampled(s_Failed))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"REST callback '{}': could not prepare delivery",
					cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue delivery of a locally generated result (status 0) on the main
	// thread. Returns false when the dispatcher dropped it.
	bool DispatchRestResult(RestCallback_t const &cb, unsigned int status,
		std::string body)
	{
		bool const queued = PawnDispatcher::Get()->Dispatch(
			[cb, status, body = std::move(body)]() mutable {
				DeliverRestCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"REST callback '{}': dispatcher queue full/stopped, "
				"result dropped", cb ? cb->name : std::string());
		return queued;
	}

	// HTTP-thread response handler: truncate, then hand over to the main
	// thread. Fire-and-forget requests only log non-2xx results.
	Http::ResponseCb_t MakeRestResponseCallback(RestCallback_t cb,
		std::string method, std::string path)
	{
		return [cb, method, path](Http::Response response) {
			if (!cb)
			{
				if (response.status / 100 != 2)
				{
					static std::atomic<unsigned long long> s_Failed{0};
					if (ShouldLogSampled(s_Failed))
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"REST {} {} failed: status {}",
							method, path, response.status);
				}
				return;
			}
			std::string body = std::move(response.body);
			std::size_t const nul = body.find('\0');
			if (nul != std::string::npos)
				body.resize(nul);
			if (body.size() > kRestMaxResponseBody)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"REST {} {}: response body truncated from {} to {} "
					"bytes for callback '{}'",
					method, path, body.size(), kRestMaxResponseBody,
					cb->name);
				body.resize(kRestMaxResponseBody);
			}
			DispatchRestResult(cb, response.status, std::move(body));
		};
	}

	cell SendRestRequestCommon(AMX *amx, cell *params,
		const char *native_name, std::string method, std::string path,
		std::string body, std::string audit_reason,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		if (!NormalizeRestMethod(method, native_name)
			|| !ValidateRestPath(path, native_name)
			|| !ValidateRestJsonBody(body, native_name, "body")
			|| !ValidateAuditReason(audit_reason, native_name))
			return 0;

		RestCallback_t cb;
		if (!PrepareRestCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		Network::Get()->Http().Request(method, path, body,
			MakeRestResponseCallback(cb, method, path), std::move(options));
		return 1;
	}

	bool ReadRestUploadFile(std::string const &file_path, std::string &data,
		const char *native_name)
	{
		std::ifstream in(file_path, std::ios::binary | std::ios::ate);
		if (!in)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: cannot open file '{}'", native_name, file_path);
			return false;
		}
		std::streamoff const size = in.tellg();
		if (size < 0
			|| static_cast<unsigned long long>(size) > kRestMaxUploadSize)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: file '{}' is {} bytes, maximum is {}",
				native_name, file_path,
				static_cast<long long>(size), kRestMaxUploadSize);
			return false;
		}
		data.assign(static_cast<std::size_t>(size), '\0');
		in.seekg(0, std::ios::beg);
		if (size > 0 && !in.read(&data[0], size))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: cannot read file '{}'", native_name, file_path);
			data.clear();
			return false;
		}
		return true;
	}
}

// native bool:DCC_SendRestRequest(const method[], const path[],
//     const body[] = "", const callback[] = "", const format[] = "",
//     {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendRestRequest, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendRestRequest", params, "sssss");

	cell const ret_val = SendRestRequestCommon(amx, params,
		"DCC_SendRestRequest",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]),
		std::string(),
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]),
		6);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG,
		"return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_SendRestRequestEx(const method[], const path[],
//     const body[], const audit_reason[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendRestRequestEx, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendRestRequestEx", params, "ssssss");

	cell const ret_val = SendRestRequestCommon(amx, params,
		"DCC_SendRestRequestEx",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]),
		7);
	Logger::Get()->LogNative(samplog_LogLevel::DEBUG,
		"return value: '{}'", ret_val);
	return ret_val;
}

// native bool:DCC_UploadRestFile(const method[], const path[],
//     const payload_json[], const file_path[], const filename[] = "",
//     const content_type[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_UploadRestFile, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UploadRestFile", params, "ssssssss");

	std::string method = amx_GetCppString(amx, params[1]);
	std::string path = amx_GetCppString(amx, params[2]);
	std::string payload_json = amx_GetCppString(amx, params[3]);
	std::string const file_path = amx_GetCppString(amx, params[4]);
	std::string filename = amx_GetCppString(amx, params[5]);
	std::string content_type = amx_GetCppString(amx, params[6]);
	std::string const cb_name = amx_GetCppString(amx, params[7]);
	std::string const cb_format = amx_GetCppString(amx, params[8]);

	if (!NormalizeRestMethod(method, "DCC_UploadRestFile")
		|| !ValidateRestPath(path, "DCC_UploadRestFile")
		|| !ValidateRestJsonBody(payload_json, "DCC_UploadRestFile",
			"payload_json"))
		return 0;
	if (file_path.empty() || HasControlChars(file_path))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_UploadRestFile: invalid file path");
		return 0;
	}
	if (filename.empty())
	{
		std::size_t const slash = file_path.find_last_of("/\\");
		filename = slash == std::string::npos
			? file_path : file_path.substr(slash + 1);
	}
	if (filename.empty() || filename.size() > 255
		|| filename.find_first_of("/\\\"") != std::string::npos
		|| HasControlChars(filename))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_UploadRestFile: invalid filename '{}'", filename);
		return 0;
	}
	if (content_type.empty())
		content_type = "application/octet-stream";
	if (content_type.size() > 128
		|| content_type.find_first_of("\"\\") != std::string::npos
		|| HasControlChars(content_type))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_UploadRestFile: invalid content type '{}'", content_type);
		return 0;
	}

	RestCallback_t cb;
	if (!PrepareRestCallback(amx, cb_name, cb_format, params, 9,
			"DCC_UploadRestFile", cb))
		return 0;

	// Read synchronously on the main thread (bounded by the 25 MiB cap);
	// a read failure is reported through the callback as status 0.
	std::string data;
	if (!ReadRestUploadFile(file_path, data, "DCC_UploadRestFile"))
	{
		if (!cb)
			return 0;
		return DispatchRestResult(cb, 0, std::string()) ? 1 : 0;
	}

	Http::MultipartPart part;
	part.name = "files[0]";
	part.filename = std::move(filename);
	part.content_type = std::move(content_type);
	part.data = std::move(data);
	std::vector<Http::MultipartPart> parts;
	parts.push_back(std::move(part));

	Http::RequestOptions options;
	Network::Get()->Http().RequestMultipart(method, path, payload_json,
		std::move(parts), MakeRestResponseCallback(cb, method, path),
		std::move(options));

	Logger::Get()->LogNative(samplog_LogLevel::DEBUG, "return value: '1'");
	return 1;
}

// ---------------------------------------------------------------------------
// JSON helpers: dot-notation paths ("author.username", "embeds.0.title",
// "" = root) over a JSON string, typically a REST response body. Types
// are strict (see discord-connector.inc); snowflakes stay strings.
// ---------------------------------------------------------------------------
namespace
{
	bool ParseJsonForNative(std::string const &text, json &out)
	{
		if (text.empty() || text.size() > kJsonMaxInputLength)
			return false;
		out = utils::ParseJsonSafe(text);
		return !out.is_discarded();
	}

	// Pointer into `root` (valid while root lives), or nullptr when the
	// path does not resolve: missing key, index out of range, a
	// non-numeric segment into an array, a segment into a scalar, or a
	// malformed path (empty segment, too long/deep).
	json const *ResolveJsonPath(json const &root, std::string const &path)
	{
		if (path.empty())
			return &root;
		if (path.size() > kJsonMaxPathLength)
			return nullptr;

		json const *current = &root;
		std::size_t depth = 0;
		std::size_t start = 0;
		while (start <= path.size())
		{
			std::size_t const dot = path.find('.', start);
			std::string const segment = path.substr(start,
				dot == std::string::npos ? std::string::npos : dot - start);
			if (segment.empty() || ++depth > kJsonMaxPathDepth)
				return nullptr;

			if (current->is_object())
			{
				auto const it = current->find(segment);
				if (it == current->end())
					return nullptr;
				current = &(*it);
			}
			else if (current->is_array())
			{
				unsigned long long index = 0;
				for (char const c : segment)
				{
					if (c < '0' || c > '9')
						return nullptr;
					index = index * 10
						+ static_cast<unsigned long long>(c - '0');
					if (index >= current->size())
						return nullptr;
				}
				current = &(*current)[static_cast<std::size_t>(index)];
			}
			else
			{
				return nullptr;
			}

			if (dot == std::string::npos)
				break;
			start = dot + 1;
		}
		return current;
	}

	// Shared tail of the string-out helpers: dest is cleared on failure
	// and the return is false when the value had to be truncated.
	cell WriteJsonDest(AMX *amx, cell dest_param, cell size_param,
		bool found, std::string const &value)
	{
		cell const size = ClampDestSize(size_param);
		if (size <= 0)
			return 0;
		if (!found)
		{
			amx_SetCppString(amx, dest_param, std::string(), size);
			return 0;
		}
		bool const fits = value.size() < static_cast<std::size_t>(size);
		bool const written = amx_SetCppString(amx, dest_param, value,
			size) == AMX_ERR_NONE;
		return (written && fits) ? 1 : 0;
	}
}

// native bool:DCC_JsonGetString(const json[], const path[], dest[],
//     size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonGetString, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonGetString", params, "ssrd");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));

	bool const found = value != nullptr && value->is_string();
	return WriteJsonDest(amx, params[3], params[4], found,
		found ? value->get<std::string>() : std::string());
}

// native DCC_JsonGetInt(const json[], const path[], default_value = 0);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonGetInt, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonGetInt", params, "ssd");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));
	if (value == nullptr)
		return params[3];

	// Unsigned first: is_number_integer() is also true for unsigned
	// values, and a snowflake-sized uint64 must yield the default
	// instead of wrapping into a cell.
	if (value->is_number_unsigned())
	{
		std::uint64_t const v = value->get<std::uint64_t>();
		return v <= static_cast<std::uint64_t>(
				std::numeric_limits<cell>::max())
			? static_cast<cell>(v) : params[3];
	}
	if (value->is_number_integer())
	{
		std::int64_t const v = value->get<std::int64_t>();
		return (v >= std::numeric_limits<cell>::min()
				&& v <= std::numeric_limits<cell>::max())
			? static_cast<cell>(v) : params[3];
	}
	return params[3];
}

// native Float:DCC_JsonGetFloat(const json[], const path[],
//     Float:default_value = 0.0);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonGetFloat, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonGetFloat", params, "ssd");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));
	if (value == nullptr || !value->is_number())
		return params[3]; // default, already a Float cell bit pattern

	double const v = value->get<double>();
	if (!std::isfinite(v)
		|| v > static_cast<double>(std::numeric_limits<float>::max())
		|| v < -static_cast<double>(std::numeric_limits<float>::max()))
		return params[3];
	float result = static_cast<float>(v);
	return amx_ftoc(result);
}

// native bool:DCC_JsonGetBool(const json[], const path[],
//     bool:default_value = false);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonGetBool, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonGetBool", params, "ssd");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));
	if (value == nullptr || !value->is_boolean())
		return params[3] != 0 ? 1 : 0;
	return value->get<bool>() ? 1 : 0;
}

// native bool:DCC_JsonHas(const json[], const path[]);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonHas, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonHas", params, "ss");

	json root;
	if (!ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		return 0;
	// True even when the value is JSON null: the path exists.
	return ResolveJsonPath(root, amx_GetCppString(amx, params[2]))
		!= nullptr ? 1 : 0;
}

// native DCC_JsonArraySize(const json[], const path[] = "");
AMX_DEFINE_NATIVE_IMPL(DCC_JsonArraySize, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonArraySize", params, "ss");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));
	if (value == nullptr || !value->is_array()
		|| value->size() > static_cast<std::size_t>(
			std::numeric_limits<cell>::max()))
		return -1;
	return static_cast<cell>(value->size());
}

// native bool:DCC_JsonGetRaw(const json[], const path[], dest[],
//     size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_JsonGetRaw, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JsonGetRaw", params, "ssrd");

	json root;
	json const *value = nullptr;
	if (ParseJsonForNative(amx_GetCppString(amx, params[1]), root))
		value = ResolveJsonPath(root, amx_GetCppString(amx, params[2]));

	std::string dumped;
	bool const found = value != nullptr
		&& utils::TryDumpJson(*value, dumped);
	return WriteJsonDest(amx, params[3], params[4], found, dumped);
}
