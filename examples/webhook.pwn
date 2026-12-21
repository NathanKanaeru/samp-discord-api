// Webhook + invite domain (phase 2) example: typed webhook
// CRUD/execute/message natives and invite get/delete/target-user
// natives.
//
// Replace the placeholder snowflakes/token/code with real values.
// SECURITY: a webhook token is a credential -- in a real gamemode
// load it from a config file that is not published with the
// script, never hard-code a live token in public source.
//
// Every REST native below reports through a callback of the form
//     public Callback(status, const body[], <format arguments...>)
// where status is the HTTP status (0 = never sent / local error)
// and body is the raw JSON response (CSV for
// DCC_GetInviteTargetUsers). The natives return false immediately
// on invalid arguments; once they return true the callback fires
// exactly once. Channel invite creation is DCC_CreateChannelInvite
// (channel domain example).

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for REST response bodies

#define EXAMPLE_CHANNEL_ID "123456789012345678"
#define EXAMPLE_GUILD_ID   "123456789012345679"
#define EXAMPLE_WEBHOOK_ID "123456789012345680"
#define EXAMPLE_TOKEN      "replace-with-the-webhook-token-from-config"
#define EXAMPLE_INVITE     "examplecode"
#define EXAMPLE_USER_ID    "123456789012345681"

main()
{
	print("Discord Connector - webhook/invite domain example");
}

public OnGameModeInit()
{
	// Create a webhook (body = webhook object incl. token; store
	// the token somewhere private, do not print it).
	DCC_CreateChannelWebhook(EXAMPLE_CHANNEL_ID, "Server Logger", "",
		"example setup", "OnWebhookCreated");

	// List webhooks of a channel / guild.
	DCC_GetChannelWebhooks(EXAMPLE_CHANNEL_ID, "OnRestDone", "s",
		"channel webhooks");
	DCC_GetGuildWebhooks(EXAMPLE_GUILD_ID, "OnRestDone", "s",
		"guild webhooks");

	// Fetch one webhook, bot auth and token auth.
	DCC_GetWebhook(EXAMPLE_WEBHOOK_ID, "OnRestDone", "s", "get webhook");
	DCC_GetWebhookWithToken(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"OnRestDone", "s", "get webhook (token)");

	// Rename via token; avatar_data "-" would clear the avatar.
	DCC_ModifyWebhookWithToken(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"Server Logger v2", "", "OnRestDone", "s", "modify webhook");

	// Execute: plain content with identity override, wait=true so
	// the callback body is the created message (keep its id to
	// edit/delete it later).
	DCC_ExecuteWebhook(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"Server started", "", "", "SA-MP Server",
		"https://example.com/avatar.png", false, "", true,
		"{\"parse\":[]}", DCC_MESSAGE_FLAG_SUPPRESS_NOTIFICATIONS,
		"", "", "OnWebhookMessageSent");

	// Execute with an embed + a link-button component row.
	DCC_ExecuteWebhook(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN, "",
		"[{\"title\":\"Status\",\"description\":\"Online\","
		"\"color\":65280}]",
		"[{\"type\":1,\"components\":[{\"type\":2,\"style\":5,"
		"\"label\":\"Website\",\"url\":\"https://example.com\"}]}]",
		"", "", false, "", false, "", 0, "", "",
		"OnRestDone", "s", "execute embed");

	// Execute with a file attachment (path on the server disk).
	DCC_ExecuteWebhookWithFile(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"Today's log", "scriptfiles/server.log", "", "", "", "",
		false, "", false, "", "", "", 0, "", "",
		"OnRestDone", "s", "execute file");

	// Slack-/GitHub-compatible payloads.
	DCC_ExecuteSlackWebhook(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"{\"text\":\"hello from slack shape\"}", false, "",
		"OnRestDone", "s", "execute slack");
	DCC_ExecuteGitHubWebhook(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"{\"action\":\"opened\"}", false, "",
		"OnRestDone", "s", "execute github");
	// Preferred GitHub form (wave C3): event_name is sent as
	// the X-GitHub-Event header, like a real GitHub delivery.
	DCC_ExecuteGitHubWebhookEx(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		"{\"ref\":\"refs/heads/main\",\"commits\":[]}",
		"push", false, "", "OnRestDone", "s",
		"execute github push");

	// Invite: fetch with counts, manage target users.
	DCC_GetInvite(EXAMPLE_INVITE, true, true, "",
		"OnRestDone", "s", "get invite");
	DCC_AddInviteTargetUser(EXAMPLE_INVITE, EXAMPLE_USER_ID,
		"OnRestDone", "s", "add target user");
	DCC_BulkAddInviteTargetUsers(EXAMPLE_INVITE,
		EXAMPLE_USER_ID ",123456789012345682",
		"OnRestDone", "s", "bulk add target users");
	DCC_GetInviteTargetUsers(EXAMPLE_INVITE,
		"OnInviteTargetUsers");
	// Replace-the-whole-list form (async; poll the job status):
	// DCC_UpdateInviteTargetUsers(EXAMPLE_INVITE, EXAMPLE_USER_ID,
	//     "OnRestDone", "s", "update target users");
	// DCC_GetInviteTargetUsersJobStatus(EXAMPLE_INVITE,
	//     "OnRestDone", "s", "target users job");
}

forward OnWebhookCreated(status, const body[]);
public OnWebhookCreated(status, const body[])
{
	if (status / 100 != 2)
	{
		printf("create webhook failed: status %d", status);
		return;
	}
	new webhook_id[32];
	DCC_JsonGetString(body, "id", webhook_id);
	// The body also contains "token": save it to private config
	// here instead of printing it.
	printf("webhook created: %s", webhook_id);
}

forward OnWebhookMessageSent(status, const body[]);
public OnWebhookMessageSent(status, const body[])
{
	if (status != 200)
	{
		printf("execute webhook failed: status %d", status);
		return;
	}
	new message_id[32];
	DCC_JsonGetString(body, "id", message_id);
	printf("webhook message sent: %s", message_id);

	// Edit then delete that message through the webhook.
	DCC_EditWebhookMessage(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
		message_id, "Server started (edited)", false, "", "",
		"", -1, "", "OnRestDone", "s", "edit webhook message");
	// DCC_DeleteWebhookMessage(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
	//     message_id, "", "OnRestDone", "s", "delete message");
	// DCC_GetWebhookMessage(EXAMPLE_WEBHOOK_ID, EXAMPLE_TOKEN,
	//     message_id, "", "OnRestDone", "s", "get message");
}

forward OnInviteTargetUsers(status, const body[]);
public OnInviteTargetUsers(status, const body[])
{
	// Body is CSV: "user_id" header, one id per line.
	printf("invite target users: status %d, %d bytes",
		status, strlen(body));
}

forward OnRestDone(status, const body[], const what[]);
public OnRestDone(status, const body[], const what[])
{
	printf("%s: status %d (%d bytes)", what, status, strlen(body));
}
