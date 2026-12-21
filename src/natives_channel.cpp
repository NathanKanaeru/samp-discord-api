// Phase-2 channel domain natives. See natives_channel.hpp for the
// callback contract and src/inc/channel.inc.txt for the Pawn surface.
//
// The (status, body[], ...) callback delivery below mirrors the
// generic-REST machinery in natives.cpp (which is file-local there,
// so it cannot be reused from this translation unit): user format
// arguments are snapshotted at native-call time ('r' references are
// rejected, they cannot be held across the async request), and at
// response time a synthetic Callback is Prepared with format
// "is" + user_format over materialised AMX heap memory. Cache side
// effects (upserting the returned channel/thread list, stage state,
// bulk positions) run on the main thread BEFORE the callback, so a
// gamemode can DCC_FindChannelById / DCC_GetCreatedChannel() inside
// it. If Callback.hpp ever grows a prepend API, both copies should
// collapse into one shared helper.

#include "natives_channel.hpp"
#include "Channel.hpp"
#include "Guild.hpp"
#include "Network.hpp"
#include "PawnDispatcher.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "utils.hpp"

#include <fmt/format.h>

#include <atomic>
#include <cctype>
#include <initializer_list>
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

	// Validation failure: log once per call site message and let the
	// native return 0 without queueing anything (callback contract:
	// invalid arguments = synchronous false, no callback).
	bool Check(bool condition, const char *native_name, const char *message)
	{
		if (!condition)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {}", native_name, message);
		}
		return condition;
	}

	std::string StrParam(AMX *amx, cell *params, int index)
	{
		return amx_GetCppString(amx, params[index]);
	}

	bool ValidAuditReason(std::string const &audit_reason,
		const char *native_name)
	{
		return Check(audit_reason.size() <= kMaxAuditReasonLength
				&& !HasControlChars(audit_reason), native_name,
			"audit reason must be at most 512 characters without "
			"control characters");
	}

	bool ValidSnowflake(std::string const &value, const char *native_name,
		const char *what)
	{
		if (utils::IsValidSnowflake(value))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be a Discord snowflake id, got '{}'",
			native_name, what, utils::TruncateForLog(value, 64));
		return false;
	}

	// Resolve a cached DCC_Channel to its snowflake/type/guild on the
	// main thread; the request itself only carries the snowflake, so
	// a cache erase while the request is in flight cannot dangle.
	bool ResolveChannel(cell *params, int index, const char *native_name,
		Snowflake_t &sfid, int &type, GuildId_t &guild_id)
	{
		ChannelId_t const channel_id = static_cast<ChannelId_t>(params[index]);
		Channel_t const &channel = ChannelManager::Get()->FindChannel(channel_id);
		if (!channel)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid channel id '{}' (not cached; "
				"DCC_FetchChannel it first)", native_name, channel_id);
			return false;
		}
		sfid = channel->GetId();
		type = static_cast<int>(channel->GetType());
		guild_id = channel->GetGuildId();
		return true;
	}

	bool CheckChannelType(int type, std::initializer_list<int> allowed,
		const char *native_name, const char *what)
	{
		for (int const candidate : allowed)
		{
			if (type == candidate)
				return true;
		}
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} (channel type is {})", native_name, what, type);
		return false;
	}

	bool IsThreadType(int type)
	{
		return type == 10 || type == 11 || type == 12;
	}

	// Tri-state Pawn int: -1 = leave unchanged, 0 = false, 1 = true.
	bool ValidTriState(int value, const char *native_name, const char *what)
	{
		if (value == -1 || value == 0 || value == 1)
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be -1 (unchanged), 0 or 1", native_name, what);
		return false;
	}

	// -1 = unchanged; otherwise one of Discord's archive durations.
	bool ValidArchiveDuration(int value, const char *native_name,
		const char *what)
	{
		if (value == -1 || value == 60 || value == 1440
			|| value == 4320 || value == 10080)
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be -1 (unchanged) or one of "
			"60/1440/4320/10080 minutes", native_name, what);
		return false;
	}

	bool ValidRange(int value, int min_value, int max_value,
		const char *native_name, const char *what)
	{
		// -1 is the "unchanged" sentinel for every ranged field here.
		if (value == -1 || (value >= min_value && value <= max_value))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be -1 (unchanged) or between {} and {}",
			native_name, what, min_value, max_value);
		return false;
	}

	// Permission bitfield as a decimal string (Pawn cells are 32-bit,
	// Discord permissions are not). Empty means "0".
	bool ValidPermissionString(std::string &value, const char *native_name,
		const char *what)
	{
		if (value.empty())
			value = "0";
		std::uint64_t parsed = 0;
		if (utils::ParseSnowflake(value, parsed))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: {} must be a permission bitfield as a decimal string",
			native_name, what);
		return false;
	}

	// Comma-separated snowflakes (forum applied_tags). "" leaves the
	// field unchanged (changed=false); "0" clears it (empty array).
	bool ParseTagList(std::string const &csv, const char *native_name,
		bool &changed, std::vector<Snowflake_t> &tags)
	{
		changed = false;
		tags.clear();
		if (csv.empty())
			return true;
		changed = true;
		if (csv == "0")
			return true;
		std::size_t start = 0;
		while (start <= csv.size())
		{
			std::size_t const comma = csv.find(',', start);
			std::string const item = csv.substr(start,
				comma == std::string::npos ? std::string::npos : comma - start);
			if (!ValidSnowflake(item, native_name, "applied tag id"))
				return false;
			for (auto const &existing : tags)
			{
				if (!Check(existing != item, native_name,
						"applied tag ids must not repeat"))
					return false;
			}
			tags.push_back(item);
			if (comma == std::string::npos)
				break;
			start = comma + 1;
		}
		return Check(tags.size() <= 5, native_name,
			"a forum/media thread can have at most 5 applied tags");
	}

	// --- (status, body[], ...) callback machinery -------------------

	struct UserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	struct RestCallback
	{
		AMX *amx = nullptr;
		std::string name;
		std::string format;
		std::vector<UserArg> args;
	};
	using RestCallback_t = std::shared_ptr<RestCallback>;

	// Validate + snapshot. Empty name = fire-and-forget (out stays
	// nullptr, returns true). param_offset is the first variadic
	// argument (callback name is at param_offset - 2).
	bool PrepareRestCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, RestCallback_t &out)
	{
		out = nullptr;
		if (cb_name.empty())
			return true;
		if (!Check(cb_format.size() <= kMaxFormatLength, native_name,
				"callback format is too long"))
			return false;
		if (!Check(cb_format.find('r') == std::string::npos, native_name,
				"'r' (reference) is not supported in REST callback formats"))
			return false;

		pawn_cb::Error cb_error;
		auto validated = pawn_cb::Callback::Prepare(amx, cb_name.c_str(),
			cb_format.c_str(), params, param_offset, cb_error);
		if (cb_error || !validated)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: could not prepare callback '{}'", native_name, cb_name);
			return false;
		}

		auto cb = std::make_shared<RestCallback>();
		cb->amx = amx;
		cb->name = cb_name;
		cb->format = cb_format;
		cb->args.reserve(cb_format.size());

		for (std::size_t i = 0; i < cb_format.size(); ++i)
		{
			cell const param = params[param_offset + static_cast<cell>(i)];
			UserArg arg;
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
				arg.kind = UserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = UserArg::Kind::String;
				arg.string_value = amx_GetCppString(amx, param);
				if (!Check(arg.string_value.size() <= kMaxCallbackStringArg,
						native_name, "callback string argument is too long"))
					return false;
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
				arg.kind = UserArg::Kind::Array;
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

	// Main thread only.
	void DeliverRestCallback(RestCallback_t const &cb, unsigned int status,
		std::string body)
	{
		if (!cb)
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping channel REST callback '{}' for unloaded script",
					cb->name);
			}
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
				case UserArg::Kind::Cell:
					cells += 1;
					break;
				case UserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case UserArg::Kind::Array:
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
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"channel REST callback '{}': AMX heap too small "
						"(consider #pragma dynamic)", cb->name);
				}
				return;
			}
			body.resize(body.size() / 2);
		}

		fake_params.assign(format.size() + 1, 0);
		fake_params[0] = static_cast<cell>(format.size() * sizeof(cell));
		std::size_t cursor = 0;
		auto put_cell = [&](cell value) {
			phys[cursor] = value;
			return allot_addr + static_cast<cell>(cursor++ * sizeof(cell));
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
			case UserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case UserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case UserArg::Kind::Array:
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
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"channel REST callback '{}': could not prepare delivery",
					cb->name);
			}
			return;
		}
		prepared->Execute();
	}

	// What to do with a successful response before the callback runs.
	enum class CacheMode
	{
		None,               // body only (invites, overwrites, ...)
		ChannelObject,      // upsert channel object, set created slot
		ThreadList,         // upsert every object in "threads"
		StageInstance,      // store topic/privacy on the stage channel
		StageInstanceDeleted, // clear stored stage state
		Positions           // apply aux position array locally (204)
	};

	struct RequestSpec
	{
		std::string method;
		std::string path;
		std::string body;
		std::string audit_reason;
		CacheMode mode = CacheMode::None;
		json aux; // Positions: the array that was sent
		Snowflake_t channel_sfid; // StageInstanceDeleted target
	};

	// Main thread: apply the cache side effect, return the pawn id
	// for the created-channel slot (INVALID when not applicable).
	ChannelId_t ApplyCacheMode(CacheMode mode, json const &parsed,
		json const &aux, Snowflake_t const &channel_sfid)
	{
		switch (mode)
		{
		case CacheMode::ChannelObject:
			if (parsed.is_object())
				return ChannelManager::Get()->UpsertChannel(parsed);
			return INVALID_CHANNEL_ID;
		case CacheMode::ThreadList:
		{
			if (json const *threads = utils::FindJsonValue(parsed, "threads"))
			{
				if (threads->is_array())
				{
					for (auto const &thread : *threads)
					{
						if (thread.is_object())
							ChannelManager::Get()->UpsertChannel(thread);
					}
				}
			}
			return INVALID_CHANNEL_ID;
		}
		case CacheMode::StageInstance:
		{
			if (!parsed.is_object())
				return INVALID_CHANNEL_ID;
			Snowflake_t channel_id;
			utils::TryGetJsonValue(parsed, channel_id, "channel_id");
			if (channel_id.empty())
				return INVALID_CHANNEL_ID;
			std::string topic;
			utils::TryGetJsonValue(parsed, topic, "topic");
			int privacy_level = -1;
			utils::TryGetJsonValue(parsed, privacy_level, "privacy_level");

			ChannelId_t pawn_id = INVALID_CHANNEL_ID;
			Channel_t const &cached =
				ChannelManager::Get()->FindChannelById(channel_id);
			if (cached)
			{
				pawn_id = cached->GetPawnId();
				cached->UpdateStageInstance(topic, privacy_level);
			}
			else
			{
				json synth = json{
					{"id", channel_id},
					{"type", static_cast<int>(
						Channel::Type::GUILD_STAGE_VOICE)}};
				std::string guild_id;
				if (utils::TryGetJsonValue(parsed, guild_id, "guild_id")
					&& !guild_id.empty())
					synth["guild_id"] = guild_id;
				pawn_id = ChannelManager::Get()->AddChannel(synth);
				if (pawn_id != INVALID_CHANNEL_ID)
				{
					Channel_t const &created =
						ChannelManager::Get()->FindChannel(pawn_id);
					if (created)
						created->UpdateStageInstance(topic, privacy_level);
				}
			}
			return pawn_id;
		}
		case CacheMode::StageInstanceDeleted:
		{
			Channel_t const &cached =
				ChannelManager::Get()->FindChannelById(channel_sfid);
			if (cached)
				cached->UpdateStageInstance(std::string(), -1);
			return INVALID_CHANNEL_ID;
		}
		case CacheMode::Positions:
		{
			if (aux.is_array())
			{
				for (auto const &entry : aux)
				{
					Snowflake_t channel_id;
					if (!utils::TryGetJsonValue(entry, channel_id, "id"))
						continue;
					Channel_t const &cached =
						ChannelManager::Get()->FindChannelById(channel_id);
					if (cached)
						cached->Update(entry);
				}
			}
			return INVALID_CHANNEL_ID;
		}
		case CacheMode::None:
			break;
		}
		return INVALID_CHANNEL_ID;
	}

	// Shared tail of every REST native in this file. cb_index is the
	// params[] index of the callback name (format at cb_index + 1,
	// variadic arguments from cb_index + 2). Returns 1 when the
	// request was accepted; Http::Request then answers exactly once
	// (status 0 on local rejection/network failure), and that answer
	// is dispatched to the main thread exactly once here.
	cell SendChannelRest(AMX *amx, cell *params, int cb_index,
		const char *native_name, RequestSpec spec)
	{
		if (!ValidAuditReason(spec.audit_reason, native_name))
			return 0;

		RestCallback_t cb;
		if (!PrepareRestCallback(amx, StrParam(amx, params, cb_index),
				StrParam(amx, params, cb_index + 1), params,
				static_cast<cell>(cb_index + 2), native_name, cb))
			return 0;

		Http::RequestOptions options;
		options.audit_reason = spec.audit_reason;

		std::string const method = spec.method;
		std::string const path = spec.path;
		CacheMode const mode = spec.mode;
		json aux = std::move(spec.aux);
		Snowflake_t const channel_sfid = spec.channel_sfid;

		Network::Get()->Http().Request(spec.method, spec.path, spec.body,
			[cb, method, path, mode, aux = std::move(aux), channel_sfid]
				(Http::Response response) mutable
		{
			bool const ok = response.status / 100 == 2;
			if (!ok)
			{
				static std::atomic<unsigned long long> s_Failed{0};
				if (ShouldLogSampled(s_Failed))
				{
					Logger::Get()->Log(samplog_LogLevel::ERROR,
						"channel REST {} {} failed: status {}",
						method, path, response.status);
				}
			}

			// Parse the full body for the cache before the callback
			// copy is truncated to 64 KiB (archived-thread lists can
			// exceed it; the cache must not lose the tail).
			json parsed;
			if (ok && mode != CacheMode::None && !response.body.empty())
				parsed = utils::ParseJsonSafe(response.body);

			std::string body = std::move(response.body);
			std::size_t const nul = body.find('\0');
			if (nul != std::string::npos)
				body.resize(nul);
			if (body.size() > kMaxResponseBody)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"channel REST {} {}: response body truncated from {} "
					"to {} bytes for callback", method, path, body.size(),
					kMaxResponseBody);
				body.resize(kMaxResponseBody);
			}

			unsigned int const status = response.status;
			bool const queued = PawnDispatcher::Get()->Dispatch(
				[cb, status, ok, mode, parsed = std::move(parsed),
					aux = std::move(aux), channel_sfid,
					body = std::move(body)]() mutable
			{
				ChannelId_t created_id = INVALID_CHANNEL_ID;
				if (ok)
				{
					created_id = ApplyCacheMode(mode, parsed, aux,
						channel_sfid);
				}
				if (cb)
				{
					// DCC_GetCreatedChannel() /
					// DCC_GetCreatedGuildChannel() slot, scoped so a
					// nested callback cannot clobber an outer one.
					ChannelId_t const previous =
						ChannelManager::Get()->GetCreatedGuildChannelId();
					ChannelManager::Get()->SetCreatedGuildChannelId(created_id);
					DeliverRestCallback(cb, status, std::move(body));
					ChannelManager::Get()->SetCreatedGuildChannelId(previous);
				}
			});
			if (!queued)
			{
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"channel REST {} {}: dispatcher queue full/stopped, "
					"result dropped", method, path);
			}
		}, std::move(options));
		return 1;
	}

	std::string DumpBody(json const &body, const char *native_name)
	{
		std::string dumped;
		if (!utils::TryDumpJson(body, dumped))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: can't serialize JSON body", native_name);
			return std::string();
		}
		return dumped;
	}

	// Archived-thread / thread-member query string. Empty values are
	// omitted; limit -1 omits, otherwise 1..100 (validated by caller).
	std::string BuildListQuery(bool with_member, bool use_with_member,
		std::string const &before, std::string const &after, int limit)
	{
		std::string query;
		auto add = [&](std::string const &pair) {
			query += query.empty() ? "?" : "&";
			query += pair;
		};
		if (use_with_member && with_member)
			add("with_member=true");
		if (!before.empty())
			add("before=" + utils::UrlEncodeQueryValue(before));
		if (!after.empty())
			add("after=" + utils::UrlEncodeQueryValue(after));
		if (limit != -1)
			add("limit=" + std::to_string(limit));
		return query;
	}

	bool ValidListLimit(int limit, const char *native_name)
	{
		return Check(limit == -1 || (limit >= 1 && limit <= 100),
			native_name, "limit must be -1 (default) or between 1 and 100");
	}

	// ISO8601 timestamp for archived-thread `before` (public/private).
	// Discord validates the value; here we only keep it URL-safe.
	bool ValidIso8601(std::string const &value, const char *native_name)
	{
		if (value.empty())
			return true;
		bool ok = value.size() <= 64;
		for (char const c : value)
		{
			bool const allowed = (c >= '0' && c <= '9') || c == 'T'
				|| c == 'Z' || c == ':' || c == '-' || c == '.'
				|| c == '+';
			if (!allowed)
				ok = false;
		}
		return Check(ok, native_name,
			"before must be an ISO8601 timestamp, e.g. 2026-12-21T00:00:00Z");
	}
} // namespace

