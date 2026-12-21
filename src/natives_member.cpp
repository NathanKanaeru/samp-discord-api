#include "natives_member.hpp"

#include "Network.hpp"
#include "Guild.hpp"
#include "Channel.hpp"
#include "User.hpp"
#include "Role.hpp"
#include "Bot.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <atomic>
#include <cctype>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

using json = nlohmann::json;


// Member / role / user typed REST natives. See natives_member.hpp for
// the shared contract. Thread model (same as the rest of the plugin):
// natives run on the main thread and only validate + queue; the HTTP
// completion runs on the HTTP thread, where it parses the response
// and Dispatch()es cache mutation + the Pawn callback to the main
// thread. Request bodies are never logged: several of them carry
// OAuth2 access tokens (add member, group DM).

namespace
{
	constexpr std::size_t kMaxCallbackBody = 64 * 1024;
	constexpr std::size_t kMaxCacheParseBody = 8 * 1024 * 1024;
	constexpr std::size_t kMaxOptionsLength = 1024 * 1024;
	constexpr std::size_t kMaxAuditReasonLength = 512;
	constexpr std::size_t kMaxCallbackStringArg = 64 * 1024;
	constexpr std::size_t kMaxFormatLength = 64;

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

	void LogInvalid(const char *native_name, std::string const &what)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {}", native_name, what);
	}

	bool CheckSnowflake(const char *native_name, const char *what,
		std::string const &value)
	{
		if (utils::IsValidSnowflake(value))
			return true;
		LogInvalid(native_name, std::string(what)
			+ " must be a Discord snowflake id (decimal string)");
		return false;
	}

	// "" is allowed and means "not given" for optional snowflakes.
	bool CheckOptionalSnowflake(const char *native_name, const char *what,
		std::string const &value)
	{
		return value.empty() || CheckSnowflake(native_name, what, value);
	}

	bool CheckAuditReason(const char *native_name,
		std::string const &audit_reason)
	{
		if (audit_reason.size() <= kMaxAuditReasonLength
			&& !HasControlChars(audit_reason))
			return true;
		LogInvalid(native_name, "audit reason must be at most 512 "
			"characters without control characters");
		return false;
	}

	// OAuth2 access tokens travel inside request bodies; validate the
	// shape without ever logging the value.
	bool CheckAccessToken(const char *native_name,
		std::string const &token)
	{
		if (!token.empty() && token.size() <= 512
			&& !HasControlChars(token)
			&& token.find(' ') == std::string::npos)
			return true;
		LogInvalid(native_name, "access token must be 1..512 characters "
			"without spaces or control characters");
		return false;
	}

	bool CheckLimit(const char *native_name, cell limit, cell max_limit)
	{
		if (limit >= 1 && limit <= max_limit)
			return true;
		LogInvalid(native_name, "limit must be between 1 and "
			+ std::to_string(max_limit));
		return false;
	}

	// -----------------------------------------------------------------
	// (status, body[], ...) callback delivery.
	//
	// This mirrors the generic REST machinery in natives.cpp, which
	// lives in that TU's anonymous namespace and cannot be reused
	// from here. pawn_cb::Callback cannot prepend parameters to a
	// prepared callback, so the caller's format arguments are
	// snapshotted at native-call time and a synthetic
	// Callback::Prepare("is" + format) is built on the main thread
	// when the response arrives. Same known limitation as the
	// generic path: the generation check then covers the script
	// registration alive at response time (unloaded scripts are
	// dropped via pawn_cb::IsValidAmx; an AMX address reused by a
	// new script implementing the same public would receive it).
	// -----------------------------------------------------------------
	struct CallbackArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct MemberCallback
	{
		AMX *amx = nullptr;
		std::string name;
		std::string format;
		std::vector<CallbackArg> args; // one per format character
	};
	using MemberCallback_t = std::shared_ptr<MemberCallback>;

	// Empty callback name = fire-and-forget (out stays nullptr).
	bool PrepareMemberCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, MemberCallback_t &out)
	{
		out = nullptr;
		if (cb_name.empty())
			return true;
		if (cb_format.size() > kMaxFormatLength)
		{
			LogInvalid(native_name, "callback format is too long");
			return false;
		}
		if (cb_format.find('r') != std::string::npos)
		{
			LogInvalid(native_name, "'r' (reference) is not supported "
				"in REST callback formats; pass the value with "
				"'d'/'i'/'f'/'b' instead");
			return false;
		}

		pawn_cb::Error cb_error;
		auto validated = pawn_cb::Callback::Prepare(amx, cb_name.c_str(),
			cb_format.c_str(), params, param_offset, cb_error);
		if (cb_error || !validated)
		{
			LogInvalid(native_name,
				"could not prepare callback '" + cb_name + "'");
			return false;
		}

		auto cb = std::make_shared<MemberCallback>();
		cb->amx = amx;
		cb->name = cb_name;
		cb->format = cb_format;
		cb->args.reserve(cb_format.size());

		for (std::size_t i = 0; i < cb_format.size(); ++i)
		{
			cell const param = params[param_offset + static_cast<cell>(i)];
			CallbackArg arg;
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
				arg.kind = CallbackArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = CallbackArg::Kind::String;
				arg.string_value = amx_GetCppString(amx, param);
				if (arg.string_value.size() > kMaxCallbackStringArg)
				{
					LogInvalid(native_name,
						"callback string argument is too long");
					return false;
				}
				break;
			case 'a':
			{
				// Prepare() already verified the following 'd'/'i'
				// size specifier and its 1..2^20 range.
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
				arg.kind = CallbackArg::Kind::Array;
				arg.array_value.assign(array_address,
					array_address + *size_address);
				break;
			}
			default:
				return false; // unreachable: Prepare() validated it
			}
			cb->args.push_back(std::move(arg));
		}

		out = std::move(cb);
		return true;
	}

	// Main thread only.
	void DeliverMemberCallback(MemberCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb)
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping member callback '{}' for unloaded script",
					cb->name);
			return;
		}
		if (body.size() > kMaxCallbackBody)
			body.resize(kMaxCallbackBody);

		std::string const format = "is" + cb->format;

		// Materialise the arguments in AMX heap memory; halve the
		// body and retry when the heap is too small (scripts need
		// #pragma dynamic room for large responses).
		cell allot_addr = -1;
		cell *phys = nullptr;
		while (true)
		{
			std::size_t cells = 1 + body.size() + 1;
			for (auto const &arg : cb->args)
			{
				switch (arg.kind)
				{
				case CallbackArg::Kind::Cell:
					cells += 1;
					break;
				case CallbackArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case CallbackArg::Kind::Array:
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
						"member callback '{}': AMX heap too small for "
						"the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"member callback '{}': response body truncated "
					"to {} bytes to fit the AMX heap (consider "
					"#pragma dynamic)", cb->name, body.size());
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
			case CallbackArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case CallbackArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case CallbackArg::Kind::Array:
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
		auto prepared = pawn_cb::Callback::Prepare(cb->amx,
			cb->name.c_str(), format.c_str(), fake_params.data(), 1,
			cb_error);
		amx_Release(cb->amx, allot_addr); // Prepare() copied the values
		if (cb_error || !prepared)
		{
			static std::atomic<unsigned long long> s_Failed{0};
			if (ShouldLogSampled(s_Failed))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"member callback '{}': could not prepare delivery",
					cb->name);
			return;
		}
		prepared->Execute();
	}

	// -----------------------------------------------------------------
	// Cache refresh on 2xx, main thread, before the callback. Only
	// public manager APIs are used; the guild cache itself is not
	// modified beyond Guild::AddMember/UpdateMember/AddRole.
	// -----------------------------------------------------------------
	enum class CacheHook
	{
		None,
		Member,      // one guild member object (needs guild id)
		MemberList,  // array of guild member objects (needs guild id)
		Role,        // one role object (needs guild id)
		RoleList,    // array of role objects (needs guild id)
		User,        // one user object
		Channel,     // one channel object (DM / group DM)
	};

	void CacheMember(Guild_t const &guild, json const &member_json)
	{
		if (!guild || !member_json.is_object()
			|| UserManager::Peek() == nullptr)
			return;
		if (!utils::IsValidJson(member_json, "user",
				json::value_t::object))
			return;
		UserId_t const user_id =
			UserManager::Peek()->AddUser(member_json["user"]);
		if (user_id == INVALID_USER_ID)
			return;
		// AddMember() de-duplicates but does not refresh an existing
		// entry, so update in place when the member is already known.
		bool known = false;
		for (auto const &member : guild->GetMembers())
		{
			if (member.UserId == user_id)
			{
				known = true;
				break;
			}
		}
		if (known)
		{
			guild->UpdateMember(user_id, member_json);
		}
		else
		{
			Guild::Member member;
			member.UserId = user_id;
			member.Update(member_json);
			guild->AddMember(std::move(member));
		}
	}

	void CacheRole(Guild_t const &guild, json const &role_json)
	{
		if (!role_json.is_object() || RoleManager::Peek() == nullptr)
			return;
		Snowflake_t role_id;
		if (!utils::TryGetJsonString(role_json, "id", role_id))
			return;
		RoleId_t pawn_id = INVALID_ROLE_ID;
		Role_t const &existing = RoleManager::Peek()->FindRoleById(role_id);
		if (existing)
		{
			existing->Update(role_json);
			pawn_id = existing->GetPawnId();
		}
		else
		{
			pawn_id = RoleManager::Peek()->AddRole(role_json);
		}
		if (guild && pawn_id != INVALID_ROLE_ID)
			guild->AddRole(pawn_id);
	}

	void ApplyCacheHook(CacheHook hook, std::string const &guild_id,
		json const &data)
	{
		if (hook == CacheHook::None || data.is_discarded())
			return;
		Guild_t const *guild_ptr = nullptr;
		static Guild_t const invalid_guild;
		if (!guild_id.empty() && GuildManager::Peek() != nullptr)
			guild_ptr = &GuildManager::Peek()->FindGuildById(guild_id);
		Guild_t const &guild = guild_ptr != nullptr
			? *guild_ptr : invalid_guild;

		switch (hook)
		{
		case CacheHook::Member:
			CacheMember(guild, data);
			break;
		case CacheHook::MemberList:
			if (data.is_array())
				for (auto const &member_json : data)
					CacheMember(guild, member_json);
			break;
		case CacheHook::Role:
			CacheRole(guild, data);
			break;
		case CacheHook::RoleList:
			if (data.is_array())
				for (auto const &role_json : data)
					CacheRole(guild, role_json);
			break;
		case CacheHook::User:
			if (data.is_object() && UserManager::Peek() != nullptr)
				UserManager::Peek()->AddUser(data);
			break;
		case CacheHook::Channel:
			if (data.is_object() && ChannelManager::Peek() != nullptr)
				ChannelManager::Peek()->AddChannel(data);
			break;
		case CacheHook::None:
			break;
		}
	}

	// Queue one typed REST request. Returns 1 when queued (callback,
	// if any, then runs exactly once subject to the unload/dispatcher
	// caveats), 0 when rejected locally (callback not called).
	cell SendTypedRest(AMX *amx, cell *params, const char *native_name,
		std::string const &method, std::string const &path,
		std::string const &body, std::string const &audit_reason,
		CacheHook hook, std::string const &guild_id,
		cell callback_param)
	{
		if (!CheckAuditReason(native_name, audit_reason))
			return 0;
		if (Network::Peek() == nullptr)
		{
			LogInvalid(native_name, "network is not initialised");
			return 0;
		}

		MemberCallback_t cb;
		if (!PrepareMemberCallback(amx,
				amx_GetCppString(amx, params[callback_param]),
				amx_GetCppString(amx, params[callback_param + 1]),
				params, callback_param + 2, native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = audit_reason;
		Network::Get()->Http().Request(method, path, body,
			[cb, method, path, hook, guild_id](Http::Response response) {
				// HTTP thread: parse for the cache hook, truncate
				// the callback body, hand both to the main thread.
				if (!cb && hook == CacheHook::None)
				{
					if (response.status / 100 != 2)
					{
						static std::atomic<unsigned long long>
							s_Failed{0};
						if (ShouldLogSampled(s_Failed))
							Logger::Get()->Log(
								samplog_LogLevel::ERROR,
								"member REST {} {} failed: status {}",
								method, path, response.status);
					}
					return;
				}
				json parsed;
				if (hook != CacheHook::None
					&& response.status / 100 == 2
					&& response.body.size() <= kMaxCacheParseBody)
					parsed = utils::ParseJsonSafe(response.body);

				std::string body = std::move(response.body);
				std::size_t const nul = body.find('\0');
				if (nul != std::string::npos)
					body.resize(nul);
				if (body.size() > kMaxCallbackBody)
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"member REST {} {}: response body truncated "
						"from {} to {} bytes for the callback",
						method, path, body.size(), kMaxCallbackBody);
					body.resize(kMaxCallbackBody);
				}

				unsigned int const status = response.status;
				PawnDispatcher *dispatcher = PawnDispatcher::Peek();
				bool const queued = dispatcher != nullptr
					&& dispatcher->Dispatch(
						[cb, status, body, parsed, hook, guild_id]()
							mutable {
							if (status / 100 == 2)
								ApplyCacheHook(hook, guild_id, parsed);
							DeliverMemberCallback(cb, status,
								std::move(body));
						});
				if (!queued)
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"member REST {} {}: dispatcher queue "
						"full/stopped, callback dropped",
						method, path);
			},
			std::move(options));
		return 1;
	}

	// -----------------------------------------------------------------
	// options_json validation. Each endpoint declares its field set;
	// unknown keys and wrong types are rejected before sending.
	// -----------------------------------------------------------------
	enum class FieldKind
	{
		String,           // JSON string (length checked by caller rules)
		StringOrNull,
		Bool,
		Int,              // JSON integer (may be negative)
		UInt,             // JSON unsigned integer / non-negative
		SnowflakeOrNull,  // decimal id string or null (clear)
		SnowflakeArray,   // array of decimal id strings
		Permissions,      // decimal uint64 string
		DataUriOrNull,    // data:image/...;base64,... or null
		Iso8601OrNull,    // ISO8601 timestamp or null (clear)
		Object,           // JSON object (metadata; values checked)
	};

	struct FieldSpec
	{
		const char *name;
		FieldKind kind;
		std::size_t max_length; // for String/StringOrNull, 0 = no cap
	};

	bool IsValidDataUri(std::string const &value)
	{
		static const char *const prefixes[] = {
			"data:image/png;base64,",
			"data:image/jpeg;base64,",
			"data:image/gif;base64,",
			"data:image/webp;base64,",
		};
		std::size_t prefix_length = 0;
		for (const char *prefix : prefixes)
		{
			std::size_t const length = std::string(prefix).size();
			if (value.compare(0, length, prefix) == 0)
			{
				prefix_length = length;
				break;
			}
		}
		if (prefix_length == 0 || value.size() <= prefix_length)
			return false;
		for (std::size_t i = prefix_length; i < value.size(); ++i)
		{
			unsigned char const c =
				static_cast<unsigned char>(value[i]);
			bool const ok = (c >= 'A' && c <= 'Z')
				|| (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
				|| c == '+' || c == '/' || c == '=';
			if (!ok)
				return false;
		}
		return true;
	}

	// Loose ISO8601 shape check: YYYY-MM-DDTHH:MM:SS(.fff)?(Z|+HH:MM).
	// Discord remains the authority on the exact value/range.
	bool IsValidIso8601(std::string const &value)
	{
		auto digit = [&value](std::size_t i) {
			return i < value.size() && value[i] >= '0' && value[i] <= '9';
		};
		if (value.size() < 20)
			return false;
		for (std::size_t i = 0; i < 4; ++i)
			if (!digit(i))
				return false;
		if (value[4] != '-' || !digit(5) || !digit(6) || value[7] != '-'
			|| !digit(8) || !digit(9) || value[10] != 'T'
			|| !digit(11) || !digit(12) || value[13] != ':'
			|| !digit(14) || !digit(15) || value[16] != ':'
			|| !digit(17) || !digit(18))
			return false;
		std::size_t i = 19;
		if (i < value.size() && value[i] == '.')
		{
			++i;
			if (!digit(i))
				return false;
			while (digit(i))
				++i;
		}
		if (i < value.size() && value[i] == 'Z')
			return i + 1 == value.size();
		if (i + 6 == value.size()
			&& (value[i] == '+' || value[i] == '-')
			&& digit(i + 1) && digit(i + 2) && value[i + 3] == ':'
			&& digit(i + 4) && digit(i + 5))
			return true;
		return false;
	}

	bool CheckFieldValue(const char *native_name, FieldSpec const &spec,
		json const &value)
	{
		bool ok = false;
		switch (spec.kind)
		{
		case FieldKind::String:
			ok = value.is_string()
				&& !HasControlChars(value.get<std::string>())
				&& (spec.max_length == 0
					|| value.get<std::string>().size() <= spec.max_length);
			break;
		case FieldKind::StringOrNull:
			ok = value.is_null()
				|| (value.is_string()
					&& !HasControlChars(value.get<std::string>())
					&& (spec.max_length == 0
						|| value.get<std::string>().size()
							<= spec.max_length));
			break;
		case FieldKind::Bool:
			ok = value.is_boolean();
			break;
		case FieldKind::Int:
			ok = value.is_number_integer();
			break;
		case FieldKind::UInt:
			ok = value.is_number_unsigned()
				|| (value.is_number_integer()
					&& value.get<std::int64_t>() >= 0);
			break;
		case FieldKind::SnowflakeOrNull:
			ok = value.is_null()
				|| (value.is_string()
					&& utils::IsValidSnowflake(
						value.get<std::string>()));
			break;
		case FieldKind::SnowflakeArray:
			ok = value.is_array() && value.size() <= 250;
			if (ok)
			{
				for (auto const &entry : value)
				{
					if (!entry.is_string()
						|| !utils::IsValidSnowflake(
							entry.get<std::string>()))
					{
						ok = false;
						break;
					}
				}
			}
			break;
		case FieldKind::Permissions:
		{
			std::uint64_t parsed = 0;
			ok = value.is_string()
				&& utils::ParseSnowflake(value.get<std::string>(),
					parsed);
			break;
		}
		case FieldKind::DataUriOrNull:
			ok = value.is_null()
				|| (value.is_string()
					&& IsValidDataUri(value.get<std::string>()));
			break;
		case FieldKind::Iso8601OrNull:
			ok = value.is_null()
				|| (value.is_string()
					&& IsValidIso8601(value.get<std::string>()));
			break;
		case FieldKind::Object:
			ok = value.is_object() && value.size() <= 100;
			if (ok)
			{
				for (auto const &entry : value)
				{
					if (!entry.is_string() && !entry.is_number()
						&& !entry.is_boolean())
					{
						ok = false;
						break;
					}
				}
			}
			break;
		}
		if (!ok)
			LogInvalid(native_name, std::string("invalid value for "
				"option \"") + spec.name + "\"");
		return ok;
	}

	// Parse + validate an options_json argument. allow_empty permits
	// "" (treated as {}); otherwise at least one field is required so
	// a no-op PATCH is caught locally instead of hitting Discord.
	bool ParseOptions(const char *native_name, std::string const &text,
		std::vector<FieldSpec> const &specs, bool allow_empty,
		json &out)
	{
		out = json::object();
		if (text.empty())
		{
			if (allow_empty)
				return true;
			LogInvalid(native_name,
				"options_json must name at least one field to change");
			return false;
		}
		if (text.size() > kMaxOptionsLength)
		{
			LogInvalid(native_name, "options_json is too large");
			return false;
		}
		json parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_object())
		{
			LogInvalid(native_name,
				"options_json must be a JSON object string");
			return false;
		}
		if (parsed.empty() && !allow_empty)
		{
			LogInvalid(native_name,
				"options_json must name at least one field to change");
			return false;
		}
		for (auto it = parsed.begin(); it != parsed.end(); ++it)
		{
			FieldSpec const *spec = nullptr;
			for (auto const &candidate : specs)
			{
				if (it.key() == candidate.name)
				{
					spec = &candidate;
					break;
				}
			}
			if (spec == nullptr)
			{
				LogInvalid(native_name, "unknown option \""
					+ it.key() + "\" in options_json");
				return false;
			}
			if (!CheckFieldValue(native_name, *spec, it.value()))
				return false;
		}
		out = std::move(parsed);
		return true;
	}

	std::string DumpJson(json const &data)
	{
		std::string text;
		utils::TryDumpJson(data, text);
		return text;
	}

	std::string StrParam(AMX *amx, cell *params, cell index)
	{
		return amx_GetCppString(amx, params[index]);
	}
} // namespace


