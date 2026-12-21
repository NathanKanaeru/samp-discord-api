// Phase-2 interaction/command-domain natives: typed REST for
// application commands + permissions, interaction callback /
// original response / followup, autocomplete, and Components V2
// JSON builders. See natives_interaction.hpp for the callback /
// return conventions and src/inc/interaction.inc.txt for the Pawn
// declarations.
//
// The (status, body[], args...) callback machinery mirrors
// DCC_SendRestRequest / natives_message.cpp. It is duplicated here
// in miniature because that implementation lives in an anonymous
// namespace in natives.cpp; when the coordinator next touches all
// domain files, hoisting one shared RestCallback helper into a
// header is the clean follow-up. Behaviour (validation, 64 KiB
// body cap, 'r' rejection, main-thread delivery, exactly-once) is
// kept identical on purpose.
//
// Token hygiene: interaction request paths contain the interaction
// token. Nothing in this file logs a request path; the response
// callback receives a redacted route label (e.g.
// "/interactions/{id}/{token}/callback") for its log lines, and
// Http::MakeRouteInfo templates the token segment away as well.

#include "natives_interaction.hpp"
#include "Network.hpp"
#include "Bot.hpp"
#include "CommandInteraction.hpp"
#include "Component.hpp"
#include "Logger.hpp"
#include "Callback.hpp"
#include "PawnDispatcher.hpp"
#include "utils.hpp"

#include <atomic>
#include <cstdint>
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
	constexpr std::size_t kMaxJsonPayload = 64 * 1024;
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

	// ------------------------------------------------------------------
	// (status, body[], args...) callback, DCC_SendRestRequest pattern.
	// ------------------------------------------------------------------
	struct IntUserArg
	{
		enum class Kind { Cell, String, Array };
		Kind kind = Kind::Cell;
		cell cell_value = 0;
		std::string string_value;
		std::vector<cell> array_value;
	};

	// Optional main-thread hook run with the full (untruncated)
	// response before the Pawn callback. No native below needs one
	// yet; kept so the machinery stays identical to the message
	// domain's.
	using ResponseHook_t =
		std::function<void(unsigned int, std::string const &)>;

	struct IntRestCallback
	{
		AMX *amx = nullptr;
		std::string name; // empty = fire-and-forget
		std::string format;
		std::vector<IntUserArg> args;
		ResponseHook_t hook;
	};
	using IntRestCallback_t = std::shared_ptr<IntRestCallback>;

	// Validate + snapshot the user callback. Always produces an
	// object (even fire-and-forget) so the response hook has a
	// carrier; returns false only when a named callback is invalid.
	bool PrepareIntCallback(AMX *amx, std::string const &cb_name,
		std::string const &cb_format, cell *params, cell param_offset,
		const char *native_name, ResponseHook_t hook,
		IntRestCallback_t &out)
	{
		out = std::make_shared<IntRestCallback>();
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
			IntUserArg arg;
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
				arg.kind = IntUserArg::Kind::Cell;
				arg.cell_value = *address;
				break;
			}
			case 's':
				arg.kind = IntUserArg::Kind::String;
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
				arg.kind = IntUserArg::Kind::Array;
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
	void DeliverIntCallback(IntRestCallback_t const &cb,
		unsigned int status, std::string body)
	{
		if (!cb || cb->name.empty())
			return;
		if (!pawn_cb::IsValidAmx(cb->amx))
		{
			static std::atomic<unsigned long long> s_Dropped{0};
			if (ShouldLogSampled(s_Dropped))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"dropping interaction REST callback '{}' for unloaded "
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
				case IntUserArg::Kind::Cell:
					cells += 1;
					break;
				case IntUserArg::Kind::String:
					cells += arg.string_value.size() + 1;
					break;
				case IntUserArg::Kind::Array:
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
						"interaction REST callback '{}': AMX heap too small "
						"for the callback arguments (consider "
						"#pragma dynamic)", cb->name);
				return;
			}
			body.resize(body.size() / 2);
			static std::atomic<unsigned long long> s_Truncated{0};
			if (ShouldLogSampled(s_Truncated))
				Logger::Get()->Log(samplog_LogLevel::ERROR,
					"interaction REST callback '{}': response body truncated "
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
			case IntUserArg::Kind::Cell:
				fake_params[3 + i] = put_cell(arg.cell_value);
				break;
			case IntUserArg::Kind::String:
				fake_params[3 + i] = put_string(arg.string_value);
				break;
			case IntUserArg::Kind::Array:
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
					"interaction REST callback '{}': could not prepare "
					"delivery", cb->name);
			return;
		}
		prepared->Execute();
	}

	// Queue hook + callback delivery on the main thread. The hook
	// sees the full body; delivery truncates its own copy. A
	// throwing hook must not lose the callback.
	bool DispatchIntResult(IntRestCallback_t const &cb,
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
							"interaction REST response hook threw; "
							"callback delivery continues");
					}
				}
				DeliverIntCallback(cb, status, std::move(body));
			});
		if (!queued)
			Logger::Get()->Log(samplog_LogLevel::ERROR,
				"interaction REST callback '{}': dispatcher queue "
				"full/stopped, result dropped",
				cb ? cb->name : std::string());
		return queued;
	}

	Http::ResponseCb_t MakeIntResponseCallback(IntRestCallback_t cb,
		std::string method, std::string log_label)
	{
		return [cb, method, log_label](Http::Response response) {
			if ((!cb || cb->name.empty()) && !(cb && cb->hook))
			{
				if (response.status / 100 != 2)
				{
					static std::atomic<unsigned long long> s_Failed{0};
					if (ShouldLogSampled(s_Failed))
						Logger::Get()->Log(samplog_LogLevel::ERROR,
							"interaction REST {} {} failed: status {}",
							method, log_label, response.status);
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
					"interaction REST {} {}: response body truncated from "
					"{} to {} bytes for callback '{}'",
					method, log_label, body.size(), kMaxResponseBody, cb->name);
			}
			DispatchIntResult(cb, response.status, std::move(body));
		};
	}

	// Prepare the callback and queue a JSON request. `path` is the
	// real request target (may contain an interaction token);
	// `log_label` is the redacted route used in every log line.
	// Arguments must already be validated by the caller. The
	// optional `on_queued` runs after the callback was prepared
	// successfully and just before the request is queued (used to
	// mark an interaction responded exactly when its initial
	// response goes out, never on a validation failure).
	cell QueueIntRequest(AMX *amx, cell *params, const char *native_name,
		std::string method, std::string path, std::string log_label,
		std::string body, std::string const &cb_name,
		std::string const &cb_format, cell param_offset,
		std::string bearer_token = "",
		std::function<void()> on_queued = nullptr)
	{
		IntRestCallback_t cb;
		if (!PrepareIntCallback(amx, cb_name, cb_format, params,
				param_offset, native_name, nullptr, cb))
			return 0;
		if (on_queued)
			on_queued();
		Http::RequestOptions options;
		// Wave D1: empty = bot token (every pre-D1 native).
		// Non-empty = OAuth2 bearer token instead of bot auth
		// (command-permission PUT *Ex natives); Http validates
		// the charset and never logs the token, and neither
		// does this file (log_label is the route template).
		options.bearer_token = std::move(bearer_token);
		Network::Get()->Http().Request(method, path, body,
			MakeIntResponseCallback(cb, method, log_label),
			std::move(options));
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

	// Bearer token argument of the wave-D1 *Ex permission
	// natives: required, opaque OAuth2 credential (scope
	// applications.commands.permissions.update). Same
	// charset/length rule Http enforces and natives_automod.cpp
	// checks for its *Ex lobby natives, verified here so the
	// native returns false (no callback) instead of queueing a
	// doomed request. The token is never logged (the
	// ScopedDebugInfo format censors it with '*' too).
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
				"OAuth2 access token, 1-512 characters)",
				native_name);
		}
		return ok;
	}


	// Parse a JSON payload argument. `shape` is "object" or "array";
	// empty text is only accepted when allow_empty (out = null).
	bool ParseJsonPayload(std::string const &text, const char *shape,
		bool allow_empty, const char *native_name, const char *what,
		json &out)
	{
		out = nullptr;
		if (text.empty())
		{
			if (allow_empty)
				return true;
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must not be empty", native_name, what);
			return false;
		}
		if (text.size() > kMaxJsonPayload)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} is too long (maximum {} bytes)",
				native_name, what, kMaxJsonPayload);
			return false;
		}
		out = utils::ParseJsonSafe(text);
		bool const shape_ok = std::string(shape) == "array"
			? out.is_array() : out.is_object();
		if (out.is_discarded() || !shape_ok)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be a JSON {}", native_name, what, shape);
			return false;
		}
		return true;
	}

	std::string DumpJson(json const &payload)
	{
		std::string dumped;
		// Payloads reaching here were parsed from Pawn text or built
		// from validated strings, so dumping cannot fail in
		// practice; "{}" keeps the request well-formed regardless.
		if (!utils::TryDumpJson(payload, dumped))
			return "{}";
		return dumped;
	}

	// Application id for command/webhook routes, from the READY
	// fetch chain (Command.cpp). Empty until the bot is ready.
	bool RequireApplicationId(const char *native_name, std::string &app_id)
	{
		app_id = ThisBot::Get()->GetApplicationID();
		if (utils::IsValidSnowflake(app_id))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: application id not known yet (bot not ready)",
			native_name);
		return false;
	}

	// /applications/{app}/commands[/{command}] or the guild variant
	// /applications/{app}/guilds/{guild}/commands[/{command}].
	std::string CommandsPath(std::string const &app_id,
		std::string const &guild_id, std::string const &command_id)
	{
		std::string path = "/applications/" + app_id;
		if (!guild_id.empty())
			path += "/guilds/" + guild_id;
		path += "/commands";
		if (!command_id.empty())
			path += "/" + command_id;
		return path;
	}

	// Light structural validation of an application-command object.
	// Discord remains the authority (name pattern per type, option
	// rules, localizations, ...); this only rejects payloads that
	// can never succeed, so the callback carries real API errors.
	bool ValidateCommandObject(json const &command,
		const char *native_name, const char *what)
	{
		if (!command.is_object())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} must be a JSON object", native_name, what);
			return false;
		}
		json const *type = utils::FindJsonValue(command, "type");
		if (type != nullptr
			&& (!type->is_number_integer()
				|| type->get<int>() < 1 || type->get<int>() > 3))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} type must be 1 (chat input), 2 (user) or "
				"3 (message)", native_name, what);
			return false;
		}
		json const *name = utils::FindJsonValue(command, "name");
		if (name != nullptr
			&& (!name->is_string() || name->get<std::string>().empty()
				|| name->get<std::string>().size() > 32
				|| HasControlChars(name->get<std::string>())))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} name must be a string of 1..32 characters",
				native_name, what);
			return false;
		}
		json const *description =
			utils::FindJsonValue(command, "description");
		if (description != nullptr
			&& (!description->is_string()
				|| description->get<std::string>().size() > 100))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} description must be a string of at most "
				"100 characters", native_name, what);
			return false;
		}
		json const *options = utils::FindJsonValue(command, "options");
		if (options != nullptr
			&& (!options->is_array() || options->size() > 25))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: {} options must be an array of at most 25 "
				"option objects", native_name, what);
			return false;
		}
		return true;
	}

	// One guild application-command permission entry:
	// {"id": snowflake, "type": 1|2|3, "permission": bool}
	// (1 role, 2 user, 3 channel).
	bool ValidatePermissionEntry(json const &entry,
		const char *native_name)
	{
		if (!entry.is_object())
			return false;
		std::string id;
		std::int64_t type = 0;
		bool permission = false;
		if (!utils::TryGetJsonString(entry, "id", id)
			|| !utils::IsValidSnowflake(id)
			|| !utils::TryGetJsonInt(entry, "type", type)
			|| type < 1 || type > 3
			|| !utils::TryGetJsonBool(entry, "permission", permission))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: permission entries must be "
				"{{\"id\":\"<snowflake>\",\"type\":1|2|3,"
				"\"permission\":true|false}}", native_name);
			return false;
		}
		return true;
	}

	bool ValidatePermissionsArray(json const &permissions,
		const char *native_name)
	{
		// Discord caps one command at 100 permission overwrites.
		if (!permissions.is_array() || permissions.size() > 100)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: permissions must be an array of at most 100 "
				"entries", native_name);
			return false;
		}
		for (auto const &entry : permissions)
		{
			if (!ValidatePermissionEntry(entry, native_name))
				return false;
		}
		return true;
	}

	// Resolve a pawn interaction id. The returned pointer is only
	// used synchronously inside the native (main thread); request
	// paths copy id/token out of it before queueing.
	CommandInteraction_t const &FindInteractionOrLog(
		CommandInteractionId_t interaction_id, const char *native_name)
	{
		CommandInteraction_t const &interaction =
			CommandInteractionManager::Get()
				->FindCommandInteraction(interaction_id);
		if (!interaction || !interaction->IsValid())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: invalid interaction id '{}' (unknown, evicted, "
				"or older than the 15-minute token lifetime)",
				native_name, interaction_id);
		}
		return interaction;
	}

	// Webhook-style interaction routes need the application id:
	// prefer the payload's application_id, fall back to ThisBot.
	bool InteractionApplicationId(CommandInteraction_t const &interaction,
		const char *native_name, std::string &app_id)
	{
		app_id = interaction->GetApplicationId();
		if (utils::IsValidSnowflake(app_id))
			return true;
		return RequireApplicationId(native_name, app_id);
	}

	// Queue an initial interaction response (callback type + data).
	// Refuses when an initial response was already queued (incl.
	// the automatic type-5 defer for application commands), which
	// Discord would reject with "already acknowledged".
	cell QueueInitialResponse(AMX *amx, cell *params,
		const char *native_name, CommandInteractionId_t interaction_id,
		int response_type, json const &data, bool with_response,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		CommandInteraction_t const &interaction =
			FindInteractionOrLog(interaction_id, native_name);
		if (!interaction || !interaction->IsValid())
			return 0;
		if (interaction->IsResponded())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: interaction already has an initial response "
				"(application commands are auto-deferred unless "
				"discord_auto_defer_commands/DCC_SetAutoDeferCommands "
				"disables it; use DCC_EditOriginalInteractionResponse "
				"or a followup)",
				native_name);
			return 0;
		}
		json payload = {{"type", response_type}};
		if (!data.is_null())
			payload["data"] = data;
		std::string path = "/interactions/"
			+ interaction->GetSnowflakeId() + "/"
			+ interaction->GetToken() + "/callback";
		if (with_response)
			path += "?with_response=true";
		return QueueIntRequest(amx, params, native_name, "POST", path,
			"/interactions/{id}/{token}/callback", DumpJson(payload),
			cb_name, cb_format, param_offset, "",
			[interaction_id]() {
				CommandInteraction_t const &queued =
					CommandInteractionManager::Get()
						->FindCommandInteraction(interaction_id);
				if (queued)
					queued->MarkResponded();
			});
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

	// Serialise a built component into a Pawn dest buffer.
	cell WriteComponentJson(AMX *amx, cell dest_param, cell size_param,
		json const &component, const char *native_name)
	{
		std::string const dumped = DumpJson(component);
		cell const size = ClampDestSize(size_param);
		if (size <= 0
			|| dumped.size() + 1 > static_cast<std::size_t>(size))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: dest buffer too small (need {} cells, got {})",
				native_name, dumped.size() + 1, size);
			return 0;
		}
		return amx_SetCppString(amx, dest_param, dumped, size)
			== AMX_ERR_NONE ? 1 : 0;
	}
} // namespace