// ---------------------------------------------------------------------------
// Channel REST
// ---------------------------------------------------------------------------

// native bool:DCC_FetchChannel(const channel_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}; the channel object is upserted into the
// cache before the callback (DCC_GetCreatedChannel() inside it).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchChannel, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchChannel", params, "s");
	std::string const channel_id = StrParam(amx, params, 1);
	if (!ValidSnowflake(channel_id, "DCC_FetchChannel", "channel_id"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}", channel_id);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 2, "DCC_FetchChannel", std::move(spec));
}

// native bool:DCC_ModifyChannel(DCC_Channel:channel,
//     const name[] = "", const topic[] = "", nsfw = -1,
//     rate_limit_per_user = -1, const parent_id[] = "", position = -1,
//     bitrate = -1, user_limit = -1, flags = -1,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /channels/{channel.id}. "" / -1 leaves a field unchanged;
// parent_id "0" removes the parent. To clear a topic use the legacy
// DCC_SetChannelTopic(channel, ""). flags replaces the whole channel
// flag bitfield (read-modify-write via DCC_GetChannelFlags).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyChannel, 13)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyChannel", params, "dssddsddds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_ModifyChannel", sfid, type, guild_id))
		return 0;

	std::string const name = StrParam(amx, params, 2);
	std::string const topic = StrParam(amx, params, 3);
	int const nsfw = static_cast<int>(params[4]);
	int const rate_limit = static_cast<int>(params[5]);
	std::string const parent_id = StrParam(amx, params, 6);
	int const position = static_cast<int>(params[7]);
	int const bitrate = static_cast<int>(params[8]);
	int const user_limit = static_cast<int>(params[9]);
	int const flags = static_cast<int>(params[10]);

	if (!Check(name.empty() || (name.size() >= 1 && name.size() <= 100),
			"DCC_ModifyChannel", "name must be 1-100 characters")
		|| !Check(topic.size() <= 4096, "DCC_ModifyChannel",
			"topic must be at most 4096 characters (1024 for text channels)")
		|| !ValidTriState(nsfw, "DCC_ModifyChannel", "nsfw")
		|| !ValidRange(rate_limit, 0, 21600,
			"DCC_ModifyChannel", "rate_limit_per_user")
		|| !ValidRange(position, 0, 10000, "DCC_ModifyChannel", "position")
		|| !ValidRange(bitrate, 8000, 384000, "DCC_ModifyChannel", "bitrate")
		|| !ValidRange(user_limit, 0, 99, "DCC_ModifyChannel", "user_limit")
		|| !Check(flags == -1 || flags >= 0, "DCC_ModifyChannel",
			"flags must be -1 (unchanged) or a non-negative bitfield"))
		return 0;
	if (!parent_id.empty() && parent_id != "0"
		&& !ValidSnowflake(parent_id, "DCC_ModifyChannel", "parent_id"))
		return 0;

	json body = json::object();
	if (!name.empty())
		body["name"] = name;
	if (!topic.empty())
		body["topic"] = topic;
	if (nsfw != -1)
		body["nsfw"] = nsfw != 0;
	if (rate_limit != -1)
		body["rate_limit_per_user"] = rate_limit;
	if (!parent_id.empty())
	{
		if (parent_id == "0")
			body["parent_id"] = nullptr;
		else
			body["parent_id"] = parent_id;
	}
	if (position != -1)
		body["position"] = position;
	if (bitrate != -1)
		body["bitrate"] = bitrate;
	if (user_limit != -1)
		body["user_limit"] = user_limit;
	if (flags != -1)
		body["flags"] = flags;
	if (!Check(!body.empty(), "DCC_ModifyChannel",
			"nothing to modify (all fields are unchanged sentinels)"))
		return 0;

	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/channels/{:s}", sfid);
	spec.body = DumpBody(body, "DCC_ModifyChannel");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 11);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 12, "DCC_ModifyChannel", std::move(spec));
}

