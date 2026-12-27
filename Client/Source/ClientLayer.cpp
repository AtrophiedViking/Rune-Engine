#include "ClientLayer.h"
#include "MenuLayer.h"
#include "Application-Client.h"
#include "Assets/ProjectFile.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "Animation/AnimationSampler.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "ImGuizmo.h"
#include "log/log.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

ClientLayer::ClientLayer(const std::filesystem::path& projectDirectory)
	: m_AssetDrawer(Rune::Application::Get().AssetRegistryGet())
{
	RUNE_DEBUG("Created New Client-Layer!");
	m_ViewportRenderer = std::make_unique<Rune::ViewportRenderer>(Rune::Application::Get().RendererGet());
	m_FocusViewportRequested = true;
	m_PhysicsWorld = std::make_unique<Rune::PhysicsWorld>();
	if (!m_PhysicsWorld->Initialize())
		RUNE_ERROR("Failed to initialize Jolt Physics");
	m_LuaRuntime.Initialize(&Rune::Application::Get().AssetRegistryGet());

	std::string error;
	if (!LoadProjectFromDirectory(projectDirectory, error))
	{
		RUNE_ERROR("Failed to open project '{}': {}", projectDirectory.string(), error);
		m_ProjectDirectory = projectDirectory;
		m_ProjectName = projectDirectory.filename().string();
		m_ScriptEditorPanel.SetProjectDirectory(m_ProjectDirectory);
		CreateDefaultScene();
		m_History.Clear();
		SelectFirstEntity();
		if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
		LoadLayouts();
	}

	m_GameplayModule.Load(Rune::GameplayModule::DefaultDllPathGet(m_ProjectDirectory));
}

ClientLayer::~ClientLayer()
{
	m_LuaRuntime.Shutdown();
	m_GameplayModule.EndPlay();
	m_GameplayModule.Unload();
	if (m_ViewportTexture != VK_NULL_HANDLE)
	{
		ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
		m_ViewportTexture = VK_NULL_HANDLE;
	}
	if (GetOwner())
	{
		ImGuiContext* previous = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext(GetOwner()->GuiGet().ContextGet());
		CaptureLayoutDock(m_ActiveLayout);
		SaveLayouts();
		ImGui::SetCurrentContext(previous);
	}
	RUNE_DEBUG("Destroyed Client-Layer!");
}

void ClientLayer::OnUpdate(float ts)
{
	m_Time += ts;
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		m_AssetDrawer.Update(assets, m_Time,
			[this](Rune::AssetId modelId, const std::string& name) { AddModelToScene(modelId, name); });
	}
	// Advance skeletal animation before stepping physics so bone colliders and
	// constraints see the current evaluated pose in the same frame.
	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		auto& registry = m_Scene.RegistryGet();
		registry.EachEntity([&](Rune::EntityId entity) {
			auto* animation = registry.TryGet<Rune::AnimationComponent>(entity);
			if (!animation || !animation->Playing)
				return;
			const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(entity);
			if (!meshComponent)
				return;
			const Rune::ModelAsset* modelAsset = assets.ModelTryGet(meshComponent->Model);
			if (!modelAsset)
				return;

			const Rune::AssetId clipId = animation->Animation != Rune::INVALID_ASSET_ID
				? animation->Animation
				: modelAsset->primaryAnimationId;
			const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
			if (!clip || clip->duration <= 0.0f)
				return;

			animation->Time += ts * animation->Speed;
			if (animation->Loop)
			{
				animation->Time = std::fmod(animation->Time, clip->duration);
				if (animation->Time < 0.0f)
					animation->Time += clip->duration;
			}
			else
			{
				animation->Time = std::clamp(animation->Time, 0.0f, clip->duration);
			}
		});
	}
	if (m_IsPlaying)
	{
		m_LuaRuntime.Update(m_Scene, ts);
		m_GameplayModule.Update(ts);
	}
	else
	{
		m_GameplayReloadPollDelay += ts;
		if (m_GameplayReloadPollDelay >= 0.5f)
		{
			m_GameplayReloadPollDelay = 0.0f;
			m_GameplayModule.PollHotReload();
		}
	}
	if (m_IsPlaying && m_PhysicsWorld)
	{
		if (m_PhysicsPaused)
			m_PhysicsWorld->AccumulatorReset();
		else
			m_PhysicsWorld->Step(m_Scene, ts);
	}
}

