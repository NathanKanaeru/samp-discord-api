#include "natives_guild.hpp"
#include "Network.hpp"
#include "Guild.hpp"
#include "Channel.hpp"
#include "User.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <atomic>
#include <cctype>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Phase-2 guild-domain typed REST natives.
//
// Every async native follows the generic REST foundation's contract
// (see natives.cpp): the Pawn callback is invoked exactly once on the
// main thread as public Callback(status, const body[], <format args...>),
// status 0 means the request was never sent / network failure, and an
// empty callback name is fire-and-forget. Invalid arguments return
// false synchronously and never invoke the callback.
//
// The callback snapshot/delivery machinery is duplicated here in slim
// form because the original lives in natives.cpp's anonymous namespace
// and Callback.hpp has no prepend API. Keep the two in sync: format
// specifiers d/i/f/b/s/a(+size), no 'r' references (a raw cell* into
// the AMX data segment cannot be held across the async request),
// 64 KiB body cap, AMX-heap halving retry on delivery.
//
// Cache hooks (GuildHook) run on the main thread just before the Pawn
// callback, so a callback that reads the cache already sees the
// fetched data. Hooks only touch cached objects; a guild that is not
// cached is never inserted from a partial REST object (that would
// block the full GUILD_CREATE cache fill, which de-dupes by id).
// ---------------------------------------------------------------------------

namespace
{
	constexpr std::size_t kMaxResponseBody = 64 * 1024;
	constexpr std::size_t kMaxOptionsJson = 256 * 1024;
	constexpr std::size_t kMaxAuditReasonLength = 512;
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;

	using GuildHook = std::function<void(unsigned int, std::string const &)>;

	struct GuildCbArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct GuildCallback
	{
		AMX *amx = nullptr;
		std::string name;
		std::string format;
		std::vector<GuildCbArg> args;
	};
	using GuildCallback_t = std::shared_ptr<GuildCallback>;

	bool HasControlChars(std::string const &text)
	{
		for (unsigned char const c : text)
			if (c < 0x20 || c == 0x7F)
				return true;
		return false;
	}

	void LogError(const char *native_name, std::string const &message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "{}: {}",
			native_name, message);
	}

	// Validate + snapshot the user callback. Empty name = fire-and-
	// forget (out stays nullptr, returns true).
	bool PrepareGuildCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, GuildCallback_t &out)
	{
		out = nullptr;
		if (cb_name.empty())
			return true;
		if (cb_format.size() > kMaxFormatLength
			|| cb_format.find('r') != std::string::npos)
		{
			LogError(native_name,
				"invalid callback format (max 64 specifiers, no 'r')");
			return false;
		}
		pawn_cb::Error cb_error;
		auto validated = pawn_cb::Callback::Prepare(amx, cb_name.c_str(),
			cb_format.c_str(), params, param_offset, cb_error);
		if (cb_error || !validated)
		{
			LogError(native_name,
				"could not prepare callback '" + cb_name + "'");
			return false;
		}
		auto cb = std::make_shared<GuildCallback>();
		cb->amx = amx;
		cb->name = cb_name;
		cb->format = cb_format;
		cb->args.reserve(cb_format.size());
		for (std::size_t i = 0; i < cb_format.size(); ++i)
		{
			cell const param = params[param_offset + static_cast<cell>(i)];
			GuildCbArg arg;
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
				arg.kind = GuildCbArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = GuildCbArg::Kind::String;
				arg.string_value = amx_GetCppString(amx, param);
				if (arg.string_value.size() > kMaxCallbackStringArg)
				{
					LogError(native_name,
						"callback string argument is too long");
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
				arg.kind = GuildCbArg::Kind::Array;
				arg.array_value.assign(array_address,
					array_address + *size_address);
				break;
			}
			default:
				return false; // Prepare() already validated the format
			}
			cb->args.push_back(std::move(arg));
		}
		out = std::move(cb);
		return true;
	}

	// Main thread only: build (status, body, user-args...) and execute.
	void DeliverGuildCallback(GuildCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb)
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"dropping guild callback '{}' for unloaded script",
				cb->name);
			return;
		}
		if (body.size() > kMaxResponseBody)
			body.resize(kMaxResponseBody);
		std::string const format = "is" + cb->format;

		cell allot_addr = -1;
		cell *phys = nullptr;
		while (true)
		{
			std::size_t cells = 1 + body.size() + 1;
			for (auto const &arg : cb->args)
			{
				switch (arg.kind)
				{
				case GuildCbArg::Kind::Cell:
					cells += 1;
					break;
				case GuildCbArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case GuildCbArg::Kind::Array:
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
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"guild callback '{}': AMX heap too small for the "
					"callback arguments (consider #pragma dynamic)",
					cb->name);
				return;
			}
			body.resize(body.size() / 2);
		}

		std::vector<cell> fake_params(format.size() + 1, 0);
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
			case GuildCbArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case GuildCbArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case GuildCbArg::Kind::Array:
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
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"guild callback '{}': could not prepare delivery",
				cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue one typed request. cb_param is the 1-based index of the
	// callback-name parameter; the format string is the next one and
	// the variadic format arguments follow it.
	cell StartGuildRequest(AMX *amx, cell *params, cell cb_param,
		const char *native_name, std::string method, std::string path,
		std::string body, std::string audit_reason,
		GuildHook hook = GuildHook())
	{
		if (audit_reason.size() > kMaxAuditReasonLength
			|| HasControlChars(audit_reason))
		{
			LogError(native_name, "audit reason must be at most 512 "
				"characters without control characters");
			return 0;
		}
		if (Network::Peek() == nullptr)
		{
			LogError(native_name, "network is not initialized");
			return 0;
		}
		GuildCallback_t cb;
		if (!PrepareGuildCallback(amx,
				amx_GetCppString(amx, params[cb_param]),
				amx_GetCppString(amx, params[cb_param + 1]),
				params, cb_param + 2, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = std::move(audit_reason);
		// Exactly-once guard on top of Http's own guarantee: a second
		// invocation (should never happen) is dropped, not delivered.
		auto delivered = std::make_shared<std::atomic<bool>>(false);
		Network::Get()->Http().Request(method, path, body,
			[cb, hook, delivered, method, path](Http::Response response)
		{
			if (delivered->exchange(true))
				return;
			if (!cb && !hook)
			{
				if (response.status / 100 != 2)
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"guild REST {} {} failed: status {}",
						method, path, response.status);
				return;
			}
			std::string response_body = std::move(response.body);
			std::size_t const nul = response_body.find('\0');
			if (nul != std::string::npos)
				response_body.resize(nul);
			unsigned int const status = response.status;
			PawnDispatcher *dispatcher = PawnDispatcher::Peek();
			bool const queued = dispatcher != nullptr
				&& dispatcher->Dispatch(
					[cb, hook, status, response_body]() mutable
			{
				// Main thread: cache hook first, then the callback,
				// so Pawn already sees the fetched data.
				if (hook)
				{
					try
					{
						hook(status, response_body);
					}
					catch (...)
					{
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"guild REST cache hook threw");
					}
				}
				DeliverGuildCallback(cb, status,
					std::move(response_body));
			});
			if (!queued)
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"guild REST {} {}: dispatcher queue full/stopped, "
					"result dropped", method, path);
		}, std::move(options));
		return 1;
	}

	// --- argument validation -------------------------------------------

	bool ValidSnowflake(const char *native_name, const char *what,
		std::string const &value)
	{
		if (utils::IsValidSnowflake(value))
			return true;
		LogError(native_name,
			std::string("invalid ") + what + " snowflake '" + value + "'");
		return false;
	}

	bool ValidOptionalSnowflake(const char *native_name, const char *what,
		std::string const &value)
	{
		return value.empty() || ValidSnowflake(native_name, what, value);
	}

	bool ValidRange(const char *native_name, const char *what,
		long long value, long long low, long long high)
	{
		if (value >= low && value <= high)
			return true;
		LogError(native_name, std::string(what) + " must be between "
			+ std::to_string(low) + " and " + std::to_string(high));
		return false;
	}

	bool ValidText(const char *native_name, const char *what,
		std::string const &value, std::size_t max_length,
		bool allow_empty = true)
	{
		if ((allow_empty || !value.empty())
			&& value.size() <= max_length && !HasControlChars(value))
			return true;
		LogError(native_name, std::string(what) + " must be "
			+ (allow_empty ? "" : "non-empty and ")
			+ "at most " + std::to_string(max_length)
			+ " characters without control characters");
		return false;
	}

	// Template/invite codes: URL-safe token, no path injection.
	bool ValidCode(const char *native_name, const char *what,
		std::string const &value)
	{
		bool ok = !value.empty() && value.size() <= 64;
		for (char const c : value)
		{
			bool const allowed = (c >= 'A' && c <= 'Z')
				|| (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
				|| c == '-' || c == '_';
			if (!allowed)
				ok = false;
		}
		if (!ok)
			LogError(native_name,
				std::string("invalid ") + what + " code '" + value + "'");
		return ok;
	}

	// ISO8601 timestamp as Discord expects for incident actions
	// (e.g. 2026-12-21T00:00:00.000Z). Shape-checked only; Discord
	// validates the actual instant.
	bool ValidTimestamp(const char *native_name, const char *what,
		std::string const &value)
	{
		bool ok = value.size() >= 20 && value.size() <= 35;
		for (char const c : value)
		{
			bool const allowed = (c >= '0' && c <= '9') || c == '-'
				|| c == ':' || c == '.' || c == '+' || c == 'T'
				|| c == 'Z';
			if (!allowed)
				ok = false;
		}
		if (!ok)
			LogError(native_name, std::string(what)
				+ " must be an ISO8601 timestamp or \"\" for none");
		return ok;
	}

	enum class FieldKind { Any, String, NullableString, Int, Bool, Array, Object };

	bool FieldMatches(json const &value, FieldKind kind)
	{
		switch (kind)
		{
		case FieldKind::Any:
			return true;
		case FieldKind::String:
			return value.is_string();
		case FieldKind::NullableString:
			return value.is_string() || value.is_null();
		case FieldKind::Int:
			return value.is_number_integer() || value.is_number_unsigned();
		case FieldKind::Bool:
			return value.is_boolean();
		case FieldKind::Array:
			return value.is_array();
		case FieldKind::Object:
			return value.is_object();
		}
		return false;
	}

	// Parse an options_json argument: "" means {} when allow_empty,
	// otherwise a non-empty JSON object whose keys are whitelisted
	// with a coarse type check. Unknown keys are rejected so a typo
	// cannot silently become a no-op modify.
	bool ParseOptions(const char *native_name, std::string const &text,
		std::unordered_map<std::string, FieldKind> const &whitelist,
		bool allow_empty, json &out)
	{
		out = json::object();
		if (text.empty())
		{
			if (allow_empty)
				return true;
			LogError(native_name, "options_json must not be empty");
			return false;
		}
		if (text.size() > kMaxOptionsJson)
		{
			LogError(native_name, "options_json is too large");
			return false;
		}
		json parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_object()
			|| (!allow_empty && parsed.empty()))
		{
			LogError(native_name,
				"options_json must be a JSON object");
			return false;
		}
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			auto const allowed = whitelist.find(it.key());
			if (allowed == whitelist.end())
			{
				LogError(native_name,
					"unknown options_json field '" + it.key() + "'");
				return false;
			}
			if (!FieldMatches(it.value(), allowed->second))
			{
				LogError(native_name, "options_json field '" + it.key()
					+ "' has the wrong JSON type");
				return false;
			}
		}
		out = std::move(parsed);
		return true;
	}

	std::string DumpBody(const char *native_name, json const &data)
	{
		std::string body;
		if (!utils::TryDumpJson(data, body))
			LogError(native_name, "could not serialize request body");
		return body;
	}

	std::string BuildQuery(
		std::vector<std::pair<std::string, std::string>> const &pairs)
	{
		std::string query;
		for (auto const &pair : pairs)
		{
			query += query.empty() ? '?' : '&';
			query += pair.first;
			query += '=';
			query += utils::UrlEncodeQueryValue(pair.second);
		}
		return query;
	}

	// Comma-separated role snowflakes for prune include_roles.
	bool ValidRoleList(const char *native_name, std::string const &value,
		std::vector<std::string> &roles)
	{
		roles.clear();
		if (value.empty())
			return true;
		std::size_t start = 0;
		while (start <= value.size())
		{
			std::size_t const comma = value.find(',', start);
			std::string const part = value.substr(start,
				comma == std::string::npos
					? std::string::npos : comma - start);
			if (!utils::IsValidSnowflake(part))
			{
				LogError(native_name,
					"include_roles must be comma-separated role ids");
				return false;
			}
			roles.push_back(part);
			if (roles.size() > 100)
			{
				LogError(native_name, "include_roles has too many roles");
				return false;
			}
			if (comma == std::string::npos)
				break;
			start = comma + 1;
		}
		return true;
	}

	std::string JoinRoles(std::vector<std::string> const &roles)
	{
		std::string joined;
		for (auto const &role : roles)
		{
			if (!joined.empty())
				joined += ',';
			joined += role;
		}
		return joined;
	}

	// --- cache hooks ----------------------------------------------------

	GuildHook GuildObjectHook(Snowflake_t guild_id)
	{
		return [guild_id](unsigned int status, std::string const &body)
		{
			if (status / 100 != 2 || body.size() > kMaxOptionsJson * 4)
				return;
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
				return;
			json parsed = utils::ParseJsonSafe(body);
			if (parsed.is_object())
				guild->Update(parsed);
		};
	}

	GuildHook ChannelArrayHook(Snowflake_t guild_id, const char *array_key)
	{
		std::string const key = array_key != nullptr ? array_key : "";
		return [guild_id, key](unsigned int status, std::string const &body)
		{
			if (status / 100 != 2 || body.size() > kMaxOptionsJson * 4)
				return;
			GuildManager *mgr = GuildManager::Peek();
			if (mgr == nullptr || ChannelManager::Peek() == nullptr)
				return;
			auto const &guild = mgr->FindGuildById(guild_id);
			if (!guild)
				return;
			json parsed = utils::ParseJsonSafe(body);
			json const *channels = nullptr;
			if (key.empty())
			{
				if (parsed.is_array())
					channels = &parsed;
			}
			else if (parsed.is_object())
			{
				json const *value = utils::FindJsonValue(parsed, key.c_str());
				if (value != nullptr && value->is_array())
					channels = value;
			}
			if (channels == nullptr)
				return;
			for (auto const &channel : *channels)
			{
				if (!channel.is_object())
					continue;
				ChannelId_t const channel_id =
					ChannelManager::Peek()->AddChannel(channel,
						guild->GetPawnId());
				if (channel_id != INVALID_CHANNEL_ID)
					guild->AddChannel(channel_id);
			}
		};
	}

	cell ClampDestSize(cell size)
	{
		return size < 0 ? 0 : size;
	}
}