// ---------------------------------------------------------------------
// Guild members
// ---------------------------------------------------------------------

// native bool:DCC_FetchGuildMember(const guild_id[], const user_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/members/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildMember, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildMember", params, "ssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_FetchGuildMember", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_FetchGuildMember", "user_id", user_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_FetchGuildMember", "GET",
		"/guilds/" + guild_id + "/members/" + user_id, "", "",
		CacheHook::Member, guild_id, 3);
}

// native bool:DCC_ListGuildMembers(const guild_id[], limit = 100,
//     const after_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/members?limit=&after=  (limit 1..1000;
// after_id = last user id of the previous page, "" for the first)
AMX_DEFINE_NATIVE_IMPL(DCC_ListGuildMembers, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListGuildMembers", params, "sdsss");
	std::string const guild_id = StrParam(amx, params, 1);
	cell const limit = params[2];
	std::string const after_id = StrParam(amx, params, 3);
	if (!CheckSnowflake("DCC_ListGuildMembers", "guild_id", guild_id)
		|| !CheckLimit("DCC_ListGuildMembers", limit, 1000)
		|| !CheckOptionalSnowflake("DCC_ListGuildMembers", "after_id",
			after_id))
		return 0;
	std::string path = "/guilds/" + guild_id + "/members?limit="
		+ std::to_string(limit);
	if (!after_id.empty())
		path += "&after=" + after_id;
	return SendTypedRest(amx, params, "DCC_ListGuildMembers", "GET",
		path, "", "", CacheHook::MemberList, guild_id, 4);
}

