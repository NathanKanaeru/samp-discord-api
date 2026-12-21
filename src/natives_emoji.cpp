// Phase-2 emoji / sticker / soundboard natives: typed REST for
// guild emoji, guild + standard stickers, sticker packs and
// soundboard sounds, the op 31 / op 4 / op 43 gateway sends, and
// EmojiManager cache getters. See natives_emoji.hpp for the
// callback/return conventions and src/inc/emoji.inc.txt for the
// Pawn declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest in natives.cpp (via natives_message.cpp).
// It is duplicated here in miniature because that implementation
// lives in an anonymous namespace in natives.cpp; when the
// coordinator next touches both files, hoisting one shared
// RestCallback helper into a header is the clean follow-up.
// Behaviour (validation, 64 KiB body cap, 'r' rejection,
// main-thread delivery, exactly-once) is kept identical on
// purpose.

#include "natives_emoji.hpp"
#include "Network.hpp"
#include "Bot.hpp"
#include "Emoji.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef ERROR
#undef ERROR
#endif

namespace
{
	constexpr std::size_t kMaxResponseBody = 64 * 1024;
	constexpr std::size_t kMaxAuditReasonLength = 512;
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;
	// Discord upload caps: guild emoji image 256 KiB, sticker
	// file 512 KiB, soundboard sound 512 KiB.
	constexpr std::size_t kMaxEmojiImageSize = 256 * 1024;
	constexpr std::size_t kMaxStickerFileSize = 512 * 1024;
	constexpr std::size_t kMaxSoundFileSize = 512 * 1024;

	bool ShouldLogSampled(std::atomic<unsigned long long> &counter)
	{
		unsigned long long const n = counter.fetch_add(1) + 1;
		return n <= 4 || n % 256 == 0;
	}

	cell ClampDestSize(cell size)
	{
		return size < 0 ? 0 : size;
	}

	bool HasControlChars(std::string const &text)
	{
		for (unsigned char const c : text)
		{
			if (c < 0x20 || c == 0x7F)
				return true;
		}
		return false;
	}

	// ------------------------------------------------------------------
	// (status, body[], args...) callback, DCC_SendRestRequest pattern.
	// ------------------------------------------------------------------
	struct EmoUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	// Optional main-thread hook run with the full (untruncated)
	// response before the Pawn callback, e.g. to refresh the
	// emoji/sticker/sound caches from a list/get/create response.
	using ResponseHook_t =
		std::function<void(unsigned int, std::string const &)>;

