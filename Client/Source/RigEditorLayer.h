#pragma once
#include <vulkan/vulkan.h>
#include <memory>
#include <string>
#include <vector>
#include "Layer.h"
#include "ECS/Entity.h"
#include "ECS/Components.h"
#include "Assets/AssetTypes.h"
#include "Editor/EditorCamera.h"
#include "Editor/CharacterWidgets.h"
#include "GUI/GuiInput.h"
#include "Input/InputSystem.h"
#include "imgui.h"

struct ImVec2;

namespace Rune
{
	class ViewportRenderer;
	struct ViewportCamera;
}

class ClientLayer;

// Owns the dedicated Asset Editor window for one rigged entity: dockable
// Hierarchy, Viewport, Inspector, and combined Animation Graph panels, with
// named dock layouts.
class RigEditorLayer : public Rune::Layer
{
public:
	RigEditorLayer(ClientLayer& owner, Rune::EntityId entity);
	~RigEditorLayer() override;

	void OnUpdate(float ts) override;
	void OnRenderCommandBuffer(VkCommandBuffer commandBuffer) override;
	void OnImGuiRender() override;

	void ConfigureContext();
	void OpenEntity(Rune::EntityId entity);
	void DetachOwner();
	void SelectCharacterTab(int tabIndex);
	void SelectBoneByName(const std::string& name);
	void SelectPanelByName(const std::string& name);
	void SelectLayoutByName(const std::string& name);
	void SetPreviewCharacter(bool enabled);

private:
	struct RigSnapshot
	{
		bool Valid = false;
		Rune::AssetId SkeletonId = Rune::INVALID_ASSET_ID;
		Rune::SkeletonAsset Skeleton;
		std::string SceneText;
		std::vector<Rune::InputAction> InputActions;
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int SelectedBone = -1;
	};

