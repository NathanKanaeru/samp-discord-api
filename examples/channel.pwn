// Channel domain example (phase 2): threads, forum posts, permission
// overwrites, invites, stage instances, voice-channel status and bulk
// channel positions. Requires the channel.inc.txt fragment merged
// into discord-connector.inc (see src/inc/channel.inc.txt).
//
// Replace the placeholder snowflakes with ids from your guild. Every
// REST native answers through a (status, body[], ...) callback; the
// channel objects they return are already in the cache when the
// callback runs, so DCC_GetCreatedChannel() / DCC_FindChannelById()
// work inside it.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 65536

#define EXAMPLE_TEXT_CHANNEL_ID  "111111111111111111"
#define EXAMPLE_FORUM_CHANNEL_ID "222222222222222222"
#define EXAMPLE_STAGE_CHANNEL_ID "333333333333333333"
#define EXAMPLE_ROLE_ID          "444444444444444444"

main()
{
	print("Discord Connector - channel domain example");
}

public OnGameModeInit()
{
	// Fetch a channel that may not be cached yet (e.g. a thread or
	// forum channel created while the bot was offline).
	DCC_FetchChannel(EXAMPLE_TEXT_CHANNEL_ID, "OnChannelFetched", "i", 1);
	return 1;
}

forward OnChannelFetched(status, const body[], tag);
public OnChannelFetched(status, const body[], tag)
{
	printf("[channel] fetch tag=%d status=%d", tag, status);
	if (status / 100 != 2)
		return 1;

	new DCC_Channel:channel = DCC_GetCreatedChannel();
	new name[101], DCC_ChannelType:type;
	DCC_GetChannelName(channel, name);
	DCC_GetChannelType(channel, type);
	printf("[channel] cached '%s' (type %d)", name, _:type);

	// One PATCH with several fields; "" / -1 leaves a field unchanged.
	DCC_ModifyChannel(channel, .topic = "set from Pawn",
		.rate_limit_per_user = 5, .audit_reason = "example setup",
		.callback = "OnChannelModified");

	// Permission overwrite: allow VIEW_CHANNEL (1024) + SEND_MESSAGES
	// (2048) for a role, deny MENTION_EVERYONE (131072). Bitfields
	// travel as decimal strings because Pawn cells are 32-bit.
	DCC_PutChannelPermissionOverwrite(channel, EXAMPLE_ROLE_ID,
		DCC_OVERWRITE_ROLE, "3072", "131072", "example setup",
		"OnOverwriteSet");

	// Invite that never expires and can be used 10 times.
	DCC_CreateChannelInvite(channel, .max_age = 0, .max_uses = 10,
		.callback = "OnInviteCreated");

	// Public thread without a starter message.
	DCC_CreateThread(channel, "example thread", PUBLIC_THREAD,
		DCC_THREAD_ARCHIVE_1_DAY, .callback = "OnThreadCreated");

	// Typing indicator with a result callback.
	DCC_TriggerChannelTyping(channel, "OnTypingSent");
	return 1;
}

forward OnChannelModified(status, const body[]);
public OnChannelModified(status, const body[])
{
	printf("[channel] modify status=%d", status);
	return 1;
}

forward OnOverwriteSet(status, const body[]);
public OnOverwriteSet(status, const body[])
{
	printf("[channel] overwrite status=%d", status);
	return 1;
}

forward OnInviteCreated(status, const body[]);
public OnInviteCreated(status, const body[])
{
	new code[32];
	DCC_JsonGetString(body, "code", code);
	printf("[channel] invite status=%d code=%s", status, code);
	return 1;
}

