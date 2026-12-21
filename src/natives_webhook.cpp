// Phase-2 webhook + invite domain natives: typed REST for
// webhooks (CRUD bot/token, execute JSON/file/slack/github,
// webhook messages) and invites (get/delete, target users).
// See natives_webhook.hpp for the callback/return conventions and
// src/inc/webhook.inc.txt for the Pawn declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest / natives_message.cpp. It is duplicated here
// in miniature because those implementations live in anonymous
// namespaces; hoisting one shared RestCallback helper into a
// header is the clean follow-up when the coordinator next touches
// all domain files. Behaviour (validation, 64 KiB body cap, 'r'
// rejection, main-thread delivery, exactly-once) is kept
// identical on purpose.
//
// Credential hygiene: webhook tokens and invite codes never
// appear in a log line from this file. DEBUG native-call logging
// censors them ('*' format), validation errors do not echo them,
// and response-failure logs use redacted templated paths
// ("/webhooks/{id}/{token}"). Http likewise logs only its
// templated RouteKey, where a >32-char token segment becomes
// "{token}". Token routes are sent with
// Http::RequestOptions::skip_auth (no bot Authorization header),
// which Discord requires on /webhooks/{id}/{token}/... routes.

#include "natives_webhook.hpp"
#include "Network.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"

#include <atomic>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef ERROR
#undef ERROR
#endif

using json = nlohmann::json;

