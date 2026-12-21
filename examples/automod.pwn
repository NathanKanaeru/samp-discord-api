// Automod / scheduled-event / application domain (phase 2)
// example: typed auto-moderation, guild scheduled event,
// application, SKU / entitlement / subscription and lobby natives
// and the new dispatch forwards.
//
// Replace the placeholder snowflakes with real ids. Every REST
// native below reports through a callback of the form
//     public Callback(status, const body[], <format arguments...>)
// where status is the HTTP status (0 = never sent / local error)
// and body is the raw JSON response (read it with DCC_Json*).
// The natives return false immediately on invalid arguments; once
// they return true the callback fires exactly once.
//
// Rule forwards need the AUTO_MODERATION_CONFIGURATION intent,
// action execution AUTO_MODERATION_EXECUTION, scheduled events
// GUILD_SCHEDULED_EVENTS (all in DCC_INTENT_ALL, the default).
// AutoMod endpoints need MANAGE_GUILD; scheduled events need
// CREATE_EVENTS / MANAGE_EVENTS.
//
// Lobby natives marked [Bearer] in the include need a user OAuth2
// token (sdk.social_layer): the plain forms answer 401 with a bot
// token, the *Ex forms take the user's access token (wave C3).
// This example only calls the Bot-token lobby endpoints; the Ex
// forms are shown commented out with a placeholder token -- load
// real user tokens from private storage, never hard-code them.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for REST response bodies

#define EXAMPLE_GUILD_ID "123456789012345678"
#define EXAMPLE_CHANNEL_ID "123456789012345679"
#define EXAMPLE_USER_ID "123456789012345680"
#define EXAMPLE_SKU_ID "123456789012345681"

main()
{
	print("Discord Connector - automod domain example");
}

