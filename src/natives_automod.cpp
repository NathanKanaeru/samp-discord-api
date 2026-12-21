// Phase-2 automod / scheduled-event / application-domain natives:
// typed REST for auto-moderation rules, guild scheduled events, the
// current application (+ activity instances), SKUs, entitlements,
// subscriptions and lobbies, plus the gateway dispatch forwards for
// those domains. See natives_automod.hpp for the callback/return
// conventions and src/inc/automod.inc.txt for the Pawn declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest in natives.cpp (and its miniature copy in
// natives_message.cpp). It is duplicated here because those
// implementations live in anonymous namespaces; when the coordinator
// next touches all three files, hoisting one shared RestCallback
// helper into a header is the clean follow-up. Behaviour
// (validation, 64 KiB body cap, 'r' rejection, main-thread
// delivery, exactly-once) is kept identical on purpose.

#include "natives_automod.hpp"
#include "Network.hpp"
#include "Bot.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"

#include <atomic>
#include <cctype>
#include <cstdint>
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
	// JSON argument caps. trigger_metadata can legitimately hold
	// 1000 keywords of 60 chars (~64 KiB with quotes/commas);
	// actions/members/metadata are far smaller.
	constexpr std::size_t kMaxTriggerMetadataJson = 128 * 1024;
	constexpr std::size_t kMaxActionsJson = 16 * 1024;
	constexpr std::size_t kMaxMembersJson = 32 * 1024;
	constexpr std::size_t kMaxMetadataJson = 8 * 1024;
	constexpr std::size_t kMaxSmallJson = 16 * 1024;
	constexpr std::size_t kMaxImageDataUri = 2 * 1024 * 1024;

	bool ShouldLogSampled(std::atomic<unsigned long long> &counter)
	{
		unsigned long long const n = counter.fetch_add(1) + 1;
		return n <= 4 || n % 256 == 0;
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
	struct AmUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct AmRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<AmUserArg> args;
	};
	using AmRestCallback_t = std::shared_ptr<AmRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget); returns false only when a
	// named callback is invalid.
	bool PrepareAmCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, AmRestCallback_t &out)
	{
		out = std::make_shared<AmRestCallback>();
		out->amx = amx;
		out->name = cb_name;
		out->format = cb_format;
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
			AmUserArg arg;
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
				arg.kind = AmUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = AmUserArg::Kind::String;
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
				arg.kind = AmUserArg::Kind::Array;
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
	void DeliverAmCallback(AmRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping automod REST callback '{}' for unloaded "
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
				case AmUserArg::Kind::Cell:
					cells += 1;
					break;
				case AmUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case AmUserArg::Kind::Array:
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
						"automod REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"automod REST callback '{}': response body truncated "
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
			case AmUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case AmUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case AmUserArg::Kind::Array:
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
					"automod REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	bool DispatchAmResult(AmRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		bool const queued = PawnDispatcher::Get()->Dispatch(
			[cb, status, body = std::move(body)]() mutable {
				DeliverAmCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"automod REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}

	Http::ResponseCb_t MakeAmResponseCallback(AmRestCallback_t cb,
		std::string method, std::string path)
	{
		return [cb, method, path](Http::Response response) {
			if (!cb || cb->name.empty())
			{
				if (response.status / 100 != 2)
				{
					static std::atomic<unsigned long long> s_Failed{0};
					if (ShouldLogSampled(s_Failed))
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"automod REST {} {} failed: status {}",
							method, path, response.status);
				}
				return;
			}
			std::string body = std::move(response.body);
			std::size_t const nul = body.find('\0');
			if (nul != std::string::npos)
				body.resize(nul);
			if (body.size() > kMaxResponseBody)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"automod REST {} {}: response body truncated from "
					"{} to {} bytes for callback '{}'",
					method, path, body.size(), kMaxResponseBody, cb->name);
			}
			DispatchAmResult(cb, response.status, std::move(body));
		};
	}

	// Prepare the callback and queue a JSON request. Arguments
	// must already be validated by the caller.
	cell QueueAmRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string body,
		std::string audit_reason, std::string const &cb_name,
		std::string const &cb_format, cell param_offset,
		std::string bearer_token = std::string())
	{
		AmRestCallback_t cb;
		if (!PrepareAmCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		// Empty = bot token (all pre-C3 natives). Non-empty =
		// OAuth2 Bearer instead of bot auth; Http validates the
		// charset and never logs the token.
		options.bearer_token = std::move(bearer_token);
		Network::Get()->Http().Request(method, path, body,
			MakeAmResponseCallback(cb, method, path), std::move(options));
		return 1;
	}

	// Bearer token argument of the *Ex lobby natives: required,
	// opaque OAuth2 credential. Same charset/length rule Http
	// enforces, checked here so the native returns false (no
	// callback) instead of queueing a doomed request. The token
	// is never logged (wrappers censor it with '*' too).
	bool ValidateBearerToken(std::string const &token,
		const char *native_name)
	{
		bool ok = !token.empty() && token.size() <= 512;
		for (char const c : token)
		{
			ok = ok && ((c >= 'A' && c <= 'Z')
				|| (c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9') || c == '-' || c == '.'
				|| c == '_' || c == '~' || c == '+' || c == '/'
				|| c == '=');
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid bearer_token (expected the user's "
				"OAuth2 access token, 1-512 characters)", native_name);
		}
		return ok;
	}

	// Local failure after argument validation (application id not
	// known yet): the callback, when given, fires exactly once
	// with status 0 and the native returns true; fire-and-forget
	// returns false. Mirrors the unreadable-file rule of
	// DCC_SendMessageWithAttachment.
	cell DeliverLocalFailure(AMX *amx, cell *params,
		const char *native_name, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		if (cb_name.empty())
			return 0;
		AmRestCallback_t cb;
		if (!PrepareAmCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;
		return DispatchAmResult(cb, 0, std::string()) ? 1 : 0;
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

	// -1 = unchanged sentinel, otherwise min..max.
	bool ValidateOptionalRange(cell value, cell min_value, cell max_value,
		const char *native_name, const char *what)
	{
		return value == -1
			|| ValidateRange(value, min_value, max_value, native_name, what);
	}

	// Strict UTF-8 check + codepoint count (Discord limits text
	// fields by characters, not bytes). Same implementation as
	// natives_message.cpp.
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

	// The bundled nlohmann::json predates contains().
	bool HasKey(json const &data, const char *key)
	{
		return data.is_object() && data.find(key) != data.end();
	}

	std::string DumpJson(json const &data)
	{
		std::string out;
		utils::TryDumpJson(data, out);
		return out;
	}

	// Parse a JSON argument with a size cap. `what` names the
	// argument in log lines. Empty input is the caller's concern
	// (sentinel handling differs per native).
	bool ParseJsonArg(std::string const &text, std::size_t max_size,
		json &out, const char *native_name, const char *what)
	{
		if (text.size() > max_size)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is too long (maximum {} bytes)",
				native_name, what, max_size);
			return false;
		}
		out = utils::ParseJsonSafe(text);
		if (out.is_discarded())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is not valid JSON", native_name, what);
			return false;
		}
		return true;
	}

	// ISO8601 timestamp as Discord accepts it:
	// YYYY-MM-DDTHH:MM:SS(.fraction)?(Z|+HH:MM|-HH:MM)
	// Shape and field ranges are checked; calendar validity
	// (e.g. Feb 30) and past/future rules are Discord's to judge.
	bool ValidateIso8601(std::string const &text, const char *native_name,
		const char *what)
	{
		auto fail = [&]() {
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid {} '{}' (expected an ISO8601 timestamp "
				"like \"2026-12-25T20:00:00Z\")",
				native_name, what, utils::TruncateForLog(text, 64));
			return false;
		};
		if (text.size() < 20 || text.size() > 40)
			return fail();
		auto digit = [&](std::size_t i) {
			return std::isdigit(static_cast<unsigned char>(text[i])) != 0;
		};
		auto num = [&](std::size_t i, std::size_t n) {
			int value = 0;
			for (std::size_t j = 0; j < n; ++j)
				value = value * 10 + (text[i + j] - '0');
			return value;
		};
		for (std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u, 11u, 12u,
				14u, 15u, 17u, 18u})
		{
			if (!digit(i))
				return fail();
		}
		if (text[4] != '-' || text[7] != '-' || text[10] != 'T'
			|| text[13] != ':' || text[16] != ':')
			return fail();
		int const month = num(5, 2);
		int const day = num(8, 2);
		int const hour = num(11, 2);
		int const minute = num(14, 2);
		int const second = num(17, 2);
		if (month < 1 || month > 12 || day < 1 || day > 31
			|| hour > 23 || minute > 59 || second > 60)
			return fail();
		std::size_t i = 19;
		if (i < text.size() && text[i] == '.')
		{
			++i;
			std::size_t const frac_start = i;
			while (i < text.size() && digit(i))
				++i;
			if (i == frac_start || i - frac_start > 9)
				return fail();
		}
		if (i >= text.size())
			return fail();
		if (text[i] == 'Z')
			return i + 1 == text.size() ? true : fail();
		if (text[i] != '+' && text[i] != '-')
			return fail();
		if (i + 6 != text.size() || !digit(i + 1) || !digit(i + 2)
			|| text[i + 3] != ':' || !digit(i + 4) || !digit(i + 5)
			|| num(i + 1, 2) > 14 || num(i + 4, 2) > 59)
			return fail();
		return true;
	}

	// https URL for application fields (interactions endpoint,
	// role-connections verification, custom install URL).
	bool ValidateHttpsUrl(std::string const &url, const char *native_name,
		const char *what)
	{
		if (url.size() > 512 || url.compare(0, 8, "https://") != 0
			|| url.size() <= 8 || HasControlChars(url)
			|| url.find_first_of(" \t\"'<>") != std::string::npos)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid {} '{}' (expected an https:// URL)",
				native_name, what, utils::TruncateForLog(url, 64));
			return false;
		}
		return true;
	}

	// Image data URI ("data:image/png;base64,....") for scheduled
	// event cover / application icon / cover image.
	bool ValidateImageDataUri(std::string const &uri,
		const char *native_name, const char *what)
	{
		static const char *const kPrefixes[] = {
			"data:image/png;base64,",
			"data:image/jpeg;base64,",
			"data:image/gif;base64,",
			"data:image/webp;base64,",
		};
		std::size_t prefix_len = 0;
		for (const char *prefix : kPrefixes)
		{
			std::size_t const len = std::string(prefix).size();
			if (uri.compare(0, len, prefix) == 0)
				prefix_len = len;
		}
		bool ok = prefix_len > 0 && uri.size() > prefix_len
			&& uri.size() <= kMaxImageDataUri;
		if (ok)
		{
			for (std::size_t i = prefix_len; i < uri.size(); ++i)
			{
				char const c = uri[i];
				if (!std::isalnum(static_cast<unsigned char>(c))
					&& c != '+' && c != '/' && c != '=')
				{
					ok = false;
					break;
				}
			}
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid {} (expected a data:image/png|jpeg|gif|"
				"webp;base64,... URI of at most {} bytes)",
				native_name, what, kMaxImageDataUri);
			return false;
		}
		return true;
	}

	// Resolve an application_id argument: "" means this bot's
	// application (learned at READY). Returns false with `out`
	// empty when it is not known yet -- the caller then answers
	// through DeliverLocalFailure instead of sending a request to
	// a wrong path. A non-empty invalid id is a plain validation
	// failure (also false, but `invalid` set so the caller returns
	// 0 without a callback).
	bool ResolveApplicationId(std::string const &given, std::string &out,
		bool &invalid, const char *native_name)
	{
		invalid = false;
		out.clear();
		if (!given.empty())
		{
			if (!ValidateSnowflake(given, native_name, "application_id"))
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
				"{}: application id is not known yet (bot not ready); "
				"pass application_id explicitly or retry after "
				"DCC_OnGuildCreate", native_name);
			return false;
		}
		return true;
	}
} // namespace

// ---------------------------------------------------------------------------
// Auto-moderation rules
// ---------------------------------------------------------------------------

namespace
{
	// Trigger types (Discord): 1 KEYWORD, 3 SPAM, 4 KEYWORD_PRESET,
	// 5 MENTION_SPAM, 6 MEMBER_PROFILE. (2 was a deprecated ML spam
	// trigger and is rejected.)
	bool IsValidTriggerType(cell trigger_type)
	{
		return trigger_type == 1 || trigger_type == 3
			|| trigger_type == 4 || trigger_type == 5
			|| trigger_type == 6;
	}

