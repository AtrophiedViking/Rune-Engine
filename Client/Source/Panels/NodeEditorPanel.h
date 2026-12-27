#pragma once
#include "Assets/AssetRegistry.h"
#include "imgui.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>

namespace Rune
{
	// Visual node graph editor for node-graph scripts. Graphs are compiled to Lua
	// on save and run through LuaScriptRuntime, so attached entities hot reload
	// graph changes under Play exactly like hand-written Lua scripts.
	// Drag nodes, connect output pins to input pins, add nodes from the toolbar
	// or context menu, and edit the selected node's title and payload. Middle-drag
	// pans, wheel zooms.
	class NodeEditorPanel
	{
	public:
		void Render(AssetRegistry& assets, bool& visible, AssetId& selectedScript);

	private:
		ImVec2 m_Pan{ 0.0f, 0.0f };
		float m_Zoom = 1.0f;
		AssetId m_ViewScript = INVALID_ASSET_ID;
		bool m_FitViewRequested = false;

		std::uint32_t m_SelectedNode = 0;
		int m_SelectedLink = -1;

		std::uint32_t m_DraggingNode = 0;

		bool m_Linking = false;
		bool m_LinkFromOutput = true;
		std::uint32_t m_LinkNode = 0;
		int m_LinkPin = -1;

		glm::vec2 m_ContextCanvasPos{ 0.0f, 0.0f };
		std::uint32_t m_ContextNode = 0;

		std::uint32_t m_PropertyNode = 0;
		AssetId m_PropertyScript = INVALID_ASSET_ID;
		char m_TitleBuffer[128] = {};
		char m_TextBuffer[256] = {};
		bool m_TitleActive = false;
		bool m_TextActive = false;

		AssetId m_NameScript = INVALID_ASSET_ID;
		char m_NameBuffer[128] = {};
		bool m_NameActive = false;

		float m_SaveDelay = 0.0f;
		std::string m_LastError;
	};
}
