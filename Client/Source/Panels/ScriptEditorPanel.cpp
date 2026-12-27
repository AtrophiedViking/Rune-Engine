#include "ScriptEditorPanel.h"
#include "Assets/ProjectFile.h"
#include "log/log.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace Rune
{
	namespace
	{
		std::string SourceNormalizedGet(std::string text)
		{
			text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
			while (!text.empty() && text.back() == '\n')
				text.pop_back();
			return text;
		}

		bool ReadFileText(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return false;
			std::ostringstream stream;
			stream << file.rdbuf();
			out = stream.str();
			return true;
		}

		void EditorStatsGet(const TextEditor& editor, int& lines, std::size_t& chars)
		{
			const std::string text = editor.GetText();
			chars = text.size();
			while (chars > 0 && (text[chars - 1] == '\n' || text[chars - 1] == '\r'))
				--chars;
			lines = (std::max)(1, editor.GetTotalLines());
		}
	}

	ScriptEditorPanel::ScriptEditorPanel()
	{
		m_LuaEditor.SetLanguageDefinition(TextEditor::LanguageDefinition::Lua());
		m_LuaEditor.SetShowWhitespaces(false);
		m_LuaEditor.SetTabSize(4);
		m_CppEditor.SetLanguageDefinition(TextEditor::LanguageDefinition::CPlusPlus());
		m_CppEditor.SetShowWhitespaces(false);
		m_CppEditor.SetTabSize(4);
	}

	void ScriptEditorPanel::SetProjectDirectory(const std::filesystem::path& projectDirectory)
	{
		if (m_ProjectDirectory == projectDirectory)
			return;
		m_ProjectDirectory = projectDirectory;
		m_CppFile.clear();
		m_CppBufferFile.clear();
		m_CppDirty = false;
		m_CppSaveDelay = 0.0f;
		m_CppError.clear();
		m_HasBuildResult = false;
		m_LastBuildSuccess = false;
		m_BuildLog.clear();
		m_CppEditor.SetText("");
	}

	bool ScriptComboRender(AssetRegistry& assets, AssetId& selectedScript, const char* label, float width)
	{
		const ScriptAsset* current = assets.ScriptTryGet(selectedScript);
		const auto kindLabel = [](const ScriptAsset& script) {
			return script.Kind == ScriptKind::NodeGraph ? " [Graph]" : " [Lua]";
		};
		std::string preview = current ? current->Name + kindLabel(*current) : std::string("Select script...");

		bool changed = false;
		if (width > 0.0f)
			ImGui::SetNextItemWidth(width);
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			bool any = false;
			for (const ScriptAsset& script : assets.ScriptsGet())
			{
				if (!script.Alive)
					continue;
				any = true;
				ImGui::PushID(static_cast<int>(script.Id));
				const std::string item = script.Name + kindLabel(script) + (script.Dirty ? " *" : "");
				const bool selected = script.Id == selectedScript;
				if (ImGui::Selectable(item.c_str(), selected) && !selected)
				{
					selectedScript = script.Id;
					changed = true;
				}
				ImGui::PopID();
			}
			if (!any)
				ImGui::TextDisabled("No scripts yet");
			ImGui::EndCombo();
		}
		return changed;
	}

	void ScriptEditorPanel::ApplyThemePalette()
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		const ImVec4 background = style.Colors[ImGuiCol_WindowBg];
		const ImU32 themeKey = ImGui::ColorConvertFloat4ToU32(background);
		if (themeKey == m_ThemeKey)
			return;
		m_ThemeKey = themeKey;

		const float luminance = 0.2126f * background.x + 0.7152f * background.y + 0.0722f * background.z;
		const bool light = luminance > 0.5f;

		TextEditor::Palette palette{};
		using P = TextEditor::PaletteIndex;
		const auto set = [&](P index, ImU32 color) { palette[static_cast<std::size_t>(index)] = color; };

		set(P::Background, themeKey);
		if (light)
		{
			set(P::Default, IM_COL32(32, 36, 42, 255));
			set(P::Keyword, IM_COL32(0, 82, 184, 255));
			set(P::Number, IM_COL32(170, 62, 12, 255));
			set(P::String, IM_COL32(24, 128, 66, 255));
			set(P::CharLiteral, IM_COL32(170, 96, 8, 255));
			set(P::Punctuation, IM_COL32(88, 94, 102, 255));
			set(P::Preprocessor, IM_COL32(138, 75, 166, 255));
			set(P::Identifier, IM_COL32(44, 50, 58, 255));
			set(P::KnownIdentifier, IM_COL32(0, 126, 150, 255));
			set(P::PreprocIdentifier, IM_COL32(138, 75, 166, 255));
			set(P::Comment, IM_COL32(118, 128, 140, 255));
			set(P::MultiLineComment, IM_COL32(118, 128, 140, 255));
			set(P::Cursor, IM_COL32(20, 24, 28, 255));
			set(P::Selection, IM_COL32(90, 150, 240, 110));
			set(P::ErrorMarker, IM_COL32(220, 40, 40, 100));
			set(P::Breakpoint, IM_COL32(220, 40, 40, 100));
			set(P::LineNumber, IM_COL32(140, 148, 158, 255));
			set(P::CurrentLineFill, IM_COL32(0, 0, 0, 12));
			set(P::CurrentLineFillInactive, IM_COL32(0, 0, 0, 6));
			set(P::CurrentLineEdge, IM_COL32(0, 0, 0, 40));
		}
		else
		{
			set(P::Default, IM_COL32(224, 228, 234, 255));
			set(P::Keyword, IM_COL32(122, 172, 255, 255));
			set(P::Number, IM_COL32(230, 168, 120, 255));
			set(P::String, IM_COL32(152, 206, 128, 255));
			set(P::CharLiteral, IM_COL32(229, 192, 123, 255));
			set(P::Punctuation, IM_COL32(182, 190, 200, 255));
			set(P::Preprocessor, IM_COL32(209, 154, 239, 255));
			set(P::Identifier, IM_COL32(218, 223, 230, 255));
			set(P::KnownIdentifier, IM_COL32(102, 217, 239, 255));
			set(P::PreprocIdentifier, IM_COL32(209, 154, 239, 255));
			set(P::Comment, IM_COL32(114, 126, 138, 255));
			set(P::MultiLineComment, IM_COL32(114, 126, 138, 255));
			set(P::Cursor, IM_COL32(240, 244, 250, 255));
			set(P::Selection, IM_COL32(66, 150, 250, 120));
			set(P::ErrorMarker, IM_COL32(255, 80, 80, 100));
			set(P::Breakpoint, IM_COL32(255, 80, 80, 100));
			set(P::LineNumber, IM_COL32(105, 116, 128, 255));
			set(P::CurrentLineFill, IM_COL32(255, 255, 255, 14));
			set(P::CurrentLineFillInactive, IM_COL32(255, 255, 255, 7));
			set(P::CurrentLineEdge, IM_COL32(255, 255, 255, 40));
		}
		m_LuaEditor.SetPalette(palette);
		m_CppEditor.SetPalette(palette);
	}

	void ScriptEditorPanel::SaveScript(AssetRegistry& assets, AssetId scriptId)
	{
		std::string error;
		if (assets.ScriptSave(scriptId, error))
		{
			m_LastError.clear();
			return;
		}
		m_LastError = error;
		RUNE_ERROR("Script save failed: {}", error);
	}

	void ScriptEditorPanel::LoadCppFile(const std::filesystem::path& path)
	{
		std::string text;
		if (!ReadFileText(path, text))
		{
			m_CppError = "Failed to read " + path.string();
			return;
		}
		m_CppEditor.SetText(text);
		m_CppBufferFile = path;
		m_CppDirty = false;
		m_CppSaveDelay = 0.0f;
		m_CppError.clear();
	}

	bool ScriptEditorPanel::SaveCppFile()
	{
		if (m_CppFile.empty())
			return false;
		const std::string text = m_CppEditor.GetText();
		// Preserve the file's existing line endings (TextEditor works with LF only).
		std::string existing;
		const bool useCrLf = ReadFileText(m_CppFile, existing) && existing.find("\r\n") != std::string::npos;
		std::string output;
		if (useCrLf)
		{
			output.reserve(text.size() + text.size() / 32);
			for (const char c : text)
			{
				if (c == '\n')
					output += "\r\n";
				else
					output += c;
			}
		}
		else
		{
			output = text;
		}

		std::ofstream file(m_CppFile, std::ios::binary | std::ios::trunc);
		if (!file)
		{
			m_CppError = "Failed to write " + m_CppFile.string();
			return false;
		}
		file.write(output.data(), static_cast<std::streamsize>(output.size()));
		if (!file.good())
		{
			m_CppError = "Failed to write " + m_CppFile.string();
			return false;
		}
		m_CppDirty = false;
		m_CppError.clear();
		return true;
	}

	void ScriptEditorPanel::RenderLuaMode(AssetRegistry& assets, AssetId& selectedScript)
	{
		if (selectedScript != INVALID_ASSET_ID && !assets.ScriptTryGet(selectedScript))
			selectedScript = INVALID_ASSET_ID;

		ScriptComboRender(assets, selectedScript, "##ScriptEditorCombo", 220.0f);
		ScriptAsset* script = assets.ScriptTryGetMutable(selectedScript);
		if (!script)
		{
			ImGui::Spacing();
			ImGui::TextDisabled("No script selected.");
			ImGui::TextWrapped("Right-click an entity in the Scene Graph and choose Add Script to create or attach a Lua script.");
			return;
		}
		if (script->Kind == ScriptKind::NodeGraph)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("[Graph]");
			ImGui::Spacing();
			ImGui::TextWrapped("'%s' is a node graph script. Edit it in the Node Editor; it compiles to Lua and hot reloads during Play.",
				script->Name.c_str());
			return;
		}

		if (m_BufferScript != script->Id)
		{
			m_BufferScript = script->Id;
			m_LuaEditor.SetText(script->Source);
			m_SaveDelay = 0.0f;
			m_LastError.clear();
		}
		else if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
		{
			// Pick up external reloads (for example reopening a project) when the
			// editor is not being typed in.
			if (SourceNormalizedGet(m_LuaEditor.GetText()) != SourceNormalizedGet(script->Source))
				m_LuaEditor.SetText(script->Source);
		}

		ImGui::SameLine();
		ImGui::TextDisabled("[Lua]");

		ImGui::SameLine();
		ImGui::SetNextItemWidth(170.0f);
		const bool nameEdited = ImGui::InputText("##ScriptName", m_NameBuffer, sizeof(m_NameBuffer));
		m_NameActive = ImGui::IsItemActive();
		if (nameEdited)
			script->Name = m_NameBuffer;
		else if (ImGui::IsItemDeactivatedAfterEdit() && m_NameBuffer[0] == '\0')
		{
			const std::string fallback = assets.ScriptUniqueNameGet("Script");
			script->Name = fallback;
			std::snprintf(m_NameBuffer, sizeof(m_NameBuffer), "%s", fallback.c_str());
		}

		ImGui::SameLine();
		if (ImGui::Button("Save"))
		{
			script->Source = m_LuaEditor.GetText();
			script->Dirty = true;
			SaveScript(assets, script->Id);
			m_SaveDelay = 0.0f;
		}

		int lineCount = 1;
		std::size_t charCount = 0;
		EditorStatsGet(m_LuaEditor, lineCount, charCount);
		ImGui::TextDisabled("| %d lines, %zu chars | %s", lineCount, charCount,
			script->Dirty ? "modified" : "saved");
		if (!script->SourcePath.empty())
		{
			ImGui::SameLine();
			ImGui::TextDisabled("%s", script->SourcePath.filename().string().c_str());
		}
		if (!m_LastError.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_LastError.c_str());

		ImGui::Separator();
		m_LuaEditor.Render("##LuaCode", ImVec2(0.0f, 0.0f), false);

		if (m_LuaEditor.IsTextChanged())
		{
			script->Source = m_LuaEditor.GetText();
			script->Dirty = true;
			m_SaveDelay = 0.0f;
		}

		// Auto-save shortly after edits settle so the Lua VM picks up changes
		// while playing (hot reload watches the script file's timestamp).
		if (script->Dirty)
		{
			m_SaveDelay += ImGui::GetIO().DeltaTime;
			if (m_SaveDelay >= 0.4f)
			{
				SaveScript(assets, script->Id);
				m_SaveDelay = 0.0f;
			}
		}
	}

	void ScriptEditorPanel::RenderCppMode()
	{
		if (m_ProjectDirectory.empty())
		{
			ImGui::Spacing();
			ImGui::TextDisabled("No project open.");
			return;
		}
		const std::filesystem::path sourceDir = GameplayBuild::SourceDirectoryGet(m_ProjectDirectory);
		const std::vector<std::filesystem::path> files = GameplayBuild::SourceFilesGet(m_ProjectDirectory);
		if (files.empty())
		{
			ImGui::Spacing();
			ImGui::TextDisabled("No C++ gameplay sources in %s.", sourceDir.filename().string().c_str());
			ImGui::TextWrapped("Gameplay source belongs to this project. The engine supplies GameplayApi.h as an include; no engine files are copied into the project folder.");
			if (ImGui::Button("Create Starter Gameplay.cpp"))
			{
				std::string error;
				if (!Rune::ProjectGameplaySourceCreate(m_ProjectDirectory, error))
				{
					m_CppError = error;
					RUNE_ERROR("{}", error);
				}
				else
				{
					m_CppError.clear();
				}
			}
			if (!m_CppError.empty())
				ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_CppError.c_str());
			return;
		}

		std::error_code ec;
		const bool currentValid = !m_CppFile.empty() && std::filesystem::is_regular_file(m_CppFile, ec);
		if (!currentValid)
			m_CppFile = files.front();

		const std::string preview = m_CppFile.filename().string();
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::BeginCombo("##CppSourceCombo", preview.c_str()))
		{
			for (const std::filesystem::path& file : files)
			{
				const std::string relative = std::filesystem::relative(file, sourceDir, ec).generic_string();
				const bool selected = file == m_CppFile;
				ImGui::PushID(relative.c_str());
				if (ImGui::Selectable(relative.c_str(), selected) && !selected)
					m_CppFile = file;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("[C++]");

		if (m_CppBufferFile != m_CppFile)
		{
			LoadCppFile(m_CppFile);
		}
		else if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
		{
			std::string disk;
			if (ReadFileText(m_CppFile, disk) &&
				SourceNormalizedGet(disk) != SourceNormalizedGet(m_CppEditor.GetText()))
				LoadCppFile(m_CppFile);
		}

		ImGui::SameLine();
		if (ImGui::Button("Save"))
		{
			SaveCppFile();
			m_CppSaveDelay = 0.0f;
		}

		ImGui::SameLine();
		if (m_Build.IsRunning())
		{
			ImGui::TextDisabled("Building...");
		}
		else if (ImGui::Button("Build Gameplay"))
		{
			if (m_CppDirty)
			{
				SaveCppFile();
				m_CppSaveDelay = 0.0f;
			}
			std::string error;
			if (!m_Build.Start(m_ProjectDirectory, error))
			{
				m_CppError = error;
				m_HasBuildResult = false;
				RUNE_ERROR("{}", error);
			}
			else
			{
				m_HasBuildResult = false;
				m_BuildLog.clear();
			}
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !m_Build.IsRunning())
			ImGui::SetTooltip("Build this project's Gameplay module (%s) into Build/. The editor hot reloads it automatically.",
				GameplayBuild::BuildConfigurationGet().c_str());

		int lineCount = 1;
		std::size_t charCount = 0;
		EditorStatsGet(m_CppEditor, lineCount, charCount);
		ImGui::TextDisabled("| %d lines, %zu chars | %s", lineCount, charCount, m_CppDirty ? "modified" : "saved");
		if (!m_CppFile.empty())
		{
			ImGui::SameLine();
			ImGui::TextDisabled("%s", std::filesystem::relative(m_CppFile, sourceDir, ec).generic_string().c_str());
		}

		if (m_HasBuildResult)
		{
			if (m_LastBuildSuccess)
				ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "Build succeeded: Gameplay module hot reloads automatically.");
			else
				ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "Build failed. Fix the errors and build again.");
		}
		if (!m_CppError.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_CppError.c_str());

		if (m_HasBuildResult && !m_BuildLog.empty())
		{
			if (ImGui::CollapsingHeader(m_LastBuildSuccess ? "Build Output##GameplayBuild" : "Build Output (failure)##GameplayBuild",
				m_LastBuildSuccess ? 0 : ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::BeginChild("##GameplayBuildLog", ImVec2(0.0f, 96.0f), true);
				ImGui::TextUnformatted(m_BuildLog.c_str());
				ImGui::EndChild();
			}
		}

		ImGui::Separator();
		m_CppEditor.Render("##CppCode", ImVec2(0.0f, 0.0f), false);

		if (m_CppEditor.IsTextChanged())
		{
			m_CppDirty = true;
			m_CppSaveDelay = 0.0f;
		}
		if (m_CppDirty)
		{
			m_CppSaveDelay += ImGui::GetIO().DeltaTime;
			if (m_CppSaveDelay >= 0.4f)
			{
				SaveCppFile();
				m_CppSaveDelay = 0.0f;
			}
		}
	}

	void ScriptEditorPanel::Render(AssetRegistry& assets, bool& visible, AssetId& selectedScript)
	{
		if (!visible)
			return;

		if (!ImGui::Begin("Script Editor", &visible, ImGuiWindowFlags_NoFocusOnAppearing))
		{
			ImGui::End();
			return;
		}

		ApplyThemePalette();

		{
			bool buildSuccess = false;
			std::string buildLog;
			std::string buildError;
			if (m_Build.Poll(buildSuccess, buildLog, buildError))
			{
				m_LastBuildSuccess = buildSuccess;
				m_BuildLog = buildLog.empty() ? buildError : buildLog;
				m_HasBuildResult = true;
			}
		}

		if (ImGui::RadioButton("Lua Scripts", m_Mode == SourceMode::Lua))
			m_Mode = SourceMode::Lua;
		ImGui::SameLine();
		if (ImGui::RadioButton("C++ Gameplay", m_Mode == SourceMode::Cpp))
			m_Mode = SourceMode::Cpp;
		ImGui::Separator();

		if (m_Mode == SourceMode::Lua)
			RenderLuaMode(assets, selectedScript);
		else
			RenderCppMode();

		ImGui::End();
	}
}
