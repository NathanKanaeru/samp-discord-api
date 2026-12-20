#pragma once

#include <samplog/samplog.hpp>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include "Singleton.hpp"
#include "Error.hpp"

#include <fmt/format.h>

using samplog::PluginLogger_t;
using samplog::samplog_LogLevel;
using samplog::AmxFuncCallInfo;


// Tracks the native currently executing on the main (Pawn) thread so
// LogNative can attach a call trace. Main-thread only by design: natives
// and Pawn callbacks never run on the network threads.
//
// The samplog call trace is fetched lazily, on first actual use, instead of
// in every native invocation (audit-threading #16: ScopedDebugInfo paid
// GetAmxFunctionCallTrace 144 times per native call set even with DEBUG
// off and nothing logged).
class DebugInfoManager : public Singleton<DebugInfoManager>
{
	friend class Singleton<DebugInfoManager>;
	friend class ScopedDebugInfo;
private:
	DebugInfoManager() = default;
	~DebugInfoManager() = default;

private:
	bool m_Available = false;
	bool m_Fetched = false;

	AMX *m_Amx = nullptr;
	std::vector<AmxFuncCallInfo> m_Info;
	const char *m_NativeName = nullptr;

private:
	void Update(AMX * const amx, const char *func);
	void Clear();
	void EnsureInfo();

public:
	inline AMX * GetCurrentAmx()
	{
		return m_Amx;
	}
	inline const decltype(m_Info) &GetCurrentInfo()
	{
		EnsureInfo();
		return m_Info;
	}
	inline bool IsInfoAvailable()
	{
		EnsureInfo();
		return m_Available;
	}
	inline const char *GetCurrentNativeName()
	{
		return m_NativeName;
	}
};


// Thread-safe logger (audit-threading #16, audit-network S-3/R-2).
//
//  * Every overload checks the level BEFORE fmt::format runs, so a disabled
//    DEBUG line costs one level check, not a formatted string. Note this
//    cannot stop callers from evaluating expensive arguments first
//    (data.dump() at the call site) -- use IsLogLevelEnabled() or the
//    DCC_LOG_* macros below at those sites.
//  * One mutex serialises the samplog sink and the file sink together, so
//    lines from the main, WebSocket and HTTP threads cannot interleave.
//    Formatting and secret redaction happen outside the lock.
//  * Messages are passed through utils::RedactSecrets before reaching
//    either sink, so a bot token in a payload/header cannot land in a log.
//  * Formatted overloads now also write to the file sink. Previously only
//    the plain-message overloads did, so e.g. "File logger initialized"
//    never appeared in the file it announced.
class Logger : public Singleton<Logger>
{
	friend class Singleton<Logger>;
	friend class ScopedDebugInfo;
private:
	Logger() :
		m_Logger("discord-connector")
	{ }
	~Logger();

public:
	void Initialize(const std::string& log_path);
	void LogToAll(samplog_LogLevel level, const char* msg);
	void LogToAll(samplog_LogLevel level,
		std::vector<AmxFuncCallInfo> const &callinfo, const char* msg);
	inline bool IsLogLevel(samplog_LogLevel level)
	{
		return m_Logger.IsLogLevel(level);
	}
	// Preferred spelling for guarding expensive log arguments:
	//   if (Logger::Get()->IsLogLevelEnabled(samplog_LogLevel::DEBUG))
	//       Logger::Get()->Log(samplog_LogLevel::DEBUG, "{}", data.dump());
	inline bool IsLogLevelEnabled(samplog_LogLevel level)
	{
		return IsLogLevel(level);
	}

	template<typename... Args>
	inline void Log(samplog_LogLevel level, const char *msg)
	{
		LogToAll(level, msg);
	}

	template<typename... Args>
	inline void Log(samplog_LogLevel level, const char *format, Args &&...args)
	{
		if (!IsLogLevel(level))
			return;
		auto str = FormatSafe(format, std::forward<Args>(args)...);
		LogToAll(level, str.c_str());
	}

