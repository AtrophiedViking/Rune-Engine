#pragma once
#include "log/log.h"
#include <cstdint>
#include <vector>

namespace Rune
{
	class Logger;

	class ConsolePanel
	{
	public:
		void Render(Logger& logger);

	private:
		bool m_AutoScroll = true;
		char m_Filter[256]{};
		std::vector<LogEntry> m_Entries;
		std::uint64_t m_Revision = 0;
	};
}