// ---------------------------------------------------------------------------
// Application commands. guild_id "" = global scope, otherwise the
// guild scope; both scopes share each native (the endpoint differs
// only by the /guilds/{guild_id} segment). command_json is a full
// Discord application-command object, so chat-input (type 1), user
// (2) and message (3) context commands, options with choices /
// autocomplete / channel_types / min-max, localizations, contexts,
// integration_types, default_member_permissions and nsfw are all
// expressible -- unlike DCC_CreateCommand, which stays as the
// pawn-object builder. Note these natives do not touch the cached
// DCC_Command objects or their callbacks: a command created here
// has no Pawn callback bound until the plugin restarts and
// DCC_CreateCommand re-registers it (or the script handles the
// name itself); bulk overwrite replaces the whole scope on
// Discord, including commands the plugin cache still lists.
// ---------------------------------------------------------------------------

// native bool:DCC_FetchApplicationCommands(const guild_id[] = "",
//     bool:with_localizations = false, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /applications/{app}/commands or
// GET /applications/{app}/guilds/{guild}/commands; body is a JSON
// array of application command objects.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationCommands, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationCommands",
		params, "sbss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	bool const with_localizations = params[2] != 0;
	std::string app_id;
	if (!ValidateOptionalSnowflake(guild_id,
			"DCC_FetchApplicationCommands", "guild_id")
		|| !RequireApplicationId("DCC_FetchApplicationCommands",
			app_id))
		return 0;
	std::string path = CommandsPath(app_id, guild_id, "");
	if (with_localizations)
		path += "?with_localizations=true";
	return QueueIntRequest(amx, params, "DCC_FetchApplicationCommands",
		"GET", path, path, "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_CreateApplicationCommand(const command_json[],
//     const guild_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST .../commands; body is the created command object.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateApplicationCommand, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateApplicationCommand",
		params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[2]);
	json command;
	std::string app_id;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[1]), "object",
			false, "DCC_CreateApplicationCommand", "command_json",
			command)
		|| !ValidateCommandObject(command,
			"DCC_CreateApplicationCommand", "command_json")
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_CreateApplicationCommand", "guild_id")
		|| !RequireApplicationId("DCC_CreateApplicationCommand",
			app_id))
		return 0;
	if (!utils::FindJsonValue(command, "name"))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateApplicationCommand: command_json needs a "
			"\"name\"");
		return 0;
	}
	std::string const path = CommandsPath(app_id, guild_id, "");
	return QueueIntRequest(amx, params, "DCC_CreateApplicationCommand",
		"POST", path, path, DumpJson(command),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_FetchApplicationCommand(const command_id[],
//     const guild_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET .../commands/{command_id}; body is the command object.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationCommand, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchApplicationCommand",
		params, "ssss");
	std::string const command_id = amx_GetCppString(amx, params[1]);
	std::string const guild_id = amx_GetCppString(amx, params[2]);
	std::string app_id;
	if (!ValidateSnowflake(command_id, "DCC_FetchApplicationCommand",
			"command_id")
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_FetchApplicationCommand", "guild_id")
		|| !RequireApplicationId("DCC_FetchApplicationCommand",
			app_id))
		return 0;
	std::string const path = CommandsPath(app_id, guild_id, command_id);
	return QueueIntRequest(amx, params, "DCC_FetchApplicationCommand",
		"GET", path, path, "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_EditApplicationCommand(const command_id[],
//     const command_json[], const guild_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH .../commands/{command_id}; only the fields present in
// command_json change. Body is the updated command object.
AMX_DEFINE_NATIVE_IMPL(DCC_EditApplicationCommand, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditApplicationCommand",
		params, "sssss");
	std::string const command_id = amx_GetCppString(amx, params[1]);
	std::string const guild_id = amx_GetCppString(amx, params[3]);
	json command;
	std::string app_id;
	if (!ValidateSnowflake(command_id, "DCC_EditApplicationCommand",
			"command_id")
		|| !ParseJsonPayload(amx_GetCppString(amx, params[2]),
			"object", false, "DCC_EditApplicationCommand",
			"command_json", command)
		|| !ValidateCommandObject(command,
			"DCC_EditApplicationCommand", "command_json")
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_EditApplicationCommand", "guild_id")
		|| !RequireApplicationId("DCC_EditApplicationCommand",
			app_id))
		return 0;
	if (command.empty())
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_EditApplicationCommand: command_json is empty, "
			"nothing to edit");
		return 0;
	}
	std::string const path = CommandsPath(app_id, guild_id, command_id);
	return QueueIntRequest(amx, params, "DCC_EditApplicationCommand",
		"PATCH", path, path, DumpJson(command),
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_DeleteApplicationCommand(const command_id[],
//     const guild_id[] = "", const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE .../commands/{command_id} by snowflake (works for
// commands the plugin does not cache; DCC_DeleteCommand remains
// the cached-object variant). 204 on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteApplicationCommand, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteApplicationCommand",
		params, "ssss");
	std::string const command_id = amx_GetCppString(amx, params[1]);
	std::string const guild_id = amx_GetCppString(amx, params[2]);
	std::string app_id;
	if (!ValidateSnowflake(command_id, "DCC_DeleteApplicationCommand",
			"command_id")
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_DeleteApplicationCommand", "guild_id")
		|| !RequireApplicationId("DCC_DeleteApplicationCommand",
			app_id))
		return 0;
	std::string const path = CommandsPath(app_id, guild_id, command_id);
	return QueueIntRequest(amx, params, "DCC_DeleteApplicationCommand",
		"DELETE", path, path, "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_BulkOverwriteApplicationCommands(
//     const commands_json[], const guild_id[] = "",
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT .../commands with a JSON array of command objects: replaces
// the ENTIRE scope (commands missing from the array are deleted
// on Discord, "[]" deletes all). Body is the resulting array.
AMX_DEFINE_NATIVE_IMPL(DCC_BulkOverwriteApplicationCommands, 4)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_BulkOverwriteApplicationCommands", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[2]);
	json commands;
	std::string app_id;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[1]), "array",
			false, "DCC_BulkOverwriteApplicationCommands",
			"commands_json", commands)
		|| !ValidateOptionalSnowflake(guild_id,
			"DCC_BulkOverwriteApplicationCommands", "guild_id")
		|| !RequireApplicationId(
			"DCC_BulkOverwriteApplicationCommands", app_id))
		return 0;
	// Discord allows 100 chat-input + 15 user + 15 message
	// commands per scope; reject arrays that can never fit.
	if (commands.size() > 130)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BulkOverwriteApplicationCommands: at most 130 "
			"commands per scope, got {}", commands.size());
		return 0;
	}
	for (auto const &command : commands)
	{
		if (!ValidateCommandObject(command,
				"DCC_BulkOverwriteApplicationCommands",
				"commands_json entry")
			|| !utils::FindJsonValue(command, "name"))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_BulkOverwriteApplicationCommands: every "
				"entry needs a \"name\"");
			return 0;
		}
	}
	std::string const path = CommandsPath(app_id, guild_id, "");
	return QueueIntRequest(amx, params,
		"DCC_BulkOverwriteApplicationCommands", "PUT", path, path,
		DumpJson(commands), amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Application command permissions (guild scope only; Discord has
// no global-scope permission endpoint).
// ---------------------------------------------------------------------------

// native bool:DCC_FetchGuildCommandPermissions(const guild_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /applications/{app}/guilds/{guild}/commands/permissions;
// body is an array of {id, application_id, guild_id, permissions}.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchGuildCommandPermissions, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_FetchGuildCommandPermissions",
		params, "sss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string app_id;
	if (!ValidateSnowflake(guild_id, "DCC_FetchGuildCommandPermissions",
			"guild_id")
		|| !RequireApplicationId("DCC_FetchGuildCommandPermissions",
			app_id))
		return 0;
	std::string const path = CommandsPath(app_id, guild_id, "")
		+ "/permissions";
	return QueueIntRequest(amx, params,
		"DCC_FetchGuildCommandPermissions", "GET", path, path, "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_FetchApplicationCommandPermissions(
//     const guild_id[], const command_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET .../commands/{command_id}/permissions; body is one
// {id, application_id, guild_id, permissions} object.
AMX_DEFINE_NATIVE_IMPL(DCC_FetchApplicationCommandPermissions, 4)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_FetchApplicationCommandPermissions", params, "ssss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const command_id = amx_GetCppString(amx, params[2]);
	std::string app_id;
	if (!ValidateSnowflake(guild_id,
			"DCC_FetchApplicationCommandPermissions", "guild_id")
		|| !ValidateSnowflake(command_id,
			"DCC_FetchApplicationCommandPermissions", "command_id")
		|| !RequireApplicationId(
			"DCC_FetchApplicationCommandPermissions", app_id))
		return 0;
	std::string const path = CommandsPath(app_id, guild_id, command_id)
		+ "/permissions";
	return QueueIntRequest(amx, params,
		"DCC_FetchApplicationCommandPermissions", "GET", path, path,
		"", amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_EditApplicationCommandPermissions(
//     const guild_id[], const command_id[],
//     const permissions_json[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PUT .../commands/{command_id}/permissions. permissions_json is
// the full replacement array of {"id","type","permission"}
// entries (type 1 role, 2 user, 3 channel; "[]" clears all
// overwrites). Requires the applications.commands.permissions.update
// OAuth2 scope / a bearer token for the guild in practice -- with
// a plain bot token Discord may answer 403; the status/body reach
// the callback unchanged either way.
namespace
{
	// Shared PUT .../commands/{command_id}/permissions body for
	// DCC_EditApplicationCommandPermissions (bot token,
	// bearer_token "") and its wave-D1 bearer twin
	// DCC_ModifyApplicationCommandPermissionsEx. Arguments are
	// validated here under the caller's native name.
	cell QueueEditCommandPermissions(AMX *amx, cell *params,
		const char *native_name, std::string const &guild_id,
		std::string const &command_id,
		std::string const &permissions_text,
		std::string const &bearer_token,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		json permissions;
		std::string app_id;
		if (!ValidateSnowflake(guild_id, native_name, "guild_id")
			|| !ValidateSnowflake(command_id, native_name,
				"command_id")
			|| !ParseJsonPayload(permissions_text, "array",
				false, native_name, "permissions_json",
				permissions)
			|| !ValidatePermissionsArray(permissions,
				native_name)
			|| !RequireApplicationId(native_name, app_id))
			return 0;
		json const payload = {{"permissions", permissions}};
		std::string const path =
			CommandsPath(app_id, guild_id, command_id)
			+ "/permissions";
		return QueueIntRequest(amx, params, native_name, "PUT",
			path, path, DumpJson(payload), cb_name, cb_format,
			param_offset, bearer_token);
	}
} // namespace

AMX_DEFINE_NATIVE_IMPL(DCC_EditApplicationCommandPermissions, 5)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_EditApplicationCommandPermissions", params, "sssss");
	return QueueEditCommandPermissions(amx, params,
		"DCC_EditApplicationCommandPermissions",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), "",
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_ModifyApplicationCommandPermissionsEx(
//     const guild_id[], const command_id[],
//     const permissions_json[], const bearer_token[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Wave D1 bearer twin of DCC_EditApplicationCommandPermissions:
// same PUT, but authorized with the user's OAuth2 access token
// (scope applications.commands.permissions.update) instead of
// the bot token -- the form Discord documents for this
// endpoint; the bot-token native may answer 403. The token is
// validated (1-512 chars, OAuth2 charset), never logged, and
// not stored: obtaining/refreshing it is the gamemode's job.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyApplicationCommandPermissionsEx, 6)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_ModifyApplicationCommandPermissionsEx", params,
		"sss*ss");
	std::string const bearer_token = amx_GetCppString(amx, params[4]);
	if (!ValidateBearerToken(bearer_token,
			"DCC_ModifyApplicationCommandPermissionsEx"))
		return 0;
	return QueueEditCommandPermissions(amx, params,
		"DCC_ModifyApplicationCommandPermissionsEx",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), bearer_token,
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_BulkEditGuildCommandPermissions(
//     const guild_id[], const permissions_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PUT .../commands/permissions with an array of
// {"id": command_id, "permissions": [...]} objects, replacing the
// overwrites of every listed command. Same OAuth2-scope caveat as
// DCC_EditApplicationCommandPermissions.
namespace
{
	// Shared PUT .../commands/permissions body for
	// DCC_BulkEditGuildCommandPermissions (bot token) and its
	// wave-D1 bearer twin
	// DCC_ModifyGuildApplicationCommandPermissionsEx.
	cell QueueBulkEditCommandPermissions(AMX *amx, cell *params,
		const char *native_name, std::string const &guild_id,
		std::string const &permissions_text,
		std::string const &bearer_token,
		std::string const &cb_name, std::string const &cb_format,
		cell param_offset)
	{
		json entries;
		std::string app_id;
		if (!ValidateSnowflake(guild_id, native_name, "guild_id")
			|| !ParseJsonPayload(permissions_text, "array",
				false, native_name, "permissions_json",
				entries)
			|| !RequireApplicationId(native_name, app_id))
			return 0;
		if (entries.empty() || entries.size() > 100)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: permissions_json must contain 1..100 "
				"command entries, got {}",
				native_name, entries.size());
			return 0;
		}
		for (auto const &entry : entries)
		{
			std::string command_id;
			json permissions;
			if (!entry.is_object()
				|| !utils::TryGetJsonString(entry, "id",
					command_id)
				|| !utils::IsValidSnowflake(command_id)
				|| !utils::TryGetJsonArray(entry,
					"permissions", permissions)
				|| !ValidatePermissionsArray(permissions,
					native_name))
			{
				Logger::Get()->LogNative(
					samplog_LogLevel::ERROR,
					"{}: entries must be "
					"{{\"id\":\"<command snowflake>\","
					"\"permissions\":[...]}}",
					native_name);
				return 0;
			}
		}
		std::string const path = CommandsPath(app_id, guild_id, "")
			+ "/permissions";
		return QueueIntRequest(amx, params, native_name, "PUT",
			path, path, DumpJson(entries), cb_name, cb_format,
			param_offset, bearer_token);
	}
} // namespace

AMX_DEFINE_NATIVE_IMPL(DCC_BulkEditGuildCommandPermissions, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BulkEditGuildCommandPermissions",
		params, "ssss");
	return QueueBulkEditCommandPermissions(amx, params,
		"DCC_BulkEditGuildCommandPermissions",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), "",
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_ModifyGuildApplicationCommandPermissionsEx(
//     const guild_id[], const permissions_json[],
//     const bearer_token[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Wave D1 bearer twin of DCC_BulkEditGuildCommandPermissions:
// same bulk PUT with the user's OAuth2 access token (scope
// applications.commands.permissions.update) instead of the bot
// token. Token handling as in
// DCC_ModifyApplicationCommandPermissionsEx.
AMX_DEFINE_NATIVE_IMPL(DCC_ModifyGuildApplicationCommandPermissionsEx, 5)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_ModifyGuildApplicationCommandPermissionsEx", params,
		"ss*ss");
	std::string const bearer_token = amx_GetCppString(amx, params[3]);
	if (!ValidateBearerToken(bearer_token,
			"DCC_ModifyGuildApplicationCommandPermissionsEx"))
		return 0;
	return QueueBulkEditCommandPermissions(amx, params,
		"DCC_ModifyGuildApplicationCommandPermissionsEx",
		amx_GetCppString(amx, params[1]),
		amx_GetCppString(amx, params[2]), bearer_token,
		amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// ---------------------------------------------------------------------------
// Interaction response / original response / followup. All take
// the pawn DCC_Interaction id, which stays valid for 15 minutes
// after the delivering forward (see header), so these also work
// from timers and REST callbacks. data_json is
// a Discord interaction-callback-data / message object
// (content, embeds, components, flags, allowed_mentions,
// attachments, ...); components may include Components V2 trees
// built by the DCC_Build* natives plus flag 1<<15.
// ---------------------------------------------------------------------------

// native bool:DCC_CreateInteractionResponse(
//     DCC_Interaction:interaction, response_type,
//     const data_json[] = "", bool:with_response = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// POST /interactions/{id}/{token}/callback. response_type:
// 1 pong, 4 channel message, 5 deferred message, 6 deferred
// update, 7 update message, 8 autocomplete result, 9 modal,
// 12 launch activity. data_json "" omits the data field. With
// with_response the body carries the created resource; otherwise
// Discord answers 204 with an empty body. Refused locally when an
// initial response is already queued (application commands are
// auto-deferred with type 5 before their callback unless
// auto-defer is disabled, in which case this native -- e.g. an
// ephemeral type 4 -- is the script's initial response and is
// due within Discord's 3-second window).
AMX_DEFINE_NATIVE_IMPL(DCC_CreateInteractionResponse, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateInteractionResponse",
		params, "ddsbss");
	cell const response_type = params[2];
	bool const with_response = params[4] != 0;
	if (response_type != 1 && response_type != 4
		&& response_type != 5 && response_type != 6
		&& response_type != 7 && response_type != 8
		&& response_type != 9 && response_type != 12)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_CreateInteractionResponse: response_type must be "
			"1, 4, 5, 6, 7, 8, 9 or 12, got {}", response_type);
		return 0;
	}
	json data;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[3]), "object",
			true, "DCC_CreateInteractionResponse", "data_json", data))
		return 0;
	return QueueInitialResponse(amx, params,
		"DCC_CreateInteractionResponse", params[1],
		static_cast<int>(response_type), data, with_response,
		amx_GetCppString(amx, params[5]),
		amx_GetCppString(amx, params[6]), 7);
}