	bool ValidateStringArray(json const &value, std::size_t max_count,
		std::size_t max_chars, const char *native_name, const char *what)
	{
		if (!value.is_array() || value.size() > max_count)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: trigger_metadata.{} must be an array of at most "
				"{} strings", native_name, what, max_count);
			return false;
		}
		for (auto const &entry : value)
		{
			if (!entry.is_string()
				|| !ValidateText(entry.get<std::string>(), max_chars,
					false, native_name, what))
				return false;
		}
		return true;
	}

	// Validate trigger_metadata against the trigger type.
	// trigger_type -1 = unknown (modify of an existing rule): the
	// shape is validated generically with the loosest documented
	// limits, because the rule's real trigger type is not known
	// locally. On success `out` is the object to send; empty input
	// yields an empty object (callers decide whether to send it).
	bool ParseTriggerMetadata(std::string const &text, cell trigger_type,
		json &out, const char *native_name)
	{
		out = json::object();
		if (text.empty())
		{
			// Only SPAM (and unknown-trigger modify, where the
			// field is simply left unchanged by the caller) may
			// omit metadata entirely.
			if (trigger_type == 3 || trigger_type == -1)
				return true;
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: trigger_metadata_json is required for this "
				"trigger_type", native_name);
			return false;
		}
		json parsed;
		if (!ParseJsonArg(text, kMaxTriggerMetadataJson, parsed,
				native_name, "trigger_metadata_json"))
			return false;
		if (!parsed.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: trigger_metadata_json must be a JSON object",
				native_name);
			return false;
		}

		bool const keyword_like = trigger_type == 1 || trigger_type == 6;
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			std::string const key = it.key();
			json const &value = it.value();
			if (key == "keyword_filter" || key == "regex_patterns"
				|| key == "allow_list")
			{
				bool const allowed = trigger_type == -1 || keyword_like
					|| (key == "allow_list" && trigger_type == 4);
				if (!allowed)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata.{} is not valid for "
						"trigger_type {}", native_name, key, trigger_type);
					return false;
				}
				std::size_t const max_count = key == "regex_patterns" ? 10
					: key == "keyword_filter" ? 1000
					: (trigger_type == 4 || trigger_type == -1) ? 1000
					: 100;
				std::size_t const max_chars =
					key == "regex_patterns" ? 260 : 60;
				if (!ValidateStringArray(value, max_count, max_chars,
						native_name, key.c_str()))
					return false;
			}
			else if (key == "presets")
			{
				if (trigger_type != -1 && trigger_type != 4)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata.presets is only valid "
						"for KEYWORD_PRESET rules", native_name);
					return false;
				}
				if (!value.is_array() || value.empty()
					|| value.size() > 3)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata.presets must be an array "
						"of 1-3 preset types", native_name);
					return false;
				}
				for (auto const &entry : value)
				{
					if (!entry.is_number_integer()
						|| entry.get<std::int64_t>() < 1
						|| entry.get<std::int64_t>() > 3)
					{
						Logger::Get()->LogNative(
							samplog_LogLevel::ERROR,
							"{}: trigger_metadata.presets entries must "
							"be 1 (PROFANITY), 2 (SEXUAL_CONTENT) or "
							"3 (SLURS)", native_name);
						return false;
					}
				}
			}
			else if (key == "mention_total_limit")
			{
				if (trigger_type != -1 && trigger_type != 5)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata.mention_total_limit is "
						"only valid for MENTION_SPAM rules", native_name);
					return false;
				}
				if (!value.is_number_integer()
					|| value.get<std::int64_t>() < 1
					|| value.get<std::int64_t>() > 50)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata.mention_total_limit must "
						"be between 1 and 50", native_name);
					return false;
				}
			}
			else if (key == "mention_raid_protection_enabled")
			{
				if (trigger_type != -1 && trigger_type != 5)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata."
						"mention_raid_protection_enabled is only valid "
						"for MENTION_SPAM rules", native_name);
					return false;
				}
				if (!value.is_boolean())
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: trigger_metadata."
						"mention_raid_protection_enabled must be a "
						"boolean", native_name);
					return false;
				}
			}
			else
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown trigger_metadata key '{}'",
					native_name, key);
				return false;
			}
		}

		// Required-field rules per trigger (create only; on modify
		// the caller may send a partial replacement only if it is
		// complete for the rule's trigger, which Discord judges).
		if (keyword_like)
		{
			bool const has_keywords = HasKey(parsed, "keyword_filter")
				&& !parsed["keyword_filter"].empty();
			bool const has_regex = HasKey(parsed, "regex_patterns")
				&& !parsed["regex_patterns"].empty();
			if (!has_keywords && !has_regex)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: KEYWORD/MEMBER_PROFILE rules need a non-empty "
					"keyword_filter and/or regex_patterns", native_name);
				return false;
			}
		}
		else if (trigger_type == 4 && !HasKey(parsed, "presets"))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: KEYWORD_PRESET rules need trigger_metadata.presets",
				native_name);
			return false;
		}
		else if (trigger_type == 5
			&& !HasKey(parsed, "mention_total_limit")
			&& !HasKey(parsed, "mention_raid_protection_enabled"))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: MENTION_SPAM rules need mention_total_limit and/or "
				"mention_raid_protection_enabled", native_name);
			return false;
		}
		else if (trigger_type == 3 && !parsed.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: SPAM rules take no trigger_metadata (pass \"\" or "
				"\"{{}}\")", native_name);
			return false;
		}

		out = parsed;
		return true;
	}

	// Validate the actions array. trigger_type -1 = unknown
	// (modify): per-action shape is validated, trigger/action
	// combination rules are left to Discord.
	bool ParseAutoModActions(std::string const &text, cell trigger_type,
		json &out, const char *native_name)
	{
		json parsed;
		if (!ParseJsonArg(text, kMaxActionsJson, parsed, native_name,
				"actions_json"))
			return false;
		if (!parsed.is_array() || parsed.empty() || parsed.size() > 4)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: actions_json must be a JSON array of 1-4 action "
				"objects", native_name);
			return false;
		}

		bool seen[5] = {false, false, false, false, false};
		for (auto const &action : parsed)
		{
			if (!action.is_object())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: actions_json entries must be objects",
					native_name);
				return false;
			}
			for (auto it = action.begin(); it != action.end(); ++it)
			{
				if (it.key() != "type" && it.key() != "metadata")
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: unknown action key '{}'",
						native_name, it.key());
					return false;
				}
			}
			if (!HasKey(action, "type")
				|| !action["type"].is_number_integer())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: every action needs an integer \"type\"",
					native_name);
				return false;
			}
			std::int64_t const type = action["type"].get<std::int64_t>();
			if (type < 1 || type > 4 || seen[type])
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: action type must be 1-4 and appear at most "
					"once, got {}", native_name, type);
				return false;
			}
			seen[type] = true;

			// Trigger/action combinations Discord enforces.
			if (trigger_type != -1)
			{
				bool const member_profile = trigger_type == 6;
				if (type == 3 && trigger_type != 1 && trigger_type != 5)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: TIMEOUT actions are only valid for "
						"KEYWORD and MENTION_SPAM rules", native_name);
					return false;
				}
				if (type == 4 && !member_profile)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: BLOCK_MEMBER_INTERACTION actions are only "
						"valid for MEMBER_PROFILE rules", native_name);
					return false;
				}
				if (type == 1 && member_profile)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: BLOCK_MESSAGE actions are not valid for "
						"MEMBER_PROFILE rules (use "
						"BLOCK_MEMBER_INTERACTION)", native_name);
					return false;
				}
			}

			json metadata = json::object();
			if (HasKey(action, "metadata")
				&& !action["metadata"].is_null())
			{
				if (!action["metadata"].is_object())
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: action metadata must be an object",
						native_name);
					return false;
				}
				metadata = action["metadata"];
			}
			for (auto it = metadata.begin(); it != metadata.end(); ++it)
			{
				std::string const key = it.key();
				bool const allowed =
					(type == 1 && key == "custom_message")
					|| (type == 2 && key == "channel_id")
					|| (type == 3 && key == "duration_seconds");
				if (!allowed)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: action metadata key '{}' is not valid "
						"for action type {}", native_name, key, type);
					return false;
				}
			}
			if (type == 1 && HasKey(metadata, "custom_message")
				&& !metadata["custom_message"].is_null())
			{
				if (!metadata["custom_message"].is_string()
					|| !ValidateText(
						metadata["custom_message"].get<std::string>(),
						150, true, native_name, "custom_message"))
					return false;
			}
			if (type == 2)
			{
				if (!HasKey(metadata, "channel_id")
					|| !metadata["channel_id"].is_string()
					|| !ValidateSnowflake(
						metadata["channel_id"].get<std::string>(),
						native_name, "action channel_id"))
					return false;
			}
			if (type == 3)
			{
				if (!HasKey(metadata, "duration_seconds")
					|| !metadata["duration_seconds"].is_number_integer()
					|| metadata["duration_seconds"].get<std::int64_t>() < 1
					|| metadata["duration_seconds"].get<std::int64_t>()
						> 2419200)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: TIMEOUT actions need "
						"metadata.duration_seconds between 1 and "
						"2419200", native_name);
					return false;
				}
			}
		}

		out = parsed;
		return true;
	}

	std::string AutoModRulesPath(std::string const &guild_id)
	{
		return "/guilds/" + guild_id + "/auto-moderation/rules";
	}
} // namespace

// native bool:DCC_FetchAutoModRules(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of rule objects. Needs MANAGE_GUILD.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchAutoModRules, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchAutoModRules", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchAutoModRules", "guild_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_FetchAutoModRules", "GET",
		AutoModRulesPath(guild_id), "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_FetchAutoModRule(const guild_id[], const rule_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchAutoModRule, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchAutoModRule", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const rule_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchAutoModRule", "guild_id")
		|| !ValidateSnowflake(rule_id, "DCC_FetchAutoModRule", "rule_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_FetchAutoModRule", "GET",
		AutoModRulesPath(guild_id) + "/" + rule_id, "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_CreateAutoModRule(const guild_id[], const name[],
//     event_type, trigger_type, const trigger_metadata_json[],
//     const actions_json[], bool:enabled = false,
//     const exempt_roles[] = "", const exempt_channels[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// exempt_* are comma-separated snowflakes (roles max 20, channels
// max 50). Body is the created rule object. Needs MANAGE_GUILD
// (plus MODERATE_MEMBERS for a TIMEOUT action).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateAutoModRule, 12)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateAutoModRule", params,
		"ssddssdsssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	cell const event_type = params[3];
	cell const trigger_type = params[4];
	bool const enabled = params[7] != 0;
	std::string const audit_reason = amx_GetCppString(amx, params[10]);

	json trigger_metadata;
	json actions;
	std::vector<std::string> exempt_roles;
	std::vector<std::string> exempt_channels;
	if (!ValidateSnowflake(guild_id, "DCC_CreateAutoModRule", "guild_id")
		|| !ValidateText(name, 100, false, "DCC_CreateAutoModRule", "name")
		|| !ValidateRange(event_type, 1, 2, "DCC_CreateAutoModRule",
			"event_type")
		|| !ValidateAuditReason(audit_reason, "DCC_CreateAutoModRule")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[8]), 0, 20,
			exempt_roles, "DCC_CreateAutoModRule", "exempt_roles")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[9]), 0, 50,
			exempt_channels, "DCC_CreateAutoModRule", "exempt_channels"))
		return 0;
	if (!IsValidTriggerType(trigger_type))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateAutoModRule: trigger_type must be 1 (KEYWORD), "
			"3 (SPAM), 4 (KEYWORD_PRESET), 5 (MENTION_SPAM) or "
			"6 (MEMBER_PROFILE), got {}", trigger_type);
		return 0;
	}
	// MEMBER_PROFILE rules run on member updates; every other
	// trigger runs on message send.
	if ((trigger_type == 6) != (event_type == 2))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateAutoModRule: MEMBER_PROFILE rules need "
			"event_type 2 (MEMBER_UPDATE), all other triggers need "
			"event_type 1 (MESSAGE_SEND)");
		return 0;
	}
	if (!ParseTriggerMetadata(amx_GetCppString(amx, params[5]),
			trigger_type, trigger_metadata, "DCC_CreateAutoModRule")
		|| !ParseAutoModActions(amx_GetCppString(amx, params[6]),
			trigger_type, actions, "DCC_CreateAutoModRule"))
		return 0;

	json payload = {
		{"name", name},
		{"event_type", static_cast<int>(event_type)},
		{"trigger_type", static_cast<int>(trigger_type)},
		{"actions", actions},
		{"enabled", enabled},
	};
	if (!trigger_metadata.empty())
		payload["trigger_metadata"] = trigger_metadata;
	if (!exempt_roles.empty())
		payload["exempt_roles"] = exempt_roles;
	if (!exempt_channels.empty())
		payload["exempt_channels"] = exempt_channels;

	return QueueAmRequest(amx, params, "DCC_CreateAutoModRule", "POST",
		AutoModRulesPath(guild_id), DumpJson(payload), audit_reason,
		amx_GetCppString(amx, params[11]),
		amx_GetCppString(amx, params[12]), 13);
}