	struct EmoRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<EmoUserArg> args;
		ResponseHook_t hook;
	};
	using EmoRestCallback_t = std::shared_ptr<EmoRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget) so the response hook has a
	// carrier; returns false only when a named callback is invalid.
	bool PrepareEmoCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, ResponseHook_t hook,
		EmoRestCallback_t &out)
	{
		out = std::make_shared<EmoRestCallback>();
		out->amx = amx;
		out->name = cb_name;
		out->format = cb_format;
		out->hook = std::move(hook);
		if (cb_name.empty())
			return true;
		if (cb_format.size() > kMaxFormatLength)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: callback format is too long (maximum {} specifiers)",
				native_name, kMaxFormatLength);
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

		out->args.reserve(cb_format.size());
		for (std::size_t i = 0; i < cb_format.size(); ++i)
		{
			cell const param = params[param_offset + static_cast<cell>(i)];
			EmoUserArg arg;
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
				arg.kind = EmoUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = EmoUserArg::Kind::String;
				arg.string_value = amx_GetCppString(amx, param);
				if (arg.string_value.size() > kMaxCallbackStringArg)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: callback string argument is too long "
						"(maximum {} characters)",
						native_name, kMaxCallbackStringArg);
					return false;
				}
				break;
			case 'a':
			{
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
				arg.kind = EmoUserArg::Kind::Array;
				arg.array_value.assign(array_address,
					array_address + *size_address);
				break;
			}
			default:
				return false; // unreachable: Prepare() validated it
			}
			out->args.push_back(std::move(arg));
		}
		return true;
	}

	// Main thread only.
	void DeliverEmoCallback(EmoRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping emoji REST callback '{}' for unloaded "
					"script", cb->name);
			return;
		}
		if (body.size() > kMaxResponseBody)
			body.resize(kMaxResponseBody);

		std::string const format = "is" + cb->format;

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
				case EmoUserArg::Kind::Cell:
					cells += 1;
					break;
				case EmoUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case EmoUserArg::Kind::Array:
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
						"emoji REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"emoji REST callback '{}': response body truncated "
					"to {} bytes to fit the AMX heap (consider "
					"#pragma dynamic)", cb->name, body.size());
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
			case EmoUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case EmoUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case EmoUserArg::Kind::Array:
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
		amx_Release(cb->amx, allot_addr);
		if (cb_error || !prepared)
		{
			static std::atomic<unsigned long long> s_Failed{0};
			if (ShouldLogSampled(s_Failed))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"emoji REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue hook + callback delivery on the main thread. The hook
	// sees the full body; delivery truncates its own copy. A
	// throwing hook must not lose the callback.
	bool DispatchEmoResult(EmoRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		bool const queued = PawnDispatcher::Get()->Dispatch(
			[cb, status, body = std::move(body)]() mutable {
				if (cb && cb->hook)
				{
					try
					{
						cb->hook(status, body);
					}
					catch (...)
					{
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"emoji REST response hook threw; "
							"callback delivery continues");
					}
				}
				DeliverEmoCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"emoji REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}

	Http::ResponseCb_t MakeEmoResponseCallback(EmoRestCallback_t cb,
		std::string method, std::string path)
	{
		return [cb, method, path](Http::Response response) {
			if ((!cb || cb->name.empty()) && !(cb && cb->hook))
			{
				if (response.status / 100 != 2)
				{
					static std::atomic<unsigned long long> s_Failed{0};
					if (ShouldLogSampled(s_Failed))
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"emoji REST {} {} failed: status {}",
							method, path, response.status);
				}
				return;
			}
			std::string body = std::move(response.body);
			std::size_t const nul = body.find('\0');
			if (nul != std::string::npos)
				body.resize(nul);
			if (body.size() > kMaxResponseBody
				&& cb && !cb->name.empty())
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"emoji REST {} {}: response body truncated from "
					"{} to {} bytes for callback '{}'",
					method, path, body.size(), kMaxResponseBody, cb->name);
			}
			DispatchEmoResult(cb, response.status, std::move(body));
		};
	}

	// Prepare the callback and queue a JSON request. Arguments
	// must already be validated by the caller.
	cell QueueEmoRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string body,
		std::string audit_reason, std::string const &cb_name,
		std::string const &cb_format, cell param_offset,
		ResponseHook_t hook = nullptr)
	{
		EmoRestCallback_t cb;
		if (!PrepareEmoCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, std::move(hook), cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		Network::Get()->Http().Request(method, path, body,
			MakeEmoResponseCallback(cb, method, path), std::move(options));
		return 1;
	}

	std::string DumpJson(json const &data)
	{
		std::string out;
		utils::TryDumpJson(data, out);
		return out;
	}

	// ------------------------------------------------------------------
	// Cache-refresh hooks. Each runs on the main thread before the
	// Pawn callback and only acts on a 2xx response.
	// ------------------------------------------------------------------
	json ParseHookBody(unsigned int status, std::string const &body)
	{
		if (status / 100 != 2 || body.empty()
			|| body.size() > 1024 * 1024)
			return json();
		json const data = utils::ParseJsonSafe(body);
		return data.is_discarded() ? json() : data;
	}

	ResponseHook_t EmojiListHook(std::string guild_id)
	{
		return [guild_id](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_array() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->ReplaceGuildEmojis(guild_id, data);
		};
	}

	ResponseHook_t EmojiObjectHook(std::string guild_id)
	{
		return [guild_id](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_object() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->UpsertGuildEmoji(guild_id, data);
		};
	}

	ResponseHook_t ApplicationEmojiListHook(std::string application_id)
	{
		return [application_id](unsigned int status,
			std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_array() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->ReplaceApplicationEmojis(
					application_id, data);
		};
	}

	ResponseHook_t ApplicationEmojiObjectHook(
		std::string application_id)
	{
		return [application_id](unsigned int status,
			std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_object() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->UpsertApplicationEmoji(
					application_id, data);
		};
	}

	ResponseHook_t StickerListHook(std::string guild_id)
	{
		return [guild_id](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_array() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->ReplaceGuildStickers(guild_id, data);
		};
	}

	ResponseHook_t StickerObjectHook(std::string guild_id_hint)
	{
		return [guild_id_hint](unsigned int status,
			std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_object() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->UpsertSticker(data, guild_id_hint);
		};
	}

	// GET /sticker-packs wraps the packs; GET /sticker-packs/{id}
	// is one pack object. Cache every sticker they carry.
	ResponseHook_t StickerPacksHook(bool wrapped)
	{
		return [wrapped](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			EmojiManager *mgr = EmojiManager::Peek();
			if (mgr == nullptr || !data.is_object())
				return;
			auto cache_pack = [mgr](json const &pack) {
				if (!pack.is_object()
					|| !utils::IsValidJson(pack, "stickers",
						json::value_t::array))
					return;
				for (auto const &sticker : pack["stickers"])
					mgr->UpsertSticker(sticker, std::string());
			};
			if (wrapped)
			{
				if (utils::IsValidJson(data, "sticker_packs",
						json::value_t::array))
				{
					for (auto const &pack : data["sticker_packs"])
						cache_pack(pack);
				}
			}
			else
			{
				cache_pack(data);
			}
		};
	}

	ResponseHook_t SoundListHook(std::string guild_id)
	{
		return [guild_id](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			// Guild sounds come as {"items":[...]}; default sounds
			// are a bare array. Accept both shapes.
			json const &sounds = data.is_object() && data.find("items") != data.end()
				? data["items"] : data;
			if (sounds.is_array() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->ReplaceGuildSounds(guild_id, sounds);
		};
	}

	ResponseHook_t SoundObjectHook()
	{
		return [](unsigned int status, std::string const &body) {
			json const data = ParseHookBody(status, body);
			if (data.is_object() && EmojiManager::Peek() != nullptr)
				EmojiManager::Peek()->UpsertSound(data);
		};
	}
} // namespace

namespace
{
	// ------------------------------------------------------------------
	// Input validation. Every failure logs through LogNative and
	// makes the native return 0 without sending anything.
	// ------------------------------------------------------------------
	bool ValidateSnowflake(std::string const &value, const char *native_name,
		const char *what)
	{
		if (utils::IsValidSnowflake(value))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: invalid {} '{}' (expected a snowflake id string)",
			native_name, what, utils::TruncateForLog(value, 64));
		return false;
	}

	bool ValidateOptionalSnowflake(std::string const &value,
		const char *native_name, const char *what)
	{
		return value.empty()
			|| ValidateSnowflake(value, native_name, what);
	}

	bool ValidateAuditReason(std::string const &audit_reason,
		const char *native_name)
	{
		if (audit_reason.size() <= kMaxAuditReasonLength
			&& !HasControlChars(audit_reason))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: audit reason must be at most {} characters without "
			"control characters", native_name, kMaxAuditReasonLength);
		return false;
	}

	// Strict UTF-8 check + codepoint count (Discord limits names
	// by characters, not bytes).
	bool Utf8Codepoints(std::string const &text, std::size_t &count)
	{
		count = 0;
		std::size_t i = 0;
		while (i < text.size())
		{
			unsigned char const c =
				static_cast<unsigned char>(text[i]);
			std::size_t extra = 0;
			std::uint32_t value = 0;
			if (c < 0x80)
			{
				value = c;
			}
			else if ((c & 0xE0) == 0xC0)
			{
				extra = 1;
				value = c & 0x1F;
			}
			else if ((c & 0xF0) == 0xE0)
			{
				extra = 2;
				value = c & 0x0F;
			}
			else if ((c & 0xF8) == 0xF0)
			{
				extra = 3;
				value = c & 0x07;
			}
			else
			{
				return false;
			}
			if (extra > 0 && i + extra >= text.size())
				return false;
			for (std::size_t j = 1; j <= extra; ++j)
			{
				unsigned char const cont =
					static_cast<unsigned char>(text[i + j]);
				if ((cont & 0xC0) != 0x80)
					return false;
				value = (value << 6) | (cont & 0x3F);
			}
			if ((extra == 1 && value < 0x80)
				|| (extra == 2 && value < 0x800)
				|| (extra == 3 && value < 0x10000)
				|| value > 0x10FFFF
				|| (value >= 0xD800 && value <= 0xDFFF))
				return false;
			++count;
			i += extra + 1;
		}
		return true;
	}

	bool ValidateText(std::string const &text, std::size_t min_codepoints,
		std::size_t max_codepoints, const char *native_name,
		const char *what)
	{
		std::size_t count = 0;
		if (!Utf8Codepoints(text, count) || HasControlChars(text))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is not valid UTF-8 or contains control "
				"characters", native_name, what);
			return false;
		}
		if (count < min_codepoints || count > max_codepoints)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be between {} and {} characters, got {}",
				native_name, what, min_codepoints, max_codepoints,
				count);
			return false;
		}
		return true;
	}

	// Sticker description: empty, or 2-100 characters.
	bool ValidateStickerDescription(std::string const &description,
		const char *native_name)
	{
		std::size_t count = 0;
		if (!Utf8Codepoints(description, count)
			|| HasControlChars(description)
			|| count == 1 || count > 100)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: description must be empty or between 2 and "
				"100 characters", native_name);
			return false;
		}
		return true;
	}

	// Guild emoji names: 2-32 characters, alphanumeric + underscore.
	bool ValidateEmojiName(std::string const &name,
		const char *native_name)
	{
		bool ok = name.size() >= 2 && name.size() <= 32;
		for (char const c : name)
		{
			ok = ok
				&& (std::isalnum(static_cast<unsigned char>(c))
					|| c == '_');
		}
		if (ok)
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: invalid emoji name '{}' (2-32 characters, letters, "
			"digits and underscores only)",
			native_name, utils::TruncateForLog(name, 64));
		return false;
	}

	// Comma-separated snowflakes ("111,222,333"); spaces around an
	// entry are ignored, duplicates are dropped keeping order.
	bool ParseSnowflakeCsv(std::string const &csv, std::size_t min_count,
		std::size_t max_count, std::vector<std::string> &out,
		const char *native_name, const char *what)
	{
		out.clear();
		std::size_t start = 0;
		while (start <= csv.size())
		{
			std::size_t const comma = csv.find(',', start);
			std::string entry = csv.substr(start,
				comma == std::string::npos ? std::string::npos
					: comma - start);
			std::size_t const first = entry.find_first_not_of(" \t");
			std::size_t const last = entry.find_last_not_of(" \t");
			entry = first == std::string::npos
				? std::string()
				: entry.substr(first, last - first + 1);
			if (!entry.empty())
			{
				if (!ValidateSnowflake(entry, native_name, what))
					return false;
				bool duplicate = false;
				for (auto const &seen : out)
					duplicate = duplicate || seen == entry;
				if (!duplicate)
					out.push_back(entry);
			}
			if (comma == std::string::npos)
				break;
			start = comma + 1;
		}
		if (out.size() < min_count || out.size() > max_count)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must contain between {} and {} ids, got {}",
				native_name, what, min_count, max_count, out.size());
			return false;
		}
		return true;
	}

	// Pawn Float: argument (IEEE-754 bits in a cell).
	float CellToFloat(cell value)
	{
		float result = 0.0f;
		static_assert(sizeof(result) == sizeof(value),
			"cell must be 32-bit");
		std::memcpy(&result, &value, sizeof(result));
		return result;
	}

	// Volume: -1.0 = leave unset/unchanged, otherwise 0.0-1.0.
	bool ValidateVolume(float volume, const char *native_name)
	{
		if (volume == -1.0f
			|| (std::isfinite(volume) && volume >= 0.0f
				&& volume <= 1.0f))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: volume must be -1.0 (unset) or between 0.0 and "
			"1.0, got {}", native_name, volume);
		return false;
	}

	// ------------------------------------------------------------------
	// File / data-URI handling for emoji images and sounds.
	// ------------------------------------------------------------------
	bool ReadUploadFile(std::string const &file_path,
		std::size_t max_size, std::string &data,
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
		if (size <= 0
			|| static_cast<unsigned long long>(size) > max_size)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: file '{}' is {} bytes, maximum is {}",
				native_name, file_path,
				static_cast<long long>(size), max_size);
			return false;
		}
		data.assign(static_cast<std::size_t>(size), '\0');
		in.seekg(0, std::ios::beg);
		if (!in.read(&data[0], size))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: cannot read file '{}'", native_name, file_path);
			data.clear();
			return false;
		}
		return true;
	}

	std::string Base64Encode(std::string const &data)
	{
		static const char table[] =
			"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
			"0123456789+/";
		std::string out;
		out.reserve(((data.size() + 2) / 3) * 4);
		std::size_t i = 0;
		while (i + 3 <= data.size())
		{
			std::uint32_t const n =
				(static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i])) << 16)
				| (static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i + 1])) << 8)
				| static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i + 2]));
			out.push_back(table[(n >> 18) & 63]);
			out.push_back(table[(n >> 12) & 63]);
			out.push_back(table[(n >> 6) & 63]);
			out.push_back(table[n & 63]);
			i += 3;
		}
		std::size_t const rest = data.size() - i;
		if (rest == 1)
		{
			std::uint32_t const n =
				static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i])) << 16;
			out.push_back(table[(n >> 18) & 63]);
			out.push_back(table[(n >> 12) & 63]);
			out += "==";
		}
		else if (rest == 2)
		{
			std::uint32_t const n =
				(static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i])) << 16)
				| (static_cast<std::uint32_t>(
					static_cast<unsigned char>(data[i + 1])) << 8);
			out.push_back(table[(n >> 18) & 63]);
			out.push_back(table[(n >> 12) & 63]);
			out.push_back(table[(n >> 6) & 63]);
			out.push_back('=');
		}
		return out;
	}

	bool StartsWith(std::string const &data, const char *prefix,
		std::size_t length)
	{
		return data.size() >= length
			&& data.compare(0, length, prefix, length) == 0;
	}

	// Image MIME type from magic bytes (extension is not trusted).
	// Empty = not a PNG/JPEG/GIF/WebP image.
	std::string SniffImageMime(std::string const &data)
	{
		if (StartsWith(data, "\x89PNG\r\n\x1A\n", 8))
			return "image/png";
		if (StartsWith(data, "\xFF\xD8\xFF", 3))
			return "image/jpeg";
		if (StartsWith(data, "GIF87a", 6)
			|| StartsWith(data, "GIF89a", 6))
			return "image/gif";
		if (data.size() >= 12 && StartsWith(data, "RIFF", 4)
			&& data.compare(8, 4, "WEBP") == 0)
			return "image/webp";
		return std::string();
	}

	// Audio MIME type from magic bytes: MP3 (ID3 tag or MPEG
	// frame sync) or Ogg. Empty = neither.
	std::string SniffAudioMime(std::string const &data)
	{
		if (StartsWith(data, "OggS", 4))
			return "audio/ogg";
		if (StartsWith(data, "ID3", 3))
			return "audio/mpeg";
		if (data.size() >= 2
			&& static_cast<unsigned char>(data[0]) == 0xFF
			&& (static_cast<unsigned char>(data[1]) & 0xE0) == 0xE0)
			return "audio/mpeg";
		return std::string();
	}

	bool IsValidBase64(std::string const &text)
	{
		if (text.empty() || text.size() % 4 != 0)
			return false;
		std::size_t padding = 0;
		for (std::size_t i = 0; i < text.size(); ++i)
		{
			char const c = text[i];
			if (c == '=')
			{
				++padding;
				if (padding > 2 || i < text.size() - 2)
					return false;
			}
			else if (padding > 0
				|| !(std::isalnum(static_cast<unsigned char>(c))
					|| c == '+' || c == '/'))
			{
				return false;
			}
		}
		return true;
	}

	// Validate a caller-supplied data URI against the allowed
	// MIME types and the decoded-size cap. The URI is sent as-is.
	bool ValidateDataUri(std::string const &uri,
		std::vector<std::string> const &allowed_mimes,
		std::size_t max_decoded_size, const char *native_name,
		const char *what)
	{
		for (auto const &mime : allowed_mimes)
		{
			std::string const prefix = "data:" + mime + ";base64,";
			if (uri.compare(0, prefix.size(), prefix) != 0)
				continue;
			std::string const payload = uri.substr(prefix.size());
			// Decoded size is at most 3/4 of the payload length.
			if (IsValidBase64(payload)
				&& payload.size() / 4 * 3 <= max_decoded_size)
				return true;
			break;
		}
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be a base64 data URI (data:<mime>;base64,...) "
			"with an allowed type and at most {} decoded bytes",
			native_name, what, max_decoded_size);
		return false;
	}

	// Resolve the (file, data_uri) pair shared by emoji-image and
	// sound uploads into the data URI Discord expects. Exactly
	// one of the two must be given (checked by the caller before
	// the callback is prepared). Returns false on a local file
	// problem; the caller reports it through the callback as
	// status 0, mirroring DCC_SendMessageWithAttachment.
	bool ResolveDataUri(std::string const &file_path,
		std::string const &data_uri, bool audio,
		std::size_t max_size, std::string &out,
		const char *native_name)
	{
		if (!data_uri.empty())
		{
			out = data_uri;
			return true;
		}
		std::string data;
		if (!ReadUploadFile(file_path, max_size, data, native_name))
			return false;
		std::string const mime = audio ? SniffAudioMime(data)
			: SniffImageMime(data);
		if (mime.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: file '{}' is not a supported {} type",
				native_name, file_path,
				audio ? "audio (MP3/Ogg)" : "image (PNG/JPEG/GIF/WebP)");
			return false;
		}
		out = "data:" + mime + ";base64," + Base64Encode(data);
		return true;
	}

	// Argument-shape check for the (file, data_uri) pair, run
	// before the callback is prepared: exactly one source, a
	// plausible path, and a valid data URI when given.
	bool ValidateUploadSource(std::string const &file_path,
		std::string const &data_uri, bool audio,
		std::size_t max_size, const char *native_name)
	{
		if (file_path.empty() == data_uri.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: give exactly one of the file path and the "
				"data URI", native_name);
			return false;
		}
		if (!file_path.empty()
			&& (file_path.size() > 1024 || HasControlChars(file_path)))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid file path", native_name);
			return false;
		}
		if (!data_uri.empty())
		{
			std::vector<std::string> const mimes = audio
				? std::vector<std::string>{"audio/mpeg", "audio/ogg"}
				: std::vector<std::string>{"image/png", "image/jpeg",
					"image/gif", "image/webp"};
			return ValidateDataUri(data_uri, mimes, max_size,
				native_name, audio ? "sound_data_uri" : "image_data_uri");
		}
		return true;
	}

	std::string GuildEmojiPath(std::string const &guild_id,
		std::string const &emoji_id)
	{
		return "/guilds/" + guild_id + "/emojis/" + emoji_id;
	}

	std::string GuildStickerPath(std::string const &guild_id,
		std::string const &sticker_id)
	{
		return "/guilds/" + guild_id + "/stickers/" + sticker_id;
	}

	std::string GuildSoundPath(std::string const &guild_id,
		std::string const &sound_id)
	{
		return "/guilds/" + guild_id + "/soundboard-sounds/" + sound_id;
	}
} // namespace


