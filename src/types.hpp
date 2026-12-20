#pragma once

#include <cstdint>
#include <string>
#include <memory>
#include "sdk.hpp"


// Discord snowflake as it travels on the wire (JSON string). Kept as-is for
// compatibility with every existing cache key / native getter; use
// SnowflakeValue_t + utils::ParseSnowflake when a numeric form is needed
// (audit-threading #15: string keys cost an allocation + compare per lookup).
using Snowflake_t = std::string;
using SnowflakeValue_t = std::uint64_t;
constexpr SnowflakeValue_t INVALID_SNOWFLAKE_VALUE = 0;

// All Pawn-side ids are plain `cell`; the aliases document intent but do not
// stop the compiler from mixing e.g. ChannelId_t and UserId_t
// (audit-threading #18). Strong typing would touch every manager/native and
// is deliberately not done here.
using Guild_t = std::unique_ptr<class Guild>;
using GuildId_t = cell;
constexpr GuildId_t INVALID_GUILD_ID = 0;

using User_t = std::unique_ptr<class User>;
using UserId_t = cell;
constexpr UserId_t INVALID_USER_ID = 0;

using Channel_t = std::unique_ptr<class Channel>;
using ChannelId_t = cell;
constexpr ChannelId_t INVALID_CHANNEL_ID = 0;

using Message_t = std::unique_ptr<class Message>;
using MessageId_t = cell;
constexpr MessageId_t INVALID_MESSAGE_ID = 0;

using Role_t = std::unique_ptr<class Role>;
using RoleId_t = cell;
constexpr RoleId_t INVALID_ROLE_ID = 0;

using Embed_t = std::unique_ptr<class Embed>;
using EmbedId_t = cell;
constexpr EmbedId_t INVALID_EMBED_ID = 0;

using Emoji_t = std::unique_ptr<class Emoji>;
using EmojiId_t = cell;
constexpr EmojiId_t INVALID_EMOJI_ID = 0;

using Command_t = std::unique_ptr<class Command>;
using CommandId_t = cell;
constexpr CommandId_t INVALID_COMMAND_ID = 0;

using CommandOption_t = std::unique_ptr<class CommandOption>;
using CommandOptionId_t = cell;
constexpr CommandOptionId_t INVALID_COMMAND_OPTION_ID = 0;

using CommandInteraction_t = std::unique_ptr<class CommandInteraction>;
using CommandInteractionId_t = cell;
constexpr CommandInteractionId_t INVALID_COMMAND_INTERACTION_ID = 0;

using CommandInteractionOption_t = std::unique_ptr<struct CommandInteractionOption>;

using Component_t = std::unique_ptr<class Component>;
using ComponentId_t = cell;
constexpr ComponentId_t INVALID_COMPONENT_ID = 0;

using ActionRow_t = std::unique_ptr<class ActionRow>;
using ActionRowId_t = cell;
constexpr ActionRowId_t INVALID_ACTION_ROW_ID = 0;

using Modal_t = std::unique_ptr<class Modal>;
using ModalId_t = cell;
constexpr ModalId_t INVALID_MODAL_ID = 0;


// ---------------------------------------------------------------------------
// Discord API enums, current values (additive mirrors).
//
// The live enums are Channel::Type (src/Channel.hpp, values 0-6 only) and
// COMMAND_OPTION_TYPE (src/Command.hpp, values 1-8 only), plus the Pawn-side
// DCC_ChannelType / DCC_CommandOptionType in discord-connector.inc.in. Those
// files belong to other slices; this header only provides the complete value
// sets so the owning slices can extend their enums without renumbering:
// every existing value below is identical to the one already in use.
// Discord values 7, 8 and 9 for channel type are unassigned upstream.
// ---------------------------------------------------------------------------
enum class DiscordChannelType : unsigned int
{
	GUILD_TEXT = 0,
	DM = 1,
	GUILD_VOICE = 2,
	GROUP_DM = 3,
	GUILD_CATEGORY = 4,
	GUILD_ANNOUNCEMENT = 5,
	GUILD_NEWS = 5, // pre-rename name, kept for source compatibility
	GUILD_STORE = 6, // removed by Discord; value kept so old data still maps
	ANNOUNCEMENT_THREAD = 10,
	PUBLIC_THREAD = 11,
	PRIVATE_THREAD = 12,
	GUILD_STAGE_VOICE = 13,
	GUILD_DIRECTORY = 14,
	GUILD_FORUM = 15,
	GUILD_MEDIA = 16
};

inline bool IsThreadChannelType(DiscordChannelType type)
{
	return type == DiscordChannelType::ANNOUNCEMENT_THREAD ||
		type == DiscordChannelType::PUBLIC_THREAD ||
		type == DiscordChannelType::PRIVATE_THREAD;
}

inline bool IsKnownChannelType(unsigned int value)
{
	switch (static_cast<DiscordChannelType>(value))
	{
	case DiscordChannelType::GUILD_TEXT:
	case DiscordChannelType::DM:
	case DiscordChannelType::GUILD_VOICE:
	case DiscordChannelType::GROUP_DM:
	case DiscordChannelType::GUILD_CATEGORY:
	case DiscordChannelType::GUILD_ANNOUNCEMENT:
	case DiscordChannelType::GUILD_STORE:
	case DiscordChannelType::ANNOUNCEMENT_THREAD:
	case DiscordChannelType::PUBLIC_THREAD:
	case DiscordChannelType::PRIVATE_THREAD:
	case DiscordChannelType::GUILD_STAGE_VOICE:
	case DiscordChannelType::GUILD_DIRECTORY:
	case DiscordChannelType::GUILD_FORUM:
	case DiscordChannelType::GUILD_MEDIA:
		return true;
	}
	return false;
}

// Application command option types 1-11. Names mirror COMMAND_OPTION_TYPE
// (src/Command.hpp) so extending that enum is a copy-paste of 9-11.
enum class DiscordCommandOptionType : int
{
	OPTION_SUB_COMMAND = 1,
	OPTION_SUB_COMMAND_GROUP = 2,
	OPTION_STRING = 3,
	OPTION_INTEGER = 4,
	OPTION_BOOLEAN = 5,
	OPTION_USER = 6,
	OPTION_CHANNEL = 7,
	OPTION_ROLE = 8,
	OPTION_MENTIONABLE = 9,
	OPTION_NUMBER = 10,
	OPTION_ATTACHMENT = 11
};

inline bool IsKnownCommandOptionType(int value)
{
	return value >= static_cast<int>(DiscordCommandOptionType::OPTION_SUB_COMMAND) &&
		value <= static_cast<int>(DiscordCommandOptionType::OPTION_ATTACHMENT);
}
