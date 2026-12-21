// Emoji / sticker / soundboard domain (phase 2) example: typed
// guild emoji, sticker, sticker-pack and soundboard natives,
// the op 31 / op 4 / op 43 gateway sends, cache getters and the
// soundboard forwards.
//
// Replace the placeholder snowflakes with real ids. Every REST
// native below reports through a callback of the form
//     public Callback(status, const body[], <format arguments...>)
// where status is the HTTP status (0 = never sent / local error)
// and body is the raw JSON response (read it with DCC_Json*).
// The natives return false immediately on invalid arguments; once
// they return true the callback fires exactly once, with the
// emoji/sticker/sound caches already refreshed from 2xx replies.
//
// Creating emoji/stickers/sounds needs the
// CREATE_GUILD_EXPRESSIONS permission, modifying/deleting other
// people's needs MANAGE_GUILD_EXPRESSIONS. Playing a sound needs
// the bot connected to the voice channel (DCC_UpdateVoiceState)
// plus SPEAK + USE_SOUNDBOARD. There is no voice transport: the
// bot cannot send or receive audio, soundboard playback is
// Discord-side.

#include <a_samp>
#include <discord-connector>

#pragma dynamic 32768 // room for REST response bodies

#define EXAMPLE_GUILD_ID "123456789012345678"
#define EXAMPLE_VOICE_CHANNEL_ID "123456789012345679"
#define EXAMPLE_EMOJI_ID "123456789012345680"
#define EXAMPLE_STICKER_ID "123456789012345681"
#define EXAMPLE_SOUND_ID "123456789012345682"

main()
{
	print("Discord Connector - emoji/sticker/soundboard example");
}

public OnGameModeInit()
{
	// List the guild's emoji; the cache is replaced from the
	// reply before OnGuildEmojisFetched runs.
	DCC_FetchGuildEmojis(EXAMPLE_GUILD_ID, "OnGuildEmojisFetched");

	// Create an emoji from a file on the server disk (max
	// 256 KiB PNG/JPEG/GIF/WebP). A ready data URI works too:
	// DCC_CreateGuildEmoji(EXAMPLE_GUILD_ID, "wave", "",
	//     "data:image/png;base64,iVBORw0KGgo...", "", "",
	//     "OnEmojiCreated");
	// DCC_CreateGuildEmoji(EXAMPLE_GUILD_ID, "wave",
	//     "scriptfiles/wave.png", "", "", "example gamemode",
	//     "OnEmojiCreated");

	// Rename it, then clear its role restriction.
	// DCC_ModifyGuildEmoji(EXAMPLE_GUILD_ID, EXAMPLE_EMOJI_ID,
	//     "wave2", "", true, "", "OnRestDone", "s", "modify emoji");
	// DCC_DeleteGuildEmoji(EXAMPLE_GUILD_ID, EXAMPLE_EMOJI_ID,
	//     "example cleanup", "OnRestDone", "s", "delete emoji");

	// Stickers: list, fetch one, the Nitro packs.
	DCC_FetchGuildStickers(EXAMPLE_GUILD_ID, "OnGuildStickersFetched");
	DCC_FetchSticker(EXAMPLE_STICKER_ID, "OnStickerFetched");
	DCC_FetchStickerPacks("OnStickerPacksFetched");
	// DCC_CreateGuildSticker(EXAMPLE_GUILD_ID, "hello",
	//     "A friendly hello", "👋",
	//     "scriptfiles/hello.png", "", "OnStickerCreated");
	// DCC_ModifyGuildSticker(EXAMPLE_GUILD_ID, EXAMPLE_STICKER_ID,
	//     "hello2", "", true, "", "", "OnRestDone", "s",
	//     "modify sticker");
	// DCC_DeleteGuildSticker(EXAMPLE_GUILD_ID, EXAMPLE_STICKER_ID,
	//     "", "OnRestDone", "s", "delete sticker");

	// Soundboard: default sounds, guild sounds, and the op 31
	// gateway request (answered by DCC_OnSoundboardSounds).
	DCC_FetchSoundboardDefaultSounds("OnDefaultSoundsFetched");
	DCC_FetchGuildSoundboardSounds(EXAMPLE_GUILD_ID,
		"OnGuildSoundsFetched");
	DCC_RequestSoundboardSounds(EXAMPLE_GUILD_ID);
	// DCC_CreateGuildSoundboardSound(EXAMPLE_GUILD_ID, "airhorn",
	//     "scriptfiles/airhorn.mp3", "", 0.8, "", "📯", "",
	//     "OnSoundCreated");
	// DCC_ModifyGuildSoundboardSound(EXAMPLE_GUILD_ID,
	//     EXAMPLE_SOUND_ID, "", 0.5, "", "", false, "",
	//     "OnRestDone", "s", "modify sound");
	// DCC_DeleteGuildSoundboardSound(EXAMPLE_GUILD_ID,
	//     EXAMPLE_SOUND_ID, "", "OnRestDone", "s", "delete sound");

	// Join voice (op 4), play a sound, ask for channel info
	// (op 43, answered by DCC_OnChannelInfo). Leave with
	// DCC_UpdateVoiceState(EXAMPLE_GUILD_ID).
	DCC_UpdateVoiceState(EXAMPLE_GUILD_ID, EXAMPLE_VOICE_CHANNEL_ID,
		false, true);
	DCC_SendSoundboardSound(EXAMPLE_VOICE_CHANNEL_ID,
		EXAMPLE_SOUND_ID, "", "OnRestDone", "s", "send sound");
	DCC_RequestChannelInfo(EXAMPLE_GUILD_ID);

	// Application emoji (wave C3): "" = this bot's application.
	// The cache is replaced from the list reply, so the
	// DCC_GetCachedApplicationEmoji* getters work inside the
	// callback. Create/modify/delete mirror the guild forms
	// (no roles argument).
	DCC_FetchApplicationEmojis("", "OnApplicationEmojisFetched");
	// DCC_CreateApplicationEmoji("", "wave",
	//     "scriptfiles/wave.png", "", "example gamemode",
	//     "OnEmojiCreated");
	// DCC_ModifyApplicationEmoji("", EXAMPLE_EMOJI_ID, "wave2",
	//     "", "OnRestDone", "s", "modify application emoji");
	// DCC_DeleteApplicationEmoji("", EXAMPLE_EMOJI_ID, "",
	//     "OnRestDone", "s", "delete application emoji");
	return 1;
}