// native bool:DCC_ModifyThread(DCC_Channel:thread, const name[] = "",
//     archived = -1, locked = -1, invitable = -1,
//     auto_archive_duration = -1, rate_limit_per_user = -1,
//     const applied_tags[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /channels/{thread.id}. applied_tags is a comma-separated list
// of forum tag ids ("" unchanged, "0" clears all, max 5).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyThread, 11)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyThread", params, "dsdddddss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_ModifyThread", sfid, type, guild_id)
		|| !Check(IsThreadType(type), "DCC_ModifyThread",
			"channel is not a thread"))
		return 0;

	std::string const name = StrParam(amx, params, 2);
	int const archived = static_cast<int>(params[3]);
	int const locked = static_cast<int>(params[4]);
	int const invitable = static_cast<int>(params[5]);
	int const auto_archive = static_cast<int>(params[6]);
	int const rate_limit = static_cast<int>(params[7]);
	std::string const applied_tags = StrParam(amx, params, 8);

	bool tags_changed = false;
	std::vector<Snowflake_t> tags;
	if (!Check(name.empty() || name.size() <= 100, "DCC_ModifyThread",
			"name must be 1-100 characters")
		|| !ValidTriState(archived, "DCC_ModifyThread", "archived")
		|| !ValidTriState(locked, "DCC_ModifyThread", "locked")
		|| !ValidTriState(invitable, "DCC_ModifyThread", "invitable")
		|| !ValidArchiveDuration(auto_archive, "DCC_ModifyThread",
			"auto_archive_duration")
		|| !ValidRange(rate_limit, 0, 21600,
			"DCC_ModifyThread", "rate_limit_per_user")
		|| !ParseTagList(applied_tags, "DCC_ModifyThread",
			tags_changed, tags))
		return 0;

	json body = json::object();
	if (!name.empty())
		body["name"] = name;
	if (archived != -1)
		body["archived"] = archived != 0;
	if (locked != -1)
		body["locked"] = locked != 0;
	if (invitable != -1)
		body["invitable"] = invitable != 0;
	if (auto_archive != -1)
		body["auto_archive_duration"] = auto_archive;
	if (rate_limit != -1)
		body["rate_limit_per_user"] = rate_limit;
	if (tags_changed)
		body["applied_tags"] = tags;
	if (!Check(!body.empty(), "DCC_ModifyThread",
			"nothing to modify (all fields are unchanged sentinels)"))
		return 0;

	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/channels/{:s}", sfid);
	spec.body = DumpBody(body, "DCC_ModifyThread");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 9);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 10, "DCC_ModifyThread", std::move(spec));
}

// native bool:DCC_ModifyForumChannel(DCC_Channel:channel,
//     default_auto_archive_duration = -1,
//     default_thread_rate_limit_per_user = -1, default_sort_order = -1,
//     default_forum_layout = -1, const default_reaction_emoji_id[] = "",
//     const default_reaction_emoji_name[] = "",
//     const available_tags_json[] = "", const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /channels/{channel.id} forum/media defaults. Reaction emoji:
// pass an id (custom) or a name (unicode), "0" id clears it.
// available_tags_json replaces ALL forum tags when given (JSON array
// of {name, moderated, emoji_id, emoji_name} objects, "[]" clears).
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyForumChannel, 11)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyForumChannel", params, "ddddssss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_ModifyForumChannel", sfid, type, guild_id)
		|| !CheckChannelType(type, {15, 16}, "DCC_ModifyForumChannel",
			"channel is not a forum/media channel"))
		return 0;

	int const default_auto_archive = static_cast<int>(params[2]);
	int const default_thread_rate = static_cast<int>(params[3]);
	int const default_sort = static_cast<int>(params[4]);
	int const default_layout = static_cast<int>(params[5]);
	std::string const emoji_id = StrParam(amx, params, 6);
	std::string const emoji_name = StrParam(amx, params, 7);
	std::string const available_tags_json = StrParam(amx, params, 8);

	if (!ValidArchiveDuration(default_auto_archive,
			"DCC_ModifyForumChannel", "default_auto_archive_duration")
		|| !ValidRange(default_thread_rate, 0, 21600,
			"DCC_ModifyForumChannel", "default_thread_rate_limit_per_user")
		|| !ValidRange(default_sort, 0, 1,
			"DCC_ModifyForumChannel", "default_sort_order")
		|| !ValidRange(default_layout, 0, 2,
			"DCC_ModifyForumChannel", "default_forum_layout"))
		return 0;
	if (!emoji_id.empty() && emoji_id != "0"
		&& !ValidSnowflake(emoji_id, "DCC_ModifyForumChannel",
			"default_reaction_emoji_id"))
		return 0;
	if (!Check(emoji_name.size() <= 100, "DCC_ModifyForumChannel",
			"default_reaction_emoji_name is too long"))
		return 0;

	json body = json::object();
	if (default_auto_archive != -1)
		body["default_auto_archive_duration"] = default_auto_archive;
	if (default_thread_rate != -1)
		body["default_thread_rate_limit_per_user"] = default_thread_rate;
	if (default_sort != -1)
		body["default_sort_order"] = default_sort;
	if (default_layout != -1)
		body["default_forum_layout"] = default_layout;
	if (emoji_id == "0")
	{
		body["default_reaction_emoji"] = nullptr;
	}
	else if (!emoji_id.empty() || !emoji_name.empty())
	{
		json emoji = json::object();
		emoji["emoji_id"] = emoji_id.empty() ? json(nullptr) : json(emoji_id);
		emoji["emoji_name"] =
			emoji_name.empty() ? json(nullptr) : json(emoji_name);
		body["default_reaction_emoji"] = std::move(emoji);
	}
	if (!available_tags_json.empty())
	{
		json tags = utils::ParseJsonSafe(available_tags_json);
		if (!Check(!tags.is_discarded() && tags.is_array()
				&& tags.size() <= 20, "DCC_ModifyForumChannel",
				"available_tags_json must be a JSON array of at most "
				"20 forum tag objects"))
			return 0;
		for (auto const &tag : tags)
		{
			std::string tag_name;
			if (!Check(tag.is_object()
					&& utils::TryGetJsonValue(tag, tag_name, "name")
					&& !tag_name.empty() && tag_name.size() <= 20,
					"DCC_ModifyForumChannel",
					"every forum tag needs a name of 1-20 characters"))
				return 0;
		}
		body["available_tags"] = std::move(tags);
	}
	if (!Check(!body.empty(), "DCC_ModifyForumChannel",
			"nothing to modify (all fields are unchanged sentinels)"))
		return 0;

	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/channels/{:s}", sfid);
	spec.body = DumpBody(body, "DCC_ModifyForumChannel");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 9);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 10, "DCC_ModifyForumChannel",
		std::move(spec));
}

// native bool:DCC_DeleteChannelEx(DCC_Channel:channel,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /channels/{channel.id} (also closes DM/group DM/thread).
// The cache entry is removed by the CHANNEL_DELETE / THREAD_DELETE
// gateway event, not here, so the typed forward still fires once.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteChannelEx, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteChannelEx", params, "ds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_DeleteChannelEx", sfid, type, guild_id))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/channels/{:s}", sfid);
	spec.audit_reason = StrParam(amx, params, 2);
	return SendChannelRest(amx, params, 3, "DCC_DeleteChannelEx",
		std::move(spec));
}

// native bool:DCC_PutChannelPermissionOverwrite(DCC_Channel:channel,
//     const overwrite_id[], DCC_PermissionOverwriteType:type,
//     const allow[] = "0", const deny[] = "0",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /channels/{channel.id}/permissions/{overwrite.id}; allow/deny
// are permission bitfields as decimal strings.
AMX_DEFINE_NATIVE_IMPL(DCC_PutChannelPermissionOverwrite, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_PutChannelPermissionOverwrite",
		params, "dsdsss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_PutChannelPermissionOverwrite",
			sfid, type, guild_id))
		return 0;
	std::string const overwrite_id = StrParam(amx, params, 2);
	int const overwrite_type = static_cast<int>(params[3]);
	std::string allow = StrParam(amx, params, 4);
	std::string deny = StrParam(amx, params, 5);
	if (!ValidSnowflake(overwrite_id, "DCC_PutChannelPermissionOverwrite",
			"overwrite_id")
		|| !Check(overwrite_type == 0 || overwrite_type == 1,
			"DCC_PutChannelPermissionOverwrite",
			"type must be DCC_OVERWRITE_ROLE (0) or DCC_OVERWRITE_MEMBER (1)")
		|| !ValidPermissionString(allow,
			"DCC_PutChannelPermissionOverwrite", "allow")
		|| !ValidPermissionString(deny,
			"DCC_PutChannelPermissionOverwrite", "deny"))
		return 0;

	json body = json{
		{"type", overwrite_type},
		{"allow", allow},
		{"deny", deny}};
	RequestSpec spec;
	spec.method = "PUT";
	spec.path = fmt::format("/channels/{:s}/permissions/{:s}",
		sfid, overwrite_id);
	spec.body = DumpBody(body, "DCC_PutChannelPermissionOverwrite");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 6);
	return SendChannelRest(amx, params, 7,
		"DCC_PutChannelPermissionOverwrite", std::move(spec));
}

// native bool:DCC_DeleteChannelPermissionOverwrite(DCC_Channel:channel,
//     const overwrite_id[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /channels/{channel.id}/permissions/{overwrite.id}
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteChannelPermissionOverwrite, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteChannelPermissionOverwrite",
		params, "dss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_DeleteChannelPermissionOverwrite",
			sfid, type, guild_id))
		return 0;
	std::string const overwrite_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(overwrite_id,
			"DCC_DeleteChannelPermissionOverwrite", "overwrite_id"))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/channels/{:s}/permissions/{:s}",
		sfid, overwrite_id);
	spec.audit_reason = StrParam(amx, params, 3);
	return SendChannelRest(amx, params, 4,
		"DCC_DeleteChannelPermissionOverwrite", std::move(spec));
}

// native bool:DCC_GetChannelInvites(DCC_Channel:channel,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/invites (array in the callback body)
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelInvites, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelInvites", params, "d");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_GetChannelInvites", sfid, type, guild_id)
		|| !Check(type != 1 && type != 3, "DCC_GetChannelInvites",
			"DM/group DM channels have no invites"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}/invites", sfid);
	return SendChannelRest(amx, params, 2, "DCC_GetChannelInvites",
		std::move(spec));
}

// native bool:DCC_CreateChannelInvite(DCC_Channel:channel,
//     max_age = 86400, max_uses = 0, bool:temporary = false,
//     bool:unique = false, target_type = -1,
//     const target_user_id[] = "", const target_application_id[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/invites. max_age 0 = never expires,
// max_uses 0 = unlimited. target_type: -1 none, 1 stream (needs
// target_user_id), 2 embedded application (needs
// target_application_id).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateChannelInvite, 11)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateChannelInvite", params,
		"ddddddsss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_CreateChannelInvite",
			sfid, type, guild_id)
		|| !Check(type != 1 && type != 3, "DCC_CreateChannelInvite",
			"DM/group DM channels have no invites"))
		return 0;
	int const max_age = static_cast<int>(params[2]);
	int const max_uses = static_cast<int>(params[3]);
	bool const temporary = params[4] != 0;
	bool const unique = params[5] != 0;
	int const target_type = static_cast<int>(params[6]);
	std::string const target_user_id = StrParam(amx, params, 7);
	std::string const target_application_id = StrParam(amx, params, 8);
	if (!Check(max_age >= 0 && max_age <= 604800,
			"DCC_CreateChannelInvite", "max_age must be 0-604800 seconds")
		|| !Check(max_uses >= 0 && max_uses <= 100,
			"DCC_CreateChannelInvite", "max_uses must be 0-100")
		|| !Check(target_type == -1 || target_type == 1 || target_type == 2,
			"DCC_CreateChannelInvite",
			"target_type must be -1, 1 (stream) or 2 (embedded application)"))
		return 0;
	if (target_type == 1
		&& !ValidSnowflake(target_user_id, "DCC_CreateChannelInvite",
			"target_user_id"))
		return 0;
	if (target_type == 2
		&& !ValidSnowflake(target_application_id, "DCC_CreateChannelInvite",
			"target_application_id"))
		return 0;

	json body = json{
		{"max_age", max_age},
		{"max_uses", max_uses},
		{"temporary", temporary},
		{"unique", unique}};
	if (target_type != -1)
	{
		body["target_type"] = target_type;
		if (target_type == 1)
			body["target_user_id"] = target_user_id;
		else
			body["target_application_id"] = target_application_id;
	}
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/invites", sfid);
	spec.body = DumpBody(body, "DCC_CreateChannelInvite");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 9);
	return SendChannelRest(amx, params, 10, "DCC_CreateChannelInvite",
		std::move(spec));
}

