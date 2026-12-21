// Wave-C3 application-domain natives: application identities,
// role-connections metadata, GET /oauth2/applications/@me, the
// event-webhooks fields of PATCH /applications/@me, and gateway
// REST (GET /gateway, GET /gateway/bot). See
// natives_application.hpp for the callback/return conventions
// and src/inc/application.inc.txt for the Pawn declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest in natives.cpp (via natives_automod.cpp).
// It is duplicated here in miniature because that implementation
// lives in an anonymous namespace; behaviour (validation,
// 64 KiB body cap, 'r' rejection, main-thread delivery,
// exactly-once) is kept identical on purpose.
//
// Credential/PII hygiene: provider_issued_user_id and provider_id
// are external account identifiers. They are URL-encoded into
// the path/query, censored ('*') in the DEBUG native-call log,
// never echoed in validation errors, and Http templates them
// out of its RouteKey, so they do not reach any log line.

#include "natives_application.hpp"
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
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;
	// Identity profile: Discord caps the serialized `data`
	// object at 10 KB and username at 1024 characters.
	constexpr std::size_t kMaxProfileDataJson = 16 * 1024;
	constexpr std::size_t kMaxProfileDataSerialized = 10 * 1024;
	constexpr std::size_t kMaxMetadataJson = 16 * 1024;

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
	struct AppUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct AppRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<AppUserArg> args;
	};
	using AppRestCallback_t = std::shared_ptr<AppRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget); returns false only when a
	// named callback is invalid.
	bool PrepareAppCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, AppRestCallback_t &out)
	{
		out = std::make_shared<AppRestCallback>();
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
			AppUserArg arg;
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
				arg.kind = AppUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = AppUserArg::Kind::String;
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
				arg.kind = AppUserArg::Kind::Array;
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
	void DeliverAppCallback(AppRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping application REST callback '{}' for unloaded "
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
				case AppUserArg::Kind::Cell:
					cells += 1;
					break;
				case AppUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case AppUserArg::Kind::Array:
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
						"application REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"application REST callback '{}': response body truncated "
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
			case AppUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case AppUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case AppUserArg::Kind::Array:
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
					"application REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	bool DispatchAppResult(AppRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		bool const queued = PawnDispatcher::Get()->Dispatch(
			[cb, status, body = std::move(body)]() mutable {
				DeliverAppCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"application REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}

	Http::ResponseCb_t MakeAppResponseCallback(AppRestCallback_t cb,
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
							"application REST {} {} failed: status {}",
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
					"application REST {} {}: response body truncated from "
					"{} to {} bytes for callback '{}'",
					method, path, body.size(), kMaxResponseBody, cb->name);
			}
			DispatchAppResult(cb, response.status, std::move(body));
		};
	}

	// Prepare the callback and queue a JSON request. Arguments
	// must already be validated by the caller.
	cell QueueAppRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string body,
		std::string audit_reason, std::string const &cb_name,
		std::string const &cb_format, cell param_offset,
		bool skip_auth = false)
	{
		AppRestCallback_t cb;
		if (!PrepareAppCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		options.skip_auth = skip_auth;
		Network::Get()->Http().Request(method, path, body,
			MakeAppResponseCallback(cb, method, path), std::move(options));
		return 1;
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
		AppRestCallback_t cb;
		if (!PrepareAppCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, cb))
			return 0;
		return DispatchAppResult(cb, 0, std::string()) ? 1 : 0;
	}

	// ------------------------------------------------------------------
	// Input validation. Every failure logs through LogNative and
	// makes the native return 0 without sending anything.
	// External identifiers are never echoed in log lines.
	// ------------------------------------------------------------------
	bool ValidateSnowflake(std::string const &value,
		const char *native_name, const char *what)
	{
		if (utils::IsValidSnowflake(value))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: invalid {} '{}' (expected a snowflake id string)",
			native_name, what, utils::TruncateForLog(value, 64));
		return false;
	}

	// Strict UTF-8 check + codepoint count (Discord limits text
	// fields by characters, not bytes). Same implementation as
	// natives_automod.cpp.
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

	bool ValidateText(std::string const &text,
		std::size_t max_codepoints, bool allow_empty,
		const char *native_name, const char *what)
	{
		std::size_t count = 0;
		if (!Utf8Codepoints(text, count) || HasControlChars(text))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is not valid UTF-8 or contains control "
				"characters", native_name, what);
			return false;
		}
		if ((!allow_empty && count == 0) || count > max_codepoints)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be {}between 1 and {} characters, "
				"got {}", native_name, what,
				allow_empty ? "empty or " : "", max_codepoints,
				count);
			return false;
		}
		return true;
	}

	// provider_type is a Discord-defined string enum ("NONE",
	// "STEAM", ...). The set grows over time, so only the shape
	// is validated locally; Discord judges the value.
	bool ValidateProviderType(std::string const &value,
		const char *native_name)
	{
		bool ok = !value.empty() && value.size() <= 64;
		for (char const c : value)
		{
			ok = ok && ((c >= 'A' && c <= 'Z')
				|| (c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9') || c == '_' || c == '-');
		}
		if (!ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid provider_type (expected 1-64 "
				"characters of [A-Za-z0-9_-], e.g. \"NONE\")",
				native_name);
		}
		return ok;
	}

	// External account id (provider_issued_user_id / provider_id):
	// opaque string from the caller's own system. Bounded and
	// control-free; URL-encoded by the caller before it enters
	// a path/query, and never logged.
	bool ValidateExternalId(std::string const &value, bool optional,
		const char *native_name, const char *what)
	{
		if (optional && value.empty())
			return true;
		if (!value.empty() && value.size() <= 256
			&& !HasControlChars(value))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: invalid {} (expected {}1-256 characters without "
			"control characters)", native_name, what,
			optional ? "empty or " : "");
		return false;
	}

	// https URL for event_webhooks_url (same rule as the automod
	// application URLs).
	bool ValidateHttpsUrl(std::string const &url,
		const char *native_name, const char *what)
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

	std::string DumpJson(json const &data)
	{
		std::string out;
		utils::TryDumpJson(data, out);
		return out;
	}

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

	// Resolve an application_id argument: "" means this bot's
	// application (learned at READY). Same contract as the
	// automod/emoji domains.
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

	// Shared tail for natives addressed under a resolved
	// application id: `path` is built by the caller once the id
	// is known, so this takes a builder instead of a string.
	template <typename PathBuilder>
	cell QueueResolvedAppRequest(AMX *amx, cell *params,
		const char *native_name, std::string const &given_app_id,
		std::string const &method, PathBuilder &&build_path,
		std::string const &body, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		std::string application_id;
		bool invalid = false;
		if (!ResolveApplicationId(given_app_id, application_id,
				invalid, native_name))
		{
			if (invalid)
				return 0;
			return DeliverLocalFailure(amx, params, native_name,
				cb_name, cb_format, param_offset);
		}
		return QueueAppRequest(amx, params, native_name, method,
			build_path(application_id), body, "", cb_name,
			cb_format, param_offset);
	}
} // namespace

// ---------------------------------------------------------------------------
// Application identities
// ---------------------------------------------------------------------------

// native bool:DCC_FetchApplicationIdentitiesByExternalId(
//     const provider_type[], const provider_issued_user_id[],
//     const provider_id[] = "", const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /applications/{id}/application-identities/{provider_type}/
// {provider_issued_user_id}[?provider_id=...]. Body is a wrapped
// list ({"identities":[...]}) of identity objects (no profile
// data); use it to resolve the Discord user_id for an external
// account. Bot token; the matched user must have granted
// application_identities.write.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationIdentitiesByExternalId, 6)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchApplicationIdentitiesByExternalId", params,
		"s**sss");
	std::string const provider_type =
		amx_GetCppString(amx, params[1]);
	std::string const provider_issued_user_id =
		amx_GetCppString(amx, params[2]);
	std::string const provider_id = amx_GetCppString(amx, params[3]);
	if (!ValidateProviderType(provider_type,
			"DCC_FetchApplicationIdentitiesByExternalId")
		|| !ValidateExternalId(provider_issued_user_id, false,
			"DCC_FetchApplicationIdentitiesByExternalId",
			"provider_issued_user_id")
		|| !ValidateExternalId(provider_id, true,
			"DCC_FetchApplicationIdentitiesByExternalId",
			"provider_id"))
		return 0;
	return QueueResolvedAppRequest(amx, params,
		"DCC_FetchApplicationIdentitiesByExternalId",
		amx_GetCppString(amx, params[4]), "GET",
		[&](std::string const &application_id) {
			std::string path = "/applications/" + application_id
				+ "/application-identities/"
				+ utils::UrlEncodePathSegment(provider_type) + "/"
				+ utils::UrlEncodePathSegment(
					provider_issued_user_id);
			if (!provider_id.empty())
				path += "?provider_id="
					+ utils::UrlEncodeQueryValue(provider_id);
			return path;
		},
		"", amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_FetchApplicationIdentityProfile(
//     const user_id[], const provider_issued_user_id[],
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /applications/{id}/users/{user_id}/identities/
// {provider_issued_user_id}/profile. Body is the profile object
// ({username, metadata, data}). Bot token; target user must
// have granted application_identities.write.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationIdentityProfile, 5)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchApplicationIdentityProfile", params, "s*sss");
	std::string const user_id = amx_GetCppString(amx, params[1]);
	std::string const provider_issued_user_id =
		amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(user_id,
			"DCC_FetchApplicationIdentityProfile", "user_id")
		|| !ValidateExternalId(provider_issued_user_id, false,
			"DCC_FetchApplicationIdentityProfile",
			"provider_issued_user_id"))
		return 0;
	return QueueResolvedAppRequest(amx, params,
		"DCC_FetchApplicationIdentityProfile",
		amx_GetCppString(amx, params[3]), "GET",
		[&](std::string const &application_id) {
			return "/applications/" + application_id + "/users/"
				+ user_id + "/identities/"
				+ utils::UrlEncodePathSegment(
					provider_issued_user_id)
				+ "/profile";
		},
		"", amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_UpdateApplicationIdentityProfile(
//     const user_id[], const provider_issued_user_id[],
//     const username[] = "", const data_json[] = "",
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH the same profile route. username "" leaves it unchanged
// ("-" clears it to null, max 1024 chars). data_json is the
// profile data object ({"primary":{...},"dynamic":[...]}); it
// REPLACES the stored data wholesale, "null" clears it, ""
// leaves it untouched. Serialized data must be <= 10 KB.
// First successful write answers 201 and creates a profile-only
// identity (provider type NONE); later writes answer 204.
// At least one of username/data_json must be given.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateApplicationIdentityProfile, 7)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_UpdateApplicationIdentityProfile", params, "s**ssss");
	std::string const user_id = amx_GetCppString(amx, params[1]);
	std::string const provider_issued_user_id =
		amx_GetCppString(amx, params[2]);
	std::string const username = amx_GetCppString(amx, params[3]);
	std::string const data_json = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(user_id,
			"DCC_UpdateApplicationIdentityProfile", "user_id")
		|| !ValidateExternalId(provider_issued_user_id, false,
			"DCC_UpdateApplicationIdentityProfile",
			"provider_issued_user_id"))
		return 0;
	if (!username.empty() && username != "-"
		&& !ValidateText(username, 1024, false,
			"DCC_UpdateApplicationIdentityProfile", "username"))
		return 0;

	json payload = json::object();
	if (username == "-")
		payload["username"] = nullptr;
	else if (!username.empty())
		payload["username"] = username;
	if (data_json == "null")
	{
		payload["data"] = nullptr;
	}
	else if (!data_json.empty())
	{
		json data;
		if (!ParseJsonArg(data_json, kMaxProfileDataJson, data,
				"DCC_UpdateApplicationIdentityProfile",
				"data_json")
			|| !data.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_UpdateApplicationIdentityProfile: "
				"data_json must be a JSON object "
				"({\"primary\":{...},\"dynamic\":[...]})");
			return 0;
		}
		if (DumpJson(data).size() > kMaxProfileDataSerialized)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_UpdateApplicationIdentityProfile: "
				"serialized data exceeds Discord's 10 KB limit");
			return 0;
		}
		payload["data"] = data;
	}
	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_UpdateApplicationIdentityProfile: nothing to "
			"update (give username and/or data_json)");
		return 0;
	}
	return QueueResolvedAppRequest(amx, params,
		"DCC_UpdateApplicationIdentityProfile",
		amx_GetCppString(amx, params[5]), "PATCH",
		[&](std::string const &application_id) {
			return "/applications/" + application_id + "/users/"
				+ user_id + "/identities/"
				+ utils::UrlEncodePathSegment(
					provider_issued_user_id)
				+ "/profile";
		},
		DumpJson(payload), amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// native bool:DCC_FetchUserApplicationIdentities(
//     const user_id[], const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /users/{user_id}/application-identities/{application_id}.
// Body is a wrapped list ({"identities":[...]}) of the user's
// identity objects for this application (no profile data).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchUserApplicationIdentities, 4)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchUserApplicationIdentities", params, "ssss");
	std::string const user_id = amx_GetCppString(amx, params[1]);
	if (!ValidateSnowflake(user_id,
			"DCC_FetchUserApplicationIdentities", "user_id"))
		return 0;
	return QueueResolvedAppRequest(amx, params,
		"DCC_FetchUserApplicationIdentities",
		amx_GetCppString(amx, params[2]), "GET",
		[&](std::string const &application_id) {
			return "/users/" + user_id
				+ "/application-identities/" + application_id;
		},
		"", amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_DeleteApplicationIdentity(const user_id[],
//     const provider_type[], const provider_issued_user_id[],
//     const provider_id[] = "", const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /users/{user_id}/application-identities/{application_id}/
// {provider_type}/{provider_issued_user_id}/delete (204).
// Deletes the identity and its profile data. Discord blocks
// deleting the user's last account-linking identity;
// profile-only NONE identities can be deleted.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteApplicationIdentity, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteApplicationIdentity",
		params, "ss**sss");
	std::string const user_id = amx_GetCppString(amx, params[1]);
	std::string const provider_type =
		amx_GetCppString(amx, params[2]);
	std::string const provider_issued_user_id =
		amx_GetCppString(amx, params[3]);
	std::string const provider_id = amx_GetCppString(amx, params[4]);
	if (!ValidateSnowflake(user_id, "DCC_DeleteApplicationIdentity",
			"user_id")
		|| !ValidateProviderType(provider_type,
			"DCC_DeleteApplicationIdentity")
		|| !ValidateExternalId(provider_issued_user_id, false,
			"DCC_DeleteApplicationIdentity",
			"provider_issued_user_id")
		|| !ValidateExternalId(provider_id, true,
			"DCC_DeleteApplicationIdentity", "provider_id"))
		return 0;
	json payload = json::object();
	if (!provider_id.empty())
		payload["provider_id"] = provider_id;
	return QueueResolvedAppRequest(amx, params,
		"DCC_DeleteApplicationIdentity",
		amx_GetCppString(amx, params[5]), "POST",
		[&](std::string const &application_id) {
			return "/users/" + user_id
				+ "/application-identities/" + application_id
				+ "/"
				+ utils::UrlEncodePathSegment(provider_type) + "/"
				+ utils::UrlEncodePathSegment(
					provider_issued_user_id)
				+ "/delete";
		},
		DumpJson(payload), amx_GetCppString(amx, params[6]),
		amx_GetCppString(amx, params[7]), 8);
}

// ---------------------------------------------------------------------------
// Role-connections metadata (linked roles schema)
// ---------------------------------------------------------------------------

namespace
{
	// One metadata record: {type 1-8, key [a-z0-9_]{1,50},
	// name 1-100, description 1-200, optional
	// name_localizations / description_localizations objects
	// of locale -> string}. Unknown keys are rejected so a
	// typo cannot silently drop a field Discord requires.
	bool ValidateRoleConnectionMetadataRecord(json const &record,
		const char *native_name)
	{
		if (!record.is_object())
			return false;
		for (auto it = record.begin(); it != record.end(); ++it)
		{
			std::string const &key = it.key();
			if (key != "type" && key != "key" && key != "name"
				&& key != "description"
				&& key != "name_localizations"
				&& key != "description_localizations")
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: unknown metadata record key '{}'",
					native_name, key);
				return false;
			}
		}
		auto const type_it = record.find("type");
		if (type_it == record.end()
			|| !type_it->is_number_integer()
			|| type_it->get<std::int64_t>() < 1
			|| type_it->get<std::int64_t>() > 8)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: metadata type must be an integer 1-8 "
				"(DCC_ROLE_CONNECTION_METADATA_*)", native_name);
			return false;
		}
		std::string key;
		if (!utils::TryGetJsonString(record, "key", key)
			|| key.empty() || key.size() > 50)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: metadata key must be 1-50 characters of "
				"[a-z0-9_]", native_name);
			return false;
		}
		for (char const c : key)
		{
			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
					|| c == '_'))
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: metadata key must be 1-50 characters "
					"of [a-z0-9_]", native_name);
				return false;
			}
		}
		std::string name;
		std::string description;
		if (!utils::TryGetJsonString(record, "name", name)
			|| !ValidateText(name, 100, false, native_name,
				"metadata name")
			|| !utils::TryGetJsonString(record, "description",
				description)
			|| !ValidateText(description, 200, false, native_name,
				"metadata description"))
			return false;
		for (const char *loc_key :
			{"name_localizations", "description_localizations"})
		{
			auto const loc_it = record.find(loc_key);
			if (loc_it == record.end() || loc_it->is_null())
				continue;
			if (!loc_it->is_object())
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"{}: {} must be an object of locale -> string",
					native_name, loc_key);
				return false;
			}
			for (auto entry = loc_it->begin();
				entry != loc_it->end(); ++entry)
			{
				if (!entry.value().is_string()
					|| entry.value().get<std::string>().size()
						> 200)
				{
					Logger::Get()->LogNative(
						samplog_LogLevel::ERROR,
						"{}: {} values must be strings of at "
						"most 200 characters", native_name,
						loc_key);
					return false;
				}
			}
		}
		return true;
	}
} // namespace

