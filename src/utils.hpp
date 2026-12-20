#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <json.hpp>


// Header-only helpers. Everything here is inline/template so including this
// header from many translation units is ODR-safe. Nothing in this file may
// throw across a thread/plugin boundary: JSON accessors report failure via
// their return value / default instead of propagating nlohmann exceptions
// (audit-threading #8, audit-network K-2/S-3).
namespace utils
{
	inline bool TryDumpJson(nlohmann::json const &data, std::string &dest)
	{
		try
		{
			dest = data.dump();
		}
		catch (const nlohmann::json::exception &e)
		{
			dest = e.what();
			return false;
		}
		return true;
	}

	// Parse without exceptions. Returns a discarded json value on error;
	// check result.is_discarded() before use.
	inline nlohmann::json ParseJsonSafe(std::string const &text)
	{
		return nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
	}

	// NOTE: the no-key overload is the recursion terminator for the variadic
	// overloads below and always returns true. Do not call it directly to
	// "validate" a payload -- it validates nothing (audit-threading #18).
	inline bool IsValidJson(nlohmann::json const &data)
	{
		(void)data; // unused
		return true;
	}

	template<typename... Ty>
	bool IsValidJson(nlohmann::json const &data, const char *key,
		const char *subkey, Ty&&... other);

	// useful when the key can be both Snowflake and null (e.g. voice channel on leave)
	template<typename... Ty>
	bool IsValidJson(nlohmann::json const &data, const char *key,
		nlohmann::json::value_t type, nlohmann::json::value_t type2, Ty&&... other)
	{
		if (!data.is_object())
			return false;
		auto jit = data.find(key);
		if (jit != data.end() && (jit->type() == type || jit->type() == type2))
			return IsValidJson(data, std::forward<Ty>(other)...);

		return false;
	}

	template<typename... Ty>
	bool IsValidJson(nlohmann::json const &data, const char *key,
		nlohmann::json::value_t type, Ty&&... other)
	{
		if (!data.is_object())
			return false;
		auto jit = data.find(key);
		if (jit != data.end() && jit->type() == type)
			return IsValidJson(data, std::forward<Ty>(other)...);

		return false;
	}

	// for json objects
	template<typename... Ty>
	bool IsValidJson(nlohmann::json const &data, const char *key,
		const char *subkey, Ty&&... other)
	{
		if (!data.is_object())
			return false;
		auto jit = data.find(key);
		if (jit != data.end() && jit->type() == nlohmann::json::value_t::object)
			return IsValidJson(*jit, subkey, std::forward<Ty>(other)...);

		return false;
	}

	// dest is left untouched when conversion fails.
	template <typename T>
	bool TryGetJsonValue(nlohmann::json const &data, T &dest)
	{
		try
		{
			T tmp = data.get<T>();
			dest = std::move(tmp);
		}
		catch (nlohmann::json::exception &)
		{
			// type_error, out_of_range, parse_error, ... -- none may escape
			// into a network/dispatcher thread.
			return false;
		}
		return true;
	}

	template<typename... Ty, typename Td>
	bool TryGetJsonValue(nlohmann::json const &data, Td &dest, const char *key)
	{
		if (!data.is_object())
			return false;
		auto jit = data.find(key);
		if (jit != data.end())
			return TryGetJsonValue(*jit, dest);

		return false;
	}

	// for json object
	template<typename... Ty, typename Td>
	bool TryGetJsonValue(nlohmann::json const &data, Td &dest, const char *key, const char *subkey, Ty&&... other)
	{
		if (!data.is_object())
			return false;
		auto jit = data.find(key);
		if (jit != data.end() && jit->type() == nlohmann::json::value_t::object)
		{
			return TryGetJsonValue(*jit, dest, subkey,
				std::forward<Ty>(other)...);
		}
		return false;
	}


	// ------------------------------------------------------------------
	// Typed accessors with defaults (additive).
	//
	// Unlike TryGetJsonValue<T> above these check the JSON type strictly:
	// a JSON number is not a string, 1 is not a bool, 1.5 is not an int.
	// Discord sends snowflakes/permissions as strings and flags as bools;
	// silently coercing the wrong type hides payload changes.
	// On failure dest is set to the supplied default and false is returned.
	// ------------------------------------------------------------------

	// Pointer to the member, or nullptr when data is not an object / the key
	// is absent. The pointer is valid only while `data` is alive.
	inline nlohmann::json const *FindJsonValue(nlohmann::json const &data, const char *key)
	{
		if (!data.is_object() || key == nullptr)
			return nullptr;
		auto jit = data.find(key);
		return jit != data.end() ? &(*jit) : nullptr;
	}

