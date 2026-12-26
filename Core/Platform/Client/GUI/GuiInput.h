#pragma once
#include "imgui.h"

namespace Rune
{
	// Reusable ImGui-based editor input: viewport camera navigation, tool
	// hotkeys and scene shortcuts. The client applies the returned intent to its
	// own camera/history/selection instead of probing ImGui state directly.
	enum class ViewportDragMode
	{
		None,
		Orbit,
		Pan,
	};

	enum class GuiGizmoTool
	{
		None = -1,
		Translate = 0,
		Rotate = 1,
		Scale = 2,
	};

	struct GuiInputFrame
	{
		bool UndoPressed = false;
		bool RedoPressed = false;
		bool SavePressed = false;
		bool SaveAsPressed = false;
		bool OpenPressed = false;
		bool EscapePressed = false;

		ViewportDragMode DragMode = ViewportDragMode::None;
		float DragDeltaX = 0.0f;
		float DragDeltaY = 0.0f;
		float ZoomDelta = 0.0f;

		int ViewAxis = 0; // 1 = front/back, 3 = right/left, 7 = top/bottom
		bool ViewMirrored = false;
		bool ToggleOrthographic = false;
		bool FrameSelected = false;

		GuiGizmoTool Tool = GuiGizmoTool::None;
	};

	class GuiInput
	{
	public:
		// Scene-wide shortcuts (Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z, Escape).
		// shortcutsAllowed should be false while a gizmo/inspector edit is active.
		GuiInputFrame UpdateShortcuts(const ImGuiIO& io, bool shortcutsAllowed);

		// Viewport camera and tool input. Call once per viewport frame after the
		// viewport image has been submitted.
		GuiInputFrame UpdateViewport(const ImGuiIO& io, bool viewportHovered, bool viewportFocused,
			bool cameraControlsAllowed, bool toolShortcutsAllowed);

		void ResetDrag() { m_DragMode = ViewportDragMode::None; }
		bool IsViewportDragging() const { return m_DragMode != ViewportDragMode::None; }

	private:
		ViewportDragMode m_DragMode = ViewportDragMode::None;
	};
}