// native bool:DCC_FetchApplicationRoleConnectionMetadata(
//     const application_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /applications/{id}/role-connections/metadata; body is a
// JSON array of metadata records (max 5).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationRoleConnectionMetadata, 3)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchApplicationRoleConnectionMetadata", params, "sss");
	return QueueResolvedAppRequest(amx, params,
		"DCC_FetchApplicationRoleConnectionMetadata",
		amx_GetCppString(amx, params[1]), "GET",
		[](std::string const &application_id) {
			return "/applications/" + application_id
				+ "/role-connections/metadata";
		},
		"", amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_UpdateApplicationRoleConnectionMetadata(
//     const metadata_json[], const application_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT the same route; metadata_json is a JSON array of at most
// 5 records {"type":7,"key":"verified","name":"Verified",
// "description":"..."} and REPLACES the whole schema ("[]"
// clears it). Body is the updated array.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateApplicationRoleConnectionMetadata, 4)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_UpdateApplicationRoleConnectionMetadata", params,
		"ssss");
	json metadata;
	if (!ParseJsonArg(amx_GetCppString(amx, params[1]),
			kMaxMetadataJson, metadata,
			"DCC_UpdateApplicationRoleConnectionMetadata",
			"metadata_json")
		|| !metadata.is_array() || metadata.size() > 5)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_UpdateApplicationRoleConnectionMetadata: "
			"metadata_json must be a JSON array of at most 5 "
			"metadata records");
		return 0;
	}
	std::vector<std::string> seen_keys;
	for (auto const &record : metadata)
	{
		if (!ValidateRoleConnectionMetadataRecord(record,
				"DCC_UpdateApplicationRoleConnectionMetadata"))
			return 0;
		std::string key;
		utils::TryGetJsonString(record, "key", key);
		for (auto const &seen : seen_keys)
		{
			if (seen == key)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_UpdateApplicationRoleConnection"
					"Metadata: duplicate metadata key '{}'",
					key);
				return 0;
			}
		}
		seen_keys.push_back(key);
	}
	return QueueResolvedAppRequest(amx, params,
		"DCC_UpdateApplicationRoleConnectionMetadata",
		amx_GetCppString(amx, params[2]), "PUT",
		[](std::string const &application_id) {
			return "/applications/" + application_id
				+ "/role-connections/metadata";
		},
		DumpJson(metadata), amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Current application: OAuth2 view + event webhooks
// ---------------------------------------------------------------------------

// native bool:DCC_FetchOAuth2CurrentApplication(
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /oauth2/applications/@me with the bot token; body is the
// application object (the OAuth2-flavoured view the plugin
// already reads internally at READY to learn its application
// id). For the full editable object use
// DCC_FetchCurrentApplication.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchOAuth2CurrentApplication, 2)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchOAuth2CurrentApplication", params, "ss");
	return QueueAppRequest(amx, params,
		"DCC_FetchOAuth2CurrentApplication", "GET",
		"/oauth2/applications/@me", "", "",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3);
}