forward OnApplicationEmojisFetched(status, const body[]);
public OnApplicationEmojisFetched(status, const body[])
{
	new count;
	DCC_GetCachedApplicationEmojiCount("", count);
	printf("[emoji] application emoji status=%d cached=%d",
		status, count);
	if (count > 0)
	{
		new DCC_Emoji:emoji = DCC_GetCachedApplicationEmoji("", 0);
		new name[64];
		DCC_GetEmojiName(emoji, name);
		printf("[emoji] first application emoji: %s", name);
	}
	return 1;
}

forward OnGuildEmojisFetched(status, const body[]);
public OnGuildEmojisFetched(status, const body[])
{
	new count;
	DCC_GetCachedGuildEmojiCount(EXAMPLE_GUILD_ID, count);
	printf("[emoji] guild emojis status=%d body=%d cached=%d",
		status, DCC_JsonArraySize(body), count);
	for (new i = 0; i < count; i++)
	{
		new DCC_Emoji:emoji = DCC_GetCachedGuildEmoji(
			EXAMPLE_GUILD_ID, i);
		new id[DCC_ID_SIZE], name[DCC_EMOJI_NAME_SIZE];
		new bool:animated;
		DCC_GetEmojiId(emoji, id);
		DCC_GetEmojiName(emoji, name);
		DCC_IsEmojiAnimated(emoji, animated);
		printf("[emoji]   %s :%s: animated=%d", id, name, _:animated);
	}
	return 1;
}

forward OnEmojiCreated(status, const body[]);
public OnEmojiCreated(status, const body[])
{
	new id[DCC_ID_SIZE], name[DCC_EMOJI_NAME_SIZE];
	DCC_JsonGetString(body, "id", id);
	DCC_JsonGetString(body, "name", name);
	printf("[emoji] created status=%d id=%s name=%s",
		status, id, name);
	return 1;
}