// native bool:DCC_SearchGuildMembers(const guild_id[], const query[],
//     limit = 25, const callback[] = "", const format[] = "",
//     {Float, _}:...);
// GET /guilds/{guild.id}/members/search?query=&limit=  (limit 1..1000;
// query matches username/nickname prefixes)
AMX_DEFINE_NATIVE_IMPL(DCC_SearchGuildMembers, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SearchGuildMembers", params, "ssdss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const query = StrParam(amx, params, 2);
	cell const limit = params[3];
	if (!CheckSnowflake("DCC_SearchGuildMembers", "guild_id", guild_id)
		|| !CheckLimit("DCC_SearchGuildMembers", limit, 1000))
		return 0;
	if (query.empty() || query.size() > 100 || HasControlChars(query))
	{
		LogInvalid("DCC_SearchGuildMembers",
			"query must be 1..100 characters without control characters");
		return 0;
	}
	std::string const path = "/guilds/" + guild_id
		+ "/members/search?query=" + utils::UrlEncodeQueryValue(query)
		+ "&limit=" + std::to_string(limit);
	return SendTypedRest(amx, params, "DCC_SearchGuildMembers", "GET",
		path, "", "", CacheHook::MemberList, guild_id, 4);
}

// native bool:DCC_AddGuildMember(const guild_id[], const user_id[],
//     const access_token[], const options_json[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/members/{user.id}
// access_token is the user's OAuth2 token (scope guilds.join); a bot
// token alone cannot add members. options_json keys: nick (string,
// max 32), roles (array of role id strings), mute, deaf (bool).
// 201 = added (body is the member object), 204 = already a member.
AMX_DEFINE_NATIVE_IMPL(DCC_AddGuildMember, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddGuildMember", params,
		"sssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	std::string const access_token = StrParam(amx, params, 3);
	if (!CheckSnowflake("DCC_AddGuildMember", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_AddGuildMember", "user_id", user_id)
		|| !CheckAccessToken("DCC_AddGuildMember", access_token))
		return 0;
	json options;
	if (!ParseOptions("DCC_AddGuildMember", StrParam(amx, params, 4),
			{
				{ "nick", FieldKind::String, 32 },
				{ "roles", FieldKind::SnowflakeArray, 0 },
				{ "mute", FieldKind::Bool, 0 },
				{ "deaf", FieldKind::Bool, 0 },
			}, true, options))
		return 0;
	options["access_token"] = access_token;
	return SendTypedRest(amx, params, "DCC_AddGuildMember", "PUT",
		"/guilds/" + guild_id + "/members/" + user_id,
		DumpJson(options), StrParam(amx, params, 5),
		CacheHook::Member, guild_id, 6);
}

// native bool:DCC_ModifyGuildMember(const guild_id[], const user_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/members/{user.id}
// options_json keys: nick (string max 32 or null to clear), roles
// (array of role id strings, replaces all roles), mute, deaf (bool),
// channel_id (voice channel id string, or null to disconnect),
// communication_disabled_until (ISO8601 timestamp or null to lift a
// timeout; max 28 days), flags (unsigned int, DCC_MEMBER_FLAG_*).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildMember, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildMember", params,
		"ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_ModifyGuildMember", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_ModifyGuildMember", "user_id", user_id))
		return 0;
	json options;
	if (!ParseOptions("DCC_ModifyGuildMember", StrParam(amx, params, 3),
			{
				{ "nick", FieldKind::StringOrNull, 32 },
				{ "roles", FieldKind::SnowflakeArray, 0 },
				{ "mute", FieldKind::Bool, 0 },
				{ "deaf", FieldKind::Bool, 0 },
				{ "channel_id", FieldKind::SnowflakeOrNull, 0 },
				{ "communication_disabled_until",
					FieldKind::Iso8601OrNull, 0 },
				{ "flags", FieldKind::UInt, 0 },
			}, false, options))
		return 0;
	return SendTypedRest(amx, params, "DCC_ModifyGuildMember", "PATCH",
		"/guilds/" + guild_id + "/members/" + user_id,
		DumpJson(options), StrParam(amx, params, 4),
		CacheHook::Member, guild_id, 5);
}

// native bool:DCC_TimeoutGuildMember(const guild_id[],
//     const user_id[], const until[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Convenience wrapper over ModifyGuildMember's
// communication_disabled_until: until is an ISO8601 timestamp
// (e.g. "2026-12-22T12:00:00Z", max 28 days ahead) or "" to lift
// the timeout.
AMX_DEFINE_NATIVE_IMPL(DCC_TimeoutGuildMember, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_TimeoutGuildMember", params,
		"ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	std::string const until = StrParam(amx, params, 3);
	if (!CheckSnowflake("DCC_TimeoutGuildMember", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_TimeoutGuildMember", "user_id", user_id))
		return 0;
	json options = json::object();
	if (until.empty())
	{
		options["communication_disabled_until"] = nullptr;
	}
	else if (IsValidIso8601(until))
	{
		options["communication_disabled_until"] = until;
	}
	else
	{
		LogInvalid("DCC_TimeoutGuildMember", "until must be an ISO8601 "
			"timestamp (YYYY-MM-DDTHH:MM:SSZ) or \"\" to lift the "
			"timeout");
		return 0;
	}
	return SendTypedRest(amx, params, "DCC_TimeoutGuildMember", "PATCH",
		"/guilds/" + guild_id + "/members/" + user_id,
		DumpJson(options), StrParam(amx, params, 4),
		CacheHook::Member, guild_id, 5);
}

// native bool:DCC_ModifyCurrentGuildMember(const guild_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/members/@me  (the bot's own member object;
// replaces the deprecated .../members/@me/nick route that
// DCC_SetBotNickname still uses)
// options_json keys: nick (string max 32 or null), avatar, banner
// (data:image/...;base64,... URI or null), bio (string max 190 or
// null).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyCurrentGuildMember, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyCurrentGuildMember",
		params, "sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_ModifyCurrentGuildMember", "guild_id",
			guild_id))
		return 0;
	json options;
	if (!ParseOptions("DCC_ModifyCurrentGuildMember",
			StrParam(amx, params, 2),
			{
				{ "nick", FieldKind::StringOrNull, 32 },
				{ "avatar", FieldKind::DataUriOrNull, 0 },
				{ "banner", FieldKind::DataUriOrNull, 0 },
				{ "bio", FieldKind::StringOrNull, 190 },
			}, false, options))
		return 0;
	return SendTypedRest(amx, params, "DCC_ModifyCurrentGuildMember",
		"PATCH", "/guilds/" + guild_id + "/members/@me",
		DumpJson(options), StrParam(amx, params, 3),
		CacheHook::Member, guild_id, 4);
}

// native bool:DCC_FetchCurrentUserGuildMember(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /users/@me/guilds/{guild.id}/member
AMX_DEFINE_NATIVE_IMPL(DCC_FetchCurrentUserGuildMember, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchCurrentUserGuildMember",
		params, "sss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_FetchCurrentUserGuildMember", "guild_id",
			guild_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_FetchCurrentUserGuildMember",
		"GET", "/users/@me/guilds/" + guild_id + "/member", "", "",
		CacheHook::Member, guild_id, 2);
}

// native bool:DCC_KickGuildMember(const guild_id[], const user_id[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/members/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_KickGuildMember, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_KickGuildMember", params,
		"sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_KickGuildMember", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_KickGuildMember", "user_id", user_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_KickGuildMember", "DELETE",
		"/guilds/" + guild_id + "/members/" + user_id, "",
		StrParam(amx, params, 3), CacheHook::None, "", 4);
}

// native bool:DCC_AddGuildMemberRoleById(const guild_id[],
//     const user_id[], const role_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /guilds/{guild.id}/members/{user.id}/roles/{role.id}
AMX_DEFINE_NATIVE_IMPL(DCC_AddGuildMemberRoleById, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddGuildMemberRoleById", params,
		"ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	std::string const role_id = StrParam(amx, params, 3);
	if (!CheckSnowflake("DCC_AddGuildMemberRoleById", "guild_id",
			guild_id)
		|| !CheckSnowflake("DCC_AddGuildMemberRoleById", "user_id",
			user_id)
		|| !CheckSnowflake("DCC_AddGuildMemberRoleById", "role_id",
			role_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_AddGuildMemberRoleById",
		"PUT", "/guilds/" + guild_id + "/members/" + user_id
			+ "/roles/" + role_id,
		"", StrParam(amx, params, 4), CacheHook::None, "", 5);
}

// native bool:DCC_RemoveGuildMemberRoleById(const guild_id[],
//     const user_id[], const role_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/members/{user.id}/roles/{role.id}
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGuildMemberRoleById, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGuildMemberRoleById",
		params, "ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	std::string const role_id = StrParam(amx, params, 3);
	if (!CheckSnowflake("DCC_RemoveGuildMemberRoleById", "guild_id",
			guild_id)
		|| !CheckSnowflake("DCC_RemoveGuildMemberRoleById", "user_id",
			user_id)
		|| !CheckSnowflake("DCC_RemoveGuildMemberRoleById", "role_id",
			role_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_RemoveGuildMemberRoleById",
		"DELETE", "/guilds/" + guild_id + "/members/" + user_id
			+ "/roles/" + role_id,
		"", StrParam(amx, params, 4), CacheHook::None, "", 5);
}

// native bool:DCC_GetGuildVoiceState(const guild_id[],
//     const user_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/voice-states/{user.id}; user_id "" reads
// the bot's own voice state (.../voice-states/@me).
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildVoiceState, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildVoiceState", params,
		"ssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_GetGuildVoiceState", "guild_id", guild_id)
		|| !CheckOptionalSnowflake("DCC_GetGuildVoiceState", "user_id",
			user_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_GetGuildVoiceState", "GET",
		"/guilds/" + guild_id + "/voice-states/"
			+ (user_id.empty() ? std::string("@me") : user_id),
		"", "", CacheHook::None, "", 3);
}

// native bool:DCC_ModifyGuildVoiceState(const guild_id[],
//     const user_id[], const options_json[],
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/voice-states/{user.id}; user_id "" means
// @me. options_json keys: channel_id (stage channel id string; the
// bot must already be in it), suppress (bool; @me may only set it
// to false, others need MUTE_MEMBERS), request_to_speak_timestamp
// (ISO8601 or null; @me only).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildVoiceState, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildVoiceState", params,
		"ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_ModifyGuildVoiceState", "guild_id",
			guild_id)
		|| !CheckOptionalSnowflake("DCC_ModifyGuildVoiceState",
			"user_id", user_id))
		return 0;
	json options;
	if (!ParseOptions("DCC_ModifyGuildVoiceState",
			StrParam(amx, params, 3),
			{
				{ "channel_id", FieldKind::SnowflakeOrNull, 0 },
				{ "suppress", FieldKind::Bool, 0 },
				{ "request_to_speak_timestamp",
					FieldKind::Iso8601OrNull, 0 },
			}, false, options))
		return 0;
	return SendTypedRest(amx, params, "DCC_ModifyGuildVoiceState",
		"PATCH", "/guilds/" + guild_id + "/voice-states/"
			+ (user_id.empty() ? std::string("@me") : user_id),
		DumpJson(options), StrParam(amx, params, 4),
		CacheHook::None, "", 5);
}


// ---------------------------------------------------------------------
// Guild roles
// ---------------------------------------------------------------------