// native bool:DCC_ModifyAutoModRule(const guild_id[], const rule_id[],
//     const name[] = "", event_type = -1,
//     const trigger_metadata_json[] = "", const actions_json[] = "",
//     enabled = -1, const exempt_roles[] = "",
//     const exempt_channels[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// "" / -1 = unchanged; exempt_* "-" clears the list. The trigger
// type itself cannot be changed (delete + recreate). When
// trigger_metadata_json is given it replaces the whole metadata
// object, so send the complete object for the rule's trigger.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyAutoModRule, 12)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyAutoModRule", params,
		"sssdssdsssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const rule_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	cell const event_type = params[4];
	std::string const trigger_metadata_json =
		amx_GetCppString(amx, params[5]);
	std::string const actions_json = amx_GetCppString(amx, params[6]);
	cell const enabled = params[7];
	std::string const exempt_roles_csv = amx_GetCppString(amx, params[8]);
	std::string const exempt_channels_csv =
		amx_GetCppString(amx, params[9]);
	std::string const audit_reason = amx_GetCppString(amx, params[10]);

	if (!ValidateSnowflake(guild_id, "DCC_ModifyAutoModRule", "guild_id")
		|| !ValidateSnowflake(rule_id, "DCC_ModifyAutoModRule", "rule_id")
		|| !ValidateOptionalRange(event_type, 1, 2,
			"DCC_ModifyAutoModRule", "event_type")
		|| !ValidateOptionalRange(enabled, 0, 1,
			"DCC_ModifyAutoModRule", "enabled")
		|| !ValidateAuditReason(audit_reason, "DCC_ModifyAutoModRule"))
		return 0;
	if (!name.empty()
		&& !ValidateText(name, 100, false, "DCC_ModifyAutoModRule",
			"name"))
		return 0;

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (event_type != -1)
		payload["event_type"] = static_cast<int>(event_type);
	if (!trigger_metadata_json.empty())
	{
		json trigger_metadata;
		if (!ParseTriggerMetadata(trigger_metadata_json, -1,
				trigger_metadata, "DCC_ModifyAutoModRule"))
			return 0;
		payload["trigger_metadata"] = trigger_metadata;
	}
	if (!actions_json.empty())
	{
		json actions;
		if (!ParseAutoModActions(actions_json, -1, actions,
				"DCC_ModifyAutoModRule"))
			return 0;
		payload["actions"] = actions;
	}
	if (enabled != -1)
		payload["enabled"] = enabled != 0;

	auto apply_exempt = [&](std::string const &csv, std::size_t max_count,
		const char *field) {
		if (csv.empty())
			return true;
		if (csv == "-")
		{
			payload[field] = json::array();
			return true;
		}
		std::vector<std::string> ids;
		if (!ParseSnowflakeCsv(csv, 1, max_count, ids,
				"DCC_ModifyAutoModRule", field))
			return false;
		payload[field] = ids;
		return true;
	};
	if (!apply_exempt(exempt_roles_csv, 20, "exempt_roles")
		|| !apply_exempt(exempt_channels_csv, 50, "exempt_channels"))
		return 0;

	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyAutoModRule: nothing to modify (all fields are "
			"at their unchanged sentinel)");
		return 0;
	}

	return QueueAmRequest(amx, params, "DCC_ModifyAutoModRule", "PATCH",
		AutoModRulesPath(guild_id) + "/" + rule_id, DumpJson(payload),
		audit_reason,
		amx_GetCppString(amx, params[11]),
		amx_GetCppString(amx, params[12]), 13);
}

// native bool:DCC_DeleteAutoModRule(const guild_id[], const rule_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteAutoModRule, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteAutoModRule", params,
		"sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const rule_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(guild_id, "DCC_DeleteAutoModRule", "guild_id")
		|| !ValidateSnowflake(rule_id, "DCC_DeleteAutoModRule", "rule_id")
		|| !ValidateAuditReason(audit_reason, "DCC_DeleteAutoModRule"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_DeleteAutoModRule", "DELETE",
		AutoModRulesPath(guild_id) + "/" + rule_id, "", audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Guild scheduled events
// ---------------------------------------------------------------------------

namespace
{
	// entity_metadata: only {"location": "..."} (1-100 chars),
	// required for EXTERNAL events.
	bool ParseEntityMetadata(std::string const &text, json &out,
		const char *native_name)
	{
		json parsed;
		if (!ParseJsonArg(text, kMaxSmallJson, parsed, native_name,
				"entity_metadata_json"))
			return false;
		if (!parsed.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: entity_metadata_json must be a JSON object like "
				"{{\"location\":\"...\"}}", native_name);
			return false;
		}
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			if (it.key() != "location")
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown entity_metadata key '{}'",
					native_name, it.key());
				return false;
			}
		}
		if (!HasKey(parsed, "location")
			|| !parsed["location"].is_string()
			|| !ValidateText(parsed["location"].get<std::string>(), 100,
				false, native_name, "entity_metadata.location"))
			return false;
		out = parsed;
		return true;
	}

	// recurrence_rule object. Shape-checked loosely (known keys,
	// integer ranges); Discord judges the combination.
	bool ParseRecurrenceRule(std::string const &text, json &out,
		const char *native_name)
	{
		json parsed;
		if (!ParseJsonArg(text, kMaxSmallJson, parsed, native_name,
				"recurrence_rule_json"))
			return false;
		if (!parsed.is_object() || parsed.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: recurrence_rule_json must be a non-empty JSON "
				"object", native_name);
			return false;
		}
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			std::string const key = it.key();
			json const &value = it.value();
			if (key == "start" || key == "end")
			{
				if (!value.is_null()
					&& (!value.is_string()
						|| !ValidateIso8601(value.get<std::string>(),
							native_name, "recurrence_rule start/end")))
					return false;
			}
			else if (key == "frequency")
			{
				if (!value.is_number_integer()
					|| value.get<std::int64_t>() < 0
					|| value.get<std::int64_t>() > 3)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: recurrence_rule.frequency must be 0 "
						"(YEARLY), 1 (MONTHLY), 2 (WEEKLY) or 3 (DAILY)",
						native_name);
					return false;
				}
			}
			else if (key == "interval" || key == "count")
			{
				if (!value.is_null()
					&& (!value.is_number_integer()
						|| value.get<std::int64_t>() < 1
						|| value.get<std::int64_t>() > 100000))
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: recurrence_rule.{} must be a positive "
						"integer or null", native_name, key);
					return false;
				}
			}
			else if (key == "by_weekday" || key == "by_month"
				|| key == "by_month_day" || key == "by_year_day")
			{
				if (!value.is_null())
				{
					if (!value.is_array() || value.size() > 366)
						return false;
					for (auto const &entry : value)
					{
						if (!entry.is_number_integer()
							|| entry.get<std::int64_t>() < -366
							|| entry.get<std::int64_t>() > 366)
						{
							Logger::Get()->LogNative(
								samplog_LogLevel::ERROR,
								"{}: recurrence_rule.{} must be an "
								"array of integers or null",
								native_name, key);
							return false;
						}
					}
				}
			}
			else if (key == "by_nweekday")
			{
				if (!value.is_null()
					&& (!value.is_array() || value.size() > 64))
					return false;
			}
			else
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown recurrence_rule key '{}'",
					native_name, key);
				return false;
			}
		}
		out = parsed;
		return true;
	}

	std::string ScheduledEventsPath(std::string const &guild_id)
	{
		return "/guilds/" + guild_id + "/scheduled-events";
	}
} // namespace

// native bool:DCC_FetchGuildScheduledEvents(const guild_id[],
//     bool:with_user_count = false, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Body is a JSON array of scheduled event objects.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildScheduledEvents, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildScheduledEvents",
		params, "sdss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildScheduledEvents",
			"guild_id"))
		return 0;

	std::string path = ScheduledEventsPath(guild_id);
	if (params[2] != 0)
		path += "?with_user_count=true";
	return QueueAmRequest(amx, params, "DCC_FetchGuildScheduledEvents",
		"GET", path, "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_CreateGuildScheduledEvent(const guild_id[],
//     const channel_id[], const name[], const description[],
//     const scheduled_start_time[], const scheduled_end_time[],
//     privacy_level, entity_type,
//     const entity_metadata_json[] = "", const image[] = "",
//     const recurrence_rule_json[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// entity_type 1 STAGE_INSTANCE / 2 VOICE need channel_id and no
// entity_metadata; 3 EXTERNAL needs channel_id="", an end time and
// entity_metadata {"location":...}. privacy_level must be 2
// (GUILD_ONLY, the only value Discord defines). Times are ISO8601.
// image is a data URI ("" for none). Needs CREATE_EVENTS.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildScheduledEvent, 14)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildScheduledEvent",
		params, "ssssssddssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const channel_id = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	std::string const description = amx_GetCppString(amx, params[4]);
	std::string const start_time = amx_GetCppString(amx, params[5]);
	std::string const end_time = amx_GetCppString(amx, params[6]);
	cell const privacy_level = params[7];
	cell const entity_type = params[8];
	std::string const entity_metadata_json =
		amx_GetCppString(amx, params[9]);
	std::string const image = amx_GetCppString(amx, params[10]);
	std::string const recurrence_json = amx_GetCppString(amx, params[11]);
	std::string const audit_reason = amx_GetCppString(amx, params[12]);

	if (!ValidateSnowflake(guild_id, "DCC_CreateGuildScheduledEvent",
			"guild_id")
		|| !ValidateText(name, 100, false,
			"DCC_CreateGuildScheduledEvent", "name")
		|| !ValidateText(description, 1000, true,
			"DCC_CreateGuildScheduledEvent", "description")
		|| !ValidateIso8601(start_time, "DCC_CreateGuildScheduledEvent",
			"scheduled_start_time")
		|| !ValidateRange(privacy_level, 2, 2,
			"DCC_CreateGuildScheduledEvent", "privacy_level")
		|| !ValidateRange(entity_type, 1, 3,
			"DCC_CreateGuildScheduledEvent", "entity_type")
		|| !ValidateAuditReason(audit_reason,
			"DCC_CreateGuildScheduledEvent"))
		return 0;
	if (!end_time.empty()
		&& !ValidateIso8601(end_time, "DCC_CreateGuildScheduledEvent",
			"scheduled_end_time"))
		return 0;
	if (!image.empty()
		&& !ValidateImageDataUri(image, "DCC_CreateGuildScheduledEvent",
			"image"))
		return 0;

	json payload = {
		{"name", name},
		{"scheduled_start_time", start_time},
		{"privacy_level", static_cast<int>(privacy_level)},
		{"entity_type", static_cast<int>(entity_type)},
	};
	if (!description.empty())
		payload["description"] = description;
	if (!end_time.empty())
		payload["scheduled_end_time"] = end_time;
	if (!image.empty())
		payload["image"] = image;

	if (entity_type == 3)
	{
		if (!channel_id.empty() || end_time.empty()
			|| entity_metadata_json.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_CreateGuildScheduledEvent: EXTERNAL events need "
				"channel_id=\"\", a scheduled_end_time and "
				"entity_metadata_json {{\"location\":\"...\"}}");
			return 0;
		}
		json entity_metadata;
		if (!ParseEntityMetadata(entity_metadata_json, entity_metadata,
				"DCC_CreateGuildScheduledEvent"))
			return 0;
		payload["channel_id"] = nullptr;
		payload["entity_metadata"] = entity_metadata;
	}
	else
	{
		if (!ValidateSnowflake(channel_id,
				"DCC_CreateGuildScheduledEvent", "channel_id"))
			return 0;
		if (!entity_metadata_json.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_CreateGuildScheduledEvent: entity_metadata_json "
				"is only valid for EXTERNAL events");
			return 0;
		}
		payload["channel_id"] = channel_id;
		payload["entity_metadata"] = nullptr;
	}

	if (!recurrence_json.empty())
	{
		json recurrence;
		if (!ParseRecurrenceRule(recurrence_json, recurrence,
				"DCC_CreateGuildScheduledEvent"))
			return 0;
		payload["recurrence_rule"] = recurrence;
	}

	return QueueAmRequest(amx, params, "DCC_CreateGuildScheduledEvent",
		"POST", ScheduledEventsPath(guild_id), DumpJson(payload),
		audit_reason,
		amx_GetCppString(amx, params[13]),
		amx_GetCppString(amx, params[14]), 15);
}