// native bool:DCC_FollowAnnouncementChannel(DCC_Channel:channel,
//     DCC_Channel:webhook_channel, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/followers; announcements from `channel`
// are crossposted into `webhook_channel` via a webhook Discord
// creates there. Body: {channel_id, webhook_id}.
AMX_DEFINE_NATIVE_IMPL(DCC_FollowAnnouncementChannel, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FollowAnnouncementChannel", params, "dd");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	Snowflake_t webhook_sfid;
	int webhook_type = -1;
	GuildId_t webhook_guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_FollowAnnouncementChannel",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {5}, "DCC_FollowAnnouncementChannel",
			"channel is not an announcement channel")
		|| !ResolveChannel(params, 2, "DCC_FollowAnnouncementChannel",
			webhook_sfid, webhook_type, webhook_guild_id)
		|| !CheckChannelType(webhook_type, {0, 5},
			"DCC_FollowAnnouncementChannel",
			"webhook_channel must be a text/announcement channel"))
		return 0;
	json body = json{{"webhook_channel_id", webhook_sfid}};
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/followers", sfid);
	spec.body = DumpBody(body, "DCC_FollowAnnouncementChannel");
	if (spec.body.empty())
		return 0;
	return SendChannelRest(amx, params, 3, "DCC_FollowAnnouncementChannel",
		std::move(spec));
}

// native bool:DCC_TriggerChannelTyping(DCC_Channel:channel,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/typing (callback/audit-free variant of
// DCC_TriggerBotTypingIndicator, which stays unchanged)
AMX_DEFINE_NATIVE_IMPL(DCC_TriggerChannelTyping, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_TriggerChannelTyping", params, "d");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_TriggerChannelTyping",
			sfid, type, guild_id)
		|| !Check(type == 0 || type == 1 || type == 3 || type == 5
				|| IsThreadType(type), "DCC_TriggerChannelTyping",
			"typing indicator needs a text/DM/thread channel"))
		return 0;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/typing", sfid);
	return SendChannelRest(amx, params, 2, "DCC_TriggerChannelTyping",
		std::move(spec));
}

// native bool:DCC_AddGroupDmRecipient(DCC_Channel:channel,
//     const user_id[], const access_token[] = "", const nick[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /channels/{channel.id}/recipients/{user.id}. access_token is
// the recipient's OAuth2 token with the gdm.join scope; it is sent
// to Discord only and never logged.
AMX_DEFINE_NATIVE_IMPL(DCC_AddGroupDmRecipient, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddGroupDmRecipient", params, "dsss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_AddGroupDmRecipient",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {3}, "DCC_AddGroupDmRecipient",
			"channel is not a group DM"))
		return 0;
	std::string const user_id = StrParam(amx, params, 2);
	std::string const access_token = StrParam(amx, params, 3);
	std::string const nick = StrParam(amx, params, 4);
	if (!ValidSnowflake(user_id, "DCC_AddGroupDmRecipient", "user_id")
		|| !Check(access_token.size() <= 512
				&& !HasControlChars(access_token),
			"DCC_AddGroupDmRecipient", "access_token is invalid")
		|| !Check(nick.size() <= 32, "DCC_AddGroupDmRecipient",
			"nick must be at most 32 characters"))
		return 0;
	json body = json::object();
	if (!access_token.empty())
		body["access_token"] = access_token;
	if (!nick.empty())
		body["nick"] = nick;
	RequestSpec spec;
	spec.method = "PUT";
	spec.path = fmt::format("/channels/{:s}/recipients/{:s}", sfid, user_id);
	spec.body = DumpBody(body, "DCC_AddGroupDmRecipient");
	if (spec.body.empty() && !body.empty())
		return 0;
	return SendChannelRest(amx, params, 5, "DCC_AddGroupDmRecipient",
		std::move(spec));
}

// native bool:DCC_RemoveGroupDmRecipient(DCC_Channel:channel,
//     const user_id[], const callback[] = "", const format[] = "",
//     {Float, _}:...);
// DELETE /channels/{channel.id}/recipients/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveGroupDmRecipient, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveGroupDmRecipient", params, "ds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_RemoveGroupDmRecipient",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {3}, "DCC_RemoveGroupDmRecipient",
			"channel is not a group DM"))
		return 0;
	std::string const user_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(user_id, "DCC_RemoveGroupDmRecipient", "user_id"))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/channels/{:s}/recipients/{:s}", sfid, user_id);
	return SendChannelRest(amx, params, 3, "DCC_RemoveGroupDmRecipient",
		std::move(spec));
}

// native bool:DCC_ModifyGuildChannelPositions(DCC_Guild:guild,
//     const positions[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /guilds/{guild.id}/channels. positions is a comma-separated
// list of "channel_id:position[:parent_id[:lock_permissions]]"
// entries (parent_id "0" = no parent, lock_permissions 0/1), e.g.
// "111:0,222:1:333:1". Discord answers 204; cached positions/parents
// are updated locally before the callback.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildChannelPositions, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyGuildChannelPositions",
		params, "dss");
	GuildId_t const guild_pawn_id = static_cast<GuildId_t>(params[1]);
	Guild_t const &guild = GuildManager::Get()->FindGuild(guild_pawn_id);
	if (!Check(guild != nullptr, "DCC_ModifyGuildChannelPositions",
			"invalid guild id (not cached)"))
		return 0;
	Snowflake_t const guild_sfid = guild->GetId();
	std::string const positions = StrParam(amx, params, 2);
	if (!Check(!positions.empty() && positions.size() <= 32768,
			"DCC_ModifyGuildChannelPositions",
			"positions must be a non-empty entry list"))
		return 0;

	json body = json::array();
	std::size_t start = 0;
	while (start <= positions.size())
	{
		std::size_t const comma = positions.find(',', start);
		std::string const entry = positions.substr(start,
			comma == std::string::npos ? std::string::npos : comma - start);

		// Split "id:position[:parent[:lock]]".
		std::vector<std::string> fields;
		std::size_t field_start = 0;
		while (field_start <= entry.size())
		{
			std::size_t const colon = entry.find(':', field_start);
			fields.push_back(entry.substr(field_start,
				colon == std::string::npos
					? std::string::npos : colon - field_start));
			if (colon == std::string::npos)
				break;
			field_start = colon + 1;
		}
		if (!Check(fields.size() >= 2 && fields.size() <= 4,
				"DCC_ModifyGuildChannelPositions",
				"each entry must be channel_id:position"
				"[:parent_id[:lock_permissions]]"))
			return 0;
		if (!ValidSnowflake(fields[0], "DCC_ModifyGuildChannelPositions",
				"channel_id"))
			return 0;
		std::uint64_t position = 0;
		if (!Check(utils::ParseSnowflake(fields[1], position)
				&& position <= 10000,
				"DCC_ModifyGuildChannelPositions",
				"position must be an integer between 0 and 10000"))
			return 0;
		json item = json{
			{"id", fields[0]},
			{"position", static_cast<int>(position)}};
		if (fields.size() >= 3)
		{
			if (fields[2] == "0")
			{
				item["parent_id"] = nullptr;
			}
			else
			{
				if (!ValidSnowflake(fields[2],
						"DCC_ModifyGuildChannelPositions", "parent_id"))
					return 0;
				item["parent_id"] = fields[2];
			}
		}
		if (fields.size() >= 4)
		{
			if (!Check(fields[3] == "0" || fields[3] == "1",
					"DCC_ModifyGuildChannelPositions",
					"lock_permissions must be 0 or 1"))
				return 0;
			item["lock_permissions"] = fields[3] == "1";
		}
		body.push_back(std::move(item));
		if (comma == std::string::npos)
			break;
		start = comma + 1;
	}
	if (!Check(body.size() >= 1 && body.size() <= 500,
			"DCC_ModifyGuildChannelPositions",
			"at most 500 channel positions per request"))
		return 0;

	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/guilds/{:s}/channels", guild_sfid);
	spec.body = DumpBody(body, "DCC_ModifyGuildChannelPositions");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 3);
	spec.mode = CacheMode::Positions;
	spec.aux = std::move(body);
	return SendChannelRest(amx, params, 4, "DCC_ModifyGuildChannelPositions",
		std::move(spec));
}

// native bool:DCC_SetVoiceChannelStatus(DCC_Channel:channel,
//     const status[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT /channels/{channel.id}/voice-status; "" clears the status.
AMX_DEFINE_NATIVE_IMPL(DCC_SetVoiceChannelStatus, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetVoiceChannelStatus", params, "ds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_SetVoiceChannelStatus",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {2, 13}, "DCC_SetVoiceChannelStatus",
			"channel is not a voice/stage channel"))
		return 0;
	std::string const status = StrParam(amx, params, 2);
	if (!Check(status.size() <= 500, "DCC_SetVoiceChannelStatus",
			"status must be at most 500 characters"))
		return 0;
	json body = json::object();
	if (status.empty())
		body["status"] = nullptr;
	else
		body["status"] = status;
	RequestSpec spec;
	spec.method = "PUT";
	spec.path = fmt::format("/channels/{:s}/voice-status", sfid);
	spec.body = DumpBody(body, "DCC_SetVoiceChannelStatus");
	if (spec.body.empty())
		return 0;
	return SendChannelRest(amx, params, 3, "DCC_SetVoiceChannelStatus",
		std::move(spec));
}

// ---------------------------------------------------------------------------
// Threads / forum / media
// ---------------------------------------------------------------------------

namespace
{
	// Shared thread-op guard: cached channel of a thread type.
	bool ResolveThread(cell *params, const char *native_name,
		Snowflake_t &sfid)
	{
		int type = -1;
		GuildId_t guild_id = INVALID_GUILD_ID;
		return ResolveChannel(params, 1, native_name, sfid, type, guild_id)
			&& Check(IsThreadType(type), native_name,
				"channel is not a thread");
	}
} // namespace

// native bool:DCC_CreateThreadFromMessage(DCC_Channel:channel,
//     const message_id[], const name[],
//     auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY,
//     rate_limit_per_user = -1, const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/messages/{message.id}/threads; the new
// thread is cached before the callback (DCC_GetCreatedChannel()).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateThreadFromMessage, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateThreadFromMessage", params,
		"dssdds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_CreateThreadFromMessage",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {0, 5}, "DCC_CreateThreadFromMessage",
			"threads from a message need a text/announcement channel"))
		return 0;
	std::string const message_id = StrParam(amx, params, 2);
	std::string const name = StrParam(amx, params, 3);
	int const auto_archive = static_cast<int>(params[4]);
	int const rate_limit = static_cast<int>(params[5]);
	if (!ValidSnowflake(message_id, "DCC_CreateThreadFromMessage",
			"message_id")
		|| !Check(!name.empty() && name.size() <= 100,
			"DCC_CreateThreadFromMessage", "name must be 1-100 characters")
		|| !Check(auto_archive == 60 || auto_archive == 1440
				|| auto_archive == 4320 || auto_archive == 10080,
			"DCC_CreateThreadFromMessage",
			"auto_archive_duration must be 60/1440/4320/10080 minutes")
		|| !ValidRange(rate_limit, 0, 21600,
			"DCC_CreateThreadFromMessage", "rate_limit_per_user"))
		return 0;
	json body = json{
		{"name", name},
		{"auto_archive_duration", auto_archive}};
	if (rate_limit != -1)
		body["rate_limit_per_user"] = rate_limit;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/messages/{:s}/threads",
		sfid, message_id);
	spec.body = DumpBody(body, "DCC_CreateThreadFromMessage");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 6);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 7, "DCC_CreateThreadFromMessage",
		std::move(spec));
}

