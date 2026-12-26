#include "ConsolePanel.h"
#include "Application-Client.h"
#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace Rune
{
	namespace
	{
		std::string ToLower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		ImVec4 LogColorGet(spdlog::level::level_enum level)
		{
			switch (level)
			{
			case spdlog::level::trace: return { 0.50f, 0.55f, 0.60f, 1.0f };
			case spdlog::level::debug: return { 0.58f, 0.72f, 0.90f, 1.0f };
			case spdlog::level::warn: return { 1.00f, 0.80f, 0.35f, 1.0f };
			case spdlog::level::err: return { 1.00f, 0.42f, 0.42f, 1.0f };
			case spdlog::level::critical: return { 1.00f, 0.30f, 0.65f, 1.0f };
			default: return { 0.88f, 0.90f, 0.92f, 1.0f };
			}
		}
	}

	void ConsolePanel::Render(Logger& logger)
	{
		if (!ImGui::Begin("Console", nullptr, ImGuiWindowFlags_NoFocusOnAppearing))
		{
			ImGui::End();
			return;
		}

		const std::uint64_t revision = logger.ConsoleRevisionGet();
		if (revision != m_Revision)
		{
			m_Entries = logger.ConsoleEntriesGet();
			m_Revision = revision;
		}

		if (ImGui::Button("Clear"))
		{
			logger.ConsoleClear();
			m_Entries.clear();
			m_Revision = logger.ConsoleRevisionGet();
		}
		ImGui::SameLine();
		ImGui::Checkbox("Auto-scroll", &m_AutoScroll);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##ConsoleFilter", "Filter...", m_Filter, sizeof(m_Filter));
		ImGui::Separator();

		const std::string filter = ToLower(m_Filter);
		ImGui::BeginChild("ConsoleEntries", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
			ImGuiWindowFlags_HorizontalScrollbar);
		for (const LogEntry& entry : m_Entries)
		{
			if (!filter.empty() && ToLower(entry.Message).find(filter) == std::string::npos)
				continue;

			const auto level = spdlog::level::to_string_view(entry.Level);
			std::string line;
			line.reserve(level.size() + 3 + entry.Message.size());
			line.push_back('[');
			line.append(level.data(), level.size());
			line.append("] ");
			line.append(entry.Message);

			ImGui::PushStyleColor(ImGuiCol_Text, LogColorGet(entry.Level));
			ImGui::TextUnformatted(line.c_str());
			ImGui::PopStyleColor();
		}
		if (m_AutoScroll)
			ImGui::SetScrollHereY(1.0f);
		ImGui::EndChild();

		ImGui::End();
	}
}
