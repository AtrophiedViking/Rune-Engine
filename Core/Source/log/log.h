#pragma once
#include "spdlog/spdlog.h"
#include "spdlog/sinks/base_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#include <cstdint>
#include <deque>
#include <mutex>
#include <stdio.h>
#include <string>
#include <vector>

#define RUNE_LOGGER "Rune"

namespace Rune
{
	// Returns the engine's registered spdlog logger so client/editor and project
	// modules share the engine console sink even when compiled into separate
	// shared libraries. Implemented in the engine (Core).
	std::shared_ptr<spdlog::logger> LoggerHandleGet();
}

#define RUNE_TRACE(...) if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->trace(__VA_ARGS__); }
#define RUNE_INFO(...)  if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->info(__VA_ARGS__); }
#define RUNE_DEBUG(...) if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->debug(__VA_ARGS__); }
#define RUNE_WARN(...)  if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->warn(__VA_ARGS__); }
#define RUNE_ERROR(...) if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->error(__VA_ARGS__); }
#define RUNE_FATAL(...) if(auto runeLog = Rune::LoggerHandleGet()) { runeLog->critical(__VA_ARGS__); }

#ifndef RELEASE
#define RUNE_ASSERT(x, msg) if ((x)){} else { RUNE_FATAL("Assertion Failed: {}\n\t\t\t  {}\t\t\t  in file: {}\n\t\t\t  on line: {}", #x, msg,__FILE__,__LINE__); auto arg = getchar(); if(arg != NULL){ std::abort();}}
#else
#define RUNE_ASSERT(...) (void)0
#endif

namespace Rune
{
	struct LogEntry
	{
		spdlog::level::level_enum Level = spdlog::level::info;
		std::string Message;
	};

	class LogSink final : public spdlog::sinks::base_sink<std::mutex>
	{
	public:
		static constexpr std::size_t MaxEntries = 2048;

		std::uint64_t RevisionGet()
		{
			std::lock_guard<std::mutex> lock(mutex_);
			return m_Revision;
		}

		std::vector<LogEntry> EntriesGet()
		{
			std::lock_guard<std::mutex> lock(mutex_);
			return { m_Entries.begin(), m_Entries.end() };
		}

		void Clear()
		{
			std::lock_guard<std::mutex> lock(mutex_);
			m_Entries.clear();
			++m_Revision;
		}

	protected:
		void sink_it_(const spdlog::details::log_msg& msg) override
		{
			LogEntry entry;
			entry.Level = msg.level;
			entry.Message.assign(msg.payload.data(), msg.payload.size());
			if (m_Entries.size() >= MaxEntries)
				m_Entries.pop_front();
			m_Entries.push_back(std::move(entry));
			++m_Revision;
		}

		void flush_() override
		{
		}

	private:
		std::deque<LogEntry> m_Entries;
		std::uint64_t m_Revision = 0;
	};

	class Logger
	{
	public:
		Logger(std::string name = "Rune");
		~Logger();

		std::uint64_t ConsoleRevisionGet() const;
		std::vector<LogEntry> ConsoleEntriesGet() const;
		void ConsoleClear();

	private:
		std::shared_ptr<spdlog::logger> m_Logger;
		std::shared_ptr<LogSink> m_ConsoleSink;
	};
}