// native bool:DCC_DeferInteractionResponse(
//     DCC_Interaction:interaction, bool:ephemeral = false,
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Callback type 5: "bot is thinking..." placeholder, completed
// later with DCC_EditOriginalInteractionResponse. For component /
// modal interactions, and for application commands when
// auto-defer is disabled (ephemeral=true then gives an ephemeral
// placeholder, which the automatic defer cannot).
AMX_DEFINE_NATIVE_IMPL(DCC_DeferInteractionResponse, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeferInteractionResponse",
		params, "dbss");
	json data = nullptr;
	if (params[2] != 0)
		data = {{"flags", 64}}; // EPHEMERAL
	return QueueInitialResponse(amx, params,
		"DCC_DeferInteractionResponse", params[1], 5, data, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_DeferInteractionUpdate(
//     DCC_Interaction:interaction, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// Callback type 6: acknowledge a component interaction without
// changing the message (edit it later via the original-response
// natives). Component interactions only.
AMX_DEFINE_NATIVE_IMPL(DCC_DeferInteractionUpdate, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeferInteractionUpdate",
		params, "dss");
	return QueueInitialResponse(amx, params,
		"DCC_DeferInteractionUpdate", params[1], 6, nullptr, false,
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_UpdateInteractionMessage(
//     DCC_Interaction:interaction, const data_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Callback type 7: replace the message the component sits on with
// data_json (content/embeds/components/flags/...). Component
// interactions only.
AMX_DEFINE_NATIVE_IMPL(DCC_UpdateInteractionMessage, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_UpdateInteractionMessage",
		params, "dsss");
	json data;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[2]), "object",
			false, "DCC_UpdateInteractionMessage", "data_json", data))
		return 0;
	return QueueInitialResponse(amx, params,
		"DCC_UpdateInteractionMessage", params[1], 7, data, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_SendInteractionAutocomplete(
//     DCC_Interaction:interaction, const choices_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Callback type 8 for DCC_OnAutocomplete. choices_json is an array
// of at most 25 {"name": "...", "value": string|number} objects
// (name and string value at most 100 characters). Must be queued
// inside DCC_OnAutocomplete, within Discord's 3-second window.
AMX_DEFINE_NATIVE_IMPL(DCC_SendInteractionAutocomplete, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendInteractionAutocomplete",
		params, "dsss");
	json choices;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[2]), "array",
			false, "DCC_SendInteractionAutocomplete", "choices_json",
			choices))
		return 0;
	if (choices.size() > 25)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SendInteractionAutocomplete: at most 25 choices, "
			"got {}", choices.size());
		return 0;
	}
	for (auto const &choice : choices)
	{
		std::string name;
		json const *value = choice.is_object()
			? utils::FindJsonValue(choice, "value") : nullptr;
		if (!choice.is_object()
			|| !utils::TryGetJsonString(choice, "name", name)
			|| name.empty() || name.size() > 100
			|| HasControlChars(name) || value == nullptr
			|| !(value->is_string() || value->is_number())
			|| (value->is_string()
				&& value->get<std::string>().size() > 100))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_SendInteractionAutocomplete: choices must be "
				"{{\"name\":\"<1..100 chars>\",\"value\":"
				"<string up to 100 chars or number>}}");
			return 0;
		}
	}
	json const data = {{"choices", choices}};
	return QueueInitialResponse(amx, params,
		"DCC_SendInteractionAutocomplete", params[1], 8, data, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_SendInteractionModalJson(
//     DCC_Interaction:interaction, const modal_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// Callback type 9 with a raw modal object
// {"title","custom_id","components":[...]} -- the JSON variant of
// DCC_SendInteractionModal, for modal layouts the pawn Modal
// builder cannot express (e.g. text display rows). Modals can
// only be the initial response.
AMX_DEFINE_NATIVE_IMPL(DCC_SendInteractionModalJson, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SendInteractionModalJson",
		params, "dsss");
	json modal;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[2]), "object",
			false, "DCC_SendInteractionModalJson", "modal_json",
			modal))
		return 0;
	std::string title;
	std::string custom_id;
	json components;
	if (!utils::TryGetJsonString(modal, "title", title)
		|| title.empty() || title.size() > 45
		|| !utils::TryGetJsonString(modal, "custom_id", custom_id)
		|| custom_id.empty() || custom_id.size() > 100
		|| HasControlChars(custom_id)
		|| !utils::TryGetJsonArray(modal, "components", components)
		|| components.empty() || components.size() > 5)
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_SendInteractionModalJson: modal_json needs a "
			"\"title\" (1..45 chars), a \"custom_id\" (1..100 "
			"chars) and \"components\" (1..5 rows)");
		return 0;
	}
	return QueueInitialResponse(amx, params,
		"DCC_SendInteractionModalJson", params[1], 9, modal, false,
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

namespace
{
	// /webhooks/{application_id}/{token}/messages/{message_id}
	// with message_id "@original" or a followup snowflake. The
	// real path carries the token; the label never does.
	bool InteractionMessagePath(CommandInteractionId_t interaction_id,
		std::string const &message_id, const char *native_name,
		std::string &path, std::string &log_label)
	{
		CommandInteraction_t const &interaction =
			FindInteractionOrLog(interaction_id, native_name);
		if (!interaction || !interaction->IsValid())
			return false;
		std::string app_id;
		if (!InteractionApplicationId(interaction, native_name,
				app_id))
			return false;
		path = "/webhooks/" + app_id + "/" + interaction->GetToken()
			+ "/messages/" + message_id;
		log_label = "/webhooks/{application_id}/{token}/messages/"
			+ message_id;
		return true;
	}

	cell QueueInteractionMessageRequest(AMX *amx, cell *params,
		const char *native_name, CommandInteractionId_t interaction_id,
		std::string const &message_id, std::string method,
		std::string body, std::string const &cb_name,
		std::string const &cb_format, cell param_offset)
	{
		std::string path;
		std::string log_label;
		if (!InteractionMessagePath(interaction_id, message_id,
				native_name, path, log_label))
			return 0;
		return QueueIntRequest(amx, params, native_name,
			std::move(method), path, log_label, std::move(body),
			cb_name, cb_format, param_offset);
	}
} // namespace

// native bool:DCC_GetOriginalInteractionResponse(
//     DCC_Interaction:interaction, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// GET /webhooks/{app}/{token}/messages/@original; body is the
// original response message object.
AMX_DEFINE_NATIVE_IMPL(DCC_GetOriginalInteractionResponse, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetOriginalInteractionResponse",
		params, "dss");
	return QueueInteractionMessageRequest(amx, params,
		"DCC_GetOriginalInteractionResponse", params[1], "@original",
		"GET", "", amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_EditOriginalInteractionResponse(
//     DCC_Interaction:interaction, const data_json[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// PATCH .../messages/@original with a message object; this is how
// an auto-deferred application command delivers its real answer
// (DCC_SendInteractionMessage does the same for plain content).
// Body is the updated message object.
AMX_DEFINE_NATIVE_IMPL(DCC_EditOriginalInteractionResponse, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditOriginalInteractionResponse",
		params, "dsss");
	json data;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[2]), "object",
			false, "DCC_EditOriginalInteractionResponse",
			"data_json", data) || data.empty())
	{
		if (data.is_object() && data.empty())
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_EditOriginalInteractionResponse: data_json "
				"is empty, nothing to edit");
		return 0;
	}
	return QueueInteractionMessageRequest(amx, params,
		"DCC_EditOriginalInteractionResponse", params[1],
		"@original", "PATCH", DumpJson(data),
		amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_DeleteOriginalInteractionResponse(
//     DCC_Interaction:interaction, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// DELETE .../messages/@original. 204 on success.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteOriginalInteractionResponse, 3)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_DeleteOriginalInteractionResponse", params, "dss");
	return QueueInteractionMessageRequest(amx, params,
		"DCC_DeleteOriginalInteractionResponse", params[1],
		"@original", "DELETE", "",
		amx_GetCppString(amx, params[2]),
		amx_GetCppString(amx, params[3]), 4);
}

// native bool:DCC_CreateInteractionFollowup(
//     DCC_Interaction:interaction, const data_json[],
//     bool:wait = false, const callback[] = "",
//     const format[] = "", {Float, _}:...);
// POST /webhooks/{app}/{token} with a message object (flags 64 =
// ephemeral followup). wait=true makes the body the created
// message object (needed for its id); otherwise 204/empty. The
// token stays valid 15 minutes, but the pawn interaction id only
// lives inside its forward, so queue followups there.
AMX_DEFINE_NATIVE_IMPL(DCC_CreateInteractionFollowup, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_CreateInteractionFollowup",
		params, "dsbss");
	json data;
	if (!ParseJsonPayload(amx_GetCppString(amx, params[2]), "object",
			false, "DCC_CreateInteractionFollowup", "data_json",
			data) || data.empty())
	{
		if (data.is_object() && data.empty())
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_CreateInteractionFollowup: data_json is "
				"empty, nothing to send");
		return 0;
	}
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_CreateInteractionFollowup");
	if (!interaction || !interaction->IsValid())
		return 0;
	std::string app_id;
	if (!InteractionApplicationId(interaction,
			"DCC_CreateInteractionFollowup", app_id))
		return 0;
	std::string path = "/webhooks/" + app_id + "/"
		+ interaction->GetToken();
	if (params[3] != 0)
		path += "?wait=true";
	return QueueIntRequest(amx, params, "DCC_CreateInteractionFollowup",
		"POST", path, "/webhooks/{application_id}/{token}",
		DumpJson(data), amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_GetInteractionFollowup(
//     DCC_Interaction:interaction, const message_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// GET /webhooks/{app}/{token}/messages/{message_id}.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionFollowup, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionFollowup",
		params, "dsss");
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(message_id, "DCC_GetInteractionFollowup",
			"message_id"))
		return 0;
	return QueueInteractionMessageRequest(amx, params,
		"DCC_GetInteractionFollowup", params[1], message_id, "GET",
		"", amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// native bool:DCC_EditInteractionFollowup(
//     DCC_Interaction:interaction, const message_id[],
//     const data_json[], const callback[] = "",
//     const format[] = "", {Float, _}:...);
// PATCH /webhooks/{app}/{token}/messages/{message_id}.
AMX_DEFINE_NATIVE_IMPL(DCC_EditInteractionFollowup, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_EditInteractionFollowup",
		params, "dssss");
	std::string const message_id = amx_GetCppString(amx, params[2]);
	json data;
	if (!ValidateSnowflake(message_id, "DCC_EditInteractionFollowup",
			"message_id")
		|| !ParseJsonPayload(amx_GetCppString(amx, params[3]),
			"object", false, "DCC_EditInteractionFollowup",
			"data_json", data) || data.empty())
	{
		if (data.is_object() && data.empty())
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"DCC_EditInteractionFollowup: data_json is empty, "
				"nothing to edit");
		return 0;
	}
	return QueueInteractionMessageRequest(amx, params,
		"DCC_EditInteractionFollowup", params[1], message_id,
		"PATCH", DumpJson(data), amx_GetCppString(amx, params[4]),
		amx_GetCppString(amx, params[5]), 6);
}