// native bool:DCC_CreateThread(DCC_Channel:channel, const name[],
//     DCC_ChannelType:type = PUBLIC_THREAD,
//     auto_archive_duration = DCC_THREAD_ARCHIVE_1_DAY,
//     invitable = -1, rate_limit_per_user = -1,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/threads (without a message). type is
// PUBLIC_THREAD (11) or PRIVATE_THREAD (12); ANNOUNCEMENT_THREAD
// (10) only under an announcement channel. invitable only applies
// to private threads.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateThread, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateThread", params, "dsdddds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_CreateThread", sfid, type, guild_id)
		|| !CheckChannelType(type, {0, 5}, "DCC_CreateThread",
			"threads without a message need a text/announcement channel "
			"(use DCC_CreateForumThread for forum/media)"))
		return 0;
	std::string const name = StrParam(amx, params, 2);
	int const thread_type = static_cast<int>(params[3]);
	int const auto_archive = static_cast<int>(params[4]);
	int const invitable = static_cast<int>(params[5]);
	int const rate_limit = static_cast<int>(params[6]);
	if (!Check(!name.empty() && name.size() <= 100, "DCC_CreateThread",
			"name must be 1-100 characters")
		|| !Check(thread_type == 10 || thread_type == 11 || thread_type == 12,
			"DCC_CreateThread",
			"type must be ANNOUNCEMENT_THREAD/PUBLIC_THREAD/PRIVATE_THREAD")
		|| !Check(thread_type != 10 || type == 5, "DCC_CreateThread",
			"announcement threads need an announcement channel")
		|| !Check(auto_archive == 60 || auto_archive == 1440
				|| auto_archive == 4320 || auto_archive == 10080,
			"DCC_CreateThread",
			"auto_archive_duration must be 60/1440/4320/10080 minutes")
		|| !ValidTriState(invitable, "DCC_CreateThread", "invitable")
		|| !ValidRange(rate_limit, 0, 21600,
			"DCC_CreateThread", "rate_limit_per_user"))
		return 0;
	json body = json{
		{"name", name},
		{"type", thread_type},
		{"auto_archive_duration", auto_archive}};
	if (invitable != -1)
		body["invitable"] = invitable != 0;
	if (rate_limit != -1)
		body["rate_limit_per_user"] = rate_limit;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/threads", sfid);
	spec.body = DumpBody(body, "DCC_CreateThread");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 7);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 8, "DCC_CreateThread", std::move(spec));
}

// native bool:DCC_CreateForumThread(DCC_Channel:channel,
//     const name[], const message_content[],
//     const applied_tags[] = "", auto_archive_duration = -1,
//     rate_limit_per_user = -1, const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /channels/{channel.id}/threads on a forum/media channel with
// the starter message. applied_tags: comma-separated tag ids, max 5.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateForumThread, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateForumThread", params, "dsssdds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_CreateForumThread",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {15, 16}, "DCC_CreateForumThread",
			"channel is not a forum/media channel"))
		return 0;
	std::string const name = StrParam(amx, params, 2);
	std::string const content = StrParam(amx, params, 3);
	std::string const applied_tags = StrParam(amx, params, 4);
	int const auto_archive = static_cast<int>(params[5]);
	int const rate_limit = static_cast<int>(params[6]);
	bool tags_changed = false;
	std::vector<Snowflake_t> tags;
	if (!Check(!name.empty() && name.size() <= 100, "DCC_CreateForumThread",
			"name must be 1-100 characters")
		|| !Check(!content.empty() && content.size() <= 2000,
			"DCC_CreateForumThread",
			"message_content must be 1-2000 characters")
		|| !ParseTagList(applied_tags, "DCC_CreateForumThread",
			tags_changed, tags)
		|| !ValidArchiveDuration(auto_archive, "DCC_CreateForumThread",
			"auto_archive_duration")
		|| !ValidRange(rate_limit, 0, 21600,
			"DCC_CreateForumThread", "rate_limit_per_user"))
		return 0;
	json body = json{
		{"name", name},
		{"message", json{{"content", content}}}};
	if (tags_changed && !tags.empty())
		body["applied_tags"] = tags;
	if (auto_archive != -1)
		body["auto_archive_duration"] = auto_archive;
	if (rate_limit != -1)
		body["rate_limit_per_user"] = rate_limit;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/channels/{:s}/threads", sfid);
	spec.body = DumpBody(body, "DCC_CreateForumThread");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 7);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 8, "DCC_CreateForumThread",
		std::move(spec));
}

// native bool:DCC_JoinThread(DCC_Channel:thread,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT /channels/{thread.id}/thread-members/@me
AMX_DEFINE_NATIVE_IMPL(DCC_JoinThread, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_JoinThread", params, "d");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_JoinThread", sfid))
		return 0;
	RequestSpec spec;
	spec.method = "PUT";
	spec.path = fmt::format("/channels/{:s}/thread-members/@me", sfid);
	return SendChannelRest(amx, params, 2, "DCC_JoinThread", std::move(spec));
}

// native bool:DCC_LeaveThread(DCC_Channel:thread,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /channels/{thread.id}/thread-members/@me
AMX_DEFINE_NATIVE_IMPL(DCC_LeaveThread, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_LeaveThread", params, "d");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_LeaveThread", sfid))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/channels/{:s}/thread-members/@me", sfid);
	return SendChannelRest(amx, params, 2, "DCC_LeaveThread", std::move(spec));
}

// native bool:DCC_AddThreadMember(DCC_Channel:thread,
//     const user_id[], const callback[] = "", const format[] = "",
//     {Float, _}:...);
// PUT /channels/{thread.id}/thread-members/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_AddThreadMember, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_AddThreadMember", params, "ds");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_AddThreadMember", sfid))
		return 0;
	std::string const user_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(user_id, "DCC_AddThreadMember", "user_id"))
		return 0;
	RequestSpec spec;
	spec.method = "PUT";
	spec.path = fmt::format("/channels/{:s}/thread-members/{:s}",
		sfid, user_id);
	return SendChannelRest(amx, params, 3, "DCC_AddThreadMember",
		std::move(spec));
}

// native bool:DCC_RemoveThreadMember(DCC_Channel:thread,
//     const user_id[], const callback[] = "", const format[] = "",
//     {Float, _}:...);
// DELETE /channels/{thread.id}/thread-members/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_RemoveThreadMember, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RemoveThreadMember", params, "ds");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_RemoveThreadMember", sfid))
		return 0;
	std::string const user_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(user_id, "DCC_RemoveThreadMember", "user_id"))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/channels/{:s}/thread-members/{:s}",
		sfid, user_id);
	return SendChannelRest(amx, params, 3, "DCC_RemoveThreadMember",
		std::move(spec));
}

// native bool:DCC_GetThreadMember(DCC_Channel:thread,
//     const user_id[], bool:with_member = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{thread.id}/thread-members/{user.id}
AMX_DEFINE_NATIVE_IMPL(DCC_GetThreadMember, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetThreadMember", params, "dsd");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_GetThreadMember", sfid))
		return 0;
	std::string const user_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(user_id, "DCC_GetThreadMember", "user_id"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}/thread-members/{:s}",
		sfid, user_id)
		+ BuildListQuery(params[3] != 0, true, "", "", -1);
	return SendChannelRest(amx, params, 4, "DCC_GetThreadMember",
		std::move(spec));
}

// native bool:DCC_ListThreadMembers(DCC_Channel:thread,
//     bool:with_member = false, const after[] = "", limit = -1,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{thread.id}/thread-members (array in callback body;
// after is a user snowflake for pagination, limit 1-100)
AMX_DEFINE_NATIVE_IMPL(DCC_ListThreadMembers, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListThreadMembers", params, "ddsd");
	Snowflake_t sfid;
	if (!ResolveThread(params, "DCC_ListThreadMembers", sfid))
		return 0;
	std::string const after = StrParam(amx, params, 3);
	int const limit = static_cast<int>(params[4]);
	if (!ValidListLimit(limit, "DCC_ListThreadMembers"))
		return 0;
	if (!after.empty()
		&& !ValidSnowflake(after, "DCC_ListThreadMembers", "after"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}/thread-members", sfid)
		+ BuildListQuery(params[2] != 0, true, "", after, limit);
	return SendChannelRest(amx, params, 5, "DCC_ListThreadMembers",
		std::move(spec));
}

namespace
{
	// Shared archived-thread list tail. before_is_snowflake selects
	// the joined-private variant (thread id) over the ISO8601 one.
	cell ListArchivedThreads(AMX *amx, cell *params, const char *native_name,
		const char *route, bool before_is_snowflake)
	{
		Snowflake_t sfid;
		int type = -1;
		GuildId_t guild_id = INVALID_GUILD_ID;
		if (!ResolveChannel(params, 1, native_name, sfid, type, guild_id)
			|| !CheckChannelType(type, {0, 5, 15, 16}, native_name,
				"archived threads need a text/announcement/forum/media "
				"parent channel"))
			return 0;
		std::string const before = StrParam(amx, params, 2);
		int const limit = static_cast<int>(params[3]);
		if (!ValidListLimit(limit, native_name))
			return 0;
		if (before_is_snowflake)
		{
			if (!before.empty()
				&& !ValidSnowflake(before, native_name, "before"))
				return 0;
		}
		else if (!ValidIso8601(before, native_name))
		{
			return 0;
		}
		RequestSpec spec;
		spec.method = "GET";
		spec.path = fmt::format("/channels/{:s}{:s}", sfid, route)
			+ BuildListQuery(false, false, before, "", limit);
		// Listed threads enter the cache before the callback.
		spec.mode = CacheMode::ThreadList;
		return SendChannelRest(amx, params, 4, native_name, std::move(spec));
	}
} // namespace

// native bool:DCC_ListPublicArchivedThreads(DCC_Channel:channel,
//     const before[] = "", limit = -1, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/threads/archived/public; before is an
// ISO8601 timestamp. Body: {threads, members, has_more}.
AMX_DEFINE_NATIVE_IMPL(DCC_ListPublicArchivedThreads, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListPublicArchivedThreads", params,
		"dsd");
	return ListArchivedThreads(amx, params, "DCC_ListPublicArchivedThreads",
		"/threads/archived/public", false);
}