namespace
{
	// Shared option set for create/modify role. color is an integer
	// 0..0xFFFFFF (or null on modify to clear); permissions is the
	// decimal-string bitfield (see DCC_PermissionsToString).
	bool ParseRoleOptions(const char *native_name, std::string const &text,
		bool allow_empty, json &options)
	{
		if (!ParseOptions(native_name, text,
				{
					{ "name", FieldKind::String, 100 },
					{ "permissions", FieldKind::Permissions, 0 },
					{ "color", FieldKind::Int, 0 },
					{ "hoist", FieldKind::Bool, 0 },
					{ "mentionable", FieldKind::Bool, 0 },
					{ "icon", FieldKind::DataUriOrNull, 0 },
					{ "unicode_emoji", FieldKind::StringOrNull, 32 },
				}, allow_empty, options))
			return false;
		auto const color_it = options.find("color");
		if (color_it != options.end() && !color_it->is_null())
		{
			std::int64_t const color = color_it->get<std::int64_t>();
			if (color < 0 || color > 0xFFFFFF)
			{
				LogInvalid(native_name,
					"option \"color\" must be 0..16777215 or null");
				return false;
			}
		}
		auto const name_it = options.find("name");
		if (name_it != options.end()
			&& name_it->get<std::string>().empty())
		{
			LogInvalid(native_name, "option \"name\" must not be empty");
			return false;
		}
		return true;
	}
} // namespace

// native bool:DCC_ListGuildRoles(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/roles
AMX_DEFINE_NATIVE_IMPL(DCC_ListGuildRoles, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListGuildRoles", params, "sss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_ListGuildRoles", "guild_id", guild_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_ListGuildRoles", "GET",
		"/guilds/" + guild_id + "/roles", "", "",
		CacheHook::RoleList, guild_id, 2);
}

// native bool:DCC_FetchGuildRole(const guild_id[], const role_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/roles/{role.id}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildRole, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildRole", params, "ssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const role_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_FetchGuildRole", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_FetchGuildRole", "role_id", role_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_FetchGuildRole", "GET",
		"/guilds/" + guild_id + "/roles/" + role_id, "", "",
		CacheHook::Role, guild_id, 3);
}

// native bool:DCC_CreateGuildRoleEx(const guild_id[],
//     const options_json[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/roles with the full field set (the older
// DCC_CreateGuildRole only sends a name). options_json keys: name
// (string max 100), permissions (decimal string), color (int
// 0..0xFFFFFF), hoist, mentionable (bool), icon
// (data:image/...;base64,... URI or null), unicode_emoji (string or
// null). "" creates a default "new role".
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildRoleEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildRoleEx", params,
		"sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_CreateGuildRoleEx", "guild_id", guild_id))
		return 0;
	json options;
	if (!ParseRoleOptions("DCC_CreateGuildRoleEx",
			StrParam(amx, params, 2), true, options))
		return 0;
	return SendTypedRest(amx, params, "DCC_CreateGuildRoleEx", "POST",
		"/guilds/" + guild_id + "/roles", DumpJson(options),
		StrParam(amx, params, 3), CacheHook::Role, guild_id, 4);
}

// native bool:DCC_ModifyGuildRole(const guild_id[], const role_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/roles/{role.id}; same options_json keys
// as DCC_CreateGuildRoleEx (color/icon/unicode_emoji accept null to
// clear).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildRole, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildRole", params,
		"ssssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const role_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_ModifyGuildRole", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_ModifyGuildRole", "role_id", role_id))
		return 0;
	json options;
	if (!ParseRoleOptions("DCC_ModifyGuildRole",
			StrParam(amx, params, 3), false, options))
		return 0;
	return SendTypedRest(amx, params, "DCC_ModifyGuildRole", "PATCH",
		"/guilds/" + guild_id + "/roles/" + role_id,
		DumpJson(options), StrParam(amx, params, 4),
		CacheHook::Role, guild_id, 5);
}

// native bool:DCC_DeleteGuildRoleById(const guild_id[],
//     const role_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /guilds/{guild.id}/roles/{role.id}
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteGuildRoleById, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteGuildRoleById", params,
		"sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const role_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_DeleteGuildRoleById", "guild_id", guild_id)
		|| !CheckSnowflake("DCC_DeleteGuildRoleById", "role_id", role_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_DeleteGuildRoleById",
		"DELETE", "/guilds/" + guild_id + "/roles/" + role_id, "",
		StrParam(amx, params, 3), CacheHook::None, "", 4);
}

// native bool:DCC_ModifyGuildRolePositions(const guild_id[],
//     const positions_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/roles -- bulk position update.
// positions_json is a JSON array of {"id": role_id, "position": n}
// objects (1..250 entries); the response body is the full role list.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildRolePositions, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildRolePositions",
		params, "sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const positions_text = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_ModifyGuildRolePositions", "guild_id",
			guild_id))
		return 0;
	if (positions_text.empty()
		|| positions_text.size() > kMaxOptionsLength)
	{
		LogInvalid("DCC_ModifyGuildRolePositions",
			"positions_json must be a JSON array string");
		return 0;
	}
	json positions = utils::ParseJsonSafe(positions_text);
	if (positions.is_discarded() || !positions.is_array()
		|| positions.empty() || positions.size() > 250)
	{
		LogInvalid("DCC_ModifyGuildRolePositions",
			"positions_json must be a JSON array of 1..250 "
			"{\"id\",\"position\"} objects");
		return 0;
	}
	for (auto const &entry : positions)
	{
		std::string role_id;
		std::int64_t position = -1;
		if (!entry.is_object() || entry.size() != 2
			|| !utils::TryGetJsonString(entry, "id", role_id)
			|| !utils::IsValidSnowflake(role_id)
			|| !utils::TryGetJsonInt(entry, "position", position)
			|| position < 0 || position > 10000)
		{
			LogInvalid("DCC_ModifyGuildRolePositions",
				"each positions_json entry must be exactly "
				"{\"id\": role_id, \"position\": 0..10000}");
			return 0;
		}
	}
	return SendTypedRest(amx, params, "DCC_ModifyGuildRolePositions",
		"PATCH", "/guilds/" + guild_id + "/roles",
		DumpJson(positions), StrParam(amx, params, 3),
		CacheHook::RoleList, guild_id, 4);
}

// native bool:DCC_GetGuildRoleMemberCounts(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/roles/member-counts -- body is an object
// mapping role id -> member count. (Discord has no endpoint listing
// the member ids of one role; derive those from
// DCC_ListGuildMembers if needed.)
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildRoleMemberCounts, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildRoleMemberCounts",
		params, "sss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_GetGuildRoleMemberCounts", "guild_id",
			guild_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_GetGuildRoleMemberCounts",
		"GET", "/guilds/" + guild_id + "/roles/member-counts", "", "",
		CacheHook::None, "", 2);
}


// ---------------------------------------------------------------------
// Users, DM / group DM, application role connection
// ---------------------------------------------------------------------

// native bool:DCC_FetchUser(const user_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /users/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_FetchUser, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchUser", params, "sss");
	std::string const user_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_FetchUser", "user_id", user_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_FetchUser", "GET",
		"/users/" + user_id, "", "", CacheHook::User, "", 2);
}

// native bool:DCC_FetchCurrentUser(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /users/@me
AMX_DEFINE_NATIVE_IMPL(DCC_FetchCurrentUser, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchCurrentUser", params, "ss");
	return SendTypedRest(amx, params, "DCC_FetchCurrentUser", "GET",
		"/users/@me", "", "", CacheHook::User, "", 1);
}

// native bool:DCC_ModifyCurrentUser(const options_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /users/@me. options_json keys: username (string max 32),
// avatar, banner (data:image/...;base64,... URI or null to clear).
// Discord rate-limits bot username/avatar changes heavily.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyCurrentUser, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyCurrentUser", params,
		"sss");
	json options;
	if (!ParseOptions("DCC_ModifyCurrentUser", StrParam(amx, params, 1),
			{
				{ "username", FieldKind::String, 32 },
				{ "avatar", FieldKind::DataUriOrNull, 0 },
				{ "banner", FieldKind::DataUriOrNull, 0 },
			}, false, options))
		return 0;
	auto const username_it = options.find("username");
	if (username_it != options.end()
		&& username_it->get<std::string>().size() < 2)
	{
		LogInvalid("DCC_ModifyCurrentUser",
			"option \"username\" must be at least 2 characters");
		return 0;
	}
	return SendTypedRest(amx, params, "DCC_ModifyCurrentUser", "PATCH",
		"/users/@me", DumpJson(options), "", CacheHook::User, "", 2);
}

// native bool:DCC_ListCurrentUserGuilds(limit = 200,
//     const before_id[] = "", const after_id[] = "",
//     bool:with_counts = false, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /users/@me/guilds?limit=&before=&after=&with_counts=
// (limit 1..200; before/after are guild id cursors)
AMX_DEFINE_NATIVE_IMPL(DCC_ListCurrentUserGuilds, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListCurrentUserGuilds", params,
		"dssdss");
	cell const limit = params[1];
	std::string const before_id = StrParam(amx, params, 2);
	std::string const after_id = StrParam(amx, params, 3);
	bool const with_counts = params[4] != 0;
	if (!CheckLimit("DCC_ListCurrentUserGuilds", limit, 200)
		|| !CheckOptionalSnowflake("DCC_ListCurrentUserGuilds",
			"before_id", before_id)
		|| !CheckOptionalSnowflake("DCC_ListCurrentUserGuilds",
			"after_id", after_id))
		return 0;
	std::string path = "/users/@me/guilds?limit="
		+ std::to_string(limit);
	if (!before_id.empty())
		path += "&before=" + before_id;
	if (!after_id.empty())
		path += "&after=" + after_id;
	if (with_counts)
		path += "&with_counts=true";
	return SendTypedRest(amx, params, "DCC_ListCurrentUserGuilds",
		"GET", path, "", "", CacheHook::None, "", 5);
}

// native bool:DCC_LeaveGuild(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /users/@me/guilds/{guild.id}
AMX_DEFINE_NATIVE_IMPL(DCC_LeaveGuild, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LeaveGuild", params, "sss");
	std::string const guild_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_LeaveGuild", "guild_id", guild_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_LeaveGuild", "DELETE",
		"/users/@me/guilds/" + guild_id, "", "", CacheHook::None, "",
		2);
}

// native bool:DCC_CreateDMChannel(const user_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /users/@me/channels {"recipient_id": user_id}. The created
// channel is cached before the callback; its id is in the body
// (DCC_JsonGetString(body, "id", ...)). The older handle-based
// DCC_CreatePrivateChannel/DCC_GetCreatedPrivateChannel pair is
// unchanged.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateDMChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateDMChannel", params, "sss");
	std::string const user_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_CreateDMChannel", "user_id", user_id))
		return 0;
	json body = { { "recipient_id", user_id } };
	return SendTypedRest(amx, params, "DCC_CreateDMChannel", "POST",
		"/users/@me/channels", DumpJson(body), "", CacheHook::Channel,
		"", 2);
}