	template<typename... Args>
	inline void Log(samplog_LogLevel level, std::vector<AmxFuncCallInfo> const &callinfo,
		const char *msg)
	{
		LogToAll(level, callinfo, msg);
	}

	template<typename... Args>
	inline void Log(samplog_LogLevel level, std::vector<AmxFuncCallInfo> const &callinfo,
		const char *format, Args &&...args)
	{
		if (!IsLogLevel(level))
			return;
		auto str = FormatSafe(format, std::forward<Args>(args)...);
		LogToAll(level, callinfo, str.c_str());
	}

	// should only be called in native functions
	template<typename... Args>
	void LogNative(samplog_LogLevel level, const char *fmt, Args &&...args)
	{
		if (!IsLogLevel(level))
			return;

		if (DebugInfoManager::Get()->GetCurrentAmx() == nullptr)
			return; //do nothing, since we're not called from within a native func

		const char *native_name = DebugInfoManager::Get()->GetCurrentNativeName();
		auto msg = FormatSafe("{:s}: {:s}",
			native_name != nullptr ? native_name : "<unknown native>",
			FormatSafe(fmt, std::forward<Args>(args)...));

		if (DebugInfoManager::Get()->IsInfoAvailable())
			Log(level, DebugInfoManager::Get()->GetCurrentInfo(), msg.c_str());
		else
			Log(level, msg.c_str());
	}

	template<typename T>
	inline void LogNative(const CallbackError<T> &error)
	{
		LogNative(samplog_LogLevel::ERROR, "{} error: {}", error.module(), error.msg());
	}

private:
	// A malformed format string or argument must degrade to the raw format
	// text, never throw across a native/network thread boundary.
	template<typename... Args>
	static std::string FormatSafe(const char *format, Args &&...args)
	{
		try
		{
			return fmt::format(format, std::forward<Args>(args)...);
		}
		catch (...)
		{
			return format != nullptr ? format : "";
		}
	}

	void WriteToFileLocked(samplog_LogLevel level, const char *msg);

private:
	PluginLogger_t m_Logger;
	std::ofstream m_LogFile;
	std::mutex m_Mutex;
};


// Lazy log macros (additive; existing Log() call sites keep compiling and
// behaving as before). Unlike Log(), the arguments are not evaluated at all
// when the level is disabled, so expensive payloads are never built:
//   DCC_LOG_DEBUG("gateway event: {}", data.dump(4));
// Do not put side effects in the arguments -- they may not run.
#ifndef DCC_LOG
#define DCC_LOG(level, ...) \
	do { \
		if (Logger::Get()->IsLogLevelEnabled(level)) \
			Logger::Get()->Log(level, __VA_ARGS__); \
	} while (0)
#define DCC_LOG_DEBUG(...)   DCC_LOG(samplog_LogLevel::DEBUG, __VA_ARGS__)
#define DCC_LOG_INFO(...)    DCC_LOG(samplog_LogLevel::INFO, __VA_ARGS__)
#define DCC_LOG_WARNING(...) DCC_LOG(samplog_LogLevel::WARNING, __VA_ARGS__)
#define DCC_LOG_ERROR(...)   DCC_LOG(samplog_LogLevel::ERROR, __VA_ARGS__)
#endif


class ScopedDebugInfo
{
public:
	ScopedDebugInfo(AMX * const amx, const char *func,
		cell * const params, const char *params_format = "");
	~ScopedDebugInfo();
	ScopedDebugInfo(const ScopedDebugInfo &rhs) = delete;
	ScopedDebugInfo &operator=(const ScopedDebugInfo &rhs) = delete;

private:
	// Previous DebugInfoManager state, restored on destruction so a native
	// invoked from inside a Pawn callback does not erase the outer
	// native's debug context (previously Clear() wiped it).
	AMX *m_PrevAmx = nullptr;
	const char *m_PrevNativeName = nullptr;
	std::vector<AmxFuncCallInfo> m_PrevInfo;
	bool m_PrevAvailable = false;
	bool m_PrevFetched = false;
};