forward OnGuildStickersFetched(status, const body[]);
public OnGuildStickersFetched(status, const body[])
{
	new count;
	DCC_GetCachedGuildStickerCount(EXAMPLE_GUILD_ID, count);
	printf("[emoji] guild stickers status=%d body=%d cached=%d",
		status, DCC_JsonArraySize(body), count);
	for (new i = 0; i < count; i++)
	{
		new id[DCC_ID_SIZE], name[64];
		if (DCC_GetCachedGuildSticker(EXAMPLE_GUILD_ID, i, id, name))
			printf("[emoji]   sticker %s %s", id, name);
	}
	return 1;
}

forward OnStickerFetched(status, const body[]);
public OnStickerFetched(status, const body[])
{
	new name[64];
	DCC_JsonGetString(body, "name", name);
	printf("[emoji] sticker status=%d name=%s format=%d type=%d",
		status, name, DCC_JsonGetInt(body, "format_type"),
		DCC_JsonGetInt(body, "type"));
	return 1;
}

forward OnStickerCreated(status, const body[]);
public OnStickerCreated(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "id", id);
	printf("[emoji] sticker created status=%d id=%s", status, id);
	return 1;
}

forward OnStickerPacksFetched(status, const body[]);
public OnStickerPacksFetched(status, const body[])
{
	printf("[emoji] sticker packs status=%d packs=%d",
		status, DCC_JsonArraySize(body, "sticker_packs"));
	return 1;
}

forward OnDefaultSoundsFetched(status, const body[]);
public OnDefaultSoundsFetched(status, const body[])
{
	new count;
	DCC_GetCachedGuildSoundCount("", count); // "" = default sounds
	printf("[emoji] default sounds status=%d body=%d cached=%d",
		status, DCC_JsonArraySize(body), count);
	return 1;
}

forward OnGuildSoundsFetched(status, const body[]);
public OnGuildSoundsFetched(status, const body[])
{
	new count;
	DCC_GetCachedGuildSoundCount(EXAMPLE_GUILD_ID, count);
	printf("[emoji] guild sounds status=%d body=%d cached=%d",
		status, DCC_JsonArraySize(body), count);
	for (new i = 0; i < count; i++)
	{
		new id[DCC_ID_SIZE], name[64];
		if (DCC_GetCachedGuildSound(EXAMPLE_GUILD_ID, i, id, name))
			printf("[emoji]   sound %s %s", id, name);
	}
	return 1;
}

forward OnSoundCreated(status, const body[]);
public OnSoundCreated(status, const body[])
{
	new id[DCC_ID_SIZE];
	DCC_JsonGetString(body, "sound_id", id);
	printf("[emoji] sound created status=%d id=%s", status, id);
	return 1;
}

forward OnRestDone(status, const body[], const what[]);
public OnRestDone(status, const body[], const what[])
{
	printf("[emoji] %s status=%d", what, status);
	return 1;
}

// ---- dispatch forwards ----
// The cache is already updated when these fire.

public DCC_OnGuildSoundboardSoundCreate(const guild_id[],
	const sound_id[], const name[])
{
	printf("[emoji] sound created guild=%s sound=%s name=%s",
		guild_id, sound_id, name);
	return 1;
}

public DCC_OnGuildSoundboardSoundUpdate(const guild_id[],
	const sound_id[], const name[])
{
	printf("[emoji] sound updated guild=%s sound=%s name=%s",
		guild_id, sound_id, name);
	return 1;
}

public DCC_OnGuildSoundboardSoundDelete(const guild_id[],
	const sound_id[])
{
	printf("[emoji] sound deleted guild=%s sound=%s",
		guild_id, sound_id);
	return 1;
}

public DCC_OnGuildSoundboardSoundsUpdate(const guild_id[],
	sound_count)
{
	printf("[emoji] sounds update guild=%s count=%d",
		guild_id, sound_count);
	return 1;
}

public DCC_OnSoundboardSounds(const guild_id[], sound_count)
{
	// Answer to DCC_RequestSoundboardSounds; cache is current.
	new count;
	DCC_GetCachedGuildSoundCount(guild_id, count);
	printf("[emoji] soundboard sounds guild=%s count=%d cached=%d",
		guild_id, sound_count, count);
	return 1;
}

public DCC_OnChannelInfo(const guild_id[], const channels_json[])
{
	printf("[emoji] channel info guild=%s channels=%d",
		guild_id, DCC_JsonArraySize(channels_json));
	return 1;
}
