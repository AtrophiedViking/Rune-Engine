#include "ClientLayer.h"
#include "Application-Client.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "Editor/EditorTransform.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "ImGuizmo.h"
#include "log/log.h"
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>

Rune::ViewportCamera ClientLayer::ActiveCameraGet(float aspectRatio) const
{
	if (m_IsPlaying && m_ViewportRenderer)
		return m_ViewportRenderer->SceneCameraGet(m_Scene, aspectRatio);
	return m_EditorCamera.CameraGet(aspectRatio);
}


void ClientLayer::FrameSelectedInViewport()
{
	const auto& registry = m_Scene.RegistryGet();
	if (registry.Alive(m_SelectedEntity))
	{
		if (registry.TryGet<Rune::TransformComponent>(m_SelectedEntity))
		{
			const glm::mat4 world = EntityWorldTransformGet(m_Scene, m_SelectedEntity);
			m_EditorCamera.FramePosition(glm::vec3(world[3]));
			return;
		}
	}
	m_EditorCamera.Reset();
}

void ClientLayer::RenderViewport()
{
	if (!m_ShowViewport)
		return;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	const bool open = ImGui::Begin("Viewport", &m_ShowViewport, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing);
	if (open)
	{
		if (m_ShowViewport && m_FocusViewportRequested)
		{
			ImGui::SetWindowFocus();
			m_FocusViewportRequested = false;
		}
		RenderViewportToolbar();

		const ImVec2 available = ImGui::GetContentRegionAvail();
		const ImVec2 displayScale = ImGui::GetIO().DisplayFramebufferScale;
		const uint32_t width = static_cast<uint32_t>((std::max)(0.0f, available.x * displayScale.x));
		const uint32_t height = static_cast<uint32_t>((std::max)(0.0f, available.y * displayScale.y));

		const bool resized = m_ViewportRenderer ? m_ViewportRenderer->Resize(width, height) : false;
		if (resized || m_ViewportTexture == VK_NULL_HANDLE)
		{
			if (m_ViewportTexture != VK_NULL_HANDLE)
			{
				ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
				m_ViewportTexture = VK_NULL_HANDLE;
			}
			if (m_ViewportRenderer && m_ViewportRenderer->IsValid())
				m_ViewportTexture = ImGui_ImplVulkan_AddTexture(m_ViewportRenderer->ColorViewGet(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}

		if (m_ViewportTexture != VK_NULL_HANDLE)
		{
			ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_ViewportTexture)), available);
			const bool viewportHovered = ImGui::IsItemHovered();
			const bool viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
			const Rune::GuiInputFrame viewportInput = m_GuiInput.UpdateViewport(
				ImGui::GetIO(), viewportHovered, viewportFocused, !m_IsPlaying, !m_IsPlaying);
			if (viewportInput.DragMode == Rune::ViewportDragMode::Pan)
				m_EditorCamera.Pan(viewportInput.DragDeltaX, viewportInput.DragDeltaY, available.y);
			else if (viewportInput.DragMode == Rune::ViewportDragMode::Orbit)
				m_EditorCamera.Orbit(viewportInput.DragDeltaX, viewportInput.DragDeltaY);
			if (viewportInput.ZoomDelta != 0.0f)
				m_EditorCamera.Zoom(viewportInput.ZoomDelta);
			if (viewportInput.ViewAxis == 1)
				m_EditorCamera.SetView(viewportInput.ViewMirrored ? 180.0f : 0.0f, 0.0f);
			else if (viewportInput.ViewAxis == 3)
				m_EditorCamera.SetView(viewportInput.ViewMirrored ? -90.0f : 90.0f, 0.0f);
			else if (viewportInput.ViewAxis == 7)
				m_EditorCamera.SetView(0.0f, viewportInput.ViewMirrored ? -89.0f : 89.0f);
			if (viewportInput.ToggleOrthographic)
				m_EditorCamera.ToggleOrthographic();
			if (viewportInput.FrameSelected)
				FrameSelectedInViewport();
			if (viewportInput.Tool != Rune::GuiGizmoTool::None)
				m_GizmoOperation = static_cast<GizmoOperation>(static_cast<int>(viewportInput.Tool));

			auto& registry = m_Scene.RegistryGet();
			auto* transform = registry.TryGet<Rune::TransformComponent>(m_SelectedEntity);
			if (!m_IsPlaying && m_ShowGizmo && width > 0 && height > 0 && m_ViewportRenderer && transform && registry.Alive(m_SelectedEntity))
			{
				const ImVec2 imageMin = ImGui::GetItemRectMin();
				const ImVec2 imageMax = ImGui::GetItemRectMax();
				const ImVec2 imageSize(imageMax.x - imageMin.x, imageMax.y - imageMin.y);
				const float aspectRatio = static_cast<float>(width) / static_cast<float>(height);
				const Rune::ViewportCamera camera = ActiveCameraGet(aspectRatio);

				glm::mat4 world = EntityWorldTransformGet(m_Scene, m_SelectedEntity);
				const ImGuizmo::OPERATION operation = m_GizmoOperation == GizmoOperation::Rotate
					? ImGuizmo::ROTATE
					: m_GizmoOperation == GizmoOperation::Scale ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE;
				const ImGuizmo::MODE mode = m_GizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

				float snap[3] = { 0.5f, 0.5f, 0.5f };
				if (m_GizmoOperation == GizmoOperation::Rotate)
					snap[0] = snap[1] = snap[2] = 15.0f;
				else if (m_GizmoOperation == GizmoOperation::Scale)
					snap[0] = snap[1] = snap[2] = 0.1f;

				ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
				ImGuizmo::SetRect(imageMin.x, imageMin.y, imageSize.x, imageSize.y);
				ImGuizmo::SetOrthographic(m_EditorCamera.OrthographicGet());

				const bool wasDragging = m_GizmoDragging;
				Rune::SceneSnapshot beforeManipulate;
				if (!wasDragging)
					beforeManipulate = m_History.Capture(m_Scene, m_SelectedEntity);

				const bool manipulated = ImGuizmo::Manipulate(
					glm::value_ptr(camera.View),
					glm::value_ptr(camera.GizmoProjection),
					operation,
					mode,
					glm::value_ptr(world),
					nullptr,
					m_GizmoSnap ? snap : nullptr);

				if (manipulated)
				{
					glm::mat4 parentWorld(1.0f);
					if (const auto* hierarchy = registry.TryGet<Rune::HierarchyComponent>(m_SelectedEntity);
						hierarchy && hierarchy->Parent != Rune::InvalidEntityId)
					{
						parentWorld = EntityWorldTransformGet(m_Scene, hierarchy->Parent);
					}

					Rune::EditorTransformApply(*transform, glm::inverse(parentWorld) * world);

					if (m_PhysicsWorld && registry.TryGet<Rune::RigidBodyComponent>(m_SelectedEntity))
						m_PhysicsWorld->Rebuild(m_Scene);
				}

				const bool usingGizmo = ImGuizmo::IsUsing();
				if (usingGizmo && !wasDragging)
				{
					m_History.Begin(beforeManipulate);
					m_GizmoDragging = true;
				}
				if (wasDragging && !usingGizmo)
				{
					m_History.Commit(m_Scene, m_SelectedEntity);
					m_GizmoDragging = false;
				}
			}
		}
		else
		{
			ImGui::TextDisabled("Viewport unavailable");
		}
	}

	ImGui::End();
	ImGui::PopStyleVar();
}

