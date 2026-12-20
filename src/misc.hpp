#pragma once

// String <-> number conversion without Boost.Spirit (audit-threading #18:
// Qi/Karma cost a large amount of compile time in the two TUs that include
// this header -- Http.cpp and natives.cpp -- for two integer parses).
//
// Semantics, tightened relative to the Spirit version and relied on by the
// rate-limit parser:
//  * the whole string must be consumed ("12x" and "1.5" for an integer
//    target now fail instead of silently yielding 12 / 1),
//  * dest is left untouched on failure (callers ignored the return value
//    and read an uninitialised variable -- audit-network T-2c),
//  * no leading whitespace, no hex, no inf/nan, range-checked against T.
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>


namespace misc_detail
{
	inline bool HasCleanStart(const std::string &src)
	{
		return !src.empty() &&
			src[0] != ' ' && src[0] != '\t' && src[0] != '\n' &&
			src[0] != '\r' && src[0] != '\f' && src[0] != '\v';
	}

	template<typename T>
	typename std::enable_if<std::is_integral<T>::value && std::is_signed<T>::value, bool>::type
	ConvertStrToDataImpl(const std::string &src, T &dest)
	{
		if (!HasCleanStart(src))
			return false;
		errno = 0;
		char *end = nullptr;
		long long const value = std::strtoll(src.c_str(), &end, 10);
		if (errno == ERANGE || end == src.c_str() || *end != '\0')
			return false;
		if (value < static_cast<long long>(std::numeric_limits<T>::min()) ||
			value > static_cast<long long>(std::numeric_limits<T>::max()))
			return false;
		dest = static_cast<T>(value);
		return true;
	}

	template<typename T>
	typename std::enable_if<std::is_integral<T>::value && !std::is_signed<T>::value, bool>::type
	ConvertStrToDataImpl(const std::string &src, T &dest)
	{
		// strtoull would silently wrap "-1" to a huge value; reject signs
		// other than a leading '+'.
		if (!HasCleanStart(src) || src[0] == '-')
			return false;
		errno = 0;
		char *end = nullptr;
		unsigned long long const value = std::strtoull(src.c_str(), &end, 10);
		if (errno == ERANGE || end == src.c_str() || *end != '\0')
			return false;
		if (value > static_cast<unsigned long long>(std::numeric_limits<T>::max()))
			return false;
		dest = static_cast<T>(value);
		return true;
	}

	template<typename T>
	typename std::enable_if<std::is_floating_point<T>::value, bool>::type
	ConvertStrToDataImpl(const std::string &src, T &dest)
	{
		if (!HasCleanStart(src))
			return false;
		// Reject hex floats ("0x1p3") that strtod would otherwise accept.
		std::size_t pos = (src[0] == '+' || src[0] == '-') ? 1 : 0;
		if (src.size() > pos + 1 && src[pos] == '0' &&
			(src[pos + 1] == 'x' || src[pos + 1] == 'X'))
			return false;
		errno = 0;
		char *end = nullptr;
		double const value = std::strtod(src.c_str(), &end);
		if (errno == ERANGE || end == src.c_str() || *end != '\0' ||
			!std::isfinite(value))
			return false;
		if (value < -static_cast<double>(std::numeric_limits<T>::max()) ||
			value > static_cast<double>(std::numeric_limits<T>::max()))
			return false;
		dest = static_cast<T>(value);
		return true;
	}
}


template<typename T>
bool ConvertStrToData(const std::string &src, T &dest)
{
	return misc_detail::ConvertStrToDataImpl<T>(src, dest);
}

template<typename T>
bool ConvertStrToData(const char *src, T &dest)
{
	return src != nullptr && ConvertStrToData(std::string(src), dest);
}

template<> //bool specialization
inline bool ConvertStrToData(const std::string &src, bool &dest)
{
	if (src == "true" || src == "1")
	{
		dest = true;
		return true;
	}
	if (src == "false" || src == "0")
	{
		dest = false;
		return true;
	}
	return false;
}


// Appends to dest (the Karma version appended via back_inserter; that
// behaviour is preserved so existing callers do not change meaning).
template<typename T, unsigned int B = 10U>
bool ConvertDataToStr(T src, std::string &dest)
{
	static_assert(B >= 2 && B <= 36, "ConvertDataToStr base out of range");
	if (std::is_floating_point<T>::value)
	{
		// Base is meaningless for floating point; the Spirit version
		// ignored it too (karma::real_generator has no base).
		char buffer[64];
		int const written = std::snprintf(buffer, sizeof(buffer), "%.*g",
			std::numeric_limits<double>::max_digits10,
			static_cast<double>(src));
		if (written < 0)
			return false;
		dest.append(buffer, static_cast<std::size_t>(written));
		return true;
	}

	static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
	// Work on the unsigned magnitude so INT64_MIN negates safely.
	unsigned long long magnitude;
	bool negative = false;
	if (std::is_signed<T>::value && src < 0)
	{
		negative = true;
		magnitude = static_cast<unsigned long long>(-(src + 1)) + 1;
	}
	else
	{
		magnitude = static_cast<unsigned long long>(src);
	}

	char reversed[66];
	std::size_t count = 0;
	do
	{
		reversed[count++] = digits[magnitude % B];
		magnitude /= B;
	} while (magnitude != 0);

	if (negative)
		dest.push_back('-');
	while (count > 0)
		dest.push_back(reversed[--count]);
	return true;
}

template<> //bool specialization
inline bool ConvertDataToStr(bool src, std::string &dest)
{
	dest += src ? "true" : "false";
	return true;
}
