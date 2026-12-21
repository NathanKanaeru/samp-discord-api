// Member / role / user domain example (phase 2 typed surface).
// Requires the member.inc.txt fragment merged into
// discord-connector.inc and member_native_list registered.
//
// Replace the placeholder ids with real snowflakes. Every REST
// native below answers through a public callback as
//     public Callback(status, const body[], <format arguments...>)
// status is the HTTP status (0 = never sent), body the raw JSON.
// A native returning false means invalid arguments: nothing was
// queued and the callback will not run.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for large list/search bodies

#define EXAMPLE_GUILD_ID "111111111111111111"
#define EXAMPLE_USER_ID  "222222222222222222"
#define EXAMPLE_ROLE_ID  "333333333333333333"

main()
{
	print("Discord Connector - member/role/user example");
}

public OnGameModeInit()
{
	// Fetch one member (works even when not cached). The extra
	// format argument (playerid slot) is echoed back after body.
	DCC_FetchGuildMember(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
		"OnMemberFetched", "i", 0);

	// First page of members, then search by name prefix.
	DCC_ListGuildMembers(EXAMPLE_GUILD_ID, 100, "",
		"OnMemberList", "s", EXAMPLE_GUILD_ID);
	DCC_SearchGuildMembers(EXAMPLE_GUILD_ID, "far", 25,
		"OnMemberList", "s", EXAMPLE_GUILD_ID);

	// Modify: nickname + server mute + timeout in one PATCH.
	// Explicit JSON null clears a field, an absent key leaves it.
	DCC_ModifyGuildMember(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
		"{\"nick\":\"Farhan\",\"mute\":true,"
		"\"communication_disabled_until\":\"2026-12-22T12:00:00Z\"}",
		"rule violation", "OnMemberModified");

	// Lift the timeout again ("" clears it).
	// DCC_TimeoutGuildMember(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID, "",
	//     "appeal accepted", "OnMemberModified");

	// Kick / role add+remove by id, with audit-log reasons.
	// DCC_KickGuildMember(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
	//     "spam", "OnMemberModified");
	DCC_AddGuildMemberRoleById(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
		EXAMPLE_ROLE_ID, "promoted", "OnMemberModified");
	// DCC_RemoveGuildMemberRoleById(EXAMPLE_GUILD_ID,
	//     EXAMPLE_USER_ID, EXAMPLE_ROLE_ID, "demoted",
	//     "OnMemberModified");

	// The bot's own member object in a guild (nick/avatar/bio).
	DCC_ModifyCurrentGuildMember(EXAMPLE_GUILD_ID,
		"{\"nick\":\"Djava Bot\",\"bio\":\"SA-MP bridge\"}",
		"", "OnMemberModified");
	DCC_FetchCurrentUserGuildMember(EXAMPLE_GUILD_ID,
		"OnMemberFetched", "i", -1);

	// Roles: list, fetch, create with permissions, bulk positions,
	// per-role member counts.
	DCC_ListGuildRoles(EXAMPLE_GUILD_ID, "OnRoleList");
	DCC_FetchGuildRole(EXAMPLE_GUILD_ID, EXAMPLE_ROLE_ID,
		"OnRoleFetched");
	new perm_lo = DCC_PERMISSION_KICK_MEMBERS_LO
		| DCC_PERMISSION_MANAGE_MESSAGES_LO;
	new perm_hi = DCC_PERMISSION_KICK_MEMBERS_HI
		| DCC_PERMISSION_MANAGE_MESSAGES_HI
		| DCC_PERMISSION_MODERATE_MEMBERS_HI;
	new perm_str[24];
	DCC_PermissionsToString(perm_lo, perm_hi, perm_str);
	new options[256];
	format(options, sizeof options,
		"{\"name\":\"Moderator\",\"permissions\":\"%s\","
		"\"color\":3447003,\"hoist\":true,\"mentionable\":true}",
		perm_str);
	DCC_CreateGuildRoleEx(EXAMPLE_GUILD_ID, options,
		"setup", "OnRoleFetched");
	// DCC_ModifyGuildRole(EXAMPLE_GUILD_ID, EXAMPLE_ROLE_ID,
	//     "{\"color\":null,\"unicode_emoji\":\"\\u2694\"}",
	//     "", "OnRoleFetched");
	// DCC_ModifyGuildRolePositions(EXAMPLE_GUILD_ID,
	//     "[{\"id\":\"" EXAMPLE_ROLE_ID "\",\"position\":5}]",
	//     "reorder", "OnRoleList");
	DCC_GetGuildRoleMemberCounts(EXAMPLE_GUILD_ID, "OnRoleCounts");
	// DCC_DeleteGuildRoleById(EXAMPLE_GUILD_ID, EXAMPLE_ROLE_ID,
	//     "cleanup", "OnRoleCounts");

	// Users and the bot itself.
	DCC_FetchUser(EXAMPLE_USER_ID, "OnUserFetched");
	DCC_FetchCurrentUser("OnUserFetched");
	// DCC_ModifyCurrentUser("{\"username\":\"DjavaBot\"}",
	//     "OnUserFetched"); // heavily rate-limited by Discord
	DCC_ListCurrentUserGuilds(200, "", "", true, "OnGuildList");
	// DCC_LeaveGuild(EXAMPLE_GUILD_ID, "OnGuildList");

	// DM channel by user id (channel id comes back in the body and
	// the channel is cached before the callback runs).
	DCC_CreateDMChannel(EXAMPLE_USER_ID, "OnDMCreated");

	// Group DM needs the recipients' OAuth2 tokens (scope
	// gdm.join); adding a member to a guild likewise needs the
	// user's token (scope guilds.join). Placeholder only:
	// DCC_CreateGroupDMChannel("[\"token-a\",\"token-b\"]",
	//     "{\"" EXAMPLE_USER_ID "\":\"Farhan\"}", "OnDMCreated");
	// DCC_AddGuildMember(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
	//     "user-oauth-token", "{\"nick\":\"Farhan\"}", "invite",
	//     "OnMemberFetched", "i", 0);

	// CDN URLs are built locally, no request. format "" = auto
	// (an "a_" hash is animated and yields .gif), size must be a
	// power of two between 16 and 4096 (0 = default size). An
	// empty avatar hash yields the default avatar URL.
	new url[192];
	if (DCC_GetUserAvatarCdnUrl(EXAMPLE_USER_ID,
			"a_0123456789abcdef0123456789abcdef", "", "", 256, url))
		printf("[cdn] avatar: %s", url);
	if (DCC_GetDefaultAvatarCdnUrl(EXAMPLE_USER_ID, "", url))
		printf("[cdn] default avatar: %s", url);
	if (DCC_GetMemberAvatarCdnUrl(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID,
			"0123456789abcdef0123456789abcdef", "webp", 128, url))
		printf("[cdn] member avatar: %s", url);
	if (DCC_GetRoleIconCdnUrl(EXAMPLE_ROLE_ID,
			"0123456789abcdef0123456789abcdef", "", 64, url))
		printf("[cdn] role icon: %s", url);

	// Voice state of the bot / of one member.
	DCC_GetGuildVoiceState(EXAMPLE_GUILD_ID, "", "OnVoiceState");
	// DCC_ModifyGuildVoiceState(EXAMPLE_GUILD_ID, "",
	//     "{\"request_to_speak_timestamp\":"
	//     "\"2026-12-21T12:00:00Z\"}", "", "OnVoiceState");

	// Permission check on a decimal-string bitfield, e.g. the
	// "permissions" field of a role object from a body above.
	new role_perms[] = "1099511627775"; // bits 0..39
	if (DCC_PermissionHas(role_perms,
			DCC_PERMISSION_ADMINISTRATOR_LO,
			DCC_PERMISSION_ADMINISTRATOR_HI))
		print("role has ADMINISTRATOR");
	if (DCC_PermissionHasAny(role_perms,
			DCC_PERMISSION_BAN_MEMBERS_LO
				| DCC_PERMISSION_KICK_MEMBERS_LO,
			DCC_PERMISSION_BAN_MEMBERS_HI
				| DCC_PERMISSION_KICK_MEMBERS_HI))
		print("role can kick or ban");
	new lo, hi;
	DCC_PermissionsFromString(role_perms, lo, hi);
	printf("permissions lo=%d hi=%d", lo, hi);
	return 1;
}

