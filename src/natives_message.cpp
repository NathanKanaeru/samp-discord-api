// Phase-2 message-domain natives: typed REST for messages,
// reactions, pins and polls, plus cached-message field getters.
// See natives_message.hpp for the callback/return conventions and
// src/inc/message.inc.txt for the Pawn declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest in natives.cpp. It is duplicated here in
// miniature because that implementation lives in an anonymous
// namespace in natives.cpp; when the coordinator next touches both
// files, hoisting one shared RestCallback helper into a header is
// the clean follow-up. Behaviour (validation, 64 KiB body cap,
// 'r' rejection, main-thread delivery, exactly-once) is kept
// identical on purpose.

#include "natives_message.hpp"
#include "Network.hpp"
#include "Message.hpp"
#include "Channel.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdint>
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
	constexpr std::size_t kMaxUploadSize = 25 * 1024 * 1024;
	constexpr std::size_t kMaxAuditReasonLength = 512;
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;
	constexpr std::size_t kMaxContentCodepoints = 2000;
	// Message flags a sender/editor may set through these natives:
	// SUPPRESS_EMBEDS (1<<2) and SUPPRESS_NOTIFICATIONS (1<<12).
	constexpr cell kSendFlagsMask = (1 << 2) | (1 << 12);
	constexpr cell kEditFlagsMask = (1 << 2);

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
	struct MsgUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	// Optional main-thread hook run with the full (untruncated)
	// response before the Pawn callback, e.g. to refresh the
	// message cache from a fetch/edit/send response.
	using ResponseHook_t =
		std::function<void(unsigned int, std::string const &)>;

	struct MsgRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<MsgUserArg> args;
		ResponseHook_t hook;
	};
	using MsgRestCallback_t = std::shared_ptr<MsgRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget) so the response hook has a
	// carrier; returns false only when a named callback is invalid.
	bool PrepareMsgCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, ResponseHook_t hook,
		MsgRestCallback_t &out)
	{
		out = std::make_shared<MsgRestCallback>();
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
			MsgUserArg arg;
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
				arg.kind = MsgUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = MsgUserArg::Kind::String;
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
				arg.kind = MsgUserArg::Kind::Array;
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
	void DeliverMsgCallback(MsgRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping message REST callback '{}' for unloaded "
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
				case MsgUserArg::Kind::Cell:
					cells += 1;
					break;
				case MsgUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case MsgUserArg::Kind::Array:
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
						"message REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"message REST callback '{}': response body truncated "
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
			case MsgUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case MsgUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case MsgUserArg::Kind::Array:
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
					"message REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue hook + callback delivery on the main thread. The hook
	// sees the full body; delivery truncates its own copy. A
	// throwing hook must not lose the callback.
	bool DispatchMsgResult(MsgRestCallback_t const &cb,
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
							"message REST response hook threw; "
							"callback delivery continues");
					}
				}
				DeliverMsgCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"message REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}

	Http::ResponseCb_t MakeMsgResponseCallback(MsgRestCallback_t cb,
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
							"message REST {} {} failed: status {}",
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
					"message REST {} {}: response body truncated from "
					"{} to {} bytes for callback '{}'",
					method, path, body.size(), kMaxResponseBody, cb->name);
			}
			DispatchMsgResult(cb, response.status, std::move(body));
		};
	}

	// Cache-refresh hook for responses that are a message object
	// (fetch / send / edit / crosspost / end-poll): merge into the
	// cached entry when there is one. Deliberately does not create
	// a cache entry -- DCC_CacheChannelMessage is the native for
	// that, with its delete-after-callback rule.
	ResponseHook_t CacheRefreshHook()
	{
		return [](unsigned int status, std::string const &body) {
			if (status / 100 != 2 || body.empty()
				|| body.size() > 1024 * 1024)
				return;
			json const data = utils::ParseJsonSafe(body);
			if (data.is_discarded() || !data.is_object())
				return;
			MessageManager::Get()->ApplyUpdate(data, false);
		};
	}

	// Prepare the callback and queue a JSON request. Arguments
	// must already be validated by the caller.
	cell QueueMsgRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string body,
		std::string audit_reason, std::string const &cb_name,
		std::string const &cb_format, cell param_offset,
		ResponseHook_t hook = nullptr)
	{
		MsgRestCallback_t cb;
		if (!PrepareMsgCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, std::move(hook), cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		Network::Get()->Http().Request(method, path, body,
			MakeMsgResponseCallback(cb, method, path), std::move(options));
		return 1;
	}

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

	bool ValidateRange(cell value, cell min_value, cell max_value,
		const char *native_name, const char *what)
	{
		if (value >= min_value && value <= max_value)
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be between {} and {}, got {}",
			native_name, what, min_value, max_value, value);
		return false;
	}

	// Strict UTF-8 check + codepoint count (Discord limits content
	// by characters, not bytes; the older natives counted bytes).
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
			if (i + extra >= text.size() && extra > 0)
				return false;
			for (std::size_t j = 1; j <= extra; ++j)
			{
				unsigned char const cont =
					static_cast<unsigned char>(text[i + j]);
				if ((cont & 0xC0) != 0x80)
					return false;
				value = (value << 6) | (cont & 0x3F);
			}
			// Overlong forms, surrogates and > U+10FFFF.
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

	bool ValidateText(std::string const &text, std::size_t max_codepoints,
		bool allow_empty, const char *native_name, const char *what)
	{
		std::size_t count = 0;
		if (!Utf8Codepoints(text, count))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is not valid UTF-8", native_name, what);
			return false;
		}
		if ((!allow_empty && count == 0) || count > max_codepoints)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be {}between 1 and {} characters, got {}",
				native_name, what, allow_empty ? "empty or " : "",
				max_codepoints, count);
			return false;
		}
		return true;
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

	// Emoji argument -> URL path segment. Accepted forms:
	//   unicode character(s)        "🙂" / "👍🏽"
	//   custom emoji                "name:123456789012345678"
	//   mention form                "<:name:id>" / "<a:name:id>"
	bool NormalizeEmoji(std::string const &emoji, std::string &segment,
		const char *native_name)
	{
		std::string value = emoji;
		if (value.size() >= 2 && value.front() == '<'
			&& value.back() == '>')
		{
			value = value.substr(1, value.size() - 2);
			if (!value.empty() && value.front() == 'a')
				value.erase(value.begin());
			if (!value.empty() && value.front() == ':')
				value.erase(value.begin());
		}

		std::size_t const colon = value.find(':');
		if (colon != std::string::npos)
		{
			std::string const name = value.substr(0, colon);
			std::string const id = value.substr(colon + 1);
			bool name_ok = name.size() >= 2 && name.size() <= 32;
			for (char const c : name)
			{
				name_ok = name_ok
					&& (std::isalnum(static_cast<unsigned char>(c))
						|| c == '_');
			}
			if (!name_ok || !utils::IsValidSnowflake(id))
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: invalid custom emoji '{}' (expected "
					"\"name:id\", \"<:name:id>\" or a unicode emoji)",
					native_name, utils::TruncateForLog(emoji, 64));
				return false;
			}
			segment = utils::UrlEncodePathSegment(name + ":" + id);
			return true;
		}

		std::size_t count = 0;
		if (value.empty() || value.size() > 64
			|| HasControlChars(value)
			|| value.find_first_of("/?#\\") != std::string::npos
			|| !Utf8Codepoints(value, count))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid emoji '{}' (expected a unicode emoji, "
				"\"name:id\" or \"<:name:id>\")",
				native_name, utils::TruncateForLog(emoji, 64));
			return false;
		}
		segment = utils::UrlEncodePathSegment(value);
		return true;
	}

	// allowed_mentions JSON object, strictly shaped:
	// {"parse":["roles","users","everyone"],"roles":[ids],
	//  "users":[ids],"replied_user":bool}
	// Empty string = omit the field (Discord default). On success
	// `out` holds the parsed object, or null when omitted.
	bool ParseAllowedMentions(std::string const &text, json &out,
		const char *native_name)
	{
		out = nullptr;
		if (text.empty())
			return true;
		if (text.size() > 8192)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: allowed_mentions_json is too long", native_name);
			return false;
		}
		json const parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: allowed_mentions_json must be a JSON object",
				native_name);
			return false;
		}
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			std::string const key = it.key();
			if (key == "parse")
			{
				if (!it.value().is_array() || it.value().size() > 3)
					return false;
				for (auto const &entry : it.value())
				{
					if (!entry.is_string()
						|| (entry.get<std::string>() != "roles"
							&& entry.get<std::string>() != "users"
							&& entry.get<std::string>() != "everyone"))
					{
						Logger::Get()->LogNative(
							samplog_LogLevel::ERROR,
							"{}: allowed_mentions parse entries must "
							"be \"roles\", \"users\" or \"everyone\"",
							native_name);
						return false;
					}
				}
			}
			else if (key == "roles" || key == "users")
			{
				if (!it.value().is_array() || it.value().size() > 100)
					return false;
				for (auto const &entry : it.value())
				{
					if (!entry.is_string()
						|| !utils::IsValidSnowflake(
							entry.get<std::string>()))
					{
						Logger::Get()->LogNative(
							samplog_LogLevel::ERROR,
							"{}: allowed_mentions {} must be snowflake "
							"id strings", native_name, key);
						return false;
					}
				}
			}
			else if (key == "replied_user")
			{
				if (!it.value().is_boolean())
					return false;
			}
			else
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown allowed_mentions key '{}'",
					native_name, key);
				return false;
			}
		}
		out = parsed;
		return true;
	}

	std::string MessagePath(std::string const &channel_id,
		std::string const &message_id)
	{
		return "/channels/" + channel_id + "/messages/" + message_id;
	}

	std::string DumpJson(json const &data)
	{
		std::string out;
		utils::TryDumpJson(data, out);
		return out;
	}

	// Shared send-payload fields for DCC_SendMessageEx and
	// DCC_SendMessageWithAttachment. Caller validates first.
	json BuildSendPayload(std::string const &channel_id,
		std::string const &content, std::string const &reply_message_id,
		bool fail_if_reply_missing, json const &allowed_mentions,
		std::vector<std::string> const &sticker_ids, cell flags,
		bool tts)
	{
		json payload = json::object();
		if (!content.empty())
			payload["content"] = content;
		if (tts)
			payload["tts"] = true;
		if (flags != 0)
			payload["flags"] = static_cast<int>(flags);
		if (!reply_message_id.empty())
		{
			payload["message_reference"] = {
				{"message_id", reply_message_id},
				{"channel_id", channel_id},
				{"fail_if_not_exists", fail_if_reply_missing},
			};
		}
		if (!allowed_mentions.is_null())
			payload["allowed_mentions"] = allowed_mentions;
		if (!sticker_ids.empty())
			payload["sticker_ids"] = sticker_ids;
		return payload;
	}

	bool ValidateSendCommon(std::string const &content,
		std::string const &reply_message_id,
		std::string const &allowed_mentions_json,
		std::string const &sticker_ids_csv, cell flags,
		bool attachment_present, const char *native_name,
		json &allowed_mentions, std::vector<std::string> &sticker_ids)
	{
		if (!ValidateText(content, kMaxContentCodepoints, true,
				native_name, "content")
			|| !ValidateOptionalSnowflake(reply_message_id,
				native_name, "reply_message_id")
			|| !ParseAllowedMentions(allowed_mentions_json,
				allowed_mentions, native_name)
			|| !ParseSnowflakeCsv(sticker_ids_csv, 0, 3, sticker_ids,
				native_name, "sticker_ids"))
			return false;
		if (flags < 0 || (flags & ~kSendFlagsMask) != 0)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: flags may only contain "
				"DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS / "
				"DCC_MESSAGE_FLAG_SUPPRESS_NOTIFICATIONS",
				native_name);
			return false;
		}
		if (content.empty() && sticker_ids.empty()
			&& !attachment_present)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: message needs content, sticker_ids or an "
				"attachment", native_name);
			return false;
		}
		return true;
	}

	bool ReadUploadFile(std::string const &file_path, std::string &data,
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
		if (size < 0
			|| static_cast<unsigned long long>(size) > kMaxUploadSize)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: file '{}' is {} bytes, maximum is {}",
				native_name, file_path,
				static_cast<long long>(size), kMaxUploadSize);
			return false;
		}
		data.assign(static_cast<std::size_t>(size), '\0');
		in.seekg(0, std::ios::beg);
		if (size > 0 && !in.read(&data[0], size))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: cannot read file '{}'", native_name, file_path);
			data.clear();
			return false;
		}
		return true;
	}

	Message_t const &FindMessageOrLog(MessageId_t message_id,
		const char *native_name)
	{
		Message_t const &message = MessageManager::Get()->Find(message_id);
		if (!message)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid message id '{}'", native_name, message_id);
		}
		return message;
	}

	bool SetRefCell(AMX *amx, cell param, cell value,
		const char *native_name)
	{
		cell *dest = nullptr;
		if (amx_GetAddr(amx, param, &dest) != AMX_ERR_NONE
			|| dest == nullptr)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid reference", native_name);
			return false;
		}
		*dest = value;
		return true;
	}
} // namespace