// native bool:DCC_FetchGuildScheduledEvent(const guild_id[],
//     const event_id[], bool:with_user_count = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildScheduledEvent, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildScheduledEvent",
		params, "ssdss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const event_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildScheduledEvent",
			"guild_id")
		|| !ValidateSnowflake(event_id, "DCC_FetchGuildScheduledEvent",
			"event_id"))
		return 0;

	std::string path = ScheduledEventsPath(guild_id) + "/" + event_id;
	if (params[3] != 0)
		path += "?with_user_count=true";
	return QueueAmRequest(amx, params, "DCC_FetchGuildScheduledEvent",
		"GET", path, "", "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_ModifyGuildScheduledEvent(const guild_id[],
//     const event_id[], const channel_id[] = "", const name[] = "",
//     const description[] = "", const scheduled_start_time[] = "",
//     const scheduled_end_time[] = "", privacy_level = -1,
//     entity_type = -1, const entity_metadata_json[] = "",
//     status = -1, const image[] = "",
//     const recurrence_rule_json[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// "" / -1 = unchanged. "-" clears channel_id (to null),
// description, scheduled_end_time and image;
// entity_metadata_json / recurrence_rule_json "null" clears them.
// status: 1 SCHEDULED, 2 ACTIVE, 3 COMPLETED, 4 CANCELED (valid
// transitions SCHEDULED->ACTIVE->COMPLETED, SCHEDULED->CANCELED;
// Discord enforces them). Switching to entity_type EXTERNAL in
// this call requires channel_id="-", an end time and a location
// in the same call, because the current values are not known
// locally. Needs MANAGE_EVENTS.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildScheduledEvent, 16)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildScheduledEvent",
		params, "sssssssddsdsssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const event_id = amx_GetCppString(amx, params[2]);
	std::string const channel_id = amx_GetCppString(amx, params[3]);
	std::string const name = amx_GetCppString(amx, params[4]);
	std::string const description = amx_GetCppString(amx, params[5]);
	std::string const start_time = amx_GetCppString(amx, params[6]);
	std::string const end_time = amx_GetCppString(amx, params[7]);
	cell const privacy_level = params[8];
	cell const entity_type = params[9];
	std::string const entity_metadata_json =
		amx_GetCppString(amx, params[10]);
	cell const status = params[11];
	std::string const image = amx_GetCppString(amx, params[12]);
	std::string const recurrence_json = amx_GetCppString(amx, params[13]);
	std::string const audit_reason = amx_GetCppString(amx, params[14]);

	if (!ValidateSnowflake(guild_id, "DCC_ModifyGuildScheduledEvent",
			"guild_id")
		|| !ValidateSnowflake(event_id, "DCC_ModifyGuildScheduledEvent",
			"event_id")
		|| !ValidateOptionalRange(privacy_level, 2, 2,
			"DCC_ModifyGuildScheduledEvent", "privacy_level")
		|| !ValidateOptionalRange(entity_type, 1, 3,
			"DCC_ModifyGuildScheduledEvent", "entity_type")
		|| !ValidateOptionalRange(status, 1, 4,
			"DCC_ModifyGuildScheduledEvent", "status")
		|| !ValidateAuditReason(audit_reason,
			"DCC_ModifyGuildScheduledEvent"))
		return 0;
	if (!name.empty()
		&& !ValidateText(name, 100, false,
			"DCC_ModifyGuildScheduledEvent", "name"))
		return 0;
	if (!description.empty() && description != "-"
		&& !ValidateText(description, 1000, false,
			"DCC_ModifyGuildScheduledEvent", "description"))
		return 0;
	if (!start_time.empty()
		&& !ValidateIso8601(start_time, "DCC_ModifyGuildScheduledEvent",
			"scheduled_start_time"))
		return 0;
	if (!end_time.empty() && end_time != "-"
		&& !ValidateIso8601(end_time, "DCC_ModifyGuildScheduledEvent",
			"scheduled_end_time"))
		return 0;
	if (!image.empty() && image != "-"
		&& !ValidateImageDataUri(image, "DCC_ModifyGuildScheduledEvent",
			"image"))
		return 0;
	if (!channel_id.empty() && channel_id != "-"
		&& !ValidateSnowflake(channel_id,
			"DCC_ModifyGuildScheduledEvent", "channel_id"))
		return 0;

	// Cross-field rules that can be decided locally.
	if (entity_type == 3
		&& (channel_id != "-" || end_time.empty() || end_time == "-"
			|| entity_metadata_json.empty()
			|| entity_metadata_json == "null"))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildScheduledEvent: switching to EXTERNAL "
			"needs channel_id=\"-\", a scheduled_end_time and "
			"entity_metadata_json {{\"location\":\"...\"}} in the "
			"same call");
		return 0;
	}
	if ((entity_type == 1 || entity_type == 2)
		&& !entity_metadata_json.empty()
		&& entity_metadata_json != "null")
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildScheduledEvent: entity_metadata_json is "
			"only valid for EXTERNAL events");
		return 0;
	}

	json payload = json::object();
	if (channel_id == "-")
		payload["channel_id"] = nullptr;
	else if (!channel_id.empty())
		payload["channel_id"] = channel_id;
	if (!name.empty())
		payload["name"] = name;
	if (description == "-")
		payload["description"] = nullptr;
	else if (!description.empty())
		payload["description"] = description;
	if (!start_time.empty())
		payload["scheduled_start_time"] = start_time;
	if (end_time == "-")
		payload["scheduled_end_time"] = nullptr;
	else if (!end_time.empty())
		payload["scheduled_end_time"] = end_time;
	if (privacy_level != -1)
		payload["privacy_level"] = static_cast<int>(privacy_level);
	if (entity_type != -1)
		payload["entity_type"] = static_cast<int>(entity_type);
	if (entity_metadata_json == "null")
		payload["entity_metadata"] = nullptr;
	else if (!entity_metadata_json.empty())
	{
		json entity_metadata;
		if (!ParseEntityMetadata(entity_metadata_json, entity_metadata,
				"DCC_ModifyGuildScheduledEvent"))
			return 0;
		payload["entity_metadata"] = entity_metadata;
	}
	if (status != -1)
		payload["status"] = static_cast<int>(status);
	if (image == "-")
		payload["image"] = nullptr;
	else if (!image.empty())
		payload["image"] = image;
	if (recurrence_json == "null")
		payload["recurrence_rule"] = nullptr;
	else if (!recurrence_json.empty())
	{
		json recurrence;
		if (!ParseRecurrenceRule(recurrence_json, recurrence,
				"DCC_ModifyGuildScheduledEvent"))
			return 0;
		payload["recurrence_rule"] = recurrence;
	}

	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyGuildScheduledEvent: nothing to modify (all "
			"fields are at their unchanged sentinel)");
		return 0;
	}

	return QueueAmRequest(amx, params, "DCC_ModifyGuildScheduledEvent",
		"PATCH", ScheduledEventsPath(guild_id) + "/" + event_id,
		DumpJson(payload), audit_reason,
		amx_GetCppString(amx, params[15]),
		amx_GetCppString(amx, params[16]), 17);
}

// native bool:DCC_DeleteGuildScheduledEvent(const guild_id[],
//     const event_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildScheduledEvent, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildScheduledEvent",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const event_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[3]);
	if (!ValidateSnowflake(guild_id, "DCC_DeleteGuildScheduledEvent",
			"guild_id")
		|| !ValidateSnowflake(event_id, "DCC_DeleteGuildScheduledEvent",
			"event_id")
		|| !ValidateAuditReason(audit_reason,
			"DCC_DeleteGuildScheduledEvent"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_DeleteGuildScheduledEvent",
		"DELETE", ScheduledEventsPath(guild_id) + "/" + event_id, "",
		audit_reason,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_FetchGuildScheduledEventUsers(const guild_id[],
//     const event_id[], limit = 100, bool:with_member = false,
//     const before_user_id[] = "", const after_user_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of {guild_scheduled_event_id, user,
// member?} objects. limit 1-100.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildScheduledEventUsers, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildScheduledEventUsers",
		params, "ssddssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const event_id = amx_GetCppString(amx, params[2]);
	cell const limit = params[3];
	bool const with_member = params[4] != 0;
	std::string const before_user_id = amx_GetCppString(amx, params[5]);
	std::string const after_user_id = amx_GetCppString(amx, params[6]);
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildScheduledEventUsers",
			"guild_id")
		|| !ValidateSnowflake(event_id,
			"DCC_FetchGuildScheduledEventUsers", "event_id")
		|| !ValidateRange(limit, 1, 100,
			"DCC_FetchGuildScheduledEventUsers", "limit")
		|| !ValidateOptionalSnowflake(before_user_id,
			"DCC_FetchGuildScheduledEventUsers", "before_user_id")
		|| !ValidateOptionalSnowflake(after_user_id,
			"DCC_FetchGuildScheduledEventUsers", "after_user_id"))
		return 0;

	std::string path = ScheduledEventsPath(guild_id) + "/" + event_id
		+ "/users?limit=" + std::to_string(limit);
	if (with_member)
		path += "&with_member=true";
	if (!before_user_id.empty())
		path += "&before=" + before_user_id;
	if (!after_user_id.empty())
		path += "&after=" + after_user_id;

	return QueueAmRequest(amx, params,
		"DCC_FetchGuildScheduledEventUsers", "GET", path, "", "",
		amx_GetCppString(amx, params[7]),
		amx_GetCppString(amx, params[8]), 9);
}

// ---------------------------------------------------------------------------
// Application
// ---------------------------------------------------------------------------

namespace
{
	// install_params object: {"scopes":[...], "permissions":"123"}.
	// Also used nested inside integration_types_config.
	bool ValidateInstallParams(json const &value, const char *native_name,
		const char *what)
	{
		if (!value.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be a JSON object like "
				"{{\"scopes\":[\"bot\"],\"permissions\":\"0\"}}",
				native_name, what);
			return false;
		}
		for (auto it = value.begin(); it != value.end(); ++it)
		{
			if (it.key() != "scopes" && it.key() != "permissions")
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown {} key '{}'",
					native_name, what, it.key());
				return false;
			}
		}
		if (HasKey(value, "scopes"))
		{
			json const &scopes = value["scopes"];
			if (!scopes.is_array() || scopes.size() > 32)
				return false;
			for (auto const &scope : scopes)
			{
				if (!scope.is_string()
					|| !ValidateText(scope.get<std::string>(), 64, false,
						native_name, "install scope")
					|| HasControlChars(scope.get<std::string>())
					|| scope.get<std::string>().find(' ')
						!= std::string::npos)
					return false;
			}
		}
		if (HasKey(value, "permissions"))
		{
			json const &permissions = value["permissions"];
			if (!permissions.is_string())
				return false;
			std::string const text = permissions.get<std::string>();
			if (text.empty() || text.size() > 32)
				return false;
			for (char const c : text)
			{
				if (!std::isdigit(static_cast<unsigned char>(c)))
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: {}.permissions must be a decimal string",
						native_name, what);
					return false;
				}
			}
		}
		return true;
	}
} // namespace

// native bool:DCC_FetchCurrentApplication(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /applications/@me; body is the application object.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchCurrentApplication, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchCurrentApplication",
		params, "ss");
	return QueueAmRequest(amx, params, "DCC_FetchCurrentApplication",
		"GET", "/applications/@me", "", "",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3);
}

// native bool:DCC_ModifyCurrentApplication(const description[] = "",
//     const icon[] = "", const cover_image[] = "",
//     const interactions_endpoint_url[] = "",
//     const role_connections_verification_url[] = "",
//     const custom_install_url[] = "", const tags[] = "",
//     const install_params_json[] = "",
//     const integration_types_config_json[] = "", flags = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /applications/@me. "" / -1 = unchanged; "-" clears
// description (to ""), icon/cover_image/URLs (to null) and tags
// (to []); install_params_json "null" clears install params.
// icon/cover_image are data URIs. tags is '|' separated, max 5
// tags of max 20 characters. flags is the raw application flags
// bitfield; Discord only accepts the editable subset and rejects
// the rest with 400. At least one field must be given.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyCurrentApplication, 12)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyCurrentApplication",
		params, "sssssssssdss");
	std::string const description = amx_GetCppString(amx, params[1]);
	std::string const icon = amx_GetCppString(amx, params[2]);
	std::string const cover_image = amx_GetCppString(amx, params[3]);
	std::string const interactions_url = amx_GetCppString(amx, params[4]);
	std::string const role_connections_url =
		amx_GetCppString(amx, params[5]);
	std::string const custom_install_url =
		amx_GetCppString(amx, params[6]);
	std::string const tags_text = amx_GetCppString(amx, params[7]);
	std::string const install_params_json =
		amx_GetCppString(amx, params[8]);
	std::string const integration_config_json =
		amx_GetCppString(amx, params[9]);
	cell const flags = params[10];

	if (flags < -1)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyCurrentApplication: flags must be -1 "
			"(unchanged) or a non-negative bitfield, got {}", flags);
		return 0;
	}
	if (!description.empty() && description != "-"
		&& !ValidateText(description, 400, false,
			"DCC_ModifyCurrentApplication", "description"))
		return 0;
	if (!icon.empty() && icon != "-"
		&& !ValidateImageDataUri(icon, "DCC_ModifyCurrentApplication",
			"icon"))
		return 0;
	if (!cover_image.empty() && cover_image != "-"
		&& !ValidateImageDataUri(cover_image,
			"DCC_ModifyCurrentApplication", "cover_image"))
		return 0;
	auto validate_url = [&](std::string const &url, const char *what) {
		return url.empty() || url == "-"
			|| ValidateHttpsUrl(url, "DCC_ModifyCurrentApplication", what);
	};
	if (!validate_url(interactions_url, "interactions_endpoint_url")
		|| !validate_url(role_connections_url,
			"role_connections_verification_url")
		|| !validate_url(custom_install_url, "custom_install_url"))
		return 0;

	json payload = json::object();
	if (description == "-")
		payload["description"] = "";
	else if (!description.empty())
		payload["description"] = description;
	if (icon == "-")
		payload["icon"] = nullptr;
	else if (!icon.empty())
		payload["icon"] = icon;
	if (cover_image == "-")
		payload["cover_image"] = nullptr;
	else if (!cover_image.empty())
		payload["cover_image"] = cover_image;
	auto apply_url = [&](std::string const &url, const char *field) {
		if (url == "-")
			payload[field] = nullptr;
		else if (!url.empty())
			payload[field] = url;
	};
	apply_url(interactions_url, "interactions_endpoint_url");
	apply_url(role_connections_url, "role_connections_verification_url");
	apply_url(custom_install_url, "custom_install_url");

	if (tags_text == "-")
	{
		payload["tags"] = json::array();
	}
	else if (!tags_text.empty())
	{
		json tags = json::array();
		std::size_t start = 0;
		while (start <= tags_text.size())
		{
			std::size_t const bar = tags_text.find('|', start);
			std::string const tag = tags_text.substr(start,
				bar == std::string::npos ? std::string::npos
					: bar - start);
			if (!ValidateText(tag, 20, false,
					"DCC_ModifyCurrentApplication", "tag"))
				return 0;
			tags.push_back(tag);
			if (bar == std::string::npos)
				break;
			start = bar + 1;
		}
		if (tags.empty() || tags.size() > 5)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_ModifyCurrentApplication: tags must contain "
				"1-5 '|'-separated tags, got {}", tags.size());
			return 0;
		}
		payload["tags"] = tags;
	}

	if (install_params_json == "null")
	{
		payload["install_params"] = nullptr;
	}
	else if (!install_params_json.empty())
	{
		json install_params;
		if (!ParseJsonArg(install_params_json, kMaxSmallJson,
				install_params, "DCC_ModifyCurrentApplication",
				"install_params_json")
			|| !ValidateInstallParams(install_params,
				"DCC_ModifyCurrentApplication", "install_params"))
			return 0;
		payload["install_params"] = install_params;
	}

	if (!integration_config_json.empty())
	{
		json config;
		if (!ParseJsonArg(integration_config_json, kMaxSmallJson, config,
				"DCC_ModifyCurrentApplication",
				"integration_types_config_json")
			|| !config.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_ModifyCurrentApplication: "
				"integration_types_config_json must be a JSON object "
				"keyed by \"0\" (GUILD_INSTALL) and/or \"1\" "
				"(USER_INSTALL)");
			return 0;
		}
		for (auto it = config.begin(); it != config.end(); ++it)
		{
			if (it.key() != "0" && it.key() != "1")
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_ModifyCurrentApplication: unknown "
					"integration_types_config key '{}' (expected "
					"\"0\" or \"1\")", it.key());
				return 0;
			}
			if (!it.value().is_object())
				return 0;
			for (auto inner = it.value().begin();
				inner != it.value().end(); ++inner)
			{
				if (inner.key() != "oauth2_install_params")
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"DCC_ModifyCurrentApplication: unknown "
						"integration_types_config entry key '{}'",
						inner.key());
					return 0;
				}
				if (!ValidateInstallParams(inner.value(),
						"DCC_ModifyCurrentApplication",
						"oauth2_install_params"))
					return 0;
			}
		}
		payload["integration_types_config"] = config;
	}

	if (flags != -1)
		payload["flags"] = static_cast<int>(flags);

	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyCurrentApplication: nothing to modify (all "
			"fields are at their unchanged sentinel)");
		return 0;
	}

	return QueueAmRequest(amx, params, "DCC_ModifyCurrentApplication",
		"PATCH", "/applications/@me", DumpJson(payload), "",
		amx_GetCppString(amx, params[11]),
		amx_GetCppString(amx, params[12]), 13);
}

