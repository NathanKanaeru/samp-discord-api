#pragma once

#include <string>
#include <utility>
#include <fmt/format.h>

// NOTE: this using-declaration is load-bearing. Several translation units
// (e.g. Http.cpp) use bare `string` and only get it through
// Logger.hpp -> Error.hpp. Removing it is a tree-wide cleanup, not a
// drive-by change in this header.
using std::string;


template<typename T>
class CallbackError
{
	using Type = typename T::Error;
public:
	CallbackError() :
		m_Type(Type::NONE)
	{ }
	CallbackError(Type type, string &&msg) :
		m_Type(type),
		m_Message(std::move(msg))
	{ }
	CallbackError(Type type, const string &msg) :
		m_Type(type),
		m_Message(msg)
	{ }
	template<typename... Args>
	CallbackError(Type type, string &&format, Args &&...args) :
		m_Type(type),
		m_Message(FormatSafe(format, std::forward<Args>(args)...))
	{ }
	~CallbackError() = default;

	// Kept implicit for source compatibility with existing call sites.
	operator bool() const
	{
		return m_Type != Type::NONE;
	}
	bool ok() const
	{
		return m_Type == Type::NONE;
	}

	const string &msg() const
	{
		return m_Message;
	}
	const Type type() const
	{
		return m_Type;
	}
	const string &module() const
	{
		return T::ModuleName;
	}

	operator Type() const
	{
		return type();
	}

	void set(Type type, string &&msg)
	{
		m_Type = type;
		m_Message.assign(std::move(msg));
	}
	void set(Type type, const string &msg)
	{
		m_Type = type;
		m_Message.assign(msg);
	}
	template<typename... Args>
	void set(Type type, string &&format, Args &&...args)
	{
		m_Type = type;
		m_Message.assign(FormatSafe(format, std::forward<Args>(args)...));
	}

	void clear()
	{
		m_Type = Type::NONE;
		m_Message.clear();
	}

private:
	// A malformed format string must degrade to the raw format text, never
	// throw fmt::format_error across a native/thread boundary.
	template<typename... Args>
	static string FormatSafe(const string &format, Args &&...args)
	{
		try
		{
			return fmt::format(format, std::forward<Args>(args)...);
		}
		catch (...)
		{
			return format;
		}
	}

private:
	Type m_Type;
	string m_Message;
};