// ---------------------------------------------------------------------------
// Guild core
// ---------------------------------------------------------------------------

// native bool:DCC_CreateGuild(const name[], const options_json[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /guilds (deprecated; bots normally cannot create guilds, the
// typed native exists so the ledger row has a real surface and the
// Discord error is reported through the callback instead of hidden).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuild, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuild", params, "ssss");
	std::string const name = amx_GetCppString(amx, params[1]);
	if (!ValidText("DCC_CreateGuild", "name", name, 100, false)
		|| name.size() < 2)
	{
		LogError("DCC_CreateGuild", "name must be 2-100 characters");
		return 0;
	}
	static std::unordered_map<std::string, FieldKind> const whitelist{
		{ "icon", FieldKind::NullableString },
		{ "verification_level", FieldKind::Int },
		{ "default_message_notifications", FieldKind::Int },
		{ "explicit_content_filter", FieldKind::Int },
		{ "roles", FieldKind::Array },
		{ "channels", FieldKind::Array },
		{ "afk_channel_id", FieldKind::NullableString },
		{ "afk_timeout", FieldKind::Int },
		{ "system_channel_id", FieldKind::NullableString },
		{ "system_channel_flags", FieldKind::Int },
	};
	json options;
	if (!ParseOptions("DCC_CreateGuild",
			amx_GetCppString(amx, params[2]), whitelist, true, options))
		return 0;
	options["name"] = name;
	return StartGuildRequest(amx, params, 3, "DCC_CreateGuild",
		"POST", "/guilds", DumpBody("DCC_CreateGuild", options), "");
}

// native bool:DCC_FetchGuild(const guild_id[], bool:with_counts = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}?with_counts=
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuild, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuild", params, "sdss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuild", "guild_id", guild_id))
		return 0;
	std::string path = "/guilds/" + guild_id;
	if (params[2] != 0)
		path += "?with_counts=true";
	return StartGuildRequest(amx, params, 3, "DCC_FetchGuild",
		"GET", path, "", "", GuildObjectHook(guild_id));
}

// native bool:DCC_ModifyGuild(const guild_id[], const options_json[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}. options_json fields: name,
// verification_level, default_message_notifications,
// explicit_content_filter, afk_channel_id, afk_timeout, icon,
// owner_id, splash, banner, system_channel_id, system_channel_flags,
// rules_channel_id, public_updates_channel_id, preferred_locale,
// features, description, premium_progress_bar_enabled,
// safety_alerts_channel_id. Snowflake fields are strings (or null
// where Discord allows clearing); icon/splash/banner are image data
// URIs or null. DCC_SetGuildName remains the simple name-only path.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuild, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuild", params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_ModifyGuild", "guild_id", guild_id))
		return 0;
	static std::unordered_map<std::string, FieldKind> const whitelist{
		{ "name", FieldKind::String },
		{ "verification_level", FieldKind::Int },
		{ "default_message_notifications", FieldKind::Int },
		{ "explicit_content_filter", FieldKind::Int },
		{ "afk_channel_id", FieldKind::NullableString },
		{ "afk_timeout", FieldKind::Int },
		{ "icon", FieldKind::NullableString },
		{ "owner_id", FieldKind::String },
		{ "splash", FieldKind::NullableString },
		{ "banner", FieldKind::NullableString },
		{ "system_channel_id", FieldKind::NullableString },
		{ "system_channel_flags", FieldKind::Int },
		{ "rules_channel_id", FieldKind::NullableString },
		{ "public_updates_channel_id", FieldKind::NullableString },
		{ "preferred_locale", FieldKind::NullableString },
		{ "features", FieldKind::Array },
		{ "description", FieldKind::NullableString },
		{ "premium_progress_bar_enabled", FieldKind::Bool },
		{ "safety_alerts_channel_id", FieldKind::NullableString },
	};
	json options;
	if (!ParseOptions("DCC_ModifyGuild",
			amx_GetCppString(amx, params[2]), whitelist, false, options))
		return 0;
	return StartGuildRequest(amx, params, 4, "DCC_ModifyGuild",
		"PATCH", "/guilds/" + guild_id,
		DumpBody("DCC_ModifyGuild", options),
		amx_GetCppString(amx, params[3]), GuildObjectHook(guild_id));
}

// native bool:DCC_DeleteGuild(const guild_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id} (deprecated, owner only). The cache is
// left to GUILD_DELETE so DCC_OnGuildDelete still fires.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuild, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuild", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_DeleteGuild", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 3, "DCC_DeleteGuild",
		"DELETE", "/guilds/" + guild_id, "",
		amx_GetCppString(amx, params[2]));
}

// native bool:DCC_FetchGuildPreview(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/preview
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildPreview, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildPreview", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildPreview", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildPreview",
		"GET", "/guilds/" + guild_id + "/preview", "", "");
}

// native bool:DCC_FetchGuildChannels(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/channels (REST fetch; DCC_GetGuildChannel
// stays the cache read, DCC_CreateGuildChannel the create path).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildChannels, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildChannels", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildChannels", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildChannels",
		"GET", "/guilds/" + guild_id + "/channels", "", "",
		ChannelArrayHook(guild_id, nullptr));
}


// native bool:DCC_FetchGuildActiveThreads(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/threads/active
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildActiveThreads, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildActiveThreads",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildActiveThreads",
			"guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2,
		"DCC_FetchGuildActiveThreads", "GET",
		"/guilds/" + guild_id + "/threads/active", "", "",
		ChannelArrayHook(guild_id, "threads"));
}


// native bool:DCC_FetchCurrentUserGuilds(const before[] = "",
//     const after[] = "", limit = 200, bool:with_counts = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /users/@me/guilds (REST fetch; DCC_GetAllGuilds stays cache).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchCurrentUserGuilds, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchCurrentUserGuilds",
		params, "ssddss");
	std::string const before = amx_GetCppString(amx, params[1]);
	std::string const after = amx_GetCppString(amx, params[2]);
	if (!ValidOptionalSnowflake("DCC_FetchCurrentUserGuilds",
			"before", before)
		|| !ValidOptionalSnowflake("DCC_FetchCurrentUserGuilds",
			"after", after)
		|| !ValidRange("DCC_FetchCurrentUserGuilds", "limit",
			params[3], 1, 200))
		return 0;
	std::vector<std::pair<std::string, std::string>> query;
	if (!before.empty())
		query.push_back({ "before", before });
	if (!after.empty())
		query.push_back({ "after", after });
	query.push_back({ "limit", std::to_string(params[3]) });
	if (params[4] != 0)
		query.push_back({ "with_counts", "true" });
	return StartGuildRequest(amx, params, 5,
		"DCC_FetchCurrentUserGuilds", "GET",
		"/users/@me/guilds" + BuildQuery(query), "", "");
}