namespace
{
	constexpr std::size_t kMaxResponseBody = 64 * 1024;
	constexpr std::size_t kMaxUploadSize = 25 * 1024 * 1024;
	constexpr std::size_t kMaxAuditReasonLength = 512;
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;
	constexpr std::size_t kMaxContentCodepoints = 2000;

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
	struct WhUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct WhRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<WhUserArg> args;
	};
	using WhRestCallback_t = std::shared_ptr<WhRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget); returns false only when a
	// named callback is invalid.
	bool PrepareWhCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, WhRestCallback_t &out)
	{
		out = std::make_shared<WhRestCallback>();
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
			WhUserArg arg;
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
				arg.kind = WhUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = WhUserArg::Kind::String;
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
				arg.kind = WhUserArg::Kind::Array;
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
	void DeliverWhCallback(WhRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping webhook/invite REST callback '{}' for unloaded "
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
				case WhUserArg::Kind::Cell:
					cells += 1;
					break;
				case WhUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case WhUserArg::Kind::Array:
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
						"webhook/invite REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"webhook/invite REST callback '{}': response body truncated "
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
			case WhUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case WhUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case WhUserArg::Kind::Array:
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
					"webhook/invite REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue callback delivery on the main thread. Delivery
	// truncates its own copy of the body.
	bool DispatchWhResult(WhRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		bool const queued = PawnDispatcher::Get()->Dispatch(
			[cb, status, body = std::move(body)]() mutable {
				DeliverWhCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"webhook/invite REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}


	// log_path is the REDACTED templated form ("/webhooks/{id}/
	// {token}", "/invites/{code}"): the real path carries the
	// webhook token / invite code and must never reach a log.
	Http::ResponseCb_t MakeWhResponseCallback(WhRestCallback_t cb,
		std::string method, std::string log_path)
	{
		return [cb, method, log_path](Http::Response response) {
			if (!cb || cb->name.empty())
			{
				if (response.status / 100 != 2)
				{
					static std::atomic<unsigned long long> s_Failed{0};
					if (ShouldLogSampled(s_Failed))
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"webhook/invite REST {} {} failed: status {}",
							method, log_path, response.status);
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
					"webhook/invite REST {} {}: response body truncated "
					"from {} to {} bytes for callback '{}'",
					method, log_path, body.size(), kMaxResponseBody,
					cb->name);
			}
			DispatchWhResult(cb, response.status, std::move(body));
		};
	}

	// Prepare the callback and queue a JSON request. Arguments
	// must already be validated by the caller. skip_auth sends no
	// bot Authorization header (webhook-token routes).
	cell QueueWhRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string log_path,
		std::string body, std::string audit_reason, bool skip_auth,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset,
		std::vector<std::pair<std::string, std::string>> headers =
			std::vector<std::pair<std::string, std::string>>())
	{
		WhRestCallback_t cb;
		if (!PrepareWhCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		options.skip_auth = skip_auth;
		options.headers = std::move(headers);
		Network::Get()->Http().Request(method, path, body,
			MakeWhResponseCallback(cb, method, std::move(log_path)),
			std::move(options));
		return 1;
	}

	// ------------------------------------------------------------------
	// Input validation. Every failure logs through LogNative and
	// makes the native return 0 without sending anything. Token /
	// invite-code values are never included in a log line.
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

	// Webhook token: opaque credential, base64url-ish charset.
	// Length is generous (real tokens are ~68 chars) so a future
	// format change does not break scripts, but anything that
	// could inject '/', '?' or CRLF into the path is rejected.
	bool ValidateWebhookToken(std::string const &token,
		const char *native_name)
	{
		bool ok = token.size() >= 16 && token.size() <= 255;
		for (char const c : token)
		{
			ok = ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9') || c == '-' || c == '_');
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid webhook token (expected 16-255 characters "
				"of [A-Za-z0-9_-])", native_name);
		}
		return ok;
	}

	// Invite code (incl. vanity codes): alphanumerics, '-' and '_'.
	bool ValidateInviteCode(std::string const &code,
		const char *native_name)
	{
		bool ok = !code.empty() && code.size() <= 64;
		for (char const c : code)
		{
			ok = ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9') || c == '-' || c == '_');
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid invite code (expected 1-64 characters of "
				"[A-Za-z0-9_-])", native_name);
		}
		return ok;
	}

	// Strict UTF-8 check + codepoint count (Discord limits text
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

	// Webhook name / execute username override: 1-80 characters,
	// Discord additionally forbids "clyde" and "discord"
	// (case-insensitive) anywhere in the name.
	bool ValidateWebhookName(std::string const &name, bool allow_empty,
		const char *native_name, const char *what)
	{
		if (name.empty())
		{
			if (allow_empty)
				return true;
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must not be empty", native_name, what);
			return false;
		}
		if (!ValidateText(name, 80, false, native_name, what)
			|| HasControlChars(name))
		{
			if (HasControlChars(name))
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: {} must not contain control characters",
					native_name, what);
			return false;
		}
		std::string lower = name;
		for (char &c : lower)
			c = static_cast<char>(
				std::tolower(static_cast<unsigned char>(c)));
		if (lower.find("clyde") != std::string::npos
			|| lower.find("discord") != std::string::npos)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must not contain \"clyde\" or \"discord\"",
				native_name, what);
			return false;
		}
		return true;
	}

	// Webhook avatar image data URI. "" = omit/unchanged; "-"
	// clears the avatar on modify (allow_clear). Discord accepts
	// data:image/png|jpeg|gif;base64,... only here (no URL form).
	bool ValidateAvatarData(std::string const &avatar, bool allow_clear,
		const char *native_name)
	{
		if (avatar.empty() || (allow_clear && avatar == "-"))
			return true;
		static const char *const kPrefixes[] = {
			"data:image/png;base64,",
			"data:image/jpeg;base64,",
			"data:image/gif;base64,",
		};
		std::size_t prefix_len = 0;
		for (const char *prefix : kPrefixes)
		{
			std::size_t const len = std::string(prefix).size();
			if (avatar.compare(0, len, prefix) == 0)
				prefix_len = len;
		}
		bool ok = prefix_len != 0 && avatar.size() <= 2 * 1024 * 1024
			&& avatar.size() > prefix_len;
		std::size_t padding = 0;
		for (std::size_t i = prefix_len; ok && i < avatar.size(); ++i)
		{
			char const c = avatar[i];
			if (c == '=')
				++padding;
			else if (padding != 0
				|| !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
					|| (c >= '0' && c <= '9') || c == '+' || c == '/'))
				ok = false;
		}
		ok = ok && padding <= 2;
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: avatar_data must be \"\"{} or a "
				"data:image/png|jpeg|gif;base64,... URI of at most "
				"2 MiB", native_name,
				allow_clear ? ", \"-\" to clear," : "");
		}
		return ok;
	}

	bool ValidateAvatarUrl(std::string const &url,
		const char *native_name)
	{
		if (url.empty())
			return true;
		bool const ok = url.size() <= 2048
			&& (url.compare(0, 7, "http://") == 0
				|| url.compare(0, 8, "https://") == 0)
			&& url.find_first_of(" \t\r\n\"<>") == std::string::npos
			&& !HasControlChars(url);
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: avatar_url must be empty or an http(s) URL of "
				"at most 2048 characters", native_name);
		}
		return ok;
	}

	// JSON array of objects (embeds / components). Empty string =
	// omit (out stays null). allow_empty_array permits "[]"
	// (edit-webhook-message clearing). Deep field validation is
	// Discord's; size/count caps keep the payload sane.
	bool ParseJsonObjectArray(std::string const &text,
		std::size_t max_items, bool allow_empty_array, json &out,
		const char *native_name, const char *what)
	{
		out = nullptr;
		if (text.empty())
			return true;
		if (text.size() > 128 * 1024)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is too long (maximum 128 KiB)",
				native_name, what);
			return false;
		}
		json const parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_array()
			|| parsed.size() > max_items
			|| (!allow_empty_array && parsed.empty()))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be a JSON array of {}1-{} objects",
				native_name, what, allow_empty_array ? "0-" : "",
				max_items);
			return false;
		}
		for (auto const &entry : parsed)
		{
			if (!entry.is_object())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: {} entries must be JSON objects",
					native_name, what);
				return false;
			}
		}
		out = parsed;
		return true;
	}

	// allowed_mentions JSON object, strictly shaped (same rule as
	// the message domain):
	// {"parse":["roles","users","everyone"],"roles":[ids],
	//  "users":[ids],"replied_user":bool}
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

	std::string DumpJson(json const &data)
	{
		std::string out;
		utils::TryDumpJson(data, out);
		return out;
	}

	// Real path (carries the token) vs redacted log path.
	std::string WebhookTokenPath(std::string const &webhook_id,
		std::string const &token)
	{
		return "/webhooks/" + webhook_id + "/"
			+ utils::UrlEncodePathSegment(token);
	}
	const char *const kWebhookTokenLogPath = "/webhooks/{id}/{token}";

	std::string InvitePath(std::string const &code)
	{
		return "/invites/" + utils::UrlEncodePathSegment(code);
	}
	const char *const kInviteLogPath = "/invites/{code}";

	void AppendQuery(std::string &path, const char *key,
		std::string const &value)
	{
		path += path.find('?') == std::string::npos ? '?' : '&';
		path += key;
		path += '=';
		path += value;
	}

	// Message flags a webhook sender may set: SUPPRESS_EMBEDS
	// (1<<2), SUPPRESS_NOTIFICATIONS (1<<12), IS_COMPONENTS_V2
	// (1<<15). Edit allows only SUPPRESS_EMBEDS / IS_COMPONENTS_V2.
	constexpr cell kExecuteFlagsMask = (1 << 2) | (1 << 12) | (1 << 15);
	constexpr cell kEditFlagsMask = (1 << 2) | (1 << 15);
	constexpr cell kFlagComponentsV2 = 1 << 15;

	// Shared execute-webhook fields (JSON and multipart forms).
	struct ExecuteFields
	{
		std::string content;
		json embeds;           // null = omit
		json components;       // null = omit
		std::string username;
		std::string avatar_url;
		bool tts = false;
		json allowed_mentions; // null = omit
		cell flags = 0;
		std::string thread_name;
		std::vector<std::string> applied_tags;
	};

	// Validate + parse the execute fields. attachment_present
	// satisfies Discord's at-least-one-of rule on its own.
	bool ValidateExecuteFields(ExecuteFields &fields,
		std::string const &embeds_json,
		std::string const &components_json,
		std::string const &allowed_mentions_json,
		std::string const &thread_id,
		std::string const &applied_tags_csv, bool attachment_present,
		const char *native_name)
	{
		if (!ValidateText(fields.content, kMaxContentCodepoints, true,
				native_name, "content")
			|| !ParseJsonObjectArray(embeds_json, 10, false,
				fields.embeds, native_name, "embeds_json")
			|| !ParseJsonObjectArray(components_json, 40, false,
				fields.components, native_name, "components_json")
			|| !ValidateWebhookName(fields.username, true,
				native_name, "username")
			|| !ValidateAvatarUrl(fields.avatar_url, native_name)
			|| !ValidateOptionalSnowflake(thread_id, native_name,
				"thread_id")
			|| !ParseAllowedMentions(allowed_mentions_json,
				fields.allowed_mentions, native_name)
			|| !ValidateText(fields.thread_name, 100, true,
				native_name, "thread_name")
			|| !ParseSnowflakeCsv(applied_tags_csv, 0, 5,
				fields.applied_tags, native_name, "applied_tags"))
			return false;
		if (HasControlChars(fields.thread_name))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: thread_name must not contain control characters",
				native_name);
			return false;
		}
		if (fields.flags < 0
			|| (fields.flags & ~kExecuteFlagsMask) != 0)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: flags may only contain "
				"DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS / "
				"DCC_MESSAGE_FLAG_SUPPRESS_NOTIFICATIONS / "
				"DCC_MESSAGE_FLAG_IS_COMPONENTS_V2", native_name);
			return false;
		}
		bool const components_v2 =
			(fields.flags & kFlagComponentsV2) != 0;
		if (components_v2
			&& (!fields.content.empty() || !fields.embeds.is_null()
				|| fields.components.is_null()))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: IS_COMPONENTS_V2 requires components_json and "
				"forbids content/embeds_json", native_name);
			return false;
		}
		if (fields.content.empty() && fields.embeds.is_null()
			&& fields.components.is_null() && !attachment_present)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: webhook message needs content, embeds_json, "
				"components_json or a file", native_name);
			return false;
		}
		if (!thread_id.empty() && !fields.thread_name.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: give thread_id (existing thread) or thread_name "
				"(new forum post), not both", native_name);
			return false;
		}
		if (!fields.applied_tags.empty() && fields.thread_name.empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: applied_tags requires thread_name (new forum "
				"post)", native_name);
			return false;
		}
		return true;
	}

	json BuildExecutePayload(ExecuteFields const &fields,
		std::string const &attachment_filename)
	{
		json payload = json::object();
		if (!fields.content.empty())
			payload["content"] = fields.content;
		if (!fields.embeds.is_null())
			payload["embeds"] = fields.embeds;
		if (!fields.components.is_null())
			payload["components"] = fields.components;
		if (!fields.username.empty())
			payload["username"] = fields.username;
		if (!fields.avatar_url.empty())
			payload["avatar_url"] = fields.avatar_url;
		if (fields.tts)
			payload["tts"] = true;
		if (!fields.allowed_mentions.is_null())
			payload["allowed_mentions"] = fields.allowed_mentions;
		if (fields.flags != 0)
			payload["flags"] = static_cast<int>(fields.flags);
		if (!fields.thread_name.empty())
			payload["thread_name"] = fields.thread_name;
		if (!fields.applied_tags.empty())
			payload["applied_tags"] = fields.applied_tags;
		if (!attachment_filename.empty())
		{
			payload["attachments"] = json::array({
				{{"id", 0}, {"filename", attachment_filename}},
			});
		}
		return payload;
	}

	// wait / thread_id / with_components are query parameters on
	// the execute routes, never body fields.
	std::string ExecutePath(std::string const &webhook_id,
		std::string const &token, bool wait,
		std::string const &thread_id, bool with_components,
		const char *suffix)
	{
		std::string path = WebhookTokenPath(webhook_id, token) + suffix;
		AppendQuery(path, "wait", wait ? "true" : "false");
		if (!thread_id.empty())
			AppendQuery(path, "thread_id", thread_id);
		if (with_components)
			AppendQuery(path, "with_components", "true");
		return path;
	}
} // namespace