namespace
{
	// Resolve an application_id argument: "" means this bot's
	// application (learned at READY), same rule as the automod
	// domain. False + invalid=true is a plain validation failure
	// (return 0, no callback); false + invalid=false means the
	// id is not known yet (answer status 0 via callback).
	bool ResolveApplicationId(std::string const &given,
		std::string &out, bool &invalid, const char *native_name)
	{
		invalid = false;
		out.clear();
		if (!given.empty())
		{
			if (!ValidateSnowflake(given, native_name,
					"application_id"))
			{
				invalid = true;
				return false;
			}
			out = given;
			return true;
		}
		out = ThisBot::Get()->GetApplicationID();
		if (out.empty() || !utils::IsValidSnowflake(out))
		{
			out.clear();
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: application id is not known yet (bot not "
				"ready); pass application_id explicitly or retry "
				"after READY", native_name);
			return false;
		}
		return true;
	}

	// Local failure after validation (application id unknown):
	// callback fires exactly once with status 0 and the native
	// returns true; fire-and-forget returns false.
	cell DeliverEmoLocalFailure(AMX *amx, cell *params,
		const char *native_name, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		if (cb_name.empty())
			return 0;
		EmoRestCallback_t cb;
		if (!PrepareEmoCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, nullptr, cb))
			return 0;
		return DispatchEmoResult(cb, 0, std::string()) ? 1 : 0;
	}

	std::string ApplicationEmojiPath(std::string const &application_id,
		std::string const &emoji_id)
	{
		return "/applications/" + application_id + "/emojis/"
			+ emoji_id;
	}
} // namespace

// ---------------------------------------------------------------------------
// Application emoji (wave C3)
// ---------------------------------------------------------------------------

// native bool:DCC_FetchApplicationEmojis(
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /applications/{id}/emojis; body is a JSON array of emoji
// objects ({"items":[...]} wrapping is NOT used here). The
// application emoji cache is replaced from it before the
// callback. application_id "" = this bot's application.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationEmojis, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationEmojis",
		params, "sss");
	std::string const cb_name = amx_GetCppString(amx, params[2]);
	std::string const cb_format = amx_GetCppString(amx, params[3]);
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid, "DCC_FetchApplicationEmojis"))
	{
		if (invalid)
			return 0;
		return DeliverEmoLocalFailure(amx, params,
			"DCC_FetchApplicationEmojis", cb_name, cb_format, 4);
	}
	return QueueEmoRequest(amx, params,
		"DCC_FetchApplicationEmojis", "GET",
		"/applications/" + application_id + "/emojis", "", "",
		cb_name, cb_format, 4,
		ApplicationEmojiListHook(application_id));
}