// ---------------------------------------------------------------------------
// Bans and prune
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildBans(const guild_id[], limit = 1000,
//     const before[] = "", const after[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/bans. An unpaged response that is shorter
// than limit replaces the ban cache for the guild.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildBans, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildBans", params, "sdssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const before = amx_GetCppString(amx, params[3]);
	std::string const after = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_FetchGuildBans", "guild_id", guild_id)
		|| !ValidRange("DCC_FetchGuildBans", "limit", params[2], 1, 1000)
		|| !ValidOptionalSnowflake("DCC_FetchGuildBans", "before", before)
		|| !ValidOptionalSnowflake("DCC_FetchGuildBans", "after", after))
		return 0;
	long long const limit = params[2];
	bool const unpaged = before.empty() && after.empty();
	std::vector<std::pair<std::string, std::string>> query;
	query.push_back({ "limit", std::to_string(limit) });
	if (!before.empty())
		query.push_back({ "before", before });
	if (!after.empty())
		query.push_back({ "after", after });
	GuildHook hook = [guild_id, limit, unpaged](
		unsigned int status, std::string const &body)
	{
		if (status / 100 != 2 || body.size() > kMaxOptionsJson * 4)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		json parsed = utils::ParseJsonSafe(body);
		if (!parsed.is_array())
			return;
		std::unordered_map<Snowflake_t, std::string> bans;
		for (auto const &entry : parsed)
		{
			std::string user_id, reason;
			if (!utils::TryGetJsonValue(entry, user_id, "user", "id")
				|| !utils::IsValidSnowflake(user_id))
				continue;
			utils::TryGetJsonString(entry, "reason", reason);
			bans[user_id] = reason;
			json user_json;
			if (utils::TryGetJsonObject(entry, "user", user_json)
				&& UserManager::Peek() != nullptr)
				UserManager::Peek()->AddUser(user_json);
		}
		if (unpaged
			&& static_cast<long long>(parsed.size()) < limit)
			mgr->ReplaceGuildBans(guild_id, std::move(bans));
		else
			for (auto const &ban : bans)
				mgr->NoteBanAdded(guild_id, ban.first, ban.second);
	};
	return StartGuildRequest(amx, params, 5, "DCC_FetchGuildBans",
		"GET", "/guilds/" + guild_id + "/bans" + BuildQuery(query),
		"", "", hook);
}

// native bool:DCC_FetchGuildBan(const guild_id[], const user_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/bans/{user.id} (404 = not banned)
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildBan, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildBan", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_FetchGuildBan", "guild_id", guild_id)
		|| !ValidSnowflake("DCC_FetchGuildBan", "user_id", user_id))
		return 0;
	GuildHook hook = [guild_id, user_id](
		unsigned int status, std::string const &body)
	{
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		if (status == 404)
		{
			mgr->NoteBanRemoved(guild_id, user_id);
			return;
		}
		if (status / 100 != 2)
			return;
		std::string reason;
		json parsed = utils::ParseJsonSafe(body);
		if (parsed.is_object())
			utils::TryGetJsonString(parsed, "reason", reason);
		mgr->NoteBanAdded(guild_id, user_id, reason);
	};
	return StartGuildRequest(amx, params, 3, "DCC_FetchGuildBan",
		"GET", "/guilds/" + guild_id + "/bans/" + user_id, "", "", hook);
}

// native bool:DCC_CreateGuildBan(const guild_id[], const user_id[],
//     delete_message_seconds = 0, const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/bans/{user.id}. Unlike the handle-based
// DCC_CreateGuildMemberBan this works for users that are not cached
// members, supports delete_message_seconds (0..604800) and sends the
// reason as X-Audit-Log-Reason.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildBan, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildBan", params, "ssdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	std::string const audit_reason = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_CreateGuildBan", "guild_id", guild_id)
		|| !ValidSnowflake("DCC_CreateGuildBan", "user_id", user_id)
		|| !ValidRange("DCC_CreateGuildBan", "delete_message_seconds",
			params[3], 0, 604800))
		return 0;
	json body = { { "delete_message_seconds",
		static_cast<long long>(params[3]) } };
	GuildHook hook = [guild_id, user_id, audit_reason](
		unsigned int status, std::string const &)
	{
		if (status / 100 != 2)
			return;
		if (GuildManager *mgr = GuildManager::Peek())
			mgr->NoteBanAdded(guild_id, user_id, audit_reason);
	};
	return StartGuildRequest(amx, params, 5, "DCC_CreateGuildBan",
		"PUT", "/guilds/" + guild_id + "/bans/" + user_id,
		DumpBody("DCC_CreateGuildBan", body), audit_reason, hook);
}

// native bool:DCC_RemoveGuildBan(const guild_id[], const user_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/bans/{user.id} (snowflake form of
// DCC_RemoveGuildMemberBan, which needs a cached DCC_User handle).
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGuildBan, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGuildBan", params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_RemoveGuildBan", "guild_id", guild_id)
		|| !ValidSnowflake("DCC_RemoveGuildBan", "user_id", user_id))
		return 0;
	GuildHook hook = [guild_id, user_id](
		unsigned int status, std::string const &)
	{
		if (status / 100 != 2)
			return;
		if (GuildManager *mgr = GuildManager::Peek())
			mgr->NoteBanRemoved(guild_id, user_id);
	};
	return StartGuildRequest(amx, params, 4, "DCC_RemoveGuildBan",
		"DELETE", "/guilds/" + guild_id + "/bans/" + user_id, "",
		amx_GetCppString(amx, params[3]), hook);
}

// native bool:DCC_BulkBanGuildMembers(const guild_id[],
//     const user_ids_json[], delete_message_seconds = 0,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/bulk-ban. user_ids_json is a JSON array of
// 1-200 user snowflake strings.
AMX_DEFINE_NATIVE_IMPL(DCC_BulkBanGuildMembers, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkBanGuildMembers",
		params, "ssdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const audit_reason = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_BulkBanGuildMembers", "guild_id", guild_id)
		|| !ValidRange("DCC_BulkBanGuildMembers",
			"delete_message_seconds", params[3], 0, 604800))
		return 0;
	std::string const text = amx_GetCppString(amx, params[2]);
	json user_ids = text.size() <= kMaxOptionsJson
		? utils::ParseJsonSafe(text) : json();
	if (!user_ids.is_array() || user_ids.empty()
		|| user_ids.size() > 200)
	{
		LogError("DCC_BulkBanGuildMembers",
			"user_ids_json must be a JSON array of 1-200 user ids");
		return 0;
	}
	for (auto const &user_id : user_ids)
	{
		if (!user_id.is_string()
			|| !utils::IsValidSnowflake(user_id.get<std::string>()))
		{
			LogError("DCC_BulkBanGuildMembers",
				"every user id must be a snowflake string");
			return 0;
		}
	}
	json body = {
		{ "user_ids", user_ids },
		{ "delete_message_seconds",
			static_cast<long long>(params[3]) },
	};
	GuildHook hook = [guild_id, audit_reason](
		unsigned int status, std::string const &response_body)
	{
		if (status / 100 != 2)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		json parsed = utils::ParseJsonSafe(response_body);
		json const *banned = parsed.is_object()
			? utils::FindJsonValue(parsed, "banned_users") : nullptr;
		if (banned == nullptr || !banned->is_array())
			return;
		for (auto const &user_id : *banned)
			if (user_id.is_string()
				&& utils::IsValidSnowflake(user_id.get<std::string>()))
				mgr->NoteBanAdded(guild_id,
					user_id.get<std::string>(), audit_reason);
	};
	return StartGuildRequest(amx, params, 5, "DCC_BulkBanGuildMembers",
		"POST", "/guilds/" + guild_id + "/bulk-ban",
		DumpBody("DCC_BulkBanGuildMembers", body), audit_reason, hook);
}

// native bool:DCC_FetchGuildPruneCount(const guild_id[], days = 7,
//     const include_roles[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/prune. include_roles is comma-separated
// role snowflakes ("" for none).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildPruneCount, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildPruneCount",
		params, "sdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::vector<std::string> roles;
	if (!ValidSnowflake("DCC_FetchGuildPruneCount", "guild_id", guild_id)
		|| !ValidRange("DCC_FetchGuildPruneCount", "days",
			params[2], 1, 30)
		|| !ValidRoleList("DCC_FetchGuildPruneCount",
			amx_GetCppString(amx, params[3]), roles))
		return 0;
	std::vector<std::pair<std::string, std::string>> query;
	query.push_back({ "days", std::to_string(params[2]) });
	if (!roles.empty())
		query.push_back({ "include_roles", JoinRoles(roles) });
	return StartGuildRequest(amx, params, 4, "DCC_FetchGuildPruneCount",
		"GET", "/guilds/" + guild_id + "/prune" + BuildQuery(query),
		"", "");
}

// native bool:DCC_BeginGuildPrune(const guild_id[], days = 7,
//     bool:compute_prune_count = true, const include_roles[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/prune
AMX_DEFINE_NATIVE_IMPL(DCC_BeginGuildPrune, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BeginGuildPrune",
		params, "sddssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::vector<std::string> roles;
	if (!ValidSnowflake("DCC_BeginGuildPrune", "guild_id", guild_id)
		|| !ValidRange("DCC_BeginGuildPrune", "days", params[2], 1, 30)
		|| !ValidRoleList("DCC_BeginGuildPrune",
			amx_GetCppString(amx, params[4]), roles))
		return 0;
	json body = {
		{ "days", static_cast<long long>(params[2]) },
		{ "compute_prune_count", params[3] != 0 },
	};
	if (!roles.empty())
		body["include_roles"] = roles;
	return StartGuildRequest(amx, params, 6, "DCC_BeginGuildPrune",
		"POST", "/guilds/" + guild_id + "/prune",
		DumpBody("DCC_BeginGuildPrune", body),
		amx_GetCppString(amx, params[5]));
}

// ---------------------------------------------------------------------------
// Widget, vanity URL, welcome screen, onboarding
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildVanityUrl(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/vanity-url
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildVanityUrl, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildVanityUrl", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildVanityUrl", "guild_id", guild_id))
		return 0;
	GuildHook hook = [guild_id](
		unsigned int status, std::string const &body)
	{
		if (status / 100 != 2)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		auto const &guild = mgr->FindGuildById(guild_id);
		json parsed = utils::ParseJsonSafe(body);
		std::string code;
		if (guild && parsed.is_object()
			&& utils::TryGetJsonString(parsed, "code", code))
			guild->Update(json{ { "vanity_url_code", code } });
	};
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildVanityUrl",
		"GET", "/guilds/" + guild_id + "/vanity-url", "", "", hook);
}

// native bool:DCC_FetchGuildWidget(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/widget (widget settings)
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildWidget, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildWidget", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildWidget", "guild_id", guild_id))
		return 0;
	GuildHook hook = [guild_id](
		unsigned int status, std::string const &body)
	{
		if (status / 100 != 2)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		auto const &guild = mgr->FindGuildById(guild_id);
		json parsed = utils::ParseJsonSafe(body);
		if (!guild || !parsed.is_object())
			return;
		json update = json::object();
		bool enabled = false;
		if (utils::TryGetJsonBool(parsed, "enabled", enabled))
			update["widget_enabled"] = enabled;
		json const *channel = utils::FindJsonValue(parsed, "channel_id");
		if (channel != nullptr)
			update["widget_channel_id"] = *channel;
		if (!update.empty())
			guild->Update(update);
	};
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildWidget",
		"GET", "/guilds/" + guild_id + "/widget", "", "", hook);
}

// native bool:DCC_ModifyGuildWidget(const guild_id[], bool:enabled,
//     const channel_id[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/widget. channel_id "" clears the widget
// channel (sent as null).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildWidget, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildWidget",
		params, "sdssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const channel_id = amx_GetCppString(amx, params[3]);
	if (!ValidSnowflake("DCC_ModifyGuildWidget", "guild_id", guild_id)
		|| !ValidOptionalSnowflake("DCC_ModifyGuildWidget",
			"channel_id", channel_id))
		return 0;
	json body = { { "enabled", params[2] != 0 } };
	if (channel_id.empty())
		body["channel_id"] = nullptr;
	else
		body["channel_id"] = channel_id;
	GuildHook hook = [guild_id, body](
		unsigned int status, std::string const &)
	{
		if (status / 100 != 2)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		auto const &guild = mgr->FindGuildById(guild_id);
		if (guild)
			guild->Update(json{
				{ "widget_enabled", body["enabled"] },
				{ "widget_channel_id", body["channel_id"] },
			});
	};
	return StartGuildRequest(amx, params, 5, "DCC_ModifyGuildWidget",
		"PATCH", "/guilds/" + guild_id + "/widget",
		DumpBody("DCC_ModifyGuildWidget", body),
		amx_GetCppString(amx, params[4]), hook);
}

