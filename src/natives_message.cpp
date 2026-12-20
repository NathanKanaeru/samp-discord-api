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

#include <atomic>
#include <cctype>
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
	{nullptr, nullptr}
};