// native bool:DCC_CreateGroupDMChannel(const access_tokens_json[],
//     const nicks_json[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /users/@me/channels {"access_tokens": [...], "nicks": {...}}
// access_tokens_json is a JSON array of the recipients' OAuth2
// access tokens (scope gdm.join, 1..10 entries); nicks_json is an
// optional JSON object mapping user id -> nickname. Tokens are
// validated for shape only and never logged.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGroupDMChannel, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGroupDMChannel", params,
		"ssss");
	std::string const tokens_text = StrParam(amx, params, 1);
	std::string const nicks_text = StrParam(amx, params, 2);
	if (tokens_text.empty() || tokens_text.size() > kMaxOptionsLength)
	{
		LogInvalid("DCC_CreateGroupDMChannel",
			"access_tokens_json must be a JSON array of OAuth2 tokens");
		return 0;
	}
	json tokens = utils::ParseJsonSafe(tokens_text);
	if (tokens.is_discarded() || !tokens.is_array() || tokens.empty()
		|| tokens.size() > 10)
	{
		LogInvalid("DCC_CreateGroupDMChannel",
			"access_tokens_json must be a JSON array of 1..10 tokens");
		return 0;
	}
	for (auto const &token : tokens)
	{
		if (!token.is_string()
			|| !CheckAccessToken("DCC_CreateGroupDMChannel",
				token.get<std::string>()))
			return 0;
	}
	json body = { { "access_tokens", tokens } };
	if (!nicks_text.empty())
	{
		json nicks = utils::ParseJsonSafe(nicks_text);
		if (nicks.is_discarded() || !nicks.is_object()
			|| nicks.size() > 10)
		{
			LogInvalid("DCC_CreateGroupDMChannel",
				"nicks_json must be a JSON object mapping user id "
				"to nickname");
			return 0;
		}
		for (auto it = nicks.begin(); it != nicks.end(); ++it)
		{
			if (!utils::IsValidSnowflake(it.key())
				|| !it.value().is_string()
				|| it.value().get<std::string>().size() > 32
				|| HasControlChars(it.value().get<std::string>()))
			{
				LogInvalid("DCC_CreateGroupDMChannel",
					"nicks_json keys must be user ids and values "
					"nicknames of at most 32 characters");
				return 0;
			}
		}
		body["nicks"] = std::move(nicks);
	}
	return SendTypedRest(amx, params, "DCC_CreateGroupDMChannel",
		"POST", "/users/@me/channels", DumpJson(body), "",
		CacheHook::Channel, "", 3);
}

// native bool:DCC_AddGroupDMRecipient(const channel_id[],
//     const user_id[], const access_token[], const nick[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /channels/{channel.id}/recipients/{user.id} -- access_token
// is the recipient's OAuth2 token (scope gdm.join).
AMX_DEFINE_NATIVE_IMPL(DCC_AddGroupDMRecipient, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddGroupDMRecipient", params,
		"ssssss");
	std::string const channel_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	std::string const access_token = StrParam(amx, params, 3);
	std::string const nick = StrParam(amx, params, 4);
	if (!CheckSnowflake("DCC_AddGroupDMRecipient", "channel_id",
			channel_id)
		|| !CheckSnowflake("DCC_AddGroupDMRecipient", "user_id",
			user_id)
		|| !CheckAccessToken("DCC_AddGroupDMRecipient", access_token))
		return 0;
	if (nick.size() > 32 || HasControlChars(nick))
	{
		LogInvalid("DCC_AddGroupDMRecipient",
			"nick must be at most 32 characters without control "
			"characters");
		return 0;
	}
	json body = { { "access_token", access_token } };
	if (!nick.empty())
		body["nick"] = nick;
	return SendTypedRest(amx, params, "DCC_AddGroupDMRecipient", "PUT",
		"/channels/" + channel_id + "/recipients/" + user_id,
		DumpJson(body), "", CacheHook::None, "", 5);
}

// native bool:DCC_RemoveGroupDMRecipient(const channel_id[],
//     const user_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /channels/{channel.id}/recipients/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGroupDMRecipient, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGroupDMRecipient", params,
		"ssss");
	std::string const channel_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_RemoveGroupDMRecipient", "channel_id",
			channel_id)
		|| !CheckSnowflake("DCC_RemoveGroupDMRecipient", "user_id",
			user_id))
		return 0;
	return SendTypedRest(amx, params, "DCC_RemoveGroupDMRecipient",
		"DELETE", "/channels/" + channel_id + "/recipients/" + user_id,
		"", "", CacheHook::None, "", 3);
}

// native bool:DCC_ListCurrentUserConnections(const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /users/@me/connections. NOTE: Discord requires an OAuth2 user
// token (scope connections) for this route; with the plugin's bot
// token it is expected to answer 401. It is provided so the typed
// surface is complete and the status is visible in the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_ListCurrentUserConnections, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListCurrentUserConnections",
		params, "ss");
	return SendTypedRest(amx, params, "DCC_ListCurrentUserConnections",
		"GET", "/users/@me/connections", "", "", CacheHook::None, "",
		1);
}

// native bool:DCC_GetApplicationRoleConnection(
//     const application_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /users/@me/applications/{application.id}/role-connection.
// NOTE: requires an OAuth2 user token (scope
// role_connections.write); a bot token is expected to answer 401.
AMX_DEFINE_NATIVE_IMPL(DCC_GetApplicationRoleConnection, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetApplicationRoleConnection",
		params, "sss");
	std::string const application_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_GetApplicationRoleConnection",
			"application_id", application_id))
		return 0;
	return SendTypedRest(amx, params,
		"DCC_GetApplicationRoleConnection", "GET",
		"/users/@me/applications/" + application_id
			+ "/role-connection",
		"", "", CacheHook::None, "", 2);
}

// native bool:DCC_UpdateApplicationRoleConnection(
//     const application_id[], const options_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /users/@me/applications/{application.id}/role-connection.
// options_json keys: platform_name (string max 50),
// platform_username (string max 100), metadata (object whose values
// are strings, numbers or booleans). Same OAuth2 caveat as the
// getter above.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateApplicationRoleConnection, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UpdateApplicationRoleConnection",
		params, "ssss");
	std::string const application_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_UpdateApplicationRoleConnection",
			"application_id", application_id))
		return 0;
	json options;
	if (!ParseOptions("DCC_UpdateApplicationRoleConnection",
			StrParam(amx, params, 2),
			{
				{ "platform_name", FieldKind::String, 50 },
				{ "platform_username", FieldKind::String, 100 },
				{ "metadata", FieldKind::Object, 0 },
			}, false, options))
		return 0;
	return SendTypedRest(amx, params,
		"DCC_UpdateApplicationRoleConnection", "PUT",
		"/users/@me/applications/" + application_id
			+ "/role-connection",
		DumpJson(options), "", CacheHook::None, "", 3);
}

// native bool:DCC_DeleteApplicationRoleConnection(
//     const application_id[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /users/@me/applications/{application.id}/role-connection.
// Same OAuth2 caveat as the getter above.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteApplicationRoleConnection, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteApplicationRoleConnection",
		params, "sss");
	std::string const application_id = StrParam(amx, params, 1);
	if (!CheckSnowflake("DCC_DeleteApplicationRoleConnection",
			"application_id", application_id))
		return 0;
	return SendTypedRest(amx, params,
		"DCC_DeleteApplicationRoleConnection", "DELETE",
		"/users/@me/applications/" + application_id
			+ "/role-connection",
		"", "", CacheHook::None, "", 2);
}


// ---------------------------------------------------------------------
// Synchronous cache getters for role/user fields that the original
// surface did not expose. Same conventions as the existing getters:
// return false on an invalid handle, string destinations are
// truncated to max_size.
// ---------------------------------------------------------------------

namespace
{
	bool WriteStringOut(AMX *amx, cell *params, cell dest_param,
		cell size_param, std::string const &value)
	{
		return amx_SetCppString(amx, params[dest_param], value,
			ClampDestSize(params[size_param])) == AMX_ERR_NONE;
	}

	bool WriteCellOut(AMX *amx, cell *params, cell ref_param, cell value)
	{
		cell *dest = nullptr;
		if (amx_GetAddr(amx, params[ref_param], &dest) != AMX_ERR_NONE
			|| dest == nullptr)
			return false;
		*dest = value;
		return true;
	}

	// Split a 64-bit value into the (low, high) cell pair used by
	// the permission helpers. Bit patterns are preserved; a set
	// bit 31 simply makes the low cell negative in Pawn.
	void SplitU64(std::uint64_t value, cell &low, cell &high)
	{
		low = static_cast<cell>(
			static_cast<std::uint32_t>(value & 0xFFFFFFFFu));
		high = static_cast<cell>(
			static_cast<std::uint32_t>(value >> 32));
	}

	std::uint64_t JoinU64(cell low, cell high)
	{
		return (static_cast<std::uint64_t>(
				static_cast<std::uint32_t>(high)) << 32)
			| static_cast<std::uint32_t>(low);
	}
} // namespace

// native bool:DCC_IsRoleManaged(DCC_Role:role, &bool:is_managed);
AMX_DEFINE_NATIVE_IMPL(DCC_IsRoleManaged, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsRoleManaged", params, "dr");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role)
		return 0;
	return WriteCellOut(amx, params, 2, role->IsManaged() ? 1 : 0)
		? 1 : 0;
}

// native bool:DCC_GetRoleIcon(DCC_Role:role, dest[],
//     max_size = sizeof dest);
// Icon hash ("" when the role has no icon); build the CDN URL as
// https://cdn.discordapp.com/role-icons/{role_id}/{icon}.png
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleIcon, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleIcon", params, "drd");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role)
		return 0;
	return WriteStringOut(amx, params, 2, 3, role->GetIcon()) ? 1 : 0;
}

// native bool:DCC_GetRoleUnicodeEmoji(DCC_Role:role, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleUnicodeEmoji, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleUnicodeEmoji", params,
		"drd");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role)
		return 0;
	return WriteStringOut(amx, params, 2, 3, role->GetUnicodeEmoji())
		? 1 : 0;
}

// native bool:DCC_GetRoleFlags(DCC_Role:role, &flags_low,
//     &flags_high);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleFlags, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleFlags", params, "drr");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role)
		return 0;
	cell low = 0, high = 0;
	SplitU64(role->GetFlags(), low, high);
	return (WriteCellOut(amx, params, 2, low)
		&& WriteCellOut(amx, params, 3, high)) ? 1 : 0;
}

// native bool:DCC_GetRoleTags(DCC_Role:role, dest[],
//     max_size = sizeof dest);
// Compact JSON of the role "tags" object ("" when absent), e.g.
// {"bot_id":"..."} for integration-managed roles.
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleTags, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleTags", params, "drd");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role)
		return 0;
	return WriteStringOut(amx, params, 2, 3, role->GetTagsJson())
		? 1 : 0;
}

// native bool:DCC_GetUserGlobalName(DCC_User:user, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserGlobalName, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserGlobalName", params,
		"drd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteStringOut(amx, params, 2, 3, user->GetGlobalName())
		? 1 : 0;
}

// native bool:DCC_GetUserAvatar(DCC_User:user, dest[],
//     max_size = sizeof dest);
// Avatar hash ("" when none); CDN URL:
// https://cdn.discordapp.com/avatars/{user_id}/{avatar}.png
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserAvatar, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserAvatar", params, "drd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteStringOut(amx, params, 2, 3, user->GetAvatar()) ? 1 : 0;
}

// native bool:DCC_GetUserBanner(DCC_User:user, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserBanner, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserBanner", params, "drd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteStringOut(amx, params, 2, 3, user->GetBanner()) ? 1 : 0;
}

// native bool:DCC_GetUserAccentColor(DCC_User:user, &color);
// color is -1 when Discord has no accent color for the user.
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserAccentColor, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserAccentColor", params,
		"dr");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteCellOut(amx, params, 2, user->GetAccentColor()) ? 1 : 0;
}