// native bool:DCC_DeleteInteractionFollowup(
//     DCC_Interaction:interaction, const message_id[],
//     const callback[] = "", const format[] = "", {Float, _}:...);
// DELETE /webhooks/{app}/{token}/messages/{message_id}. 204.
AMX_DEFINE_NATIVE_IMPL(DCC_DeleteInteractionFollowup, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_DeleteInteractionFollowup",
		params, "dsss");
	std::string const message_id = amx_GetCppString(amx, params[2]);
	if (!ValidateSnowflake(message_id, "DCC_DeleteInteractionFollowup",
			"message_id"))
		return 0;
	return QueueInteractionMessageRequest(amx, params,
		"DCC_DeleteInteractionFollowup", params[1], message_id,
		"DELETE", "", amx_GetCppString(amx, params[3]),
		amx_GetCppString(amx, params[4]), 5);
}

// ---------------------------------------------------------------------------
// Interaction field getters
// ---------------------------------------------------------------------------

// native bool:DCC_GetInteractionType(DCC_Interaction:interaction,
//     &DCC_InteractionType:type);
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionType, 2)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionType", params,
		"dr");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionType");
	if (!interaction || !interaction->IsValid())
		return 0;
	return SetRefCell(amx, params[2], interaction->GetType(),
		"DCC_GetInteractionType") ? 1 : 0;
}