// ---------------------------------------------------------------------------
// Fetch / history
// ---------------------------------------------------------------------------

// native bool:DCC_FetchMessage(const channel_id[], const message_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchMessage, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchMessage", params, "ssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(channel_id, "DCC_FetchMessage", "channel_id")
		|| !ValidateSnowflake(message_id, "DCC_FetchMessage", "message_id"))
		return 0;

	return QueueMsgRequest(amx, params, "DCC_FetchMessage", "GET",
		MessagePath(channel_id, message_id), "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, CacheRefreshHook());
}

// native bool:DCC_FetchChannelMessages(const channel_id[], limit = 50,
//     const before_id[] = "", const after_id[] = "",
//     const around_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchChannelMessages, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchChannelMessages", params,
		"sdsssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	cell const limit = params[2];
	std::string const before_id = amx_GetCppString(amx, params[3]);
	std::string const after_id = amx_GetCppString(amx, params[4]);
	std::string const around_id = amx_GetCppString(amx, params[5]);
	if (!ValidateSnowflake(channel_id, "DCC_FetchChannelMessages",
			"channel_id")
		|| !ValidateRange(limit, 1, 100, "DCC_FetchChannelMessages",
			"limit")
		|| !ValidateOptionalSnowflake(before_id,
			"DCC_FetchChannelMessages", "before_id")
		|| !ValidateOptionalSnowflake(after_id,
			"DCC_FetchChannelMessages", "after_id")
		|| !ValidateOptionalSnowflake(around_id,
			"DCC_FetchChannelMessages", "around_id"))
		return 0;
	int const cursors = (before_id.empty() ? 0 : 1)
		+ (after_id.empty() ? 0 : 1) + (around_id.empty() ? 0 : 1);
	if (cursors > 1)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_FetchChannelMessages: give at most one of before_id, "
			"after_id, around_id");
		return 0;
	}

	std::string path = "/channels/" + channel_id
		+ "/messages?limit=" + std::to_string(limit);
	if (!before_id.empty())
		path += "&before=" + before_id;
	if (!after_id.empty())
		path += "&after=" + after_id;
	if (!around_id.empty())
		path += "&around=" + around_id;

	return QueueMsgRequest(amx, params, "DCC_FetchChannelMessages",
		"GET", path, "", "",
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// ---------------------------------------------------------------------------
// Send
// ---------------------------------------------------------------------------

// native bool:DCC_SendMessageEx(const channel_id[], const content[],
//     const reply_message_id[] = "", bool:fail_if_reply_missing = true,
//     const allowed_mentions_json[] = "", const sticker_ids[] = "",
//     flags = 0, bool:tts = false, const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendMessageEx, 10)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendMessageEx", params,
		"sssdssddss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const content = amx_GetCppString(amx, params[2]);
	std::string const reply_id = amx_GetCppString(amx, params[3]);
	bool const fail_if_missing = params[4] != 0;
	cell const flags = params[7];
	bool const tts = params[8] != 0;

	json allowed_mentions;
	std::vector<std::string> sticker_ids;
	if (!ValidateSnowflake(channel_id, "DCC_SendMessageEx", "channel_id")
		|| !ValidateSendCommon(content, reply_id,
			amx_GetCppString(amx, params[5]),
			amx_GetCppString(amx, params[6]), flags, false,
			"DCC_SendMessageEx", allowed_mentions, sticker_ids))
		return 0;

	json const payload = BuildSendPayload(channel_id, content, reply_id,
		fail_if_missing, allowed_mentions, sticker_ids, flags, tts);
	return QueueMsgRequest(amx, params, "DCC_SendMessageEx", "POST",
		"/channels/" + channel_id + "/messages", DumpJson(payload), "",
		amx_GetCppString(amx, params[9]),
		amx_GetCppString(amx, params[10]), 11, CacheRefreshHook());
}

// native bool:DCC_SendMessageWithAttachment(const channel_id[],
//     const content[], const file_path[], const filename[] = "",
//     const content_type[] = "", const reply_message_id[] = "",
//     const allowed_mentions_json[] = "", const sticker_ids[] = "",
//     flags = 0, const callback[] = "", const format[] = "",
//     {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendMessageWithAttachment, 11)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendMessageWithAttachment",
		params, "ssssssssdss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const content = amx_GetCppString(amx, params[2]);
	std::string const file_path = amx_GetCppString(amx, params[3]);
	std::string filename = amx_GetCppString(amx, params[4]);
	std::string content_type = amx_GetCppString(amx, params[5]);
	std::string const reply_id = amx_GetCppString(amx, params[6]);
	cell const flags = params[9];
	std::string const cb_name = amx_GetCppString(amx, params[10]);
	std::string const cb_format = amx_GetCppString(amx, params[11]);

	json allowed_mentions;
	std::vector<std::string> sticker_ids;
	if (!ValidateSnowflake(channel_id, "DCC_SendMessageWithAttachment",
			"channel_id")
		|| !ValidateSendCommon(content, reply_id,
			amx_GetCppString(amx, params[7]),
			amx_GetCppString(amx, params[8]), flags, true,
			"DCC_SendMessageWithAttachment", allowed_mentions,
			sticker_ids))
		return 0;
	if (file_path.empty() || HasControlChars(file_path))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SendMessageWithAttachment: invalid file path");
		return 0;
	}
	if (filename.empty())
	{
		std::size_t const slash = file_path.find_last_of("/\\");
		filename = slash == std::string::npos
			? file_path : file_path.substr(slash + 1);
	}
	if (filename.empty() || filename.size() > 255
		|| filename.find_first_of("/\\\"") != std::string::npos
		|| HasControlChars(filename))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SendMessageWithAttachment: invalid filename '{}'",
			filename);
		return 0;
	}
	if (content_type.empty())
		content_type = "application/octet-stream";
	if (content_type.size() > 128
		|| content_type.find_first_of("\"\\") != std::string::npos
		|| HasControlChars(content_type))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SendMessageWithAttachment: invalid content type '{}'",
			content_type);
		return 0;
	}

	MsgRestCallback_t cb;
	if (!PrepareMsgCallback(amx, cb_name, cb_format, params, 12,
			"DCC_SendMessageWithAttachment", CacheRefreshHook(), cb))
		return 0;

	// Read synchronously on the main thread (bounded by the 25 MiB
	// cap); a read failure is reported through the callback as
	// status 0, mirroring DCC_UploadRestFile.
	std::string data;
	if (!ReadUploadFile(file_path, data,
			"DCC_SendMessageWithAttachment"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchMsgResult(cb, 0, std::string()) ? 1 : 0;
	}

	json payload = BuildSendPayload(channel_id, content, reply_id, true,
		allowed_mentions, sticker_ids, flags, false);
	payload["attachments"] = json::array({
		{{"id", 0}, {"filename", filename}},
	});

	Http::MultipartPart part;
	part.name = "files[0]";
	part.filename = filename;
	part.content_type = std::move(content_type);
	part.data = std::move(data);
	std::vector<Http::MultipartPart> parts;
	parts.push_back(std::move(part));

	std::string const path = "/channels/" + channel_id + "/messages";
	Network::Get()->Http().RequestMultipart("POST", path,
		DumpJson(payload), std::move(parts),
		MakeMsgResponseCallback(cb, "POST", path),
		Http::RequestOptions());
	return 1;
}