// native bool:DCC_FetchGuildWidgetJson(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/widget.json (public widget data; requires
// the widget to be enabled, otherwise Discord answers 403/404).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildWidgetJson, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildWidgetJson",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildWidgetJson", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildWidgetJson",
		"GET", "/guilds/" + guild_id + "/widget.json", "", "");
}

// native bool:DCC_FetchGuildWelcomeScreen(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/welcome-screen
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildWelcomeScreen, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildWelcomeScreen",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildWelcomeScreen",
			"guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2,
		"DCC_FetchGuildWelcomeScreen", "GET",
		"/guilds/" + guild_id + "/welcome-screen", "", "");
}

// native bool:DCC_ModifyGuildWelcomeScreen(const guild_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/welcome-screen. options_json fields:
// enabled (bool), description (string|null), welcome_channels
// (array of {channel_id, description, emoji_id, emoji_name}).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildWelcomeScreen, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildWelcomeScreen",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_ModifyGuildWelcomeScreen",
			"guild_id", guild_id))
		return 0;
	static std::unordered_map<std::string, FieldKind> const whitelist{
		{ "enabled", FieldKind::Bool },
		{ "description", FieldKind::NullableString },
		{ "welcome_channels", FieldKind::Array },
	};
	json options;
	if (!ParseOptions("DCC_ModifyGuildWelcomeScreen",
			amx_GetCppString(amx, params[2]), whitelist, false, options))
		return 0;
	return StartGuildRequest(amx, params, 4,
		"DCC_ModifyGuildWelcomeScreen", "PATCH",
		"/guilds/" + guild_id + "/welcome-screen",
		DumpBody("DCC_ModifyGuildWelcomeScreen", options),
		amx_GetCppString(amx, params[3]));
}

// native bool:DCC_FetchGuildOnboarding(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/onboarding
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildOnboarding, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildOnboarding",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildOnboarding", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildOnboarding",
		"GET", "/guilds/" + guild_id + "/onboarding", "", "");
}

// native bool:DCC_ModifyGuildOnboarding(const guild_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/onboarding. options_json fields: prompts
// (array), default_channel_ids (array of snowflakes), enabled
// (bool), mode (int: 0 default, 1 advanced). Discord requires the
// full object; a partial body is answered with a 400 in the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildOnboarding, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildOnboarding",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_ModifyGuildOnboarding",
			"guild_id", guild_id))
		return 0;
	static std::unordered_map<std::string, FieldKind> const whitelist{
		{ "prompts", FieldKind::Array },
		{ "default_channel_ids", FieldKind::Array },
		{ "enabled", FieldKind::Bool },
		{ "mode", FieldKind::Int },
	};
	json options;
	if (!ParseOptions("DCC_ModifyGuildOnboarding",
			amx_GetCppString(amx, params[2]), whitelist, false, options))
		return 0;
	json const *mode = utils::FindJsonValue(options, "mode");
	if (mode != nullptr)
	{
		std::int64_t mode_value = -1;
		if (!utils::TryGetJsonInt(options, "mode", mode_value)
			|| (mode_value != 0 && mode_value != 1))
		{
			LogError("DCC_ModifyGuildOnboarding",
				"mode must be 0 (default) or 1 (advanced)");
			return 0;
		}
	}
	json const *channels =
		utils::FindJsonValue(options, "default_channel_ids");
	if (channels != nullptr)
	{
		for (auto const &channel_id : *channels)
		{
			if (!channel_id.is_string()
				|| !utils::IsValidSnowflake(
					channel_id.get<std::string>()))
			{
				LogError("DCC_ModifyGuildOnboarding",
					"default_channel_ids must be snowflake strings");
				return 0;
			}
		}
	}
	return StartGuildRequest(amx, params, 4, "DCC_ModifyGuildOnboarding",
		"PUT", "/guilds/" + guild_id + "/onboarding",
		DumpBody("DCC_ModifyGuildOnboarding", options),
		amx_GetCppString(amx, params[3]));
}

// ---------------------------------------------------------------------------
// Guild templates
// ---------------------------------------------------------------------------

// native bool:DCC_CreateGuildTemplate(const guild_id[],
//     const name[], const description[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/templates
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildTemplate, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildTemplate",
		params, "ssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const description = amx_GetCppString(amx, params[3]);
	if (!ValidSnowflake("DCC_CreateGuildTemplate", "guild_id", guild_id)
		|| !ValidText("DCC_CreateGuildTemplate", "name", name, 100, false)
		|| !ValidText("DCC_CreateGuildTemplate", "description",
			description, 120))
		return 0;
	json body = {
		{ "name", name },
		{ "description", description },
	};
	return StartGuildRequest(amx, params, 5, "DCC_CreateGuildTemplate",
		"POST", "/guilds/" + guild_id + "/templates",
		DumpBody("DCC_CreateGuildTemplate", body),
		amx_GetCppString(amx, params[4]));
}

// native bool:DCC_FetchGuildTemplates(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/templates
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildTemplates, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildTemplates",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildTemplates", "guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildTemplates",
		"GET", "/guilds/" + guild_id + "/templates", "", "");
}

// native bool:DCC_FetchGuildTemplate(const template_code[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/templates/{template.code}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildTemplate, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildTemplate", params, "sss");
	std::string const code = amx_GetCppString(amx, params[1]);
	if (!ValidCode("DCC_FetchGuildTemplate", "template", code))
		return 0;
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildTemplate",
		"GET", "/guilds/templates/" + code, "", "");
}

// native bool:DCC_ModifyGuildTemplate(const guild_id[],
//     const template_code[], const name[],
//     const description[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/templates/{template.code}. An empty name
// leaves the name unchanged; description is sent as-is ("" clears it).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildTemplate, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildTemplate",
		params, "sssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const code = amx_GetCppString(amx, params[2]);
	std::string const name = amx_GetCppString(amx, params[3]);
	std::string const description = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_ModifyGuildTemplate", "guild_id", guild_id)
		|| !ValidCode("DCC_ModifyGuildTemplate", "template", code)
		|| !ValidText("DCC_ModifyGuildTemplate", "name", name, 100)
		|| !ValidText("DCC_ModifyGuildTemplate", "description",
			description, 120))
		return 0;
	json body = { { "description", description } };
	if (!name.empty())
		body["name"] = name;
	return StartGuildRequest(amx, params, 6, "DCC_ModifyGuildTemplate",
		"PATCH", "/guilds/" + guild_id + "/templates/" + code,
		DumpBody("DCC_ModifyGuildTemplate", body),
		amx_GetCppString(amx, params[5]));
}

// native bool:DCC_SyncGuildTemplate(const guild_id[],
//     const template_code[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/templates/{template.code}
AMX_DEFINE_NATIVE_IMPL(DCC_SyncGuildTemplate, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SyncGuildTemplate",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const code = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_SyncGuildTemplate", "guild_id", guild_id)
		|| !ValidCode("DCC_SyncGuildTemplate", "template", code))
		return 0;
	return StartGuildRequest(amx, params, 4, "DCC_SyncGuildTemplate",
		"PUT", "/guilds/" + guild_id + "/templates/" + code, "",
		amx_GetCppString(amx, params[3]));
}

// native bool:DCC_DeleteGuildTemplate(const guild_id[],
//     const template_code[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/templates/{template.code}
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildTemplate, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildTemplate",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const code = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_DeleteGuildTemplate", "guild_id", guild_id)
		|| !ValidCode("DCC_DeleteGuildTemplate", "template", code))
		return 0;
	return StartGuildRequest(amx, params, 4, "DCC_DeleteGuildTemplate",
		"DELETE", "/guilds/" + guild_id + "/templates/" + code, "",
		amx_GetCppString(amx, params[3]));
}

// native bool:DCC_CreateGuildFromTemplate(const template_code[],
//     const name[], const icon[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /guilds/templates/{template.code} (deprecated; bots normally
// cannot create guilds). icon is an image data URI or "" for none.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildFromTemplate, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildFromTemplate",
		params, "sssss");
	std::string const code = amx_GetCppString(amx, params[1]);
	std::string const name = amx_GetCppString(amx, params[2]);
	std::string const icon = amx_GetCppString(amx, params[3]);
	if (!ValidCode("DCC_CreateGuildFromTemplate", "template", code)
		|| !ValidText("DCC_CreateGuildFromTemplate", "name",
			name, 100, false)
		|| name.size() < 2
		|| !ValidText("DCC_CreateGuildFromTemplate", "icon",
			icon, kMaxOptionsJson))
		return 0;
	json body = { { "name", name } };
	if (!icon.empty())
		body["icon"] = icon;
	return StartGuildRequest(amx, params, 4,
		"DCC_CreateGuildFromTemplate", "POST",
		"/guilds/templates/" + code,
		DumpBody("DCC_CreateGuildFromTemplate", body), "");
}

// ---------------------------------------------------------------------------
// Integrations, audit log, MFA level, incident actions
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildIntegrations(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/integrations
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildIntegrations, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildIntegrations",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildIntegrations",
			"guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2,
		"DCC_FetchGuildIntegrations", "GET",
		"/guilds/" + guild_id + "/integrations", "", "");
}

// native bool:DCC_DeleteGuildIntegration(const guild_id[],
//     const integration_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/integrations/{integration.id}
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildIntegration, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildIntegration",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const integration_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_DeleteGuildIntegration",
			"guild_id", guild_id)
		|| !ValidSnowflake("DCC_DeleteGuildIntegration",
			"integration_id", integration_id))
		return 0;
	return StartGuildRequest(amx, params, 4,
		"DCC_DeleteGuildIntegration", "DELETE",
		"/guilds/" + guild_id + "/integrations/" + integration_id, "",
		amx_GetCppString(amx, params[3]));
}

// native bool:DCC_FetchGuildAuditLog(const guild_id[],
//     const user_id[] = "", action_type = -1, const before[] = "",
//     limit = 50, const callback[] = "", const format[] = "",
//     {Float, _}:...);
// GET /guilds/{guild.id}/audit-logs. user_id/before "" and
// action_type -1 omit the filter; limit is 1-100. Action type values
// are the DCC_AUDIT_* constants in guild.inc.txt.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildAuditLog, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildAuditLog",
		params, "ssdsdss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	std::string const before = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_FetchGuildAuditLog", "guild_id", guild_id)
		|| !ValidOptionalSnowflake("DCC_FetchGuildAuditLog",
			"user_id", user_id)
		|| !ValidOptionalSnowflake("DCC_FetchGuildAuditLog",
			"before", before)
		|| !ValidRange("DCC_FetchGuildAuditLog", "action_type",
			params[3], -1, 10000)
		|| !ValidRange("DCC_FetchGuildAuditLog", "limit",
			params[5], 1, 100))
		return 0;
	std::vector<std::pair<std::string, std::string>> query;
	if (!user_id.empty())
		query.push_back({ "user_id", user_id });
	if (params[3] >= 0)
		query.push_back({ "action_type", std::to_string(params[3]) });
	if (!before.empty())
		query.push_back({ "before", before });
	query.push_back({ "limit", std::to_string(params[5]) });
	return StartGuildRequest(amx, params, 6, "DCC_FetchGuildAuditLog",
		"GET", "/guilds/" + guild_id + "/audit-logs"
			+ BuildQuery(query), "", "");
}

