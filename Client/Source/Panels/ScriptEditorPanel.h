#pragma once
#include "Assets/AssetRegistry.h"
#include "Scripting/GameplayBuild.h"
#include "imgui.h"
#include "TextEditor.h"
#include <filesystem>
#include <string>

namespace Rune
{
	// Script selector shared by script-aware panels.
	bool ScriptComboRender(AssetRegistry& assets, AssetId& selectedScript, const char* label, float width = 0.0f);

	// Code editor with two modes:
	// - Lua Scripts: project Lua scripts (Lua syntax highlighting, auto-save,
	//   hot reloaded by LuaScriptRuntime while playing).
	// - C++ Gameplay: project-native sources under <project>/Source (C++ syntax
	//   highlighting, auto-save) plus a "Build Gameplay" button that compiles the
	//   project module into <project>/Build. GameplayModule hot reloads it.
	class ScriptEditorPanel
	{
	public:
		enum class SourceMode
		{
			Lua,
			Cpp,
		};

		ScriptEditorPanel();

		void Render(AssetRegistry& assets, bool& visible, AssetId& selectedScript);
		void SetProjectDirectory(const std::filesystem::path& projectDirectory);
		void SelectMode(SourceMode mode) { m_Mode = mode; }
		SourceMode ModeGet() const { return m_Mode; }

	private:
		void ApplyThemePalette();
		void SaveScript(AssetRegistry& assets, AssetId scriptId);
		void LoadCppFile(const std::filesystem::path& path);
		bool SaveCppFile();
		void RenderLuaMode(AssetRegistry& assets, AssetId& selectedScript);
		void RenderCppMode();

		TextEditor m_LuaEditor;
		TextEditor m_CppEditor;
		SourceMode m_Mode = SourceMode::Lua;

		// Lua script editing state
		AssetId m_BufferScript = INVALID_ASSET_ID;
		char m_NameBuffer[128] = {};
		AssetId m_NameBufferScript = INVALID_ASSET_ID;
		bool m_NameActive = false;
		float m_SaveDelay = 0.0f;
		std::string m_LastError;

		// C++ gameplay source state
		std::filesystem::path m_ProjectDirectory;
		std::filesystem::path m_CppFile;
		std::filesystem::path m_CppBufferFile;
		float m_CppSaveDelay = 0.0f;
		bool m_CppDirty = false;
		std::string m_CppError;
		GameplayBuild m_Build;
		bool m_HasBuildResult = false;
		bool m_LastBuildSuccess = false;
		std::string m_BuildLog;

		ImU32 m_ThemeKey = 0;
	};
}