// native bool:DCC_GetInteractionId(DCC_Interaction:interaction,
//     dest[], max_size = sizeof dest);
// The interaction snowflake (not the token, which stays internal).
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionId, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionId", params,
		"drd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionId");
	if (!interaction || !interaction->IsValid())
		return 0;
	return amx_SetCppString(amx, params[2],
		interaction->GetSnowflakeId(), ClampDestSize(params[3]))
		== AMX_ERR_NONE ? 1 : 0;
}

// native bool:DCC_GetInteractionFocusedOption(
//     DCC_Interaction:interaction, path[], value[],
//     &DCC_CommandOptionType:type, path_size = sizeof path,
//     value_size = sizeof value);
// Autocomplete: the option being typed (full dotted path, partial
// value). Returns false when no option is focused. All options
// remain readable through DCC_GetInteractionOption.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionFocusedOption, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionFocusedOption",
		params, "drrrdd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionFocusedOption");
	if (!interaction || !interaction->IsValid())
		return 0;
	for (auto const &option : interaction->GetOptions())
	{
		if (!option || !option->m_Focused)
			continue;
		if (amx_SetCppString(amx, params[2], option->m_FullName,
				ClampDestSize(params[5])) != AMX_ERR_NONE
			|| amx_SetCppString(amx, params[3], option->m_Value,
				ClampDestSize(params[6])) != AMX_ERR_NONE
			|| !SetRefCell(amx, params[4],
				static_cast<cell>(option->m_Type),
				"DCC_GetInteractionFocusedOption"))
			return 0;
		return 1;
	}
	return 0;
}