void ClientLayer::RenderViewportToolbar()
{
	ImGui::AlignTextToFramePadding();
	ImGui::BeginDisabled(m_IsPlaying);
	if (ImGui::Button("Play"))
		PlayScene();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!m_IsPlaying);
	if (ImGui::Button("Stop"))
		StopScene();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::TextDisabled(m_IsPlaying ? "Playing" : "Stopped");
	ImGui::SameLine();
	ImGui::TextDisabled("|");
	ImGui::SameLine();

	ImGui::TextUnformatted("Gizmo");
	ImGui::SameLine();

	if (ImGui::RadioButton("Move", m_GizmoOperation == GizmoOperation::Translate))
		m_GizmoOperation = GizmoOperation::Translate;
	ImGui::SameLine();
	if (ImGui::RadioButton("Rotate", m_GizmoOperation == GizmoOperation::Rotate))
		m_GizmoOperation = GizmoOperation::Rotate;
	ImGui::SameLine();
	if (ImGui::RadioButton("Scale", m_GizmoOperation == GizmoOperation::Scale))
		m_GizmoOperation = GizmoOperation::Scale;

	ImGui::SameLine();
	ImGui::Checkbox("Snap", &m_GizmoSnap);
	ImGui::SameLine();
	ImGui::Checkbox("Local", &m_GizmoLocal);
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip(
			"Viewport Camera\n"
			"MMB drag: Orbit\n"
			"Shift + MMB drag: Pan\n"
			"Mouse wheel: Zoom\n"
			"Numpad 1 / 3 / 7: Front / Right / Top\n"
			"Numpad 5: Perspective / Orthographic\n"
			"F, Home or Numpad .: Frame Selected");
	}

	ImGui::Separator();
}

