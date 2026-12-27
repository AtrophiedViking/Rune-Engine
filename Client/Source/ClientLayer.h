#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "Layer.h"
#include "Assets/AssetTypes.h"
#include "Renderer/Core/PhysicsDebugSettings.h"
#include "ECS/Resource/Scene.h"
#include "ECS/Components.h"
#include "imgui.h"
#include "Editor/EditorCamera.h"
#include "Editor/EditorHistory.h"
#include "GUI/GuiInput.h"
#include "Panels/AssetDrawerPanel.h"
#include "Panels/ConsolePanel.h"
#include "Panels/NodeEditorPanel.h"
#include "Panels/ScriptEditorPanel.h"
#include "Scripting/GameplayModule.h"
#include "Scripting/LuaScriptRuntime.h"

namespace Rune
{
	class ViewportRenderer;
	class PhysicsWorld;
}

class ClientLayer : public Rune::Layer
{
public:
	ClientLayer(const std::filesystem::path& projectDirectory);
	~ClientLayer() override;

	void OnUpdate(float ts) override;
	void OnRender() override;
	void OnRenderCommandBuffer(VkCommandBuffer commandBuffer) override;
	void OnImGuiRender() override;

private:
	enum class GizmoOperation
	{
		Translate,
		Rotate,
		Scale,
	};

	// Saved docking arrangement for a layout. Nodes are stored in preorder
	// (index 0 is the root); leaves hold the window names docked in that node.
	struct LayoutDockNode
	{
		bool Split = false;
		bool Horizontal = true;
		float Ratio = 0.5f;
		int First = -1;
		int Second = -1;
		std::vector<std::string> Windows;
	};

	// Editor layouts are named workspaces: panel visibility plus a saved
	// docking arrangement. Built-in layouts use stable ids 0 (Scene) and
	// 1 (Animation); custom layouts get ids >= 2.
	struct Layout
	{
		uint32_t Id = 0;
		std::string Name;
		unsigned VisibilityMask = 0;
		std::vector<LayoutDockNode> DockNodes;
	};

	enum class PhysicsSelection
	{
		None,
		Collider,
		Constraint,
		Bone,
	};

	struct BoneDragInfo
	{
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int SkeletonSlot = 0;
		int BoneIndex = -1;
	};