// native bool:DCC_CreateApplicationEmoji(
//     const application_id[], const name[],
//     const image_file[] = "", const image_data_uri[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /applications/{id}/emojis. Same image rules as guild
// emoji (exactly one of file/data-URI, PNG/JPEG/GIF/WebP,
// max 256 KiB); no roles field (application emoji are usable
// everywhere the app is). Body is the created emoji object and
// the cache is refreshed before the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateApplicationEmoji, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateApplicationEmoji",
		params, "sssssss");
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const image_file = amx_GetCppString(amx, params[3]);
	std::string const image_data_uri =
		amx_GetCppString(amx, params[4]);
	std::string const audit_reason = amx_GetCppString(amx, params[5]);
	std::string const cb_name = amx_GetCppString(amx, params[6]);
	std::string const cb_format = amx_GetCppString(amx, params[7]);

	if (!ValidateEmojiName(name, "DCC_CreateApplicationEmoji")
		|| !ValidateUploadSource(image_file, image_data_uri, false,
			kMaxEmojiImageSize, "DCC_CreateApplicationEmoji")
		|| !ValidateAuditReason(audit_reason,
			"DCC_CreateApplicationEmoji"))
		return 0;

	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid, "DCC_CreateApplicationEmoji"))
	{
		if (invalid)
			return 0;
		return DeliverEmoLocalFailure(amx, params,
			"DCC_CreateApplicationEmoji", cb_name, cb_format, 8);
	}

	EmoRestCallback_t cb;
	if (!PrepareEmoCallback(amx, cb_name, cb_format, params, 8,
			"DCC_CreateApplicationEmoji",
			ApplicationEmojiObjectHook(application_id), cb))
		return 0;

	std::string image_uri;
	if (!ResolveDataUri(image_file, image_data_uri, false,
			kMaxEmojiImageSize, image_uri,
			"DCC_CreateApplicationEmoji"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchEmoResult(cb, 0, std::string()) ? 1 : 0;
	}

	json payload = {
		{"name", name},
		{"image", image_uri},
	};
	std::string const path =
		"/applications/" + application_id + "/emojis";
	Http::RequestOptions options;
	options.audit_reason = audit_reason;
	Network::Get()->Http().Request("POST", path, DumpJson(payload),
		MakeEmoResponseCallback(cb, "POST", path),
		std::move(options));
	return 1;
}

// native bool:DCC_FetchApplicationEmoji(
//     const application_id[], const emoji_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationEmoji, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationEmoji",
		params, "ssss");
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	std::string const cb_name = amx_GetCppString(amx, params[3]);
	std::string const cb_format = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(emoji_id, "DCC_FetchApplicationEmoji",
			"emoji_id"))
		return 0;
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid, "DCC_FetchApplicationEmoji"))
	{
		if (invalid)
			return 0;
		return DeliverEmoLocalFailure(amx, params,
			"DCC_FetchApplicationEmoji", cb_name, cb_format, 5);
	}
	return QueueEmoRequest(amx, params, "DCC_FetchApplicationEmoji",
		"GET", ApplicationEmojiPath(application_id, emoji_id), "",
		"", cb_name, cb_format, 5,
		ApplicationEmojiObjectHook(application_id));
}

// native bool:DCC_ModifyApplicationEmoji(
//     const application_id[], const emoji_id[], const name[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH; name is the only editable field and is required.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyApplicationEmoji, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyApplicationEmoji",
		params, "ssssss");
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	std::string const audit_reason = amx_GetCppString(amx, params[4]);
	std::string const cb_name = amx_GetCppString(amx, params[5]);
	std::string const cb_format = amx_GetCppString(amx, params[6]);
	if (!ValidateSnowflake(emoji_id, "DCC_ModifyApplicationEmoji",
			"emoji_id")
		|| !ValidateEmojiName(name, "DCC_ModifyApplicationEmoji")
		|| !ValidateAuditReason(audit_reason,
			"DCC_ModifyApplicationEmoji"))
		return 0;
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid, "DCC_ModifyApplicationEmoji"))
	{
		if (invalid)
			return 0;
		return DeliverEmoLocalFailure(amx, params,
			"DCC_ModifyApplicationEmoji", cb_name, cb_format, 7);
	}
	json payload = {{"name", name}};
	return QueueEmoRequest(amx, params, "DCC_ModifyApplicationEmoji",
		"PATCH", ApplicationEmojiPath(application_id, emoji_id),
		DumpJson(payload), audit_reason, cb_name, cb_format, 7,
		ApplicationEmojiObjectHook(application_id));
}

// native bool:DCC_DeleteApplicationEmoji(
//     const application_id[], const emoji_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// 204, empty body. The cached copy is evicted on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteApplicationEmoji, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteApplicationEmoji",
		params, "sssss");
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	std::string const cb_name = amx_GetCppString(amx, params[4]);
	std::string const cb_format = amx_GetCppString(amx, params[5]);
	if (!ValidateSnowflake(emoji_id, "DCC_DeleteApplicationEmoji",
			"emoji_id")
		|| !ValidateAuditReason(audit_reason,
			"DCC_DeleteApplicationEmoji"))
		return 0;
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid, "DCC_DeleteApplicationEmoji"))
	{
		if (invalid)
			return 0;
		return DeliverEmoLocalFailure(amx, params,
			"DCC_DeleteApplicationEmoji", cb_name, cb_format, 6);
	}
	ResponseHook_t hook = [application_id, emoji_id](
		unsigned int status, std::string const &) {
		if (status / 100 == 2 && EmojiManager::Peek() != nullptr)
			EmojiManager::Peek()->RemoveApplicationEmoji(
				application_id, emoji_id);
	};
	return QueueEmoRequest(amx, params, "DCC_DeleteApplicationEmoji",
		"DELETE", ApplicationEmojiPath(application_id, emoji_id),
		"", audit_reason, cb_name, cb_format, 6, std::move(hook));
}

// ---------------------------------------------------------------------------
// Guild emoji
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildEmojis(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of emoji objects; the guild emoji cache
// is replaced from it before the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildEmojis, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildEmojis", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildEmojis", "guild_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchGuildEmojis", "GET",
		"/guilds/" + guild_id + "/emojis", "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4, EmojiListHook(guild_id));
}

// native bool:DCC_CreateGuildEmoji(const guild_id[], const name[],
//     const image_file[] = "", const image_data_uri[] = "",
//     const roles[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Exactly one image source: a PNG/JPEG/GIF/WebP file on the
// server disk (max 256 KiB, type sniffed from magic bytes) or a
// ready "data:image/...;base64,..." URI. roles is a
// comma-separated role-id list restricting who may use the
// emoji ("" = everyone). Body is the created emoji object.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildEmoji, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildEmoji", params,
		"ssssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const image_file = amx_GetCppString(amx, params[3]);
	std::string const image_data_uri = amx_GetCppString(amx, params[4]);
	std::string const audit_reason = amx_GetCppString(amx, params[6]);
	std::string const cb_name = amx_GetCppString(amx, params[7]);
	std::string const cb_format = amx_GetCppString(amx, params[8]);

	std::vector<std::string> roles;
	if (!ValidateSnowflake(guild_id, "DCC_CreateGuildEmoji", "guild_id")
		|| !ValidateEmojiName(name, "DCC_CreateGuildEmoji")
		|| !ValidateUploadSource(image_file, image_data_uri, false,
			kMaxEmojiImageSize, "DCC_CreateGuildEmoji")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[5]), 0, 100,
			roles, "DCC_CreateGuildEmoji", "roles")
		|| !ValidateAuditReason(audit_reason, "DCC_CreateGuildEmoji"))
		return 0;

	EmoRestCallback_t cb;
	if (!PrepareEmoCallback(amx, cb_name, cb_format, params, 9,
			"DCC_CreateGuildEmoji", EmojiObjectHook(guild_id), cb))
		return 0;

	std::string image_uri;
	if (!ResolveDataUri(image_file, image_data_uri, false,
			kMaxEmojiImageSize, image_uri, "DCC_CreateGuildEmoji"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchEmoResult(cb, 0, std::string()) ? 1 : 0;
	}

	json payload = {
		{"name", name},
		{"image", image_uri},
	};
	if (!roles.empty())
		payload["roles"] = roles;

	std::string const path = "/guilds/" + guild_id + "/emojis";
	Http::RequestOptions options;
	options.audit_reason = audit_reason;
	Network::Get()->Http().Request("POST", path, DumpJson(payload),
		MakeEmoResponseCallback(cb, "POST", path), std::move(options));
	return 1;
}

// native bool:DCC_FetchGuildEmoji(const guild_id[],
//     const emoji_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildEmoji, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildEmoji", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildEmoji", "guild_id")
		|| !ValidateSnowflake(emoji_id, "DCC_FetchGuildEmoji", "emoji_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchGuildEmoji", "GET",
		GuildEmojiPath(guild_id, emoji_id), "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, EmojiObjectHook(guild_id));
}