// native bool:DCC_GetInteractionLocale(DCC_Interaction:interaction,
//     locale[], guild_locale[], locale_size = sizeof locale,
//     guild_locale_size = sizeof guild_locale);
// The invoking user's selected language ("locale", e.g. "id",
// "en-US") and the guild's preferred locale ("guild_locale",
// empty in DMs). True when the interaction id is valid; either
// string may be empty when Discord did not send it.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionLocale, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionLocale", params,
		"drrdd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionLocale");
	if (!interaction || !interaction->IsValid())
		return 0;
	json const &data = interaction->GetInteractionData();
	std::string locale;
	std::string guild_locale;
	utils::TryGetJsonString(data, "locale", locale);
	utils::TryGetJsonString(data, "guild_locale", guild_locale);
	if (amx_SetCppString(amx, params[2], locale,
			ClampDestSize(params[4])) != AMX_ERR_NONE
		|| amx_SetCppString(amx, params[3], guild_locale,
			ClampDestSize(params[5])) != AMX_ERR_NONE)
		return 0;
	return 1;
}

// native bool:DCC_GetInteractionResolved(DCC_Interaction:interaction,
//     const kind[], const id[], dest[], max_size = sizeof dest);
// One object from the interaction's resolved data
// (data.resolved) as JSON text. kind is "user", "member",
// "role", "channel", "message" or "attachment"; id is the
// snowflake the option/component referenced. Resolved members
// are partial (no "user" field; pair with kind "user" on the
// same id). False when the kind/id is not in the resolved data
// or dest is too small (nothing is truncated silently).
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionResolved, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionResolved",
		params, "dssrd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionResolved");
	if (!interaction || !interaction->IsValid())
		return 0;
	std::string const kind = amx_GetCppString(amx, params[2]);
	std::string const id = amx_GetCppString(amx, params[3]);
	const char *map_key = nullptr;
	if (kind == "user")
		map_key = "users";
	else if (kind == "member")
		map_key = "members";
	else if (kind == "role")
		map_key = "roles";
	else if (kind == "channel")
		map_key = "channels";
	else if (kind == "message")
		map_key = "messages";
	else if (kind == "attachment")
		map_key = "attachments";
	if (map_key == nullptr || !utils::IsValidSnowflake(id))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_GetInteractionResolved: kind must be user/member/"
			"role/channel/message/attachment and id a snowflake, "
			"got kind '{}' id '{}'", kind, id);
		return 0;
	}
	json data_obj;
	json resolved;
	json map;
	if (!utils::TryGetJsonObject(interaction->GetInteractionData(),
			"data", data_obj)
		|| !utils::TryGetJsonObject(data_obj, "resolved", resolved)
		|| !utils::TryGetJsonObject(resolved, map_key, map))
		return 0;
	json const *entry = utils::FindJsonValue(map, id.c_str());
	if (entry == nullptr || !entry->is_object())
		return 0;
	return WriteComponentJson(amx, params[4], params[5], *entry,
		"DCC_GetInteractionResolved");
}

// native bool:DCC_GetInteractionEntitlements(
//     DCC_Interaction:interaction, dest[], max_size = sizeof dest);
// The interaction's entitlements array as JSON text ("[]" when
// Discord sent none). Read fields with the DCC_Json* helpers.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionEntitlements, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionEntitlements",
		params, "drd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionEntitlements");
	if (!interaction || !interaction->IsValid())
		return 0;
	json entitlements = json::array();
	utils::TryGetJsonArray(interaction->GetInteractionData(),
		"entitlements", entitlements);
	return WriteComponentJson(amx, params[2], params[3],
		entitlements, "DCC_GetInteractionEntitlements");
}

// native bool:DCC_GetInteractionAuthorizingOwners(
//     DCC_Interaction:interaction, dest[], max_size = sizeof dest);
// authorizing_integration_owners as JSON text: an object mapping
// integration type ("0" guild install, "1" user install) to the
// owning guild/user snowflake ("{}" when absent).
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionAuthorizingOwners, 3)
{
	ScopedDebugInfo dbg_info(amx,
		"DCC_GetInteractionAuthorizingOwners", params, "drd");
	CommandInteraction_t const &interaction = FindInteractionOrLog(
		params[1], "DCC_GetInteractionAuthorizingOwners");
	if (!interaction || !interaction->IsValid())
		return 0;
	json owners = json::object();
	utils::TryGetJsonObject(interaction->GetInteractionData(),
		"authorizing_integration_owners", owners);
	return WriteComponentJson(amx, params[2], params[3], owners,
		"DCC_GetInteractionAuthorizingOwners");
}

namespace
{
	// Write already-serialised JSON text into a Pawn dest
	// buffer; false (nothing written) when dest is too small,
	// never a truncated prefix.
	cell WriteJsonText(AMX *amx, cell dest_param, cell size_param,
		std::string const &text, const char *native_name)
	{
		cell const size = ClampDestSize(size_param);
		if (size <= 0
			|| text.size() + 1 > static_cast<std::size_t>(size))
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: dest buffer too small (need {} cells, "
				"got {})", native_name, text.size() + 1, size);
			return 0;
		}
		return amx_SetCppString(amx, dest_param, text, size)
			== AMX_ERR_NONE ? 1 : 0;
	}

	// Shared body of DCC_GetInteractionDataJson /
	// DCC_GetInteractionCommandJson. command_only restricts to
	// application-command (2) and autocomplete (4)
	// interactions, whose data carries name/options/resolved.
	cell WriteInteractionDataJson(AMX *amx, cell *params,
		const char *native_name, bool command_only)
	{
		CommandInteraction_t const &interaction =
			FindInteractionOrLog(params[1], native_name);
		if (!interaction || !interaction->IsValid())
			return 0;
		if (command_only && interaction->GetType() != 2
			&& interaction->GetType() != 4)
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: interaction type {} is not an "
				"application command/autocomplete "
				"interaction; use DCC_GetInteractionDataJson",
				native_name, interaction->GetType());
			return 0;
		}
		if (interaction->IsDataJsonOversize())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: interaction data exceeds the {}-byte "
				"cache cap and was not retained; read the "
				"fields via the typed getters instead",
				native_name,
				CommandInteraction::kMaxDataJsonBytes);
			return 0;
		}
		if (interaction->GetDataJson().empty())
		{
			Logger::Get()->LogNative(samplog_LogLevel::ERROR,
				"{}: interaction carries no data object",
				native_name);
			return 0;
		}
		return WriteJsonText(amx, params[2], params[3],
			interaction->GetDataJson(), native_name);
	}
} // namespace

// native bool:DCC_GetInteractionDataJson(
//     DCC_Interaction:interaction, dest[], max_size = sizeof dest);
// Wave D1: the interaction's raw "data" object as JSON text,
// cached at delivery and retained for the interaction's
// 15-minute lifetime. For commands/autocomplete that is
// {id, name, type, options, resolved, target_id?}; for
// components/modal submits {custom_id, component_type, values,
// components, resolved}. Read fields with the DCC_Json*
// helpers. The interaction token is a top-level field and is
// never part of this text. False when the id is invalid, the
// payload had no data object, the data exceeded the 64 KiB
// cache cap, or dest is too small (never truncated; the log
// line states the needed size -- size dest generously, e.g.
// 8192, when resolved data is expected).
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionDataJson, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionDataJson",
		params, "drd");
	return WriteInteractionDataJson(amx, params,
		"DCC_GetInteractionDataJson", false);
}

// native bool:DCC_GetInteractionCommandJson(
//     DCC_Interaction:interaction, dest[], max_size = sizeof dest);
// Wave D1: DCC_GetInteractionDataJson restricted to
// application-command (type 2) and autocomplete (type 4)
// interactions, so a command callback can read the raw
// options/resolved tree (nested sub-command options, focused
// flag, attachment/user/channel/role/message resolved maps)
// exactly as Discord sent it. Same caps and failure modes.
AMX_DEFINE_NATIVE_IMPL(DCC_GetInteractionCommandJson, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetInteractionCommandJson",
		params, "drd");
	return WriteInteractionDataJson(amx, params,
		"DCC_GetInteractionCommandJson", true);
}