void ClientLayer::OnRender()
{
}

void ClientLayer::OnRenderCommandBuffer(VkCommandBuffer commandBuffer)
{
	if (!m_ShowViewport || !m_ViewportRenderer || !m_ViewportRenderer->IsValid())
		return;
	m_ViewportRenderer->PhysicsDebugSettingsSet(m_PhysicsDebugSettings);
	const VkExtent2D extent = m_ViewportRenderer->ExtentGet();
	const float aspectRatio = extent.height > 0
		? static_cast<float>(extent.width) / static_cast<float>(extent.height)
		: 16.0f / 9.0f;
	m_ViewportRenderer->Render(commandBuffer, m_Scene,
		Rune::Application::Get().AssetRegistryGet(), ActiveCameraGet(aspectRatio));
}

void ClientLayer::OnImGuiRender()
{
	ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
	ImGuizmo::BeginFrame();

	const Rune::GuiInputFrame shortcuts = m_GuiInput.UpdateShortcuts(
		ImGui::GetIO(), !m_GizmoDragging && !m_InspectorEditActive);
	if (shortcuts.UndoPressed)
		UndoScene();
	if (shortcuts.RedoPressed)
		RedoScene();
	if (shortcuts.OpenPressed)
		OpenProject();
	if (shortcuts.SavePressed)
		SaveProject(false);
	if (shortcuts.SaveAsPressed)
		SaveProject(true);
	if (shortcuts.EscapePressed)
		Rune::Application::Get().WindowCreate({ "Menu", 800, 500 })->PushLayer<MenuLayer>();

	const auto visibilityMask = [this]() { return LayoutVisibilityMaskGet(); };
	const unsigned beforeMenuVisibility = visibilityMask();
	RenderMenuBar();
	RenderWorkspaceRibbon();
	const bool menuVisibilityChanged = visibilityMask() != beforeMenuVisibility;

	ImGui::DockSpaceOverViewport(WorkspaceDockSpaceIdGet(m_ActiveLayout), ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

	if (!m_LayoutInitialized)
	{
		if (!ApplyLayoutDock(m_ActiveLayout))
			BuildWorkspaceLayout(m_ActiveLayout, true);
		m_LayoutInitialized = true;
	}

	if (m_ResetLayoutRequested)
	{
		ApplyWorkspaceDefaults(m_ActiveLayout);
		SaveLayouts();
		m_LayoutDirty = true;
		m_ResetLayoutRequested = false;
	}

	if (m_LayoutDirty)
	{
		if (!ApplyLayoutDock(m_ActiveLayout))
			BuildWorkspaceLayout(m_ActiveLayout, true);
		m_LayoutDirty = false;
	}

	if (menuVisibilityChanged)
	{
		// Visibility toggles keep the current docking arrangement: panels that
		// were shown again return to their node, or join the central node when
		// they were never part of this layout's dock tree.
		SyncActiveLayoutMask();
		EnsurePanelsInDockSpace();
		CaptureLayoutDock(m_ActiveLayout);
		SaveLayouts();
	}
	const unsigned beforePanelsVisibility = visibilityMask();

	RenderSceneGraph();
	RenderViewport();
	RenderInspector();
	RenderPhysicsPanel();
	RenderThemeCustomize();

	// A panel opened from the Scene Graph or Inspector (for example a script
	// editor) needs to be docked before it is drawn for the first time this frame.
	if (visibilityMask() != beforePanelsVisibility)
	{
		SyncActiveLayoutMask();
		EnsurePanelsInDockSpace();
		CaptureLayoutDock(m_ActiveLayout);
		SaveLayouts();
	}
	const unsigned beforePanelCloseVisibility = visibilityMask();

	if (m_ShowConsole)
		m_ConsolePanel.Render(Rune::Application::Get().LoggerGet());
	if (m_ShowAssetDrawer)
	{
		m_AssetDrawer.Render(Rune::Application::Get().AssetRegistryGet(), m_Time, m_ShowAssetDrawer,
			[this](Rune::AssetId modelId, const std::string& name) { AddModelToScene(modelId, name); });
	}
	{
		Rune::AssetRegistry& scriptAssets = Rune::Application::Get().AssetRegistryGet();
		if (m_ShowScriptEditor)
		{
			if (m_FocusScriptEditorRequested)
			{
				ImGui::SetNextWindowFocus();
				m_FocusScriptEditorRequested = false;
			}
			m_ScriptEditorPanel.Render(scriptAssets, m_ShowScriptEditor, m_SelectedScript);
		}
		if (m_ShowNodeEditor)
		{
			if (m_FocusNodeEditorRequested)
			{
				ImGui::SetNextWindowFocus();
				m_FocusNodeEditorRequested = false;
			}
			m_NodeEditorPanel.Render(scriptAssets, m_ShowNodeEditor, m_SelectedScript);
		}
	}

	if (m_PhysicsRebuildPending && !ImGui::IsAnyItemActive() && m_PhysicsWorld)
	{
		m_PhysicsWorld->Rebuild(m_Scene);
		m_PhysicsRebuildPending = false;
	}

	if (visibilityMask() != beforePanelCloseVisibility)
	{
		SyncActiveLayoutMask();
		CaptureLayoutDock(m_ActiveLayout);
		SaveLayouts();
	}
}

bool ClientLayer::LoadProjectFromDirectory(const std::filesystem::path& projectDirectory, std::string& error)
{
	if (projectDirectory.empty())
	{
		error = "No project folder selected.";
		return false;
	}
	std::error_code ec;
	const std::filesystem::path canonical = std::filesystem::weakly_canonical(projectDirectory, ec);
	const std::filesystem::path normalized = ec ? projectDirectory.lexically_normal() : canonical;

	if (m_IsPlaying)
		StopScene();

	if (!Rune::ProjectDirectoriesEnsure(normalized, error))
		return false;

	Rune::ProjectFile project;
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (!Rune::ProjectLoad(normalized, project, m_Scene, assets, error))
		return false;

	m_ProjectDirectory = normalized;
	m_ProjectName = project.Name.empty() ? normalized.filename().string() : project.Name;
	m_ScriptEditorPanel.SetProjectDirectory(normalized);
	m_SelectedEntity = Rune::InvalidEntityId;
	m_SelectedMaterialEntity = Rune::InvalidEntityId;
	m_SelectedMaterial = Rune::INVALID_ASSET_ID;
	m_SelectedScript = Rune::INVALID_ASSET_ID;
	m_FocusScriptEditorRequested = false;
	m_FocusNodeEditorRequested = false;
	m_ContextEntity = Rune::InvalidEntityId;
	m_OpenEntityContextMenu = false;
	m_OpenConstraintContextMenu = false;
	m_OpenColliderContextMenu = false;
	ClearPhysicsSelection();
	m_History.Clear();
	SelectFirstEntity();
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);

	if (GetOwner())
		GetOwner()->GuiGet().LayoutFileSet(Rune::ProjectLayoutFileGet(normalized).string());
	LoadLayouts();
	m_LayoutInitialized = false;
	m_LayoutDirty = true;
	m_ResetLayoutRequested = false;
	m_FocusViewportRequested = true;
	return true;
}

