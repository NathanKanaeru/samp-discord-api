# Emojis and Reactions

Discord has two flavours of emoji:

* **Unicode emoji** — `🙂`, `🚀`, …  Created from the Unicode glyph string.
* **Custom guild emoji** — created on a guild, identified by a snowflake.

The connector represents both with `DCC_Emoji:` handles.

* [Creating emoji handles](#creating-emoji-handles)
* [Reading the name back](#reading-the-name-back)
* [Adding and removing reactions](#adding-and-removing-reactions)
* [Listening to reactions](#listening-to-reactions)
* [Guild emoji, stickers, and soundboard](#guild-emoji-stickers-and-soundboard)
* [Reference](#reference)

## Creating emoji handles

```pawn
// Unicode emoji - leave snowflake empty
new DCC_Emoji:thumbs = DCC_CreateEmoji("👍");

// Custom guild emoji - pass both name and snowflake
new DCC_Emoji:logo = DCC_CreateEmoji("server_logo", "987654321098765432");
```

The handle is owned by your script. Free it when you no longer need it:

```pawn
DCC_DeleteEmoji(thumbs);
```

> All natives that take a `DCC_Emoji:` (button decorations, select menu options, reactions) **do not** consume the handle, so reuse the same handle across calls if you want.

## Reading the name back

```pawn
new name[DCC_EMOJI_NAME_SIZE];
DCC_GetEmojiName(thumbs, name);

new id[DCC_ID_SIZE];            // "" for a unicode emoji
DCC_GetEmojiId(logo, id);
new bool:animated;              // real value for cached guild emoji,
DCC_IsEmojiAnimated(logo, animated);   // false for locally created ones
```

For unicode emojis this returns the glyph itself; for custom emojis it returns
the configured name (e.g. `"server_logo"`).

## Adding and removing reactions

You need a valid (persistent or freshly-created) `DCC_Message:` handle. See [[Messages#persistence-and-caching]].

```pawn
// React to a message
new DCC_Emoji:rocket = DCC_CreateEmoji("🚀");
DCC_CreateReaction(message, rocket);

// Remove only the bot's own rocket reaction
DCC_DeleteMessageReaction(message, rocket);

// Remove ALL reactions on the message (requires Manage Messages)
DCC_DeleteMessageReaction(message);   // emoji defaults to 0
```

## Listening to reactions

```pawn
forward DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user,
                              DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
```

`reaction_type` describes what happened:

```pawn
enum DCC_MessageReactionType
{
    REACTION_ADD = 0,         // user added a reaction
    REACTION_REMOVE,          // user removed their reaction
    REACTION_REMOVE_ALL,      // someone cleared all reactions on the message
    REACTION_REMOVE_EMOJI     // bot removed every instance of one emoji
};
```

For `REACTION_REMOVE_ALL`, both `reaction_user` and `emoji` are `INVALID`. For `REACTION_REMOVE_EMOJI`, only `reaction_user` is invalid.

```pawn
public DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user,
                             DCC_Emoji:emoji, DCC_MessageReactionType:type)
{
    if (type != REACTION_ADD)
        return 1;

    new ename[DCC_EMOJI_NAME_SIZE];
    DCC_GetEmojiName(emoji, ename);

    if (!strcmp(ename, "👍"))
    {
        new DCC_User:author;  // ignore self-reacts
        DCC_GetMessageAuthor(message, author);
        if (author != reaction_user)
        {
            // award some reputation here
        }
    }
    return 1;
}
```

> The emoji handle delivered to `DCC_OnMessageReaction` is **owned by the connector** and is freed after the callback returns. If you need it longer, capture the name/snowflake into your own buffers.

## Reference

```pawn
DCC_Emoji:DCC_CreateEmoji(const name[DCC_EMOJI_NAME_SIZE],
                          const snowflake[DCC_ID_SIZE] = "");
DCC_DeleteEmoji          (DCC_Emoji:emoji);
DCC_GetEmojiName         (DCC_Emoji:emoji, dest[DCC_EMOJI_NAME_SIZE],
                          maxlen = DCC_EMOJI_NAME_SIZE);

DCC_CreateReaction       (DCC_Message:message, DCC_Emoji:reaction_emoji);
DCC_DeleteMessageReaction(DCC_Message:message, DCC_Emoji:reaction_emoji = DCC_Emoji:0);

forward DCC_OnMessageReaction(DCC_Message:message, DCC_User:reaction_user,
                              DCC_Emoji:emoji, DCC_MessageReactionType:reaction_type);
```

## Reaction REST natives (by snowflake)

These work without a cached `DCC_Message:` handle. The `emoji` argument
accepts a unicode emoji (`"🙂"`), a custom emoji (`"name:id"`), or the
mention form (`"<:name:id>"`, `"<a:name:id>"`):

```pawn
native bool:DCC_AddMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_RemoveOwnMessageReaction(const channel_id[], const message_id[], const emoji[], const callback[] = "", const format[] = "", {Float, _}:...);
// The three below need MANAGE_MESSAGES.
native bool:DCC_RemoveUserMessageReaction(const channel_id[], const message_id[], const emoji[], const user_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_RemoveMessageEmojiReactions(const channel_id[], const message_id[], const emoji[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
native bool:DCC_RemoveAllMessageReactions(const channel_id[], const message_id[], const audit_reason[] = "", const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of user objects. reaction_type: -1 = default,
// DCC_REACTION_TYPE_NORMAL (0), DCC_REACTION_TYPE_BURST (1).
native bool:DCC_FetchMessageReactions(const channel_id[], const message_id[], const emoji[], reaction_type = -1, const after_user_id[] = "", limit = 25, const callback[] = "", const format[] = "", {Float, _}:...);
```

`DCC_OnMessageReactionEx` fires for every reaction event (cached or not)
with snowflakes and burst info; see [[Messages#message-forwards]].
Handle one of the legacy/Ex forwards, not both.

## Guild emoji, stickers, and soundboard

Typed REST natives (snowflake-addressed, `status`/`body` callbacks — see
[[Extended API]]):

* **Guild emoji** — `DCC_FetchGuildEmojis`, `DCC_CreateGuildEmoji`
  (image file on disk, max 256 KiB, or a `data:` URI; optional role
  restriction), `DCC_FetchGuildEmoji`, `DCC_ModifyGuildEmoji`,
  `DCC_DeleteGuildEmoji`. Cached handles:
  `DCC_GetCachedGuildEmojiCount` / `DCC_GetCachedGuildEmoji` (stable
  `DCC_Emoji:` handles owned by the gateway cache — `DCC_DeleteEmoji`
  refuses them, and passing one to `DCC_CreateReaction` does not consume
  it). `DCC_OnGuildEmojisUpdate` fires with the cache already updated.
* **Application emoji** — `DCC_FetchApplicationEmojis`,
  `DCC_CreateApplicationEmoji`, `DCC_FetchApplicationEmoji`,
  `DCC_ModifyApplicationEmoji`, `DCC_DeleteApplicationEmoji`,
  `DCC_GetCachedApplicationEmojiCount`.
* **Stickers** — `DCC_FetchGuildStickers`, `DCC_CreateGuildSticker`
  (multipart `.png`/`.apng`/`.gif`/Lottie `.json`, max 512 KiB),
  `DCC_FetchGuildSticker`, `DCC_ModifyGuildSticker`,
  `DCC_DeleteGuildSticker`, plus `DCC_FetchSticker`,
  `DCC_FetchStickerPacks`, `DCC_FetchStickerPack` for standard packs.
  Cached: `DCC_GetCachedGuildStickerCount` / `DCC_GetCachedGuildSticker`.
  Send stickers with `DCC_SendMessageEx` / `DCC_SendMessageFull`
  (`sticker_ids`, max 3 — see [[Messages#sending]]).
  Format/type constants: `DCC_STICKER_FORMAT_PNG/APNG/LOTTIE/GIF`,
  `DCC_STICKER_TYPE_STANDARD/GUILD`.
* **Soundboard** — `DCC_FetchSoundboardDefaultSounds`,
  `DCC_FetchGuildSoundboardSounds`, `DCC_CreateGuildSoundboardSound`
  (MP3/Ogg file, max 512 KiB / 5 s, or `data:` URI; volume 0.0–1.0),
  `DCC_FetchGuildSoundboardSound`, `DCC_ModifyGuildSoundboardSound`,
  `DCC_DeleteGuildSoundboardSound`, and playback via
  `DCC_SendSoundboardSound(channel_id, sound_id, source_guild_id)` —
  the bot must first join the voice channel with `DCC_UpdateVoiceState`
  (signalling only; there is no audio transport — see [[Extended API]]).
  `DCC_RequestSoundboardSounds(guild_ids_csv)` (gateway op 31, 1–100
  guilds) answers per guild through `DCC_OnSoundboardSounds`.
  Cached: `DCC_GetCachedGuildSoundCount` / `DCC_GetCachedGuildSound`
  (`guild_id ""` = default sounds). Forwards:
  `DCC_OnGuildSoundboardSoundCreate/Update/Delete`,
  `DCC_OnGuildSoundboardSoundsUpdate`, `DCC_OnSoundboardSounds`.
* **CDN URLs** — `DCC_GetEmojiCdnUrl` / `DCC_GetStickerCdnUrl` build
  asset URLs without a request (see [[Extended API]]).