// native bool:DCC_FetchApplicationActivityInstance(
//     const instance_id[], const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /applications/{id}/activity-instances/{instance_id}; body
// is the activity instance object (participants, location, ...).
// application_id "" = this bot's application.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationActivityInstance, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationActivityInstance",
		params, "ssss");
	std::string const instance_id = amx_GetCppString(amx, params[1]);
	std::string const cb_name = amx_GetCppString(amx, params[3]);
	std::string const cb_format = amx_GetCppString(amx, params[4]);

	bool instance_ok = !instance_id.empty() && instance_id.size() <= 128;
	for (char const c : instance_id)
	{
		instance_ok = instance_ok
			&& (std::isalnum(static_cast<unsigned char>(c))
				|| c == '-' || c == '_');
	}
	if (!instance_ok)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_FetchApplicationActivityInstance: invalid "
			"instance_id '{}'",
			utils::TruncateForLog(instance_id, 64));
		return 0;
	}

	std::string application_id;
	bool invalid = false;
	if (!ResolveApplicationId(amx_GetCppString(amx, params[2]),
			application_id, invalid,
			"DCC_FetchApplicationActivityInstance"))
	{
		if (invalid)
			return 0;
		return DeliverLocalFailure(amx, params,
			"DCC_FetchApplicationActivityInstance", cb_name, cb_format, 5);
	}

	return QueueAmRequest(amx, params,
		"DCC_FetchApplicationActivityInstance", "GET",
		"/applications/" + application_id + "/activity-instances/"
			+ utils::UrlEncodePathSegment(instance_id),
		"", "", cb_name, cb_format, 5);
}

// ---------------------------------------------------------------------------
// SKU / entitlement / subscription
// ---------------------------------------------------------------------------

namespace
{
	// Shared tail for natives addressed as
	// /applications/{application_id}/... with application_id=""
	// meaning this bot's application.
	cell QueueApplicationRequest(AMX *amx, cell *params,
		const char *native_name, std::string const &given_app_id,
		std::string const &method, std::string const &suffix,
		std::string const &body, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		std::string application_id;
		bool invalid = false;
		if (!ResolveApplicationId(given_app_id, application_id, invalid,
				native_name))
		{
			if (invalid)
				return 0;
			return DeliverLocalFailure(amx, params, native_name,
				cb_name, cb_format, param_offset);
		}
		return QueueAmRequest(amx, params, native_name, method,
			"/applications/" + application_id + suffix, body, "",
			cb_name, cb_format, param_offset);
	}
} // namespace

// native bool:DCC_FetchApplicationSkus(const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Body is a JSON array of SKU objects.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationSkus, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationSkus", params,
		"sss");
	return QueueApplicationRequest(amx, params,
		"DCC_FetchApplicationSkus", amx_GetCppString(amx, params[1]),
		"GET", "/skus", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_FetchApplicationEntitlements(
//     const application_id[] = "", const user_id[] = "",
//     const sku_ids[] = "", const before_id[] = "",
//     const after_id[] = "", limit = 100, const guild_id[] = "",
//     exclude_ended = -1, exclude_deleted = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// sku_ids is comma-separated. exclude_* -1 = Discord default
// (ended included, deleted excluded), 0/1 = explicit.
// Body is a JSON array of entitlement objects. limit 1-100.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationEntitlements, 11)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationEntitlements",
		params, "sssssdsddss");
	std::string const user_id = amx_GetCppString(amx, params[2]);
	std::string const before_id = amx_GetCppString(amx, params[4]);
	std::string const after_id = amx_GetCppString(amx, params[5]);
	cell const limit = params[6];
	std::string const guild_id = amx_GetCppString(amx, params[7]);
	cell const exclude_ended = params[8];
	cell const exclude_deleted = params[9];

	std::vector<std::string> sku_ids;
	if (!ValidateOptionalSnowflake(user_id,
			"DCC_FetchApplicationEntitlements", "user_id")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[3]), 0, 100,
			sku_ids, "DCC_FetchApplicationEntitlements", "sku_ids")
		|| !ValidateOptionalSnowflake(before_id,
			"DCC_FetchApplicationEntitlements", "before_id")
		|| !ValidateOptionalSnowflake(after_id,
			"DCC_FetchApplicationEntitlements", "after_id")
		|| !ValidateRange(limit, 1, 100,
			"DCC_FetchApplicationEntitlements", "limit")
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_FetchApplicationEntitlements", "guild_id")
		|| !ValidateOptionalRange(exclude_ended, 0, 1,
			"DCC_FetchApplicationEntitlements", "exclude_ended")
		|| !ValidateOptionalRange(exclude_deleted, 0, 1,
			"DCC_FetchApplicationEntitlements", "exclude_deleted"))
		return 0;

	std::string suffix = "/entitlements?limit=" + std::to_string(limit);
	if (!user_id.empty())
		suffix += "&user_id=" + user_id;
	if (!sku_ids.empty())
	{
		suffix += "&sku_ids=";
		for (std::size_t i = 0; i < sku_ids.size(); ++i)
		{
			if (i > 0)
				suffix += ",";
			suffix += sku_ids[i];
		}
	}
	if (!before_id.empty())
		suffix += "&before=" + before_id;
	if (!after_id.empty())
		suffix += "&after=" + after_id;
	if (!guild_id.empty())
		suffix += "&guild_id=" + guild_id;
	if (exclude_ended != -1)
		suffix += exclude_ended ? "&exclude_ended=true"
			: "&exclude_ended=false";
	if (exclude_deleted != -1)
		suffix += exclude_deleted ? "&exclude_deleted=true"
			: "&exclude_deleted=false";

	return QueueApplicationRequest(amx, params,
		"DCC_FetchApplicationEntitlements",
		amx_GetCppString(amx, params[1]), "GET", suffix, "",
		amx_GetCppString(amx, params[10]),
		amx_GetCppString(amx, params[11]), 12);
}

// native bool:DCC_FetchApplicationEntitlement(
//     const entitlement_id[], const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationEntitlement, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationEntitlement",
		params, "ssss");
	std::string const entitlement_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(entitlement_id,
			"DCC_FetchApplicationEntitlement", "entitlement_id"))
		return 0;

	return QueueApplicationRequest(amx, params,
		"DCC_FetchApplicationEntitlement",
		amx_GetCppString(amx, params[2]), "GET",
		"/entitlements/" + entitlement_id, "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_CreateTestEntitlement(const sku_id[],
//     const owner_id[], owner_type, const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// owner_type 1 = guild, 2 = user. Body is a partial entitlement
// object (no starts_at/ends_at; test entitlements do not expire).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateTestEntitlement, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateTestEntitlement", params,
		"ssdsss");
	std::string const sku_id = amx_GetCppString(amx, params[1]);
	std::string const owner_id = amx_GetCppString(amx, params[2]);
	cell const owner_type = params[3];
	if (!ValidateSnowflake(sku_id, "DCC_CreateTestEntitlement", "sku_id")
		|| !ValidateSnowflake(owner_id, "DCC_CreateTestEntitlement",
			"owner_id")
		|| !ValidateRange(owner_type, 1, 2, "DCC_CreateTestEntitlement",
			"owner_type"))
		return 0;

	json const payload = {
		{"sku_id", sku_id},
		{"owner_id", owner_id},
		{"owner_type", static_cast<int>(owner_type)},
	};
	return QueueApplicationRequest(amx, params,
		"DCC_CreateTestEntitlement", amx_GetCppString(amx, params[4]),
		"POST", "/entitlements", DumpJson(payload),
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_DeleteTestEntitlement(const entitlement_id[],
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Only test entitlements can be deleted this way (204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteTestEntitlement, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteTestEntitlement", params,
		"ssss");
	std::string const entitlement_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(entitlement_id, "DCC_DeleteTestEntitlement",
			"entitlement_id"))
		return 0;

	return QueueApplicationRequest(amx, params,
		"DCC_DeleteTestEntitlement", amx_GetCppString(amx, params[2]),
		"DELETE", "/entitlements/" + entitlement_id, "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_ConsumeEntitlement(const entitlement_id[],
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Marks a consumable SKU entitlement as consumed (204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_ConsumeEntitlement, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ConsumeEntitlement", params,
		"ssss");
	std::string const entitlement_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(entitlement_id, "DCC_ConsumeEntitlement",
			"entitlement_id"))
		return 0;

	return QueueApplicationRequest(amx, params, "DCC_ConsumeEntitlement",
		amx_GetCppString(amx, params[2]), "POST",
		"/entitlements/" + entitlement_id + "/consume", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_FetchSkuSubscriptions(const sku_id[],
//     const before_id[] = "", const after_id[] = "", limit = 100,
//     const user_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Body is a JSON array of subscription objects. limit 1-100.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchSkuSubscriptions, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchSkuSubscriptions", params,
		"sssdsss");
	std::string const sku_id = amx_GetCppString(amx, params[1]);
	std::string const before_id = amx_GetCppString(amx, params[2]);
	std::string const after_id = amx_GetCppString(amx, params[3]);
	cell const limit = params[4];
	std::string const user_id = amx_GetCppString(amx, params[5]);
	if (!ValidateSnowflake(sku_id, "DCC_FetchSkuSubscriptions", "sku_id")
		|| !ValidateOptionalSnowflake(before_id,
			"DCC_FetchSkuSubscriptions", "before_id")
		|| !ValidateOptionalSnowflake(after_id,
			"DCC_FetchSkuSubscriptions", "after_id")
		|| !ValidateRange(limit, 1, 100, "DCC_FetchSkuSubscriptions",
			"limit")
		|| !ValidateOptionalSnowflake(user_id,
			"DCC_FetchSkuSubscriptions", "user_id"))
		return 0;

	std::string path = "/skus/" + sku_id
		+ "/subscriptions?limit=" + std::to_string(limit);
	if (!before_id.empty())
		path += "&before=" + before_id;
	if (!after_id.empty())
		path += "&after=" + after_id;
	if (!user_id.empty())
		path += "&user_id=" + user_id;

	return QueueAmRequest(amx, params, "DCC_FetchSkuSubscriptions",
		"GET", path, "", "",
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_FetchSkuSubscription(const sku_id[],
//     const subscription_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchSkuSubscription, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchSkuSubscription", params,
		"ssss");
	std::string const sku_id = amx_GetCppString(amx, params[1]);
	std::string const subscription_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(sku_id, "DCC_FetchSkuSubscription", "sku_id")
		|| !ValidateSnowflake(subscription_id,
			"DCC_FetchSkuSubscription", "subscription_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_FetchSkuSubscription",
		"GET", "/skus/" + sku_id + "/subscriptions/" + subscription_id,
		"", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Lobby (Activities / social layer)
//
// Server-side Bot-token endpoints: create/get/modify/delete lobby,
// add/remove/bulk-update members, invite for a user, moderation
// metadata. Bearer (user OAuth2, sdk.social_layer) endpoints --
// expected to answer 401 with this plugin's bot token, implemented
// typed so the failure is visible: create-or-join, leave, channel
// linking, lobby messages (get/send), invite for self.
// ---------------------------------------------------------------------------

namespace
{
	// Lobby metadata dict: string->string, max total length 1000
	// (keys + values). Empty input = not given (out stays null);
	// "null" = explicit clear (out is JSON null, `given` true).
	bool ParseLobbyMetadata(std::string const &text, json &out,
		bool &given, const char *native_name, const char *what)
	{
		given = false;
		out = nullptr;
		if (text.empty())
			return true;
		given = true;
		if (text == "null")
			return true;
		json parsed;
		if (!ParseJsonArg(text, kMaxMetadataJson, parsed, native_name,
				what))
			return false;
		if (!parsed.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be a JSON object of string key/value "
				"pairs (or \"null\" to clear)", native_name, what);
			return false;
		}
		std::size_t total = 0;
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			if (!it.value().is_string())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: {} values must be strings (key '{}')",
					native_name, what, it.key());
				return false;
			}
			total += it.key().size()
				+ it.value().get<std::string>().size();
		}
		if (total > 1000)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} total key+value length is {}, maximum is 1000",
				native_name, what, total);
			return false;
		}
		out = parsed;
		return true;
	}

	// One lobby member object inside members_json. allow_remove
	// adds the bulk-only remove_member field.
	bool ValidateLobbyMember(json const &member, bool allow_remove,
		const char *native_name)
	{
		if (!member.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: members_json entries must be objects", native_name);
			return false;
		}
		for (auto it = member.begin(); it != member.end(); ++it)
		{
			std::string const key = it.key();
			if (key == "id")
			{
				if (!it.value().is_string()
					|| !ValidateSnowflake(it.value().get<std::string>(),
						native_name, "member id"))
					return false;
			}
			else if (key == "metadata")
			{
				if (!it.value().is_null())
				{
					json metadata;
					bool given = false;
					if (!ParseLobbyMetadata(DumpJson(it.value()), metadata,
							given, native_name, "member metadata"))
						return false;
				}
			}
			else if (key == "flags")
			{
				if (!it.value().is_number_integer()
					|| it.value().get<std::int64_t>() < 0
					|| (it.value().get<std::int64_t>() & ~1) != 0)
				{
					Logger::Get()->LogNative(samplog_LogLevel::ERROR,
						"{}: member flags may only contain "
						"DCC_LOBBY_MEMBER_FLAG_CAN_LINK_LOBBY",
						native_name);
					return false;
				}
			}
			else if (key == "additional_name")
			{
				if (!it.value().is_null()
					&& (!it.value().is_string()
						|| !ValidateText(
							it.value().get<std::string>(), 80, false,
							native_name, "additional_name")))
					return false;
			}
			else if (key == "remove_member" && allow_remove)
			{
				if (!it.value().is_boolean())
					return false;
			}
			else
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown lobby member key '{}'",
					native_name, key);
				return false;
			}
		}
		if (!HasKey(member, "id"))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: every members_json entry needs an \"id\"",
				native_name);
			return false;
		}
		return true;
	}

	// members_json array (max 25 per request, Discord rule).
	bool ParseLobbyMembers(std::string const &text, std::size_t min_count,
		bool allow_remove, json &out, const char *native_name)
	{
		json parsed;
		if (!ParseJsonArg(text, kMaxMembersJson, parsed, native_name,
				"members_json"))
			return false;
		if (!parsed.is_array() || parsed.size() < min_count
			|| parsed.size() > 25)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: members_json must be a JSON array of {}-25 lobby "
				"member objects", native_name, min_count);
			return false;
		}
		for (auto const &member : parsed)
		{
			if (!ValidateLobbyMember(member, allow_remove, native_name))
				return false;
		}
		out = parsed;
		return true;
	}

	bool ValidateIdleTimeout(cell value, const char *native_name)
	{
		return ValidateOptionalRange(value, 5, 604800, native_name,
			"idle_timeout_seconds");
	}
} // namespace