forward OnMemberFetched(status, const body[], tag);
public OnMemberFetched(status, const body[], tag)
{
	new nick[64], username[64];
	DCC_JsonGetString(body, "nick", nick);
	DCC_JsonGetString(body, "user.username", username);
	printf("[member] tag=%d status=%d username=%s nick=%s",
		tag, status, username, nick);
	// The member/user cache was refreshed before this callback, so
	// handle-based getters already work here.
	new DCC_User:user = DCC_FindUserById(EXAMPLE_USER_ID);
	if (user != DCC_INVALID_USER)
	{
		new global_name[64], avatar[64];
		DCC_GetUserGlobalName(user, global_name);
		DCC_GetUserAvatar(user, avatar);
		printf("[member] cached global_name=%s avatar=%s",
			global_name, avatar);
		// Cached CDN URL (falls back to the default avatar) and
		// per-guild member fields.
		new url[192], joined_at[64];
		new DCC_Guild:guild = DCC_FindGuildById(EXAMPLE_GUILD_ID);
		if (DCC_GetCachedUserAvatarUrl(user, "", 128, url))
			printf("[member] avatar url=%s", url);
		if (guild != DCC_INVALID_GUILD
			&& DCC_GetGuildMemberJoinedAt(guild, user, joined_at))
		{
			new flags_lo, flags_hi;
			DCC_GetGuildMemberFlags(guild, user, flags_lo, flags_hi);
			if (!DCC_GetCachedMemberAvatarUrl(guild, user, "", 128,
					url))
				url = "(none)";
			printf("[member] joined_at=%s flags=%d guest=%d "
				"member_avatar=%s", joined_at, flags_lo,
				!!(flags_lo & DCC_MEMBER_FLAG_IS_GUEST), url);
		}
	}
	return 1;
}

