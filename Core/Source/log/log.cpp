#include "log.h"

namespace Rune
{
	std::shared_ptr<spdlog::logger> LoggerHandleGet()
	{
		return spdlog::get(RUNE_LOGGER);
	}

	Logger::Logger(std::string name)
	{
		m_ConsoleSink = std::make_shared<LogSink>();
#if defined(RELEASE) || defined(DIST)
		m_Logger = std::make_shared<spdlog::logger>(name, m_ConsoleSink);
		spdlog::register_logger(m_Logger);
#else
		m_Logger = spdlog::stdout_color_mt(name);
		m_Logger->sinks().push_back(m_ConsoleSink);
#endif
		m_Logger->set_pattern("\033[90m[\033[32m%T.%e\033[90m] [%^%l%$] \033[33m%v\033[90m\n");
		m_Logger->set_level(spdlog::level::trace);
	}

	Logger::~Logger()
	{
		spdlog::drop(RUNE_LOGGER);
	}

	std::uint64_t Logger::ConsoleRevisionGet() const
	{
		return m_ConsoleSink ? m_ConsoleSink->RevisionGet() : 0;
	}

	std::vector<LogEntry> Logger::ConsoleEntriesGet() const
	{
		return m_ConsoleSink ? m_ConsoleSink->EntriesGet() : std::vector<LogEntry>{};
	}

	void Logger::ConsoleClear()
	{
		if (m_ConsoleSink)
			m_ConsoleSink->Clear();
	}
}
