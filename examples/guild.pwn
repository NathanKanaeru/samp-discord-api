// Guild-domain example (phase 2): typed guild REST natives and
// dispatch forwards. Requires the declarations from
// src/inc/guild.inc.txt merged into discord-connector.inc.
//
// Async natives call back as public Callback(status, const body[],
// <format arguments...>); body is raw JSON for the DCC_Json* helpers.
#include <a_samp>
#include <discord-connector>

#define EXAMPLE_GUILD_ID "123456789012345678"
#define EXAMPLE_USER_ID  "234567890123456789"

main()
{
    print("Discord Connector - Guild domain example");
}

public OnGameModeInit()
{
    // Fetch the guild with approximate counts; tag 1 rides along as
    // a format argument after (status, body).
    DCC_FetchGuild(EXAMPLE_GUILD_ID, true, "OnGuildFetched", "i", 1);

    // Ban list (also fills the ban cache), audit log filtered to
    // ban-add entries, and the public widget data.
    DCC_FetchGuildBans(EXAMPLE_GUILD_ID, 100, "", "", "OnGuildBans");
    DCC_FetchGuildAuditLog(EXAMPLE_GUILD_ID, "", DCC_AUDIT_MEMBER_BAN_ADD,
        "", 10, "OnGuildAuditLog");
    DCC_FetchGuildWidgetJson(EXAMPLE_GUILD_ID, "OnGuildWidget");

    // Widget PNG URL is built locally, no request.
    new url[160];
    if (DCC_GetGuildWidgetPngUrl(EXAMPLE_GUILD_ID, "banner2", url))
        printf("[guild] widget png: %s", url);

    // CDN URLs are built locally too. format "" = auto (an "a_"
    // hash is animated and yields .gif), size must be a power of
    // two between 16 and 4096 (0 = Discord's default size).
    if (DCC_GetGuildIconCdnUrl(EXAMPLE_GUILD_ID,
            "a_0123456789abcdef0123456789abcdef", "webp", 256, url))
        printf("[guild] icon cdn: %s", url); // ...webp?size=256&animated=true
    if (DCC_GetEmojiCdnUrl("345678901234567890", true, "", 64, url))
        printf("[guild] emoji cdn: %s", url);
    if (DCC_GetStickerCdnUrl("456789012345678901",
            DCC_STICKER_FORMAT_GIF, 0, url))
        printf("[guild] sticker cdn: %s", url);
    // Attachment paths need the ex/is/hm signature copied from a
    // Discord URL; without it Discord answers 404.
    // DCC_GetAttachmentCdnUrl(channel_id, attachment_id,
    //     "photo.png", ex, is, hm, url);

    // Cached guild fields + features (handle from the cache).
    new DCC_Guild:guild = DCC_FindGuildById(EXAMPLE_GUILD_ID);
    if (guild != DCC_INVALID_GUILD)
    {
        new features[256];
        DCC_GetGuildFeatures(guild, features);
        if (!DCC_GetCachedGuildIconUrl(guild, "", 128, url))
            url = "(none)";
        printf("[guild] features=%s community=%d icon=%s",
            features,
            _:DCC_HasGuildFeature(guild,
                DCC_GUILD_FEATURE_COMMUNITY),
            url);
    }

    // Modify: description + suppress join notifications, with an
    // audit-log reason.
    DCC_ModifyGuild(EXAMPLE_GUILD_ID,
        "{\"description\":\"SA-MP community server\","
        "\"system_channel_flags\":1}",
        "set up by gamemode", "OnGuildModified");

    // Prune preview only (count, no members removed).
    DCC_FetchGuildPruneCount(EXAMPLE_GUILD_ID, 30, "", "OnPruneCount");
    return 1;
}

forward OnGuildFetched(status, const body[], tag);
public OnGuildFetched(status, const body[], tag)
{
    new name[128];
    DCC_JsonGetString(body, "name", name);
    printf("[guild] fetch tag=%d status=%d name=%s members~%d",
        tag, status, name,
        DCC_JsonGetInt(body, "approximate_member_count"));
    return 1;
}

forward OnGuildBans(status, const body[]);
public OnGuildBans(status, const body[])
{
    new count;
    DCC_GetCachedGuildBanCount(EXAMPLE_GUILD_ID, count);
    printf("[guild] bans status=%d listed=%d cached=%d banned=%d",
        status, DCC_JsonArraySize(body), count,
        _:DCC_IsGuildUserBanned(EXAMPLE_GUILD_ID, EXAMPLE_USER_ID));
    return 1;
}

forward OnGuildAuditLog(status, const body[]);
public OnGuildAuditLog(status, const body[])
{
    printf("[guild] audit log status=%d entries=%d", status,
        DCC_JsonArraySize(body, "audit_log_entries"));
    return 1;
}

forward OnGuildWidget(status, const body[]);
public OnGuildWidget(status, const body[])
{
    new name[128];
    DCC_JsonGetString(body, "name", name);
    printf("[guild] widget status=%d name=%s online=%d", status, name,
        DCC_JsonGetInt(body, "presence_count"));
    return 1;
}

forward OnGuildModified(status, const body[]);
public OnGuildModified(status, const body[])
{
    printf("[guild] modify status=%d", status);
    return 1;
}