// native bool:DCC_ListPrivateArchivedThreads(DCC_Channel:channel,
//     const before[] = "", limit = -1, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/threads/archived/private (MANAGE_THREADS)
AMX_DEFINE_NATIVE_IMPL(DCC_ListPrivateArchivedThreads, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListPrivateArchivedThreads", params,
		"dsd");
	return ListArchivedThreads(amx, params, "DCC_ListPrivateArchivedThreads",
		"/threads/archived/private", false);
}

// native bool:DCC_ListJoinedPrivateArchivedThreads(DCC_Channel:channel,
//     const before[] = "", limit = -1, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/users/@me/threads/archived/private;
// before is a thread snowflake here, not a timestamp.
AMX_DEFINE_NATIVE_IMPL(DCC_ListJoinedPrivateArchivedThreads, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListJoinedPrivateArchivedThreads",
		params, "dsd");
	return ListArchivedThreads(amx, params,
		"DCC_ListJoinedPrivateArchivedThreads",
		"/users/@me/threads/archived/private", true);
}

// native bool:DCC_ListActiveGuildThreads(DCC_Guild:guild,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /guilds/{guild.id}/threads/active; listed threads are cached
// before the callback. Body: {threads, members}.
AMX_DEFINE_NATIVE_IMPL(DCC_ListActiveGuildThreads, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ListActiveGuildThreads", params, "d");
	GuildId_t const guild_pawn_id = static_cast<GuildId_t>(params[1]);
	Guild_t const &guild = GuildManager::Get()->FindGuild(guild_pawn_id);
	if (!Check(guild != nullptr, "DCC_ListActiveGuildThreads",
			"invalid guild id (not cached)"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/guilds/{:s}/threads/active", guild->GetId());
	spec.mode = CacheMode::ThreadList;
	return SendChannelRest(amx, params, 2, "DCC_ListActiveGuildThreads",
		std::move(spec));
}

// ---------------------------------------------------------------------------
// Stage instances
// ---------------------------------------------------------------------------

// native bool:DCC_CreateStageInstance(DCC_Channel:channel,
//     const topic[], privacy_level = DCC_STAGE_PRIVACY_GUILD_ONLY,
//     bool:send_start_notification = false,
//     const guild_scheduled_event_id[] = "",
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /stage-instances on a stage channel (type 13)
AMX_DEFINE_NATIVE_IMPL(DCC_CreateStageInstance, 8)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateStageInstance", params,
		"dsddss");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_CreateStageInstance",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {13}, "DCC_CreateStageInstance",
			"channel is not a stage channel"))
		return 0;
	std::string const topic = StrParam(amx, params, 2);
	int const privacy_level = static_cast<int>(params[3]);
	bool const send_start_notification = params[4] != 0;
	std::string const scheduled_event_id = StrParam(amx, params, 5);
	if (!Check(!topic.empty() && topic.size() <= 120,
			"DCC_CreateStageInstance", "topic must be 1-120 characters")
		|| !Check(privacy_level == 1 || privacy_level == 2,
			"DCC_CreateStageInstance",
			"privacy_level must be DCC_STAGE_PRIVACY_PUBLIC (1) or "
			"DCC_STAGE_PRIVACY_GUILD_ONLY (2)"))
		return 0;
	if (!scheduled_event_id.empty()
		&& !ValidSnowflake(scheduled_event_id, "DCC_CreateStageInstance",
			"guild_scheduled_event_id"))
		return 0;
	json body = json{
		{"channel_id", sfid},
		{"topic", topic},
		{"privacy_level", privacy_level},
		{"send_start_notification", send_start_notification}};
	if (!scheduled_event_id.empty())
		body["guild_scheduled_event_id"] = scheduled_event_id;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = "/stage-instances";
	spec.body = DumpBody(body, "DCC_CreateStageInstance");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 6);
	spec.mode = CacheMode::StageInstance;
	return SendChannelRest(amx, params, 7, "DCC_CreateStageInstance",
		std::move(spec));
}

// native bool:DCC_GetStageInstance(DCC_Channel:channel,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /stage-instances/{channel.id}
AMX_DEFINE_NATIVE_IMPL(DCC_GetStageInstance, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetStageInstance", params, "d");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_GetStageInstance",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {13}, "DCC_GetStageInstance",
			"channel is not a stage channel"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/stage-instances/{:s}", sfid);
	spec.mode = CacheMode::StageInstance;
	return SendChannelRest(amx, params, 2, "DCC_GetStageInstance",
		std::move(spec));
}

// native bool:DCC_ModifyStageInstance(DCC_Channel:channel,
//     const topic[] = "", privacy_level = -1,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /stage-instances/{channel.id}; "" / -1 leaves unchanged.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyStageInstance, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyStageInstance", params, "dsds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_ModifyStageInstance",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {13}, "DCC_ModifyStageInstance",
			"channel is not a stage channel"))
		return 0;
	std::string const topic = StrParam(amx, params, 2);
	int const privacy_level = static_cast<int>(params[3]);
	if (!Check(topic.size() <= 120, "DCC_ModifyStageInstance",
			"topic must be at most 120 characters")
		|| !Check(privacy_level == -1 || privacy_level == 1
				|| privacy_level == 2, "DCC_ModifyStageInstance",
			"privacy_level must be -1 (unchanged), 1 or 2"))
		return 0;
	json body = json::object();
	if (!topic.empty())
		body["topic"] = topic;
	if (privacy_level != -1)
		body["privacy_level"] = privacy_level;
	if (!Check(!body.empty(), "DCC_ModifyStageInstance",
			"nothing to modify (all fields are unchanged sentinels)"))
		return 0;
	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/stage-instances/{:s}", sfid);
	spec.body = DumpBody(body, "DCC_ModifyStageInstance");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 4);
	spec.mode = CacheMode::StageInstance;
	return SendChannelRest(amx, params, 5, "DCC_ModifyStageInstance",
		std::move(spec));
}

// native bool:DCC_DeleteStageInstance(DCC_Channel:channel,
//     const audit_reason[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE /stage-instances/{channel.id}; the stage channel itself
// stays cached, its stored stage topic/privacy are cleared.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteStageInstance, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteStageInstance", params, "ds");
	Snowflake_t sfid;
	int type = -1;
	GuildId_t guild_id = INVALID_GUILD_ID;
	if (!ResolveChannel(params, 1, "DCC_DeleteStageInstance",
			sfid, type, guild_id)
		|| !CheckChannelType(type, {13}, "DCC_DeleteStageInstance",
			"channel is not a stage channel"))
		return 0;
	RequestSpec spec;
	spec.method = "DELETE";
	spec.path = fmt::format("/stage-instances/{:s}", sfid);
	spec.audit_reason = StrParam(amx, params, 2);
	spec.mode = CacheMode::StageInstanceDeleted;
	spec.channel_sfid = sfid;
	return SendChannelRest(amx, params, 3, "DCC_DeleteStageInstance",
		std::move(spec));
}

// ---------------------------------------------------------------------------
// Cache getters (synchronous)
// ---------------------------------------------------------------------------

namespace
{
	bool ResolveForGetter(cell *params, const char *native_name,
		Channel_t const *&channel)
	{
		ChannelId_t const channel_id = static_cast<ChannelId_t>(params[1]);
		Channel_t const &found =
			ChannelManager::Get()->FindChannel(channel_id);
		if (!found)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid channel id '{}'", native_name, channel_id);
			return false;
		}
		channel = &found;
		return true;
	}

	cell WriteIntRef(AMX *amx, cell *params, const char *native_name,
		int value)
	{
		cell *dest = nullptr;
		if (amx_GetAddr(amx, params[2], &dest) != AMX_ERR_NONE
			|| dest == nullptr)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid reference", native_name);
			return 0;
		}
		*dest = static_cast<cell>(value);
		return 1;
	}

	cell WriteStringDest(AMX *amx, cell *params, std::string const &value)
	{
		cell const size = params[3] < 0 ? 0 : params[3];
		return amx_SetCppString(amx, params[2], value, size) == AMX_ERR_NONE
			? 1 : 0;
	}
} // namespace

// native DCC_Channel:DCC_GetCreatedChannel();
// Channel created/fetched by the REST call whose callback is running
// (same slot as DCC_GetCreatedGuildChannel), INVALID outside it or
// when the request failed.
AMX_DEFINE_NATIVE_IMPL(DCC_GetCreatedChannel, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetCreatedChannel", params, "");
	return ChannelManager::Get()->GetCreatedGuildChannelId();
}

// native DCC_GetChannelBitrate(DCC_Channel:channel, &bitrate);
// -1 when no payload has reported a bitrate yet.
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelBitrate, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelBitrate", params, "dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelBitrate", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_GetChannelBitrate",
		(*channel)->GetBitrate());
}

// native DCC_GetChannelUserLimit(DCC_Channel:channel, &user_limit);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelUserLimit, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelUserLimit", params, "dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelUserLimit", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_GetChannelUserLimit",
		(*channel)->GetUserLimit());
}

// native DCC_GetChannelRateLimitPerUser(DCC_Channel:channel, &rate_limit);
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelRateLimitPerUser, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelRateLimitPerUser", params,
		"dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelRateLimitPerUser", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_GetChannelRateLimitPerUser",
		(*channel)->GetRateLimitPerUser());
}

// native DCC_GetChannelFlags(DCC_Channel:channel, &flags);
// -1 when unknown. Channel flag bits: DCC_CHANNEL_FLAG_* in the .inc.
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelFlags, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelFlags", params, "dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelFlags", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_GetChannelFlags",
		(*channel)->GetFlags());
}

// native DCC_IsChannelArchived(DCC_Channel:thread, &bool:is_archived);
AMX_DEFINE_NATIVE_IMPL(DCC_IsChannelArchived, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsChannelArchived", params, "dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_IsChannelArchived", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_IsChannelArchived",
		(*channel)->IsArchived() ? 1 : 0);
}

// native DCC_IsChannelLocked(DCC_Channel:thread, &bool:is_locked);
AMX_DEFINE_NATIVE_IMPL(DCC_IsChannelLocked, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_IsChannelLocked", params, "dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_IsChannelLocked", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_IsChannelLocked",
		(*channel)->IsLocked() ? 1 : 0);
}

// native DCC_GetChannelOwnerId(DCC_Channel:channel, dest[],
//     max_size = sizeof dest);
// Thread owner snowflake; empty dest for non-threads/unknown.
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelOwnerId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelOwnerId", params, "drd");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelOwnerId", channel))
		return 0;
	return WriteStringDest(amx, params, (*channel)->GetOwnerId());
}

// native DCC_GetChannelParentId(DCC_Channel:channel, dest[],
//     max_size = sizeof dest);
// Parent snowflake (category for guild channels, text/forum channel
// for threads); empty dest when there is no parent. Unlike
// DCC_GetChannelParentCategory this also works when the parent
// itself is not cached.
AMX_DEFINE_NATIVE_IMPL(DCC_GetChannelParentId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetChannelParentId", params, "drd");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetChannelParentId", channel))
		return 0;
	return WriteStringDest(amx, params, (*channel)->GetParentSnowflake());
}

// native DCC_GetStageInstanceTopic(DCC_Channel:channel, dest[],
//     max_size = sizeof dest);
// Cached stage topic (empty when no stage instance is live/known).
AMX_DEFINE_NATIVE_IMPL(DCC_GetStageInstanceTopic, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetStageInstanceTopic", params, "drd");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetStageInstanceTopic", channel))
		return 0;
	return WriteStringDest(amx, params, (*channel)->GetStageTopic());
}