forward OnThreadCreated(status, const body[]);
public OnThreadCreated(status, const body[])
{
	printf("[channel] thread create status=%d", status);
	if (status / 100 != 2)
		return 1;

	new DCC_Channel:thread = DCC_GetCreatedChannel();
	new parent_id[DCC_ID_SIZE];
	DCC_GetChannelParentId(thread, parent_id);
	printf("[channel] thread parent=%s", parent_id);

	// Threads are normal cached channels: send, join, archive.
	DCC_SendChannelMessage(thread, "hello from the example");
	DCC_JoinThread(thread, "OnThreadJoined");
	DCC_ListThreadMembers(thread, .limit = 100,
		.callback = "OnThreadMembers");
	return 1;
}

forward OnThreadJoined(status, const body[]);
public OnThreadJoined(status, const body[])
{
	printf("[channel] join thread status=%d", status);
	return 1;
}

forward OnThreadMembers(status, const body[]);
public OnThreadMembers(status, const body[])
{
	printf("[channel] thread members status=%d count=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnTypingSent(status, const body[]);
public OnTypingSent(status, const body[])
{
	printf("[channel] typing status=%d", status);
	return 1;
}

// Forum post + stage instance, driven from the gateway forwards so
// the example does not need the channels cached up front.
public DCC_OnChannelCreate(DCC_Channel:channel)
{
	new id[DCC_ID_SIZE];
	DCC_GetChannelId(channel, id);
	if (!strcmp(id, EXAMPLE_FORUM_CHANNEL_ID))
	{
		// applied_tags is a comma-separated list of forum tag ids.
		DCC_CreateForumThread(channel, "example forum post",
			"starter message content", .callback = "OnForumPostCreated");
		DCC_ListPublicArchivedThreads(channel, .limit = 25,
			.callback = "OnArchivedThreads");
	}
	else if (!strcmp(id, EXAMPLE_STAGE_CHANNEL_ID))
	{
		DCC_SetVoiceChannelStatus(channel, "example status",
			"OnVoiceStatusSet");
		DCC_CreateStageInstance(channel, "example stage topic",
			DCC_STAGE_PRIVACY_GUILD_ONLY,
			.callback = "OnStageCreated");
	}
	return 1;
}

forward OnForumPostCreated(status, const body[]);
public OnForumPostCreated(status, const body[])
{
	printf("[channel] forum post status=%d", status);
	return 1;
}

forward OnArchivedThreads(status, const body[]);
public OnArchivedThreads(status, const body[])
{
	// Body is {threads, members, has_more}; the threads are already
	// cached, DCC_JsonArraySize just reports how many came back.
	printf("[channel] archived status=%d threads=%d has_more=%d",
		status, DCC_JsonArraySize(body, "threads"),
		_:DCC_JsonGetBool(body, "has_more"));
	return 1;
}

forward OnVoiceStatusSet(status, const body[]);
public OnVoiceStatusSet(status, const body[])
{
	printf("[channel] voice status status=%d", status);
	return 1;
}

forward OnStageCreated(status, const body[]);
public OnStageCreated(status, const body[])
{
	printf("[channel] stage create status=%d", status);
	return 1;
}

// Bulk positions example (call from your own command/timer):
// "channel_id:position[:parent_id[:lock_permissions]]" entries.
stock ExampleReorderChannels(DCC_Guild:guild)
{
	new positions[128];
	format(positions, sizeof positions, "%s:0,%s:1",
		EXAMPLE_TEXT_CHANNEL_ID, EXAMPLE_FORUM_CHANNEL_ID);
	return DCC_ModifyGuildChannelPositions(guild, positions,
		"example reorder", "OnPositionsModified");
}

forward OnPositionsModified(status, const body[]);
public OnPositionsModified(status, const body[])
{
	printf("[channel] positions status=%d", status);
	return 1;
}

// Typed gateway forwards for threads and stage instances. The thread
// is in the channel cache while these run (for delete: until the
// forward returns).
public DCC_OnThreadCreate(DCC_Channel:thread)
{
	new name[101];
	DCC_GetChannelName(thread, name);
	printf("[channel] thread created: %s", name);
	return 1;
}

public DCC_OnThreadUpdate(DCC_Channel:thread)
{
	new bool:archived;
	DCC_IsChannelArchived(thread, archived);
	printf("[channel] thread updated, archived=%d", _:archived);
	return 1;
}

public DCC_OnThreadDelete(DCC_Channel:thread)
{
	new id[DCC_ID_SIZE];
	DCC_GetChannelId(thread, id);
	printf("[channel] thread deleted: %s", id);
	return 1;
}

public DCC_OnThreadListSync(DCC_Guild:guild, thread_count, member_count)
{
	printf("[channel] thread list sync: %d threads, %d members",
		thread_count, member_count);
	return 1;
}

public DCC_OnThreadMemberUpdate(DCC_Channel:thread, const user_id[], flags)
{
	printf("[channel] thread member %s flags=%d", user_id, flags);
	return 1;
}

public DCC_OnThreadMembersUpdate(DCC_Channel:thread, member_count,
	added_count, removed_count)
{
	printf("[channel] thread members: %d (+%d -%d)",
		member_count, added_count, removed_count);
	return 1;
}

public DCC_OnStageInstanceCreate(DCC_Channel:channel, const topic[],
	privacy_level)
{
	printf("[channel] stage started: %s (privacy %d)",
		topic, privacy_level);
	return 1;
}

public DCC_OnStageInstanceUpdate(DCC_Channel:channel, const topic[],
	privacy_level)
{
	printf("[channel] stage updated: %s (privacy %d)",
		topic, privacy_level);
	return 1;
}

public DCC_OnStageInstanceDelete(DCC_Channel:channel, const topic[],
	privacy_level)
{
	printf("[channel] stage ended: %s (privacy %d)", topic, privacy_level);
	return 1;
}

// ---- wave C2 examples (commented: they change real channels) ------
// Create a forum channel with tags, defaults and overwrites in one
// request; DCC_GetCreatedChannel() works inside the callback.
// DCC_CreateGuildChannelEx("111111111111111112",
//     "{\"name\":\"reports\",\"type\":15,"
//     "\"topic\":\"weekly reports\",\"rate_limit_per_user\":5,"
//     "\"default_sort_order\":1,\"default_forum_layout\":1,"
//     "\"default_reaction_emoji\":{\"emoji_name\":\"👍\"},"
//     "\"available_tags\":[{\"name\":\"weekly\"},"
//     "{\"name\":\"urgent\",\"moderated\":true}],"
//     "\"permission_overwrites\":[{\"id\":\"444444444444444444\","
//     "\"type\":0,\"allow\":\"3072\",\"deny\":\"0\"}]}",
//     "example setup", "OnChannelFetched", "i", 2);
// Create a voice channel with region + video quality, then PATCH
// rtc_region / video_quality_mode / permission_overwrites together
// (null rtc_region = automatic region again).
// DCC_CreateGuildChannelEx("111111111111111112",
//     "{\"name\":\"voice\",\"type\":2,\"bitrate\":96000,"
//     "\"user_limit\":10,\"rtc_region\":\"us-east\","
//     "\"video_quality_mode\":2}",
//     "example setup", "OnChannelFetched", "i", 3);
// DCC_ModifyChannelEx(EXAMPLE_TEXT_CHANNEL_ID,
//     "{\"rtc_region\":null,\"video_quality_mode\":1,"
//     "\"permission_overwrites\":[{\"id\":\"444444444444444444\","
//     "\"type\":0,\"allow\":\"1024\",\"deny\":\"2048\"}]}",
//     "example setup", "OnChannelModified");
// Computed permissions in a channel (body JSON, bitfield string).
// DCC_FetchChannelMemberPermissions(EXAMPLE_TEXT_CHANNEL_ID,
//     "555555555555555555", "OnChannelModified");
// DCC_FetchChannelRolePermissions(EXAMPLE_TEXT_CHANNEL_ID,
//     EXAMPLE_ROLE_ID, "OnChannelModified");