// native bool:DCC_ModifyGuildEmoji(const guild_id[],
//     const emoji_id[], const name[] = "", const roles[] = "",
//     bool:set_roles = false, const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// name "" leaves the name unchanged. Roles are only sent when
// set_roles is true (roles "" then clears the restriction).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildEmoji, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildEmoji", params,
		"ssssdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	bool const set_roles = params[5] != 0;
	std::string const audit_reason = amx_GetCppString(amx, params[6]);

	std::vector<std::string> roles;
	if (!ValidateSnowflake(guild_id, "DCC_ModifyGuildEmoji", "guild_id")
		|| !ValidateSnowflake(emoji_id, "DCC_ModifyGuildEmoji", "emoji_id")
		|| (!name.empty()
			&& !ValidateEmojiName(name, "DCC_ModifyGuildEmoji"))
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[4]), 0, 100,
			roles, "DCC_ModifyGuildEmoji", "roles")
		|| !ValidateAuditReason(audit_reason, "DCC_ModifyGuildEmoji"))
		return 0;
	if (name.empty() && !set_roles)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildEmoji: nothing to modify (give a name "
			"and/or set_roles)");
		return 0;
	}

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (set_roles)
		payload["roles"] = roles;

	return QueueEmoRequest(amx, params, "DCC_ModifyGuildEmoji", "PATCH",
		GuildEmojiPath(guild_id, emoji_id), DumpJson(payload),
		audit_reason,
		amx_GetCppString(amx, params[7]),
		amx_GetCppString(amx, params[8]), 9, EmojiObjectHook(guild_id));
}

// native bool:DCC_DeleteGuildEmoji(const guild_id[],
//     const emoji_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// 204, empty body. The cached copy is evicted on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildEmoji, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildEmoji", params,
		"sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const emoji_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(guild_id, "DCC_DeleteGuildEmoji", "guild_id")
		|| !ValidateSnowflake(emoji_id, "DCC_DeleteGuildEmoji", "emoji_id")
		|| !ValidateAuditReason(audit_reason, "DCC_DeleteGuildEmoji"))
		return 0;

	ResponseHook_t hook = [guild_id, emoji_id](unsigned int status,
		std::string const &) {
		if (status / 100 == 2 && EmojiManager::Peek() != nullptr)
			EmojiManager::Peek()->RemoveGuildEmoji(guild_id, emoji_id);
	};
	return QueueEmoRequest(amx, params, "DCC_DeleteGuildEmoji",
		"DELETE", GuildEmojiPath(guild_id, emoji_id), "", audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6, std::move(hook));
}

// ---------------------------------------------------------------------------
// Stickers
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildStickers(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of sticker objects; the guild sticker
// cache is replaced from it before the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildStickers, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildStickers", params,
		"sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildStickers", "guild_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchGuildStickers", "GET",
		"/guilds/" + guild_id + "/stickers", "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4, StickerListHook(guild_id));
}

namespace
{
	// Sticker file type from its extension: Discord accepts PNG,
	// APNG, GIF and Lottie (JSON). The extension decides the
	// multipart content type; Discord validates the content.
	std::string StickerContentType(std::string const &file_path)
	{
		std::size_t const dot = file_path.find_last_of('.');
		if (dot == std::string::npos)
			return std::string();
		std::string ext = file_path.substr(dot + 1);
		for (char &c : ext)
			c = static_cast<char>(
				std::tolower(static_cast<unsigned char>(c)));
		if (ext == "png")
			return "image/png";
		if (ext == "apng")
			return "image/apng";
		if (ext == "gif")
			return "image/gif";
		if (ext == "json")
			return "application/json";
		return std::string();
	}
} // namespace

// native bool:DCC_CreateGuildSticker(const guild_id[],
//     const name[], const description[], const tags[],
//     const file_path[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Multipart upload: name 2-30 chars, description "" or 2-100
// chars, tags is the related unicode emoji or custom emoji name
// (max 200 chars), file is a PNG/APNG/GIF/Lottie-JSON file on
// the server disk (max 512 KiB). Body is the created sticker.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildSticker, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildSticker", params,
		"ssssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const description = amx_GetCppString(amx, params[3]);
	std::string const tags = amx_GetCppString(amx, params[4]);
	std::string const file_path = amx_GetCppString(amx, params[5]);
	std::string const audit_reason = amx_GetCppString(amx, params[6]);
	std::string const cb_name = amx_GetCppString(amx, params[7]);
	std::string const cb_format = amx_GetCppString(amx, params[8]);

	if (!ValidateSnowflake(guild_id, "DCC_CreateGuildSticker", "guild_id")
		|| !ValidateText(name, 2, 30, "DCC_CreateGuildSticker", "name")
		|| !ValidateStickerDescription(description,
			"DCC_CreateGuildSticker")
		|| !ValidateText(tags, 1, 200, "DCC_CreateGuildSticker", "tags")
		|| !ValidateAuditReason(audit_reason, "DCC_CreateGuildSticker"))
		return 0;
	if (file_path.empty() || file_path.size() > 1024
		|| HasControlChars(file_path))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateGuildSticker: invalid file path");
		return 0;
	}
	std::string const content_type = StickerContentType(file_path);
	if (content_type.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateGuildSticker: file '{}' must end in .png, "
			".apng, .gif or .json (Lottie)", file_path);
		return 0;
	}
	std::size_t const slash = file_path.find_last_of("/\\");
	std::string const filename = slash == std::string::npos
		? file_path : file_path.substr(slash + 1);
	if (filename.empty() || filename.size() > 255
		|| filename.find_first_of("\"") != std::string::npos)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateGuildSticker: invalid filename '{}'", filename);
		return 0;
	}

	EmoRestCallback_t cb;
	if (!PrepareEmoCallback(amx, cb_name, cb_format, params, 9,
			"DCC_CreateGuildSticker", StickerObjectHook(guild_id), cb))
		return 0;

	std::string data;
	if (!ReadUploadFile(file_path, kMaxStickerFileSize, data,
			"DCC_CreateGuildSticker"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchEmoResult(cb, 0, std::string()) ? 1 : 0;
	}

	// Discord's create-sticker form fields (no payload_json).
	std::vector<Http::MultipartPart> parts;
	auto add_field = [&parts](const char *field_name,
		std::string const &value) {
		Http::MultipartPart part;
		part.name = field_name;
		part.data = value;
		parts.push_back(std::move(part));
	};
	add_field("name", name);
	add_field("description", description);
	add_field("tags", tags);
	Http::MultipartPart file_part;
	file_part.name = "file";
	file_part.filename = filename;
	file_part.content_type = content_type;
	file_part.data = std::move(data);
	parts.push_back(std::move(file_part));

	std::string const path = "/guilds/" + guild_id + "/stickers";
	Http::RequestOptions options;
	options.audit_reason = audit_reason;
	Network::Get()->Http().RequestMultipart("POST", path, "",
		std::move(parts),
		MakeEmoResponseCallback(cb, "POST", path), std::move(options));
	return 1;
}

// native bool:DCC_FetchGuildSticker(const guild_id[],
//     const sticker_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildSticker, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildSticker", params,
		"ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sticker_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildSticker", "guild_id")
		|| !ValidateSnowflake(sticker_id, "DCC_FetchGuildSticker",
			"sticker_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchGuildSticker", "GET",
		GuildStickerPath(guild_id, sticker_id), "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, StickerObjectHook(guild_id));
}

// native bool:DCC_ModifyGuildSticker(const guild_id[],
//     const sticker_id[], const name[] = "",
//     const description[] = "", bool:set_description = false,
//     const tags[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// name/tags "" leave them unchanged; the description is only
// sent when set_description is true ("" then clears it).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildSticker, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildSticker", params,
		"ssssdssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sticker_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	std::string const description = amx_GetCppString(amx, params[4]);
	bool const set_description = params[5] != 0;
	std::string const tags = amx_GetCppString(amx, params[6]);
	std::string const audit_reason = amx_GetCppString(amx, params[7]);

	if (!ValidateSnowflake(guild_id, "DCC_ModifyGuildSticker", "guild_id")
		|| !ValidateSnowflake(sticker_id, "DCC_ModifyGuildSticker",
			"sticker_id")
		|| (!name.empty()
			&& !ValidateText(name, 2, 30, "DCC_ModifyGuildSticker",
				"name"))
		|| (set_description
			&& !ValidateStickerDescription(description,
				"DCC_ModifyGuildSticker"))
		|| (!tags.empty()
			&& !ValidateText(tags, 1, 200, "DCC_ModifyGuildSticker",
				"tags"))
		|| !ValidateAuditReason(audit_reason, "DCC_ModifyGuildSticker"))
		return 0;
	if (name.empty() && !set_description && tags.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildSticker: nothing to modify (give a "
			"name, set_description and/or tags)");
		return 0;
	}

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (set_description)
		payload["description"] = description;
	if (!tags.empty())
		payload["tags"] = tags;

	return QueueEmoRequest(amx, params, "DCC_ModifyGuildSticker",
		"PATCH", GuildStickerPath(guild_id, sticker_id),
		DumpJson(payload), audit_reason,
		amx_GetCppString(amx, params[8]),
		amx_GetCppString(amx, params[9]), 10,
		StickerObjectHook(guild_id));
}