// native DCC_GetStageInstancePrivacyLevel(DCC_Channel:channel,
//     &privacy_level);
// -1 when no stage instance is live/known.
AMX_DEFINE_NATIVE_IMPL(DCC_GetStageInstancePrivacyLevel, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetStageInstancePrivacyLevel", params,
		"dr");
	Channel_t const *channel = nullptr;
	if (!ResolveForGetter(params, "DCC_GetStageInstancePrivacyLevel", channel))
		return 0;
	return WriteIntRef(amx, params, "DCC_GetStageInstancePrivacyLevel",
		(*channel)->GetStagePrivacyLevel());
}

// ---------------------------------------------------------------------------
// Wave C2: full create guild channel, full PATCH channel (incl.
// rtc_region / video_quality_mode / permission_overwrites array)
// and computed channel permissions. Closes the PARSIAL/BELUM rows
// for POST /guilds/{id}/channels, PATCH /channels/{id} and GET
// /channels/{id}/permissions/{member,role}/{id}.
// ---------------------------------------------------------------------------

namespace
{
	constexpr std::size_t kMaxChannelOptionsJson = 256 * 1024;

	bool FailChannelEx(const char *native_name,
		std::string const &message)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR, "{}: {}",
			native_name, message);
		return false;
	}

	bool ParseChannelOptions(const char *native_name,
		std::string const &text, json &out)
	{
		out = json::object();
		if (text.empty() || text.size() > kMaxChannelOptionsJson)
			return FailChannelEx(native_name,
				"options_json must be a non-empty JSON object");
		json parsed = utils::ParseJsonSafe(text);
		if (parsed.is_discarded() || !parsed.is_object()
			|| parsed.empty())
			return FailChannelEx(native_name,
				"options_json must be a non-empty JSON object");
		out = std::move(parsed);
		return true;
	}

	bool CheckChannelOptionKeys(json const &options,
		const char *native_name,
		std::vector<const char *> const &allowed)
	{
		for (auto it = options.begin(); it != options.end(); ++it)
		{
			bool known = false;
			for (const char *key : allowed)
				known = known || it.key() == key;
			if (!known)
				return FailChannelEx(native_name,
					"unknown options_json field '" + it.key() + "'");
		}
		return true;
	}

	bool ChannelJsonInt(json const &value, long long min_value,
		long long max_value)
	{
		if (value.is_number_unsigned())
			return value.get<std::uint64_t>()
				<= static_cast<std::uint64_t>(max_value);
		return value.is_number_integer()
			&& value.get<long long>() >= min_value
			&& value.get<long long>() <= max_value;
	}

	// Validate one options field when present. Kinds: "string"
	// (1..max_len), "nullable_string" (null or 0..max_len),
	// "snowflake", "nullable_snowflake", "bool", "int" (range).
	bool CheckChannelField(json const &options, const char *key,
		const char *kind, long long min_value, long long max_value,
		const char *native_name)
	{
		if (!(options.count(key) > 0))
			return true;
		json const &value = options.at(key);
		std::string const kind_str = kind;
		bool ok = false;
		if (kind_str == "string")
			ok = value.is_string()
				&& value.get<std::string>().size()
					>= static_cast<std::size_t>(min_value)
				&& value.get<std::string>().size()
					<= static_cast<std::size_t>(max_value)
				&& !HasControlChars(value.get<std::string>());
		else if (kind_str == "nullable_string")
			ok = value.is_null()
				|| (value.is_string()
					&& value.get<std::string>().size()
						<= static_cast<std::size_t>(max_value));
		else if (kind_str == "snowflake")
			ok = value.is_string()
				&& utils::IsValidSnowflake(value.get<std::string>());
		else if (kind_str == "nullable_snowflake")
			ok = value.is_null()
				|| (value.is_string()
					&& utils::IsValidSnowflake(
						value.get<std::string>()));
		else if (kind_str == "bool")
			ok = value.is_boolean();
		else if (kind_str == "int")
			ok = ChannelJsonInt(value, min_value, max_value);
		else if (kind_str == "nullable_int")
			ok = value.is_null()
				|| ChannelJsonInt(value, min_value, max_value);
		if (!ok)
			return FailChannelEx(native_name,
				std::string("options_json field '") + key
					+ "' has an invalid value");
		return true;
	}

	bool CheckIntOneOf(json const &options, const char *key,
		std::vector<long long> const &allowed, bool nullable,
		const char *native_name)
	{
		if (!(options.count(key) > 0))
			return true;
		json const &value = options.at(key);
		if (nullable && value.is_null())
			return true;
		if (value.is_number_integer()
			|| value.is_number_unsigned())
		{
			long long const v = value.is_number_unsigned()
				? static_cast<long long>(value.get<std::uint64_t>())
				: value.get<long long>();
			for (long long const candidate : allowed)
			{
				if (v == candidate)
					return true;
			}
		}
		return FailChannelEx(native_name,
			std::string("options_json field '") + key
				+ "' has an unsupported value");
	}

	// permission_overwrites: [{id, type 0|1, allow, deny}] with
	// allow/deny as decimal bitfield strings. Null clears (PATCH).
	bool CheckPermissionOverwrites(json const &options,
		const char *native_name)
	{
		if (!(options.count("permission_overwrites") > 0))
			return true;
		json const &overwrites = options.at("permission_overwrites");
		if (overwrites.is_null())
			return true;
		if (!overwrites.is_array() || overwrites.size() > 500)
			return FailChannelEx(native_name,
				"permission_overwrites must be an array of at most "
				"500 overwrite objects (or null)");
		for (auto const &entry : overwrites)
		{
			if (!entry.is_object()
				|| !CheckChannelOptionKeys(entry, native_name,
					{"id", "type", "allow", "deny"})
				|| !(entry.count("id") > 0) || !(entry.count("type") > 0))
				return FailChannelEx(native_name,
					"permission_overwrites entries need id and type");
			if (!CheckChannelField(entry, "id", "snowflake", 0, 0,
					native_name)
				|| !CheckIntOneOf(entry, "type", {0, 1}, false,
					native_name))
				return false;
			for (const char *key : {"allow", "deny"})
			{
				if (!(entry.count(key) > 0))
					continue;
				std::string value = entry.at(key).is_string()
					? entry.at(key).get<std::string>()
					: std::string("?");
				if (!ValidPermissionString(value, native_name, key))
					return false;
			}
		}
		return true;
	}

	// available_tags: [{name, moderated?, emoji_id?, emoji_name?}]
	bool CheckAvailableTags(json const &options,
		const char *native_name)
	{
		if (!(options.count("available_tags") > 0))
			return true;
		json const &tags = options.at("available_tags");
		if (!tags.is_array() || tags.size() > 20)
			return FailChannelEx(native_name,
				"available_tags must be an array of at most 20 tag "
				"objects");
		for (auto const &entry : tags)
		{
			if (!entry.is_object()
				|| !CheckChannelOptionKeys(entry, native_name,
					{"name", "moderated", "emoji_id", "emoji_name"})
				|| !(entry.count("name") > 0))
				return FailChannelEx(native_name,
					"available_tags entries need a name");
			if (!CheckChannelField(entry, "name", "string", 1, 20,
					native_name)
				|| !CheckChannelField(entry, "moderated", "bool", 0,
					0, native_name)
				|| !CheckChannelField(entry, "emoji_id",
					"nullable_snowflake", 0, 0, native_name)
				|| !CheckChannelField(entry, "emoji_name",
					"nullable_string", 0, 32, native_name))
				return false;
			bool const has_id = (entry.count("emoji_id") > 0)
				&& !entry.at("emoji_id").is_null();
			bool const has_name = (entry.count("emoji_name") > 0)
				&& !entry.at("emoji_name").is_null();
			if (has_id && has_name)
				return FailChannelEx(native_name,
					"available_tags emoji_id and emoji_name are "
					"mutually exclusive");
		}
		return true;
	}

	// default_reaction_emoji: null, or {emoji_id, emoji_name} with
	// exactly one of the two set.
	bool CheckDefaultReactionEmoji(json const &options,
		const char *native_name)
	{
		if (!(options.count("default_reaction_emoji") > 0))
			return true;
		json const &emoji = options.at("default_reaction_emoji");
		if (emoji.is_null())
			return true;
		if (!emoji.is_object()
			|| !CheckChannelOptionKeys(emoji, native_name,
				{"emoji_id", "emoji_name"})
			|| !CheckChannelField(emoji, "emoji_id",
				"nullable_snowflake", 0, 0, native_name)
			|| !CheckChannelField(emoji, "emoji_name",
				"nullable_string", 0, 32, native_name))
			return FailChannelEx(native_name,
				"default_reaction_emoji must be null or "
				"{emoji_id, emoji_name}");
		bool const has_id = (emoji.count("emoji_id") > 0)
			&& !emoji.at("emoji_id").is_null();
		bool const has_name = (emoji.count("emoji_name") > 0)
			&& !emoji.at("emoji_name").is_null();
		if (has_id == has_name)
			return FailChannelEx(native_name,
				"default_reaction_emoji needs exactly one of "
				"emoji_id / emoji_name");
		return true;
	}

	// Fields shared by create and PATCH; `create` requires name and
	// restricts type to creatable guild channel types, PATCH allows
	// the thread fields and type conversion (0 <-> 5).
	bool ValidateChannelOptions(json const &options, bool create,
		const char *native_name)
	{
		std::vector<const char *> allowed = {
			"name", "type", "topic", "bitrate", "user_limit",
			"rate_limit_per_user", "position", "permission_overwrites",
			"parent_id", "nsfw", "rtc_region", "video_quality_mode",
			"default_auto_archive_duration", "default_reaction_emoji",
			"available_tags", "default_sort_order",
			"default_forum_layout", "default_thread_rate_limit_per_user",
			"default_tag_setting", "flags"};
		if (!create)
		{
			allowed.insert(allowed.end(),
				{"archived", "locked", "invitable",
					"auto_archive_duration", "applied_tags"});
		}
		if (!CheckChannelOptionKeys(options, native_name, allowed))
			return false;
		if (create && !(options.count("name") > 0))
			return FailChannelEx(native_name,
				"options_json needs a name");
		if (!CheckChannelField(options, "name", "string", 1, 100,
				native_name)
			|| !CheckChannelField(options, "topic",
				"nullable_string", 0, 4096, native_name)
			|| !CheckChannelField(options, "bitrate", "nullable_int",
				8000, 384000, native_name)
			|| !CheckChannelField(options, "user_limit",
				"nullable_int", 0, 10000, native_name)
			|| !CheckChannelField(options, "rate_limit_per_user",
				"int", 0, 21600, native_name)
			|| !CheckChannelField(options, "position", "int", 0,
				10000, native_name)
			|| !CheckChannelField(options, "parent_id",
				"nullable_snowflake", 0, 0, native_name)
			|| !CheckChannelField(options, "nsfw", "bool", 0, 0,
				native_name)
			|| !CheckChannelField(options, "flags", "int", 0,
				(1 << 30), native_name)
			|| !CheckChannelField(options,
				"default_thread_rate_limit_per_user", "int", 0, 21600,
				native_name)
			|| !CheckChannelField(options, "rtc_region",
				"nullable_string", 0, 64, native_name))
			return false;
		if ((options.count("rtc_region") > 0)
			&& options.at("rtc_region").is_string())
		{
			std::string const region =
				options.at("rtc_region").get<std::string>();
			bool ok = !region.empty();
			for (char const c : region)
			{
				ok = ok && ((c >= 'a' && c <= 'z')
					|| (c >= '0' && c <= '9') || c == '-');
			}
			if (!ok)
				return FailChannelEx(native_name,
					"rtc_region must be a voice region id like "
					"\"us-east\" or null for automatic");
		}
		if (create)
		{
			if (!CheckIntOneOf(options, "type",
					{0, 2, 4, 5, 13, 14, 15, 16}, false, native_name))
				return false;
		}
		else if (!CheckIntOneOf(options, "type", {0, 5}, false,
				native_name))
		{
			return false;
		}
		if (!CheckIntOneOf(options, "video_quality_mode", {1, 2},
				true, native_name)
			|| !CheckIntOneOf(options,
				"default_auto_archive_duration",
				{60, 1440, 4320, 10080}, true, native_name)
			|| !CheckIntOneOf(options, "default_sort_order", {0, 1},
				true, native_name)
			|| !CheckIntOneOf(options, "default_forum_layout",
				{0, 1, 2}, false, native_name)
			|| !CheckIntOneOf(options, "default_tag_setting", {0, 1},
				false, native_name)
			|| !CheckPermissionOverwrites(options, native_name)
			|| !CheckAvailableTags(options, native_name)
			|| !CheckDefaultReactionEmoji(options, native_name))
			return false;
		if (!create)
		{
			if (!CheckChannelField(options, "archived", "bool", 0, 0,
					native_name)
				|| !CheckChannelField(options, "locked", "bool", 0,
					0, native_name)
				|| !CheckChannelField(options, "invitable", "bool",
					0, 0, native_name)
				|| !CheckIntOneOf(options, "auto_archive_duration",
					{60, 1440, 4320, 10080}, false, native_name))
				return false;
			if ((options.count("applied_tags") > 0))
			{
				json const &tags = options.at("applied_tags");
				if (!tags.is_array() || tags.size() > 5)
					return FailChannelEx(native_name,
						"applied_tags must be an array of at most "
						"5 tag snowflakes");
				for (auto const &tag : tags)
				{
					if (!tag.is_string()
						|| !utils::IsValidSnowflake(
							tag.get<std::string>()))
						return FailChannelEx(native_name,
							"applied_tags entries must be "
							"snowflake strings");
				}
			}
		}
		return true;
	}
} // namespace