// native bool:DCC_ModifyGuildMfaLevel(const guild_id[], level,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/mfa. level: 0 = none, 1 = elevated.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildMfaLevel, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildMfaLevel",
		params, "sdsss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_ModifyGuildMfaLevel", "guild_id", guild_id)
		|| !ValidRange("DCC_ModifyGuildMfaLevel", "level",
			params[2], 0, 1))
		return 0;
	json body = { { "level", static_cast<long long>(params[2]) } };
	GuildHook hook = [guild_id, body](
		unsigned int status, std::string const &)
	{
		if (status / 100 != 2)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		auto const &guild = mgr->FindGuildById(guild_id);
		if (guild)
			guild->Update(json{ { "mfa_level", body["level"] } });
	};
	return StartGuildRequest(amx, params, 4, "DCC_ModifyGuildMfaLevel",
		"POST", "/guilds/" + guild_id + "/mfa",
		DumpBody("DCC_ModifyGuildMfaLevel", body),
		amx_GetCppString(amx, params[3]), hook);
}

// native bool:DCC_ModifyGuildIncidentActions(const guild_id[],
//     const invites_disabled_until[], const dms_disabled_until[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/incident-actions. Timestamps are ISO8601
// (e.g. "2026-12-21T00:00:00.000Z"); "" disables the action (null).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildIncidentActions, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildIncidentActions",
		params, "ssssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const invites_until = amx_GetCppString(amx, params[2]);
	std::string const dms_until = amx_GetCppString(amx, params[3]);
	if (!ValidSnowflake("DCC_ModifyGuildIncidentActions",
			"guild_id", guild_id)
		|| (!invites_until.empty()
			&& !ValidTimestamp("DCC_ModifyGuildIncidentActions",
				"invites_disabled_until", invites_until))
		|| (!dms_until.empty()
			&& !ValidTimestamp("DCC_ModifyGuildIncidentActions",
				"dms_disabled_until", dms_until)))
		return 0;
	json body = json::object();
	if (invites_until.empty())
		body["invites_disabled_until"] = nullptr;
	else
		body["invites_disabled_until"] = invites_until;
	if (dms_until.empty())
		body["dms_disabled_until"] = nullptr;
	else
		body["dms_disabled_until"] = dms_until;
	return StartGuildRequest(amx, params, 5,
		"DCC_ModifyGuildIncidentActions", "PUT",
		"/guilds/" + guild_id + "/incident-actions",
		DumpBody("DCC_ModifyGuildIncidentActions", body),
		amx_GetCppString(amx, params[4]));
}

// ---------------------------------------------------------------------------
// Guild invites, voice regions, message search, member verification,
// computed permissions
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildInvites(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/invites. Results also fill the invite cache.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildInvites, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildInvites", params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildInvites", "guild_id", guild_id))
		return 0;
	GuildHook hook = [guild_id](
		unsigned int status, std::string const &body)
	{
		if (status / 100 != 2 || body.size() > kMaxOptionsJson * 4)
			return;
		GuildManager *mgr = GuildManager::Peek();
		if (mgr == nullptr)
			return;
		json parsed = utils::ParseJsonSafe(body);
		if (!parsed.is_array())
			return;
		for (auto const &entry : parsed)
		{
			std::string code;
			if (!utils::TryGetJsonString(entry, "code", code))
				continue;
			GuildManager::CachedInvite invite;
			invite.GuildId = guild_id;
			utils::TryGetJsonValue(entry, invite.ChannelId,
				"channel", "id");
			utils::TryGetJsonValue(entry, invite.InviterId,
				"inviter", "id");
			std::int64_t value = 0;
			if (utils::TryGetJsonInt(entry, "uses", value))
				invite.Uses = static_cast<int>(value);
			if (utils::TryGetJsonInt(entry, "max_uses", value))
				invite.MaxUses = static_cast<int>(value);
			if (utils::TryGetJsonInt(entry, "max_age", value))
				invite.MaxAge = static_cast<int>(value);
			utils::TryGetJsonBool(entry, "temporary", invite.Temporary);
			mgr->NoteInviteCreated(code, invite);
		}
	};
	return StartGuildRequest(amx, params, 2, "DCC_FetchGuildInvites",
		"GET", "/guilds/" + guild_id + "/invites", "", "", hook);
}

// native bool:DCC_FetchGuildVoiceRegions(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/regions
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildVoiceRegions, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildVoiceRegions",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildVoiceRegions",
			"guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2,
		"DCC_FetchGuildVoiceRegions", "GET",
		"/guilds/" + guild_id + "/regions", "", "");
}

// native bool:DCC_FetchVoiceRegions(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /voice/regions
AMX_DEFINE_NATIVE_IMPL(DCC_FetchVoiceRegions, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchVoiceRegions", params, "ss");
	return StartGuildRequest(amx, params, 1, "DCC_FetchVoiceRegions",
		"GET", "/voice/regions", "", "");
}

// native bool:DCC_SearchGuildMessages(const guild_id[],
//     const content[] = "", const author_id[] = "",
//     const channel_id[] = "", limit = 25, offset = 0,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/messages/search. At least one of
// content/author_id/channel_id must be given; limit 1-25,
// offset 0-9975. (Discord's remaining search filters stay on the
// generic DCC_SendRestRequest escape hatch.)
AMX_DEFINE_NATIVE_IMPL(DCC_SearchGuildMessages, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SearchGuildMessages",
		params, "ssssddss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const content = amx_GetCppString(amx, params[2]);
	std::string const author_id = amx_GetCppString(amx, params[3]);
	std::string const channel_id = amx_GetCppString(amx, params[4]);
	if (!ValidSnowflake("DCC_SearchGuildMessages", "guild_id", guild_id)
		|| !ValidText("DCC_SearchGuildMessages", "content",
			content, 1024)
		|| !ValidOptionalSnowflake("DCC_SearchGuildMessages",
			"author_id", author_id)
		|| !ValidOptionalSnowflake("DCC_SearchGuildMessages",
			"channel_id", channel_id)
		|| !ValidRange("DCC_SearchGuildMessages", "limit",
			params[5], 1, 25)
		|| !ValidRange("DCC_SearchGuildMessages", "offset",
			params[6], 0, 9975))
		return 0;
	if (content.empty() && author_id.empty() && channel_id.empty())
	{
		LogError("DCC_SearchGuildMessages",
			"give at least one of content, author_id, channel_id");
		return 0;
	}
	std::vector<std::pair<std::string, std::string>> query;
	if (!content.empty())
		query.push_back({ "content", content });
	if (!author_id.empty())
		query.push_back({ "author_id", author_id });
	if (!channel_id.empty())
		query.push_back({ "channel_id", channel_id });
	query.push_back({ "limit", std::to_string(params[5]) });
	if (params[6] != 0)
		query.push_back({ "offset", std::to_string(params[6]) });
	return StartGuildRequest(amx, params, 7, "DCC_SearchGuildMessages",
		"GET", "/guilds/" + guild_id + "/messages/search"
			+ BuildQuery(query), "", "");
}

// native bool:DCC_FetchGuildMemberVerification(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/member-verification (unstable upstream)
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildMemberVerification, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildMemberVerification",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_FetchGuildMemberVerification",
			"guild_id", guild_id))
		return 0;
	return StartGuildRequest(amx, params, 2,
		"DCC_FetchGuildMemberVerification", "GET",
		"/guilds/" + guild_id + "/member-verification", "", "");
}

// native bool:DCC_ModifyGuildMemberVerification(const guild_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/member-verification (unstable upstream).
// options_json fields: enabled, version, description, terms,
// form_fields.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildMemberVerification, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildMemberVerification",
		params, "sssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_ModifyGuildMemberVerification",
			"guild_id", guild_id))
		return 0;
	static std::unordered_map<std::string, FieldKind> const whitelist{
		{ "enabled", FieldKind::Bool },
		{ "version", FieldKind::NullableString },
		{ "description", FieldKind::NullableString },
		{ "terms", FieldKind::NullableString },
		{ "form_fields", FieldKind::Array },
	};
	json options;
	if (!ParseOptions("DCC_ModifyGuildMemberVerification",
			amx_GetCppString(amx, params[2]), whitelist, false, options))
		return 0;
	return StartGuildRequest(amx, params, 4,
		"DCC_ModifyGuildMemberVerification", "PATCH",
		"/guilds/" + guild_id + "/member-verification",
		DumpBody("DCC_ModifyGuildMemberVerification", options),
		amx_GetCppString(amx, params[3]));
}

// native bool:DCC_FetchGuildMemberPermissions(const guild_id[],
//     const user_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/permissions/member/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildMemberPermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildMemberPermissions",
		params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_FetchGuildMemberPermissions",
			"guild_id", guild_id)
		|| !ValidSnowflake("DCC_FetchGuildMemberPermissions",
			"user_id", user_id))
		return 0;
	return StartGuildRequest(amx, params, 3,
		"DCC_FetchGuildMemberPermissions", "GET",
		"/guilds/" + guild_id + "/permissions/member/" + user_id,
		"", "");
}

// native bool:DCC_FetchGuildRolePermissions(const guild_id[],
//     const role_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/permissions/role/{role.id}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildRolePermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildRolePermissions",
		params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const role_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_FetchGuildRolePermissions",
			"guild_id", guild_id)
		|| !ValidSnowflake("DCC_FetchGuildRolePermissions",
			"role_id", role_id))
		return 0;
	return StartGuildRequest(amx, params, 3,
		"DCC_FetchGuildRolePermissions", "GET",
		"/guilds/" + guild_id + "/permissions/role/" + role_id,
		"", "");
}

// ---------------------------------------------------------------------------
// Synchronous helpers and cache getters
// ---------------------------------------------------------------------------

namespace
{
	Guild_t const &CachedGuildOrLog(const char *native_name,
		GuildId_t guild_id)
	{
		Guild_t const &guild = GuildManager::Get()->FindGuild(guild_id);
		if (!guild)
			LogError(native_name,
				"invalid guild id '" + std::to_string(guild_id) + "'");
		return guild;
	}

	cell SetStringResult(AMX *amx, cell dest_param, cell size_param,
		std::string const &value)
	{
		return amx_SetCppString(amx, dest_param, value,
			static_cast<std::size_t>(ClampDestSize(size_param)))
			== AMX_ERR_NONE ? 1 : 0;
	}

	cell SetIntResult(AMX *amx, cell dest_param, long long value)
	{
		cell *dest = nullptr;
		if (amx_GetAddr(amx, dest_param, &dest) != AMX_ERR_NONE
			|| dest == nullptr)
			return 0;
		*dest = static_cast<cell>(value);
		return 1;
	}
}