// native bool:DCC_GetBotApplicationFlags(&flags);
// Wave D1: application.flags from the READY dispatch (cached
// in CommandManager; the /oauth2/applications/@me fetch fills
// it too), e.g. DCC_APPLICATION_FLAG_GATEWAY_MESSAGE_CONTENT.
// False before the first READY lands (flags unknown --
// distinct from a genuine 0). Only the low 32 bits fit a Pawn
// cell; Discord's defined application flags all live there.
AMX_DEFINE_NATIVE_IMPL(DCC_GetBotApplicationFlags, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetBotApplicationFlags",
		params, "r");
	std::uint64_t flags = 0;
	if (!CommandManager::Get()->GetApplicationFlags(flags))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_GetBotApplicationFlags: application flags "
			"not known yet (bot not ready)");
		return 0;
	}
	return SetRefCell(amx, params[1],
		static_cast<cell>(static_cast<std::uint32_t>(
			flags & 0xFFFFFFFFu)),
		"DCC_GetBotApplicationFlags") ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Autocomplete choice builders (wave D1). The send side,
// DCC_SendInteractionAutocomplete(choices_json), already
// existed with typed validation; these builders produce one
// {"name","value"} choice object as JSON text so scripts do
// not hand-escape names/values. Compose the array by string
// splicing ("[" + a + "," + b + "]", at most 25 choices) and
// pass it to DCC_SendInteractionAutocomplete.
// ---------------------------------------------------------------------------

namespace
{
	bool ValidateAutocompleteChoiceName(std::string const &name,
		const char *native_name)
	{
		if (!name.empty() && name.size() <= 100
			&& !HasControlChars(name))
			return true;
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"{}: name must be 1..100 characters without "
			"control characters", native_name);
		return false;
	}
} // namespace

// native bool:DCC_BuildAutocompleteChoice(const name[],
//     const value[], dest[], max_size = sizeof dest);
// One choice with a string value (at most 100 characters).
AMX_DEFINE_NATIVE_IMPL(DCC_BuildAutocompleteChoice, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildAutocompleteChoice",
		params, "ssrd");
	std::string const name = amx_GetCppString(amx, params[1]);
	std::string const value = amx_GetCppString(amx, params[2]);
	if (!ValidateAutocompleteChoiceName(name,
			"DCC_BuildAutocompleteChoice"))
		return 0;
	if (value.size() > 100 || HasControlChars(value))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildAutocompleteChoice: value must be at "
			"most 100 characters without control "
			"characters");
		return 0;
	}
	json const choice = {{"name", name}, {"value", value}};
	return WriteComponentJson(amx, params[3], params[4], choice,
		"DCC_BuildAutocompleteChoice");
}

// native bool:DCC_BuildAutocompleteChoiceInt(const name[], value,
//     dest[], max_size = sizeof dest);
// One choice with an integer value (for integer/number
// options; the value reaches the command callback as a
// number in the option tree).
AMX_DEFINE_NATIVE_IMPL(DCC_BuildAutocompleteChoiceInt, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildAutocompleteChoiceInt",
		params, "sdrd");
	std::string const name = amx_GetCppString(amx, params[1]);
	if (!ValidateAutocompleteChoiceName(name,
			"DCC_BuildAutocompleteChoiceInt"))
		return 0;
	json const choice = {{"name", name},
		{"value", static_cast<std::int64_t>(params[2])}};
	return WriteComponentJson(amx, params[3], params[4], choice,
		"DCC_BuildAutocompleteChoiceInt");
}

// ---------------------------------------------------------------------------
// Gateway / presence / auto-defer natives (wave C1). No REST
// callback: the return value reports local validation/queueing
// only; answers arrive as gateway dispatches/forwards.
// ---------------------------------------------------------------------------

// native bool:DCC_SetAutoDeferCommands(bool:enabled);
// Runtime override of server.cfg discord_auto_defer_commands.
// Returns the previous setting. With auto-defer off, an
// application-command callback must send the initial response
// itself (DCC_CreateInteractionResponse /
// DCC_DeferInteractionResponse(ephemeral) /
// DCC_SendInteractionMessage / modal) within Discord's
// 3-second window, or Discord shows "The application did not
// respond". Takes effect for the next command interaction;
// interactions already delivered keep their state.
AMX_DEFINE_NATIVE_IMPL(DCC_SetAutoDeferCommands, 1)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetAutoDeferCommands",
		params, "b");
	bool const previous = CommandInteractionManager::Get()
		->IsAutoDeferCommands();
	CommandInteractionManager::Get()
		->SetAutoDeferCommands(params[1] != 0);
	return previous ? 1 : 0;
}

// native bool:DCC_GetAutoDeferCommands();
AMX_DEFINE_NATIVE_IMPL(DCC_GetAutoDeferCommands, 0)
{
	ScopedDebugInfo dbg_info(amx, "DCC_GetAutoDeferCommands", params);
	return CommandInteractionManager::Get()->IsAutoDeferCommands()
		? 1 : 0;
}

// native bool:DCC_RequestGuildMembers(const guild_id[],
//     const query[] = "", limit = 0, bool:presences = false,
//     const nonce[] = "", const user_ids_csv[] = "");
// Gateway opcode 8. With user_ids_csv non-empty (comma-separated
// snowflakes, at most 100) exactly those members are requested
// and query/limit are ignored; otherwise query ("" = everyone)
// + limit (0 = all matching) select members. presences includes
// presence objects in the answer (GUILD_PRESENCES intent).
// nonce (max 32 bytes) is echoed in DCC_OnGuildMembersChunk.
// Answers arrive as one or more DCC_OnGuildMembersChunk
// forwards (and fill the member cache); a throttled request
// surfaces as DCC_OnRateLimited with opcode 8. Returns false on
// invalid arguments; true only means queued -- a request made
// while the gateway is not Ready is dropped (logged), it is
// not replayed after reconnect.
AMX_DEFINE_NATIVE_IMPL(DCC_RequestGuildMembers, 6)
{
	ScopedDebugInfo dbg_info(amx, "DCC_RequestGuildMembers",
		params, "ssdbss");
	std::string const guild_id = amx_GetCppString(amx, params[1]);
	std::string const query = amx_GetCppString(amx, params[2]);
	cell const limit = params[3];
	bool const presences = params[4] != 0;
	std::string const nonce = amx_GetCppString(amx, params[5]);
	std::string const user_ids_csv = amx_GetCppString(amx, params[6]);

	std::vector<std::string> user_ids;
	if (!user_ids_csv.empty())
	{
		std::size_t begin = 0;
		while (begin <= user_ids_csv.size())
		{
			std::size_t const comma = user_ids_csv.find(',', begin);
			std::string const part = user_ids_csv.substr(begin,
				comma == std::string::npos
					? std::string::npos : comma - begin);
			// Trim spaces around each id; an empty entry
			// (leading/trailing/double comma) is an error,
			// not silently skipped.
			std::size_t const first = part.find_first_not_of(" \t");
			std::size_t const last = part.find_last_not_of(" \t");
			if (first == std::string::npos)
			{
				Logger::Get()->LogNative(samplog_LogLevel::ERROR,
					"DCC_RequestGuildMembers: empty entry in "
					"user_ids_csv");
				return 0;
			}
			user_ids.push_back(
				part.substr(first, last - first + 1));
			if (comma == std::string::npos)
				break;
			begin = comma + 1;
		}
	}

	return Network::Get()->WebSocket().RequestGuildMembersEx(
		guild_id, query, static_cast<int>(limit), presences, nonce,
		user_ids) ? 1 : 0;
}

// native bool:DCC_SetBotActivityEx(type, const name[],
//     const state[] = "", const url[] = "",
//     const emoji_name[] = "", const emoji_id[] = "",
//     start_ts = 0, end_ts = 0, status = -1);
// Gateway opcode 3 with a full activity. type: 0 playing,
// 1 streaming (url required by Discord, http(s) only),
// 2 listening, 3 watching, 4 custom (state is the text; name
// may be ""), 5 competing. Empty name+state clears the
// activity. start_ts/end_ts are unix seconds (0 = unset),
// sent as Discord's millisecond timestamps. status is a
// DCC_BotPresenceStatus value, or -1 to keep the current
// status; activity and status change in one presence update.
// False on invalid input (nothing sent, previous presence
// kept). Like DCC_SetBotActivity, the presence is stored and
// replayed after READY/RESUMED.
AMX_DEFINE_NATIVE_IMPL(DCC_SetBotActivityEx, 9)
{
	ScopedDebugInfo dbg_info(amx, "DCC_SetBotActivityEx", params,
		"dsssssddd");
	ThisBot::Activity activity;
	activity.type = static_cast<ThisBot::ActivityType>(params[1]);
	activity.name = amx_GetCppString(amx, params[2]);
	activity.state = amx_GetCppString(amx, params[3]);
	activity.url = amx_GetCppString(amx, params[4]);
	activity.emoji_name = amx_GetCppString(amx, params[5]);
	activity.emoji_id = amx_GetCppString(amx, params[6]);
	activity.start_ts = params[7];
	activity.end_ts = params[8];
	ThisBot::PresenceStatus const status = params[9] < 0
		? ThisBot::PresenceStatus::INVALID
		: static_cast<ThisBot::PresenceStatus>(params[9]);
	return ThisBot::Get()->SetActivityEx(activity, status) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Components V2 JSON builders. Each writes one component object as
// JSON text into dest and returns false on invalid input or a too
// small buffer. Compose by splicing the strings into JSON arrays
// ("[" + a + "," + b + "]") and send them in a message /
// interaction data_json "components" array together with flag
// DCC_MESSAGE_FLAG_COMPONENTS_V2 (1<<15). Content/embeds cannot be
// combined with Components V2 (Discord rule); action rows and
// selects still work inside containers. File components reference
// attachment:// uploads, so sending one needs a multipart message
// (e.g. DCC_UploadRestFile), not these JSON natives alone.
// ---------------------------------------------------------------------------

// native bool:DCC_BuildTextDisplayComponent(const content[],
//     dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_BuildTextDisplayComponent, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildTextDisplayComponent",
		params, "srd");
	json component;
	std::string error;
	if (!ComponentV2::BuildTextDisplay(
			amx_GetCppString(amx, params[1]), component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildTextDisplayComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[2], params[3], component,
		"DCC_BuildTextDisplayComponent");
}