forward OnMemberList(status, const body[], const guild_id[]);
public OnMemberList(status, const body[], const guild_id[])
{
	printf("[member] guild=%s status=%d members=%d",
		guild_id, status, DCC_JsonArraySize(body));
	return 1;
}

forward OnMemberModified(status, const body[]);
public OnMemberModified(status, const body[])
{
	printf("[member] modify status=%d", status);
	return 1;
}

forward OnRoleList(status, const body[]);
public OnRoleList(status, const body[])
{
	printf("[role] status=%d roles=%d", status,
		DCC_JsonArraySize(body));
	return 1;
}

forward OnRoleFetched(status, const body[]);
public OnRoleFetched(status, const body[])
{
	new name[64], perms[24];
	DCC_JsonGetString(body, "name", name);
	DCC_JsonGetString(body, "permissions", perms);
	printf("[role] status=%d name=%s permissions=%s moderate=%d",
		status, name, perms,
		_:DCC_PermissionHas(perms,
			DCC_PERMISSION_MODERATE_MEMBERS_LO,
			DCC_PERMISSION_MODERATE_MEMBERS_HI));
	return 1;
}

forward OnRoleCounts(status, const body[]);
public OnRoleCounts(status, const body[])
{
	new count = DCC_JsonGetInt(body, EXAMPLE_ROLE_ID);
	printf("[role] counts status=%d example role members=%d",
		status, count);
	return 1;
}

forward OnUserFetched(status, const body[]);
public OnUserFetched(status, const body[])
{
	new username[64];
	DCC_JsonGetString(body, "username", username);
	printf("[user] status=%d username=%s", status, username);
	return 1;
}

forward OnGuildList(status, const body[]);
public OnGuildList(status, const body[])
{
	printf("[user] guilds status=%d count=%d", status,
		DCC_JsonArraySize(body));
	return 1;
}

forward OnDMCreated(status, const body[]);
public OnDMCreated(status, const body[])
{
	new channel_id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", channel_id);
	printf("[dm] status=%d channel_id=%s", status, channel_id);
	return 1;
}

forward OnVoiceState(status, const body[]);
public OnVoiceState(status, const body[])
{
	printf("[voice] status=%d suppress=%d", status,
		_:DCC_JsonGetBool(body, "suppress"));
	return 1;
}