// native bool:DCC_CreatePollMessage(const channel_id[],
//     const question[], const answers[], const content[] = "",
//     duration_hours = 24, bool:allow_multiselect = false,
//     layout_type = 1, const callback[] = "", const format[] = "",
//     {Float, _}:...);
// answers is '|' separated, 1-10 entries of at most 55 characters.
AMX_DEFINE_NATIVE_IMPL(DCC_CreatePollMessage, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreatePollMessage", params,
		"ssssdddss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const question = amx_GetCppString(amx, params[2]);
	std::string const answers_text = amx_GetCppString(amx, params[3]);
	std::string const content = amx_GetCppString(amx, params[4]);
	cell const duration_hours = params[5];
	bool const allow_multiselect = params[6] != 0;
	cell const layout_type = params[7];

	if (!ValidateSnowflake(channel_id, "DCC_CreatePollMessage",
			"channel_id")
		|| !ValidateText(question, 300, false, "DCC_CreatePollMessage",
			"question")
		|| !ValidateText(content, kMaxContentCodepoints, true,
			"DCC_CreatePollMessage", "content")
		|| !ValidateRange(duration_hours, 1, 768,
			"DCC_CreatePollMessage", "duration_hours")
		|| !ValidateRange(layout_type, 1, 1, "DCC_CreatePollMessage",
			"layout_type"))
		return 0;

	json answers = json::array();
	std::size_t start = 0;
	while (start <= answers_text.size())
	{
		std::size_t const bar = answers_text.find('|', start);
		std::string const answer = answers_text.substr(start,
			bar == std::string::npos ? std::string::npos : bar - start);
		if (!ValidateText(answer, 55, false, "DCC_CreatePollMessage",
				"poll answer"))
			return 0;
		answers.push_back({{"poll_media", {{"text", answer}}}});
		if (bar == std::string::npos)
			break;
		start = bar + 1;
	}
	if (answers.empty() || answers.size() > 10)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreatePollMessage: a poll needs 1-10 answers, got {}",
			answers.size());
		return 0;
	}

	json payload = json::object();
	if (!content.empty())
		payload["content"] = content;
	payload["poll"] = {
		{"question", {{"text", question}}},
		{"answers", answers},
		{"duration", static_cast<int>(duration_hours)},
		{"allow_multiselect", allow_multiselect},
		{"layout_type", static_cast<int>(layout_type)},
	};
	return QueueMsgRequest(amx, params, "DCC_CreatePollMessage", "POST",
		"/channels/" + channel_id + "/messages", DumpJson(payload), "",
		amx_GetCppString(amx, params[8]),
		amx_GetCppString(amx, params[9]), 10, CacheRefreshHook());
}

// ---------------------------------------------------------------------------
// Edit / delete / crosspost
// ---------------------------------------------------------------------------

// native bool:DCC_EditMessageById(const channel_id[],
//     const message_id[], const content[], bool:set_content = true,
//     const embeds_json[] = "", const allowed_mentions_json[] = "",
//     flags = -1, const callback[] = "", const format[] = "",
//     {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_EditMessageById, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditMessageById", params,
		"sssdssdss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	std::string const content = amx_GetCppString(amx, params[3]);
	bool const set_content = params[4] != 0;
	std::string const embeds_json = amx_GetCppString(amx, params[5]);
	cell const flags = params[7];

	json allowed_mentions;
	if (!ValidateSnowflake(channel_id, "DCC_EditMessageById",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_EditMessageById",
			"message_id")
		|| !ParseAllowedMentions(amx_GetCppString(amx, params[6]),
			allowed_mentions, "DCC_EditMessageById"))
		return 0;
	if (set_content
		&& !ValidateText(content, kMaxContentCodepoints, true,
			"DCC_EditMessageById", "content"))
		return 0;
	if (flags != -1 && (flags < 0 || (flags & ~kEditFlagsMask) != 0))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditMessageById: flags must be -1 (unchanged) or "
			"DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS / 0");
		return 0;
	}

	json payload = json::object();
	if (set_content)
		payload["content"] = content;
	if (!embeds_json.empty())
	{
		if (embeds_json.size() > 32768)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_EditMessageById: embeds_json is too long");
			return 0;
		}
		json const embeds = utils::ParseJsonSafe(embeds_json);
		if (embeds.is_discarded() || !embeds.is_array()
			|| embeds.size() > 10)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_EditMessageById: embeds_json must be a JSON "
				"array of at most 10 embed objects");
			return 0;
		}
		for (auto const &embed : embeds)
		{
			if (!embed.is_object())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_EditMessageById: embeds_json entries must "
					"be objects");
				return 0;
			}
		}
		payload["embeds"] = embeds;
	}
	if (!allowed_mentions.is_null())
		payload["allowed_mentions"] = allowed_mentions;
	if (flags != -1)
		payload["flags"] = static_cast<int>(flags);
	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditMessageById: nothing to edit (set_content is "
			"false and no embeds/allowed_mentions/flags given)");
		return 0;
	}

	return QueueMsgRequest(amx, params, "DCC_EditMessageById", "PATCH",
		MessagePath(channel_id, message_id), DumpJson(payload), "",
		amx_GetCppString(amx, params[8]),
		amx_GetCppString(amx, params[9]), 10, CacheRefreshHook());
}

// native bool:DCC_DeleteMessageById(const channel_id[],
//     const message_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteMessageById, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteMessageById", params,
		"sssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(channel_id, "DCC_DeleteMessageById",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_DeleteMessageById",
			"message_id")
		|| !ValidateAuditReason(audit_reason, "DCC_DeleteMessageById"))
		return 0;

	// Evict the cached copy once Discord confirms, so getters do
	// not keep serving a deleted message. MESSAGE_DELETE does the
	// same; doing it here too is idempotent.
	ResponseHook_t hook = [message_id](unsigned int status,
		std::string const &) {
		if (status / 100 == 2)
			MessageManager::Get()->DeleteBySnowflake(message_id);
	};
	return QueueMsgRequest(amx, params, "DCC_DeleteMessageById",
		"DELETE", MessagePath(channel_id, message_id), "", audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6, std::move(hook));
}

// native bool:DCC_BulkDeleteMessages(const channel_id[],
//     const message_ids[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// message_ids is comma-separated, 2-100 ids, each younger than
// 2 weeks (Discord rule).
AMX_DEFINE_NATIVE_IMPL(DCC_BulkDeleteMessages, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkDeleteMessages", params,
		"sssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	std::vector<std::string> message_ids;
	if (!ValidateSnowflake(channel_id, "DCC_BulkDeleteMessages",
			"channel_id")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[2]), 2, 100,
			message_ids, "DCC_BulkDeleteMessages", "message_ids")
		|| !ValidateAuditReason(audit_reason, "DCC_BulkDeleteMessages"))
		return 0;

	json const payload = {{"messages", message_ids}};
	ResponseHook_t hook = [message_ids](unsigned int status,
		std::string const &) {
		if (status / 100 == 2)
		{
			for (auto const &id : message_ids)
				MessageManager::Get()->DeleteBySnowflake(id);
		}
	};
	return QueueMsgRequest(amx, params, "DCC_BulkDeleteMessages",
		"POST", "/channels/" + channel_id + "/messages/bulk-delete",
		DumpJson(payload), audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6, std::move(hook));
}

// native bool:DCC_CrosspostMessage(const channel_id[],
//     const message_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_CrosspostMessage, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CrosspostMessage", params, "ssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(channel_id, "DCC_CrosspostMessage",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_CrosspostMessage",
			"message_id"))
		return 0;

	return QueueMsgRequest(amx, params, "DCC_CrosspostMessage", "POST",
		MessagePath(channel_id, message_id) + "/crosspost", "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, CacheRefreshHook());
}

// ---------------------------------------------------------------------------
// Pins
// ---------------------------------------------------------------------------

namespace
{
	// Pin/unpin share everything but the verb. A cached message's
	// pinned flag is updated on success.
	cell PinMessageCommon(AMX *amx, cell *params, const char *native_name,
		std::string const &method, bool pinned)
	{
		std::string const channel_id = amx_GetCppString(amx, params[1]);
		std::string const message_id = amx_GetCppString(amx, params[2]);
		std::string const audit_reason = amx_GetCppString(amx, params[3]);
		if (!ValidateSnowflake(channel_id, native_name, "channel_id")
			|| !ValidateSnowflake(message_id, native_name, "message_id")
			|| !ValidateAuditReason(audit_reason, native_name))
			return 0;

		ResponseHook_t hook = [message_id, pinned](unsigned int status,
			std::string const &) {
			if (status / 100 != 2)
				return;
			json const update = {{"id", message_id}, {"pinned", pinned}};
			MessageManager::Get()->ApplyUpdate(update, false);
		};
		return QueueMsgRequest(amx, params, native_name, method,
			"/channels/" + channel_id + "/messages/pins/" + message_id,
			"", audit_reason,
			amx_GetCppString(amx, params[4]),
			amx_GetCppString(amx, params[5]), 6, std::move(hook));
	}
} // namespace

// native bool:DCC_PinMessage(const channel_id[], const message_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_PinMessage, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PinMessage", params, "sssss");
	return PinMessageCommon(amx, params, "DCC_PinMessage", "PUT", true);
}

// native bool:DCC_UnpinMessage(const channel_id[], const message_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_UnpinMessage, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UnpinMessage", params, "sssss");
	return PinMessageCommon(amx, params, "DCC_UnpinMessage", "DELETE",
		false);
}