// native bool:DCC_CreateLobby(const metadata_json[] = "",
//     const members_json[] = "", idle_timeout_seconds = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /lobbies (Bot token). members_json is an array of up to 25
// {"id":..., "metadata":{...}, "flags":..., "additional_name":...}
// objects. Body is the lobby object.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateLobby, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateLobby", params, "ssdss");
	cell const idle_timeout = params[3];
	json metadata;
	bool metadata_given = false;
	if (!ParseLobbyMetadata(amx_GetCppString(amx, params[1]), metadata,
			metadata_given, "DCC_CreateLobby", "metadata_json")
		|| !ValidateIdleTimeout(idle_timeout, "DCC_CreateLobby"))
		return 0;

	json payload = json::object();
	if (metadata_given)
		payload["metadata"] = metadata;
	std::string const members_json = amx_GetCppString(amx, params[2]);
	if (!members_json.empty())
	{
		json members;
		if (!ParseLobbyMembers(members_json, 0, false, members,
				"DCC_CreateLobby"))
			return 0;
		payload["members"] = members;
	}
	if (idle_timeout != -1)
		payload["idle_timeout_seconds"] = static_cast<int>(idle_timeout);

	return QueueAmRequest(amx, params, "DCC_CreateLobby", "POST",
		"/lobbies", DumpJson(payload), "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

namespace
{
	cell CreateOrJoinLobbyImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &secret,
		std::string const &lobby_metadata_json,
		std::string const &member_metadata_json, cell idle_timeout,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		json lobby_metadata;
		json member_metadata;
		bool lobby_given = false;
		bool member_given = false;
		if (!ValidateText(secret, 250, false, native_name, "secret")
			|| HasControlChars(secret)
			|| !ParseLobbyMetadata(lobby_metadata_json,
				lobby_metadata, lobby_given, native_name,
				"lobby_metadata_json")
			|| !ParseLobbyMetadata(member_metadata_json,
				member_metadata, member_given, native_name,
				"member_metadata_json")
			|| !ValidateIdleTimeout(idle_timeout, native_name))
			return 0;

		json payload = {{"secret", secret}};
		if (idle_timeout != -1)
			payload["idle_timeout_seconds"] =
				static_cast<int>(idle_timeout);
		if (lobby_given)
			payload["lobby_metadata"] = lobby_metadata;
		if (member_given)
			payload["member_metadata"] = member_metadata;

		return QueueAmRequest(amx, params, native_name, "PUT",
			"/lobbies", DumpJson(payload), "", cb_name, cb_format,
			param_offset, bearer_token);
	}
} // namespace