	inline bool TryGetJsonString(nlohmann::json const &data, const char *key,
		std::string &dest, std::string const &default_value = std::string())
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr || !value->is_string())
		{
			dest = default_value;
			return false;
		}
		dest = value->get<std::string>();
		return true;
	}

	inline bool TryGetJsonBool(nlohmann::json const &data, const char *key,
		bool &dest, bool default_value = false)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr || !value->is_boolean())
		{
			dest = default_value;
			return false;
		}
		dest = value->get<bool>();
		return true;
	}

	inline bool TryGetJsonInt(nlohmann::json const &data, const char *key,
		std::int64_t &dest, std::int64_t default_value = 0)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr)
		{
			dest = default_value;
			return false;
		}
		// Unsigned first: in nlohmann 3.5 is_number_integer() is also true
		// for unsigned values, and get<int64_t>() would wrap a large
		// uint64 to a negative number instead of failing.
		if (value->is_number_unsigned())
		{
			std::uint64_t const v = value->get<std::uint64_t>();
			if (v <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
			{
				dest = static_cast<std::int64_t>(v);
				return true;
			}
			dest = default_value;
			return false;
		}
		if (value->is_number_integer())
		{
			dest = value->get<std::int64_t>();
			return true;
		}
		dest = default_value;
		return false;
	}

	inline bool TryGetJsonUInt(nlohmann::json const &data, const char *key,
		std::uint64_t &dest, std::uint64_t default_value = 0)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr)
		{
			dest = default_value;
			return false;
		}
		if (value->is_number_unsigned())
		{
			dest = value->get<std::uint64_t>();
			return true;
		}
		if (value->is_number_integer())
		{
			std::int64_t const v = value->get<std::int64_t>();
			if (v >= 0)
			{
				dest = static_cast<std::uint64_t>(v);
				return true;
			}
		}
		dest = default_value;
		return false;
	}

	inline bool TryGetJsonDouble(nlohmann::json const &data, const char *key,
		double &dest, double default_value = 0.0)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr || !value->is_number())
		{
			dest = default_value;
			return false;
		}
		dest = value->get<double>();
		return true;
	}

	// dest receives a copy of the array/object (empty when absent/wrong type).
	inline bool TryGetJsonArray(nlohmann::json const &data, const char *key,
		nlohmann::json &dest)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr || !value->is_array())
		{
			dest = nlohmann::json::array();
			return false;
		}
		dest = *value;
		return true;
	}

	inline bool TryGetJsonObject(nlohmann::json const &data, const char *key,
		nlohmann::json &dest)
	{
		nlohmann::json const *value = FindJsonValue(data, key);
		if (value == nullptr || !value->is_object())
		{
			dest = nlohmann::json::object();
			return false;
		}
		dest = *value;
		return true;
	}

	// Value-returning convenience forms.
	inline std::string GetJsonString(nlohmann::json const &data, const char *key,
		std::string const &default_value = std::string())
	{
		std::string dest;
		TryGetJsonString(data, key, dest, default_value);
		return dest;
	}

	inline bool GetJsonBool(nlohmann::json const &data, const char *key,
		bool default_value = false)
	{
		bool dest = default_value;
		TryGetJsonBool(data, key, dest, default_value);
		return dest;
	}

	inline std::int64_t GetJsonInt(nlohmann::json const &data, const char *key,
		std::int64_t default_value = 0)
	{
		std::int64_t dest = default_value;
		TryGetJsonInt(data, key, dest, default_value);
		return dest;
	}

	inline std::uint64_t GetJsonUInt(nlohmann::json const &data, const char *key,
		std::uint64_t default_value = 0)
	{
		std::uint64_t dest = default_value;
		TryGetJsonUInt(data, key, dest, default_value);
		return dest;
	}

	inline double GetJsonDouble(nlohmann::json const &data, const char *key,
		double default_value = 0.0)
	{
		double dest = default_value;
		TryGetJsonDouble(data, key, dest, default_value);
		return dest;
	}


	// ------------------------------------------------------------------
	// Snowflakes: parse without throwing (std::stoull on a missing/empty
	// field is audit-threading #8). Digits only, no sign, no whitespace,
	// overflow-checked. dest is left untouched on failure.
	// ------------------------------------------------------------------
	inline bool ParseSnowflake(std::string const &text, std::uint64_t &dest)
	{
		if (text.empty() || text.size() > 20)
			return false;
		std::uint64_t value = 0;
		for (char const c : text)
		{
			if (c < '0' || c > '9')
				return false;
			std::uint64_t const digit = static_cast<std::uint64_t>(c - '0');
			if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
				return false;
			value = value * 10 + digit;
		}
		dest = value;
		return true;
	}

	inline bool ParseSnowflake(const char *text, std::uint64_t &dest)
	{
		return text != nullptr && ParseSnowflake(std::string(text), dest);
	}

	// A syntactically valid, non-zero snowflake. Deliberately not length-
	// checked to 17-19: old/test ids may be shorter.
	inline bool IsValidSnowflake(std::string const &text)
	{
		std::uint64_t value = 0;
		return ParseSnowflake(text, value) && value != 0;
	}

	inline std::string SnowflakeToString(std::uint64_t value)
	{
		return std::to_string(value);
	}

	// JSON field holding a snowflake string -> uint64 (false when absent).
	// dest is left untouched on failure.
	inline bool TryGetJsonSnowflake(nlohmann::json const &data, const char *key,
		std::uint64_t &dest)
	{
		std::string text;
		if (!TryGetJsonString(data, key, text))
			return false;
		return ParseSnowflake(text, dest);
	}


	// ------------------------------------------------------------------
	// URL encoding for a single path segment / query value
	// (audit-network R-3: ids from Pawn must not inject '/', '?' or CRLF
	// into a request target). Unreserved characters pass through, every
	// other byte becomes %XX. Space becomes %20, never '+'.
	// ------------------------------------------------------------------
	inline std::string UrlEncodePathSegment(std::string const &segment)
	{
		static const char hex[] = "0123456789ABCDEF";
		std::string out;
		out.reserve(segment.size());
		for (unsigned char const c : segment)
		{
			bool const unreserved =
				(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				(c >= '0' && c <= '9') ||
				c == '-' || c == '.' || c == '_' || c == '~';
			if (unreserved)
			{
				out.push_back(static_cast<char>(c));
			}
			else
			{
				out.push_back('%');
				out.push_back(hex[c >> 4]);
				out.push_back(hex[c & 0x0F]);
			}
		}
		return out;
	}

	inline std::string UrlEncodeQueryValue(std::string const &value)
	{
		return UrlEncodePathSegment(value);
	}


	// ------------------------------------------------------------------
	// Backoff / rate-limit timing.
	// ------------------------------------------------------------------

	// Deterministic exponential backoff: base, 2*base, 4*base, ... capped.
	// attempt starts at 0. Overflow-safe for any attempt count.
	inline std::int64_t ComputeBackoffMs(unsigned int attempt,
		std::int64_t base_ms = 1000, std::int64_t cap_ms = 60000)
	{
		if (base_ms < 0)
			base_ms = 0;
		if (cap_ms < base_ms)
			cap_ms = base_ms;
		std::int64_t delay = base_ms;
		for (unsigned int i = 0; i < attempt && delay < cap_ms; ++i)
		{
			if (delay > cap_ms / 2)
				return cap_ms;
			delay *= 2;
		}
		return std::min(delay, cap_ms);
	}

	// Full-jitter backoff: uniform in [0, ComputeBackoffMs(...)]. Use for
	// gateway reconnect / 429 / 5xx retries so many clients do not retry in
	// lockstep (audit-network T-5, S-4).
	inline std::int64_t FullJitterBackoffMs(unsigned int attempt,
		std::int64_t base_ms = 1000, std::int64_t cap_ms = 60000)
	{
		std::int64_t const ceiling = ComputeBackoffMs(attempt, base_ms, cap_ms);
		if (ceiling <= 0)
			return 0;
		thread_local std::mt19937_64 rng(
			static_cast<std::uint64_t>(std::random_device{}()) ^
			static_cast<std::uint64_t>(
				std::chrono::steady_clock::now().time_since_epoch().count()));
		std::uniform_int_distribution<std::int64_t> dist(0, ceiling);
		return dist(rng);
	}

	// Discord retry_after / X-RateLimit-Reset-After are fractional seconds
	// (0.5 means 500 ms, not 5 ms -- audit-network T-2c). Clamped to
	// [0, cap_ms]; non-finite input yields 0.
	inline std::int64_t RetryAfterSecondsToMs(double seconds,
		std::int64_t cap_ms = 60000)
	{
		if (!std::isfinite(seconds) || seconds <= 0.0)
			return 0;
		double const ms = seconds * 1000.0;
		if (ms >= static_cast<double>(cap_ms))
			return cap_ms;
		return static_cast<std::int64_t>(ms + 0.5);
	}


	// ------------------------------------------------------------------
	// Log hygiene: secret redaction + truncation.
	// ------------------------------------------------------------------

	// Mask bot tokens / bearer credentials in a string about to be logged.
	// Recognises "Bot <token>", "Bearer <token>", "Authorization: ...",
	// "token=<value>", "\"token\": \"<value>\"" (case-insensitive keyword).
	// A value is masked when it is at least 10 token characters long, so
	// ordinary prose ("the bot said hello") is left alone.
	inline std::string RedactSecrets(std::string const &input)
	{
		auto is_token_char = [](char c) {
			return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				(c >= '0' && c <= '9') ||
				c == '.' || c == '_' || c == '-' || c == '+' || c == '/' || c == '=';
		};
		auto lower = [](char c) {
			return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
		};
		// Keywords after which a credential value follows. The separator
		// run (spaces, ':', '=', '"') between keyword and value is skipped.
		static const char *const keywords[] = {
			"authorization", "bearer", "token", "bot"
		};

		std::string out;
		out.reserve(input.size());
		std::size_t i = 0;
		while (i < input.size())
		{
			std::size_t keyword_len = 0;
			for (const char *keyword : keywords)
			{
				std::size_t const len = std::char_traits<char>::length(keyword);
				if (i + len > input.size())
					continue;
				bool match = true;
				for (std::size_t k = 0; k < len; ++k)
				{
					if (lower(input[i + k]) != keyword[k])
					{
						match = false;
						break;
					}
				}
				// Require a word boundary before the keyword so e.g.
				// "robot" does not trigger the "bot" rule.
				if (match && i > 0)
				{
					char const prev = input[i - 1];
					if ((prev >= 'A' && prev <= 'Z') ||
						(prev >= 'a' && prev <= 'z') ||
						(prev >= '0' && prev <= '9') || prev == '_')
						match = false;
				}
				if (match)
				{
					keyword_len = len;
					break;
				}
			}
			if (keyword_len == 0)
			{
				out.push_back(input[i]);
				++i;
				continue;
			}

			std::size_t j = i + keyword_len;
			// Skip separators between keyword and value.
			while (j < input.size() &&
				(input[j] == ' ' || input[j] == '\t' || input[j] == ':' ||
				 input[j] == '=' || input[j] == '"' || input[j] == '\''))
				++j;
			// "Authorization: Bot <token>" / "Authorization: Bearer <token>":
			// the scheme word itself is not the secret; step over it so the
			// real token after it gets masked.
			for (const char *scheme : { "bearer", "bot" })
			{
				std::size_t const len = std::char_traits<char>::length(scheme);
				if (j + len < input.size())
				{
					bool match = true;
					for (std::size_t k = 0; k < len; ++k)
					{
						if (lower(input[j + k]) != scheme[k])
						{
							match = false;
							break;
						}
					}
					if (match && (input[j + len] == ' ' || input[j + len] == '\t'))
					{
						j += len;
						while (j < input.size() &&
							(input[j] == ' ' || input[j] == '\t'))
							++j;
						break;
					}
				}
			}
			std::size_t value_end = j;
			while (value_end < input.size() && is_token_char(input[value_end]))
				++value_end;

			if (value_end - j >= 10)
			{
				out.append(input, i, j - i);
				out += "***";
				i = value_end;
			}
			else
			{
				out.push_back(input[i]);
				++i;
			}
		}
		return out;
	}

	// Cap a string for logging so a giant payload cannot flood the log
	// (audit-threading #16: cut dump() output). The note states how much
	// was dropped.
	inline std::string TruncateForLog(std::string const &input,
		std::size_t max_length = 512)
	{
		if (input.size() <= max_length)
			return input;
		std::string out = input.substr(0, max_length);
		out += "...(truncated ";
		out += std::to_string(input.size() - max_length);
		out += " chars)";
		return out;
	}

	// dump() + redact + truncate, never throws. Intended for error logs
	// that today pass data.dump() as a log argument; callers should still
	// guard with Logger::IsLogLevelEnabled so the dump is not built at all
	// when the level is off.
	inline std::string DumpJsonForLog(nlohmann::json const &data,
		std::size_t max_length = 512)
	{
		std::string dumped;
		if (!TryDumpJson(data, dumped))
			return std::string("<json dump failed>");
		return TruncateForLog(RedactSecrets(dumped), max_length);
	}
}