// native bool:DCC_CreateGuildChannelEx(const guild_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /guilds/{guild.id}/channels with every create field (name
// required; type/topic/bitrate/user_limit/rate_limit_per_user/
// position/permission_overwrites/parent_id/nsfw/rtc_region/
// video_quality_mode/default_auto_archive_duration/
// default_reaction_emoji/available_tags/default_sort_order/
// default_forum_layout/default_thread_rate_limit_per_user/
// default_tag_setting/flags). The created channel is cached
// before the callback (DCC_GetCreatedChannel() inside it). The
// legacy DCC_CreateGuildChannel (name+type) is unchanged.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateGuildChannelEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateGuildChannelEx", params,
		"sssss");
	std::string const guild_id = StrParam(amx, params, 1);
	json options;
	if (!ValidSnowflake(guild_id, "DCC_CreateGuildChannelEx",
			"guild_id")
		|| !ParseChannelOptions("DCC_CreateGuildChannelEx",
			StrParam(amx, params, 2), options)
		|| !ValidateChannelOptions(options, true,
			"DCC_CreateGuildChannelEx"))
		return 0;
	RequestSpec spec;
	spec.method = "POST";
	spec.path = fmt::format("/guilds/{:s}/channels", guild_id);
	spec.body = DumpBody(options, "DCC_CreateGuildChannelEx");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 3);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 4, "DCC_CreateGuildChannelEx",
		std::move(spec));
}

// native bool:DCC_ModifyChannelEx(const channel_id[],
//     const options_json[], const audit_reason[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH /channels/{channel.id} by snowflake with every modify
// field, including rtc_region (null = automatic),
// video_quality_mode (1 AUTO / 2 FULL) and the
// permission_overwrites array (null clears) in the same PATCH,
// plus the thread fields (archived/locked/invitable/
// auto_archive_duration/applied_tags) and forum defaults. Absent
// fields are unchanged; explicit null clears nullable fields
// (topic/parent_id/rtc_region/...). The updated channel is cached
// before the callback. DCC_ModifyChannel/-Thread/-ForumChannel
// keep their signatures.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyChannelEx, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_ModifyChannelEx", params,
		"sssss");
	std::string const channel_id = StrParam(amx, params, 1);
	json options;
	if (!ValidSnowflake(channel_id, "DCC_ModifyChannelEx",
			"channel_id")
		|| !ParseChannelOptions("DCC_ModifyChannelEx",
			StrParam(amx, params, 2), options)
		|| !ValidateChannelOptions(options, false,
			"DCC_ModifyChannelEx"))
		return 0;
	RequestSpec spec;
	spec.method = "PATCH";
	spec.path = fmt::format("/channels/{:s}", channel_id);
	spec.body = DumpBody(options, "DCC_ModifyChannelEx");
	if (spec.body.empty())
		return 0;
	spec.audit_reason = StrParam(amx, params, 3);
	spec.mode = CacheMode::ChannelObject;
	return SendChannelRest(amx, params, 4, "DCC_ModifyChannelEx",
		std::move(spec));
}

// native bool:DCC_FetchChannelMemberPermissions(
//     const channel_id[], const user_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/permissions/member/{user.id} --
// computed permissions of a member in this channel (overwrites
// applied). Body is Discord's JSON (permissions bitfield string).
AMX_DEFINE_NATIVE_IMPL(DCC_FetchChannelMemberPermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchChannelMemberPermissions",
		params, "ssss");
	std::string const channel_id = StrParam(amx, params, 1);
	std::string const user_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(channel_id,
			"DCC_FetchChannelMemberPermissions", "channel_id")
		|| !ValidSnowflake(user_id,
			"DCC_FetchChannelMemberPermissions", "user_id"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}/permissions/member/{:s}",
		channel_id, user_id);
	return SendChannelRest(amx, params, 3,
		"DCC_FetchChannelMemberPermissions", std::move(spec));
}

// native bool:DCC_FetchChannelRolePermissions(
//     const channel_id[], const role_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /channels/{channel.id}/permissions/role/{role.id} --
// computed permissions of a role in this channel.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchChannelRolePermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchChannelRolePermissions",
		params, "ssss");
	std::string const channel_id = StrParam(amx, params, 1);
	std::string const role_id = StrParam(amx, params, 2);
	if (!ValidSnowflake(channel_id, "DCC_FetchChannelRolePermissions",
			"channel_id")
		|| !ValidSnowflake(role_id, "DCC_FetchChannelRolePermissions",
			"role_id"))
		return 0;
	RequestSpec spec;
	spec.method = "GET";
	spec.path = fmt::format("/channels/{:s}/permissions/role/{:s}",
		channel_id, role_id);
	return SendChannelRest(amx, params, 3,
		"DCC_FetchChannelRolePermissions", std::move(spec));
}

// Null-terminated for amx_Register(amx, channel_native_list, -1);
// the integrator registers this next to native_list in main.cpp.
const AMX_NATIVE_INFO channel_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchChannel)
	AMX_DEFINE_NATIVE(DCC_ModifyChannel)
	AMX_DEFINE_NATIVE(DCC_ModifyThread)
	AMX_DEFINE_NATIVE(DCC_ModifyForumChannel)
	AMX_DEFINE_NATIVE(DCC_DeleteChannelEx)
	AMX_DEFINE_NATIVE(DCC_PutChannelPermissionOverwrite)
	AMX_DEFINE_NATIVE(DCC_DeleteChannelPermissionOverwrite)
	AMX_DEFINE_NATIVE(DCC_GetChannelInvites)
	AMX_DEFINE_NATIVE(DCC_CreateChannelInvite)
	AMX_DEFINE_NATIVE(DCC_FollowAnnouncementChannel)
	AMX_DEFINE_NATIVE(DCC_TriggerChannelTyping)
	AMX_DEFINE_NATIVE(DCC_AddGroupDmRecipient)
	AMX_DEFINE_NATIVE(DCC_RemoveGroupDmRecipient)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildChannelPositions)
	AMX_DEFINE_NATIVE(DCC_SetVoiceChannelStatus)
	AMX_DEFINE_NATIVE(DCC_CreateThreadFromMessage)
	AMX_DEFINE_NATIVE(DCC_CreateThread)
	AMX_DEFINE_NATIVE(DCC_CreateForumThread)
	AMX_DEFINE_NATIVE(DCC_JoinThread)
	AMX_DEFINE_NATIVE(DCC_LeaveThread)
	AMX_DEFINE_NATIVE(DCC_AddThreadMember)
	AMX_DEFINE_NATIVE(DCC_RemoveThreadMember)
	AMX_DEFINE_NATIVE(DCC_GetThreadMember)
	AMX_DEFINE_NATIVE(DCC_ListThreadMembers)
	AMX_DEFINE_NATIVE(DCC_ListPublicArchivedThreads)
	AMX_DEFINE_NATIVE(DCC_ListPrivateArchivedThreads)
	AMX_DEFINE_NATIVE(DCC_ListJoinedPrivateArchivedThreads)
	AMX_DEFINE_NATIVE(DCC_ListActiveGuildThreads)
	AMX_DEFINE_NATIVE(DCC_CreateStageInstance)
	AMX_DEFINE_NATIVE(DCC_GetStageInstance)
	AMX_DEFINE_NATIVE(DCC_ModifyStageInstance)
	AMX_DEFINE_NATIVE(DCC_DeleteStageInstance)
	AMX_DEFINE_NATIVE(DCC_GetCreatedChannel)
	AMX_DEFINE_NATIVE(DCC_GetChannelBitrate)
	AMX_DEFINE_NATIVE(DCC_GetChannelUserLimit)
	AMX_DEFINE_NATIVE(DCC_GetChannelRateLimitPerUser)
	AMX_DEFINE_NATIVE(DCC_GetChannelFlags)
	AMX_DEFINE_NATIVE(DCC_IsChannelArchived)
	AMX_DEFINE_NATIVE(DCC_IsChannelLocked)
	AMX_DEFINE_NATIVE(DCC_GetChannelOwnerId)
	AMX_DEFINE_NATIVE(DCC_GetChannelParentId)
	AMX_DEFINE_NATIVE(DCC_GetStageInstanceTopic)
	AMX_DEFINE_NATIVE(DCC_GetStageInstancePrivacyLevel)
	AMX_DEFINE_NATIVE(DCC_CreateGuildChannelEx)
	AMX_DEFINE_NATIVE(DCC_ModifyChannelEx)
	AMX_DEFINE_NATIVE(DCC_FetchChannelMemberPermissions)
	AMX_DEFINE_NATIVE(DCC_FetchChannelRolePermissions)
	{ NULL, NULL }
};