// native bool:DCC_DeleteGuildSticker(const guild_id[],
//     const sticker_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// 204, empty body. The cached copy is evicted on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildSticker, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildSticker", params,
		"sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sticker_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(guild_id, "DCC_DeleteGuildSticker", "guild_id")
		|| !ValidateSnowflake(sticker_id, "DCC_DeleteGuildSticker",
			"sticker_id")
		|| !ValidateAuditReason(audit_reason, "DCC_DeleteGuildSticker"))
		return 0;

	ResponseHook_t hook = [guild_id, sticker_id](unsigned int status,
		std::string const &) {
		if (status / 100 == 2 && EmojiManager::Peek() != nullptr)
			EmojiManager::Peek()->RemoveGuildSticker(guild_id,
				sticker_id);
	};
	return QueueEmoRequest(amx, params, "DCC_DeleteGuildSticker",
		"DELETE", GuildStickerPath(guild_id, sticker_id), "",
		audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6, std::move(hook));
}

// native bool:DCC_FetchSticker(const sticker_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Any sticker (guild or standard) by id; body is the sticker
// object, which is also cached.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchSticker, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchSticker", params, "sss");
	std::string const sticker_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(sticker_id, "DCC_FetchSticker", "sticker_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchSticker", "GET",
		"/stickers/" + sticker_id, "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4,
		StickerObjectHook(std::string()));
}

// native bool:DCC_FetchStickerPacks(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Body: {"sticker_packs":[...]} (Nitro packs). Every sticker in
// the packs is cached.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchStickerPacks, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchStickerPacks", params, "ss");
	return QueueEmoRequest(amx, params, "DCC_FetchStickerPacks", "GET",
		"/sticker-packs", "", "",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3, StickerPacksHook(true));
}

// native bool:DCC_FetchStickerPack(const pack_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is one sticker pack object; its stickers are cached.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchStickerPack, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchStickerPack", params, "sss");
	std::string const pack_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(pack_id, "DCC_FetchStickerPack", "pack_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchStickerPack", "GET",
		"/sticker-packs/" + pack_id, "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4, StickerPacksHook(false));
}

// ---------------------------------------------------------------------------
// Soundboard
// ---------------------------------------------------------------------------

// native bool:DCC_FetchSoundboardDefaultSounds(
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of default sound objects; the default
// sound cache (guild_id "" in the getters) is replaced from it.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchSoundboardDefaultSounds, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchSoundboardDefaultSounds",
		params, "ss");
	return QueueEmoRequest(amx, params,
		"DCC_FetchSoundboardDefaultSounds", "GET",
		"/soundboard-default-sounds", "", "",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3, SoundListHook(std::string()));
}

// native bool:DCC_FetchGuildSoundboardSounds(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is {"items":[sound objects]}; the guild sound cache
// is replaced from it before the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildSoundboardSounds, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildSoundboardSounds",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildSoundboardSounds",
			"guild_id"))
		return 0;

	return QueueEmoRequest(amx, params,
		"DCC_FetchGuildSoundboardSounds", "GET",
		"/guilds/" + guild_id + "/soundboard-sounds", "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4, SoundListHook(guild_id));
}

namespace
{
	// Shared emoji_id / emoji_name validation for sound create
	// and modify: at most one of the two, emoji_name is a single
	// unicode emoji (bounded, no control characters).
	bool ValidateSoundEmoji(std::string const &emoji_id,
		std::string const &emoji_name, const char *native_name)
	{
		if (!emoji_id.empty() && !emoji_name.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: give at most one of emoji_id and emoji_name",
				native_name);
			return false;
		}
		if (!ValidateOptionalSnowflake(emoji_id, native_name,
				"emoji_id"))
			return false;
		if (!emoji_name.empty()
			&& !ValidateText(emoji_name, 1, 32, native_name,
				"emoji_name"))
			return false;
		return true;
	}
} // namespace

// native bool:DCC_CreateGuildSoundboardSound(const guild_id[],
//     const name[], const sound_file[] = "",
//     const sound_data_uri[] = "", Float:volume = -1.0,
//     const emoji_id[] = "", const emoji_name[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Exactly one sound source: an MP3/Ogg file on the server disk
// (max 512 KiB, type sniffed; Discord also caps duration at
// 5 seconds) or a ready "data:audio/...;base64,..." URI.
// volume -1.0 leaves Discord's default (1.0). Body is the
// created sound object.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildSoundboardSound, 10)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildSoundboardSound",
		params, "ssssfsssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const sound_file = amx_GetCppString(amx, params[3]);
	std::string const sound_data_uri = amx_GetCppString(amx, params[4]);
	float const volume = CellToFloat(params[5]);
	std::string const emoji_id = amx_GetCppString(amx, params[6]);
	std::string const emoji_name = amx_GetCppString(amx, params[7]);
	std::string const audit_reason = amx_GetCppString(amx, params[8]);
	std::string const cb_name = amx_GetCppString(amx, params[9]);
	std::string const cb_format = amx_GetCppString(amx, params[10]);

	if (!ValidateSnowflake(guild_id, "DCC_CreateGuildSoundboardSound",
			"guild_id")
		|| !ValidateText(name, 2, 32,
			"DCC_CreateGuildSoundboardSound", "name")
		|| !ValidateUploadSource(sound_file, sound_data_uri, true,
			kMaxSoundFileSize, "DCC_CreateGuildSoundboardSound")
		|| !ValidateVolume(volume, "DCC_CreateGuildSoundboardSound")
		|| !ValidateSoundEmoji(emoji_id, emoji_name,
			"DCC_CreateGuildSoundboardSound")
		|| !ValidateAuditReason(audit_reason,
			"DCC_CreateGuildSoundboardSound"))
		return 0;

	EmoRestCallback_t cb;
	if (!PrepareEmoCallback(amx, cb_name, cb_format, params, 11,
			"DCC_CreateGuildSoundboardSound", SoundObjectHook(), cb))
		return 0;

	std::string sound_uri;
	if (!ResolveDataUri(sound_file, sound_data_uri, true,
			kMaxSoundFileSize, sound_uri,
			"DCC_CreateGuildSoundboardSound"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchEmoResult(cb, 0, std::string()) ? 1 : 0;
	}

	json payload = {
		{"name", name},
		{"sound", sound_uri},
	};
	if (volume != -1.0f)
		payload["volume"] = static_cast<double>(volume);
	if (!emoji_id.empty())
		payload["emoji_id"] = emoji_id;
	if (!emoji_name.empty())
		payload["emoji_name"] = emoji_name;

	std::string const path =
		"/guilds/" + guild_id + "/soundboard-sounds";
	Http::RequestOptions options;
	options.audit_reason = audit_reason;
	Network::Get()->Http().Request("POST", path, DumpJson(payload),
		MakeEmoResponseCallback(cb, "POST", path), std::move(options));
	return 1;
}

// native bool:DCC_FetchGuildSoundboardSound(const guild_id[],
//     const sound_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildSoundboardSound, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildSoundboardSound",
		params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sound_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildSoundboardSound",
			"guild_id")
		|| !ValidateSnowflake(sound_id, "DCC_FetchGuildSoundboardSound",
			"sound_id"))
		return 0;

	return QueueEmoRequest(amx, params, "DCC_FetchGuildSoundboardSound",
		"GET", GuildSoundPath(guild_id, sound_id), "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, SoundObjectHook());
}