// Full voice state (the old DCC_OnGuildMemberVoiceUpdate still
// fires first with only the channel).
public DCC_OnVoiceStateUpdate(DCC_Guild:guild, DCC_User:user,
	DCC_Channel:channel, const guild_id[], const user_id[],
	const channel_id[], bool:mute, bool:deaf, bool:self_mute,
	bool:self_deaf, bool:self_stream, bool:self_video,
	bool:suppress, const request_to_speak_timestamp[],
	const session_id[])
{
	printf("[voice] guild=%s user=%s channel=%s mute=%d deaf=%d "
		"self_mute=%d self_deaf=%d stream=%d video=%d suppress=%d "
		"speak_ts=%s session=%s",
		guild_id, user_id, channel_id, _:mute, _:deaf, _:self_mute,
		_:self_deaf, _:self_stream, _:self_video, _:suppress,
		request_to_speak_timestamp, session_id);
	#pragma unused guild, user, channel
	return 1;
}

public DCC_OnPresenceUpdate(DCC_Guild:guild, DCC_User:user,
	const guild_id[], const user_id[], const status[],
	const activities_json[], const client_status_json[])
{
	printf("[presence] guild=%s user=%s status=%s activities=%s "
		"client=%s", guild_id, user_id, status, activities_json,
		client_status_json);
	#pragma unused guild, user
	return 1;
}

// ---- wave D2: full presence, member presence, shard ----
// Call from OnGameModeInit (or anywhere); the last presence
// set through any presence native is replayed after
// reconnect, so set it once.
stock ExampleFullPresence()
{
	// Rich presence with assets/party/buttons. Asset keys
	// belong to application_id; replace both with your
	// Discord application's id and uploaded asset names.
	DCC_SetBotActivityFull(DCC_ACTIVITY_PLAYING, "Los Santos",
		"In a session", "Ranked match", "", "", "", 0, 0,
		"map_los_santos", "Los Santos", "logo", "Djava",
		"party-1", 3, 8, "", "", "",
		"Join server", "https://example.com/join",
		"Website", "https://example.com",
		DCC_ACTIVITY_FLAG_INSTANCE, true,
		"111111111111111111", _:ONLINE);

	// Same thing as JSON (patch semantics: this only
	// changes the status, the activity above stays).
	DCC_SetBotPresenceJson("{\"status\":\"idle\"}");
	// Full JSON form; timestamps are unix milliseconds.
	// DCC_SetBotPresenceJson("{\"status\":\"online\",\"afk\":false,"
	//     "\"activities\":[{\"name\":\"Los Santos\",\"type\":0,"
	//     "\"details\":\"Ranked match\","
	//     "\"assets\":{\"large_image\":\"map_los_santos\"},"
	//     "\"party\":{\"id\":\"party-1\",\"size\":[3,8]},"
	//     "\"buttons\":[{\"label\":\"Join server\","
	//     "\"url\":\"https://example.com/join\"}]}]}");
	// Clear the activity again:
	// DCC_SetBotPresenceJson("{\"activities\":[]}");

	new shard_id, shard_count;
	if (DCC_GetShardInfo(shard_id, shard_count))
		printf("[gateway] shard %d of %d", shard_id, shard_count);
	return 1;
}

// Fires after DCC_OnGuildMembersChunk for the same chunk;
// the presence cache is already filled, so the getters
// answer here. Ask for presences with
// DCC_RequestGuildMembers(guild_id, "", 0, true, "nonce").
public DCC_OnGuildMembersChunkEx(const guild_id[],
	chunk_index, chunk_count, const nonce[], member_count,
	presence_count, not_found_count)
{
	printf("[chunk] guild=%s %d/%d nonce=%s members=%d "
		"presences=%d not_found=%d", guild_id, chunk_index,
		chunk_count, nonce, member_count, presence_count,
		not_found_count);
	new status[16];
	if (DCC_GetMemberPresenceStatus(guild_id, EXAMPLE_USER_ID,
			status))
		printf("[chunk] example user presence: %s", status);
	return 1;
}