	void BuildWorkspaceLayout(size_t layoutIndex, bool force = false);
	void ApplyWorkspaceDefaults(size_t layoutIndex);
	ImGuiID WorkspaceDockSpaceIdGet(size_t layoutIndex) const;
	const char* WorkspaceNameGet(size_t layoutIndex) const;
	void SwitchWorkspace(size_t layoutIndex);
	void RenderWorkspaceRibbon();
	unsigned LayoutVisibilityMaskGet() const;
	void LayoutVisibilityApply(unsigned mask);
	void SyncActiveLayoutMask();
	void CaptureLayoutDock(size_t layoutIndex);
	bool ApplyLayoutDock(size_t layoutIndex);
	void EnsurePanelsInDockSpace();
	void LoadLayouts();
	void SaveLayouts();
	std::string LayoutsFilePathGet() const;
	void AddLayout(const std::string& name);
	void RenameLayout(size_t layoutIndex, const std::string& name);
	void DeleteLayout(size_t layoutIndex);
	void CreateDefaultScene();
	bool LoadProjectFromDirectory(const std::filesystem::path& projectDirectory, std::string& error);
	Rune::EntityId AddModelToScene(Rune::AssetId modelId, const std::string& name);
	void SelectFirstEntity();
	void RenderMenuBar();
	void RenderThemeCustomize();
	void OpenProject();
	void SaveProject(bool saveAs);
	void RenderPhysicsDebugMenu();
	void RenderSceneGraph();
	void RenderEntityNode(Rune::EntityId entity);
	void RenderBoneNode(Rune::EntityId entity, int skeletonSlot, const Rune::SkeletonAsset& skeleton,
		int jointIndex, const std::vector<std::vector<int>>& children);
	void RenderEntityContextMenu();
	void RenderColliderContextMenu();
	void RenderConstraintContextMenu();
	void AttachScriptToEntity(Rune::EntityId entity, Rune::AssetId scriptId);
	void DetachScriptFromEntity(Rune::EntityId entity, Rune::AssetId scriptId);
	Rune::AssetId CreateLuaScriptForEntity(Rune::EntityId entity);
	Rune::AssetId CreateNodeGraphForEntity(Rune::EntityId entity);
	void AttachBehaviorToEntity(Rune::EntityId entity, const std::string& behavior);
	void DetachBehaviorFromEntity(Rune::EntityId entity, const std::string& behavior);
	void SelectScript(Rune::AssetId scriptId);
	void OpenGameplaySource();
	void AcceptEntityDrop(Rune::EntityId parent);
	void AcceptBodyRefDrop(Rune::EntityId ownerEntity, const Rune::PhysicsBodyRef& targetRef,
		int existingConstraintIndex = -1, bool existingBodyA = false);
	void AcceptBoneDrop(Rune::EntityId entity, int skeletonSlot, int jointIndex);
	void AcceptConstraintGroupDrop(Rune::EntityId entity);
	void ReparentEntity(Rune::EntityId child, Rune::EntityId parent);
	void SetEntityMesh(Rune::EntityId entity, Rune::AssetId modelId);
	void AddColliderToEntity(Rune::EntityId entity, Rune::ColliderType shape, Rune::ColliderTarget target = Rune::ColliderTarget::Entity);
	void AddConstraintToEntity(Rune::EntityId entity, Rune::ConstraintType type);
	void RemoveColliderFromEntity(Rune::EntityId entity, int colliderIndex, bool recordHistory = true);
	void RemoveConstraintFromEntity(Rune::EntityId entity, int constraintIndex, bool recordHistory = true);
	void RenderViewport();
	void RenderViewportToolbar();
	void FrameSelectedInViewport();
	Rune::ViewportCamera ActiveCameraGet(float aspectRatio) const;
	void PlayScene();
	void StopScene();
	void RenderInspector();
	void RenderSelectedMaterialEditor();
	std::vector<Rune::AssetId> EntityMaterialIdsGet(Rune::EntityId entity) const;
	void SelectMaterial(Rune::EntityId entity, Rune::AssetId materialId);
	void RenderPhysicsControls();
	void RenderSelectedPhysicsInspector();
	void SelectEntity(Rune::EntityId entity);
	void ClearPhysicsSelection();
	void SelectCollider(Rune::EntityId entity, int colliderIndex);
	void SelectConstraint(Rune::EntityId entity, int constraintIndex);
	void SelectBone(Rune::EntityId entity, int skeletonSlot, int boneIndex);
	void ValidatePhysicsSelection();
	bool ResolveBoneBodyRef(const BoneDragInfo& bone, Rune::PhysicsBodyRef& resolved, bool& needsCollider) const;
	Rune::PhysicsBodyRef EnsureBoneCollider(const BoneDragInfo& bone);
	bool CreateConstraintBetweenBodies(Rune::EntityId ownerEntity, const Rune::PhysicsBodyRef& bodyA, const Rune::PhysicsBodyRef& bodyB,
		const BoneDragInfo* boneA = nullptr, const BoneDragInfo* boneB = nullptr);
	bool SetConstraintEndpoint(Rune::EntityId ownerEntity, int constraintIndex, bool bodyA, const Rune::PhysicsBodyRef& endpoint,
		const BoneDragInfo* endpointBone = nullptr);
	bool MoveConstraintToEntity(Rune::EntityId ownerEntity, int constraintIndex, Rune::EntityId targetEntity);
	void ReparentBone(Rune::EntityId entity, int skeletonSlot, int boneIndex, int newParentBoneIndex);
	void RenderPhysicsPanel();
	void TrackEditHistory(const Rune::SceneSnapshot& beforeFrame, bool& active);
	void DeleteSelectedEntity();
	void UndoScene();
	void RedoScene();