// native bool:DCC_FetchChannelPins(const channel_id[],
//     const before_timestamp[] = "", limit = 50,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Response: {"items":[{"pinned_at":..., "message":{...}}],
// "has_more":bool}. before_timestamp is an ISO8601 timestamp.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchChannelPins, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchChannelPins", params,
		"ssdss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const before = amx_GetCppString(amx, params[2]);
	cell const limit = params[3];
	if (!ValidateSnowflake(channel_id, "DCC_FetchChannelPins",
			"channel_id")
		|| !ValidateRange(limit, 1, 50, "DCC_FetchChannelPins", "limit"))
		return 0;
	if (!before.empty()
		&& (before.size() > 64 || HasControlChars(before)
			|| before.find_first_of(" ?#") != std::string::npos))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_FetchChannelPins: invalid before_timestamp '{}' "
			"(expected an ISO8601 timestamp)",
			utils::TruncateForLog(before, 64));
		return 0;
	}

	std::string path = "/channels/" + channel_id
		+ "/messages/pins?limit=" + std::to_string(limit);
	if (!before.empty())
		path += "&before=" + utils::UrlEncodeQueryValue(before);

	return QueueMsgRequest(amx, params, "DCC_FetchChannelPins", "GET",
		path, "", "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Reactions
// ---------------------------------------------------------------------------

namespace
{
	// Reaction natives that take (channel, message, emoji[, user],
	// [audit,] callback, format, ...). `suffix` is appended after
	// the encoded emoji segment ("/@me", "/{user_id}" or "").
	cell ReactionCommon(AMX *amx, cell *params, const char *native_name,
		std::string const &method, std::string const &suffix,
		std::string const &audit_reason, cell callback_param)
	{
		std::string const channel_id = amx_GetCppString(amx, params[1]);
		std::string const message_id = amx_GetCppString(amx, params[2]);
		std::string emoji_segment;
		if (!ValidateSnowflake(channel_id, native_name, "channel_id")
			|| !ValidateSnowflake(message_id, native_name, "message_id")
			|| !NormalizeEmoji(amx_GetCppString(amx, params[3]),
				emoji_segment, native_name)
			|| !ValidateAuditReason(audit_reason, native_name))
			return 0;

		return QueueMsgRequest(amx, params, native_name, method,
			MessagePath(channel_id, message_id) + "/reactions/"
				+ emoji_segment + suffix,
			"", audit_reason,
			amx_GetCppString(amx, params[callback_param]),
			amx_GetCppString(amx, params[callback_param + 1]),
			callback_param + 2);
	}
} // namespace

// native bool:DCC_AddMessageReaction(const channel_id[],
//     const message_id[], const emoji[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_AddMessageReaction, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddMessageReaction", params,
		"sssss");
	return ReactionCommon(amx, params, "DCC_AddMessageReaction", "PUT",
		"/@me", "", 4);
}

// native bool:DCC_RemoveOwnMessageReaction(const channel_id[],
//     const message_id[], const emoji[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveOwnMessageReaction, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveOwnMessageReaction",
		params, "sssss");
	return ReactionCommon(amx, params, "DCC_RemoveOwnMessageReaction",
		"DELETE", "/@me", "", 4);
}

// native bool:DCC_RemoveUserMessageReaction(const channel_id[],
//     const message_id[], const emoji[], const user_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveUserMessageReaction, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveUserMessageReaction",
		params, "sssssss");
	std::string const user_id = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(user_id, "DCC_RemoveUserMessageReaction",
			"user_id"))
		return 0;
	return ReactionCommon(amx, params, "DCC_RemoveUserMessageReaction",
		"DELETE", "/" + user_id, amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_RemoveMessageEmojiReactions(const channel_id[],
//     const message_id[], const emoji[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveMessageEmojiReactions, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveMessageEmojiReactions",
		params, "ssssss");
	return ReactionCommon(amx, params,
		"DCC_RemoveMessageEmojiReactions", "DELETE", "",
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_RemoveAllMessageReactions(const channel_id[],
//     const message_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveAllMessageReactions, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveAllMessageReactions",
		params, "sssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(channel_id, "DCC_RemoveAllMessageReactions",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_RemoveAllMessageReactions",
			"message_id")
		|| !ValidateAuditReason(audit_reason,
			"DCC_RemoveAllMessageReactions"))
		return 0;

	return QueueMsgRequest(amx, params, "DCC_RemoveAllMessageReactions",
		"DELETE", MessagePath(channel_id, message_id) + "/reactions",
		"", audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_FetchMessageReactions(const channel_id[],
//     const message_id[], const emoji[], reaction_type = -1,
//     const after_user_id[] = "", limit = 25,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// reaction_type: -1 = Discord default (normal), 0 = normal,
// 1 = burst. Response is a JSON array of user objects.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchMessageReactions, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchMessageReactions", params,
		"sssdssds");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	cell const reaction_type = params[4];
	std::string const after_user_id = amx_GetCppString(amx, params[5]);
	cell const limit = params[6];

	std::string emoji_segment;
	if (!ValidateSnowflake(channel_id, "DCC_FetchMessageReactions",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_FetchMessageReactions",
			"message_id")
		|| !NormalizeEmoji(amx_GetCppString(amx, params[3]),
			emoji_segment, "DCC_FetchMessageReactions")
		|| !ValidateRange(reaction_type, -1, 1,
			"DCC_FetchMessageReactions", "reaction_type")
		|| !ValidateOptionalSnowflake(after_user_id,
			"DCC_FetchMessageReactions", "after_user_id")
		|| !ValidateRange(limit, 1, 100, "DCC_FetchMessageReactions",
			"limit"))
		return 0;

	std::string path = MessagePath(channel_id, message_id)
		+ "/reactions/" + emoji_segment
		+ "?limit=" + std::to_string(limit);
	if (reaction_type != -1)
		path += "&type=" + std::to_string(reaction_type);
	if (!after_user_id.empty())
		path += "&after=" + after_user_id;

	return QueueMsgRequest(amx, params, "DCC_FetchMessageReactions",
		"GET", path, "", "",
		amx_GetCppString(amx, params[7]),
		amx_GetCppString(amx, params[8]), 9);
}

// ---------------------------------------------------------------------------
// Polls
// ---------------------------------------------------------------------------

// native bool:DCC_FetchPollAnswerVoters(const channel_id[],
//     const message_id[], answer_id, const after_user_id[] = "",
//     limit = 25, const callback[] = "", const format[] = "",
//     {Float, _}:...);
// Response: {"users":[...]}.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchPollAnswerVoters, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchPollAnswerVoters", params,
		"ssdsdss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	cell const answer_id = params[3];
	std::string const after_user_id = amx_GetCppString(amx, params[4]);
	cell const limit = params[5];
	if (!ValidateSnowflake(channel_id, "DCC_FetchPollAnswerVoters",
			"channel_id")
		|| !ValidateSnowflake(message_id, "DCC_FetchPollAnswerVoters",
			"message_id")
		|| !ValidateRange(answer_id, 1, 10, "DCC_FetchPollAnswerVoters",
			"answer_id")
		|| !ValidateOptionalSnowflake(after_user_id,
			"DCC_FetchPollAnswerVoters", "after_user_id")
		|| !ValidateRange(limit, 1, 100, "DCC_FetchPollAnswerVoters",
			"limit"))
		return 0;

	std::string path = "/channels/" + channel_id + "/polls/"
		+ message_id + "/answers/" + std::to_string(answer_id)
		+ "?limit=" + std::to_string(limit);
	if (!after_user_id.empty())
		path += "&after=" + after_user_id;

	return QueueMsgRequest(amx, params, "DCC_FetchPollAnswerVoters",
		"GET", path, "", "",
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_EndPoll(const channel_id[], const message_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_EndPoll, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EndPoll", params, "ssss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(channel_id, "DCC_EndPoll", "channel_id")
		|| !ValidateSnowflake(message_id, "DCC_EndPoll", "message_id"))
		return 0;

	return QueueMsgRequest(amx, params, "DCC_EndPoll", "POST",
		"/channels/" + channel_id + "/polls/" + message_id + "/expire",
		"", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5, CacheRefreshHook());
}

// ---------------------------------------------------------------------------
// Cached-message field getters. Same shape as the existing getters:
// bool return, value through a reference / destination string.
// Unknown fields read as the documented sentinel (type -1, flags 0,
// empty timestamp, count 0), never as garbage.
// ---------------------------------------------------------------------------

// native bool:DCC_GetMessageType(DCC_Message:message, &type);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageType, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageType", params, "dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageType");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2], message->GetType(),
		"DCC_GetMessageType") ? 1 : 0;
}

// native bool:DCC_IsMessagePinned(DCC_Message:message, &bool:is_pinned);
AMX_DEFINE_NATIVE_IMPL(DCC_IsMessagePinned, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsMessagePinned", params, "dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_IsMessagePinned");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2], message->IsPinned() ? 1 : 0,
		"DCC_IsMessagePinned") ? 1 : 0;
}

// native bool:DCC_GetMessageTimestamp(DCC_Message:message, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageTimestamp, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageTimestamp", params,
		"drd");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageTimestamp");
	if (!message)
		return 0;
	return amx_SetCppString(amx, params[2], message->GetTimestamp(),
		ClampDestSize(params[3])) == AMX_ERR_NONE ? 1 : 0;
}

// native bool:DCC_GetMessageEditedTimestamp(DCC_Message:message,
//     dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageEditedTimestamp, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageEditedTimestamp",
		params, "drd");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageEditedTimestamp");
	if (!message)
		return 0;
	return amx_SetCppString(amx, params[2],
		message->GetEditedTimestamp(),
		ClampDestSize(params[3])) == AMX_ERR_NONE ? 1 : 0;
}

// native bool:DCC_GetMessageFlags(DCC_Message:message, &flags);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageFlags, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageFlags", params, "dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageFlags");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2],
		static_cast<cell>(message->GetFlags()),
		"DCC_GetMessageFlags") ? 1 : 0;
}

// native bool:DCC_GetMessageAttachmentCount(DCC_Message:message,
//     &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageAttachmentCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageAttachmentCount",
		params, "dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageAttachmentCount");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2],
		static_cast<cell>(message->GetAttachmentCount()),
		"DCC_GetMessageAttachmentCount") ? 1 : 0;
}

// native bool:DCC_GetMessageEmbedCount(DCC_Message:message, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetMessageEmbedCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMessageEmbedCount", params,
		"dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_GetMessageEmbedCount");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2],
		static_cast<cell>(message->GetEmbedCount()),
		"DCC_GetMessageEmbedCount") ? 1 : 0;
}