void ClientLayer::CreateDefaultScene()
{
	m_Scene.Clear();
	ClearPhysicsSelection();
	m_SelectedEntity = Rune::InvalidEntityId;
	Rune::ProjectStarterSceneFill(m_Scene);
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
}

Rune::EntityId ClientLayer::AddModelToScene(Rune::AssetId modelId, const std::string& name)
{
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (modelId == Rune::INVALID_ASSET_ID || !assets.ModelIsReady(modelId))
		return Rune::InvalidEntityId;

	const std::string baseName = name.empty() ? std::string("Model") : name;
	std::string uniqueName = baseName;
	for (int suffix = 2; m_Scene.FindByName(uniqueName) != Rune::InvalidEntityId; ++suffix)
		uniqueName = baseName + " (" + std::to_string(suffix) + ")";

	Rune::EntityId parent = m_Scene.FindByName("Scene");
	if (parent != Rune::InvalidEntityId && !m_Scene.RegistryGet().Alive(parent))
		parent = Rune::InvalidEntityId;

	const Rune::EntityId entity = m_Scene.CreateEntity(uniqueName, parent);
	auto& registry = m_Scene.RegistryGet();
	registry.Emplace<Rune::MeshComponent>(entity, Rune::MeshComponent{ modelId, true });
	const Rune::ModelAsset* model = assets.ModelTryGet(modelId);
	if (model && (model->primaryAnimationId != Rune::INVALID_ASSET_ID ||
		model->primarySkeletonId != Rune::INVALID_ASSET_ID))
		registry.Emplace<Rune::AnimationComponent>(entity);

	SelectEntity(entity);
	m_FocusViewportRequested = true;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	RUNE_INFO("Added model '{}' to scene (asset #{})", uniqueName, modelId);
	return entity;
}