// native bool:DCC_ModifyGuildSoundboardSound(const guild_id[],
//     const sound_id[], const name[] = "", Float:volume = -1.0,
//     const emoji_id[] = "", const emoji_name[] = "",
//     bool:clear_emoji = false, const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// name "" / volume -1.0 leave them unchanged. The emoji is set
// from emoji_id or emoji_name, or removed with clear_emoji.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildSoundboardSound, 10)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildSoundboardSound",
		params, "sssfssdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sound_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	float const volume = CellToFloat(params[4]);
	std::string const emoji_id = amx_GetCppString(amx, params[5]);
	std::string const emoji_name = amx_GetCppString(amx, params[6]);
	bool const clear_emoji = params[7] != 0;
	std::string const audit_reason = amx_GetCppString(amx, params[8]);

	if (!ValidateSnowflake(guild_id, "DCC_ModifyGuildSoundboardSound",
			"guild_id")
		|| !ValidateSnowflake(sound_id,
			"DCC_ModifyGuildSoundboardSound", "sound_id")
		|| (!name.empty()
			&& !ValidateText(name, 2, 32,
				"DCC_ModifyGuildSoundboardSound", "name"))
		|| !ValidateVolume(volume, "DCC_ModifyGuildSoundboardSound")
		|| !ValidateSoundEmoji(emoji_id, emoji_name,
			"DCC_ModifyGuildSoundboardSound")
		|| !ValidateAuditReason(audit_reason,
			"DCC_ModifyGuildSoundboardSound"))
		return 0;
	if (clear_emoji && (!emoji_id.empty() || !emoji_name.empty()))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildSoundboardSound: clear_emoji cannot be "
			"combined with emoji_id/emoji_name");
		return 0;
	}
	if (name.empty() && volume == -1.0f && emoji_id.empty()
		&& emoji_name.empty() && !clear_emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildSoundboardSound: nothing to modify");
		return 0;
	}

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (volume != -1.0f)
		payload["volume"] = static_cast<double>(volume);
	if (clear_emoji)
	{
		payload["emoji_id"] = nullptr;
		payload["emoji_name"] = nullptr;
	}
	else if (!emoji_id.empty())
	{
		payload["emoji_id"] = emoji_id;
	}
	else if (!emoji_name.empty())
	{
		payload["emoji_name"] = emoji_name;
	}

	return QueueEmoRequest(amx, params, "DCC_ModifyGuildSoundboardSound",
		"PATCH", GuildSoundPath(guild_id, sound_id), DumpJson(payload),
		audit_reason,
		amx_GetCppString(amx, params[9]),
		amx_GetCppString(amx, params[10]), 11, SoundObjectHook());
}

// native bool:DCC_DeleteGuildSoundboardSound(const guild_id[],
//     const sound_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// 204, empty body. The cached copy is evicted on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildSoundboardSound, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildSoundboardSound",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const sound_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(guild_id, "DCC_DeleteGuildSoundboardSound",
			"guild_id")
		|| !ValidateSnowflake(sound_id,
			"DCC_DeleteGuildSoundboardSound", "sound_id")
		|| !ValidateAuditReason(audit_reason,
			"DCC_DeleteGuildSoundboardSound"))
		return 0;

	ResponseHook_t hook = [guild_id, sound_id](unsigned int status,
		std::string const &) {
		if (status / 100 == 2 && EmojiManager::Peek() != nullptr)
			EmojiManager::Peek()->RemoveGuildSound(guild_id, sound_id);
	};
	return QueueEmoRequest(amx, params, "DCC_DeleteGuildSoundboardSound",
		"DELETE", GuildSoundPath(guild_id, sound_id), "", audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6, std::move(hook));
}

// native bool:DCC_SendSoundboardSound(const channel_id[],
//     const sound_id[], const source_guild_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Play a soundboard sound in a voice channel the bot is
// connected to (see DCC_UpdateVoiceState). source_guild_id is
// required for sounds from another guild, "" for the channel's
// own guild / default sounds. 204, empty body.
AMX_DEFINE_NATIVE_IMPL(DCC_SendSoundboardSound, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendSoundboardSound", params,
		"sssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const sound_id = amx_GetCppString(amx, params[2]);
	std::string const source_guild_id = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(channel_id, "DCC_SendSoundboardSound",
			"channel_id")
		|| !ValidateSnowflake(sound_id, "DCC_SendSoundboardSound",
			"sound_id")
		|| !ValidateOptionalSnowflake(source_guild_id,
			"DCC_SendSoundboardSound", "source_guild_id"))
		return 0;

	json payload = {{"sound_id", sound_id}};
	if (!source_guild_id.empty())
		payload["source_guild_id"] = source_guild_id;

	return QueueEmoRequest(amx, params, "DCC_SendSoundboardSound",
		"POST", "/channels/" + channel_id + "/send-soundboard-sound",
		DumpJson(payload), "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Gateway sends (op 31 / op 4 / op 43). No callback: the return
// value only reports local validation/queueing; answers arrive
// as forwards. The WebSocket API re-validates, so a false here
// and a false there mean the same thing.
// ---------------------------------------------------------------------------

// native bool:DCC_RequestSoundboardSounds(const guild_ids[]);
// Op 31: ask Discord for the soundboard sounds of 1-100 guilds
// (comma-separated). Each guild is answered by its own
// DCC_OnSoundboardSounds forward and cached before it fires.
// Chunk larger lists in Pawn.
AMX_DEFINE_NATIVE_IMPL(DCC_RequestSoundboardSounds, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RequestSoundboardSounds", params,
		"s");
	std::vector<std::string> guild_ids;
	if (!ParseSnowflakeCsv(amx_GetCppString(amx, params[1]), 1, 100,
			guild_ids, "DCC_RequestSoundboardSounds", "guild_ids"))
		return 0;

	return Network::Get()->WebSocket().RequestSoundboardSounds(
		std::move(guild_ids)) ? 1 : 0;
}

// native bool:DCC_UpdateVoiceState(const guild_id[],
//     const channel_id[] = "", bool:self_mute = false,
//     bool:self_deaf = false);
// Op 4: join/move to a voice or stage channel, or leave voice
// with channel_id "". This only signals the voice state; there
// is no voice transport (no audio send/receive), but it is what
// DCC_SendSoundboardSound needs. Discord rate-limits voice
// state updates hard -- do not spam.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateVoiceState, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UpdateVoiceState", params,
		"ssdd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const channel_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_UpdateVoiceState", "guild_id")
		|| !ValidateOptionalSnowflake(channel_id,
			"DCC_UpdateVoiceState", "channel_id"))
		return 0;

	return Network::Get()->WebSocket().UpdateVoiceState(guild_id,
		channel_id, params[3] != 0, params[4] != 0) ? 1 : 0;
}

// native bool:DCC_RequestChannelInfo(const guild_id[],
//     const fields[] = "");
// Op 43: request voice channel info for a guild. fields is a
// comma-separated subset of "status,voice_start_time" ("" =
// both). The answer arrives as DCC_OnChannelInfo.
AMX_DEFINE_NATIVE_IMPL(DCC_RequestChannelInfo, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RequestChannelInfo", params,
		"ss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const fields_csv = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_RequestChannelInfo",
			"guild_id"))
		return 0;

	std::vector<std::string> fields;
	std::size_t start = 0;
	while (start <= fields_csv.size())
	{
		std::size_t const comma = fields_csv.find(',', start);
		std::string entry = fields_csv.substr(start,
			comma == std::string::npos ? std::string::npos
				: comma - start);
		std::size_t const first = entry.find_first_not_of(" \t");
		std::size_t const last = entry.find_last_not_of(" \t");
		entry = first == std::string::npos
			? std::string()
			: entry.substr(first, last - first + 1);
		if (!entry.empty())
		{
			if (entry != "status" && entry != "voice_start_time")
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_RequestChannelInfo: unknown field '{}' "
					"(expected \"status\" and/or "
					"\"voice_start_time\")",
					utils::TruncateForLog(entry, 64));
				return 0;
			}
			bool duplicate = false;
			for (auto const &seen : fields)
				duplicate = duplicate || seen == entry;
			if (!duplicate)
				fields.push_back(entry);
		}
		if (comma == std::string::npos)
			break;
		start = comma + 1;
	}

	return Network::Get()->WebSocket().RequestChannelInfo(guild_id,
		std::move(fields)) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Cache getters (no request is sent). Counts read 0 for a guild
// with nothing cached; that is not an error, so these return
// true for any syntactically valid guild id.
// ---------------------------------------------------------------------------

namespace
{
	cell SetIntResult(AMX *amx, cell dest_param, long long value,
		const char *native_name)
	{
		cell *dest = nullptr;
		if (amx_GetAddr(amx, dest_param, &dest) != AMX_ERR_NONE
			|| dest == nullptr)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid reference", native_name);
			return 0;
		}
		*dest = static_cast<cell>(value);
		return 1;
	}

	cell SetStringResult(AMX *amx, cell dest_param, cell size_param,
		std::string const &value, const char *native_name)
	{
		if (amx_SetCppString(amx, dest_param, value,
				static_cast<std::size_t>(ClampDestSize(size_param)))
			!= AMX_ERR_NONE)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: couldn't set destination string", native_name);
			return 0;
		}
		return 1;
	}
} // namespace