// native bool:DCC_GetUserFlags(DCC_User:user, &flags_low,
//     &flags_high);
// DCC_USER_FLAG_* bitfield as a (low, high) pair.
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserFlags, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserFlags", params, "drr");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	cell low = 0, high = 0;
	SplitU64(user->GetFlags(), low, high);
	return (WriteCellOut(amx, params, 2, low)
		&& WriteCellOut(amx, params, 3, high)) ? 1 : 0;
}

// native bool:DCC_GetUserPublicFlags(DCC_User:user, &flags_low,
//     &flags_high);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserPublicFlags, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserPublicFlags", params,
		"drr");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	cell low = 0, high = 0;
	SplitU64(user->GetPublicFlags(), low, high);
	return (WriteCellOut(amx, params, 2, low)
		&& WriteCellOut(amx, params, 3, high)) ? 1 : 0;
}

// native bool:DCC_GetUserPremiumType(DCC_User:user, &premium_type);
// 0 = none, 1 = Nitro Classic, 2 = Nitro, 3 = Nitro Basic.
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserPremiumType, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserPremiumType", params,
		"dr");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteCellOut(amx, params, 2, user->GetPremiumType()) ? 1 : 0;
}


// ---------------------------------------------------------------------
// Permission bitfield helpers (synchronous).
//
// Discord permissions are a 64-bit bitfield sent as a decimal
// string; a Pawn cell holds 32 bits. The constants in
// member.inc.txt therefore come in _LO/_HI pairs, e.g.
//   DCC_PermissionHas(perms, DCC_PERMISSION_KICK_MEMBERS_LO,
//       DCC_PERMISSION_KICK_MEMBERS_HI)
// Combine several permissions by OR-ing the _LO parts together and
// the _HI parts together. Note DCC_GetRolePermissions (existing)
// returns (&perm_high, &perm_low) -- the opposite order.
// ---------------------------------------------------------------------

// native bool:DCC_PermissionHas(const permissions[],
//     permission_low, permission_high);
// True when every bit of (permission_low, permission_high) is set
// in the decimal-string bitfield. A zero permission is vacuously
// true; an unparseable permissions string is false.
AMX_DEFINE_NATIVE_IMPL(DCC_PermissionHas, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PermissionHas", params, "sdd");
	std::uint64_t permissions = 0;
	if (!utils::ParseSnowflake(StrParam(amx, params, 1), permissions))
		return 0;
	std::uint64_t const wanted = JoinU64(params[2], params[3]);
	return (permissions & wanted) == wanted ? 1 : 0;
}

// native bool:DCC_PermissionHasAny(const permissions[],
//     permission_low, permission_high);
// True when at least one bit of the pair is set.
AMX_DEFINE_NATIVE_IMPL(DCC_PermissionHasAny, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PermissionHasAny", params,
		"sdd");
	std::uint64_t permissions = 0;
	if (!utils::ParseSnowflake(StrParam(amx, params, 1), permissions))
		return 0;
	std::uint64_t const wanted = JoinU64(params[2], params[3]);
	return (permissions & wanted) != 0 ? 1 : 0;
}

// native bool:DCC_PermissionsToString(permission_low,
//     permission_high, dest[], max_size = sizeof dest);
// Writes the decimal string Discord expects in "permissions"
// fields (dest needs 21 cells for the full uint64 range).
AMX_DEFINE_NATIVE_IMPL(DCC_PermissionsToString, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PermissionsToString", params,
		"ddrd");
	std::string const text =
		std::to_string(JoinU64(params[1], params[2]));
	if (ClampDestSize(params[4])
		< static_cast<cell>(text.size()) + 1)
		return 0;
	return WriteStringOut(amx, params, 3, 4, text) ? 1 : 0;
}

// native bool:DCC_PermissionsFromString(const permissions[],
//     &permission_low, &permission_high);
AMX_DEFINE_NATIVE_IMPL(DCC_PermissionsFromString, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PermissionsFromString", params,
		"srr");
	std::uint64_t permissions = 0;
	if (!utils::ParseSnowflake(StrParam(amx, params, 1), permissions))
		return 0;
	cell low = 0, high = 0;
	SplitU64(permissions, low, high);
	return (WriteCellOut(amx, params, 2, low)
		&& WriteCellOut(amx, params, 3, high)) ? 1 : 0;
}


// ---------------------------------------------------------------------
// Wave C4: member/user cache fields and CDN URL builders.
// Synchronous; no request is sent. CDN format "" = auto (a_ hash ->
// gif, else png), else png/jpg/webp/gif; size 0 = none, else a
// power of two between 16 and 4096 (see dcc_cdn in Guild.hpp).
// ---------------------------------------------------------------------

namespace
{
	Guild::Member const *CachedMemberOrNull(cell guild_pawn_id,
		cell user_pawn_id)
	{
		if (GuildManager::Peek() == nullptr)
			return nullptr;
		Guild_t const &guild =
			GuildManager::Peek()->FindGuild(guild_pawn_id);
		if (!guild)
			return nullptr;
		return guild->FindMemberByUserId(user_pawn_id);
	}

	// A truncated URL is useless: dest too small is an error.
	bool WriteCdnUrlOut(AMX *amx, cell *params, cell dest_param,
		cell size_param, std::string const &url,
		const char *native_name)
	{
		if (ClampDestSize(params[size_param])
			< static_cast<cell>(url.size()) + 1)
		{
			LogInvalid(native_name, "dest is too small for the URL");
			return false;
		}
		return WriteStringOut(amx, params, dest_param, size_param, url);
	}

	bool BuildHashCdnUrl(const char *native_name,
		std::string const &path, std::string const &hash,
		std::string const &format, cell size, std::string &url)
	{
		if (!dcc_cdn::IsValidImageHash(hash))
		{
			LogInvalid(native_name,
				"invalid image hash (expected the hash from the "
				"Discord object, \"\" means the asset does not exist)");
			return false;
		}
		if (!dcc_cdn::BuildImageUrl(url, path, hash, format,
				static_cast<int>(size)))
		{
			LogInvalid(native_name,
				"format must be \"\", png, jpg, webp or gif and "
				"size 0 or a power of two between 16 and 4096");
			return false;
		}
		return true;
	}
} // namespace

// native bool:DCC_GetUserBannerColor(DCC_User:user, dest[],
//     max_size = sizeof dest); // "#rrggbb", "" = none
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserBannerColor, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserBannerColor", params,
		"drd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	return WriteStringOut(amx, params, 2, 3, user->GetBannerColor())
		? 1 : 0;
}

// Member cache string getters:
// (DCC_Guild:guild, DCC_User:user, dest[], max_size = sizeof dest)
// "" = absent/null in the last member payload.
#define MEMBER_STRING_GETTER(native, field) \
	AMX_DEFINE_NATIVE_IMPL(native, 4) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "ddrd"); \
		Guild::Member const *member = \
			CachedMemberOrNull(params[1], params[2]); \
		if (member == nullptr) \
			return 0; \
		return WriteStringOut(amx, params, 3, 4, member->field) \
			? 1 : 0; \
	}
MEMBER_STRING_GETTER(DCC_GetGuildMemberAvatar, Avatar)
MEMBER_STRING_GETTER(DCC_GetGuildMemberBanner, Banner)
MEMBER_STRING_GETTER(DCC_GetGuildMemberJoinedAt, JoinedAt)
MEMBER_STRING_GETTER(DCC_GetGuildMemberPremiumSince, PremiumSince)
MEMBER_STRING_GETTER(DCC_GetGuildMemberCommunicationDisabledUntil,
	CommunicationDisabledUntil)
#undef MEMBER_STRING_GETTER

// native bool:DCC_GetGuildMemberFlags(DCC_Guild:guild,
//     DCC_User:user, &flags_low, &flags_high);
// DCC_MEMBER_FLAG_* bitfield as a (low, high) pair.
AMX_DEFINE_NATIVE_IMPL(DCC_GetGuildMemberFlags, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetGuildMemberFlags", params,
		"ddrr");
	Guild::Member const *member =
		CachedMemberOrNull(params[1], params[2]);
	if (member == nullptr)
		return 0;
	cell low = 0, high = 0;
	SplitU64(member->Flags, low, high);
	return (WriteCellOut(amx, params, 3, low)
		&& WriteCellOut(amx, params, 4, high)) ? 1 : 0;
}

// Member cache bool getters:
// (DCC_Guild:guild, DCC_User:user, &bool:value)
#define MEMBER_BOOL_GETTER(native, field) \
	AMX_DEFINE_NATIVE_IMPL(native, 3) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "ddr"); \
		Guild::Member const *member = \
			CachedMemberOrNull(params[1], params[2]); \
		if (member == nullptr) \
			return 0; \
		return WriteCellOut(amx, params, 3, \
			member->field ? 1 : 0) ? 1 : 0; \
	}
MEMBER_BOOL_GETTER(DCC_IsGuildMemberMuted, Mute)
MEMBER_BOOL_GETTER(DCC_IsGuildMemberDeafened, Deaf)
MEMBER_BOOL_GETTER(DCC_IsGuildMemberPending, Pending)
#undef MEMBER_BOOL_GETTER

// native bool:DCC_GetUserAvatarCdnUrl(const user_id[],
//     const avatar_hash[] = "", const discriminator[] = "",
//     const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
// Empty avatar_hash yields the default avatar URL (like
// discord.js displayAvatarURL); format/size then do not apply.
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserAvatarCdnUrl, 7)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserAvatarCdnUrl", params,
		"ssssdrd");
	std::string const user_id = StrParam(amx, params, 1);
	std::string const hash = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_GetUserAvatarCdnUrl", "user_id", user_id))
		return 0;
	std::string url;
	if (hash.empty())
	{
		if (!dcc_cdn::BuildDefaultAvatarUrl(url, user_id,
				StrParam(amx, params, 3)))
		{
			LogInvalid("DCC_GetUserAvatarCdnUrl",
				"discriminator must be \"\", \"0\" or 1..9999");
			return 0;
		}
	}
	else if (!BuildHashCdnUrl("DCC_GetUserAvatarCdnUrl",
			"avatars/" + user_id + "/" + hash, hash,
			StrParam(amx, params, 4), params[5], url))
		return 0;
	return WriteCdnUrlOut(amx, params, 6, 7, url,
		"DCC_GetUserAvatarCdnUrl") ? 1 : 0;
}

// native bool:DCC_GetUserBannerCdnUrl(const user_id[],
//     const banner_hash[], const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetUserBannerCdnUrl, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetUserBannerCdnUrl", params,
		"sssdrd");
	std::string const user_id = StrParam(amx, params, 1);
	std::string const hash = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_GetUserBannerCdnUrl", "user_id", user_id))
		return 0;
	std::string url;
	if (!BuildHashCdnUrl("DCC_GetUserBannerCdnUrl",
			"banners/" + user_id + "/" + hash, hash,
			StrParam(amx, params, 3), params[4], url))
		return 0;
	return WriteCdnUrlOut(amx, params, 5, 6, url,
		"DCC_GetUserBannerCdnUrl") ? 1 : 0;
}