// native bool:DCC_BuildSeparatorComponent(bool:divider = true,
//     spacing = 1, dest[], max_size = sizeof dest);
// spacing: 1 small, 2 large.
AMX_DEFINE_NATIVE_IMPL(DCC_BuildSeparatorComponent, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildSeparatorComponent",
		params, "bdrd");
	json component;
	std::string error;
	if (!ComponentV2::BuildSeparator(params[1] != 0,
			static_cast<int>(params[2]), component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildSeparatorComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[3], params[4], component,
		"DCC_BuildSeparatorComponent");
}

// native bool:DCC_BuildThumbnailComponent(const url[],
//     const description[] = "", bool:spoiler = false,
//     dest[], max_size = sizeof dest);
AMX_DEFINE_NATIVE_IMPL(DCC_BuildThumbnailComponent, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildThumbnailComponent",
		params, "ssbrd");
	json component;
	std::string error;
	if (!ComponentV2::BuildThumbnail(
			amx_GetCppString(amx, params[1]),
			amx_GetCppString(amx, params[2]), params[3] != 0,
			component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildThumbnailComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[4], params[5], component,
		"DCC_BuildThumbnailComponent");
}

// native bool:DCC_BuildMediaGalleryComponent(const items_json[],
//     dest[], max_size = sizeof dest);
// items_json: [{"media":{"url":"https://..."},
//               "description":"...","spoiler":false}, ...] (1..10)
AMX_DEFINE_NATIVE_IMPL(DCC_BuildMediaGalleryComponent, 3)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildMediaGalleryComponent",
		params, "srd");
	json component;
	std::string error;
	if (!ComponentV2::BuildMediaGallery(
			amx_GetCppString(amx, params[1]), component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildMediaGalleryComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[2], params[3], component,
		"DCC_BuildMediaGalleryComponent");
}

// native bool:DCC_BuildFileComponent(const url[], bool:spoiler = false,
//     dest[], max_size = sizeof dest);
// url must be attachment://<filename> of an uploaded file.
AMX_DEFINE_NATIVE_IMPL(DCC_BuildFileComponent, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildFileComponent", params,
		"sbrd");
	json component;
	std::string error;
	if (!ComponentV2::BuildFile(amx_GetCppString(amx, params[1]),
			params[2] != 0, component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildFileComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[3], params[4], component,
		"DCC_BuildFileComponent");
}

// native bool:DCC_BuildSectionComponent(const components_json[],
//     const accessory_json[], dest[], max_size = sizeof dest);
// components_json: array of 1..3 text display objects;
// accessory_json: one thumbnail or button object.
AMX_DEFINE_NATIVE_IMPL(DCC_BuildSectionComponent, 4)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildSectionComponent",
		params, "ssrd");
	json component;
	std::string error;
	if (!ComponentV2::BuildSection(
			amx_GetCppString(amx, params[1]),
			amx_GetCppString(amx, params[2]), component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildSectionComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[3], params[4], component,
		"DCC_BuildSectionComponent");
}

// native bool:DCC_BuildContainerComponent(const components_json[],
//     accent_color = -1, bool:spoiler = false,
//     dest[], max_size = sizeof dest);
// components_json: array of component objects (no nested
// containers); accent_color -1 = none, else 0xRRGGBB.
AMX_DEFINE_NATIVE_IMPL(DCC_BuildContainerComponent, 5)
{
	ScopedDebugInfo dbg_info(amx, "DCC_BuildContainerComponent",
		params, "sdbrd");
	json component;
	std::string error;
	if (!ComponentV2::BuildContainer(
			amx_GetCppString(amx, params[1]),
			static_cast<int>(params[2]), params[3] != 0,
			component, error))
	{
		Logger::Get()->LogNative(samplog_LogLevel::ERROR,
			"DCC_BuildContainerComponent: {}", error);
		return 0;
	}
	return WriteComponentJson(amx, params[4], params[5], component,
		"DCC_BuildContainerComponent");
}

// Null-terminated table for the coordinator to merge into main.cpp's
// native_list (see natives_interaction.hpp).
const AMX_NATIVE_INFO interaction_native_list[] =
{
	AMX_DEFINE_NATIVE(DCC_FetchApplicationCommands)
	AMX_DEFINE_NATIVE(DCC_CreateApplicationCommand)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationCommand)
	AMX_DEFINE_NATIVE(DCC_EditApplicationCommand)
	AMX_DEFINE_NATIVE(DCC_DeleteApplicationCommand)
	AMX_DEFINE_NATIVE(DCC_BulkOverwriteApplicationCommands)
	AMX_DEFINE_NATIVE(DCC_FetchGuildCommandPermissions)
	AMX_DEFINE_NATIVE(DCC_FetchApplicationCommandPermissions)
	AMX_DEFINE_NATIVE(DCC_EditApplicationCommandPermissions)
	AMX_DEFINE_NATIVE(DCC_BulkEditGuildCommandPermissions)
	AMX_DEFINE_NATIVE(DCC_ModifyApplicationCommandPermissionsEx)
	AMX_DEFINE_NATIVE(DCC_ModifyGuildApplicationCommandPermissionsEx)
	AMX_DEFINE_NATIVE(DCC_CreateInteractionResponse)
	AMX_DEFINE_NATIVE(DCC_DeferInteractionResponse)
	AMX_DEFINE_NATIVE(DCC_DeferInteractionUpdate)
	AMX_DEFINE_NATIVE(DCC_UpdateInteractionMessage)
	AMX_DEFINE_NATIVE(DCC_SendInteractionAutocomplete)
	AMX_DEFINE_NATIVE(DCC_SendInteractionModalJson)
	AMX_DEFINE_NATIVE(DCC_GetOriginalInteractionResponse)
	AMX_DEFINE_NATIVE(DCC_EditOriginalInteractionResponse)
	AMX_DEFINE_NATIVE(DCC_DeleteOriginalInteractionResponse)
	AMX_DEFINE_NATIVE(DCC_CreateInteractionFollowup)
	AMX_DEFINE_NATIVE(DCC_GetInteractionFollowup)
	AMX_DEFINE_NATIVE(DCC_EditInteractionFollowup)
	AMX_DEFINE_NATIVE(DCC_DeleteInteractionFollowup)
	AMX_DEFINE_NATIVE(DCC_GetInteractionType)
	AMX_DEFINE_NATIVE(DCC_GetInteractionId)
	AMX_DEFINE_NATIVE(DCC_GetInteractionFocusedOption)
	AMX_DEFINE_NATIVE(DCC_GetInteractionLocale)
	AMX_DEFINE_NATIVE(DCC_GetInteractionResolved)
	AMX_DEFINE_NATIVE(DCC_GetInteractionEntitlements)
	AMX_DEFINE_NATIVE(DCC_GetInteractionAuthorizingOwners)
	AMX_DEFINE_NATIVE(DCC_GetInteractionDataJson)
	AMX_DEFINE_NATIVE(DCC_GetInteractionCommandJson)
	AMX_DEFINE_NATIVE(DCC_GetBotApplicationFlags)
	AMX_DEFINE_NATIVE(DCC_BuildAutocompleteChoice)
	AMX_DEFINE_NATIVE(DCC_BuildAutocompleteChoiceInt)
	AMX_DEFINE_NATIVE(DCC_SetAutoDeferCommands)
	AMX_DEFINE_NATIVE(DCC_GetAutoDeferCommands)
	AMX_DEFINE_NATIVE(DCC_RequestGuildMembers)
	AMX_DEFINE_NATIVE(DCC_SetBotActivityEx)
	AMX_DEFINE_NATIVE(DCC_BuildTextDisplayComponent)
	AMX_DEFINE_NATIVE(DCC_BuildSeparatorComponent)
	AMX_DEFINE_NATIVE(DCC_BuildThumbnailComponent)
	AMX_DEFINE_NATIVE(DCC_BuildMediaGalleryComponent)
	AMX_DEFINE_NATIVE(DCC_BuildFileComponent)
	AMX_DEFINE_NATIVE(DCC_BuildSectionComponent)
	AMX_DEFINE_NATIVE(DCC_BuildContainerComponent)
	{nullptr, nullptr}
};