// native bool:DCC_CreateOrJoinLobby(const secret[],
//     const lobby_metadata_json[] = "",
//     const member_metadata_json[] = "", idle_timeout_seconds = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /lobbies. BEARER endpoint (user OAuth2 sdk.social_layer):
// with this plugin's bot token Discord is expected to answer
// 401; use DCC_CreateOrJoinLobbyEx with the user's access token.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateOrJoinLobby, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateOrJoinLobby", params,
		"*ssdss");
	return CreateOrJoinLobbyImpl(amx, params,
		"DCC_CreateOrJoinLobby", std::string(),
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), params[4],
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_CreateOrJoinLobbyEx(const secret[],
//     const bearer_token[], const lobby_metadata_json[] = "",
//     const member_metadata_json[] = "", idle_timeout_seconds = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Same PUT /lobbies, authorized with the user's OAuth2 access
// token (sdk.social_layer) instead of the bot token. The token
// is never logged.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateOrJoinLobbyEx, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateOrJoinLobbyEx", params,
		"**ssdss");
	std::string const bearer_token = amx_GetCppString(amx, params[2]);
	if (!ValidateBearerToken(bearer_token,
			"DCC_CreateOrJoinLobbyEx"))
		return 0;
	return CreateOrJoinLobbyImpl(amx, params,
		"DCC_CreateOrJoinLobbyEx", bearer_token,
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), params[5],
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_FetchLobby(const lobby_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchLobby, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchLobby", params, "sss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(lobby_id, "DCC_FetchLobby", "lobby_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_FetchLobby", "GET",
		"/lobbies/" + lobby_id, "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_ModifyLobby(const lobby_id[],
//     const metadata_json[] = "", const members_json[] = "",
//     idle_timeout_seconds = -1, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /lobbies/{id} (Bot token). metadata_json "null" clears
// metadata; members_json REPLACES the member list (members not
// listed are removed), max 25. At least one field must be given.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyLobby, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyLobby", params, "sssdss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	cell const idle_timeout = params[4];
	json metadata;
	bool metadata_given = false;
	if (!ValidateSnowflake(lobby_id, "DCC_ModifyLobby", "lobby_id")
		|| !ParseLobbyMetadata(amx_GetCppString(amx, params[2]),
			metadata, metadata_given, "DCC_ModifyLobby",
			"metadata_json")
		|| !ValidateIdleTimeout(idle_timeout, "DCC_ModifyLobby"))
		return 0;

	json payload = json::object();
	if (metadata_given)
		payload["metadata"] = metadata;
	std::string const members_json = amx_GetCppString(amx, params[3]);
	if (!members_json.empty())
	{
		json members;
		if (!ParseLobbyMembers(members_json, 0, false, members,
				"DCC_ModifyLobby"))
			return 0;
		payload["members"] = members;
	}
	if (idle_timeout != -1)
		payload["idle_timeout_seconds"] = static_cast<int>(idle_timeout);
	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyLobby: nothing to modify (all fields are at "
			"their unchanged sentinel)");
		return 0;
	}

	return QueueAmRequest(amx, params, "DCC_ModifyLobby", "PATCH",
		"/lobbies/" + lobby_id, DumpJson(payload), "",
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_DeleteLobby(const lobby_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Safe to call for an already-deleted lobby (204).
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteLobby, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteLobby", params, "sss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(lobby_id, "DCC_DeleteLobby", "lobby_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_DeleteLobby", "DELETE",
		"/lobbies/" + lobby_id, "", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

namespace
{
	cell LinkLobbyChannelImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &lobby_id, std::string const &channel_id,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		if (!ValidateSnowflake(lobby_id, native_name, "lobby_id")
			|| !ValidateOptionalSnowflake(channel_id, native_name,
				"channel_id"))
			return 0;

		json payload = json::object();
		if (!channel_id.empty())
			payload["channel_id"] = channel_id;
		return QueueAmRequest(amx, params, native_name, "PATCH",
			"/lobbies/" + lobby_id + "/channel-linking",
			DumpJson(payload), "", cb_name, cb_format, param_offset,
			bearer_token);
	}
} // namespace

// native bool:DCC_LinkLobbyChannel(const lobby_id[],
//     const channel_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /lobbies/{id}/channel-linking. channel_id "" unlinks.
// BEARER endpoint: the calling user must be a lobby member with
// the CanLinkLobby flag; with a bot token expect 401. Use
// DCC_LinkLobbyChannelEx with the user's access token.
AMX_DEFINE_NATIVE_IMPL(DCC_LinkLobbyChannel, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LinkLobbyChannel", params,
		"ssss");
	return LinkLobbyChannelImpl(amx, params, "DCC_LinkLobbyChannel",
		std::string(), amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_LinkLobbyChannelEx(const lobby_id[],
//     const bearer_token[], const channel_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_LinkLobbyChannelEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LinkLobbyChannelEx", params,
		"s*sss");
	std::string const bearer_token = amx_GetCppString(amx, params[2]);
	if (!ValidateBearerToken(bearer_token, "DCC_LinkLobbyChannelEx"))
		return 0;
	return LinkLobbyChannelImpl(amx, params,
		"DCC_LinkLobbyChannelEx", bearer_token,
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_AddLobbyMember(const lobby_id[], const user_id[],
//     const metadata_json[] = "", flags = -1,
//     const additional_name[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /lobbies/{id}/members/{user_id} (Bot token); adds the user
// or updates their member fields. flags -1 = unchanged, otherwise
// DCC_LOBBY_MEMBER_FLAG_* bits. additional_name "" = unchanged,
// "-" clears it, otherwise 1-80 characters.
AMX_DEFINE_NATIVE_IMPL(DCC_AddLobbyMember, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddLobbyMember", params,
		"sssdsss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	cell const flags = params[4];
	std::string const additional_name = amx_GetCppString(amx, params[5]);
	json metadata;
	bool metadata_given = false;
	if (!ValidateSnowflake(lobby_id, "DCC_AddLobbyMember", "lobby_id")
		|| !ValidateSnowflake(user_id, "DCC_AddLobbyMember", "user_id")
		|| !ParseLobbyMetadata(amx_GetCppString(amx, params[3]),
			metadata, metadata_given, "DCC_AddLobbyMember",
			"metadata_json"))
		return 0;
	if (flags != -1 && (flags < 0 || (flags & ~1) != 0))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_AddLobbyMember: flags must be -1 (unchanged) or "
			"DCC_LOBBY_MEMBER_FLAG_CAN_LINK_LOBBY / 0");
		return 0;
	}
	if (!additional_name.empty() && additional_name != "-"
		&& !ValidateText(additional_name, 80, false,
			"DCC_AddLobbyMember", "additional_name"))
		return 0;

	json payload = json::object();
	if (metadata_given)
		payload["metadata"] = metadata;
	if (flags != -1)
		payload["flags"] = static_cast<int>(flags);
	if (additional_name == "-")
		payload["additional_name"] = nullptr;
	else if (!additional_name.empty())
		payload["additional_name"] = additional_name;

	return QueueAmRequest(amx, params, "DCC_AddLobbyMember", "PUT",
		"/lobbies/" + lobby_id + "/members/" + user_id,
		DumpJson(payload), "",
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_RemoveLobbyMember(const lobby_id[],
//     const user_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /lobbies/{id}/members/{user_id} (Bot token).
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveLobbyMember, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveLobbyMember", params,
		"ssss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(lobby_id, "DCC_RemoveLobbyMember", "lobby_id")
		|| !ValidateSnowflake(user_id, "DCC_RemoveLobbyMember", "user_id"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_RemoveLobbyMember",
		"DELETE", "/lobbies/" + lobby_id + "/members/" + user_id, "", "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

namespace
{
	cell LeaveLobbyImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &lobby_id, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		if (!ValidateSnowflake(lobby_id, native_name, "lobby_id"))
			return 0;
		return QueueAmRequest(amx, params, native_name, "DELETE",
			"/lobbies/" + lobby_id + "/members/@me", "", "",
			cb_name, cb_format, param_offset, bearer_token);
	}
} // namespace

// native bool:DCC_LeaveLobby(const lobby_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /lobbies/{id}/members/@me. BEARER endpoint (the calling
// user leaves); with a bot token expect 401 -- use
// DCC_LeaveLobbyEx with the user's token, or
// DCC_RemoveLobbyMember for server-side removal.
AMX_DEFINE_NATIVE_IMPL(DCC_LeaveLobby, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LeaveLobby", params, "sss");
	return LeaveLobbyImpl(amx, params, "DCC_LeaveLobby",
		std::string(), amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_LeaveLobbyEx(const lobby_id[],
//     const bearer_token[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_LeaveLobbyEx, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LeaveLobbyEx", params, "s*ss");
	std::string const bearer_token = amx_GetCppString(amx, params[2]);
	if (!ValidateBearerToken(bearer_token, "DCC_LeaveLobbyEx"))
		return 0;
	return LeaveLobbyImpl(amx, params, "DCC_LeaveLobbyEx",
		bearer_token, amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

namespace
{
	cell CreateLobbyInviteImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &lobby_id, std::string const &user_id,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		if (!ValidateSnowflake(lobby_id, native_name, "lobby_id")
			|| !ValidateOptionalSnowflake(user_id, native_name,
				"user_id"))
			return 0;

		std::string const member = user_id.empty() ? "@me" : user_id;
		return QueueAmRequest(amx, params, native_name, "POST",
			"/lobbies/" + lobby_id + "/members/" + member
				+ "/invites",
			"", "", cb_name, cb_format, param_offset, bearer_token);
	}
} // namespace

// native bool:DCC_CreateLobbyInvite(const lobby_id[],
//     const user_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Creates a single-use, one-hour invite to the lobby's linked
// channel; body is {"code": "..."}. With a user_id this is the
// Bot-token endpoint (invite on behalf of the application);
// user_id="" is the BEARER @me variant (expect 401 with a bot
// token; use DCC_CreateLobbyInviteEx). The lobby must have a
// linked channel.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateLobbyInvite, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateLobbyInvite", params,
		"ssss");
	return CreateLobbyInviteImpl(amx, params,
		"DCC_CreateLobbyInvite", std::string(),
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_CreateLobbyInviteEx(const lobby_id[],
//     const bearer_token[], const user_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Bearer variant; user_id "" (@me, the token's user) is the
// documented form.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateLobbyInviteEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateLobbyInviteEx", params,
		"s*sss");
	std::string const bearer_token = amx_GetCppString(amx, params[2]);
	if (!ValidateBearerToken(bearer_token,
			"DCC_CreateLobbyInviteEx"))
		return 0;
	return CreateLobbyInviteImpl(amx, params,
		"DCC_CreateLobbyInviteEx", bearer_token,
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_BulkUpdateLobbyMembers(const lobby_id[],
//     const members_json[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /lobbies/{id}/members/bulk (Bot token). members_json is an
// array of 1-25 member objects; entries with "remove_member":true
// are removed, the rest upserted. Body is an array of the
// upserted member objects.
AMX_DEFINE_NATIVE_IMPL(DCC_BulkUpdateLobbyMembers, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkUpdateLobbyMembers", params,
		"ssss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	json members;
	if (!ValidateSnowflake(lobby_id, "DCC_BulkUpdateLobbyMembers",
			"lobby_id")
		|| !ParseLobbyMembers(amx_GetCppString(amx, params[2]), 1, true,
			members, "DCC_BulkUpdateLobbyMembers"))
		return 0;

	return QueueAmRequest(amx, params, "DCC_BulkUpdateLobbyMembers",
		"POST", "/lobbies/" + lobby_id + "/members/bulk",
		DumpJson(members), "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

namespace
{
	cell FetchLobbyMessagesImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &lobby_id, cell limit,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		if (!ValidateSnowflake(lobby_id, native_name, "lobby_id")
			|| !ValidateRange(limit, 1, 200, native_name, "limit"))
			return 0;
		return QueueAmRequest(amx, params, native_name, "GET",
			"/lobbies/" + lobby_id + "/messages?limit="
				+ std::to_string(limit),
			"", "", cb_name, cb_format, param_offset, bearer_token);
	}
} // namespace

// native bool:DCC_FetchLobbyMessages(const lobby_id[], limit = 50,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /lobbies/{id}/messages, limit 1-200. BEARER endpoint (the
// calling user must be a lobby member); expect 401 with a bot
// token, use DCC_FetchLobbyMessagesEx.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchLobbyMessages, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchLobbyMessages", params,
		"sdss");
	return FetchLobbyMessagesImpl(amx, params,
		"DCC_FetchLobbyMessages", std::string(),
		amx_GetCppString(amx, params[1]), params[2],
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_FetchLobbyMessagesEx(const lobby_id[],
//     const bearer_token[], limit = 50, const callback[] = "",
//     const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_FetchLobbyMessagesEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchLobbyMessagesEx",
		params, "s*dss");
	std::string const bearer_token = amx_GetCppString(amx, params[2]);
	if (!ValidateBearerToken(bearer_token,
			"DCC_FetchLobbyMessagesEx"))
		return 0;
	return FetchLobbyMessagesImpl(amx, params,
		"DCC_FetchLobbyMessagesEx", bearer_token,
		amx_GetCppString(amx, params[1]), params[3],
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

namespace
{
	cell SendLobbyMessageImpl(AMX *amx, cell *params,
		const char *native_name, std::string const &bearer_token,
		std::string const &lobby_id, std::string const &content,
		std::string const &metadata_json, cell flags,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		json metadata;
		bool metadata_given = false;
		if (!ValidateSnowflake(lobby_id, native_name, "lobby_id")
			|| !ValidateText(content, 2000, false, native_name,
				"content")
			|| !ParseLobbyMetadata(metadata_json, metadata,
				metadata_given, native_name, "metadata_json"))
			return 0;
		if (flags < -1)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: flags must be -1 (omit) or a non-negative "
				"bitfield, got {}", native_name, flags);
			return 0;
		}

		json payload = {{"content", content}};
		if (metadata_given && !metadata.is_null())
			payload["metadata"] = metadata;
		if (flags != -1)
			payload["flags"] = static_cast<int>(flags);

		return QueueAmRequest(amx, params, native_name, "POST",
			"/lobbies/" + lobby_id + "/messages", DumpJson(payload),
			"", cb_name, cb_format, param_offset, bearer_token);
	}
} // namespace

// native bool:DCC_SendLobbyMessage(const lobby_id[],
//     const content[], const metadata_json[] = "", flags = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /lobbies/{id}/messages. BEARER endpoint (the calling user
// must be a lobby member); expect 401 with a bot token, use
// DCC_SendLobbyMessageEx. flags -1 omits the field; otherwise
// raw message flags (Discord only accepts Social-SDK-creatable
// flags).
AMX_DEFINE_NATIVE_IMPL(DCC_SendLobbyMessage, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendLobbyMessage", params,
		"sssdss");
	return SendLobbyMessageImpl(amx, params, "DCC_SendLobbyMessage",
		std::string(), amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), params[4],
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_SendLobbyMessageEx(const lobby_id[],
//     const content[], const bearer_token[],
//     const metadata_json[] = "", flags = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
AMX_DEFINE_NATIVE_IMPL(DCC_SendLobbyMessageEx, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendLobbyMessageEx", params,
		"ss*sdss");
	std::string const bearer_token = amx_GetCppString(amx, params[3]);
	if (!ValidateBearerToken(bearer_token, "DCC_SendLobbyMessageEx"))
		return 0;
	return SendLobbyMessageImpl(amx, params,
		"DCC_SendLobbyMessageEx", bearer_token,
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[4]), params[5],
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_SetLobbyMessageModerationMetadata(
//     const lobby_id[], const message_id[], const metadata_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /lobbies/{id}/messages/{message_id}/moderation-metadata
// (Bot token, 204 on success). metadata_json is a flat string
// object: max 5 keys, key max 1024 chars, value max 2000 chars.
AMX_DEFINE_NATIVE_IMPL(DCC_SetLobbyMessageModerationMetadata, 5)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_SetLobbyMessageModerationMetadata", params, "sssss");
	std::string const lobby_id = amx_GetCppString(amx, params[1]);
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(lobby_id,
			"DCC_SetLobbyMessageModerationMetadata", "lobby_id")
		|| !ValidateSnowflake(message_id,
			"DCC_SetLobbyMessageModerationMetadata", "message_id"))
		return 0;

	json metadata;
	if (!ParseJsonArg(amx_GetCppString(amx, params[3]),
			kMaxMetadataJson, metadata,
			"DCC_SetLobbyMessageModerationMetadata", "metadata_json")
		|| !metadata.is_object() || metadata.size() > 5)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SetLobbyMessageModerationMetadata: metadata_json "
			"must be a JSON object with at most 5 string entries");
		return 0;
	}
	for (auto it = metadata.begin(); it != metadata.end(); ++it)
	{
		if (it.key().size() > 1024 || !it.value().is_string()
			|| it.value().get<std::string>().size() > 2000)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_SetLobbyMessageModerationMetadata: keys must be "
				"at most 1024 characters and values strings of at "
				"most 2000 characters");
			return 0;
		}
	}

	return QueueAmRequest(amx, params,
		"DCC_SetLobbyMessageModerationMetadata", "PUT",
		"/lobbies/" + lobby_id + "/messages/" + message_id
			+ "/moderation-metadata",
		DumpJson(metadata), "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Gateway dispatch forwards
//
// Handlers run on the WebSocket thread: they validate the payload
// and reduce it to plain strings/ints, then queue the Pawn forward
// on the main thread through PawnDispatcher (same pattern as the
// guild/message domains). Parameters are snowflake strings ("" when
// Discord omits a nullable id) so they work for objects that are
// not in any cache; there is no cache for these domains.
// ---------------------------------------------------------------------------

namespace
{
	bool GetSnowflakeField(json const &data, const char *key,
		std::string &dest)
	{
		return utils::TryGetJsonString(data, key, dest)
			&& utils::IsValidSnowflake(dest);
	}

	// Optional snowflake: absent/null -> empty, present but
	// invalid -> false (the whole event is dropped rather than
	// forwarded with a garbage id).
	bool GetOptionalSnowflakeField(json const &data, const char *key,
		std::string &dest)
	{
		dest.clear();
		json const *value = utils::FindJsonValue(data, key);
		if (value == nullptr || value->is_null())
			return true;
		return value->is_string()
			&& utils::IsValidSnowflake(dest = value->get<std::string>());
	}

	std::string GetOptionalStringField(json const &data, const char *key,
		std::size_t max_length)
	{
		std::string dest;
		utils::TryGetJsonString(data, key, dest);
		if (dest.size() > max_length)
			dest.resize(max_length);
		return dest;
	}

	int GetOptionalIntField(json const &data, const char *key,
		int fallback)
	{
		std::int64_t value = 0;
		if (utils::TryGetJsonInt(data, key, value)
			&& value >= -1000000000LL && value <= 1000000000LL)
			return static_cast<int>(value);
		return fallback;
	}

	bool GetOptionalBoolField(json const &data, const char *key)
	{
		bool value = false;
		utils::TryGetJsonBool(data, key, value);
		return value;
	}

	void DispatchToMain(std::function<void()> &&func, const char *what)
	{
		PawnDispatcher *dispatcher = PawnDispatcher::Peek();
		if (dispatcher == nullptr || !dispatcher->Dispatch(std::move(func)))
			Logger::Get()->Log(samplog_LogLevel::WARNING,
				"{} dispatch dropped (dispatcher full/stopped)", what);
	}

	void LogInvalidDispatch(const char *event_name, json const &data,
		const char *expected)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"invalid JSON: expected {} in \"{}\" ({})",
			expected, utils::DumpJsonForLog(data), event_name);
	}

	// AUTO_MODERATION_RULE_CREATE/UPDATE/DELETE carry the full
	// rule object.
	void RegisterAutoModRuleEvent(WebSocket::Event event,
		const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			std::string guild_id, rule_id, creator_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| !GetSnowflakeField(data, "id", rule_id)
				|| !GetOptionalSnowflakeField(data, "creator_id",
					creator_id))
			{
				LogInvalidDispatch(forward_name, data,
					"\"guild_id\" and \"id\"");
				return;
			}
			std::string const name =
				GetOptionalStringField(data, "name", 256);
			int const event_type =
				GetOptionalIntField(data, "event_type", -1);
			int const trigger_type =
				GetOptionalIntField(data, "trigger_type", -1);
			bool const enabled = GetOptionalBoolField(data, "enabled");
			DispatchToMain([forward_name, guild_id, rule_id, name,
				event_type, trigger_type, enabled, creator_id]()
			{
				// forward DCC_OnAutoModerationRuleCreate/Update/Delete(
				//     const guild_id[], const rule_id[],
				//     const name[], event_type, trigger_type,
				//     bool:enabled, const creator_id[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), rule_id.c_str(), name.c_str(),
					event_type, trigger_type, enabled,
					creator_id.c_str());
			}, forward_name);
		});
	}

	// GUILD_SCHEDULED_EVENT_CREATE/UPDATE/DELETE carry the full
	// scheduled event object.
	void RegisterScheduledEventEvent(WebSocket::Event event,
		const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			std::string guild_id, event_id, channel_id, creator_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| !GetSnowflakeField(data, "id", event_id)
				|| !GetOptionalSnowflakeField(data, "channel_id",
					channel_id)
				|| !GetOptionalSnowflakeField(data, "creator_id",
					creator_id))
			{
				LogInvalidDispatch(forward_name, data,
					"\"guild_id\" and \"id\"");
				return;
			}
			std::string const name =
				GetOptionalStringField(data, "name", 256);
			int const entity_type =
				GetOptionalIntField(data, "entity_type", -1);
			int const status = GetOptionalIntField(data, "status", -1);
			std::string const start_time = GetOptionalStringField(data,
				"scheduled_start_time", 64);
			std::string const end_time = GetOptionalStringField(data,
				"scheduled_end_time", 64);
			int const user_count =
				GetOptionalIntField(data, "user_count", -1);
			DispatchToMain([forward_name, guild_id, event_id, channel_id,
				creator_id, name, entity_type, status, start_time,
				end_time, user_count]()
			{
				// forward DCC_OnGuildScheduledEventCreate/Update/Delete(
				//     const guild_id[], const event_id[],
				//     const channel_id[], const creator_id[],
				//     const name[], entity_type, status,
				//     const scheduled_start_time[],
				//     const scheduled_end_time[], user_count);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), event_id.c_str(),
					channel_id.c_str(), creator_id.c_str(),
					name.c_str(), entity_type, status,
					start_time.c_str(), end_time.c_str(), user_count);
			}, forward_name);
		});
	}

	// GUILD_SCHEDULED_EVENT_USER_ADD/REMOVE carry ids only.
	void RegisterScheduledEventUserEvent(WebSocket::Event event,
		const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			std::string guild_id, event_id, user_id;
			if (!GetSnowflakeField(data, "guild_id", guild_id)
				|| !GetSnowflakeField(data, "guild_scheduled_event_id",
					event_id)
				|| !GetSnowflakeField(data, "user_id", user_id))
			{
				LogInvalidDispatch(forward_name, data,
					"\"guild_id\", \"guild_scheduled_event_id\" and "
					"\"user_id\"");
				return;
			}
			DispatchToMain([forward_name, guild_id, event_id, user_id]()
			{
				// forward DCC_OnGuildScheduledEventUserAdd/Remove(
				//     const guild_id[], const event_id[],
				//     const user_id[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					guild_id.c_str(), event_id.c_str(),
					user_id.c_str());
			}, forward_name);
		});
	}

	// ENTITLEMENT_CREATE/UPDATE/DELETE carry the entitlement
	// object (user_id/guild_id/starts_at/ends_at may be absent).
	void RegisterEntitlementEvent(WebSocket::Event event,
		const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			std::string entitlement_id, sku_id, application_id;
			std::string user_id, guild_id;
			if (!GetSnowflakeField(data, "id", entitlement_id)
				|| !GetSnowflakeField(data, "sku_id", sku_id)
				|| !GetOptionalSnowflakeField(data, "application_id",
					application_id)
				|| !GetOptionalSnowflakeField(data, "user_id", user_id)
				|| !GetOptionalSnowflakeField(data, "guild_id", guild_id))
			{
				LogInvalidDispatch(forward_name, data,
					"\"id\" and \"sku_id\"");
				return;
			}
			int const type = GetOptionalIntField(data, "type", -1);
			bool const deleted = GetOptionalBoolField(data, "deleted");
			bool const consumed = GetOptionalBoolField(data, "consumed");
			std::string const starts_at =
				GetOptionalStringField(data, "starts_at", 64);
			std::string const ends_at =
				GetOptionalStringField(data, "ends_at", 64);
			DispatchToMain([forward_name, entitlement_id, sku_id,
				application_id, user_id, guild_id, type, deleted,
				consumed, starts_at, ends_at]()
			{
				// forward DCC_OnEntitlementCreate/Update/Delete(
				//     const entitlement_id[], const sku_id[],
				//     const application_id[], const user_id[],
				//     const guild_id[], type, bool:deleted,
				//     bool:consumed, const starts_at[],
				//     const ends_at[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					entitlement_id.c_str(), sku_id.c_str(),
					application_id.c_str(), user_id.c_str(),
					guild_id.c_str(), type, deleted, consumed,
					starts_at.c_str(), ends_at.c_str());
			}, forward_name);
		});
	}

	std::string JoinSnowflakeArray(json const &data, const char *key)
	{
		std::string out;
		json const *value = utils::FindJsonValue(data, key);
		if (value == nullptr || !value->is_array())
			return out;
		for (auto const &entry : *value)
		{
			if (!entry.is_string()
				|| !utils::IsValidSnowflake(entry.get<std::string>()))
				continue;
			if (!out.empty())
				out += ",";
			out += entry.get<std::string>();
			if (out.size() > 4096)
				break;
		}
		return out;
	}

	// SUBSCRIPTION_CREATE/UPDATE/DELETE carry the subscription
	// object.
	void RegisterSubscriptionEvent(WebSocket::Event event,
		const char *forward_name)
	{
		Network::Get()->WebSocket().RegisterEvent(event,
			[forward_name](json const &data)
		{
			std::string subscription_id, user_id;
			if (!GetSnowflakeField(data, "id", subscription_id)
				|| !GetOptionalSnowflakeField(data, "user_id", user_id))
			{
				LogInvalidDispatch(forward_name, data, "\"id\"");
				return;
			}
			std::string const sku_ids = JoinSnowflakeArray(data, "sku_ids");
			std::string const entitlement_ids =
				JoinSnowflakeArray(data, "entitlement_ids");
			int const status = GetOptionalIntField(data, "status", -1);
			std::string const period_start = GetOptionalStringField(data,
				"current_period_start", 64);
			std::string const period_end = GetOptionalStringField(data,
				"current_period_end", 64);
			std::string const canceled_at =
				GetOptionalStringField(data, "canceled_at", 64);
			DispatchToMain([forward_name, subscription_id, user_id,
				sku_ids, entitlement_ids, status, period_start,
				period_end, canceled_at]()
			{
				// forward DCC_OnSubscriptionCreate/Update/Delete(
				//     const subscription_id[], const user_id[],
				//     const sku_ids[], const entitlement_ids[],
				//     status, const current_period_start[],
				//     const current_period_end[],
				//     const canceled_at[]);
				pawn_cb::Error error;
				pawn_cb::Callback::CallFirst(error, forward_name,
					subscription_id.c_str(), user_id.c_str(),
					sku_ids.c_str(), entitlement_ids.c_str(), status,
					period_start.c_str(), period_end.c_str(),
					canceled_at.c_str());
			}, forward_name);
		});
	}
} // namespace