// native bool:DCC_GetDefaultAvatarCdnUrl(const user_id[],
//     const discriminator[] = "", dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetDefaultAvatarCdnUrl, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetDefaultAvatarCdnUrl",
		params, "ssrd");
	std::string url;
	if (!dcc_cdn::BuildDefaultAvatarUrl(url,
			StrParam(amx, params, 1), StrParam(amx, params, 2)))
	{
		LogInvalid("DCC_GetDefaultAvatarCdnUrl",
			"user_id must be a snowflake and discriminator \"\", "
			"\"0\" or 1..9999");
		return 0;
	}
	return WriteCdnUrlOut(amx, params, 3, 4, url,
		"DCC_GetDefaultAvatarCdnUrl") ? 1 : 0;
}

// Member avatar/banner string builders:
// (const guild_id[], const user_id[], const hash[],
//  const format[] = "", size = 0, dest[], max_size = sizeof dest)
// guilds/{guild}/users/{user}/avatars|banners/{hash}
#define MEMBER_CDN_NATIVE(native, segment) \
	AMX_DEFINE_NATIVE_IMPL(native, 7) \
	{ \
		ScopedDebugInfo dbg_info(amx, #native, params, "ssssdrd"); \
		std::string const guild_id = StrParam(amx, params, 1); \
		std::string const user_id = StrParam(amx, params, 2); \
		std::string const hash = StrParam(amx, params, 3); \
		if (!CheckSnowflake(#native, "guild_id", guild_id) \
			|| !CheckSnowflake(#native, "user_id", user_id)) \
			return 0; \
		std::string url; \
		if (!BuildHashCdnUrl(#native, \
				"guilds/" + guild_id + "/users/" + user_id \
					+ "/" segment "/" + hash, \
				hash, StrParam(amx, params, 4), params[5], url)) \
			return 0; \
		return WriteCdnUrlOut(amx, params, 6, 7, url, #native) \
			? 1 : 0; \
	}
MEMBER_CDN_NATIVE(DCC_GetMemberAvatarCdnUrl, "avatars")
MEMBER_CDN_NATIVE(DCC_GetMemberBannerCdnUrl, "banners")
#undef MEMBER_CDN_NATIVE

// native bool:DCC_GetRoleIconCdnUrl(const role_id[],
//     const icon_hash[], const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_GetRoleIconCdnUrl, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetRoleIconCdnUrl", params,
		"sssdrd");
	std::string const role_id = StrParam(amx, params, 1);
	std::string const hash = StrParam(amx, params, 2);
	if (!CheckSnowflake("DCC_GetRoleIconCdnUrl", "role_id", role_id))
		return 0;
	std::string url;
	if (!BuildHashCdnUrl("DCC_GetRoleIconCdnUrl",
			"role-icons/" + role_id + "/" + hash, hash,
			StrParam(amx, params, 3), params[4], url))
		return 0;
	return WriteCdnUrlOut(amx, params, 5, 6, url,
		"DCC_GetRoleIconCdnUrl") ? 1 : 0;
}

// native bool:DCC_GetCachedUserAvatarUrl(DCC_User:user,
//     const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
// Falls back to the default avatar when the user has none.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedUserAvatarUrl, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedUserAvatarUrl",
		params, "dsdrd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user)
		return 0;
	std::string url;
	if (user->GetAvatar().empty())
	{
		if (!dcc_cdn::BuildDefaultAvatarUrl(url, user->GetId(),
				user->GetDiscriminator()))
			return 0;
	}
	else if (!BuildHashCdnUrl("DCC_GetCachedUserAvatarUrl",
			"avatars/" + user->GetId() + "/" + user->GetAvatar(),
			user->GetAvatar(), StrParam(amx, params, 2), params[3],
			url))
		return 0;
	return WriteCdnUrlOut(amx, params, 4, 5, url,
		"DCC_GetCachedUserAvatarUrl") ? 1 : 0;
}

// native bool:DCC_GetCachedUserBannerUrl(DCC_User:user,
//     const format[] = "", size = 0, dest[],
//     max_size = sizeof dest); // false = no banner
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedUserBannerUrl, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedUserBannerUrl",
		params, "dsdrd");
	if (UserManager::Peek() == nullptr)
		return 0;
	User_t const &user = UserManager::Peek()->FindUser(params[1]);
	if (!user || user->GetBanner().empty())
		return 0;
	std::string url;
	if (!BuildHashCdnUrl("DCC_GetCachedUserBannerUrl",
			"banners/" + user->GetId() + "/" + user->GetBanner(),
			user->GetBanner(), StrParam(amx, params, 2), params[3],
			url))
		return 0;
	return WriteCdnUrlOut(amx, params, 4, 5, url,
		"DCC_GetCachedUserBannerUrl") ? 1 : 0;
}

// native bool:DCC_GetCachedMemberAvatarUrl(DCC_Guild:guild,
//     DCC_User:user, const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
// Per-guild avatar, falling back to the user avatar and then the
// default avatar (discord.js displayAvatarURL chain). The member
// must be cached; the user handle must resolve for the fallback.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedMemberAvatarUrl, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedMemberAvatarUrl",
		params, "ddsdrd");
	if (GuildManager::Peek() == nullptr
		|| UserManager::Peek() == nullptr)
		return 0;
	Guild_t const &guild =
		GuildManager::Peek()->FindGuild(params[1]);
	User_t const &user = UserManager::Peek()->FindUser(params[2]);
	if (!guild || !user)
		return 0;
	Guild::Member const *member =
		guild->FindMemberByUserId(params[2]);
	if (member == nullptr)
		return 0;
	std::string url;
	if (!member->Avatar.empty())
	{
		if (!BuildHashCdnUrl("DCC_GetCachedMemberAvatarUrl",
				"guilds/" + guild->GetId() + "/users/" + user->GetId()
					+ "/avatars/" + member->Avatar,
				member->Avatar, StrParam(amx, params, 3),
				params[4], url))
			return 0;
	}
	else if (!user->GetAvatar().empty())
	{
		if (!BuildHashCdnUrl("DCC_GetCachedMemberAvatarUrl",
				"avatars/" + user->GetId() + "/" + user->GetAvatar(),
				user->GetAvatar(), StrParam(amx, params, 3),
				params[4], url))
			return 0;
	}
	else if (!dcc_cdn::BuildDefaultAvatarUrl(url, user->GetId(),
			user->GetDiscriminator()))
		return 0;
	return WriteCdnUrlOut(amx, params, 5, 6, url,
		"DCC_GetCachedMemberAvatarUrl") ? 1 : 0;
}

// native bool:DCC_GetCachedMemberBannerUrl(DCC_Guild:guild,
//     DCC_User:user, const format[] = "", size = 0, dest[],
//     max_size = sizeof dest);
// Per-guild banner only (no user-banner fallback, matching
// discord.js GuildMember bannerURL); false = none.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedMemberBannerUrl, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedMemberBannerUrl",
		params, "ddsdrd");
	if (GuildManager::Peek() == nullptr
		|| UserManager::Peek() == nullptr)
		return 0;
	Guild_t const &guild =
		GuildManager::Peek()->FindGuild(params[1]);
	User_t const &user = UserManager::Peek()->FindUser(params[2]);
	if (!guild || !user)
		return 0;
	Guild::Member const *member =
		guild->FindMemberByUserId(params[2]);
	if (member == nullptr || member->Banner.empty())
		return 0;
	std::string url;
	if (!BuildHashCdnUrl("DCC_GetCachedMemberBannerUrl",
			"guilds/" + guild->GetId() + "/users/" + user->GetId()
				+ "/banners/" + member->Banner,
			member->Banner, StrParam(amx, params, 3), params[4],
			url))
		return 0;
	return WriteCdnUrlOut(amx, params, 5, 6, url,
		"DCC_GetCachedMemberBannerUrl") ? 1 : 0;
}

// native bool:DCC_GetCachedRoleIconUrl(DCC_Role:role,
//     const format[] = "", size = 0, dest[],
//     max_size = sizeof dest); // false = role has no icon
AMX_DEFINE_NATIVE_IMPL(DCC_GetCachedRoleIconUrl, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCachedRoleIconUrl", params,
		"dsdrd");
	if (RoleManager::Peek() == nullptr)
		return 0;
	Role_t const &role = RoleManager::Peek()->FindRole(params[1]);
	if (!role || role->GetIcon().empty())
		return 0;
	std::string url;
	if (!BuildHashCdnUrl("DCC_GetCachedRoleIconUrl",
			"role-icons/" + role->GetId() + "/" + role->GetIcon(),
			role->GetIcon(), StrParam(amx, params, 2), params[3],
			url))
		return 0;
	return WriteCdnUrlOut(amx, params, 4, 5, url,
		"DCC_GetCachedRoleIconUrl") ? 1 : 0;
}


// ---------------------------------------------------------------------
// Wave D2: full bot presence (op 3), member presence cache,
// shard info. Synchronous, main thread; validation and the
// stored/replayed presence state live in ThisBot/WebSocket.
// ---------------------------------------------------------------------

// native bool:DCC_SetBotPresenceJson(const presence_json[]);
// Gateway presence object {since, activities[], status, afk}
// with patch semantics (absent keys keep current values).
// Activities carry the full rich-presence field set
// (assets/party/secrets/buttons/flags/instance/
// application_id); unknown keys or invalid fields reject
// the whole update. Timestamps are unix milliseconds.
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotPresenceJson, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotPresenceJson",
		params, "s");
	return ThisBot::Get()->SetPresenceJson(
		StrParam(amx, params, 1)) ? 1 : 0;
}

// native bool:DCC_SetBotActivityFull(type, const name[],
//     const state[] = "", const details[] = "",
//     const url[] = "", const emoji_name[] = "",
//     const emoji_id[] = "", start_ts = 0, end_ts = 0,
//     const large_image[] = "", const large_text[] = "",
//     const small_image[] = "", const small_text[] = "",
//     const party_id[] = "", party_current = -1,
//     party_max = -1, const secret_join[] = "",
//     const secret_spectate[] = "",
//     const secret_match[] = "",
//     const button1_label[] = "", const button1_url[] = "",
//     const button2_label[] = "", const button2_url[] = "",
//     flags = 0, bool:instance = false,
//     const application_id[] = "", status = -1);
// DCC_SetBotActivityEx plus rich presence. Empty name+state
// (and everything else empty) clears the activity. status
// is a DCC_BotPresenceStatus value or -1 to keep it.
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotActivityFull, 27)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotActivityFull",
		params, "dssssssddsssssddsssssssddsd");
	ThisBot::Activity activity;
	activity.type =
		static_cast<ThisBot::ActivityType>(params[1]);
	activity.name = StrParam(amx, params, 2);
	activity.state = StrParam(amx, params, 3);
	activity.details = StrParam(amx, params, 4);
	activity.url = StrParam(amx, params, 5);
	activity.emoji_name = StrParam(amx, params, 6);
	activity.emoji_id = StrParam(amx, params, 7);
	activity.start_ts = params[8];
	activity.end_ts = params[9];
	activity.large_image = StrParam(amx, params, 10);
	activity.large_text = StrParam(amx, params, 11);
	activity.small_image = StrParam(amx, params, 12);
	activity.small_text = StrParam(amx, params, 13);
	activity.party_id = StrParam(amx, params, 14);
	activity.party_current = static_cast<int>(params[15]);
	activity.party_max = static_cast<int>(params[16]);
	activity.secret_join = StrParam(amx, params, 17);
	activity.secret_spectate = StrParam(amx, params, 18);
	activity.secret_match = StrParam(amx, params, 19);
	activity.button1_label = StrParam(amx, params, 20);
	activity.button1_url = StrParam(amx, params, 21);
	activity.button2_label = StrParam(amx, params, 22);
	activity.button2_url = StrParam(amx, params, 23);
	activity.flags = static_cast<int>(params[24]);
	activity.instance = params[25] != 0;
	activity.application_id = StrParam(amx, params, 26);
	ThisBot::PresenceStatus const status = params[27] < 0
		? ThisBot::PresenceStatus::INVALID
		: static_cast<ThisBot::PresenceStatus>(params[27]);
	return ThisBot::Get()->SetActivityEx(activity, status)
		? 1 : 0;
}