// native bool:DCC_GetGuildWidgetJsonUrl(const guild_id[], dest[],
//     max_size = sizeof dest);
// Builds https://discord.com/api/guilds/{guild.id}/widget.json
// (the public widget JSON URL; no request is sent).
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildWidgetJsonUrl, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildWidgetJsonUrl",
		params, "srd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetGuildWidgetJsonUrl",
			"guild_id", guild_id))
		return 0;
	return SetStringResult(amx, params[2], params[3],
		"https://discord.com/api/guilds/" + guild_id + "/widget.json");
}

// native bool:DCC_GetGuildWidgetPngUrl(const guild_id[],
//     const style[] = "", dest[], max_size = sizeof dest);
// Builds https://discord.com/api/guilds/{guild.id}/widget.png with
// an optional ?style=shield|banner1|banner2|banner3|banner4.
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildWidgetPngUrl, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildWidgetPngUrl",
		params, "ssrd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const style = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_GetGuildWidgetPngUrl",
			"guild_id", guild_id))
		return 0;
	if (!style.empty() && style != "shield" && style != "banner1"
		&& style != "banner2" && style != "banner3"
		&& style != "banner4")
	{
		LogError("DCC_GetGuildWidgetPngUrl",
			"style must be \"\", shield, banner1, banner2, "
			"banner3 or banner4");
		return 0;
	}
	std::string url = "https://discord.com/api/guilds/" + guild_id
		+ "/widget.png";
	if (!style.empty())
		url += "?style=" + style;
	return SetStringResult(amx, params[3], params[4], url);
}

// Cache string getters: (DCC_Guild:guild, dest[], max_size = sizeof dest)
// Empty dest = field absent/unknown in the last guild payload.
#define GUILD_STRING_GETTER(native, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 3) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "drd"); \
		Guild_t const &guild = CachedGuildOrLog(#native, params[1]); \
		if (!guild) \
			return 0; \
		return SetStringResult(amx, params[2], params[3], \
			guild->getter()); \
	}

// native bool:DCC_GetGuildDescription(DCC_Guild:guild, dest[],
//     max_size = sizeof dest);
GUILD_STRING_GETTER(DCC_GetGuildDescription, GetDescription)
// native bool:DCC_GetGuildIcon(DCC_Guild:guild, dest[],
//     max_size = sizeof dest);  (icon hash, not a URL)
GUILD_STRING_GETTER(DCC_GetGuildIcon, GetIcon)
// native bool:DCC_GetGuildBanner(DCC_Guild:guild, dest[],
//     max_size = sizeof dest);  (banner hash, not a URL)
GUILD_STRING_GETTER(DCC_GetGuildBanner, GetBanner)
// native bool:DCC_GetGuildVanityUrlCode(DCC_Guild:guild, dest[],
//     max_size = sizeof dest);
GUILD_STRING_GETTER(DCC_GetGuildVanityUrlCode, GetVanityUrlCode)
// native bool:DCC_GetGuildSystemChannelId(DCC_Guild:guild,
//     dest[DCC_ID_SIZE], max_size = sizeof dest);
GUILD_STRING_GETTER(DCC_GetGuildSystemChannelId, GetSystemChannelId)
#undef GUILD_STRING_GETTER

// Cache integer getters: (DCC_Guild:guild, &value). -1 = unknown.
#define GUILD_INT_GETTER(native, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 2) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "dr"); \
		Guild_t const &guild = CachedGuildOrLog(#native, params[1]); \
		if (!guild) \
			return 0; \
		return SetIntResult(amx, params[2], \
			static_cast<long long>(guild->getter())); \
	}

// native bool:DCC_GetGuildVerificationLevel(DCC_Guild:guild, &level);
GUILD_INT_GETTER(DCC_GetGuildVerificationLevel, GetVerificationLevel)
// native bool:DCC_GetGuildMfaLevel(DCC_Guild:guild, &level);
GUILD_INT_GETTER(DCC_GetGuildMfaLevel, GetMfaLevel)
// native bool:DCC_GetGuildPremiumTier(DCC_Guild:guild, &tier);
GUILD_INT_GETTER(DCC_GetGuildPremiumTier, GetPremiumTier)
// native bool:DCC_GetGuildCachedMemberCount(DCC_Guild:guild, &count);
// member_count from the last guild payload (-1 unknown); unlike
// DCC_GetGuildMemberCount this is Discord's total, not the cache size.
GUILD_INT_GETTER(DCC_GetGuildCachedMemberCount, GetMemberCount)
// native bool:DCC_GetGuildEmojiCount(DCC_Guild:guild, &count);
GUILD_INT_GETTER(DCC_GetGuildEmojiCount, GetEmojiCount)
// native bool:DCC_GetGuildStickerCount(DCC_Guild:guild, &count);
GUILD_INT_GETTER(DCC_GetGuildStickerCount, GetStickerCount)
#undef GUILD_INT_GETTER

// native bool:DCC_GetGuildFeatureCount(DCC_Guild:guild, &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildFeatureCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildFeatureCount",
		params, "dr");
	Guild_t const &guild = CachedGuildOrLog("DCC_GetGuildFeatureCount",
		params[1]);
	if (!guild)
		return 0;
	return SetIntResult(amx, params[2],
		static_cast<long long>(guild->GetFeatures().size()));
}

// native bool:DCC_GetGuildFeature(DCC_Guild:guild, offset, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildFeature, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildFeature", params, "ddrd");
	Guild_t const &guild = CachedGuildOrLog("DCC_GetGuildFeature",
		params[1]);
	if (!guild)
		return 0;
	auto const &features = guild->GetFeatures();
	if (params[2] < 0
		|| static_cast<std::size_t>(params[2]) >= features.size())
	{
		LogError("DCC_GetGuildFeature", "feature offset out of range");
		return 0;
	}
	return SetStringResult(amx, params[3], params[4],
		features[static_cast<std::size_t>(params[2])]);
}

// native bool:DCC_IsGuildUserBanned(const guild_id[],
//     const user_id[]);
// Ban-cache lookup only (filled by GUILD_BAN_ADD/REMOVE and the ban
// fetch natives); false can mean "not cached", use DCC_FetchGuildBan
// for an authoritative answer.
AMX_DEFINE_NATIVE_IMPL(DCC_IsGuildUserBanned, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsGuildUserBanned", params, "ss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_IsGuildUserBanned", "guild_id", guild_id)
		|| !ValidSnowflake("DCC_IsGuildUserBanned", "user_id", user_id))
		return 0;
	return GuildManager::Get()->IsUserBanned(guild_id, user_id) ? 1 : 0;
}

// native bool:DCC_GetCachedGuildBanCount(const guild_id[], &count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedGuildBanCount, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedGuildBanCount",
		params, "sr");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetCachedGuildBanCount",
			"guild_id", guild_id))
		return 0;
	return SetIntResult(amx, params[2], static_cast<long long>(
		GuildManager::Get()->GetCachedBanCount(guild_id)));
}

// native bool:DCC_GetCachedInviteCount(&count);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedInviteCount, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedInviteCount", params, "r");
	return SetIntResult(amx, params[1], static_cast<long long>(
		GuildManager::Get()->GetCachedInviteCount()));
}

// native bool:DCC_GetCachedInviteGuild(const code[], dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedInviteGuild, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedInviteGuild",
		params, "srd");
	std::string const code = amx_GetCppString(amx, params[1]);
	if (!ValidCode("DCC_GetCachedInviteGuild", "invite", code))
		return 0;
	auto const *invite = GuildManager::Get()->FindCachedInvite(code);
	if (invite == nullptr)
		return 0;
	return SetStringResult(amx, params[2], params[3], invite->GuildId);
}

// native bool:DCC_GetCachedInviteChannel(const code[], dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedInviteChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedInviteChannel",
		params, "srd");
	std::string const code = amx_GetCppString(amx, params[1]);
	if (!ValidCode("DCC_GetCachedInviteChannel", "invite", code))
		return 0;
	auto const *invite = GuildManager::Get()->FindCachedInvite(code);
	if (invite == nullptr)
		return 0;
	return SetStringResult(amx, params[2], params[3], invite->ChannelId);
}

// ---------------------------------------------------------------------------
// Wave C4: remaining cached guild fields, CDN URL builders and voice
// cache getters. All synchronous; no request is sent.
// ---------------------------------------------------------------------------

// Cache string/int/bool getters for the fields wave A stored but
// did not expose (same shapes as the getters above).
#define GUILD_STRING_GETTER_C4(native, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 3) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "drd"); \
		Guild_t const &guild = CachedGuildOrLog(#native, params[1]); \
		if (!guild) \
			return 0; \
		return SetStringResult(amx, params[2], params[3], \
			guild->getter()); \
	}
GUILD_STRING_GETTER_C4(DCC_GetGuildSplash, GetSplash)
GUILD_STRING_GETTER_C4(DCC_GetGuildDiscoverySplash, GetDiscoverySplash)
GUILD_STRING_GETTER_C4(DCC_GetGuildPreferredLocale, GetPreferredLocale)
GUILD_STRING_GETTER_C4(DCC_GetGuildRulesChannelId, GetRulesChannelId)
GUILD_STRING_GETTER_C4(DCC_GetGuildPublicUpdatesChannelId,
	GetPublicUpdatesChannelId)
GUILD_STRING_GETTER_C4(DCC_GetGuildAfkChannelId, GetAfkChannelId)
GUILD_STRING_GETTER_C4(DCC_GetGuildWidgetChannelId, GetWidgetChannelId)
#undef GUILD_STRING_GETTER_C4

#define GUILD_INT_GETTER_C4(native, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 2) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "dr"); \
		Guild_t const &guild = CachedGuildOrLog(#native, params[1]); \
		if (!guild) \
			return 0; \
		return SetIntResult(amx, params[2], \
			static_cast<long long>(guild->getter())); \
	}
GUILD_INT_GETTER_C4(DCC_GetGuildNsfwLevel, GetNsfwLevel)
GUILD_INT_GETTER_C4(DCC_GetGuildExplicitContentFilter,
	GetExplicitContentFilter)
GUILD_INT_GETTER_C4(DCC_GetGuildDefaultMessageNotifications,
	GetDefaultMessageNotifications)
GUILD_INT_GETTER_C4(DCC_GetGuildAfkTimeout, GetAfkTimeout)
GUILD_INT_GETTER_C4(DCC_GetGuildSystemChannelFlags,
	GetSystemChannelFlags)
GUILD_INT_GETTER_C4(DCC_GetGuildApproximateMemberCount,
	GetApproximateMemberCount)
GUILD_INT_GETTER_C4(DCC_GetGuildApproximatePresenceCount,
	GetApproximatePresenceCount)
#undef GUILD_INT_GETTER_C4

#define GUILD_BOOL_GETTER_C4(native, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 2) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "dr"); \
		Guild_t const &guild = CachedGuildOrLog(#native, params[1]); \
		if (!guild) \
			return 0; \
		return SetIntResult(amx, params[2], guild->getter() ? 1 : 0); \
	}
GUILD_BOOL_GETTER_C4(DCC_IsGuildWidgetEnabled, IsWidgetEnabled)
GUILD_BOOL_GETTER_C4(DCC_IsGuildPremiumProgressBarEnabled,
	IsPremiumProgressBarEnabled)
#undef GUILD_BOOL_GETTER_C4