// native bool:DCC_ModifyCurrentApplicationEventWebhooks(
//     const event_webhooks_url[] = "",
//     event_webhooks_status = -1,
//     const event_webhooks_types[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /applications/@me, event-webhooks fields only (the
// other fields stay on DCC_ModifyCurrentApplication). "" / -1
// = unchanged; url "-" clears to null; status is
// DCC_EVENT_WEBHOOKS_DISABLED (1) or _ENABLED (2) (3,
// disabled-by-Discord, is read-only state); types is a
// comma-separated list of webhook event type names
// ("APPLICATION_AUTHORIZED,ENTITLEMENT_CREATE", "-" clears).
// Discord PINGs a newly set URL and expects a 204 reply, so the
// endpoint must be live before enabling. At least one field
// must be given. Body is the updated application object.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyCurrentApplicationEventWebhooks, 5)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_ModifyCurrentApplicationEventWebhooks", params,
		"sdsss");
	std::string const url = amx_GetCppString(amx, params[1]);
	cell const status = params[2];
	std::string const types_text = amx_GetCppString(amx, params[3]);

	if (!url.empty() && url != "-"
		&& !ValidateHttpsUrl(url,
			"DCC_ModifyCurrentApplicationEventWebhooks",
			"event_webhooks_url"))
		return 0;
	if (status != -1 && status != 1 && status != 2)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyCurrentApplicationEventWebhooks: "
			"event_webhooks_status must be -1 (unchanged), "
			"DCC_EVENT_WEBHOOKS_DISABLED (1) or "
			"DCC_EVENT_WEBHOOKS_ENABLED (2), got {}", status);
		return 0;
	}

	json payload = json::object();
	if (url == "-")
		payload["event_webhooks_url"] = nullptr;
	else if (!url.empty())
		payload["event_webhooks_url"] = url;
	if (status != -1)
		payload["event_webhooks_status"] = static_cast<int>(status);
	if (types_text == "-")
	{
		payload["event_webhooks_types"] = json::array();
	}
	else if (!types_text.empty())
	{
		json types = json::array();
		std::size_t start = 0;
		while (start <= types_text.size())
		{
			std::size_t const comma = types_text.find(',', start);
			std::string entry = types_text.substr(start,
				comma == std::string::npos ? std::string::npos
					: comma - start);
			std::size_t const first =
				entry.find_first_not_of(" \t");
			std::size_t const last =
				entry.find_last_not_of(" \t");
			entry = first == std::string::npos
				? std::string()
				: entry.substr(first, last - first + 1);
			bool ok = !entry.empty() && entry.size() <= 64;
			for (char const c : entry)
			{
				ok = ok && ((c >= 'A' && c <= 'Z')
					|| (c >= '0' && c <= '9') || c == '_');
			}
			if (!ok)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_ModifyCurrentApplicationEventWebhooks: "
					"invalid event_webhooks_types entry '{}' "
					"(expected comma-separated event type names "
					"like APPLICATION_AUTHORIZED)",
					utils::TruncateForLog(entry, 64));
				return 0;
			}
			bool duplicate = false;
			for (auto const &seen : types)
				duplicate = duplicate
					|| seen.get<std::string>() == entry;
			if (!duplicate)
				types.push_back(entry);
			if (comma == std::string::npos)
				break;
			start = comma + 1;
		}
		if (types.empty() || types.size() > 32)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_ModifyCurrentApplicationEventWebhooks: "
				"event_webhooks_types must contain 1-32 types, "
				"got {}", types.size());
			return 0;
		}
		payload["event_webhooks_types"] = types;
	}

	if (payload.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_ModifyCurrentApplicationEventWebhooks: nothing "
			"to modify (all fields are at their unchanged "
			"sentinel)");
		return 0;
	}
	return QueueAppRequest(amx, params,
		"DCC_ModifyCurrentApplicationEventWebhooks", "PATCH",
		"/applications/@me", DumpJson(payload), "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Gateway REST
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGateway(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /gateway (public, sent without any Authorization header).
// Body: {"url":"wss://gateway.discord.gg"}.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGateway, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGateway", params, "ss");
	return QueueAppRequest(amx, params, "DCC_FetchGateway", "GET",
		"/gateway", "", "", amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3, true);
}

// native bool:DCC_FetchGatewayBot(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /gateway/bot (bot token). Body: {"url":...,"shards":N,
// "session_start_limit":{"total":...,"remaining":...,
// "reset_after":...,"max_concurrency":...}}. Informational:
// the plugin keeps its single hard-coded gateway connection
// and does not shard.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGatewayBot, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGatewayBot", params,
		"ss");
	return QueueAppRequest(amx, params, "DCC_FetchGatewayBot",
		"GET", "/gateway/bot", "", "",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), 3);
}

const AMX_NATIVE_INFO application_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchApplicationIdentitiesByExternalId)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationIdentityProfile)
	AMX_DEFINE_NATIVE(DCC_UpdateApplicationIdentityProfile)
	AMX_DEFINE_NATIVE(DCC_FetchUserApplicationIdentities)
	AMX_DEFINE_NATIVE(DCC_DeleteApplicationIdentity)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationRoleConnectionMetadata)
	AMX_DEFINE_NATIVE(DCC_UpdateApplicationRoleConnectionMetadata)
	AMX_DEFINE_NATIVE(DCC_FetchOAuth2CurrentApplication)
	AMX_DEFINE_NATIVE(DCC_ModifyCurrentApplicationEventWebhooks)
	AMX_DEFINE_NATIVE(DCC_FetchGateway)
	AMX_DEFINE_NATIVE(DCC_FetchGatewayBot)
	{nullptr, nullptr}
};
