// Host-side unit tests for the header-only helpers in src/utils.hpp,
// src/misc.hpp and src/types.hpp.
//
// These headers are deliberately free of plugin/network dependencies:
//   utils.hpp  -> <json.hpp> (libs/json, single header) + stdlib only
//   misc.hpp   -> stdlib only
//   types.hpp  -> src/sdk.hpp -> libs/sdk/amx headers (needs -DLINUX on
//                 Linux so amx.h takes its <stdint.h> path; cell stays
//                 32-bit even in this 64-bit host build)
//
// No Logger/fmt/Boost/OpenSSL is linked. The test binary is a plain
// 64-bit host executable (the 32-bit plugin .so cannot run on the dev
// VM), so this proves helper logic only -- not plugin behaviour.
// Run via tests/run-tests.sh. Exit code is nonzero when any check fails.

#include "utils.hpp"
#include "misc.hpp"
#include "types.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

namespace
{

int g_checks = 0;
int g_failures = 0;

void Report(bool ok, const char *expr, const char *file, int line)
{
	++g_checks;
	if (!ok)
	{
		++g_failures;
		std::cerr << "FAIL " << file << ":" << line << ": " << expr << "\n";
	}
}

void Section(const char *name)
{
	std::cout << "[test] " << name << "\n";
}

bool Contains(std::string const &haystack, std::string const &needle)
{
	return haystack.find(needle) != std::string::npos;
}

// A fake, structurally token-shaped credential. Never a real token.
const char *const kFakeToken =
	"MTIzNDU2Nzg5MDEyMzQ1Njc4OTA.Gabcde.fakefakefakefakefakefake";

} // namespace