// native bool:DCC_GetGuildFeatures(DCC_Guild:guild, dest[],
//     max_size = sizeof dest);
// All feature strings comma-joined ("" = none known), e.g.
// "COMMUNITY,VANITY_URL". DCC_GetGuildFeature(offset) remains the
// per-feature read; this is the one-call string form.
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildFeatures, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildFeatures", params, "drd");
	Guild_t const &guild = CachedGuildOrLog("DCC_GetGuildFeatures",
		params[1]);
	if (!guild)
		return 0;
	std::string joined;
	for (auto const &feature : guild->GetFeatures())
	{
		if (!joined.empty())
			joined += ',';
		joined += feature;
	}
	return SetStringResult(amx, params[2], params[3], joined);
}

// native bool:DCC_HasGuildFeature(DCC_Guild:guild,
//     const feature[]);
// feature is a DCC_GUILD_FEATURE_* string constant; unknown
// feature strings simply return false.
AMX_DEFINE_NATIVE_IMPL(DCC_HasGuildFeature, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_HasGuildFeature", params, "ds");
	Guild_t const &guild = CachedGuildOrLog("DCC_HasGuildFeature",
		params[1]);
	if (!guild)
		return 0;
	return guild->HasFeature(amx_GetCppString(amx, params[2])) ? 1 : 0;
}

namespace
{
	// Shared CDN result writer: unlike the hash getters, a URL
	// that does not fit dest is an error (a truncated URL is
	// useless and would fail silently downstream).
	cell CdnUrlResult(AMX *amx, const char *native_name,
		std::string const &url, cell dest_param, cell size_param)
	{
		if (ClampDestSize(size_param)
			< static_cast<cell>(url.size()) + 1)
		{
			LogError(native_name, "dest is too small for the URL");
			return 0;
		}
		return SetStringResult(amx, dest_param, size_param, url);
	}

	// <prefix>/<id>/<hash> image (guild icon/splash/banner,
	// application icon/cover, team icon).
	cell HashCdnUrl(AMX *amx, cell *params, const char *native_name,
		const char *id_name, const char *prefix)
	{
		std::string const id = amx_GetCppString(amx, params[1]);
		std::string const hash = amx_GetCppString(amx, params[2]);
		std::string const format = amx_GetCppString(amx, params[3]);
		if (!ValidSnowflake(native_name, id_name, id))
			return 0;
		if (!dcc_cdn::IsValidImageHash(hash))
		{
			LogError(native_name,
				"invalid image hash (expected the hash from the "
				"Discord object, \"\" means the asset does not exist)");
			return 0;
		}
		std::string url;
		if (!dcc_cdn::BuildImageUrl(url,
				std::string(prefix) + "/" + id + "/" + hash, hash,
				format, static_cast<int>(params[4])))
		{
			LogError(native_name,
				"format must be \"\", png, jpg, webp or gif and "
				"size 0 or a power of two between 16 and 4096");
			return 0;
		}
		return CdnUrlResult(amx, native_name, url, params[5], params[6]);
	}

	// Cached-guild variant: id + hash come from the guild cache.
	cell CachedGuildCdnUrl(AMX *amx, cell *params,
		const char *native_name, const char *prefix,
		std::string const &(Guild::*hash_getter)() const)
	{
		Guild_t const &guild = CachedGuildOrLog(native_name, params[1]);
		if (!guild)
			return 0;
		std::string const &hash = (guild.get()->*hash_getter)();
		if (!dcc_cdn::IsValidImageHash(hash))
			return 0; // asset absent in the last guild payload
		std::string url;
		if (!dcc_cdn::BuildImageUrl(url,
				std::string(prefix) + "/" + guild->GetId() + "/" + hash,
				hash, amx_GetCppString(amx, params[2]),
				static_cast<int>(params[3])))
		{
			LogError(native_name,
				"format must be \"\", png, jpg, webp or gif and "
				"size 0 or a power of two between 16 and 4096");
			return 0;
		}
		return CdnUrlResult(amx, native_name, url, params[4], params[5]);
	}
}

// CDN string builders:
// (const id[], const hash[], const format[] = "", size = 0,
//  dest[], max_size = sizeof dest)
#define GUILD_CDN_NATIVE(native, id_name, prefix) \
	AMX_DEFINE_NATIVE_IMPL(native, 6) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "sssdrd"); \
		return HashCdnUrl(amx, params, #native, id_name, prefix); \
	}
GUILD_CDN_NATIVE(DCC_GetGuildIconCdnUrl, "guild_id", "icons")
GUILD_CDN_NATIVE(DCC_GetGuildSplashCdnUrl, "guild_id", "splashes")
GUILD_CDN_NATIVE(DCC_GetGuildDiscoverySplashCdnUrl, "guild_id",
	"discovery-splashes")
GUILD_CDN_NATIVE(DCC_GetGuildBannerCdnUrl, "guild_id", "banners")
GUILD_CDN_NATIVE(DCC_GetApplicationIconCdnUrl, "application_id",
	"app-icons")
GUILD_CDN_NATIVE(DCC_GetApplicationCoverCdnUrl, "application_id",
	"app-icons")
GUILD_CDN_NATIVE(DCC_GetTeamIconCdnUrl, "team_id", "team-icons")
#undef GUILD_CDN_NATIVE

// Cached variants:
// (DCC_Guild:guild, const format[] = "", size = 0, dest[],
//  max_size = sizeof dest); false when the guild has no such asset.
#define CACHED_GUILD_CDN_NATIVE(native, prefix, getter) \
	AMX_DEFINE_NATIVE_IMPL(native, 5) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "dsdrd"); \
		return CachedGuildCdnUrl(amx, params, #native, prefix, \
			&Guild::getter); \
	}
CACHED_GUILD_CDN_NATIVE(DCC_GetCachedGuildIconUrl, "icons", GetIcon)
CACHED_GUILD_CDN_NATIVE(DCC_GetCachedGuildSplashUrl, "splashes",
	GetSplash)
CACHED_GUILD_CDN_NATIVE(DCC_GetCachedGuildDiscoverySplashUrl,
	"discovery-splashes", GetDiscoverySplash)
CACHED_GUILD_CDN_NATIVE(DCC_GetCachedGuildBannerUrl, "banners",
	GetBanner)
#undef CACHED_GUILD_CDN_NATIVE

// native bool:DCC_GetEmojiCdnUrl(const emoji_id[],
//     bool:animated = false, const format[] = "", size = 0,
//     dest[], max_size = sizeof dest);
// Custom emoji: https://cdn.discordapp.com/emojis/{id}.png|gif|webp
AMX_DEFINE_NATIVE_IMPL(DCC_GetEmojiCdnUrl, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetEmojiCdnUrl", params,
		"sdsdrd");
	std::string const emoji_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetEmojiCdnUrl", "emoji_id", emoji_id))
		return 0;
	std::string url;
	if (!dcc_cdn::BuildImageUrl(url, "emojis/" + emoji_id, "",
			amx_GetCppString(amx, params[3]),
			static_cast<int>(params[4]), params[2] != 0))
	{
		LogError("DCC_GetEmojiCdnUrl",
			"format must be \"\", png, jpg, webp or gif and size 0 "
			"or a power of two between 16 and 4096");
		return 0;
	}
	return CdnUrlResult(amx, "DCC_GetEmojiCdnUrl", url, params[5],
		params[6]);
}

// native bool:DCC_GetStickerCdnUrl(const sticker_id[],
//     DCC_StickerFormat:format_type = DCC_STICKER_FORMAT_PNG,
//     size = 0, dest[], max_size = sizeof dest);
// PNG/APNG -> cdn.../stickers/{id}.png, LOTTIE -> .json (size
// must be 0), GIF -> media.discordapp.net/stickers/{id}.gif.
AMX_DEFINE_NATIVE_IMPL(DCC_GetStickerCdnUrl, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetStickerCdnUrl", params,
		"sddrd");
	std::string const sticker_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetStickerCdnUrl", "sticker_id",
			sticker_id))
		return 0;
	int const size = static_cast<int>(params[3]);
	if (!dcc_cdn::IsValidCdnSize(size))
	{
		LogError("DCC_GetStickerCdnUrl",
			"size must be 0 or a power of two between 16 and 4096");
		return 0;
	}
	std::string url;
	switch (params[2])
	{
	case 1: // DCC_STICKER_FORMAT_PNG
	case 2: // DCC_STICKER_FORMAT_APNG
		url = "https://cdn.discordapp.com/stickers/" + sticker_id
			+ ".png";
		break;
	case 3: // DCC_STICKER_FORMAT_LOTTIE
		if (size != 0)
		{
			LogError("DCC_GetStickerCdnUrl",
				"size does not apply to Lottie stickers");
			return 0;
		}
		url = "https://cdn.discordapp.com/stickers/" + sticker_id
			+ ".json";
		break;
	case 4: // DCC_STICKER_FORMAT_GIF (media proxy host)
		url = "https://media.discordapp.net/stickers/" + sticker_id
			+ ".gif";
		break;
	default:
		LogError("DCC_GetStickerCdnUrl",
			"format_type must be a DCC_STICKER_FORMAT_* value");
		return 0;
	}
	if (size != 0)
		url += "?size=" + std::to_string(size);
	return CdnUrlResult(amx, "DCC_GetStickerCdnUrl", url, params[4],
		params[5]);
}

// native bool:DCC_GetAttachmentCdnUrl(const channel_id[],
//     const attachment_id[], const filename[],
//     const ex[] = "", const is[] = "", const hm[] = "",
//     dest[], max_size = sizeof dest);
// Attachment URLs are signed since Dec 2023: the path alone
// (ex/is/hm all "") builds but Discord answers 404 for it. Pass
// the ex/is/hm values copied from a url/proxy_url Discord gave
// you to reconstruct a working signed URL; a signature cannot be
// minted locally. All three or none.
AMX_DEFINE_NATIVE_IMPL(DCC_GetAttachmentCdnUrl, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetAttachmentCdnUrl", params,
		"ssssssrd");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	std::string const attachment_id = amx_GetCppString(amx, params[2]);
	std::string const filename = amx_GetCppString(amx, params[3]);
	std::string const ex = amx_GetCppString(amx, params[4]);
	std::string const is = amx_GetCppString(amx, params[5]);
	std::string const hm = amx_GetCppString(amx, params[6]);
	if (!ValidSnowflake("DCC_GetAttachmentCdnUrl", "channel_id",
			channel_id)
		|| !ValidSnowflake("DCC_GetAttachmentCdnUrl",
			"attachment_id", attachment_id))
		return 0;
	if (filename.empty() || filename.size() > 255
		|| HasControlChars(filename)
		|| filename.find('/') != std::string::npos
		|| filename.find('\\') != std::string::npos)
	{
		LogError("DCC_GetAttachmentCdnUrl",
			"filename must be a plain file name (no path)");
		return 0;
	}
	auto const is_hex = [](std::string const &value,
		std::size_t max_length)
	{
		if (value.empty() || value.size() > max_length)
			return false;
		for (char const c : value)
		{
			bool const hex = (c >= '0' && c <= '9')
				|| (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
			if (!hex)
				return false;
		}
		return true;
	};
	bool const any_signature = !ex.empty() || !is.empty() || !hm.empty();
	if (any_signature
		&& (!is_hex(ex, 16) || !is_hex(is, 16) || !is_hex(hm, 128)))
	{
		LogError("DCC_GetAttachmentCdnUrl",
			"ex, is and hm must all be given as hex values copied "
			"from a Discord attachment URL (or all empty)");
		return 0;
	}
	std::string url = "https://cdn.discordapp.com/attachments/"
		+ channel_id + "/" + attachment_id + "/"
		+ utils::UrlEncodePathSegment(filename);
	if (any_signature)
		url += "?ex=" + ex + "&is=" + is + "&hm=" + hm;
	return CdnUrlResult(amx, "DCC_GetAttachmentCdnUrl", url, params[7],
		params[8]);
}