// native bool:DCC_GetCachedGuildEmojiCount(const guild_id[], &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildEmojiCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildEmojiCount",
		params, "sr");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_GetCachedGuildEmojiCount",
			"guild_id"))
		return 0;
	return SetIntResult(amx, params[2],
		static_cast<long long>(
			EmojiManager::Get()->CachedGuildEmojiCount(guild_id)),
		"DCC_GetCachedGuildEmojiCount");
}

// native DCC_Emoji:DCC_GetCachedGuildEmoji(const guild_id[], offset);
// The offset-th cached guild emoji (ordered by snowflake) as a
// DCC_Emoji handle, DCC_INVALID_EMOJI when out of range. The
// handle stays valid while the guild keeps the emoji; do not
// DCC_DeleteEmoji it (the gateway owns the cache).
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildEmoji, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildEmoji", params,
		"sd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_GetCachedGuildEmoji",
			"guild_id")
		|| params[2] < 0)
		return INVALID_EMOJI_ID;
	return EmojiManager::Get()->CachedGuildEmojiAt(guild_id,
		static_cast<std::size_t>(params[2]));
}


// native bool:DCC_GetCachedApplicationEmojiCount(
//     const application_id[], &count);
// application_id "" reads this bot's application (0 when the id
// is not known yet / nothing cached; not an error).
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedApplicationEmojiCount, 2)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_GetCachedApplicationEmojiCount", params, "sr");
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid,
			"DCC_GetCachedApplicationEmojiCount"))
	{
		if (invalid)
			return 0;
		return SetIntResult(amx, params[2], 0,
			"DCC_GetCachedApplicationEmojiCount");
	}
	return SetIntResult(amx, params[2],
		static_cast<long long>(EmojiManager::Get()
			->CachedApplicationEmojiCount(application_id)),
		"DCC_GetCachedApplicationEmojiCount");
}

// native DCC_Emoji:DCC_GetCachedApplicationEmoji(
//     const application_id[], offset);
// The offset-th cached application emoji (ordered by snowflake)
// as a DCC_Emoji handle, DCC_INVALID_EMOJI when out of range.
// Do not DCC_DeleteEmoji it (the REST cache owns it).
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedApplicationEmoji, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedApplicationEmoji",
		params, "sd");
	if (params[2] < 0)
		return INVALID_EMOJI_ID;
	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[1]),
			application_id, invalid,
			"DCC_GetCachedApplicationEmoji"))
		return INVALID_EMOJI_ID;
	return EmojiManager::Get()->CachedApplicationEmojiAt(
		application_id, static_cast<std::size_t>(params[2]));
}

// native bool:DCC_GetEmojiId(DCC_Emoji:emoji, dest[],
//     max_size = sizeof dest);
// Snowflake of a custom emoji; "" for a unicode emoji.
AMX_DEFINE_NATIVE_IMPL(DCC_GetEmojiId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetEmojiId", params, "drd");
	Emoji_t const &emoji = EmojiManager::Get()->FindEmoji(
		static_cast<EmojiId_t>(params[1]));
	if (!emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_GetEmojiId: invalid emoji id '{}'", params[1]);
		return 0;
	}
	return SetStringResult(amx, params[2], params[3],
		emoji->GetSnowflake(), "DCC_GetEmojiId");
}

// native bool:DCC_IsEmojiAnimated(DCC_Emoji:emoji,
//     &bool:is_animated);
// False for locally created emoji (unknown), the real flag for
// cached guild emoji.
AMX_DEFINE_NATIVE_IMPL(DCC_IsEmojiAnimated, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsEmojiAnimated", params, "dr");
	Emoji_t const &emoji = EmojiManager::Get()->FindEmoji(
		static_cast<EmojiId_t>(params[1]));
	if (!emoji)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_IsEmojiAnimated: invalid emoji id '{}'", params[1]);
		return 0;
	}
	return SetIntResult(amx, params[2], emoji->IsAnimated() ? 1 : 0,
		"DCC_IsEmojiAnimated");
}

// native bool:DCC_GetCachedGuildStickerCount(const guild_id[],
//     &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildStickerCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildStickerCount",
		params, "sr");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_GetCachedGuildStickerCount",
			"guild_id"))
		return 0;
	return SetIntResult(amx, params[2],
		static_cast<long long>(
			EmojiManager::Get()->CachedGuildStickerCount(guild_id)),
		"DCC_GetCachedGuildStickerCount");
}

// native bool:DCC_GetCachedGuildSticker(const guild_id[], offset,
//     id_dest[], name_dest[], max_id_size = sizeof id_dest,
//     max_name_size = sizeof name_dest);
// The offset-th cached guild sticker (ordered by snowflake).
// False when out of range.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildSticker, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildSticker", params,
		"sdrrdd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_GetCachedGuildSticker",
			"guild_id")
		|| params[2] < 0)
		return 0;
	CachedSticker sticker;
	if (!EmojiManager::Get()->CachedGuildStickerAt(guild_id,
			static_cast<std::size_t>(params[2]), sticker))
		return 0;
	return SetStringResult(amx, params[3], params[5], sticker.id,
			"DCC_GetCachedGuildSticker")
		&& SetStringResult(amx, params[4], params[6], sticker.name,
			"DCC_GetCachedGuildSticker");
}

// native bool:DCC_GetCachedGuildSoundCount(const guild_id[],
//     &count);
// guild_id "" counts the cached default sounds.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildSoundCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildSoundCount",
		params, "sr");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateOptionalSnowflake(guild_id,
			"DCC_GetCachedGuildSoundCount", "guild_id"))
		return 0;
	return SetIntResult(amx, params[2],
		static_cast<long long>(
			EmojiManager::Get()->CachedGuildSoundCount(guild_id)),
		"DCC_GetCachedGuildSoundCount");
}

// native bool:DCC_GetCachedGuildSound(const guild_id[], offset,
//     id_dest[], name_dest[], max_id_size = sizeof id_dest,
//     max_name_size = sizeof name_dest);
// The offset-th cached sound (ordered by snowflake); guild_id
// "" reads the default sounds. False when out of range.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildSound, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildSound", params,
		"sdrrdd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateOptionalSnowflake(guild_id,
			"DCC_GetCachedGuildSound", "guild_id")
		|| params[2] < 0)
		return 0;
	CachedSoundboardSound sound;
	if (!EmojiManager::Get()->CachedGuildSoundAt(guild_id,
			static_cast<std::size_t>(params[2]), sound))
		return 0;
	return SetStringResult(amx, params[3], params[5], sound.id,
			"DCC_GetCachedGuildSound")
		&& SetStringResult(amx, params[4], params[6], sound.name,
			"DCC_GetCachedGuildSound");
}

const AMX_NATIVE_INFO emoji_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchApplicationEmojis)
	AMX_DEFINE_NATIVE(DCC_CreateApplicationEmoji)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationEmoji)
	AMX_DEFINE_NATIVE(DCC_ModifyApplicationEmoji)
	AMX_DEFINE_NATIVE(DCC_DeleteApplicationEmoji)
	AMX_DEFINE_NATIVE(DCC_FetchGuildEmojis)
	AMX_DEFINE_NATIVE(DCC_CreateGuildEmoji)
	AMX_DEFINE_NATIVE(DCC_FetchGuildEmoji)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildEmoji)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildEmoji)
	AMX_DEFINE_NATIVE(DCC_FetchGuildStickers)
	AMX_DEFINE_NATIVE(DCC_CreateGuildSticker)
	AMX_DEFINE_NATIVE(DCC_FetchGuildSticker)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildSticker)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildSticker)
	AMX_DEFINE_NATIVE(DCC_FetchSticker)
	AMX_DEFINE_NATIVE(DCC_FetchStickerPacks)
	AMX_DEFINE_NATIVE(DCC_FetchStickerPack)
	AMX_DEFINE_NATIVE(DCC_FetchSoundboardDefaultSounds)
	AMX_DEFINE_NATIVE(DCC_FetchGuildSoundboardSounds)
	AMX_DEFINE_NATIVE(DCC_CreateGuildSoundboardSound)
	AMX_DEFINE_NATIVE(DCC_FetchGuildSoundboardSound)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildSoundboardSound)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildSoundboardSound)
	AMX_DEFINE_NATIVE(DCC_SendSoundboardSound)
	AMX_DEFINE_NATIVE(DCC_RequestSoundboardSounds)
	AMX_DEFINE_NATIVE(DCC_UpdateVoiceState)
	AMX_DEFINE_NATIVE(DCC_RequestChannelInfo)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildEmojiCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildEmoji)
	AMX_DEFINE_NATIVE(DCC_GetCachedApplicationEmojiCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedApplicationEmoji)
	AMX_DEFINE_NATIVE(DCC_GetEmojiId)
	AMX_DEFINE_NATIVE(DCC_IsEmojiAnimated)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildStickerCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildSticker)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildSoundCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildSound)
	{nullptr, nullptr}
};