// native bool:DCC_HasMessagePoll(DCC_Message:message, &bool:has_poll);
AMX_DEFINE_NATIVE_IMPL(DCC_HasMessagePoll, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_HasMessagePoll", params, "dr");
	Message_t const &message =
		FindMessageOrLog(params[1], "DCC_HasMessagePoll");
	if (!message)
		return 0;
	return SetRefCell(amx, params[2], message->HasPoll() ? 1 : 0,
		"DCC_HasMessagePoll") ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Wave C2: full create/edit message, full guild message search and
// the guild widget PNG fetch. These close the remaining PARSIAL rows
// for POST/PATCH /channels/{id}/messages, GET
// /guilds/{id}/messages/search and GET /guilds/{id}/widget.png in
// docs/API-COVERAGE.md. The search/widget natives live here (not in
// natives_guild.cpp) because that file was outside this wave's edit
// scope; the coordinator may move them later -- the Pawn names and
// signatures are the contract, not the translation unit.
// ---------------------------------------------------------------------------

namespace
{
	constexpr std::size_t kMaxOptionsJson = 256 * 1024;
	constexpr std::size_t kMaxAttachments = 10;
	// Send flags: SUPPRESS_EMBEDS, SUPPRESS_NOTIFICATIONS,
	// IS_VOICE_MESSAGE, IS_COMPONENTS_V2.
	constexpr std::int64_t kSendFullFlagsMask =
		(1 << 2) | (1 << 12) | (1 << 13) | (1 << 15);

	bool FailFull(const char *native_name, std::string const &message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "{}: {}",
			native_name, message);
		return false;
	}

	// options_json: "" means {} when allow_empty. Unknown keys are
	// rejected by the callers' whitelists so a typo cannot silently
	// become a no-op.
	bool ParseFullOptions(const char *native_name,
		std::string const &text, bool allow_empty, json &out)
	{
		out = json::object();
		if (text.empty())
			return allow_empty
				|| FailFull(native_name, "options_json must not be empty");
		if (text.size() > kMaxOptionsJson)
			return FailFull(native_name, "options_json is too large");
		json parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_object()
			|| (!allow_empty && parsed.empty()))
			return FailFull(native_name,
				"options_json must be a JSON object");
		out = std::move(parsed);
		return true;
	}

	bool CheckOptionKeys(json const &options, const char *native_name,
		std::vector<const char *> const &allowed)
	{
		for (auto it = options.begin(); it != options.end(); ++it)
		{
			bool known = false;
			for (const char *key : allowed)
				known = known || it.key() == key;
			if (!known)
				return FailFull(native_name,
					"unknown options_json field '" + it.key() + "'");
		}
		return true;
	}

	bool JsonIntInRange(json const &value, std::int64_t min_value,
		std::int64_t max_value, std::int64_t &out)
	{
		if (value.is_number_unsigned())
		{
			auto const v = value.get<std::uint64_t>();
			if (v > static_cast<std::uint64_t>(max_value))
				return false;
			out = static_cast<std::int64_t>(v);
			return out >= min_value;
		}
		if (!value.is_number_integer())
			return false;
		out = value.get<std::int64_t>();
		return out >= min_value && out <= max_value;
	}

	// Array of snowflake strings; a bare snowflake string is also
	// accepted and normalised to a one-element array (search filters
	// and sticker/tag lists read naturally either way in Pawn JSON).
	bool NormaliseSnowflakeList(json &value, std::size_t max_count,
		const char *native_name, const char *what)
	{
		if (value.is_string())
			value = json::array({value});
		if (!value.is_array() || value.size() > max_count)
			return FailFull(native_name, std::string(what)
				+ " must be a snowflake string or an array of at most "
				+ std::to_string(max_count) + " snowflake strings");
		for (auto const &entry : value)
		{
			if (!entry.is_string()
				|| !utils::IsValidSnowflake(entry.get<std::string>()))
				return FailFull(native_name, std::string(what)
					+ " entries must be snowflake id strings");
		}
		return true;
	}

	bool ValidateObjectArray(json const &value, std::size_t max_count,
		const char *native_name, const char *what)
	{
		if (!value.is_array() || value.size() > max_count)
			return FailFull(native_name, std::string(what)
				+ " must be a JSON array of at most "
				+ std::to_string(max_count) + " objects");
		for (auto const &entry : value)
		{
			if (!entry.is_object())
				return FailFull(native_name, std::string(what)
					+ " entries must be objects");
		}
		return true;
	}

	// One attachment to send. A "keep" entry (edit only) references
	// an existing attachment by snowflake and uploads nothing; every
	// other entry uploads file_path as files[n].
	struct AttachmentSpec
	{
		std::string file_path;
		std::string filename;
		std::string content_type;
		std::string keep_id;
		json metadata = json::object(); // description/title/...
	};

	bool ValidAttachmentFilename(std::string const &filename)
	{
		return !filename.empty() && filename.size() <= 255
			&& filename.find_first_of("/\\\"") == std::string::npos
			&& !HasControlChars(filename);
	}

	std::string BaseNameOf(std::string const &path)
	{
		std::size_t const slash = path.find_last_of("/\\");
		return slash == std::string::npos ? path : path.substr(slash + 1);
	}

	// Parse the local-only "files" / "attachments" options into
	// specs. Accepted shapes (documented in message.inc.txt):
	//   "files": "a.txt,b.png"            (CSV of server paths;
	//                                      paths cannot contain ',')
	//   "files": ["a.txt", "b.png"]
	//   "attachments": [{"file_path": "a.txt",
	//                    "filename": "report.txt",
	//                    "description": "alt text",
	//                    "content_type": "text/plain"}, ...]
	//   "attachments": [{"description": "..."}, ...]  (metadata
	//                    only, paired in order with "files")
	//   "attachments": [{"id": "<existing snowflake>"}, ...]
	//                    (edit only: keep that attachment)
	// "attachments": [] on edit removes every attachment; absent
	// attachments/files leaves them untouched. `present` reports
	// whether either key was given at all.
	bool ParseAttachmentSpecs(json const &options, bool allow_keep,
		const char *native_name, std::vector<AttachmentSpec> &specs,
		bool &present)
	{
		specs.clear();
		present = (options.count("attachments") > 0)
			|| (options.count("files") > 0);
		if (!present)
			return true;

		std::vector<std::string> file_paths;
		if ((options.count("files") > 0))
		{
			json const &files = options.at("files");
			if (files.is_string())
			{
				std::string const csv = files.get<std::string>();
				std::size_t start = 0;
				while (start <= csv.size() && !csv.empty())
				{
					std::size_t const comma = csv.find(',', start);
					std::string entry = csv.substr(start,
						comma == std::string::npos
							? std::string::npos : comma - start);
					std::size_t const first =
						entry.find_first_not_of(" \t");
					std::size_t const last =
						entry.find_last_not_of(" \t");
					entry = first == std::string::npos
						? std::string()
						: entry.substr(first, last - first + 1);
					if (entry.empty())
						return FailFull(native_name,
							"files CSV contains an empty path");
					file_paths.push_back(entry);
					if (comma == std::string::npos)
						break;
					start = comma + 1;
				}
			}
			else if (files.is_array())
			{
				for (auto const &entry : files)
				{
					if (!entry.is_string()
						|| entry.get<std::string>().empty())
						return FailFull(native_name,
							"files entries must be non-empty path strings");
					file_paths.push_back(entry.get<std::string>());
				}
			}
			else
			{
				return FailFull(native_name,
					"files must be a CSV string or an array of paths");
			}
		}

		if ((options.count("attachments") > 0))
		{
			json const &attachments = options.at("attachments");
			if (!ValidateObjectArray(attachments, kMaxAttachments,
					native_name, "attachments"))
				return false;
			for (auto const &entry : attachments)
			{
				if (!CheckOptionKeys(entry, native_name,
						{"id", "file_path", "filename", "content_type",
							"description", "title", "duration_secs",
							"waveform", "flags"}))
					return false;
				AttachmentSpec spec;
				if ((entry.count("id") > 0))
				{
					if (!allow_keep || !entry.at("id").is_string()
						|| !utils::IsValidSnowflake(
							entry.at("id").get<std::string>()))
						return FailFull(native_name,
							"attachments id must be an existing "
							"attachment snowflake (edit only); new "
							"files are identified by file_path/files");
					spec.keep_id = entry.at("id").get<std::string>();
				}
				if ((entry.count("file_path") > 0))
				{
					if (!entry.at("file_path").is_string())
						return FailFull(native_name,
							"attachments file_path must be a string");
					spec.file_path =
						entry.at("file_path").get<std::string>();
				}
				if (!spec.keep_id.empty() && !spec.file_path.empty())
					return FailFull(native_name,
						"an attachments entry cannot have both id "
						"(keep) and file_path (upload)");
				if ((entry.count("filename") > 0))
				{
					if (!entry.at("filename").is_string())
						return FailFull(native_name,
							"attachments filename must be a string");
					spec.filename = entry.at("filename").get<std::string>();
				}
				if ((entry.count("content_type") > 0))
				{
					if (!entry.at("content_type").is_string())
						return FailFull(native_name,
							"attachments content_type must be a string");
					spec.content_type =
						entry.at("content_type").get<std::string>();
				}
				for (const char *key : {"description", "title",
						"waveform"})
				{
					if (!(entry.count(key) > 0))
						continue;
					if (!entry.at(key).is_string()
						|| entry.at(key).get<std::string>().size()
							> 1024)
						return FailFull(native_name,
							std::string("attachments ") + key
								+ " must be a string of at most 1024 "
								"characters");
					spec.metadata[key] = entry.at(key);
				}
				if ((entry.count("duration_secs") > 0))
				{
					json const &duration = entry.at("duration_secs");
					if (!duration.is_number()
						|| duration.get<double>() <= 0.0
						|| duration.get<double>() > 3600.0)
						return FailFull(native_name,
							"attachments duration_secs must be a "
							"number in (0, 3600]");
					spec.metadata["duration_secs"] = duration;
				}
				if ((entry.count("flags") > 0))
				{
					std::int64_t flags = 0;
					if (!JsonIntInRange(entry.at("flags"), 0,
							(1 << 30), flags))
						return FailFull(native_name,
							"attachments flags must be a "
							"non-negative integer");
					spec.metadata["flags"] = flags;
				}
				specs.push_back(std::move(spec));
			}
		}

		if (!file_paths.empty())
		{
			// Pair CSV/array paths with metadata-only entries in
			// order, or build plain specs when there are none.
			std::vector<std::size_t> placeholders;
			for (std::size_t i = 0; i < specs.size(); ++i)
			{
				if (specs[i].keep_id.empty()
					&& specs[i].file_path.empty())
					placeholders.push_back(i);
			}
			if (specs.empty())
			{
				for (auto const &path : file_paths)
				{
					AttachmentSpec spec;
					spec.file_path = path;
					specs.push_back(std::move(spec));
				}
			}
			else if (placeholders.size() == file_paths.size())
			{
				for (std::size_t i = 0; i < file_paths.size(); ++i)
					specs[placeholders[i]].file_path = file_paths[i];
			}
			else
			{
				return FailFull(native_name,
					"files and attachments disagree: give file "
					"paths in only one of them, or one metadata-only "
					"attachments entry per files path");
			}
		}

		if (specs.size() > kMaxAttachments)
			return FailFull(native_name,
				"a message can have at most 10 attachments");
		for (auto &spec : specs)
		{
			if (!spec.keep_id.empty())
				continue;
			if (spec.file_path.empty()
				|| spec.file_path.size() > 1024
				|| HasControlChars(spec.file_path))
				return FailFull(native_name,
					"every new attachment needs a valid file_path "
					"(or a files CSV entry)");
			if (spec.filename.empty())
				spec.filename = BaseNameOf(spec.file_path);
			if (!ValidAttachmentFilename(spec.filename))
				return FailFull(native_name,
					"invalid attachment filename '" + spec.filename
						+ "'");
			if (spec.content_type.empty())
				spec.content_type = "application/octet-stream";
			if (spec.content_type.size() > 128
				|| spec.content_type.find_first_of("\"\\")
					!= std::string::npos
				|| HasControlChars(spec.content_type))
				return FailFull(native_name,
					"invalid attachment content_type");
		}
		return true;
	}

	bool SpecsNeedUpload(std::vector<AttachmentSpec> const &specs)
	{
		for (auto const &spec : specs)
		{
			if (spec.keep_id.empty())
				return true;
		}
		return false;
	}

	// payload["attachments"] metadata: new files get their files[n]
	// index as integer id, kept attachments their snowflake.
	json AttachmentMetadata(std::vector<AttachmentSpec> const &specs)
	{
		json out = json::array();
		int upload_index = 0;
		for (auto const &spec : specs)
		{
			json entry = spec.metadata;
			if (!spec.keep_id.empty())
			{
				entry["id"] = spec.keep_id;
			}
			else
			{
				entry["id"] = upload_index++;
				entry["filename"] = spec.filename;
			}
			out.push_back(std::move(entry));
		}
		return out;
	}

	// Read every upload synchronously (main thread, bounded by the
	// 25 MiB multipart cap Http enforces on the assembled body).
	// False = a file could not be read; the caller reports status 0
	// through the callback, mirroring DCC_SendMessageWithAttachment.
	bool ReadAttachmentParts(std::vector<AttachmentSpec> const &specs,
		const char *native_name, std::vector<Http::MultipartPart> &parts)
	{
		parts.clear();
		std::size_t total = 0;
		int upload_index = 0;
		for (auto const &spec : specs)
		{
			if (!spec.keep_id.empty())
				continue;
			std::string data;
			if (!ReadUploadFile(spec.file_path, data, native_name))
				return false;
			total += data.size();
			if (total > kMaxUploadSize - 64 * 1024)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: attachments total over the 25 MiB multipart "
					"limit", native_name);
				return false;
			}
			Http::MultipartPart part;
			part.name = "files[" + std::to_string(upload_index++) + "]";
			part.filename = spec.filename;
			part.content_type = spec.content_type;
			part.data = std::move(data);
			parts.push_back(std::move(part));
		}
		return true;
	}

	// Shared tail for SendMessageFull / EditMessageFull: JSON when
	// nothing uploads, multipart (payload_json + files[n]) when it
	// does. Callback prepared before files are read so a read
	// failure can still answer exactly once with status 0.
	cell QueueFullMessage(AMX *amx, cell *params, const char *native_name,
		std::string const &method, std::string const &path, json payload,
		std::vector<AttachmentSpec> const &specs, bool attachments_present,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		if (attachments_present)
			payload["attachments"] = AttachmentMetadata(specs);

		if (!SpecsNeedUpload(specs))
		{
			return QueueMsgRequest(amx, params, native_name, method,
				path, DumpJson(payload), "", cb_name, cb_format,
				param_offset, CacheRefreshHook());
		}

		MsgRestCallback_t cb;
		if (!PrepareMsgCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, CacheRefreshHook(), cb))
			return 0;
		std::vector<Http::MultipartPart> parts;
		if (!ReadAttachmentParts(specs, native_name, parts))
		{
			if (cb_name.empty())
				return 0;
			return DispatchMsgResult(cb, 0, std::string()) ? 1 : 0;
		}
		Network::Get()->Http().RequestMultipart(method, path,
			DumpJson(payload), std::move(parts),
			MakeMsgResponseCallback(cb, method, path),
			Http::RequestOptions());
		return 1;
	}
} // namespace

