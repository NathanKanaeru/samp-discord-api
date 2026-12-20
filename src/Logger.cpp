#include "Logger.hpp"
#include "utils.hpp"
#include <amx/amx.h>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <mutex>
#include <string>


void DebugInfoManager::Update(AMX * const amx, const char *func)
{
	m_Amx = amx;
	m_NativeName = func;
	m_Info.clear();
	m_Available = false;
	// The call trace is fetched lazily by EnsureInfo(): most native calls
	// log nothing, and paying GetAmxFunctionCallTrace for each of them was
	// pure overhead on the Pawn thread (audit-threading #16).
	m_Fetched = false;
}

void DebugInfoManager::EnsureInfo()
{
	if (m_Fetched || m_Amx == nullptr)
		return;
	m_Fetched = true;
	m_Available = samplog::Api::Get()->GetAmxFunctionCallTrace(m_Amx, m_Info);
}

void DebugInfoManager::Clear()
{
	m_Amx = nullptr;
	m_NativeName = nullptr;
	m_Info.clear();
	m_Available = false;
	m_Fetched = false;
}

Logger::~Logger()
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	if (m_LogFile.is_open())
		m_LogFile.close();
}

void Logger::Initialize(const std::string& log_path)
{
	bool opened = false;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_LogFile.is_open())
			m_LogFile.close();
		m_LogFile.clear();
		m_LogFile.open(log_path, std::ios::out | std::ios::app);
		opened = m_LogFile.is_open();
	}
	if (opened)
	{
		Log(samplog_LogLevel::INFO, "File logger initialized: {}", log_path);
	}
}

void Logger::WriteToFileLocked(samplog_LogLevel level, const char* msg)
{
	// Caller holds m_Mutex; m_LogFile is only ever touched under it.
	if (!m_LogFile.is_open())
		return;

	auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	auto level_str = "INFO";
	switch (level)
	{
	case samplog_LogLevel::DEBUG: level_str = "DEBUG"; break;
	case samplog_LogLevel::WARNING: level_str = "WARNING"; break;
	case samplog_LogLevel::ERROR: level_str = "ERROR"; break;
	case samplog_LogLevel::FATAL: level_str = "FATAL"; break;
	default: break;
	}

	// localtime_r/localtime_s write into caller storage; std::localtime
	// used a shared static buffer raced by the network threads.
	std::tm local_tm{};
	bool have_time = false;
#ifdef _WIN32
	have_time = localtime_s(&local_tm, &now) == 0;
#else
	have_time = localtime_r(&now, &local_tm) != nullptr;
#endif

	if (have_time)
		m_LogFile << "[" << std::put_time(&local_tm, "%H:%M:%S") << "] ["
			<< level_str << "] " << msg << '\n';
	else
		m_LogFile << "[--:--:--] [" << level_str << "] " << msg << '\n';
	// Flush per line: the file log is a crash-diagnostic sink, and the
	// level gate means disabled DEBUG lines no longer reach this point.
	m_LogFile.flush();
}

void Logger::LogToAll(samplog_LogLevel level, const char* msg)
{
	if (msg == nullptr || !IsLogLevel(level))
		return;

	// Redact outside the lock; only the two sink writes are serialised.
	std::string const safe_msg = utils::RedactSecrets(msg);

	std::lock_guard<std::mutex> lock(m_Mutex);
	m_Logger.Log(level, safe_msg.c_str());
	WriteToFileLocked(level, safe_msg.c_str());
}

void Logger::LogToAll(samplog_LogLevel level,
	std::vector<AmxFuncCallInfo> const &callinfo, const char* msg)
{
	if (msg == nullptr || !IsLogLevel(level))
		return;

	std::string const safe_msg = utils::RedactSecrets(msg);

	std::lock_guard<std::mutex> lock(m_Mutex);
	m_Logger.Log(level, safe_msg.c_str(), callinfo);
	WriteToFileLocked(level, safe_msg.c_str());
}

ScopedDebugInfo::ScopedDebugInfo(AMX * const amx, const char *func,
	cell * const params, const char *params_format /* = ""*/)
{
	DebugInfoManager *manager = DebugInfoManager::Get();
	m_PrevAmx = manager->m_Amx;
	m_PrevNativeName = manager->m_NativeName;
	m_PrevInfo = manager->m_Info;
	m_PrevAvailable = manager->m_Available;
	m_PrevFetched = manager->m_Fetched;

	manager->Update(amx, func);

	if (Logger::Get()->IsLogLevel(samplog_LogLevel::DEBUG))
		Logger::Get()->m_Logger.LogNativeCall(amx, params, func, params_format);
}

ScopedDebugInfo::~ScopedDebugInfo()
{
	DebugInfoManager *manager = DebugInfoManager::Get();
	manager->m_Amx = m_PrevAmx;
	manager->m_NativeName = m_PrevNativeName;
	manager->m_Info = std::move(m_PrevInfo);
	manager->m_Available = m_PrevAvailable;
	manager->m_Fetched = m_PrevFetched;
}
