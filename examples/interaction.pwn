// Interaction / command domain (phase 2) example: application
// command REST + permissions, autocomplete, component update /
// defer, original response + followup, and a Components V2
// container answer.
//
// Replace the placeholder snowflakes with real ids. Every REST
// native reports through a callback of the form
//     public Callback(status, const body[], <format arguments...>)
// where status is the HTTP status (0 = never sent / local error)
// and body is the raw JSON response (read it with DCC_Json*).
// The natives return false immediately on invalid arguments; once
// they return true the callback fires exactly once.
//
// The pawn interaction id stays valid for 15 minutes after the
// forward that delivered it (command callback, DCC_OnInteraction,
// DCC_OnAutocomplete), so followups also work from timers and
// REST callbacks -- pass the id through the callback format.
// Application commands are auto-deferred before their callback
// by default, so they answer through
// DCC_EditOriginalInteractionResponse / followups. With
// server.cfg "discord_auto_defer_commands 0" (or
// DCC_SetAutoDeferCommands(false)) the callback instead owns the
// initial response and must send it within 3 seconds, e.g. an
// ephemeral DCC_CreateInteractionResponse type 4.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for REST response bodies

#define EXAMPLE_GUILD_ID   "123456789012345678"
#define EXAMPLE_COMMAND_ID "123456789012345679"
#define EXAMPLE_ROLE_ID    "123456789012345680"

main()
{
	print("Discord Connector - interaction domain example");
}

public OnGameModeInit()
{
	// List global commands, then one guild's commands with
	// localizations. Body = JSON array of command objects.
	DCC_FetchApplicationCommands("", false, "OnCommandsFetched",
		"s", "global");
	DCC_FetchApplicationCommands(EXAMPLE_GUILD_ID, true,
		"OnCommandsFetched", "s", "guild");

	// Create a chat-input command with an autocomplete option and
	// a user context-menu command, straight from JSON. (Binding a
	// Pawn callback still goes through DCC_CreateCommand; these
	// JSON natives manage the Discord side only.)
	DCC_CreateApplicationCommand(
		"{\"name\":\"city\",\"description\":\"Pick a city\","
		"\"type\":1,\"options\":[{\"type\":3,\"name\":\"name\","
		"\"description\":\"City name\",\"required\":true,"
		"\"autocomplete\":true}]}",
		EXAMPLE_GUILD_ID, "OnRestDone", "s", "create /city");
	DCC_CreateApplicationCommand(
		"{\"name\":\"Inspect user\",\"type\":2}",
		"", "OnRestDone", "s", "create Inspect user");

	// Fetch / edit / delete one command by snowflake.
	DCC_FetchApplicationCommand(EXAMPLE_COMMAND_ID,
		EXAMPLE_GUILD_ID, "OnRestDone", "s", "fetch command");
	DCC_EditApplicationCommand(EXAMPLE_COMMAND_ID,
		"{\"description\":\"Pick a city (edited)\"}",
		EXAMPLE_GUILD_ID, "OnRestDone", "s", "edit command");
	// DCC_DeleteApplicationCommand(EXAMPLE_COMMAND_ID,
	//     EXAMPLE_GUILD_ID, "OnRestDone", "s", "delete command");

	// Bulk overwrite replaces the WHOLE scope -- commands missing
	// from the array are deleted on Discord. Handle with care:
	// DCC_BulkOverwriteApplicationCommands(
	//     "[{\"name\":\"ping\",\"description\":\"Ping!\",\"type\":1}]",
	//     EXAMPLE_GUILD_ID, "OnRestDone", "s", "bulk overwrite");

	// Permissions: read all overwrites in the guild, read one
	// command's, then replace one command's (role allowed).
	// Edits may need the applications.commands.permissions.update
	// OAuth2 scope; a 403 still reaches the callback.
	DCC_FetchGuildCommandPermissions(EXAMPLE_GUILD_ID,
		"OnRestDone", "s", "guild permissions");
	DCC_FetchApplicationCommandPermissions(EXAMPLE_GUILD_ID,
		EXAMPLE_COMMAND_ID, "OnRestDone", "s", "command permissions");
	DCC_EditApplicationCommandPermissions(EXAMPLE_GUILD_ID,
		EXAMPLE_COMMAND_ID,
		"[{\"id\":\"" EXAMPLE_ROLE_ID "\",\"type\":1,"
		"\"permission\":true}]",
		"OnRestDone", "s", "edit permissions");
	// The documented form of the permission PUTs needs a user
	// OAuth2 token (scope
	// applications.commands.permissions.update) instead of the
	// bot token -- the *Ex twins take it as bearer_token. The
	// gamemode obtains/stores user tokens itself; never
	// hardcode one here.
	// new user_token[128] = "..."; // from your OAuth2 flow
	// DCC_ModifyApplicationCommandPermissionsEx(EXAMPLE_GUILD_ID,
	//     EXAMPLE_COMMAND_ID,
	//     "[{\"id\":\"" EXAMPLE_ROLE_ID "\",\"type\":1,"
	//     "\"permission\":true}]",
	//     user_token, "OnRestDone", "s", "edit permissions (bearer)");
	// DCC_ModifyGuildApplicationCommandPermissionsEx(
	//     EXAMPLE_GUILD_ID,
	//     "[{\"id\":\"" EXAMPLE_COMMAND_ID "\",\"permissions\":"
	//     "[{\"id\":\"" EXAMPLE_ROLE_ID "\",\"type\":1,"
	//     "\"permission\":true}]}]",
	//     user_token, "OnRestDone", "s", "bulk permissions (bearer)");
}