// native bool:DCC_SendMessageFull(const channel_id[],
//     const content[], const options_json[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/messages with the full field set:
// embeds, components, allowed_mentions, message_reference,
// sticker_ids, flags, tts, nonce, enforce_nonce, thread_name +
// applied_tags (forum/media post), soundboard_sound_id (+
// soundboard_source_guild_id), poll, shared_client_theme, and
// multi-attachment upload via "files" CSV / "attachments" metadata
// (see ParseAttachmentSpecs). content may also come from
// options_json when the content argument is "".
AMX_DEFINE_NATIVE_IMPL(DCC_SendMessageFull, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendMessageFull", params,
		"sssss");
	const char *native_name = "DCC_SendMessageFull";
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string content = amx_GetCppString(amx, params[2]);
	json options;
	if (!ValidateSnowflake(channel_id, native_name, "channel_id")
		|| !ParseFullOptions(native_name,
			amx_GetCppString(amx, params[3]), true, options)
		|| !CheckOptionKeys(options, native_name,
			{"content", "embeds", "components", "allowed_mentions",
				"message_reference", "sticker_ids", "flags", "tts",
				"nonce", "enforce_nonce", "thread_name",
				"applied_tags", "soundboard_sound_id",
				"soundboard_source_guild_id", "poll",
				"shared_client_theme", "files", "attachments"}))
		return 0;

	if ((options.count("content") > 0))
	{
		if (!options.at("content").is_string()
			&& !options.at("content").is_null())
		{
			FailFull(native_name, "options content must be a string");
			return 0;
		}
		std::string const option_content =
			options.at("content").is_string()
				? options.at("content").get<std::string>()
				: std::string();
		if (!content.empty() && !option_content.empty()
			&& content != option_content)
		{
			FailFull(native_name,
				"content given both as argument and in options_json");
			return 0;
		}
		if (content.empty())
			content = option_content;
		options.erase("content");
	}
	if (!ValidateText(content, kMaxContentCodepoints, true,
			native_name, "content"))
		return 0;

	std::vector<AttachmentSpec> specs;
	bool attachments_present = false;
	if (!ParseAttachmentSpecs(options, false, native_name, specs,
			attachments_present))
		return 0;
	options.erase("files");
	options.erase("attachments");

	if ((options.count("embeds") > 0)
		&& !ValidateObjectArray(options.at("embeds"), 10,
			native_name, "embeds"))
		return 0;
	if ((options.count("components") > 0)
		&& !ValidateObjectArray(options.at("components"), 40,
			native_name, "components"))
		return 0;
	if ((options.count("allowed_mentions") > 0))
	{
		json allowed_mentions;
		if (!ParseAllowedMentions(DumpJson(options.at("allowed_mentions")),
				allowed_mentions, native_name))
			return 0;
	}
	if ((options.count("message_reference") > 0))
	{
		json const &reference = options.at("message_reference");
		if (!reference.is_object()
			|| !CheckOptionKeys(reference, native_name,
				{"message_id", "channel_id", "guild_id",
					"fail_if_not_exists", "type"})
			|| !(reference.count("message_id") > 0)
			|| !reference.at("message_id").is_string()
			|| !utils::IsValidSnowflake(
				reference.at("message_id").get<std::string>()))
		{
			FailFull(native_name,
				"message_reference needs a message_id snowflake");
			return 0;
		}
		for (const char *key : {"channel_id", "guild_id"})
		{
			if ((reference.count(key) > 0)
				&& (!reference.at(key).is_string()
					|| !utils::IsValidSnowflake(
						reference.at(key).get<std::string>())))
			{
				FailFull(native_name, std::string("message_reference ")
					+ key + " must be a snowflake string");
				return 0;
			}
		}
		if ((reference.count("fail_if_not_exists") > 0)
			&& !reference.at("fail_if_not_exists").is_boolean())
		{
			FailFull(native_name,
				"message_reference fail_if_not_exists must be a bool");
			return 0;
		}
		if ((reference.count("type") > 0))
		{
			std::int64_t type = 0;
			if (!JsonIntInRange(reference.at("type"), 0, 1, type))
			{
				FailFull(native_name,
					"message_reference type must be 0 (default) or "
					"1 (forward)");
				return 0;
			}
		}
	}
	if ((options.count("sticker_ids") > 0)
		&& !NormaliseSnowflakeList(options["sticker_ids"], 3,
			native_name, "sticker_ids"))
		return 0;
	std::int64_t flags = 0;
	if ((options.count("flags") > 0)
		&& (!JsonIntInRange(options.at("flags"), 0,
				kSendFullFlagsMask, flags)
			|| (flags & ~kSendFullFlagsMask) != 0))
	{
		FailFull(native_name,
			"flags may only contain SUPPRESS_EMBEDS (4), "
			"SUPPRESS_NOTIFICATIONS (4096), IS_VOICE_MESSAGE (8192) "
			"and IS_COMPONENTS_V2 (32768)");
		return 0;
	}
	if ((options.count("tts") > 0) && !options.at("tts").is_boolean())
	{
		FailFull(native_name, "tts must be a bool");
		return 0;
	}
	if ((options.count("nonce") > 0))
	{
		json const &nonce = options.at("nonce");
		bool const ok = (nonce.is_string()
				&& !nonce.get<std::string>().empty()
				&& nonce.get<std::string>().size() <= 25
				&& !HasControlChars(nonce.get<std::string>()))
			|| nonce.is_number_integer()
			|| nonce.is_number_unsigned();
		if (!ok)
		{
			FailFull(native_name,
				"nonce must be a string of at most 25 characters or "
				"an integer");
			return 0;
		}
	}
	if ((options.count("enforce_nonce") > 0))
	{
		if (!options.at("enforce_nonce").is_boolean())
		{
			FailFull(native_name, "enforce_nonce must be a bool");
			return 0;
		}
		if (options.at("enforce_nonce").get<bool>()
			&& !(options.count("nonce") > 0))
		{
			FailFull(native_name, "enforce_nonce needs a nonce");
			return 0;
		}
	}
	if ((options.count("thread_name") > 0)
		&& !ValidateText(options.at("thread_name").is_string()
				? options.at("thread_name").get<std::string>()
				: std::string(),
			100, false, native_name, "thread_name"))
		return 0;
	if ((options.count("applied_tags") > 0))
	{
		if (!(options.count("thread_name") > 0))
		{
			FailFull(native_name,
				"applied_tags needs thread_name (forum/media post)");
			return 0;
		}
		if (!NormaliseSnowflakeList(options["applied_tags"], 5,
				native_name, "applied_tags"))
			return 0;
	}
	for (const char *key : {"soundboard_sound_id",
			"soundboard_source_guild_id"})
	{
		if ((options.count(key) > 0)
			&& (!options.at(key).is_string()
				|| !utils::IsValidSnowflake(
					options.at(key).get<std::string>())))
		{
			FailFull(native_name,
				std::string(key) + " must be a snowflake string");
			return 0;
		}
	}
	if ((options.count("soundboard_source_guild_id") > 0)
		&& !(options.count("soundboard_sound_id") > 0))
	{
		FailFull(native_name,
			"soundboard_source_guild_id needs soundboard_sound_id");
		return 0;
	}
	if ((options.count("poll") > 0)
		&& !options.at("poll").is_object())
	{
		FailFull(native_name, "poll must be an object");
		return 0;
	}
	if ((options.count("shared_client_theme") > 0)
		&& !options.at("shared_client_theme").is_object())
	{
		FailFull(native_name, "shared_client_theme must be an object");
		return 0;
	}
	if ((flags & (1 << 13)) != 0)
	{
		bool voice_ready = false;
		for (auto const &spec : specs)
		{
			voice_ready = voice_ready
				|| ((spec.metadata.count("duration_secs") > 0)
					&& (spec.metadata.count("waveform") > 0));
		}
		if (!voice_ready)
		{
			FailFull(native_name,
				"IS_VOICE_MESSAGE needs one attachment with "
				"duration_secs and waveform metadata");
			return 0;
		}
	}

	bool const has_body = !content.empty()
		|| ((options.count("embeds") > 0)
			&& !options.at("embeds").empty())
		|| ((options.count("components") > 0)
			&& !options.at("components").empty())
		|| ((options.count("sticker_ids") > 0)
			&& !options.at("sticker_ids").empty())
		|| (options.count("poll") > 0)
		|| (options.count("message_reference") > 0)
		|| (options.count("soundboard_sound_id") > 0)
		|| !specs.empty();
	if (!has_body)
	{
		FailFull(native_name,
			"message needs content, embeds, components, "
			"sticker_ids, a poll, a message_reference, a "
			"soundboard sound or an attachment");
		return 0;
	}

	json payload = options;
	if (!content.empty())
		payload["content"] = content;
	return QueueFullMessage(amx, params, native_name, "POST",
		"/channels/" + channel_id + "/messages", std::move(payload),
		specs, attachments_present,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_EditMessageFull(const channel_id[],
//     const message_id[], const options_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /channels/{channel.id}/messages/{message.id} with content
// (string, or null to clear), embeds, components,
// allowed_mentions, flags (SUPPRESS_EMBEDS only, per Discord) and
// attachment replacement: "attachments" absent keeps the current
// set, [] removes all, entries with an existing id keep that
// attachment, entries with file_path (or a "files" CSV) upload new
// ones -- mixed keep+upload goes multipart in one PATCH.
AMX_DEFINE_NATIVE_IMPL(DCC_EditMessageFull, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditMessageFull", params,
		"sssss");
	const char *native_name = "DCC_EditMessageFull";
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	json options;
	if (!ValidateSnowflake(channel_id, native_name, "channel_id")
		|| !ValidateSnowflake(message_id, native_name, "message_id")
		|| !ParseFullOptions(native_name,
			amx_GetCppString(amx, params[3]), false, options)
		|| !CheckOptionKeys(options, native_name,
			{"content", "embeds", "components", "allowed_mentions",
				"flags", "files", "attachments"}))
		return 0;

	if ((options.count("content") > 0)
		&& !options.at("content").is_null()
		&& (!options.at("content").is_string()
			|| !ValidateText(
				options.at("content").get<std::string>(),
				kMaxContentCodepoints, true, native_name, "content")))
		return 0;
	if ((options.count("embeds") > 0)
		&& !options.at("embeds").is_null()
		&& !ValidateObjectArray(options.at("embeds"), 10,
			native_name, "embeds"))
		return 0;
	if ((options.count("components") > 0)
		&& !options.at("components").is_null()
		&& !ValidateObjectArray(options.at("components"), 40,
			native_name, "components"))
		return 0;
	if ((options.count("allowed_mentions") > 0))
	{
		json allowed_mentions;
		if (!ParseAllowedMentions(DumpJson(options.at("allowed_mentions")),
				allowed_mentions, native_name))
			return 0;
	}
	if ((options.count("flags") > 0))
	{
		std::int64_t flags = 0;
		if (!JsonIntInRange(options.at("flags"), 0, kEditFlagsMask,
				flags)
			|| (flags & ~kEditFlagsMask) != 0)
		{
			FailFull(native_name,
				"edit flags may only contain SUPPRESS_EMBEDS (4) "
				"or 0");
			return 0;
		}
	}

	std::vector<AttachmentSpec> specs;
	bool attachments_present = false;
	if (!ParseAttachmentSpecs(options, true, native_name, specs,
			attachments_present))
		return 0;
	options.erase("files");
	options.erase("attachments");
	if (options.empty() && !attachments_present)
	{
		FailFull(native_name, "nothing to edit");
		return 0;
	}

	return QueueFullMessage(amx, params, native_name, "PATCH",
		MessagePath(channel_id, message_id), options, specs,
		attachments_present, amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

namespace
{
	// String-list search filter: a bare string or an array of
	// strings, each entry checked by `valid`. Appends one repeated
	// query parameter per entry (Discord's array form).
	bool AppendStringListQuery(json const &options, const char *key,
		std::size_t max_count, std::size_t max_length,
		std::vector<std::string> const &allowed,
		bool allow_negation, const char *native_name,
		std::string &query, bool &any_filter)
	{
		if (!(options.count(key) > 0))
			return true;
		json value = options.at(key);
		if (value.is_string())
			value = json::array({value});
		if (!value.is_array() || value.empty()
			|| value.size() > max_count)
			return FailFull(native_name, std::string(key)
				+ " must be a string or an array of at most "
				+ std::to_string(max_count) + " strings");
		for (auto const &entry : value)
		{
			if (!entry.is_string())
				return FailFull(native_name,
					std::string(key) + " entries must be strings");
			std::string const text = entry.get<std::string>();
			if (text.empty() || text.size() > max_length
				|| HasControlChars(text))
				return FailFull(native_name, std::string(key)
					+ " entries must be 1-"
					+ std::to_string(max_length)
					+ " characters without control characters");
			if (!allowed.empty())
			{
				std::string const bare =
					allow_negation && text.front() == '-'
						? text.substr(1) : text;
				if (std::find(allowed.begin(), allowed.end(), bare)
					== allowed.end())
					return FailFull(native_name, std::string(key)
						+ " entry '" + text + "' is not supported");
			}
			query += query.empty() ? "?" : "&";
			query += key;
			query += "=";
			query += utils::UrlEncodeQueryValue(text);
			any_filter = true;
		}
		return true;
	}

	bool AppendSnowflakeListQuery(json &options, const char *key,
		const char *native_name, std::string &query, bool &any_filter)
	{
		if (!(options.count(key) > 0))
			return true;
		if (!NormaliseSnowflakeList(options[key], 100, native_name,
				key)
			|| options.at(key).empty())
		{
			if ((options.count(key) > 0) && options.at(key).is_array()
				&& options.at(key).empty())
				FailFull(native_name,
					std::string(key) + " must not be empty");
			return false;
		}
		for (auto const &entry : options.at(key))
		{
			query += query.empty() ? "?" : "&";
			query += key;
			query += "=";
			query += entry.get<std::string>();
			any_filter = true;
		}
		return true;
	}
} // namespace

// native bool:DCC_SearchGuildMessagesEx(const guild_id[],
//     const options_json[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/messages/search with the full filter set.
// options_json keys (all optional, at least one filter required):
// content, author_id, channel_id, mentions (snowflake or array,
// max 100 each), mention_everyone, has (link/embed/file/image/
// video/sound/sticker/poll/snapshot, '-' negates), embed_type
// (image/video/gif/sound/article), link_hostname, embed_provider,
// attachment_filename, attachment_extension (string or array),
// author_type (user/bot/webhook, '-' negates), pinned,
// include_nsfw, min_id, max_id, sort_by (timestamp/relevance),
// sort_order (asc/desc), offset (0-9975), limit (1-25), slop
// (0-100). This is the full-filter sibling of the subset
// DCC_SearchGuildMessages in natives_guild.cpp; both names stay.
AMX_DEFINE_NATIVE_IMPL(DCC_SearchGuildMessagesEx, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SearchGuildMessagesEx", params,
		"ssss");
	const char *native_name = "DCC_SearchGuildMessagesEx";
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	json options;
	if (!ValidateSnowflake(guild_id, native_name, "guild_id")
		|| !ParseFullOptions(native_name,
			amx_GetCppString(amx, params[2]), false, options)
		|| !CheckOptionKeys(options, native_name,
			{"content", "author_id", "channel_id", "mentions",
				"mention_everyone", "has", "embed_type",
				"link_hostname", "embed_provider",
				"attachment_filename", "attachment_extension",
				"author_type", "pinned", "include_nsfw", "min_id",
				"max_id", "sort_by", "sort_order", "offset", "limit",
				"slop"}))
		return 0;

	std::string query;
	bool any_filter = false;
	auto add_param = [&](const char *key, std::string const &value) {
		query += query.empty() ? "?" : "&";
		query += key;
		query += "=";
		query += utils::UrlEncodeQueryValue(value);
	};

	if ((options.count("content") > 0))
	{
		if (!options.at("content").is_string()
			|| !ValidateText(
				options.at("content").get<std::string>(), 1024,
				false, native_name, "content"))
			return 0;
		add_param("content", options.at("content").get<std::string>());
		any_filter = true;
	}
	if (!AppendSnowflakeListQuery(options, "author_id", native_name,
			query, any_filter)
		|| !AppendSnowflakeListQuery(options, "channel_id",
			native_name, query, any_filter)
		|| !AppendSnowflakeListQuery(options, "mentions", native_name,
			query, any_filter))
		return 0;
	for (const char *key : {"mention_everyone", "pinned",
			"include_nsfw"})
	{
		if (!(options.count(key) > 0))
			continue;
		if (!options.at(key).is_boolean())
		{
			FailFull(native_name,
				std::string(key) + " must be a bool");
			return 0;
		}
		add_param(key, options.at(key).get<bool>() ? "true" : "false");
		if (std::string(key) != "include_nsfw")
			any_filter = true;
	}
	if (!AppendStringListQuery(options, "has", 20, 32,
			{"link", "embed", "file", "image", "video", "sound",
				"sticker", "poll", "snapshot"},
			true, native_name, query, any_filter)
		|| !AppendStringListQuery(options, "embed_type", 20, 32,
			{"image", "video", "gif", "sound", "article"}, true,
			native_name, query, any_filter)
		|| !AppendStringListQuery(options, "author_type", 20, 32,
			{"user", "bot", "webhook"}, true, native_name, query,
			any_filter)
		|| !AppendStringListQuery(options, "link_hostname", 100, 255,
			{}, false, native_name, query, any_filter)
		|| !AppendStringListQuery(options, "embed_provider", 100, 256,
			{}, false, native_name, query, any_filter)
		|| !AppendStringListQuery(options, "attachment_filename", 100,
			1024, {}, false, native_name, query, any_filter)
		|| !AppendStringListQuery(options, "attachment_extension",
			100, 32, {}, false, native_name, query, any_filter))
		return 0;
	for (const char *key : {"min_id", "max_id"})
	{
		if (!(options.count(key) > 0))
			continue;
		if (!options.at(key).is_string()
			|| !utils::IsValidSnowflake(
				options.at(key).get<std::string>()))
		{
			FailFull(native_name,
				std::string(key) + " must be a snowflake string");
			return 0;
		}
		add_param(key, options.at(key).get<std::string>());
		any_filter = true;
	}
	if ((options.count("sort_by") > 0))
	{
		std::string const sort_by = options.at("sort_by").is_string()
			? options.at("sort_by").get<std::string>() : std::string();
		if (sort_by != "timestamp" && sort_by != "relevance")
		{
			FailFull(native_name,
				"sort_by must be \"timestamp\" or \"relevance\"");
			return 0;
		}
		add_param("sort_by", sort_by);
	}
	if ((options.count("sort_order") > 0))
	{
		std::string const sort_order =
			options.at("sort_order").is_string()
				? options.at("sort_order").get<std::string>()
				: std::string();
		if (sort_order != "asc" && sort_order != "desc")
		{
			FailFull(native_name,
				"sort_order must be \"asc\" or \"desc\"");
			return 0;
		}
		add_param("sort_order", sort_order);
	}
	std::int64_t limit = 25;
	std::int64_t offset = 0;
	std::int64_t slop = -1;
	if (((options.count("limit") > 0)
			&& !JsonIntInRange(options.at("limit"), 1, 25, limit))
		|| ((options.count("offset") > 0)
			&& !JsonIntInRange(options.at("offset"), 0, 9975, offset))
		|| ((options.count("slop") > 0)
			&& !JsonIntInRange(options.at("slop"), 0, 100, slop)))
	{
		FailFull(native_name,
			"limit must be 1-25, offset 0-9975, slop 0-100");
		return 0;
	}
	if (!any_filter)
	{
		FailFull(native_name,
			"give at least one search filter (content, author_id, "
			"channel_id, mentions, has, ...)");
		return 0;
	}
	add_param("limit", std::to_string(limit));
	if (offset != 0)
		add_param("offset", std::to_string(offset));
	if (slop != -1)
		add_param("slop", std::to_string(slop));

	return QueueMsgRequest(amx, params, native_name, "GET",
		"/guilds/" + guild_id + "/messages/search" + query, "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_FetchGuildWidgetPng(const guild_id[],
//     const style[], const file_path[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/widget.png (style "", shield, banner1-4),
// saved as binary to file_path on the server disk. The Http body
// is binary-safe end to end (Beast dynamic_body ->
// buffers_to_string into std::string, 8 MiB parser cap); this
// native deliberately bypasses MakeMsgResponseCallback, which
// truncates bodies at the first NUL for Pawn strings. The file is
// written on the main thread (temp file + rename in the same
// directory) before the callback runs. Callback body on success
// is {"file_path":"...","bytes":N}; on a Discord error it is the
// raw error JSON; status 0 means the PNG was not written (network
// failure, non-PNG body, or local write error).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildWidgetPng, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildWidgetPng", params,
		"sssss");
	const char *native_name = "DCC_FetchGuildWidgetPng";
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const style = amx_GetCppString(amx, params[2]);
	std::string const file_path = amx_GetCppString(amx, params[3]);
	std::string const cb_name = amx_GetCppString(amx, params[4]);
	std::string const cb_format = amx_GetCppString(amx, params[5]);
	if (!ValidateSnowflake(guild_id, native_name, "guild_id"))
		return 0;
	if (!style.empty() && style != "shield" && style != "banner1"
		&& style != "banner2" && style != "banner3"
		&& style != "banner4")
	{
		FailFull(native_name,
			"style must be \"\", shield, banner1, banner2, banner3 "
			"or banner4");
		return 0;
	}
	if (file_path.empty() || file_path.size() > 1024
		|| HasControlChars(file_path))
	{
		FailFull(native_name, "invalid file_path");
		return 0;
	}

	MsgRestCallback_t cb;
	if (!PrepareMsgCallback(amx, cb_name, cb_format, params, 6,
			native_name, nullptr, cb))
		return 0;

	std::string path = "/guilds/" + guild_id + "/widget.png";
	if (!style.empty())
		path += "?style=" + style;
	Network::Get()->Http().Request("GET", path, "",
		[cb, file_path, path](Http::Response response) {
			unsigned int status = response.status;
			std::string body = std::move(response.body);
			bool const queued = PawnDispatcher::Get()->Dispatch(
				[cb, file_path, path, status,
					body = std::move(body)]() mutable {
					// Main thread: write the PNG here, never on
					// the HTTP thread, then answer exactly once.
					static const char kPngMagic[] = {
						'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a',
						'\n'};
					if (status / 100 == 2
						&& (body.size() < sizeof(kPngMagic)
							|| body.compare(0, sizeof(kPngMagic),
								   kPngMagic, sizeof(kPngMagic))
								!= 0))
					{
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"DCC_FetchGuildWidgetPng: {} returned "
							"status {} with a non-PNG body ({} bytes); "
							"nothing written",
							path, status, body.size());
						status = 0;
						body = "{\"message\":\"response was not a "
							"PNG\"}";
					}
					if (status / 100 == 2)
					{
						std::string const temp_path =
							file_path + ".tmp";
						bool written = false;
						{
							std::ofstream out(temp_path,
								std::ios::binary | std::ios::trunc);
							if (out)
							{
								out.write(body.data(),
									static_cast<std::streamsize>(
										body.size()));
								out.close();
								written = static_cast<bool>(out);
							}
						}
						if (written
							&& std::rename(temp_path.c_str(),
								   file_path.c_str())
								!= 0)
							written = false;
						if (!written)
						{
							std::remove(temp_path.c_str());
							Logger::Get()->Log(
								samplog_LogLevel::ERROR,
								"DCC_FetchGuildWidgetPng: cannot "
								"write '{}'",
								file_path);
							status = 0;
							body = "{\"message\":\"cannot write "
								"file_path\"}";
						}
						else
						{
							json const summary = {
								{"file_path", file_path},
								{"bytes",
									static_cast<std::uint64_t>(
										body.size())},
							};
							body = DumpJson(summary);
						}
					}
					else
					{
						// Error body is JSON text; keep the Pawn
						// string NUL-safe like every other body.
						std::size_t const nul = body.find('\0');
						if (nul != std::string::npos)
							body.resize(nul);
						if (status != 0)
							Logger::Get()->Log(
								samplog_LogLevel::ERROR,
								"DCC_FetchGuildWidgetPng: {} failed: "
								"status {}",
								path, status);
					}
					DeliverMsgCallback(cb, status, std::move(body));
				});
			if (!queued)
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"DCC_FetchGuildWidgetPng: dispatcher queue "
					"full/stopped, result dropped");
		},
		Http::RequestOptions());
	return 1;
}

