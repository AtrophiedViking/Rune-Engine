#include "GuiInput.h"

namespace Rune
{
	GuiInputFrame GuiInput::UpdateShortcuts(const ImGuiIO& io, bool shortcutsAllowed)
	{
		GuiInputFrame frame;
		// While a text field is focused (for example the script editor), Escape and
		// Ctrl+Z/Y belong to the field, but project save/open shortcuts still apply.
		const bool textInput = io.WantTextInput;
		if (!textInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			frame.EscapePressed = true;

		if (!shortcutsAllowed || !io.KeyCtrl)
			return frame;

		if (!textInput)
		{
			if (ImGui::IsKeyPressed(ImGuiKey_Z, false))
			{
				if (io.KeyShift)
					frame.RedoPressed = true;
				else
					frame.UndoPressed = true;
			}
			else if (ImGui::IsKeyPressed(ImGuiKey_Y, false))
			{
				frame.RedoPressed = true;
			}
		}

		if (ImGui::IsKeyPressed(ImGuiKey_S, false))
		{
			if (io.KeyShift)
				frame.SaveAsPressed = true;
			else
				frame.SavePressed = true;
		}
		else if (ImGui::IsKeyPressed(ImGuiKey_O, false))
		{
			frame.OpenPressed = true;
		}
		return frame;
	}

	GuiInputFrame GuiInput::UpdateViewport(const ImGuiIO& io, bool viewportHovered, bool viewportFocused,
		bool cameraControlsAllowed, bool toolShortcutsAllowed)
	{
		GuiInputFrame frame;
		if (!cameraControlsAllowed)
		{
			m_DragMode = ViewportDragMode::None;
		}
		else
		{
			bool dragStarted = false;
			if (viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
			{
				m_DragMode = io.KeyShift ? ViewportDragMode::Pan : ViewportDragMode::Orbit;
				dragStarted = true;
			}

			if (m_DragMode != ViewportDragMode::None)
			{
				if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle))
				{
					m_DragMode = ViewportDragMode::None;
				}
				else if (!dragStarted && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
				{
					frame.DragMode = m_DragMode;
					frame.DragDeltaX = io.MouseDelta.x;
					frame.DragDeltaY = io.MouseDelta.y;
				}
			}

			if (viewportHovered && io.MouseWheel != 0.0f)
				frame.ZoomDelta = io.MouseWheel;

			if (viewportFocused && !io.WantTextInput)
			{
				frame.ViewMirrored = io.KeyCtrl;
				if (ImGui::IsKeyPressed(ImGuiKey_Keypad1, false))
					frame.ViewAxis = 1;
				else if (ImGui::IsKeyPressed(ImGuiKey_Keypad3, false))
					frame.ViewAxis = 3;
				else if (ImGui::IsKeyPressed(ImGuiKey_Keypad7, false))
					frame.ViewAxis = 7;

				if (ImGui::IsKeyPressed(ImGuiKey_Keypad5, false))
					frame.ToggleOrthographic = true;
				if (ImGui::IsKeyPressed(ImGuiKey_KeypadDecimal, false) ||
					ImGui::IsKeyPressed(ImGuiKey_Home, false) ||
					ImGui::IsKeyPressed(ImGuiKey_F, false))
					frame.FrameSelected = true;
			}
		}

		if (toolShortcutsAllowed && viewportFocused && !io.WantTextInput)
		{
			if (ImGui::IsKeyPressed(ImGuiKey_W, false))
				frame.Tool = GuiGizmoTool::Translate;
			else if (ImGui::IsKeyPressed(ImGuiKey_E, false))
				frame.Tool = GuiGizmoTool::Rotate;
			else if (ImGui::IsKeyPressed(ImGuiKey_R, false))
				frame.Tool = GuiGizmoTool::Scale;
		}
		return frame;
	}
}