// Voice cache getters. False = nothing cached for that id yet
// (no event seen since connect); dest "" with true = cached and
// cleared (endpoint gone, status cleared, user left voice).

// native bool:DCC_GetCachedVoiceServerEndpoint(const guild_id[],
//     dest[], max_size = sizeof dest);
// Endpoint only; the voice token is never cached.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceServerEndpoint, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedVoiceServerEndpoint",
		params, "srd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetCachedVoiceServerEndpoint",
			"guild_id", guild_id))
		return 0;
	auto const *server =
		GuildManager::Get()->FindCachedVoiceServer(guild_id);
	if (server == nullptr)
		return 0;
	return SetStringResult(amx, params[2], params[3],
		server->Endpoint);
}

// native bool:DCC_GetCachedVoiceChannelStatus(const channel_id[],
//     dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceChannelStatus, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedVoiceChannelStatus",
		params, "srd");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetCachedVoiceChannelStatus",
			"channel_id", channel_id))
		return 0;
	auto const *channel =
		GuildManager::Get()->FindCachedVoiceChannel(channel_id);
	if (channel == nullptr || !channel->StatusKnown)
		return 0;
	return SetStringResult(amx, params[2], params[3], channel->Status);
}

// native bool:DCC_GetCachedVoiceChannelStartTime(
//     const channel_id[], dest[], max_size = sizeof dest);
// Text form as Discord sent it (unix seconds or ISO8601).
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceChannelStartTime, 3)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_GetCachedVoiceChannelStartTime", params, "srd");
	std::string const channel_id = amx_GetCppString(amx, params[1]);
	if (!ValidSnowflake("DCC_GetCachedVoiceChannelStartTime",
			"channel_id", channel_id))
		return 0;
	auto const *channel =
		GuildManager::Get()->FindCachedVoiceChannel(channel_id);
	if (channel == nullptr || !channel->VoiceStartTimeKnown)
		return 0;
	return SetStringResult(amx, params[2], params[3],
		channel->VoiceStartTime);
}

// native bool:DCC_GetCachedVoiceChannelId(const guild_id[],
//     const user_id[], dest[DCC_ID_SIZE], max_size = sizeof dest);
// dest "" = cached state says the user is not in voice.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceChannelId, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedVoiceChannelId",
		params, "ssrd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_GetCachedVoiceChannelId", "guild_id",
			guild_id)
		|| !ValidSnowflake("DCC_GetCachedVoiceChannelId", "user_id",
			user_id))
		return 0;
	auto const *state = GuildManager::Get()->FindCachedVoiceState(
		guild_id, user_id);
	if (state == nullptr)
		return 0;
	return SetStringResult(amx, params[3], params[4],
		state->ChannelId);
}

// native bool:DCC_GetCachedVoiceStateFlags(const guild_id[],
//     const user_id[], &flags);
// flags is a DCC_VOICE_STATE_* bitfield.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceStateFlags, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedVoiceStateFlags",
		params, "ssr");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_GetCachedVoiceStateFlags", "guild_id",
			guild_id)
		|| !ValidSnowflake("DCC_GetCachedVoiceStateFlags", "user_id",
			user_id))
		return 0;
	auto const *state = GuildManager::Get()->FindCachedVoiceState(
		guild_id, user_id);
	if (state == nullptr)
		return 0;
	return SetIntResult(amx, params[3], state->Flags);
}

// native bool:DCC_GetCachedVoiceRequestToSpeak(const guild_id[],
//     const user_id[], dest[], max_size = sizeof dest);
// Stage request-to-speak ISO8601 timestamp, "" = none.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedVoiceRequestToSpeak, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedVoiceRequestToSpeak",
		params, "ssrd");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const user_id = amx_GetCppString(amx, params[2]);
	if (!ValidSnowflake("DCC_GetCachedVoiceRequestToSpeak",
			"guild_id", guild_id)
		|| !ValidSnowflake("DCC_GetCachedVoiceRequestToSpeak",
			"user_id", user_id))
		return 0;
	auto const *state = GuildManager::Get()->FindCachedVoiceState(
		guild_id, user_id);
	if (state == nullptr)
		return 0;
	return SetStringResult(amx, params[3], params[4],
		state->RequestToSpeakTimestamp);
}

// Registration list for the integrator (see natives_guild.hpp).
const AMX_NATIVE_INFO guild_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_CreateGuild)
	AMX_DEFINE_NATIVE(DCC_FetchGuild)
	AMX_DEFINE_NATIVE(DCC_ModifyGuild)
	AMX_DEFINE_NATIVE(DCC_DeleteGuild)
	AMX_DEFINE_NATIVE(DCC_FetchGuildPreview)
	AMX_DEFINE_NATIVE(DCC_FetchGuildChannels)
	AMX_DEFINE_NATIVE(DCC_FetchGuildActiveThreads)
	AMX_DEFINE_NATIVE(DCC_FetchCurrentUserGuilds)
	AMX_DEFINE_NATIVE(DCC_FetchGuildBans)
	AMX_DEFINE_NATIVE(DCC_FetchGuildBan)
	AMX_DEFINE_NATIVE(DCC_CreateGuildBan)
	AMX_DEFINE_NATIVE(DCC_RemoveGuildBan)
	AMX_DEFINE_NATIVE(DCC_BulkBanGuildMembers)
	AMX_DEFINE_NATIVE(DCC_FetchGuildPruneCount)
	AMX_DEFINE_NATIVE(DCC_BeginGuildPrune)
	AMX_DEFINE_NATIVE(DCC_FetchGuildVanityUrl)
	AMX_DEFINE_NATIVE(DCC_FetchGuildWidget)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildWidget)
	AMX_DEFINE_NATIVE(DCC_FetchGuildWidgetJson)
	AMX_DEFINE_NATIVE(DCC_FetchGuildWelcomeScreen)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildWelcomeScreen)
	AMX_DEFINE_NATIVE(DCC_FetchGuildOnboarding)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildOnboarding)
	AMX_DEFINE_NATIVE(DCC_CreateGuildTemplate)
	AMX_DEFINE_NATIVE(DCC_FetchGuildTemplates)
	AMX_DEFINE_NATIVE(DCC_FetchGuildTemplate)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildTemplate)
	AMX_DEFINE_NATIVE(DCC_SyncGuildTemplate)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildTemplate)
	AMX_DEFINE_NATIVE(DCC_CreateGuildFromTemplate)
	AMX_DEFINE_NATIVE(DCC_FetchGuildIntegrations)
	AMX_DEFINE_NATIVE(DCC_DeleteGuildIntegration)
	AMX_DEFINE_NATIVE(DCC_FetchGuildAuditLog)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildMfaLevel)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildIncidentActions)
	AMX_DEFINE_NATIVE(DCC_FetchGuildInvites)
	AMX_DEFINE_NATIVE(DCC_FetchGuildVoiceRegions)
	AMX_DEFINE_NATIVE(DCC_FetchVoiceRegions)
	AMX_DEFINE_NATIVE(DCC_SearchGuildMessages)
	AMX_DEFINE_NATIVE(DCC_FetchGuildMemberVerification)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildMemberVerification)
	AMX_DEFINE_NATIVE(DCC_FetchGuildMemberPermissions)
	AMX_DEFINE_NATIVE(DCC_FetchGuildRolePermissions)
	AMX_DEFINE_NATIVE(DCC_GetGuildWidgetJsonUrl)
	AMX_DEFINE_NATIVE(DCC_GetGuildWidgetPngUrl)
	AMX_DEFINE_NATIVE(DCC_GetGuildDescription)
	AMX_DEFINE_NATIVE(DCC_GetGuildIcon)
	AMX_DEFINE_NATIVE(DCC_GetGuildBanner)
	AMX_DEFINE_NATIVE(DCC_GetGuildVanityUrlCode)
	AMX_DEFINE_NATIVE(DCC_GetGuildSystemChannelId)
	AMX_DEFINE_NATIVE(DCC_GetGuildVerificationLevel)
	AMX_DEFINE_NATIVE(DCC_GetGuildMfaLevel)
	AMX_DEFINE_NATIVE(DCC_GetGuildPremiumTier)
	AMX_DEFINE_NATIVE(DCC_GetGuildCachedMemberCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildEmojiCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildStickerCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildFeatureCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildFeature)
	AMX_DEFINE_NATIVE(DCC_IsGuildUserBanned)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildBanCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedInviteCount)
	AMX_DEFINE_NATIVE(DCC_GetCachedInviteGuild)
	AMX_DEFINE_NATIVE(DCC_GetCachedInviteChannel)
	AMX_DEFINE_NATIVE(DCC_GetGuildSplash)
	AMX_DEFINE_NATIVE(DCC_GetGuildDiscoverySplash)
	AMX_DEFINE_NATIVE(DCC_GetGuildPreferredLocale)
	AMX_DEFINE_NATIVE(DCC_GetGuildRulesChannelId)
	AMX_DEFINE_NATIVE(DCC_GetGuildPublicUpdatesChannelId)
	AMX_DEFINE_NATIVE(DCC_GetGuildAfkChannelId)
	AMX_DEFINE_NATIVE(DCC_GetGuildWidgetChannelId)
	AMX_DEFINE_NATIVE(DCC_GetGuildNsfwLevel)
	AMX_DEFINE_NATIVE(DCC_GetGuildExplicitContentFilter)
	AMX_DEFINE_NATIVE(DCC_GetGuildDefaultMessageNotifications)
	AMX_DEFINE_NATIVE(DCC_GetGuildAfkTimeout)
	AMX_DEFINE_NATIVE(DCC_GetGuildSystemChannelFlags)
	AMX_DEFINE_NATIVE(DCC_GetGuildApproximateMemberCount)
	AMX_DEFINE_NATIVE(DCC_GetGuildApproximatePresenceCount)
	AMX_DEFINE_NATIVE(DCC_IsGuildWidgetEnabled)
	AMX_DEFINE_NATIVE(DCC_IsGuildPremiumProgressBarEnabled)
	AMX_DEFINE_NATIVE(DCC_GetGuildFeatures)
	AMX_DEFINE_NATIVE(DCC_HasGuildFeature)
	AMX_DEFINE_NATIVE(DCC_GetGuildIconCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetGuildSplashCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetGuildDiscoverySplashCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetGuildBannerCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildIconUrl)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildSplashUrl)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildDiscoverySplashUrl)
	AMX_DEFINE_NATIVE(DCC_GetCachedGuildBannerUrl)
	AMX_DEFINE_NATIVE(DCC_GetEmojiCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetStickerCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetApplicationIconCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetApplicationCoverCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetTeamIconCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetAttachmentCdnUrl)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceServerEndpoint)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceChannelStatus)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceChannelStartTime)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceChannelId)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceStateFlags)
	AMX_DEFINE_NATIVE(DCC_GetCachedVoiceRequestToSpeak)
	{ NULL, NULL }
};