public OnGameModeInit()
{
	// ---- auto-moderation ----
	// List the guild's rules (body = JSON array).
	DCC_FetchAutoModRules(EXAMPLE_GUILD_ID, "OnRulesFetched");

	// Keyword rule: block + alert + 10-minute timeout. The tag
	// argument rides along through the "s" format specifier.
	DCC_CreateAutoModRule(EXAMPLE_GUILD_ID, "bad words",
		DCC_AUTOMOD_EVENT_MESSAGE_SEND, DCC_AUTOMOD_TRIGGER_KEYWORD,
		"{\"keyword_filter\":[\"badword*\",\"*spam*\"],"
		"\"allow_list\":[\"badwordington\"]}",
		"[{\"type\":1,\"metadata\":{\"custom_message\":"
		"\"Watch your language.\"}},"
		"{\"type\":2,\"metadata\":{\"channel_id\":\""
		EXAMPLE_CHANNEL_ID "\"}},"
		"{\"type\":3,\"metadata\":{\"duration_seconds\":600}}]",
		true, "", "", "example setup", "OnRuleCreated", "s", "keyword");

	// Mention-spam rule with raid protection, created disabled.
	DCC_CreateAutoModRule(EXAMPLE_GUILD_ID, "mention spam",
		DCC_AUTOMOD_EVENT_MESSAGE_SEND,
		DCC_AUTOMOD_TRIGGER_MENTION_SPAM,
		"{\"mention_total_limit\":5,"
		"\"mention_raid_protection_enabled\":true}",
		"[{\"type\":1}]", false, "", "", "", "OnRuleCreated", "s",
		"mentions");

	// ---- scheduled events ----
	DCC_FetchGuildScheduledEvents(EXAMPLE_GUILD_ID, true,
		"OnEventsFetched");

	// External event: no channel, location + end time required.
	// (Use a start time in the future; Discord rejects past ones.)
	DCC_CreateGuildScheduledEvent(EXAMPLE_GUILD_ID, "",
		"Server anniversary", "Games and giveaways in Los Santos.",
		"2027-01-01T20:00:00Z", "2027-01-01T23:00:00Z",
		DCC_SCHEDULED_EVENT_PRIVACY_GUILD_ONLY,
		DCC_SCHEDULED_EVENT_ENTITY_EXTERNAL,
		"{\"location\":\"Los Santos City Hall\"}", "", "",
		"example setup", "OnEventCreated");

	// ---- application / monetization ----
	DCC_FetchCurrentApplication("OnApplicationFetched");
	// application_id "" = this bot's application.
	DCC_FetchApplicationSkus("", "OnSkusFetched");
	DCC_FetchApplicationEntitlements("", EXAMPLE_USER_ID, "", "", "",
		100, "", 1, -1, "OnEntitlementsFetched");

	// ---- lobby (Bot-token endpoints) ----
	// Create a lobby with one member who may link a channel.
	DCC_CreateLobby("{\"mode\":\"race\",\"map\":\"ls\"}",
		"[{\"id\":\"" EXAMPLE_USER_ID "\",\"flags\":1,"
		"\"additional_name\":\"CJ\"}]",
		3600, "OnLobbyCreated");

	// [Bearer] lobby endpoints via the *Ex natives (wave C3).
	// bearer_token is the USER's OAuth2 access token with the
	// sdk.social_layer scope, obtained by your own OAuth2 flow;
	// the plugin never logs it. Uncomment with a real token:
	// DCC_CreateOrJoinLobbyEx("race-room-secret", user_token,
	//     "{\"mode\":\"race\"}", "", -1, "OnRestDone", "s",
	//     "create or join lobby");
	// DCC_SendLobbyMessageEx(lobby_id, "ready!", user_token,
	//     "", -1, "OnRestDone", "s", "lobby message");
	// DCC_FetchLobbyMessagesEx(lobby_id, user_token, 50,
	//     "OnRestDone", "s", "lobby messages");
	// DCC_LinkLobbyChannelEx(lobby_id, user_token,
	//     EXAMPLE_CHANNEL_ID, "OnRestDone", "s", "link channel");
	// DCC_CreateLobbyInviteEx(lobby_id, user_token, "",
	//     "OnRestDone", "s", "lobby invite");
	// DCC_LeaveLobbyEx(lobby_id, user_token, "OnRestDone", "s",
	//     "leave lobby");

	// ---- application domain (wave C3) ----
	// Gateway REST + the OAuth2 view of the current application.
	DCC_FetchGateway("OnRestDone", "s", "gateway");
	DCC_FetchGatewayBot("OnRestDone", "s", "gateway bot");
	DCC_FetchOAuth2CurrentApplication("OnApplicationFetched");
	// Role-connections metadata schema (linked roles): fetch,
	// then replace it. Records: type/key/name/description.
	DCC_FetchApplicationRoleConnectionMetadata("",
		"OnRestDone", "s", "role metadata");
	// DCC_UpdateApplicationRoleConnectionMetadata(
	//     "[{\"type\":7,\"key\":\"verified\",\"name\":"
	//     "\"Verified\",\"description\":\"Account verified\"}]",
	//     "", "OnRestDone", "s", "role metadata set");
	// Event webhooks: the URL must answer Discord's PING with
	// 204 before enabling.
	// DCC_ModifyCurrentApplicationEventWebhooks(
	//     "https://example.com/discord/events",
	//     DCC_EVENT_WEBHOOKS_ENABLED,
	//     "APPLICATION_AUTHORIZED,ENTITLEMENT_CREATE",
	//     "OnRestDone", "s", "event webhooks");
	// Application identities: the target user must have granted
	// application_identities.write. provider_issued_user_id is
	// the player's id in YOUR system.
	DCC_FetchUserApplicationIdentities(EXAMPLE_USER_ID, "",
		"OnRestDone", "s", "user identities");
	// DCC_UpdateApplicationIdentityProfile(EXAMPLE_USER_ID,
	//     "player-42", "CJ",
	//     "{\"primary\":{\"rank_name\":\"Silver\","
	//     "\"total_wins\":120}}", "", "OnRestDone", "s",
	//     "identity profile");
	// DCC_FetchApplicationIdentityProfile(EXAMPLE_USER_ID,
	//     "player-42", "", "OnRestDone", "s", "identity profile");
	// DCC_FetchApplicationIdentitiesByExternalId("NONE",
	//     "player-42", "", "", "OnRestDone", "s",
	//     "identities by external id");
	// DCC_DeleteApplicationIdentity(EXAMPLE_USER_ID, "NONE",
	//     "player-42", "", "", "OnRestDone", "s",
	//     "delete identity");
	return 1;
}

// ---- REST callbacks ----