#define CHECK(expr) Report(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(a, b) \
	Report((a) == (b), #a " == " #b, __FILE__, __LINE__)

namespace
{

void TestParseSnowflake()
{
	Section("ParseSnowflake / IsValidSnowflake");
	std::uint64_t dest = 777;

	CHECK(utils::ParseSnowflake("123456789012345678", dest));
	CHECK_EQ(dest, 123456789012345678ULL);

	CHECK(utils::ParseSnowflake("0", dest));
	CHECK_EQ(dest, 0ULL);
	CHECK(!utils::IsValidSnowflake("0")); // parses, but zero is not valid
	CHECK(utils::IsValidSnowflake("1"));
	CHECK(utils::IsValidSnowflake("123456789012345678"));

	// Largest uint64 fits exactly; one past it must fail, not wrap.
	CHECK(utils::ParseSnowflake("18446744073709551615", dest));
	CHECK_EQ(dest, std::numeric_limits<std::uint64_t>::max());
	dest = 4242;
	CHECK(!utils::ParseSnowflake("18446744073709551616", dest));
	CHECK_EQ(dest, 4242ULL); // untouched on failure
	CHECK(!utils::ParseSnowflake("99999999999999999999", dest)); // 20 digits, > max
	CHECK(!utils::ParseSnowflake("123456789012345678901", dest)); // 21 digits
	CHECK_EQ(dest, 4242ULL);

	// Malformed inputs: empty, sign, whitespace, decimal point, letters.
	const char *const bad[] = {
		"", "+123", "-123", " 123", "123 ", "12 3", "12.3", "12a",
		"a12", "0x123", "1e5", "\t123", "123\n",
	};
	for (const char *text : bad)
	{
		dest = 99;
		CHECK(!utils::ParseSnowflake(text, dest));
		CHECK_EQ(dest, 99ULL);
		CHECK(!utils::IsValidSnowflake(text));
	}

	// const char* overload, including nullptr.
	dest = 5;
	CHECK(!utils::ParseSnowflake(nullptr, dest));
	CHECK_EQ(dest, 5ULL);
	CHECK(utils::ParseSnowflake("42", dest));
	CHECK_EQ(dest, 42ULL);

	// Leading zeros are accepted by the current implementation.
	CHECK(utils::ParseSnowflake("000123", dest));
	CHECK_EQ(dest, 123ULL);

	CHECK_EQ(utils::SnowflakeToString(123456789012345678ULL),
		std::string("123456789012345678"));
	CHECK_EQ(utils::SnowflakeToString(0), std::string("0"));
}

void TestTryGetJson()
{
	Section("TryGetJson* strict typing");
	using nlohmann::json;
	json const data = utils::ParseJsonSafe(
		"{\"s\":\"hello\",\"b\":true,\"i\":-7,\"u\":18446744073709551615,"
		"\"f\":1.5,\"n\":null,\"arr\":[1,2],\"obj\":{\"x\":1},"
		"\"snow\":\"123456789012345678\",\"snow_num\":123}");

	std::string s = "preset";
	CHECK(utils::TryGetJsonString(data, "s", s));
	CHECK_EQ(s, std::string("hello"));
	// Wrong type / missing / null: false + default, never coerced.
	CHECK(!utils::TryGetJsonString(data, "i", s, "dflt"));
	CHECK_EQ(s, std::string("dflt"));
	CHECK(!utils::TryGetJsonString(data, "n", s, "dflt"));
	CHECK(!utils::TryGetJsonString(data, "missing", s, "dflt"));
	CHECK(!utils::TryGetJsonString(json::array(), "s", s, "dflt"));
	CHECK(!utils::TryGetJsonString(json("x"), "s", s, "dflt"));

	bool b = false;
	CHECK(utils::TryGetJsonBool(data, "b", b));
	CHECK(b);
	CHECK(!utils::TryGetJsonBool(data, "i", b, true)); // 1/-7 is not a bool
	CHECK(b); // default applied
	CHECK(!utils::TryGetJsonBool(data, "s", b, false));
	CHECK(!b);

	std::int64_t i = 0;
	CHECK(utils::TryGetJsonInt(data, "i", i));
	CHECK_EQ(i, -7);
	CHECK(!utils::TryGetJsonInt(data, "f", i, 33)); // 1.5 is not an int
	CHECK_EQ(i, 33);
	CHECK(!utils::TryGetJsonInt(data, "s", i, 33));
	CHECK(!utils::TryGetJsonInt(data, "b", i, 33));
	// uint64 above INT64_MAX must fail instead of wrapping negative.
	CHECK(!utils::TryGetJsonInt(data, "u", i, 33));
	CHECK_EQ(i, 33);
	CHECK(!utils::TryGetJsonInt(data, "missing", i, 33));

	std::uint64_t u = 0;
	CHECK(utils::TryGetJsonUInt(data, "u", u));
	CHECK_EQ(u, std::numeric_limits<std::uint64_t>::max());
	CHECK(!utils::TryGetJsonUInt(data, "i", u, 9)); // negative
	CHECK_EQ(u, 9ULL);
	CHECK(!utils::TryGetJsonUInt(data, "f", u, 9));
	CHECK(utils::TryGetJsonUInt(utils::ParseJsonSafe("{\"v\":5}"), "v", u));
	CHECK_EQ(u, 5ULL);

	double d = 0.0;
	CHECK(utils::TryGetJsonDouble(data, "f", d));
	CHECK(d == 1.5);
	CHECK(utils::TryGetJsonDouble(data, "i", d)); // int is a number
	CHECK(d == -7.0);
	CHECK(!utils::TryGetJsonDouble(data, "s", d, 2.5));
	CHECK(d == 2.5);
	CHECK(!utils::TryGetJsonDouble(data, "b", d, 2.5));

	json arr;
	CHECK(utils::TryGetJsonArray(data, "arr", arr));
	CHECK(arr.is_array() && arr.size() == 2);
	CHECK(!utils::TryGetJsonArray(data, "obj", arr));
	CHECK(arr.is_array() && arr.empty());
	CHECK(!utils::TryGetJsonArray(data, "missing", arr));
	CHECK(arr.is_array() && arr.empty());

	json obj;
	CHECK(utils::TryGetJsonObject(data, "obj", obj));
	// nlohmann 3.5.0 (libs/json) has no contains(); use find().
	CHECK(obj.is_object() && obj.find("x") != obj.end());
	CHECK(!utils::TryGetJsonObject(data, "arr", obj));
	CHECK(obj.is_object() && obj.empty());

	// Snowflake field: string form only, dest untouched on failure.
	std::uint64_t snow = 111;
	CHECK(utils::TryGetJsonSnowflake(data, "snow", snow));
	CHECK_EQ(snow, 123456789012345678ULL);
	snow = 111;
	CHECK(!utils::TryGetJsonSnowflake(data, "snow_num", snow));
	CHECK_EQ(snow, 111ULL);
	CHECK(!utils::TryGetJsonSnowflake(data, "missing", snow));
	CHECK_EQ(snow, 111ULL);

	// Value-returning convenience forms fall back to the default.
	CHECK_EQ(utils::GetJsonString(data, "s"), std::string("hello"));
	CHECK_EQ(utils::GetJsonString(data, "i", "x"), std::string("x"));
	CHECK(utils::GetJsonBool(data, "b"));
	CHECK(!utils::GetJsonBool(data, "i"));
	CHECK_EQ(utils::GetJsonInt(data, "i"), -7);
	CHECK_EQ(utils::GetJsonInt(data, "f", 4), 4);
	CHECK_EQ(utils::GetJsonUInt(data, "u"),
		std::numeric_limits<std::uint64_t>::max());
	CHECK(utils::GetJsonDouble(data, "f") == 1.5);
	CHECK(utils::GetJsonDouble(data, "s", 9.5) == 9.5);

	// Generic TryGetJsonValue: exception becomes false, dest untouched.
	std::string gs = "keep";
	CHECK(!utils::TryGetJsonValue(data["i"], gs));
	CHECK_EQ(gs, std::string("keep"));
	CHECK(utils::TryGetJsonValue(data, gs, "s"));
	CHECK_EQ(gs, std::string("hello"));
	int nested = 0;
	CHECK(utils::TryGetJsonValue(data, nested, "obj", "x"));
	CHECK_EQ(nested, 1);
	CHECK(!utils::TryGetJsonValue(data, nested, "obj", "missing"));
	CHECK(!utils::TryGetJsonValue(data, nested, "arr", "x"));

	// IsValidJson type checks (incl. the string-or-null two-type form).
	CHECK(utils::IsValidJson(data, "s", json::value_t::string));
	CHECK(!utils::IsValidJson(data, "s", json::value_t::number_integer));
	CHECK(!utils::IsValidJson(data, "missing", json::value_t::string));
	CHECK(utils::IsValidJson(data, "n",
		json::value_t::string, json::value_t::null));
	CHECK(utils::IsValidJson(data, "s",
		json::value_t::string, json::value_t::null));
	CHECK(!utils::IsValidJson(data, "i",
		json::value_t::string, json::value_t::null));
	// nlohmann parses non-negative integers as number_unsigned, so
	// obj.x (=1) is unsigned while i (=-7) is number_integer. Callers
	// validating Discord integer fields must accept both (TryGetJsonInt
	// already does).
	CHECK(utils::IsValidJson(data, "obj", "x", json::value_t::number_unsigned));
	CHECK(utils::IsValidJson(data, "i", json::value_t::number_integer));
	CHECK(!utils::IsValidJson(data, "arr", "x", json::value_t::number_unsigned));
}

void TestParseJsonSafe()
{
	Section("ParseJsonSafe");
	CHECK(utils::ParseJsonSafe("{\"a\":1}").is_object());
	CHECK(utils::ParseJsonSafe("[1,2]").is_array());
	CHECK(utils::ParseJsonSafe("null").is_null());
	CHECK(utils::ParseJsonSafe("\"text\"").is_string());

	const char *const malformed[] = {
		"", "{", "[1,", "not json", "{\"a\":}", "{'a':1}",
		"{\"a\":1", "tru", "\x01\x02",
	};
	for (const char *text : malformed)
		CHECK(utils::ParseJsonSafe(text).is_discarded());

	// TryDumpJson round-trip.
	std::string dumped;
	CHECK(utils::TryDumpJson(utils::ParseJsonSafe("{\"a\":1}"), dumped));
	CHECK_EQ(dumped, std::string("{\"a\":1}"));
}

void TestUrlEncode()
{
	Section("UrlEncodePathSegment / UrlEncodeQueryValue");
	// Unreserved set passes through untouched.
	CHECK_EQ(utils::UrlEncodePathSegment("Az09-._~"),
		std::string("Az09-._~"));
	CHECK_EQ(utils::UrlEncodePathSegment(""), std::string(""));
	// Space is %20, never '+'.
	CHECK_EQ(utils::UrlEncodePathSegment("a b"), std::string("a%20b"));
	// Path/query injection characters are all encoded.
	CHECK_EQ(utils::UrlEncodePathSegment("a/b?c#d&e=f+g%h"),
		std::string("a%2Fb%3Fc%23d%26e%3Df%2Bg%25h"));
	CHECK_EQ(utils::UrlEncodePathSegment("x\r\ny"),
		std::string("x%0D%0Ay"));
	CHECK_EQ(utils::UrlEncodePathSegment("\"'<>\\^`{|}"),
		std::string("%22%27%3C%3E%5C%5E%60%7B%7C%7D"));
	// Non-ASCII bytes are encoded per byte (UTF-8 for U+00E9 = C3 A9).
	CHECK_EQ(utils::UrlEncodePathSegment("\xC3\xA9"),
		std::string("%C3%A9"));
	CHECK_EQ(utils::UrlEncodeQueryValue("a+b c"),
		std::string("a%2Bb%20c"));
}

void TestBackoff()
{
	Section("ComputeBackoffMs / FullJitterBackoffMs / RetryAfterSecondsToMs");
	CHECK_EQ(utils::ComputeBackoffMs(0), 1000);
	CHECK_EQ(utils::ComputeBackoffMs(1), 2000);
	CHECK_EQ(utils::ComputeBackoffMs(2), 4000);
	CHECK_EQ(utils::ComputeBackoffMs(5), 32000);
	CHECK_EQ(utils::ComputeBackoffMs(6), 60000); // capped
	CHECK_EQ(utils::ComputeBackoffMs(1000), 60000); // no overflow
	CHECK_EQ(utils::ComputeBackoffMs(3, 500, 10000), 4000);
	CHECK_EQ(utils::ComputeBackoffMs(0, 5000, 1000), 5000); // cap raised to base
	CHECK_EQ(utils::ComputeBackoffMs(2, -100, 60000), 0); // negative base -> 0

	// Full jitter: always within [0, ceiling]. Sampled, not exact.
	for (int n = 0; n < 2000; ++n)
	{
		std::int64_t const v0 = utils::FullJitterBackoffMs(0);
		CHECK(v0 >= 0 && v0 <= 1000);
		std::int64_t const v3 = utils::FullJitterBackoffMs(3);
		CHECK(v3 >= 0 && v3 <= 8000);
		std::int64_t const vbig = utils::FullJitterBackoffMs(100);
		CHECK(vbig >= 0 && vbig <= 60000);
	}
	CHECK_EQ(utils::FullJitterBackoffMs(0, 0, 0), 0);

	// retry_after is fractional seconds: 0.5 -> 500 ms (audit T-2c).
	CHECK_EQ(utils::RetryAfterSecondsToMs(0.5), 500);
	CHECK_EQ(utils::RetryAfterSecondsToMs(1.0), 1000);
	CHECK_EQ(utils::RetryAfterSecondsToMs(2.25), 2250);
	CHECK_EQ(utils::RetryAfterSecondsToMs(0.0), 0);
	CHECK_EQ(utils::RetryAfterSecondsToMs(-1.5), 0);
	CHECK_EQ(utils::RetryAfterSecondsToMs(0.0004), 0);
	CHECK_EQ(utils::RetryAfterSecondsToMs(0.0005), 1); // rounds to nearest ms
	CHECK_EQ(utils::RetryAfterSecondsToMs(3600.0), 60000); // default cap
	CHECK_EQ(utils::RetryAfterSecondsToMs(3600.0, 5000), 5000); // custom cap
	CHECK_EQ(utils::RetryAfterSecondsToMs(
		std::numeric_limits<double>::quiet_NaN()), 0);
	CHECK_EQ(utils::RetryAfterSecondsToMs(
		std::numeric_limits<double>::infinity()), 0);
}

void TestRedactAndDump()
{
	Section("RedactSecrets / TruncateForLog / DumpJsonForLog");
	std::string const token = kFakeToken;

	std::string const bot = utils::RedactSecrets("Bot " + token);
	CHECK(!Contains(bot, token));
	CHECK(Contains(bot, "***"));

	std::string const bearer = utils::RedactSecrets("Bearer " + token);
	CHECK(!Contains(bearer, token));

	std::string const auth =
		utils::RedactSecrets("Authorization: Bot " + token);
	CHECK(!Contains(auth, token));
	CHECK(Contains(auth, "Authorization: Bot ***"));

	std::string const json_token =
		utils::RedactSecrets("{\"token\": \"" + token + "\"}");
	CHECK(!Contains(json_token, token));

	std::string const kv = utils::RedactSecrets("token=" + token + " next");
	CHECK(!Contains(kv, token));
	CHECK(Contains(kv, "next"));

	// Case-insensitive keyword.
	CHECK(!Contains(utils::RedactSecrets("BOT " + token), token));

	// Ordinary prose and short values are left alone; "robot" must not
	// trigger the "bot" rule (word boundary).
	CHECK_EQ(utils::RedactSecrets("the bot said hello world today"),
		std::string("the bot said hello world today"));
	CHECK_EQ(utils::RedactSecrets("robot " + token),
		"robot " + token);
	CHECK_EQ(utils::RedactSecrets(""), std::string(""));
	CHECK_EQ(utils::RedactSecrets("no secrets here"),
		std::string("no secrets here"));

	// Truncation: exact boundary untouched, overlong gets a note.
	CHECK_EQ(utils::TruncateForLog("abc", 3), std::string("abc"));
	std::string const cut = utils::TruncateForLog(std::string(600, 'x'), 512);
	CHECK(cut.size() > 512);
	CHECK(Contains(cut, "...(truncated 88 chars)"));
	CHECK_EQ(cut.substr(0, 512), std::string(512, 'x'));

	// DumpJsonForLog redacts and truncates, never throws.
	nlohmann::json const payload = utils::ParseJsonSafe(
		"{\"token\":\"" + token + "\",\"pad\":\"" +
		std::string(600, 'y') + "\"}");
	std::string const logged = utils::DumpJsonForLog(payload, 128);
	CHECK(!Contains(logged, token));
	CHECK(Contains(logged, "truncated"));

	std::string const small =
		utils::DumpJsonForLog(utils::ParseJsonSafe("{\"a\":1}"));
	CHECK_EQ(small, std::string("{\"a\":1}"));
}

void TestMisc()
{
	Section("misc.hpp ConvertStrToData / ConvertDataToStr");
	int i = 77;
	CHECK(ConvertStrToData("42", i));
	CHECK_EQ(i, 42);
	CHECK(ConvertStrToData("-42", i));
	CHECK_EQ(i, -42);
	// Whole string must be consumed; dest untouched on failure.
	const char *const bad_int[] = {
		"", "12x", "1.5", " 12", "12 ", "0x10", "abc", "+", "-",
		"9999999999999999999999",
	};
	for (const char *text : bad_int)
	{
		i = 77;
		CHECK(!ConvertStrToData(text, i));
		CHECK_EQ(i, 77);
	}
	CHECK(!ConvertStrToData(nullptr, i));

	std::int8_t small = 0;
	CHECK(ConvertStrToData("127", small));
	CHECK(!ConvertStrToData("128", small)); // range-checked against T

	unsigned int u = 0;
	CHECK(ConvertStrToData("42", u));
	CHECK(!ConvertStrToData("-1", u)); // must not wrap via strtoull

	double d = 0.0;
	CHECK(ConvertStrToData("1.5", d));
	CHECK(d == 1.5);
	CHECK(ConvertStrToData("-0.25", d));
	CHECK(d == -0.25);
	const char *const bad_double[] = {
		"inf", "-inf", "nan", "0x1p3", "1.5x", "", " 1.5",
	};
	for (const char *text : bad_double)
		CHECK(!ConvertStrToData(text, d));

	bool b = false;
	CHECK(ConvertStrToData("true", b) && b);
	CHECK(ConvertStrToData("1", b) && b);
	CHECK(ConvertStrToData("false", b) && !b);
	CHECK(ConvertStrToData("0", b) && !b);
	CHECK(!ConvertStrToData("yes", b));
	CHECK(!ConvertStrToData("TRUE", b));

	// ConvertDataToStr appends (preserved Karma behaviour).
	std::string out = "n=";
	CHECK(ConvertDataToStr(42, out));
	CHECK_EQ(out, std::string("n=42"));
	out.clear();
	CHECK(ConvertDataToStr(-42, out));
	CHECK_EQ(out, std::string("-42"));
	out.clear();
	CHECK(ConvertDataToStr(std::numeric_limits<std::int64_t>::min(), out));
	CHECK_EQ(out, std::string("-9223372036854775808"));
	out.clear();
	CHECK((ConvertDataToStr<unsigned int, 16U>(255u, out)));
	CHECK_EQ(out, std::string("ff"));
	out.clear();
	CHECK(ConvertDataToStr(true, out));
	CHECK_EQ(out, std::string("true"));
}

void TestTypes()
{
	Section("types.hpp enums / ids");
	CHECK_EQ(sizeof(cell), 4u); // Pawn cell stays 32-bit on a 64-bit host
	CHECK_EQ(INVALID_SNOWFLAKE_VALUE, 0ULL);
	CHECK_EQ(INVALID_GUILD_ID, 0);
	CHECK_EQ(INVALID_USER_ID, 0);
	CHECK_EQ(INVALID_CHANNEL_ID, 0);
	CHECK_EQ(INVALID_MESSAGE_ID, 0);

	CHECK_EQ(static_cast<unsigned int>(DiscordChannelType::GUILD_TEXT), 0u);
	CHECK_EQ(static_cast<unsigned int>(DiscordChannelType::GUILD_ANNOUNCEMENT), 5u);
	CHECK_EQ(static_cast<unsigned int>(DiscordChannelType::ANNOUNCEMENT_THREAD), 10u);
	CHECK_EQ(static_cast<unsigned int>(DiscordChannelType::GUILD_MEDIA), 16u);
	CHECK(IsThreadChannelType(DiscordChannelType::PUBLIC_THREAD));
	CHECK(IsThreadChannelType(DiscordChannelType::PRIVATE_THREAD));
	CHECK(!IsThreadChannelType(DiscordChannelType::GUILD_TEXT));
	CHECK(IsKnownChannelType(0));
	CHECK(IsKnownChannelType(16));
	CHECK(!IsKnownChannelType(7)); // unassigned upstream
	CHECK(!IsKnownChannelType(8));
	CHECK(!IsKnownChannelType(9));
	CHECK(!IsKnownChannelType(17));

	CHECK_EQ(static_cast<int>(DiscordCommandOptionType::OPTION_SUB_COMMAND), 1);
	CHECK_EQ(static_cast<int>(DiscordCommandOptionType::OPTION_ATTACHMENT), 11);
	CHECK(IsKnownCommandOptionType(1));
	CHECK(IsKnownCommandOptionType(11));
	CHECK(!IsKnownCommandOptionType(0));
	CHECK(!IsKnownCommandOptionType(12));
}

} // namespace

int main()
{
	TestParseSnowflake();
	TestTryGetJson();
	TestParseJsonSafe();
	TestUrlEncode();
	TestBackoff();
	TestRedactAndDump();
	TestMisc();
	TestTypes();

	std::cout << "[test] " << (g_checks - g_failures) << "/" << g_checks
		<< " checks passed";
	if (g_failures != 0)
		std::cout << " (" << g_failures << " FAILED)";
	std::cout << "\n";
	return g_failures == 0 ? 0 : 1;
}