void ClientLayer::SelectEntity(Rune::EntityId entity)
{
	m_SelectedEntity = entity;
	ClearPhysicsSelection();
}

void ClientLayer::ClearPhysicsSelection()
{
	m_PhysicsSelection = PhysicsSelection::None;
	m_SelectedColliderIndex = -1;
	m_SelectedConstraintIndex = -1;
	m_SelectedBoneSkeletonSlot = -1;
	m_SelectedBoneIndex = -1;
}

void ClientLayer::SelectCollider(Rune::EntityId entity, int colliderIndex)
{
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Collider;
	m_SelectedColliderIndex = colliderIndex;
	m_SelectedConstraintIndex = -1;
	m_SelectedBoneSkeletonSlot = -1;
	m_SelectedBoneIndex = -1;
}

void ClientLayer::SelectConstraint(Rune::EntityId entity, int constraintIndex)
{
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Constraint;
	m_SelectedConstraintIndex = constraintIndex;
	m_SelectedColliderIndex = -1;
	m_SelectedBoneSkeletonSlot = -1;
	m_SelectedBoneIndex = -1;
}

void ClientLayer::SelectBone(Rune::EntityId entity, int skeletonSlot, int boneIndex)
{
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Bone;
	m_SelectedBoneSkeletonSlot = skeletonSlot;
	m_SelectedBoneIndex = boneIndex;
	m_SelectedColliderIndex = -1;
	m_SelectedConstraintIndex = -1;
}

void ClientLayer::ValidatePhysicsSelection()
{
	if (m_PhysicsSelection == PhysicsSelection::None)
		return;

	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(m_SelectedEntity))
	{
		ClearPhysicsSelection();
		return;
	}
	if (m_PhysicsSelection == PhysicsSelection::Bone)
	{
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
		const Rune::ModelAsset* model = mesh
			? Rune::Application::Get().AssetRegistryGet().ModelTryGet(mesh->Model)
			: nullptr;
		const Rune::SkeletonAsset* skeleton = nullptr;
		if (model && m_SelectedBoneSkeletonSlot >= 0 &&
			m_SelectedBoneSkeletonSlot < static_cast<int>(model->skeletonIds.size()))
		{
			skeleton = Rune::Application::Get().AssetRegistryGet().SkeletonTryGet(
				model->skeletonIds[static_cast<std::size_t>(m_SelectedBoneSkeletonSlot)]);
		}
		if (!skeleton || m_SelectedBoneIndex < 0 ||
			m_SelectedBoneIndex >= static_cast<int>(skeleton->joints.size()))
		{
			ClearPhysicsSelection();
		}
		return;
	}
	const auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_SelectedEntity);
	if (!body)
	{
		ClearPhysicsSelection();
		return;
	}
	if (m_PhysicsSelection == PhysicsSelection::Collider &&
		(m_SelectedColliderIndex < 0 || m_SelectedColliderIndex >= static_cast<int>(body->Colliders.size())))
	{
		ClearPhysicsSelection();
	}
	else if (m_PhysicsSelection == PhysicsSelection::Constraint &&
		(m_SelectedConstraintIndex < 0 || m_SelectedConstraintIndex >= static_cast<int>(body->Constraints.size())))
	{
		ClearPhysicsSelection();
	}
}