// native bool:DCC_GetMemberPresenceStatus(
//     const guild_id[], const member_id[], dest[],
//     max_size = sizeof dest);
// Last known presence status ("online"/"idle"/"dnd"/
// "invisible"/"offline") from GUILD_MEMBERS_CHUNK
// presences (request them with DCC_RequestGuildMembers
// presences=true) or PRESENCE_UPDATE. False (dest = "")
// when nothing is known for that pair yet.
AMX_DEFINE_NATIVE_IMPL(DCC_GetMemberPresenceStatus, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMemberPresenceStatus",
		params, "ssrd");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const member_id = StrParam(amx, params, 2);
	ThisBot::MemberPresence presence;
	if (!CheckSnowflake("DCC_GetMemberPresenceStatus",
			"guild_id", guild_id)
		|| !CheckSnowflake("DCC_GetMemberPresenceStatus",
			"member_id", member_id)
		|| !ThisBot::Get()->GetMemberPresence(guild_id,
			member_id, presence))
	{
		WriteStringOut(amx, params, 3, 4, "");
		return 0;
	}
	return WriteStringOut(amx, params, 3, 4, presence.status)
		? 1 : 0;
}

// native bool:DCC_GetMemberPresenceJson(
//     const guild_id[], const member_id[], dest[],
//     max_size = sizeof dest);
// {"status":...,"activities":[...],"client_status":{...}}
// for the same cache entry. activities/client_status are
// capped at 8 KiB each when stored, so a capped entry can
// make this a JSON prefix rather than valid JSON.
AMX_DEFINE_NATIVE_IMPL(DCC_GetMemberPresenceJson, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetMemberPresenceJson",
		params, "ssrd");
	std::string const guild_id = StrParam(amx, params, 1);
	std::string const member_id = StrParam(amx, params, 2);
	ThisBot::MemberPresence presence;
	if (!CheckSnowflake("DCC_GetMemberPresenceJson",
			"guild_id", guild_id)
		|| !CheckSnowflake("DCC_GetMemberPresenceJson",
			"member_id", member_id)
		|| !ThisBot::Get()->GetMemberPresence(guild_id,
			member_id, presence))
	{
		WriteStringOut(amx, params, 3, 4, "");
		return 0;
	}
	// status is validated against the known set before it
	// enters the cache, so plain interpolation is safe.
	std::string const text = "{\"status\":\"" + presence.status
		+ "\",\"activities\":" + presence.activities_json
		+ ",\"client_status\":" + presence.client_status_json
		+ "}";
	return WriteStringOut(amx, params, 3, 4, text) ? 1 : 0;
}

// native bool:DCC_GetShardInfo(&shard_id, &shard_count);
// The shard this process identifies as, from
// discord_shard_id/discord_shard_count in server.cfg.
// [0, 1] = unsharded (also before the gateway starts and
// when the config is absent/invalid).
AMX_DEFINE_NATIVE_IMPL(DCC_GetShardInfo, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetShardInfo", params,
		"rr");
	int shard_id = 0;
	int shard_count = 1;
	Network::Get()->WebSocket().GetShardInfo(shard_id,
		shard_count);
	return (WriteCellOut(amx, params, 1, shard_id)
		&& WriteCellOut(amx, params, 2, shard_count)) ? 1 : 0;
}

// Registration table (see natives_member.hpp for integrator wiring).
const AMX_NATIVE_INFO member_native_list[] = {
	{ "DCC_FetchGuildMember", Native::DCC_FetchGuildMember },
	{ "DCC_ListGuildMembers", Native::DCC_ListGuildMembers },
	{ "DCC_SearchGuildMembers", Native::DCC_SearchGuildMembers },
	{ "DCC_AddGuildMember", Native::DCC_AddGuildMember },
	{ "DCC_ModifyGuildMember", Native::DCC_ModifyGuildMember },
	{ "DCC_TimeoutGuildMember", Native::DCC_TimeoutGuildMember },
	{ "DCC_ModifyCurrentGuildMember",
		Native::DCC_ModifyCurrentGuildMember },
	{ "DCC_FetchCurrentUserGuildMember",
		Native::DCC_FetchCurrentUserGuildMember },
	{ "DCC_KickGuildMember", Native::DCC_KickGuildMember },
	{ "DCC_AddGuildMemberRoleById",
		Native::DCC_AddGuildMemberRoleById },
	{ "DCC_RemoveGuildMemberRoleById",
		Native::DCC_RemoveGuildMemberRoleById },
	{ "DCC_GetGuildVoiceState", Native::DCC_GetGuildVoiceState },
	{ "DCC_ModifyGuildVoiceState", Native::DCC_ModifyGuildVoiceState },
	{ "DCC_ListGuildRoles", Native::DCC_ListGuildRoles },
	{ "DCC_FetchGuildRole", Native::DCC_FetchGuildRole },
	{ "DCC_CreateGuildRoleEx", Native::DCC_CreateGuildRoleEx },
	{ "DCC_ModifyGuildRole", Native::DCC_ModifyGuildRole },
	{ "DCC_DeleteGuildRoleById", Native::DCC_DeleteGuildRoleById },
	{ "DCC_ModifyGuildRolePositions",
		Native::DCC_ModifyGuildRolePositions },
	{ "DCC_GetGuildRoleMemberCounts",
		Native::DCC_GetGuildRoleMemberCounts },
	{ "DCC_IsRoleManaged", Native::DCC_IsRoleManaged },
	{ "DCC_GetRoleIcon", Native::DCC_GetRoleIcon },
	{ "DCC_GetRoleUnicodeEmoji", Native::DCC_GetRoleUnicodeEmoji },
	{ "DCC_GetRoleFlags", Native::DCC_GetRoleFlags },
	{ "DCC_GetRoleTags", Native::DCC_GetRoleTags },
	{ "DCC_FetchUser", Native::DCC_FetchUser },
	{ "DCC_FetchCurrentUser", Native::DCC_FetchCurrentUser },
	{ "DCC_ModifyCurrentUser", Native::DCC_ModifyCurrentUser },
	{ "DCC_ListCurrentUserGuilds", Native::DCC_ListCurrentUserGuilds },
	{ "DCC_LeaveGuild", Native::DCC_LeaveGuild },
	{ "DCC_CreateDMChannel", Native::DCC_CreateDMChannel },
	{ "DCC_CreateGroupDMChannel", Native::DCC_CreateGroupDMChannel },
	{ "DCC_AddGroupDMRecipient", Native::DCC_AddGroupDMRecipient },
	{ "DCC_RemoveGroupDMRecipient",
		Native::DCC_RemoveGroupDMRecipient },
	{ "DCC_ListCurrentUserConnections",
		Native::DCC_ListCurrentUserConnections },
	{ "DCC_GetApplicationRoleConnection",
		Native::DCC_GetApplicationRoleConnection },
	{ "DCC_UpdateApplicationRoleConnection",
		Native::DCC_UpdateApplicationRoleConnection },
	{ "DCC_DeleteApplicationRoleConnection",
		Native::DCC_DeleteApplicationRoleConnection },
	{ "DCC_GetUserGlobalName", Native::DCC_GetUserGlobalName },
	{ "DCC_GetUserAvatar", Native::DCC_GetUserAvatar },
	{ "DCC_GetUserBanner", Native::DCC_GetUserBanner },
	{ "DCC_GetUserAccentColor", Native::DCC_GetUserAccentColor },
	{ "DCC_GetUserFlags", Native::DCC_GetUserFlags },
	{ "DCC_GetUserPublicFlags", Native::DCC_GetUserPublicFlags },
	{ "DCC_GetUserPremiumType", Native::DCC_GetUserPremiumType },
	{ "DCC_PermissionHas", Native::DCC_PermissionHas },
	{ "DCC_PermissionHasAny", Native::DCC_PermissionHasAny },
	{ "DCC_PermissionsToString", Native::DCC_PermissionsToString },
	{ "DCC_PermissionsFromString", Native::DCC_PermissionsFromString },
	{ "DCC_GetUserBannerColor", Native::DCC_GetUserBannerColor },
	{ "DCC_GetGuildMemberAvatar", Native::DCC_GetGuildMemberAvatar },
	{ "DCC_GetGuildMemberBanner", Native::DCC_GetGuildMemberBanner },
	{ "DCC_GetGuildMemberFlags", Native::DCC_GetGuildMemberFlags },
	{ "DCC_GetGuildMemberJoinedAt",
		Native::DCC_GetGuildMemberJoinedAt },
	{ "DCC_GetGuildMemberPremiumSince",
		Native::DCC_GetGuildMemberPremiumSince },
	{ "DCC_GetGuildMemberCommunicationDisabledUntil",
		Native::DCC_GetGuildMemberCommunicationDisabledUntil },
	{ "DCC_IsGuildMemberMuted", Native::DCC_IsGuildMemberMuted },
	{ "DCC_IsGuildMemberDeafened",
		Native::DCC_IsGuildMemberDeafened },
	{ "DCC_IsGuildMemberPending", Native::DCC_IsGuildMemberPending },
	{ "DCC_GetUserAvatarCdnUrl", Native::DCC_GetUserAvatarCdnUrl },
	{ "DCC_GetUserBannerCdnUrl", Native::DCC_GetUserBannerCdnUrl },
	{ "DCC_GetDefaultAvatarCdnUrl",
		Native::DCC_GetDefaultAvatarCdnUrl },
	{ "DCC_GetMemberAvatarCdnUrl",
		Native::DCC_GetMemberAvatarCdnUrl },
	{ "DCC_GetMemberBannerCdnUrl",
		Native::DCC_GetMemberBannerCdnUrl },
	{ "DCC_GetRoleIconCdnUrl", Native::DCC_GetRoleIconCdnUrl },
	{ "DCC_GetCachedUserAvatarUrl",
		Native::DCC_GetCachedUserAvatarUrl },
	{ "DCC_GetCachedUserBannerUrl",
		Native::DCC_GetCachedUserBannerUrl },
	{ "DCC_GetCachedMemberAvatarUrl",
		Native::DCC_GetCachedMemberAvatarUrl },
	{ "DCC_GetCachedMemberBannerUrl",
		Native::DCC_GetCachedMemberBannerUrl },
	{ "DCC_GetCachedRoleIconUrl", Native::DCC_GetCachedRoleIconUrl },
	{ "DCC_SetBotPresenceJson", Native::DCC_SetBotPresenceJson },
	{ "DCC_SetBotActivityFull", Native::DCC_SetBotActivityFull },
	{ "DCC_GetMemberPresenceStatus",
		Native::DCC_GetMemberPresenceStatus },
	{ "DCC_GetMemberPresenceJson",
		Native::DCC_GetMemberPresenceJson },
	{ "DCC_GetShardInfo", Native::DCC_GetShardInfo },
	{ NULL, NULL }
};