	Rune::Scene m_Scene;
	Rune::EditorCamera m_EditorCamera;
	Rune::GuiInput m_GuiInput;
	Rune::ConsolePanel m_ConsolePanel;
	Rune::AssetDrawerPanel m_AssetDrawer;
	Rune::ScriptEditorPanel m_ScriptEditorPanel;
	Rune::NodeEditorPanel m_NodeEditorPanel;
	Rune::LuaScriptRuntime m_LuaRuntime;
	Rune::GameplayModule m_GameplayModule;
	Rune::AssetId m_SelectedScript = Rune::INVALID_ASSET_ID;
	bool m_FocusScriptEditorRequested = false;
	bool m_FocusNodeEditorRequested = false;
	float m_GameplayReloadPollDelay = 0.0f;
	Rune::SceneSnapshot m_PlaySnapshot;
	Rune::EntityId m_SelectedEntity = Rune::InvalidEntityId;
	Rune::EntityId m_SelectedMaterialEntity = Rune::InvalidEntityId;
	Rune::AssetId m_SelectedMaterial = Rune::INVALID_ASSET_ID;
	PhysicsSelection m_PhysicsSelection = PhysicsSelection::None;
	int m_SelectedColliderIndex = -1;
	int m_SelectedConstraintIndex = -1;
	int m_SelectedBoneSkeletonSlot = -1;
	int m_SelectedBoneIndex = -1;
	std::vector<glm::mat4> m_BonePoseWorlds;
	Rune::EntityId m_ContextEntity = Rune::InvalidEntityId;
	bool m_OpenEntityContextMenu = false;
	Rune::EntityId m_ContextConstraintEntity = Rune::InvalidEntityId;
	int m_ContextConstraintIndex = -1;
	bool m_OpenConstraintContextMenu = false;
	Rune::EntityId m_ContextColliderEntity = Rune::InvalidEntityId;
	int m_ContextColliderIndex = -1;
	bool m_OpenColliderContextMenu = false;
	BoneDragInfo m_PendingBoneSource;
	BoneDragInfo m_PendingBoneTarget;
	BoneDragInfo m_ExpandBone;
	bool m_PendingBoneReparent = false;
	std::unique_ptr<Rune::ViewportRenderer> m_ViewportRenderer;
	std::unique_ptr<Rune::PhysicsWorld> m_PhysicsWorld;
	VkDescriptorSet m_ViewportTexture = VK_NULL_HANDLE;
	std::vector<Layout> m_Layouts;
	size_t m_ActiveLayout = 0;
	uint32_t m_NextLayoutId = 2;
	char m_LayoutNameBuffer[64] = {};
	bool m_AddingLayout = false;
	bool m_FocusLayoutName = false;
	bool m_LayoutInitialized = false;
	bool m_LayoutDirty = false;
	bool m_ShowViewport = true;
	bool m_ShowInspector = true;
	bool m_ShowSceneGraph = true;
	bool m_ShowConsole = true;
	bool m_ShowAssetDrawer = true;
	bool m_ShowScriptEditor = true;
	bool m_ShowNodeEditor = true;
	bool m_ShowPhysicsPanel = false;
	bool m_ShowThemeCustomize = false;
	bool m_ShowGizmo = true;
	std::filesystem::path m_ProjectDirectory;
	std::string m_ProjectName;
	Rune::PhysicsDebugSettings m_PhysicsDebugSettings;
	bool m_IsPlaying = false;
	bool m_PhysicsPaused = false;
	bool m_PhysicsRebuildPending = false;
	bool m_ResetLayoutRequested = false;
	GizmoOperation m_GizmoOperation = GizmoOperation::Translate;
	bool m_GizmoSnap = false;
	bool m_GizmoLocal = false;
	bool m_GizmoDragging = false;
	bool m_InspectorEditActive = false;
	bool m_FocusViewportRequested = false;
	Rune::EditorHistory m_History;
	float m_Time = 0.0f;
};