forward OnRulesFetched(status, const body[]);
public OnRulesFetched(status, const body[])
{
	printf("[automod] rules status=%d count=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnRuleCreated(status, const body[], const kind[]);
public OnRuleCreated(status, const body[], const kind[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[automod] %s rule status=%d id=%s", kind, status, id);
	if (status / 100 == 2 && !strcmp(kind, "keyword"))
	{
		// Fetch it back, then disable it again (modify sentinels:
		// only `enabled` is given, everything else unchanged).
		DCC_FetchAutoModRule(EXAMPLE_GUILD_ID, id, "OnRestDone", "s",
			"rule fetched");
		DCC_ModifyAutoModRule(EXAMPLE_GUILD_ID, id, "", -1, "", "",
			0, "", "", "example: disable again", "OnRestDone", "s",
			"rule disabled");
	}
	return 1;
}

forward OnEventsFetched(status, const body[]);
public OnEventsFetched(status, const body[])
{
	printf("[automod] scheduled events status=%d count=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnEventCreated(status, const body[]);
public OnEventCreated(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[automod] event created status=%d id=%s", status, id);
	if (status / 100 == 2)
	{
		DCC_FetchGuildScheduledEventUsers(EXAMPLE_GUILD_ID, id, 100,
			false, "", "", "OnRestDone", "s", "event users");
		// Cancel it again (SCHEDULED -> CANCELED).
		DCC_ModifyGuildScheduledEvent(EXAMPLE_GUILD_ID, id, "", "",
			"", "", "", -1, -1, "",
			DCC_SCHEDULED_EVENT_STATUS_CANCELED, "", "",
			"example cleanup", "OnRestDone", "s", "event canceled");
	}
	return 1;
}

forward OnApplicationFetched(status, const body[]);
public OnApplicationFetched(status, const body[])
{
	new id[DCC_ID_SIZE], name[64];
	DCC_JsonGetString(body, "id", id);
	DCC_JsonGetString(body, "name", name);
	printf("[automod] application status=%d id=%s name=%s",
		status, id, name);
	return 1;
}

forward OnSkusFetched(status, const body[]);
public OnSkusFetched(status, const body[])
{
	printf("[automod] skus status=%d count=%d",
		status, DCC_JsonArraySize(body));
	return 1;
}

forward OnEntitlementsFetched(status, const body[]);
public OnEntitlementsFetched(status, const body[])
{
	printf("[automod] entitlements status=%d count=%d",
		status, DCC_JsonArraySize(body));
	// Grant a test entitlement so the user looks premium in dev,
	// then remove it again from the callback below.
	DCC_CreateTestEntitlement(EXAMPLE_SKU_ID, EXAMPLE_USER_ID,
		DCC_ENTITLEMENT_OWNER_USER, "", "OnTestEntitlement");
	return 1;
}

forward OnTestEntitlement(status, const body[]);
public OnTestEntitlement(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[automod] test entitlement status=%d id=%s", status, id);
	if (status / 100 == 2)
		DCC_DeleteTestEntitlement(id, "", "OnRestDone", "s",
			"test entitlement deleted");
	return 1;
}

forward OnLobbyCreated(status, const body[]);
public OnLobbyCreated(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[automod] lobby status=%d id=%s", status, id);
	if (status / 100 == 2)
	{
		DCC_AddLobbyMember(id, EXAMPLE_USER_ID,
			"{\"ready\":\"yes\"}", -1, "", "OnRestDone", "s",
			"lobby member updated");
		DCC_DeleteLobby(id, "OnRestDone", "s", "lobby deleted");
	}
	return 1;
}

forward OnRestDone(status, const body[], const what[]);
public OnRestDone(status, const body[], const what[])
{
	printf("[automod] %s status=%d", what, status);
	return 1;
}

// ---- dispatch forwards ----
// Snowflake strings are always passed ("" for ids Discord omits).

public DCC_OnAutoModerationRuleCreate(const guild_id[],
	const rule_id[], const name[], event_type, trigger_type,
	bool:enabled, const creator_id[])
{
	printf("[automod] rule+ guild=%s rule=%s name=%s event=%d "
		"trigger=%d enabled=%d creator=%s",
		guild_id, rule_id, name, event_type, trigger_type,
		_:enabled, creator_id);
	return 1;
}

public DCC_OnAutoModerationRuleUpdate(const guild_id[],
	const rule_id[], const name[], event_type, trigger_type,
	bool:enabled, const creator_id[])
{
	printf("[automod] rule~ guild=%s rule=%s name=%s enabled=%d",
		guild_id, rule_id, name, _:enabled);
	return 1;
}

public DCC_OnAutoModerationRuleDelete(const guild_id[],
	const rule_id[], const name[], event_type, trigger_type,
	bool:enabled, const creator_id[])
{
	printf("[automod] rule- guild=%s rule=%s name=%s",
		guild_id, rule_id, name);
	return 1;
}

public DCC_OnAutoModerationActionExecution(const guild_id[],
	const rule_id[], rule_trigger_type, const user_id[],
	const channel_id[], const message_id[],
	const alert_system_message_id[], const content[],
	const matched_keyword[], const matched_content[], action_type)
{
	printf("[automod] action guild=%s rule=%s trigger=%d user=%s "
		"channel=%s message=%s alert=%s action=%d keyword=%s "
		"matched=%s content=%s",
		guild_id, rule_id, rule_trigger_type, user_id, channel_id,
		message_id, alert_system_message_id, action_type,
		matched_keyword, matched_content, content);
	return 1;
}

public DCC_OnGuildScheduledEventCreate(const guild_id[],
	const event_id[], const channel_id[], const creator_id[],
	const name[], entity_type, status,
	const scheduled_start_time[], const scheduled_end_time[],
	user_count)
{
	printf("[automod] event+ guild=%s event=%s channel=%s name=%s "
		"type=%d status=%d start=%s end=%s users=%d",
		guild_id, event_id, channel_id, name, entity_type, status,
		scheduled_start_time, scheduled_end_time, user_count);
	return 1;
}

public DCC_OnGuildScheduledEventUpdate(const guild_id[],
	const event_id[], const channel_id[], const creator_id[],
	const name[], entity_type, status,
	const scheduled_start_time[], const scheduled_end_time[],
	user_count)
{
	printf("[automod] event~ guild=%s event=%s name=%s status=%d",
		guild_id, event_id, name, status);
	return 1;
}

public DCC_OnGuildScheduledEventDelete(const guild_id[],
	const event_id[], const channel_id[], const creator_id[],
	const name[], entity_type, status,
	const scheduled_start_time[], const scheduled_end_time[],
	user_count)
{
	printf("[automod] event- guild=%s event=%s name=%s",
		guild_id, event_id, name);
	return 1;
}

public DCC_OnGuildScheduledEventUserAdd(const guild_id[],
	const event_id[], const user_id[])
{
	printf("[automod] event user+ guild=%s event=%s user=%s",
		guild_id, event_id, user_id);
	return 1;
}

public DCC_OnGuildScheduledEventUserRemove(const guild_id[],
	const event_id[], const user_id[])
{
	printf("[automod] event user- guild=%s event=%s user=%s",
		guild_id, event_id, user_id);
	return 1;
}

public DCC_OnEntitlementCreate(const entitlement_id[],
	const sku_id[], const application_id[], const user_id[],
	const guild_id[], type, bool:deleted, bool:consumed,
	const starts_at[], const ends_at[])
{
	printf("[automod] entitlement+ id=%s sku=%s app=%s user=%s "
		"guild=%s type=%d deleted=%d consumed=%d %s..%s",
		entitlement_id, sku_id, application_id, user_id, guild_id,
		type, _:deleted, _:consumed, starts_at, ends_at);
	return 1;
}

public DCC_OnEntitlementUpdate(const entitlement_id[],
	const sku_id[], const application_id[], const user_id[],
	const guild_id[], type, bool:deleted, bool:consumed,
	const starts_at[], const ends_at[])
{
	printf("[automod] entitlement~ id=%s sku=%s user=%s type=%d "
		"consumed=%d", entitlement_id, sku_id, user_id, type,
		_:consumed);
	return 1;
}

public DCC_OnEntitlementDelete(const entitlement_id[],
	const sku_id[], const application_id[], const user_id[],
	const guild_id[], type, bool:deleted, bool:consumed,
	const starts_at[], const ends_at[])
{
	printf("[automod] entitlement- id=%s sku=%s user=%s",
		entitlement_id, sku_id, user_id);
	return 1;
}

public DCC_OnSubscriptionCreate(const subscription_id[],
	const user_id[], const sku_ids[], const entitlement_ids[],
	status, const current_period_start[],
	const current_period_end[], const canceled_at[])
{
	printf("[automod] subscription+ id=%s user=%s skus=%s "
		"entitlements=%s status=%d %s..%s canceled=%s",
		subscription_id, user_id, sku_ids, entitlement_ids, status,
		current_period_start, current_period_end, canceled_at);
	return 1;
}

public DCC_OnSubscriptionUpdate(const subscription_id[],
	const user_id[], const sku_ids[], const entitlement_ids[],
	status, const current_period_start[],
	const current_period_end[], const canceled_at[])
{
	printf("[automod] subscription~ id=%s user=%s status=%d",
		subscription_id, user_id, status);
	return 1;
}

public DCC_OnSubscriptionDelete(const subscription_id[],
	const user_id[], const sku_ids[], const entitlement_ids[],
	status, const current_period_start[],
	const current_period_end[], const canceled_at[])
{
	printf("[automod] subscription- id=%s user=%s",
		subscription_id, user_id);
	return 1;
}