forward OnPruneCount(status, const body[]);
public OnPruneCount(status, const body[])
{
    printf("[guild] prune preview status=%d would_remove=%d", status,
        DCC_JsonGetInt(body, "pruned"));
    return 1;
}

// --- dispatch forwards (snowflake strings) ----------------------------------

public DCC_OnGuildBanAdd(const guild_id[], const user_id[],
    const username[])
{
    printf("[guild] ban add guild=%s user=%s (%s)",
        guild_id, user_id, username);
    return 1;
}

public DCC_OnGuildBanRemove(const guild_id[], const user_id[],
    const username[])
{
    printf("[guild] ban remove guild=%s user=%s (%s)",
        guild_id, user_id, username);
    return 1;
}

public DCC_OnGuildIntegrationsUpdate(const guild_id[])
{
    printf("[guild] integrations updated guild=%s", guild_id);
    return 1;
}

public DCC_OnIntegrationCreate(const guild_id[],
    const integration_id[], const name[], const type[])
{
    printf("[guild] integration create guild=%s id=%s name=%s type=%s",
        guild_id, integration_id, name, type);
    return 1;
}

public DCC_OnIntegrationUpdate(const guild_id[],
    const integration_id[], const name[], const type[])
{
    printf("[guild] integration update guild=%s id=%s name=%s type=%s",
        guild_id, integration_id, name, type);
    return 1;
}

public DCC_OnIntegrationDelete(const guild_id[],
    const integration_id[], const application_id[])
{
    printf("[guild] integration delete guild=%s id=%s app=%s",
        guild_id, integration_id, application_id);
    return 1;
}

public DCC_OnWebhooksUpdate(const guild_id[], const channel_id[])
{
    printf("[guild] webhooks updated guild=%s channel=%s",
        guild_id, channel_id);
    return 1;
}

public DCC_OnInviteCreate(const guild_id[], const channel_id[],
    const code[], const inviter_id[], max_age, max_uses,
    bool:temporary, uses)
{
    printf("[guild] invite create guild=%s channel=%s code=%s "
        "inviter=%s max_age=%d max_uses=%d temporary=%d uses=%d",
        guild_id, channel_id, code, inviter_id, max_age, max_uses,
        _:temporary, uses);
    return 1;
}

public DCC_OnInviteDelete(const guild_id[], const channel_id[],
    const code[])
{
    printf("[guild] invite delete guild=%s channel=%s code=%s",
        guild_id, channel_id, code);
    return 1;
}

public DCC_OnGuildAuditLogEntryCreate(const guild_id[],
    const entry_id[], const user_id[], action_type,
    const target_id[], const reason[])
{
    printf("[guild] audit entry guild=%s entry=%s user=%s action=%d "
        "target=%s reason=%s",
        guild_id, entry_id, user_id, action_type, target_id, reason);
    return 1;
}

public DCC_OnGuildEmojisUpdate(const guild_id[], emoji_count)
{
    printf("[guild] emojis updated guild=%s count=%d",
        guild_id, emoji_count);
    return 1;
}

public DCC_OnGuildStickersUpdate(const guild_id[], sticker_count)
{
    printf("[guild] stickers updated guild=%s count=%d",
        guild_id, sticker_count);
    return 1;
}

// --- voice dispatch (signalling only, no audio transport) -------------------
// token is "" unless server.cfg has "discord_expose_voice_token 1".
// Never print or store it; it is a short-lived voice credential.
public DCC_OnVoiceServerUpdate(const guild_id[],
    const endpoint[], const token[])
{
    printf("[voice] server update guild=%s endpoint=%s "
        "token_exposed=%d", guild_id, endpoint, token[0] != 0);
    new cached[128];
    if (DCC_GetCachedVoiceServerEndpoint(guild_id, cached))
        printf("[voice] cached endpoint=%s", cached);
    return 1;
}

public DCC_OnVoiceChannelEffectSend(const guild_id[],
    const channel_id[], const user_id[], const emoji_id[],
    const emoji_name[], bool:emoji_animated, animation_type,
    animation_id, const sound_id[], Float:sound_volume)
{
    printf("[voice] effect guild=%s channel=%s user=%s emoji=%s/%s "
        "animated=%d anim=%d/%d sound=%s volume=%.2f",
        guild_id, channel_id, user_id, emoji_id, emoji_name,
        _:emoji_animated, animation_type, animation_id, sound_id,
        sound_volume);
    return 1;
}

public DCC_OnVoiceChannelStatusUpdate(const guild_id[],
    const channel_id[], const status[])
{
    printf("[voice] status guild=%s channel=%s status=%s",
        guild_id, channel_id, status);
    return 1;
}

public DCC_OnVoiceChannelStartTimeUpdate(const guild_id[],
    const channel_id[], const voice_start_time[])
{
    printf("[voice] start guild=%s channel=%s voice_start_time=%s",
        guild_id, channel_id, voice_start_time);
    // Cached voice state of one member, e.g. the bot itself:
    // new channel[DCC_ID_SIZE], flags;
    // if (DCC_GetCachedVoiceChannelId(guild_id, bot_user_id,
    //         channel)
    //     && DCC_GetCachedVoiceStateFlags(guild_id, bot_user_id,
    //         flags))
    //     printf("bot in %s self_mute=%d", channel,
    //         !!(flags & DCC_VOICE_STATE_SELF_MUTE));
    return 1;
}