	void RenderHierarchyPanel();
	void RenderViewportPanel();
	void RenderInspectorPanel();
	void RenderIkSolverSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderPhysicsSolverSection();
	void RenderRigConstraintSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderSocketSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderControlBindingSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId, int boneIndex);
	void RenderAnimationControllerSection(const Rune::ModelAsset* model);
	void RenderAnimationGraphPanel();
	void RenderAnimationStateGraphSection(Rune::AnimationComponent& animation, bool& changed);
	void RenderAnimationEventGraphSection(Rune::AnimationComponent& animation, bool& changed);
	void RenderAnimationTimelinePanel();
	void RenderAnimationTimelineWidget(Rune::AnimationComponent& animation, const Rune::ModelAsset* model, bool& changed);
	void RenderTransitionInlineEditor(Rune::AnimationComponent& animation, int transitionIndex, bool& changed);
	void RenderLayerMaskPainter(Rune::AnimationLayer& layer, const Rune::SkeletonAsset& skeleton,
		const Rune::ModelAsset* model, bool& changed);

	// Asset-oriented panels (work for rigged and non-rigged meshes).
	void RenderAssetBrowserPanel();
	void RenderAssetOverviewPanel();
	void RenderMaterialsPanel();
	void RenderMaterialsTextureSection(Rune::AssetId materialId);
	void RenderCharacterPanel();
	void RenderPhysicsPanel();
	void RenderInputPanel();
	void RenderValidationPanel();

	enum class AssetKind
	{
		None,
		Model,
		Skeleton,
		Material,
		Texture,
		Animation,
		Script,
	};
	void SelectInspectedAsset(AssetKind kind, Rune::AssetId id);
	Rune::AssetId OwnerModelOfAsset(AssetKind kind, Rune::AssetId id) const;
	Rune::EntityId FindEntityForModel(Rune::AssetId modelId) const;
	void OpenAssetInEditor();
	bool OpenModelAsset(Rune::AssetId modelId, Rune::AssetId skeletonId = Rune::INVALID_ASSET_ID,
		Rune::AssetId animationId = Rune::INVALID_ASSET_ID, Rune::AssetId materialId = Rune::INVALID_ASSET_ID);
	void ReleaseMaterialPreview();
	void RenderCharacterSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderHumanoidSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderInputActionsSection();
	void RenderValidationSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId);
	void RenderCharacterFootConfig(const char* label, Rune::CharacterFootIkConfig& foot,
		const Rune::SkeletonAsset& skeleton, const Rune::CharacterFootIkState* state = nullptr);
	void RenderRigBoneNode(const Rune::SkeletonAsset& skeleton, int jointIndex,
		const std::vector<std::vector<int>>& children);
	void AcceptRigBoneDrop(int jointIndex);
	void ReparentBone(int boneIndex, int newParentBoneIndex);
	void AddBone(int parentIndex);
	void DeleteBone(int boneIndex);
	void RemapSkeletonReferences(Rune::AssetId skeletonId, const std::vector<int>& oldToNew);
	void FrameInViewport();
	void PickBoneInViewport(const ImVec2& imageMin, const ImVec2& imageSize, Rune::ViewportCamera& camera);
	void RebuildPhysics();
	void ClearPhysicsPreview();
	RigSnapshot CaptureSnapshot() const;
	void ApplySnapshot(const RigSnapshot& snapshot);
	void HistoryPushCurrent();
	void HistoryPushLastIdle();
	void HistoryUndo();
	void HistoryRedo();
	const Rune::ModelAsset* ModelGet() const;
	const Rune::SkeletonAsset* SkeletonGet() const;
	Rune::AssetId SkeletonIdGet() const;

	// Asset Editor docking layout (Hierarchy, Viewport, Inspector, Animation Graph).
	struct AssetDockNode
	{
		bool Split = false;
		bool Horizontal = true;
		float Ratio = 0.5f;
		int First = -1;
		int Second = -1;
		std::vector<std::string> Windows;
	};
	struct AssetLayout
	{
		uint32_t Id = 0;
		std::string Name;
		unsigned VisibilityMask = 0;
		std::vector<AssetDockNode> DockNodes;
	};
	ImGuiID AssetDockSpaceIdGet(size_t layoutIndex) const;
	unsigned AssetLayoutVisibilityMaskGet() const;
	void AssetLayoutVisibilityApply(unsigned mask);
	void SyncActiveAssetLayoutMask();
	void LoadAssetLayouts();
	void SaveAssetLayouts();
	std::string AssetLayoutsFilePathGet() const;
	void BuildAssetLayout(size_t layoutIndex, bool force = false);
	bool ApplyAssetLayoutDock(size_t layoutIndex);
	bool CaptureAssetLayoutDock(size_t layoutIndex);
	void EnsureAssetPanelsInDockSpace();
	void ResetAssetLayoutDefaults(size_t layoutIndex);
	void SwitchAssetLayout(size_t layoutIndex);
	void AddAssetLayout(const std::string& name);
	void RenameAssetLayout(size_t layoutIndex, const std::string& name);
	void DeleteAssetLayout(size_t layoutIndex);
	void RenderAssetEditorMenuBar(bool& requestUndo, bool& requestRedo);
	void RenderAssetEditorToolbar(bool& requestUndo, bool& requestRedo);
	void RenderAssetEditorLayoutRibbon();

	ClientLayer* m_Owner = nullptr;
	Rune::EntityId m_EntityId = Rune::InvalidEntityId;
	int m_SkeletonSlot = -1;
	int m_SelectedBone = -1;
	int m_ExpandBone = -1;
	int m_PendingSource = -1;
	int m_PendingTarget = -1;
	bool m_PendingReparent = false;
	int m_PendingAddBoneParent = -2; // -2 = none, -1 = root, >= 0 = child of bone
	int m_PendingDeleteBone = -1;
	int m_RenameBone = -1;
	char m_RenameBuffer[128]{};
	bool m_FocusRename = false;
	bool m_ShowHierarchy = true;
	bool m_ShowViewport = true;
	bool m_ShowInspector = true;
	bool m_ShowAnimationGraph = true;
	bool m_ShowTimeline = true;
	bool m_ShowAssetOverview = true;
	bool m_ShowAssetBrowser = true;
	bool m_ShowMaterials = true;
	bool m_ShowCharacter = true;
	bool m_ShowPhysics = true;
	bool m_ShowInput = true;
	bool m_ShowValidation = true;
	AssetKind m_InspectedAssetKind = AssetKind::None;
	Rune::AssetId m_InspectedAssetId = Rune::INVALID_ASSET_ID;
	int m_AssetBrowserFilter = 0;
	char m_AssetSearch[64]{};
	Rune::AssetId m_MaterialSelected = Rune::INVALID_ASSET_ID;
	Rune::AssetId m_MaterialTextureSelected = Rune::INVALID_ASSET_ID;
	VkDescriptorSet m_MaterialPreviewDescriptor = VK_NULL_HANDLE;
	VkImageView m_MaterialPreviewView = VK_NULL_HANDLE;
	Rune::AssetId m_MaterialPreviewId = Rune::INVALID_ASSET_ID;
	std::string m_AssetActionStatus;
	std::string m_FocusPanelRequest;
	std::string m_PendingAssetPanelName;
	std::string m_PendingAssetLayoutName;
	char m_GraphSearch[64]{};
	bool m_GraphSnapToGrid = false;
	bool m_GraphShowDebug = true;
	bool m_GraphBoxSelecting = false;
	ImVec2 m_GraphBoxStart{};
	ImVec2 m_GraphBoxEnd{};
	std::vector<int> m_GraphSelectedStateSet;
	std::vector<Rune::AnimationState> m_GraphClipboardStates;
	std::vector<Rune::AnimationTransition> m_GraphClipboardTransitions;
	std::vector<Rune::AnimationEventBinding> m_GraphClipboardBindings;
	int m_LayerMaskBrushValue = 1;
	float m_LayerMaskBrushRadius = 18.0f;
	char m_GraphEmitPayload[128]{};
	std::vector<AssetLayout> m_AssetLayouts;
	size_t m_ActiveAssetLayout = 0;
	uint32_t m_NextAssetLayoutId = 3;
	char m_AssetLayoutNameBuffer[64]{};
	bool m_AssetLayoutAdding = false;
	bool m_AssetLayoutFocusName = false;
	bool m_AssetLayoutsLoaded = false;
	bool m_AssetLayoutInitialized = false;
	bool m_AssetLayoutDirty = false;
	bool m_AssetLayoutResetRequested = false;
	bool m_ShowBones = true;
	bool m_ShowIkLinks = true;
	bool m_ShowSockets = true;
	bool m_ShowRigConstraints = true;
	bool m_ShowSolverBones = true;
	bool m_ShowControlShapes = true;
	bool m_ShowCharacterDebug = true;
	bool m_PreviewPhysics = false;
	bool m_PreviewCharacter = false;
	bool m_PreviewFramed = false;
	bool m_GizmoLocal = false;
	bool m_ColliderGizmo = false;
	int m_GizmoOperation = 0; // 0 translate, 1 rotate, 2 scale
	bool m_DragEditActive = false;
	char m_NewActionName[64]{};
	int m_NewActionType = 0;
	int m_CaptureAction = -1;
	int m_CaptureBinding = -1;
	int m_CaptureCompositeAction = -1;
	int m_CaptureCompositeKey = -1;
	char m_NewContextName[64]{};
	char m_DeviceProfileName[64]{ "Default" };
	char m_NewStateName[64]{ "New State" };
	char m_NewParameterName[64]{ "Parameter" };
	char m_NewTransitionName[64]{};
	char m_NewSocketName[64]{ "Socket" };
	int m_PendingCharacterTab = -1;
	int m_GraphDragState = -1;
	int m_GraphSelectedState = -1;
	int m_GraphSelectedTransition = -1;
	int m_GraphLinkSource = -1;
	bool m_GraphLinkMode = false;
	int m_GraphViewMode = 0; // 0 Both, 1 State Graph, 2 Event Graph
	float m_StateGraphPanX = 0.0f;
	float m_StateGraphPanY = 0.0f;
	float m_StateGraphZoom = 1.0f;
	bool m_FocusAnimationGraphRequested = false;
	bool m_EventGraphLinkMode = false;
	bool m_EventGraphLinkSourceValid = false;
	Rune::AnimationEventSourceType m_EventGraphLinkSourceType = Rune::AnimationEventSourceType::StateEnter;
	std::string m_EventGraphLinkSourceState;
	int m_EventGraphLinkSourceTransition = -1;
	int m_EventGraphSelectedEvent = -1;
	int m_EventGraphSelectedEdge = -1;
	bool m_EventGraphSelectedSource = false;
	Rune::AnimationEventSourceType m_EventGraphSelectedSourceType = Rune::AnimationEventSourceType::StateEnter;
	std::string m_EventGraphSelectedSourceState;
	int m_EventGraphSelectedSourceTransition = -1;
	int m_EventGraphDragEvent = -1;
	std::size_t m_TelemetryEventCursor = 0;
	bool m_PendingCharacterSetup = false;
	int m_PendingCharacterPreset = 0;
	std::string m_CharacterSetupReport;
	char m_CharacterPresetPath[260]{};
	char m_TelemetryExportPath[260]{ "character_telemetry.csv" };
	Rune::AssetId m_RetargetSourceModel = Rune::INVALID_ASSET_ID;
	int m_RetargetSourceSkeletonSlot = 0;
	Rune::AssetId m_RetargetSourceClip = Rune::INVALID_ASSET_ID;
	float m_RetargetSampleRate = 30.0f;
	float m_RetargetRootScale = 0.0f;
	bool m_RetargetRootTranslation = true;
	std::string m_RetargetReport;
	CharacterUi::TelemetryBuffer m_CharacterTelemetry;
	RigSnapshot m_LastIdleSnapshot;
	std::vector<RigSnapshot> m_UndoStack;
	std::vector<RigSnapshot> m_RedoStack;

	Rune::EditorCamera m_Camera;
	std::unique_ptr<Rune::ViewportRenderer> m_ViewportRenderer;
	Rune::GuiInput m_GuiInput;
	VkDescriptorSet m_ViewportTexture = VK_NULL_HANDLE;
};