void InitializeAutomodHandlers()
{
	// Idempotent: a second call must not register every gateway
	// handler twice (same rule as the manager Initialize()
	// functions). RegisterEvent posts onto the WebSocket strand,
	// so this is safe before or after Network::Initialize() as
	// long as the network layer is alive.
	static std::atomic<bool> s_Registered{false};
	if (s_Registered.exchange(true))
		return;

	RegisterAutoModRuleEvent(WebSocket::Event::AUTO_MODERATION_RULE_CREATE,
		"DCC_OnAutoModerationRuleCreate");
	RegisterAutoModRuleEvent(WebSocket::Event::AUTO_MODERATION_RULE_UPDATE,
		"DCC_OnAutoModerationRuleUpdate");
	RegisterAutoModRuleEvent(WebSocket::Event::AUTO_MODERATION_RULE_DELETE,
		"DCC_OnAutoModerationRuleDelete");

	Network::Get()->WebSocket().RegisterEvent(
		WebSocket::Event::AUTO_MODERATION_ACTION_EXECUTION,
		[](json const &data)
	{
		std::string guild_id, rule_id, user_id;
		std::string channel_id, message_id, alert_message_id;
		if (!GetSnowflakeField(data, "guild_id", guild_id)
			|| !GetSnowflakeField(data, "rule_id", rule_id)
			|| !GetSnowflakeField(data, "user_id", user_id)
			|| !GetOptionalSnowflakeField(data, "channel_id", channel_id)
			|| !GetOptionalSnowflakeField(data, "message_id", message_id)
			|| !GetOptionalSnowflakeField(data,
				"alert_system_message_id", alert_message_id))
		{
			LogInvalidDispatch("DCC_OnAutoModerationActionExecution",
				data, "\"guild_id\", \"rule_id\" and \"user_id\"");
			return;
		}
		int const rule_trigger_type =
			GetOptionalIntField(data, "rule_trigger_type", -1);
		int action_type = -1;
		json action;
		if (utils::TryGetJsonObject(data, "action", action))
			action_type = GetOptionalIntField(action, "type", -1);
		// content is the full message/profile text (Discord caps
		// messages at 2000 chars; the cap here only guards against
		// a pathological payload).
		std::string const content =
			GetOptionalStringField(data, "content", 4096);
		std::string const matched_keyword =
			GetOptionalStringField(data, "matched_keyword", 1024);
		std::string const matched_content =
			GetOptionalStringField(data, "matched_content", 1024);
		DispatchToMain([guild_id, rule_id, rule_trigger_type, user_id,
			channel_id, message_id, alert_message_id, content,
			matched_keyword, matched_content, action_type]()
		{
			// forward DCC_OnAutoModerationActionExecution(
			//     const guild_id[], const rule_id[],
			//     rule_trigger_type, const user_id[],
			//     const channel_id[], const message_id[],
			//     const alert_system_message_id[],
			//     const content[], const matched_keyword[],
			//     const matched_content[], action_type);
			pawn_cb::Error error;
			pawn_cb::Callback::CallFirst(error,
				"DCC_OnAutoModerationActionExecution",
				guild_id.c_str(), rule_id.c_str(), rule_trigger_type,
				user_id.c_str(), channel_id.c_str(), message_id.c_str(),
				alert_message_id.c_str(), content.c_str(),
				matched_keyword.c_str(), matched_content.c_str(),
				action_type);
		}, "AUTO_MODERATION_ACTION_EXECUTION");
	});

	RegisterScheduledEventEvent(
		WebSocket::Event::GUILD_SCHEDULED_EVENT_CREATE,
		"DCC_OnGuildScheduledEventCreate");
	RegisterScheduledEventEvent(
		WebSocket::Event::GUILD_SCHEDULED_EVENT_UPDATE,
		"DCC_OnGuildScheduledEventUpdate");
	RegisterScheduledEventEvent(
		WebSocket::Event::GUILD_SCHEDULED_EVENT_DELETE,
		"DCC_OnGuildScheduledEventDelete");
	RegisterScheduledEventUserEvent(
		WebSocket::Event::GUILD_SCHEDULED_EVENT_USER_ADD,
		"DCC_OnGuildScheduledEventUserAdd");
	RegisterScheduledEventUserEvent(
		WebSocket::Event::GUILD_SCHEDULED_EVENT_USER_REMOVE,
		"DCC_OnGuildScheduledEventUserRemove");

	RegisterEntitlementEvent(WebSocket::Event::ENTITLEMENT_CREATE,
		"DCC_OnEntitlementCreate");
	RegisterEntitlementEvent(WebSocket::Event::ENTITLEMENT_UPDATE,
		"DCC_OnEntitlementUpdate");
	RegisterEntitlementEvent(WebSocket::Event::ENTITLEMENT_DELETE,
		"DCC_OnEntitlementDelete");

	RegisterSubscriptionEvent(WebSocket::Event::SUBSCRIPTION_CREATE,
		"DCC_OnSubscriptionCreate");
	RegisterSubscriptionEvent(WebSocket::Event::SUBSCRIPTION_UPDATE,
		"DCC_OnSubscriptionUpdate");
	RegisterSubscriptionEvent(WebSocket::Event::SUBSCRIPTION_DELETE,
		"DCC_OnSubscriptionDelete");
}

// Null-terminated table for the coordinator to merge into main.cpp's
// native registration (see natives_automod.hpp).
const AMX_NATIVE_INFO automod_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchAutoModRules)
	AMX_DEFINE_NATIVE(DCC_FetchAutoModRule)
	AMX_DEFINE_NATIVE(DCC_CreateAutoModRule)
	AMX_DEFINE_NATIVE(DCC_ModifyAutoModRule)
	AMX_DEFINE_NATIVE(DCC_DeleteAutoModRule)
	AMX_DEFINE_NATIVE(DCC_FetchGuildScheduledEvents)
	AMX_DEFINE_NATIVE(DCC_CreateGuildScheduledEvent)
	AMX_DEFINE_NATIVE(DCC_FetchGuildScheduledEvent)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildScheduledEvent)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildScheduledEvent)
	AMX_DEFINE_NATIVE(DCC_FetchGuildScheduledEventUsers)
	AMX_DEFINE_NATIVE(DCC_FetchCurrentApplication)
	AMX_DEFINE_NATIVE(DCC_ModifyCurrentApplication)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationActivityInstance)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationSkus)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationEntitlements)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationEntitlement)
	AMX_DEFINE_NATIVE(DCC_CreateTestEntitlement)
	AMX_DEFINE_NATIVE(DCC_DeleteTestEntitlement)
	AMX_DEFINE_NATIVE(DCC_ConsumeEntitlement)
	AMX_DEFINE_NATIVE(DCC_FetchSkuSubscriptions)
	AMX_DEFINE_NATIVE(DCC_FetchSkuSubscription)
	AMX_DEFINE_NATIVE(DCC_CreateLobby)
	AMX_DEFINE_NATIVE(DCC_CreateOrJoinLobby)
	AMX_DEFINE_NATIVE(DCC_CreateOrJoinLobbyEx)
	AMX_DEFINE_NATIVE(DCC_FetchLobby)
	AMX_DEFINE_NATIVE(DCC_ModifyLobby)
	AMX_DEFINE_NATIVE(DCC_DeleteLobby)
	AMX_DEFINE_NATIVE(DCC_LinkLobbyChannel)
	AMX_DEFINE_NATIVE(DCC_LinkLobbyChannelEx)
	AMX_DEFINE_NATIVE(DCC_AddLobbyMember)
	AMX_DEFINE_NATIVE(DCC_RemoveLobbyMember)
	AMX_DEFINE_NATIVE(DCC_LeaveLobby)
	AMX_DEFINE_NATIVE(DCC_LeaveLobbyEx)
	AMX_DEFINE_NATIVE(DCC_CreateLobbyInvite)
	AMX_DEFINE_NATIVE(DCC_CreateLobbyInviteEx)
	AMX_DEFINE_NATIVE(DCC_BulkUpdateLobbyMembers)
	AMX_DEFINE_NATIVE(DCC_FetchLobbyMessages)
	AMX_DEFINE_NATIVE(DCC_FetchLobbyMessagesEx)
	AMX_DEFINE_NATIVE(DCC_SendLobbyMessage)
	AMX_DEFINE_NATIVE(DCC_SendLobbyMessageEx)
	AMX_DEFINE_NATIVE(DCC_SetLobbyMessageModerationMetadata)
	{nullptr, nullptr}
};