// Null-terminated table for the coordinator to merge into main.cpp's
// native_list (see natives_message.hpp).
const AMX_NATIVE_INFO message_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchMessage)
	AMX_DEFINE_NATIVE(DCC_FetchChannelMessages)
	AMX_DEFINE_NATIVE(DCC_SendMessageEx)
	AMX_DEFINE_NATIVE(DCC_SendMessageWithAttachment)
	AMX_DEFINE_NATIVE(DCC_CreatePollMessage)
	AMX_DEFINE_NATIVE(DCC_EditMessageById)
	AMX_DEFINE_NATIVE(DCC_DeleteMessageById)
	AMX_DEFINE_NATIVE(DCC_BulkDeleteMessages)
	AMX_DEFINE_NATIVE(DCC_CrosspostMessage)
	AMX_DEFINE_NATIVE(DCC_PinMessage)
	AMX_DEFINE_NATIVE(DCC_UnpinMessage)
	AMX_DEFINE_NATIVE(DCC_FetchChannelPins)
	AMX_DEFINE_NATIVE(DCC_AddMessageReaction)
	AMX_DEFINE_NATIVE(DCC_RemoveOwnMessageReaction)
	AMX_DEFINE_NATIVE(DCC_RemoveUserMessageReaction)
	AMX_DEFINE_NATIVE(DCC_RemoveAllMessageReactions)
	AMX_DEFINE_NATIVE(DCC_RemoveMessageEmojiReactions)
	AMX_DEFINE_NATIVE(DCC_FetchMessageReactions)
	AMX_DEFINE_NATIVE(DCC_FetchPollAnswerVoters)
	AMX_DEFINE_NATIVE(DCC_EndPoll)
	AMX_DEFINE_NATIVE(DCC_GetMessageType)
	AMX_DEFINE_NATIVE(DCC_IsMessagePinned)
	AMX_DEFINE_NATIVE(DCC_GetMessageTimestamp)
	AMX_DEFINE_NATIVE(DCC_GetMessageEditedTimestamp)
	AMX_DEFINE_NATIVE(DCC_GetMessageFlags)
	AMX_DEFINE_NATIVE(DCC_GetMessageAttachmentCount)
	AMX_DEFINE_NATIVE(DCC_GetMessageEmbedCount)
	AMX_DEFINE_NATIVE(DCC_HasMessagePoll)
	AMX_DEFINE_NATIVE(DCC_SendMessageFull)
	AMX_DEFINE_NATIVE(DCC_EditMessageFull)
	AMX_DEFINE_NATIVE(DCC_SearchGuildMessagesEx)
	AMX_DEFINE_NATIVE(DCC_FetchGuildWidgetPng)
	{nullptr, nullptr}
};