// Autocomplete for the /city name option: answer inside the
// forward, filtered by the partial input.
public DCC_OnAutocomplete(DCC_Interaction:interaction, DCC_User:user,
	const command_name[])
{
	#pragma unused user
	new path[64], value[128], DCC_CommandOptionType:type;
	if (!DCC_GetInteractionFocusedOption(interaction, path, value,
			type))
		return 1;

	// A real gamemode filters its own list by `value` here.
	// Typed builders produce one choice object each; splice
	// them into the array (at most 25 choices).
	new choice_a[128], choice_b[128], choice_c[128];
	DCC_BuildAutocompleteChoice("Los Santos", "ls",
		choice_a, sizeof choice_a);
	DCC_BuildAutocompleteChoice("San Fierro", "sf",
		choice_b, sizeof choice_b);
	DCC_BuildAutocompleteChoice("Las Venturas", "lv",
		choice_c, sizeof choice_c);
	new choices[512];
	format(choices, sizeof choices, "[%s,%s,%s]",
		choice_a, choice_b, choice_c);
	DCC_SendInteractionAutocomplete(interaction, choices,
		"OnRestDone", "s", "autocomplete");
	return 1;
}

// Component / modal interactions. Buttons with custom_id
// "city:refresh" update their message in place (type 7),
// "city:ack" only acknowledges (type 6), "city:modal" opens a
// modal from raw JSON (type 9).
public DCC_OnInteraction(DCC_Interaction:interaction, DCC_User:user,
	DCC_InteractionType:type, const custom_id[])
{
	#pragma unused user, type
	if (!strcmp(custom_id, "city:refresh"))
	{
		DCC_UpdateInteractionMessage(interaction,
			"{\"content\":\"Refreshed.\",\"components\":[]}",
			"OnRestDone", "s", "update message");
	}
	else if (!strcmp(custom_id, "city:ack"))
	{
		DCC_DeferInteractionUpdate(interaction,
			"OnRestDone", "s", "defer update");
	}
	else if (!strcmp(custom_id, "city:modal"))
	{
		DCC_SendInteractionModalJson(interaction,
			"{\"title\":\"Pick a city\",\"custom_id\":\"city:pick\","
			"\"components\":[{\"type\":1,\"components\":[{"
			"\"type\":4,\"custom_id\":\"name\",\"style\":1,"
			"\"label\":\"City\",\"required\":true}]}]}",
			"OnRestDone", "s", "modal");
	}
	return 1;
}