void ClientLayer::SelectFirstEntity()
{
	Rune::EntityId target = m_Scene.FindByName("Kobold");
	if (target == Rune::InvalidEntityId && !m_Scene.RootsGet().empty())
		target = m_Scene.RootsGet().front();
	SelectEntity(target);
}


void ClientLayer::PlayScene()
{
	if (m_IsPlaying)
		return;

	if (m_InspectorEditActive)
	{
		m_History.Commit(m_Scene, m_SelectedEntity);
		m_InspectorEditActive = false;
	}
	if (m_GizmoDragging)
	{
		m_History.Commit(m_Scene, m_SelectedEntity);
		m_GizmoDragging = false;
	}

	m_PlaySnapshot = m_History.Capture(m_Scene, m_SelectedEntity);
	m_Scene.RegistryGet().EachEntity([&](Rune::EntityId entity) {
		if (auto* animation = m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(entity);
			animation && animation->Playing)
			animation->Time = 0.0f;
	});
	m_IsPlaying = true;
	m_PhysicsPaused = false;
	m_GuiInput.ResetDrag();
	m_LuaRuntime.BeginPlay(m_Scene);
	m_GameplayModule.BeginPlay(m_Scene);
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	RUNE_INFO("Play mode started");
}

void ClientLayer::StopScene()
{
	if (!m_IsPlaying)
		return;

	m_LuaRuntime.EndPlay();
	m_GameplayModule.EndPlay();

	std::unordered_map<Rune::EntityId, Rune::EntityId> remap;
	if (m_PlaySnapshot.Data.empty() || !m_Scene.LoadFromString(m_PlaySnapshot.Data, &remap))
	{
		RUNE_ERROR("Failed to restore scene after play mode");
	}
	else
	{
		const auto it = remap.find(m_PlaySnapshot.Selected);
		m_SelectedEntity = it != remap.end() ? it->second : Rune::InvalidEntityId;
	}
	ClearPhysicsSelection();

	m_IsPlaying = false;
	m_PhysicsPaused = false;
	m_PlaySnapshot = {};
	m_GuiInput.ResetDrag();
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_FocusViewportRequested = true;
	RUNE_INFO("Play mode stopped");
}


void ClientLayer::TrackEditHistory(const Rune::SceneSnapshot& beforeFrame, bool& active)
{
	if (m_IsPlaying)
	{
		active = false;
		return;
	}

	const bool anyActive = ImGui::IsAnyItemActive();
	if (active)
	{
		if (!anyActive)
		{
			m_History.Commit(m_Scene, m_SelectedEntity);
			active = false;
		}
		return;
	}
	if (beforeFrame.Data.empty())
		return;

	const Rune::SceneSnapshot afterFrame = m_History.Capture(m_Scene, m_SelectedEntity);
	const bool changed = beforeFrame.Data != afterFrame.Data;
	if (changed && anyActive)
	{
		m_History.Begin(beforeFrame);
		active = true;
	}
	else if (changed)
	{
		m_History.Record(beforeFrame, m_Scene, m_SelectedEntity);
	}
}


void ClientLayer::UndoScene()
{
	if (m_History.IsEditing())
	{
		m_History.Commit(m_Scene, m_SelectedEntity);
		m_InspectorEditActive = false;
		m_GizmoDragging = false;
	}

	if (!m_History.Undo(m_Scene, m_SelectedEntity))
		return;
	ClearPhysicsSelection();

	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	RUNE_INFO("Undo");
}

void ClientLayer::RedoScene()
{
	if (m_History.IsEditing())
	{
		m_History.Cancel();
		m_InspectorEditActive = false;
		m_GizmoDragging = false;
	}

	if (!m_History.Redo(m_Scene, m_SelectedEntity))
		return;
	ClearPhysicsSelection();

	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	RUNE_INFO("Redo");
}