// ---------------------------------------------------------------------------
// Webhook CRUD (bot auth)
// ---------------------------------------------------------------------------

// native bool:DCC_CreateChannelWebhook(const channel_id[],
//     const name[], const avatar_data[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/webhooks. avatar_data is an image
// data URI ("" = default avatar). The response body is the webhook
// object INCLUDING its token -- treat it as a credential.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateChannelWebhook, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateChannelWebhook", params,
		"ss*sss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const avatar = amx_GetCppString(amx, params[3]);
	std::string const audit = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(channel_id, "DCC_CreateChannelWebhook",
			"channel_id")
		|| !ValidateWebhookName(name, false,
			"DCC_CreateChannelWebhook", "name")
		|| !ValidateAvatarData(avatar, false,
			"DCC_CreateChannelWebhook")
		|| !ValidateAuditReason(audit, "DCC_CreateChannelWebhook"))
		return 0;

	json payload = json::object();
	payload["name"] = name;
	if (!avatar.empty())
		payload["avatar"] = avatar;
	return QueueWhRequest(amx, params, "DCC_CreateChannelWebhook",
		"POST", "/channels/" + channel_id + "/webhooks",
		"/channels/{id}/webhooks", DumpJson(payload), audit, false,
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_GetChannelWebhooks(const channel_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/webhooks (array; tokens included for
// webhooks the bot created).
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelWebhooks, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelWebhooks", params,
		"sss");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(channel_id, "DCC_GetChannelWebhooks",
			"channel_id"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_GetChannelWebhooks",
		"GET", "/channels/" + channel_id + "/webhooks",
		"/channels/{id}/webhooks", "", "", false,
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_GetGuildWebhooks(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/webhooks (array).
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildWebhooks, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildWebhooks", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(guild_id, "DCC_GetGuildWebhooks",
			"guild_id"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_GetGuildWebhooks", "GET",
		"/guilds/" + guild_id + "/webhooks", "/guilds/{id}/webhooks",
		"", "", false, amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_GetWebhook(const webhook_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /webhooks/{webhook.id} (bot auth).
AMX_DEFINE_NATIVE_IMPL(DCC_GetWebhook, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetWebhook", params, "sss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(webhook_id, "DCC_GetWebhook", "webhook_id"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_GetWebhook", "GET",
		"/webhooks/" + webhook_id, "/webhooks/{id}", "", "", false,
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_ModifyWebhook(const webhook_id[],
//     const name[] = "", const avatar_data[] = "",
//     const channel_id[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /webhooks/{webhook.id} (bot auth). "" = unchanged;
// avatar_data "-" clears the avatar. At least one field required.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyWebhook, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyWebhook", params,
		"ss*ssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const avatar = amx_GetCppString(amx, params[3]);
	std::string const channel_id = amx_GetCppString(amx, params[4]);
	std::string const audit = amx_GetCppString(amx, params[5]);
	if (!ValidateSnowflake(webhook_id, "DCC_ModifyWebhook",
			"webhook_id")
		|| !ValidateWebhookName(name, true, "DCC_ModifyWebhook",
			"name")
		|| !ValidateAvatarData(avatar, true, "DCC_ModifyWebhook")
		|| !ValidateOptionalSnowflake(channel_id, "DCC_ModifyWebhook",
			"channel_id")
		|| !ValidateAuditReason(audit, "DCC_ModifyWebhook"))
		return 0;
	if (name.empty() && avatar.empty() && channel_id.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyWebhook: give at least one of name, "
			"avatar_data, channel_id");
		return 0;
	}

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (avatar == "-")
		payload["avatar"] = nullptr;
	else if (!avatar.empty())
		payload["avatar"] = avatar;
	if (!channel_id.empty())
		payload["channel_id"] = channel_id;
	return QueueWhRequest(amx, params, "DCC_ModifyWebhook", "PATCH",
		"/webhooks/" + webhook_id, "/webhooks/{id}",
		DumpJson(payload), audit, false,
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_DeleteWebhook(const webhook_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /webhooks/{webhook.id} (bot auth, 204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteWebhook, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteWebhook", params, "ssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const audit = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(webhook_id, "DCC_DeleteWebhook",
			"webhook_id")
		|| !ValidateAuditReason(audit, "DCC_DeleteWebhook"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_DeleteWebhook", "DELETE",
		"/webhooks/" + webhook_id, "/webhooks/{id}", "", audit, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Webhook CRUD (token auth, no bot Authorization header)
// ---------------------------------------------------------------------------

// native bool:DCC_GetWebhookWithToken(const webhook_id[],
//     const token[], const callback[] = "", const format[] = "",
//     {Float, _}:...);
// GET /webhooks/{webhook.id}/{webhook.token}.
AMX_DEFINE_NATIVE_IMPL(DCC_GetWebhookWithToken, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetWebhookWithToken", params,
		"s*ss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(webhook_id, "DCC_GetWebhookWithToken",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_GetWebhookWithToken"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_GetWebhookWithToken",
		"GET", WebhookTokenPath(webhook_id, token),
		kWebhookTokenLogPath, "", "", true,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_ModifyWebhookWithToken(const webhook_id[],
//     const token[], const name[] = "", const avatar_data[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /webhooks/{webhook.id}/{webhook.token}. "" = unchanged;
// avatar_data "-" clears the avatar. (Channel move / audit reason
// need the bot-auth DCC_ModifyWebhook.)
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyWebhookWithToken, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyWebhookWithToken", params,
		"s*s*ss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	std::string const avatar = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(webhook_id, "DCC_ModifyWebhookWithToken",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_ModifyWebhookWithToken")
		|| !ValidateWebhookName(name, true,
			"DCC_ModifyWebhookWithToken", "name")
		|| !ValidateAvatarData(avatar, true,
			"DCC_ModifyWebhookWithToken"))
		return 0;
	if (name.empty() && avatar.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyWebhookWithToken: give name and/or "
			"avatar_data");
		return 0;
	}

	json payload = json::object();
	if (!name.empty())
		payload["name"] = name;
	if (avatar == "-")
		payload["avatar"] = nullptr;
	else if (!avatar.empty())
		payload["avatar"] = avatar;
	return QueueWhRequest(amx, params, "DCC_ModifyWebhookWithToken",
		"PATCH", WebhookTokenPath(webhook_id, token),
		kWebhookTokenLogPath, DumpJson(payload), "", true,
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_DeleteWebhookWithToken(const webhook_id[],
//     const token[], const callback[] = "", const format[] = "",
//     {Float, _}:...);
// DELETE /webhooks/{webhook.id}/{webhook.token} (204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteWebhookWithToken, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteWebhookWithToken", params,
		"s*ss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(webhook_id, "DCC_DeleteWebhookWithToken",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_DeleteWebhookWithToken"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_DeleteWebhookWithToken",
		"DELETE", WebhookTokenPath(webhook_id, token),
		kWebhookTokenLogPath, "", "", true,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Execute (token auth)
// ---------------------------------------------------------------------------

// native bool:DCC_ExecuteWebhook(const webhook_id[],
//     const token[], const content[] = "",
//     const embeds_json[] = "", const components_json[] = "",
//     const username[] = "", const avatar_url[] = "",
//     bool:tts = false, const thread_id[] = "", bool:wait = false,
//     const allowed_mentions_json[] = "", flags = 0,
//     const thread_name[] = "", const applied_tags[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /webhooks/{webhook.id}/{webhook.token}?wait=&thread_id=.
// embeds_json/components_json are JSON arrays of objects;
// applied_tags is comma-separated forum tag ids (with
// thread_name). wait=true returns the created message object,
// otherwise 204 with an empty body. Components are sent with
// ?with_components=true automatically.
AMX_DEFINE_NATIVE_IMPL(DCC_ExecuteWebhook, 16)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ExecuteWebhook", params,
		"s*s**ssdsd*dssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	ExecuteFields fields;
	fields.content = amx_GetCppString(amx, params[3]);
	fields.username = amx_GetCppString(amx, params[6]);
	fields.avatar_url = amx_GetCppString(amx, params[7]);
	fields.tts = params[8] != 0;
	std::string const thread_id = amx_GetCppString(amx, params[9]);
	bool const wait = params[10] != 0;
	fields.flags = params[12];
	fields.thread_name = amx_GetCppString(amx, params[13]);

	if (!ValidateSnowflake(webhook_id, "DCC_ExecuteWebhook",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_ExecuteWebhook")
		|| !ValidateExecuteFields(fields,
			amx_GetCppString(amx, params[4]),
			amx_GetCppString(amx, params[5]),
			amx_GetCppString(amx, params[11]), thread_id,
			amx_GetCppString(amx, params[14]), false,
			"DCC_ExecuteWebhook"))
		return 0;

	return QueueWhRequest(amx, params, "DCC_ExecuteWebhook", "POST",
		ExecutePath(webhook_id, token, wait, thread_id,
			!fields.components.is_null(), ""),
		kWebhookTokenLogPath,
		DumpJson(BuildExecutePayload(fields, "")), "", true,
		amx_GetCppString(amx, params[15]),
		amx_GetCppString(amx, params[16]), 17);
}

// native bool:DCC_ExecuteWebhookWithFile(const webhook_id[],
//     const token[], const content[], const file_path[],
//     const filename[] = "", const content_type[] = "",
//     const username[] = "", const avatar_url[] = "",
//     bool:tts = false, const thread_id[] = "", bool:wait = false,
//     const embeds_json[] = "", const components_json[] = "",
//     const allowed_mentions_json[] = "", flags = 0,
//     const thread_name[] = "", const applied_tags[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Multipart form of DCC_ExecuteWebhook: payload_json + files[0].
// The file is read synchronously (25 MiB cap); a read failure is
// reported through the callback as status 0.
AMX_DEFINE_NATIVE_IMPL(DCC_ExecuteWebhookWithFile, 19)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ExecuteWebhookWithFile", params,
		"s*ssssssdsd***dssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	ExecuteFields fields;
	fields.content = amx_GetCppString(amx, params[3]);
	std::string const file_path = amx_GetCppString(amx, params[4]);
	std::string filename = amx_GetCppString(amx, params[5]);
	std::string content_type = amx_GetCppString(amx, params[6]);
	fields.username = amx_GetCppString(amx, params[7]);
	fields.avatar_url = amx_GetCppString(amx, params[8]);
	fields.tts = params[9] != 0;
	std::string const thread_id = amx_GetCppString(amx, params[10]);
	bool const wait = params[11] != 0;
	fields.flags = params[15];
	fields.thread_name = amx_GetCppString(amx, params[16]);
	std::string const cb_name = amx_GetCppString(amx, params[18]);
	std::string const cb_format = amx_GetCppString(amx, params[19]);

	if (!ValidateSnowflake(webhook_id, "DCC_ExecuteWebhookWithFile",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_ExecuteWebhookWithFile")
		|| !ValidateExecuteFields(fields,
			amx_GetCppString(amx, params[12]),
			amx_GetCppString(amx, params[13]),
			amx_GetCppString(amx, params[14]), thread_id,
			amx_GetCppString(amx, params[17]), true,
			"DCC_ExecuteWebhookWithFile"))
		return 0;
	if (file_path.empty() || HasControlChars(file_path))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ExecuteWebhookWithFile: invalid file path");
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
			"DCC_ExecuteWebhookWithFile: invalid filename '{}'",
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
			"DCC_ExecuteWebhookWithFile: invalid content type '{}'",
			content_type);
		return 0;
	}

	WhRestCallback_t cb;
	if (!PrepareWhCallback(amx, cb_name, cb_format, params, 20,
			"DCC_ExecuteWebhookWithFile", cb))
		return 0;

	std::string data;
	if (!ReadUploadFile(file_path, data, "DCC_ExecuteWebhookWithFile"))
	{
		if (cb_name.empty())
			return 0;
		return DispatchWhResult(cb, 0, std::string()) ? 1 : 0;
	}

	Http::MultipartPart part;
	part.name = "files[0]";
	part.filename = filename;
	part.content_type = std::move(content_type);
	part.data = std::move(data);
	std::vector<Http::MultipartPart> parts;
	parts.push_back(std::move(part));

	Http::RequestOptions options;
	options.skip_auth = true;
	Network::Get()->Http().RequestMultipart("POST",
		ExecutePath(webhook_id, token, wait, thread_id,
			!fields.components.is_null(), ""),
		DumpJson(BuildExecutePayload(fields, filename)),
		std::move(parts),
		MakeWhResponseCallback(cb, "POST", kWebhookTokenLogPath),
		std::move(options));
	return 1;
}

namespace
{
	// GitHub event name for the X-GitHub-Event header ("push",
	// "pull_request", ...). Discord's supported set is documented
	// on the webhook resource; the shape is validated here and
	// Discord judges unknown names.
	bool ValidateGitHubEventName(std::string const &event_name,
		const char *native_name)
	{
		bool ok = !event_name.empty() && event_name.size() <= 64;
		for (char const c : event_name)
		{
			ok = ok && ((c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9') || c == '_');
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid event_name '{}' (expected a GitHub "
				"event name like \"push\" or \"pull_request\")",
				native_name, utils::TruncateForLog(event_name, 64));
		}
		return ok;
	}

	// Slack-/GitHub-compatible execute: the body is the foreign
	// payload verbatim (must be a JSON object); Discord maps it
	// to a message. wait/thread_id are query parameters.
	// event_name non-empty (GitHub Ex only) is sent as the
	// X-GitHub-Event header Discord expects on GitHub deliveries.
	cell ExecuteCompatWebhook(AMX *amx, cell *params,
		const char *native_name, const char *suffix,
		const char *log_path, std::string const &webhook_id,
		std::string const &token, std::string const &body,
		std::string const &event_name, bool wait,
		std::string const &thread_id, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		if (!ValidateSnowflake(webhook_id, native_name, "webhook_id")
			|| !ValidateWebhookToken(token, native_name)
			|| !ValidateOptionalSnowflake(thread_id, native_name,
				"thread_id"))
			return 0;
		if (!event_name.empty()
			&& !ValidateGitHubEventName(event_name, native_name))
			return 0;
		if (body.empty() || body.size() > 512 * 1024)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: body_json must be a JSON object of at most "
				"512 KiB", native_name);
			return 0;
		}
		json const parsed = utils::ParseJsonSafe(body);
		if (parsed.is_discarded() || !parsed.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: body_json must be a JSON object", native_name);
			return 0;
		}
		std::vector<std::pair<std::string, std::string>> headers;
		if (!event_name.empty())
			headers.emplace_back("X-GitHub-Event", event_name);
		return QueueWhRequest(amx, params, native_name, "POST",
			ExecutePath(webhook_id, token, wait, thread_id, false,
				suffix),
			log_path, DumpJson(parsed), "", true, cb_name, cb_format,
			param_offset, std::move(headers));
	}
} // namespace

// native bool:DCC_ExecuteSlackWebhook(const webhook_id[],
//     const token[], const body_json[], bool:wait = false,
//     const thread_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /webhooks/{webhook.id}/{webhook.token}/slack with a
// Slack incoming-webhook payload ({"text": ...} etc.).
AMX_DEFINE_NATIVE_IMPL(DCC_ExecuteSlackWebhook, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ExecuteSlackWebhook", params,
		"s**dsss");
	return ExecuteCompatWebhook(amx, params, "DCC_ExecuteSlackWebhook",
		"/slack", "/webhooks/{id}/{token}/slack",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), std::string(),
		params[4] != 0, amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_ExecuteGitHubWebhook(const webhook_id[],
//     const token[], const body_json[], bool:wait = false,
//     const thread_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /webhooks/{webhook.id}/{webhook.token}/github with a
// GitHub webhook event payload. Note: this native sends no
// X-GitHub-Event header, so event types that need it may be
// rejected/ignored by Discord; prefer
// DCC_ExecuteGitHubWebhookEx with the event name.
AMX_DEFINE_NATIVE_IMPL(DCC_ExecuteGitHubWebhook, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ExecuteGitHubWebhook", params,
		"s**dsss");
	return ExecuteCompatWebhook(amx, params,
		"DCC_ExecuteGitHubWebhook", "/github",
		"/webhooks/{id}/{token}/github",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), std::string(),
		params[4] != 0, amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_ExecuteGitHubWebhookEx(const webhook_id[],
//     const token[], const body_json[], const event_name[],
//     bool:wait = false, const thread_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Same GitHub-compatible execute, with event_name sent as the
// X-GitHub-Event header exactly like a real GitHub delivery
// ("push", "pull_request", "issues", "release", ...; Discord
// documents the supported set).
AMX_DEFINE_NATIVE_IMPL(DCC_ExecuteGitHubWebhookEx, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ExecuteGitHubWebhookEx",
		params, "s**sdsss");
	return ExecuteCompatWebhook(amx, params,
		"DCC_ExecuteGitHubWebhookEx", "/github",
		"/webhooks/{id}/{token}/github",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), params[5] != 0,
		amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]),
		amx_GetCppString(amx, params[8]), 9);
}

// ---------------------------------------------------------------------------
// Webhook messages (token auth)
// ---------------------------------------------------------------------------

// native bool:DCC_GetWebhookMessage(const webhook_id[],
//     const token[], const message_id[],
//     const thread_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /webhooks/{id}/{token}/messages/{message.id}. Only messages
// sent by this webhook can be fetched this way.
AMX_DEFINE_NATIVE_IMPL(DCC_GetWebhookMessage, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetWebhookMessage", params,
		"s*ssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	std::string const message_id = amx_GetCppString(amx, params[3]);
	std::string const thread_id = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(webhook_id, "DCC_GetWebhookMessage",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_GetWebhookMessage")
		|| !ValidateSnowflake(message_id, "DCC_GetWebhookMessage",
			"message_id")
		|| !ValidateOptionalSnowflake(thread_id,
			"DCC_GetWebhookMessage", "thread_id"))
		return 0;
	std::string path = WebhookTokenPath(webhook_id, token)
		+ "/messages/" + message_id;
	if (!thread_id.empty())
		AppendQuery(path, "thread_id", thread_id);
	return QueueWhRequest(amx, params, "DCC_GetWebhookMessage",
		"GET", path, "/webhooks/{id}/{token}/messages/{id}", "", "",
		true, amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_EditWebhookMessage(const webhook_id[],
//     const token[], const message_id[],
//     const content[] = "", bool:clear_content = false,
//     const embeds_json[] = "", const components_json[] = "",
//     const allowed_mentions_json[] = "", flags = -1,
//     const thread_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /webhooks/{id}/{token}/messages/{message.id}. "" = leave
// unchanged (embeds/components "[]" clears them); clear_content
// sends content "" explicitly. flags -1 = unchanged, otherwise
// SUPPRESS_EMBEDS / IS_COMPONENTS_V2 only. At least one change
// is required.
AMX_DEFINE_NATIVE_IMPL(DCC_EditWebhookMessage, 12)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditWebhookMessage", params,
		"s*ssd***dsss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	std::string const message_id = amx_GetCppString(amx, params[3]);
	std::string const content = amx_GetCppString(amx, params[4]);
	bool const clear_content = params[5] != 0;
	cell const flags = params[9];
	std::string const thread_id = amx_GetCppString(amx, params[10]);

	json embeds;
	json components;
	json allowed_mentions;
	if (!ValidateSnowflake(webhook_id, "DCC_EditWebhookMessage",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_EditWebhookMessage")
		|| !ValidateSnowflake(message_id, "DCC_EditWebhookMessage",
			"message_id")
		|| !ValidateText(content, kMaxContentCodepoints, true,
			"DCC_EditWebhookMessage", "content")
		|| !ParseJsonObjectArray(amx_GetCppString(amx, params[6]),
			10, true, embeds, "DCC_EditWebhookMessage",
			"embeds_json")
		|| !ParseJsonObjectArray(amx_GetCppString(amx, params[7]),
			40, true, components, "DCC_EditWebhookMessage",
			"components_json")
		|| !ParseAllowedMentions(amx_GetCppString(amx, params[8]),
			allowed_mentions, "DCC_EditWebhookMessage")
		|| !ValidateOptionalSnowflake(thread_id,
			"DCC_EditWebhookMessage", "thread_id"))
		return 0;
	if (clear_content && !content.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditWebhookMessage: clear_content with non-empty "
			"content is contradictory");
		return 0;
	}
	if (flags != -1 && (flags < 0 || (flags & ~kEditFlagsMask) != 0))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditWebhookMessage: flags must be -1 (unchanged) or "
			"only DCC_MESSAGE_FLAG_SUPPRESS_EMBEDS / "
			"DCC_MESSAGE_FLAG_IS_COMPONENTS_V2");
		return 0;
	}
	bool const components_v2 = flags != -1
		&& (flags & kFlagComponentsV2) != 0;
	if (components_v2
		&& ((!content.empty() || clear_content)
			|| (!embeds.is_null() && !embeds.empty())))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditWebhookMessage: IS_COMPONENTS_V2 forbids "
			"content/embeds");
		return 0;
	}
	if (content.empty() && !clear_content && embeds.is_null()
		&& components.is_null() && allowed_mentions.is_null()
		&& flags == -1)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditWebhookMessage: nothing to change");
		return 0;
	}

	json payload = json::object();
	if (clear_content)
		payload["content"] = "";
	else if (!content.empty())
		payload["content"] = content;
	if (!embeds.is_null())
		payload["embeds"] = embeds;
	if (!components.is_null())
		payload["components"] = components;
	if (!allowed_mentions.is_null())
		payload["allowed_mentions"] = allowed_mentions;
	if (flags != -1)
		payload["flags"] = static_cast<int>(flags);

	std::string path = WebhookTokenPath(webhook_id, token)
		+ "/messages/" + message_id;
	if (!thread_id.empty())
		AppendQuery(path, "thread_id", thread_id);
	if (!components.is_null())
		AppendQuery(path, "with_components", "true");
	return QueueWhRequest(amx, params, "DCC_EditWebhookMessage",
		"PATCH", path, "/webhooks/{id}/{token}/messages/{id}",
		DumpJson(payload), "", true,
		amx_GetCppString(amx, params[11]),
		amx_GetCppString(amx, params[12]), 13);
}

// native bool:DCC_DeleteWebhookMessage(const webhook_id[],
//     const token[], const message_id[],
//     const thread_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /webhooks/{id}/{token}/messages/{message.id} (204).
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteWebhookMessage, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteWebhookMessage", params,
		"s*ssss");
	std::string const webhook_id = amx_GetCppString(amx, params[1]);
	std::string const token = amx_GetCppString(amx, params[2]);
	std::string const message_id = amx_GetCppString(amx, params[3]);
	std::string const thread_id = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(webhook_id, "DCC_DeleteWebhookMessage",
			"webhook_id")
		|| !ValidateWebhookToken(token, "DCC_DeleteWebhookMessage")
		|| !ValidateSnowflake(message_id, "DCC_DeleteWebhookMessage",
			"message_id")
		|| !ValidateOptionalSnowflake(thread_id,
			"DCC_DeleteWebhookMessage", "thread_id"))
		return 0;
	std::string path = WebhookTokenPath(webhook_id, token)
		+ "/messages/" + message_id;
	if (!thread_id.empty())
		AppendQuery(path, "thread_id", thread_id);
	return QueueWhRequest(amx, params, "DCC_DeleteWebhookMessage",
		"DELETE", path, "/webhooks/{id}/{token}/messages/{id}", "",
		"", true, amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// ---------------------------------------------------------------------------
// Invite (bot auth). Create/list: DCC_CreateChannelInvite /
// DCC_GetChannelInvites (channel domain), DCC_FetchGuildInvites
// (guild domain).
// ---------------------------------------------------------------------------

// native bool:DCC_GetInvite(const code[],
//     bool:with_counts = false, bool:with_expiration = false,
//     const scheduled_event_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /invites/{invite.code}. with_counts adds approximate member
// counts; scheduled_event_id embeds that guild scheduled event.
// (Current Discord docs no longer list with_expiration --
// expires_at is always in the object -- it is still sent when
// requested, which Discord ignores if unsupported.)
AMX_DEFINE_NATIVE_IMPL(DCC_GetInvite, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInvite", params, "*ddsss");
	std::string const code = amx_GetCppString(amx, params[1]);
	bool const with_counts = params[2] != 0;
	bool const with_expiration = params[3] != 0;
	std::string const event_id = amx_GetCppString(amx, params[4]);
	if (!ValidateInviteCode(code, "DCC_GetInvite")
		|| !ValidateOptionalSnowflake(event_id, "DCC_GetInvite",
			"scheduled_event_id"))
		return 0;
	std::string path = InvitePath(code);
	if (with_counts)
		AppendQuery(path, "with_counts", "true");
	if (with_expiration)
		AppendQuery(path, "with_expiration", "true");
	if (!event_id.empty())
		AppendQuery(path, "guild_scheduled_event_id", event_id);
	return QueueWhRequest(amx, params, "DCC_GetInvite", "GET", path,
		kInviteLogPath, "", "", false,
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_DeleteInvite(const code[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /invites/{invite.code}; body is the deleted invite.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteInvite, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteInvite", params, "*sss");
	std::string const code = amx_GetCppString(amx, params[1]);
	std::string const audit = amx_GetCppString(amx, params[2]);
	if (!ValidateInviteCode(code, "DCC_DeleteInvite")
		|| !ValidateAuditReason(audit, "DCC_DeleteInvite"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_DeleteInvite", "DELETE",
		InvitePath(code), kInviteLogPath, "", audit, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_GetInviteTargetUsers(const code[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /invites/{invite.code}/target-users. NOTE: the response
// body is CSV text ("user_id" header, one id per line), not
// JSON. Requires inviter / MANAGE_GUILD / VIEW_AUDIT_LOG.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInviteTargetUsers, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInviteTargetUsers", params,
		"*ss");
	std::string const code = amx_GetCppString(amx, params[1]);
	if (!ValidateInviteCode(code, "DCC_GetInviteTargetUsers"))
		return 0;
	return QueueWhRequest(amx, params, "DCC_GetInviteTargetUsers",
		"GET", InvitePath(code) + "/target-users",
		"/invites/{code}/target-users", "", "", false,
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_UpdateInviteTargetUsers(const code[],
//     const user_ids[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /invites/{invite.code}/target-users with a multipart
// target_users_file CSV built from the comma-separated user_ids
// ("" clears the list; max 10000 ids here). REPLACES the whole
// list and is processed asynchronously by Discord: poll
// DCC_GetInviteTargetUsersJobStatus. For in-place edits use the
// Add/Remove/Bulk natives instead.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateInviteTargetUsers, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UpdateInviteTargetUsers",
		params, "*sss");
	std::string const code = amx_GetCppString(amx, params[1]);
	std::vector<std::string> user_ids;
	if (!ValidateInviteCode(code, "DCC_UpdateInviteTargetUsers")
		|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[2]), 0,
			10000, user_ids, "DCC_UpdateInviteTargetUsers",
			"user_ids"))
		return 0;

	WhRestCallback_t cb;
	if (!PrepareWhCallback(amx, amx_GetCppString(amx, params[3]),
			amx_GetCppString(amx, params[4]), params, 5,
			"DCC_UpdateInviteTargetUsers", cb))
		return 0;

	std::string csv = "user_id\n";
	for (auto const &id : user_ids)
	{
		csv += id;
		csv += '\n';
	}
	Http::MultipartPart part;
	part.name = "target_users_file";
	part.filename = "target_users.csv";
	part.content_type = "text/csv";
	part.data = std::move(csv);
	std::vector<Http::MultipartPart> parts;
	parts.push_back(std::move(part));

	Network::Get()->Http().RequestMultipart("PUT",
		InvitePath(code) + "/target-users", "", std::move(parts),
		MakeWhResponseCallback(cb, "PUT",
			"/invites/{code}/target-users"),
		Http::RequestOptions());
	return 1;
}

namespace
{
	// PUT/DELETE /invites/{code}/target-users/{user.id} (204).
	cell InviteTargetUserSingle(AMX *amx, cell *params,
		const char *native_name, const char *method)
	{
		std::string const code = amx_GetCppString(amx, params[1]);
		std::string const user_id = amx_GetCppString(amx, params[2]);
		if (!ValidateInviteCode(code, native_name)
			|| !ValidateSnowflake(user_id, native_name, "user_id"))
			return 0;
		return QueueWhRequest(amx, params, native_name, method,
			InvitePath(code) + "/target-users/" + user_id,
			"/invites/{code}/target-users/{id}", "", "", false,
			amx_GetCppString(amx, params[3]),
			amx_GetCppString(amx, params[4]), 5);
	}

	// POST /invites/{code}/target-users/bulk-add|bulk-delete
	// with {"user_ids":[...]} (1-1000 ids, 204 on success).
	cell InviteTargetUsersBulk(AMX *amx, cell *params,
		const char *native_name, const char *suffix)
	{
		std::string const code = amx_GetCppString(amx, params[1]);
		std::vector<std::string> user_ids;
		if (!ValidateInviteCode(code, native_name)
			|| !ParseSnowflakeCsv(amx_GetCppString(amx, params[2]),
				1, 1000, user_ids, native_name, "user_ids"))
			return 0;
		json payload = json::object();
		payload["user_ids"] = user_ids;
		return QueueWhRequest(amx, params, native_name, "POST",
			InvitePath(code) + suffix,
			std::string("/invites/{code}") + suffix,
			DumpJson(payload), "", false,
			amx_GetCppString(amx, params[3]),
			amx_GetCppString(amx, params[4]), 5);
	}
} // namespace

// native bool:DCC_AddInviteTargetUser(const code[],
//     const user_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /invites/{invite.code}/target-users/{user.id} (204).
AMX_DEFINE_NATIVE_IMPL(DCC_AddInviteTargetUser, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddInviteTargetUser", params,
		"*sss");
	return InviteTargetUserSingle(amx, params,
		"DCC_AddInviteTargetUser", "PUT");
}

// native bool:DCC_RemoveInviteTargetUser(const code[],
//     const user_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /invites/{invite.code}/target-users/{user.id} (204).
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveInviteTargetUser, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveInviteTargetUser", params,
		"*sss");
	return InviteTargetUserSingle(amx, params,
		"DCC_RemoveInviteTargetUser", "DELETE");
}

// native bool:DCC_BulkAddInviteTargetUsers(const code[],
//     const user_ids[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /invites/{invite.code}/target-users/bulk-add.
// user_ids is comma-separated, 1-1000 ids (204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_BulkAddInviteTargetUsers, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkAddInviteTargetUsers",
		params, "*sss");
	return InviteTargetUsersBulk(amx, params,
		"DCC_BulkAddInviteTargetUsers", "/target-users/bulk-add");
}

// native bool:DCC_BulkDeleteInviteTargetUsers(const code[],
//     const user_ids[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /invites/{invite.code}/target-users/bulk-delete.
// user_ids is comma-separated, 1-1000 ids (204 on success).
AMX_DEFINE_NATIVE_IMPL(DCC_BulkDeleteInviteTargetUsers, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkDeleteInviteTargetUsers",
		params, "*sss");
	return InviteTargetUsersBulk(amx, params,
		"DCC_BulkDeleteInviteTargetUsers",
		"/target-users/bulk-delete");
}

// native bool:DCC_GetInviteTargetUsersJobStatus(const code[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /invites/{invite.code}/target-users/job-status. Body:
// {status,total_users,processed_users,error_message?} with
// status 0=UNSPECIFIED 1=PROCESSING 2=COMPLETED 3=FAILED.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInviteTargetUsersJobStatus, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInviteTargetUsersJobStatus",
		params, "*ss");
	std::string const code = amx_GetCppString(amx, params[1]);
	if (!ValidateInviteCode(code,
			"DCC_GetInviteTargetUsersJobStatus"))
		return 0;
	return QueueWhRequest(amx, params,
		"DCC_GetInviteTargetUsersJobStatus", "GET",
		InvitePath(code) + "/target-users/job-status",
		"/invites/{code}/target-users/job-status", "", "", false,
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

const AMX_NATIVE_INFO webhook_native_list[] = {
	AMX_DEFINE_NATIVE(DCC_CreateChannelWebhook)
	AMX_DEFINE_NATIVE(DCC_GetChannelWebhooks)
	AMX_DEFINE_NATIVE(DCC_GetGuildWebhooks)
	AMX_DEFINE_NATIVE(DCC_GetWebhook)
	AMX_DEFINE_NATIVE(DCC_ModifyWebhook)
	AMX_DEFINE_NATIVE(DCC_DeleteWebhook)
	AMX_DEFINE_NATIVE(DCC_GetWebhookWithToken)
	AMX_DEFINE_NATIVE(DCC_ModifyWebhookWithToken)
	AMX_DEFINE_NATIVE(DCC_DeleteWebhookWithToken)
	AMX_DEFINE_NATIVE(DCC_ExecuteWebhook)
	AMX_DEFINE_NATIVE(DCC_ExecuteWebhookWithFile)
	AMX_DEFINE_NATIVE(DCC_ExecuteSlackWebhook)
	AMX_DEFINE_NATIVE(DCC_ExecuteGitHubWebhook)
	AMX_DEFINE_NATIVE(DCC_ExecuteGitHubWebhookEx)
	AMX_DEFINE_NATIVE(DCC_GetWebhookMessage)
	AMX_DEFINE_NATIVE(DCC_EditWebhookMessage)
	AMX_DEFINE_NATIVE(DCC_DeleteWebhookMessage)
	AMX_DEFINE_NATIVE(DCC_GetInvite)
	AMX_DEFINE_NATIVE(DCC_DeleteInvite)
	AMX_DEFINE_NATIVE(DCC_GetInviteTargetUsers)
	AMX_DEFINE_NATIVE(DCC_UpdateInviteTargetUsers)
	AMX_DEFINE_NATIVE(DCC_AddInviteTargetUser)
	AMX_DEFINE_NATIVE(DCC_RemoveInviteTargetUser)
	AMX_DEFINE_NATIVE(DCC_BulkAddInviteTargetUsers)
	AMX_DEFINE_NATIVE(DCC_BulkDeleteInviteTargetUsers)
	AMX_DEFINE_NATIVE(DCC_GetInviteTargetUsersJobStatus)
	{nullptr, nullptr}
};