// A command callback (bound via DCC_CreateCommand elsewhere). The
// interaction was auto-deferred, so: replace the placeholder with
// a Components V2 container, then queue an ephemeral followup and
// read the original response back. All queued synchronously here.
public OnCityCommand(DCC_Interaction:interaction, DCC_User:user)
{
	#pragma unused user
	// Locale + resolved data ride along with the interaction.
	new locale[16], guild_locale[16];
	if (DCC_GetInteractionLocale(interaction, locale, guild_locale))
		printf("interaction locale %s (guild %s)",
			locale, guild_locale);
	// e.g. a user option's resolved object:
	// new resolved[1024];
	// DCC_GetInteractionResolved(interaction, "user",
	//     "123456789012345678", resolved, sizeof resolved);
	// Or the whole raw command data (options + resolved tree)
	// as JSON, retained for the interaction's 15 minutes:
	new command_json[8192];
	if (DCC_GetInteractionCommandJson(interaction, command_json,
			sizeof command_json))
		printf("command data: %d bytes of JSON",
			strlen(command_json));
	new text[512], separator[128], gallery[1024], container[2048];
	DCC_BuildTextDisplayComponent("## Cities\nPick one below.",
		text, sizeof text);
	DCC_BuildSeparatorComponent(true, DCC_SEPARATOR_SPACING_LARGE,
		separator, sizeof separator);
	DCC_BuildMediaGalleryComponent(
		"[{\"media\":{\"url\":\"https://example.com/ls.png\"},"
		"\"description\":\"Los Santos\"}]",
		gallery, sizeof gallery);

	new children[2048];
	format(children, sizeof children, "[%s,%s,%s]",
		text, separator, gallery);
	DCC_BuildContainerComponent(children, 0x00E676, false,
		container, sizeof container);

	new data[4096];
	format(data, sizeof data,
		"{\"flags\":%d,\"components\":[%s]}",
		DCC_MESSAGE_FLAG_COMPONENTS_V2, container);
	DCC_EditOriginalInteractionResponse(interaction, data,
		"OnRestDone", "s", "edit original (V2)");

	// Ephemeral followup; wait=true returns the message object
	// (with its id) so it can be edited/deleted later. The
	// interaction id is passed to the REST callback, which can
	// keep using it (15-minute lifetime).
	DCC_CreateInteractionFollowup(interaction,
		"{\"content\":\"Only you can see this.\",\"flags\":64}",
		true, "OnFollowupCreated", "d", _:interaction);
	DCC_GetOriginalInteractionResponse(interaction,
		"OnRestDone", "s", "get original");
	// DCC_DeleteOriginalInteractionResponse(interaction,
	//     "OnRestDone", "s", "delete original");
	return 1;
}

public DCC_OnApplicationCommandPermissionsUpdate(
	const command_id[], const guild_id[],
	const permissions_json[])
{
	printf("permissions changed: command %s guild %s -> %s",
		command_id, guild_id, permissions_json);
	return 1;
}

forward OnCommandsFetched(status, const body[], const scope[]);
public OnCommandsFetched(status, const body[], const scope[])
{
	printf("%s commands: status %d, %d bytes of JSON",
		scope, status, strlen(body));
	return 1;
}

forward OnFollowupCreated(status, const body[], interaction);
public OnFollowupCreated(status, const body[], interaction)
{
	// With wait=true the body is the created followup message;
	// parse its "id" with DCC_Json* to edit/delete it later.
	// The interaction id is still valid here (15 minutes), so a
	// second followup can be queued from this REST callback.
	printf("followup: status %d, %d bytes of JSON",
		status, strlen(body));
	if (status >= 200 && status < 300)
	{
		DCC_CreateInteractionFollowup(DCC_Interaction:interaction,
			"{\"content\":\"Sent from the REST callback.\"}",
			false, "OnRestDone", "s", "followup from callback");
	}
	return 1;
}

// Gateway lifecycle + members chunk + presence (wave C1).
public DCC_OnReady(const session_id[], const resume_gateway_url[],
	const application_id[])
{
	#pragma unused session_id, resume_gateway_url
	printf("ready: application %s", application_id);
	// READY application flags (privileged-intent bits etc.).
	new app_flags;
	if (DCC_GetBotApplicationFlags(app_flags))
		printf("application flags: %d (message content: %d)",
			app_flags,
			(app_flags
				& DCC_APPLICATION_FLAG_GATEWAY_MESSAGE_CONTENT)
				!= 0);
	// Full activity with status in one update; timestamps are
	// unix seconds (0 = unset).
	DCC_SetBotActivityEx(DCC_ACTIVITY_WATCHING, "Los Santos",
		"the city", "", "", "", 0, 0, _:ONLINE);
	// Ask for members matching a query, correlated by nonce;
	// answers land in DCC_OnGuildMembersChunk.
	DCC_RequestGuildMembers(EXAMPLE_GUILD_ID, "a", 10, false,
		"example-nonce");
	return 1;
}

public DCC_OnResumed()
{
	print("gateway session resumed");
	return 1;
}

public DCC_OnRateLimited(opcode, Float:retry_after,
	const guild_id[])
{
	printf("gateway opcode %d rate limited, retry after %.2fs "
		"(guild %s)", opcode, retry_after, guild_id);
	return 1;
}

public DCC_OnGuildMembersChunk(const guild_id[], chunk_index,
	chunk_count, const nonce[], member_count)
{
	printf("members chunk %d/%d for guild %s (nonce %s): %d",
		chunk_index + 1, chunk_count, guild_id, nonce,
		member_count);
	return 1;
}

forward OnRestDone(status, const body[], const what[]);
public OnRestDone(status, const body[], const what[])
{
	printf("%s: status %d, %d bytes of JSON",
		what, status, strlen(body));
	return 1;
}
