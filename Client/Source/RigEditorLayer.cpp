#include "RigEditorLayer.h"
#include "ClientLayer.h"
#include "Application-Client.h"
#include "Window.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ProjectFile.h"
#include "Animation/AnimationSampler.h"
#include "Animation/RigRuntime.h"
#include "Character/CharacterRuntime.h"
#include "Input/InputSystem.h"
#include "Editor/MaterialWidgets.h"
#include "Physics/PhysicsWorld.h"
#include "Physics/PhysicsColliderUtils.h"
#include "Physics/PhysicsSolverBuilder.h"
#include "Physics/PhysicsSolverUtils.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "log/log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_vulkan.h"
#include "ImGuizmo.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>

namespace
{
	namespace CU = CharacterUi;
	constexpr const char* RigBoneDragPayloadType = "RUNE_RIG_BONE";

	// Asset Editor dock identifiers and panel visibility bits.
	constexpr ImGuiID AssetDockSpaceBase = 0x41535345; // "ASSE"
	constexpr unsigned AssetBitHierarchy = 1u << 0;
	constexpr unsigned AssetBitViewport = 1u << 1;
	constexpr unsigned AssetBitInspector = 1u << 2;
	constexpr unsigned AssetBitAnimationGraph = 1u << 3;
	constexpr unsigned AssetBitTimeline = 1u << 4;
	constexpr unsigned AssetBitAssetOverview = 1u << 5;
	constexpr unsigned AssetBitAssetBrowser = 1u << 6;
	constexpr unsigned AssetBitMaterials = 1u << 7;
	constexpr unsigned AssetBitCharacter = 1u << 8;
	constexpr unsigned AssetBitPhysics = 1u << 9;
	constexpr unsigned AssetBitInput = 1u << 10;
	constexpr unsigned AssetBitValidation = 1u << 11;
	constexpr unsigned AssetBitAll = AssetBitHierarchy | AssetBitViewport | AssetBitInspector |
		AssetBitAnimationGraph | AssetBitTimeline | AssetBitAssetOverview | AssetBitAssetBrowser |
		AssetBitMaterials | AssetBitCharacter | AssetBitPhysics | AssetBitInput | AssetBitValidation;
	constexpr uint32_t AssetLayoutFileVersion = 2;

	std::string AssetTrimLayoutText(const std::string& text)
	{
		const size_t begin = text.find_first_not_of(" \t\r\n");
		if (begin == std::string::npos)
			return {};
		const size_t end = text.find_last_not_of(" \t\r\n");
		return text.substr(begin, end - begin + 1);
	}

	std::string AssetSanitizeLayoutName(const std::string& text)
	{
		std::string clean = AssetTrimLayoutText(text);
		for (char& c : clean)
		{
			if (c == '|' || c == '\n' || c == '\r')
				c = ' ';
		}
		return clean;
	}

	struct RigBoneDragPayload
	{
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int SkeletonSlot = 0;
		int BoneIndex = -1;
	};

	void DrawDropHighlight(ImU32 color = IM_COL32(255, 180, 60, 255))
	{
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
			color, 0.0f, 0, 2.0f);
	}

	bool CanReparentBone(const Rune::SkeletonAsset& skeleton, int boneIndex, int newParentIndex)
	{
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (boneIndex < 0 || boneIndex >= jointCount ||
			newParentIndex < 0 || newParentIndex >= jointCount ||
			boneIndex == newParentIndex)
		{
			return false;
		}
		if (skeleton.joints[static_cast<std::size_t>(boneIndex)].parent == newParentIndex)
			return false;

		int ancestor = newParentIndex;
		int guard = 0;
		while (ancestor >= 0 && ancestor < jointCount && guard++ <= jointCount)
		{
			if (ancestor == boneIndex)
				return false;
			ancestor = skeleton.joints[static_cast<std::size_t>(ancestor)].parent;
		}
		return true;
	}

	std::string BoneNameGet(const Rune::SkeletonAsset& skeleton, int index)
	{
		const Rune::SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(index)];
		return joint.name.empty() ? "Bone " + std::to_string(index) : joint.name;
	}

	bool CanDeleteBoneSubtree(const Rune::SkeletonAsset& skeleton, int boneIndex)
	{
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (boneIndex < 0 || boneIndex >= jointCount)
			return false;
		std::vector<int> stack{ boneIndex };
		while (!stack.empty())
		{
			const int current = stack.back();
			stack.pop_back();
			if (current < 0 || current >= jointCount)
				continue;
			const Rune::SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(current)];
			if (!joint.added)
				return false;
			for (int child = 0; child < jointCount; ++child)
			{
				if (skeleton.joints[static_cast<std::size_t>(child)].parent == current)
					stack.push_back(child);
			}
		}
		return true;
	}
}

RigEditorLayer::RigEditorLayer(ClientLayer& owner, Rune::EntityId entity)
	: m_Owner(&owner)
{
	m_ViewportRenderer = std::make_unique<Rune::ViewportRenderer>(Rune::Application::Get().RendererGet());
	OpenEntity(entity);
}

RigEditorLayer::~RigEditorLayer()
{
	if (m_ViewportTexture != VK_NULL_HANDLE)
	{
		ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
		m_ViewportTexture = VK_NULL_HANDLE;
	}
	ReleaseMaterialPreview();
	m_Owner = nullptr;
}

void RigEditorLayer::DetachOwner()
{
	m_Owner = nullptr;
}

void RigEditorLayer::OpenEntity(Rune::EntityId entity)
{
	if (!m_Owner)
		return;

	auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
	const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
	if (!model)
		return;

	int firstValidSlot = -1;
	for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
	{
		if (assets.SkeletonTryGet(model->skeletonIds[static_cast<std::size_t>(slot)]))
		{
			firstValidSlot = slot;
			break;
		}
	}

	m_EntityId = entity;
	m_SkeletonSlot = firstValidSlot;
	m_SelectedBone = -1;
	m_ExpandBone = -1;
	m_GraphSelectedState = -1;
	m_GraphSelectedTransition = -1;
	m_EventGraphSelectedEvent = -1;
	m_EventGraphSelectedEdge = -1;
	m_EventGraphSelectedSource = false;
	m_PendingSource = -1;
	m_PendingTarget = -1;
	m_PendingReparent = false;
	m_PendingAddBoneParent = -2;
	m_PendingDeleteBone = -1;
	m_RenameBone = -1;
	m_RenameBuffer[0] = '\0';
	m_FocusRename = false;
	m_PreviewPhysics = false;
	m_PreviewCharacter = false;
	m_PreviewFramed = false;
	m_CharacterSetupReport.clear();
	m_CharacterTelemetry.Clear();
	m_CaptureAction = -1;
	m_CaptureBinding = -1;
	m_UndoStack.clear();
	m_RedoStack.clear();
	m_DragEditActive = false;
	m_ColliderGizmo = false;

	if (auto* window = GetOwner())
	{
		const auto* name = registry.TryGet<Rune::NameComponent>(entity);
		const std::string title = "Asset Editor - " + std::string(name ? name->Name : "Entity");
		glfwSetWindowTitle(window->GetHandle(), title.c_str());
	}

	FrameInViewport();
	m_LastIdleSnapshot = CaptureSnapshot();
}

void RigEditorLayer::ConfigureContext()
{
	if (auto* window = GetOwner())
	{
		// Match the main editor theme. This context owns its own docking tree
		// (named layouts are persisted separately from the main editor layout).
		if (auto mainWindow = Rune::Application::Get().WindowGet())
		{
			window->GuiGet().ThemeCopyFrom(mainWindow->GuiGet());
		}
		ImGuiContext* previous = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext(window->GuiGet().ContextGet());
		ImGuiIO& io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
		io.IniFilename = nullptr;
		ImGui::SetCurrentContext(previous);
	}
}

ImGuiID RigEditorLayer::AssetDockSpaceIdGet(size_t layoutIndex) const
{
	const uint32_t layoutId = layoutIndex < m_AssetLayouts.size()
		? m_AssetLayouts[layoutIndex].Id
		: static_cast<uint32_t>(layoutIndex);
	return AssetDockSpaceBase + static_cast<ImGuiID>(layoutId);
}

unsigned RigEditorLayer::AssetLayoutVisibilityMaskGet() const
{
	return (m_ShowHierarchy ? AssetBitHierarchy : 0u) |
		(m_ShowViewport ? AssetBitViewport : 0u) |
		(m_ShowInspector ? AssetBitInspector : 0u) |
		(m_ShowAnimationGraph ? AssetBitAnimationGraph : 0u) |
		(m_ShowTimeline ? AssetBitTimeline : 0u) |
		(m_ShowAssetOverview ? AssetBitAssetOverview : 0u) |
		(m_ShowAssetBrowser ? AssetBitAssetBrowser : 0u) |
		(m_ShowMaterials ? AssetBitMaterials : 0u) |
		(m_ShowCharacter ? AssetBitCharacter : 0u) |
		(m_ShowPhysics ? AssetBitPhysics : 0u) |
		(m_ShowInput ? AssetBitInput : 0u) |
		(m_ShowValidation ? AssetBitValidation : 0u);
}

void RigEditorLayer::AssetLayoutVisibilityApply(unsigned mask)
{
	m_ShowHierarchy = (mask & AssetBitHierarchy) != 0;
	m_ShowViewport = (mask & AssetBitViewport) != 0;
	m_ShowInspector = (mask & AssetBitInspector) != 0;
	m_ShowAnimationGraph = (mask & AssetBitAnimationGraph) != 0;
	m_ShowTimeline = (mask & AssetBitTimeline) != 0;
	m_ShowAssetOverview = (mask & AssetBitAssetOverview) != 0;
	m_ShowAssetBrowser = (mask & AssetBitAssetBrowser) != 0;
	m_ShowMaterials = (mask & AssetBitMaterials) != 0;
	m_ShowCharacter = (mask & AssetBitCharacter) != 0;
	m_ShowPhysics = (mask & AssetBitPhysics) != 0;
	m_ShowInput = (mask & AssetBitInput) != 0;
	m_ShowValidation = (mask & AssetBitValidation) != 0;
}

void RigEditorLayer::SyncActiveAssetLayoutMask()
{
	if (m_ActiveAssetLayout >= m_AssetLayouts.size())
		return;
	const unsigned mask = AssetLayoutVisibilityMaskGet();
	if (m_AssetLayouts[m_ActiveAssetLayout].VisibilityMask != mask)
	{
		m_AssetLayouts[m_ActiveAssetLayout].VisibilityMask = mask;
		SaveAssetLayouts();
	}
}

std::string RigEditorLayer::AssetLayoutsFilePathGet() const
{
	if (m_Owner && !m_Owner->m_ProjectDirectory.empty())
	{
		return (Rune::ProjectLayoutsDirectoryGet(m_Owner->m_ProjectDirectory) /
			"asset-editor.layouts").string();
	}
	return "asset-editor.layouts";
}

void RigEditorLayer::LoadAssetLayouts()
{
	m_AssetLayoutsLoaded = true;
	m_AssetLayouts.clear();
	m_ActiveAssetLayout = 0;
	m_NextAssetLayoutId = 3;

	std::vector<AssetLayout> saved;
	uint32_t activeId = 0;
	uint32_t version = 0;
	std::ifstream in(AssetLayoutsFilePathGet());
	std::string line;
	while (std::getline(in, line))
	{
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
			line.pop_back();
		const size_t split = line.find('=');
		if (split == std::string::npos)
			continue;
		const std::string key = line.substr(0, split);
		const std::string value = line.substr(split + 1);
		if (key == "Version")
		{
			try { version = static_cast<uint32_t>(std::stoul(value)); }
			catch (...) {}
		}
		else if (key == "NextId")
		{
			try { m_NextAssetLayoutId = (std::max)(3u, static_cast<uint32_t>(std::stoul(value))); }
			catch (...) {}
		}
		else if (key == "ActiveId")
		{
			try { activeId = static_cast<uint32_t>(std::stoul(value)); }
			catch (...) {}
		}
		else if (key == "Layout")
		{
			const size_t first = value.find('|');
			const size_t second = first == std::string::npos ? std::string::npos : value.find('|', first + 1);
			if (first == std::string::npos || second == std::string::npos)
				continue;
			try
			{
				const uint32_t id = static_cast<uint32_t>(std::stoul(value.substr(0, first)));
				const unsigned mask = static_cast<unsigned>(std::stoul(value.substr(first + 1, second - first - 1)));
				std::string name = AssetSanitizeLayoutName(value.substr(second + 1));
				if (name.empty())
					name = "Layout";
				bool duplicate = false;
				for (const AssetLayout& existing : saved)
					duplicate |= existing.Id == id;
				if (!duplicate)
				{
					AssetLayout layout;
					layout.Id = id;
					layout.Name = name;
					layout.VisibilityMask = mask & AssetBitAll;
					saved.push_back(std::move(layout));
				}
			}
			catch (...) {}
		}
		else if (key == "Split" && !saved.empty())
		{
			int horizontal = 1;
			float ratio = 0.5f;
			int first = -1;
			int second = -1;
			if (std::sscanf(value.c_str(), "%d|%f|%d|%d", &horizontal, &ratio, &first, &second) == 4)
			{
				AssetDockNode node;
				node.Split = true;
				node.Horizontal = horizontal != 0;
				node.Ratio = std::clamp(ratio, 0.05f, 0.95f);
				node.First = first;
				node.Second = second;
				saved.back().DockNodes.push_back(std::move(node));
			}
		}
		else if (key == "Leaf" && !saved.empty())
		{
			AssetDockNode node;
			std::stringstream stream(value);
			std::string item;
			while (std::getline(stream, item, ','))
			{
				if (!item.empty())
					node.Windows.push_back(item);
			}
			saved.back().DockNodes.push_back(std::move(node));
		}
	}

	if (version != AssetLayoutFileVersion)
		saved.clear();
	if (saved.empty())
	{
		AssetLayout asset;
		asset.Id = 0;
		asset.Name = "Asset";
		asset.VisibilityMask = AssetBitAll;
		saved.push_back(asset);
		AssetLayout animation;
		animation.Id = 1;
		animation.Name = "Animation";
		animation.VisibilityMask = AssetBitAll;
		saved.push_back(animation);
		AssetLayout character;
		character.Id = 2;
		character.Name = "Character";
		character.VisibilityMask = AssetBitAll & ~AssetBitAnimationGraph;
		saved.push_back(character);
	}

	m_AssetLayouts = std::move(saved);
	for (const AssetLayout& layout : m_AssetLayouts)
		m_NextAssetLayoutId = (std::max)(m_NextAssetLayoutId, layout.Id + 1);
	for (size_t index = 0; index < m_AssetLayouts.size(); ++index)
	{
		if (m_AssetLayouts[index].Id == activeId)
		{
			m_ActiveAssetLayout = index;
			break;
		}
	}
	AssetLayoutVisibilityApply(m_AssetLayouts[m_ActiveAssetLayout].VisibilityMask);
}

void RigEditorLayer::SaveAssetLayouts()
{
	if (m_AssetLayouts.empty())
		return;
	const std::string path = AssetLayoutsFilePathGet();
	std::error_code ec;
	const std::filesystem::path parent = std::filesystem::path(path).parent_path();
	if (!parent.empty())
		std::filesystem::create_directories(parent, ec);
	std::ofstream out(path, std::ios::trunc);
	if (!out)
	{
		RUNE_WARN("Failed to save Asset Editor layouts to {}", path);
		return;
	}
	out << "Version=" << AssetLayoutFileVersion << "\n";
	out << "NextId=" << m_NextAssetLayoutId << "\n";
	const size_t activeIndex = (std::min)(m_ActiveAssetLayout, m_AssetLayouts.size() - 1);
	out << "ActiveId=" << m_AssetLayouts[activeIndex].Id << "\n";
	for (const AssetLayout& layout : m_AssetLayouts)
	{
		out << "Layout=" << layout.Id << "|" << layout.VisibilityMask << "|" <<
			AssetSanitizeLayoutName(layout.Name) << "\n";
		for (const AssetDockNode& node : layout.DockNodes)
		{
			if (node.Split)
			{
				char line[96];
				std::snprintf(line, sizeof(line), "Split=%d|%.4f|%d|%d\n",
					node.Horizontal ? 1 : 0, node.Ratio, node.First, node.Second);
				out << line;
			}
			else
			{
				out << "Leaf=";
				for (size_t index = 0; index < node.Windows.size(); ++index)
				{
					if (index > 0)
						out << ",";
					out << node.Windows[index];
				}
				out << "\n";
			}
		}
	}
}

void RigEditorLayer::BuildAssetLayout(size_t layoutIndex, bool force)
{
	const ImGuiID dockSpaceId = AssetDockSpaceIdGet(layoutIndex);
	if (!force && ImGui::DockBuilderGetNode(dockSpaceId) != nullptr)
		return;

	const uint32_t layoutId = layoutIndex < m_AssetLayouts.size() ? m_AssetLayouts[layoutIndex].Id : 0u;
	ImGui::DockBuilderRemoveNode(dockSpaceId);
	ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(dockSpaceId, ImGui::GetMainViewport()->WorkSize);

	auto dock = [](const char* name, bool visible, ImGuiID node)
	{
		if (visible && node != 0)
			ImGui::DockBuilderDockWindow(name, node);
	};
	ImGuiID centerNode = dockSpaceId;
	if (layoutId == 1)
	{
		// Animation: wide graph + timeline, viewport beside it, inspectors and
		// asset/specialist panels in the side columns.
		ImGuiID leftNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Left, 0.18f, &leftNode, &centerNode);
		dock("Hierarchy", m_ShowHierarchy, leftNode);
		dock("Asset Browser", m_ShowAssetBrowser, leftNode);
		dock("Asset Overview", m_ShowAssetOverview, leftNode);

		ImGuiID rightNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Right, 0.29f, &rightNode, &centerNode);
		dock("Inspector", m_ShowInspector, rightNode);
		dock("Materials", m_ShowMaterials, rightNode);
		dock("Validation", m_ShowValidation, rightNode);
		dock("Character", m_ShowCharacter, rightNode);
		dock("Physics", m_ShowPhysics, rightNode);
		dock("Input", m_ShowInput, rightNode);

		ImGuiID viewportNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Left, 0.40f, &viewportNode, &centerNode);
		ImGuiID timelineNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Down, 0.32f, &timelineNode, &centerNode);
		dock("Viewport", m_ShowViewport, viewportNode);
		dock("Animation Graph", m_ShowAnimationGraph, centerNode);
		dock("Timeline", m_ShowTimeline, timelineNode);
	}
	else if (layoutId == 2)
	{
		// Character: large viewport with character/physics/input tabs below.
		ImGuiID leftNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Left, 0.18f, &leftNode, &centerNode);
		dock("Hierarchy", m_ShowHierarchy, leftNode);
		dock("Asset Browser", m_ShowAssetBrowser, leftNode);
		dock("Asset Overview", m_ShowAssetOverview, leftNode);

		ImGuiID rightNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Right, 0.33f, &rightNode, &centerNode);
		dock("Inspector", m_ShowInspector, rightNode);
		dock("Materials", m_ShowMaterials, rightNode);
		dock("Validation", m_ShowValidation, rightNode);

		ImGuiID bottomNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Down, 0.44f, &bottomNode, &centerNode);
		dock("Viewport", m_ShowViewport, centerNode);
		dock("Character", m_ShowCharacter, bottomNode);
		dock("Physics", m_ShowPhysics, bottomNode);
		dock("Input", m_ShowInput, bottomNode);
		dock("Timeline", m_ShowTimeline, bottomNode);
		dock("Animation Graph", m_ShowAnimationGraph, bottomNode);
	}
	else
	{
		// Asset: hierarchy/asset browser left, inspector/materials right,
		// viewport centre with graph/timeline docked below.
		ImGuiID leftNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Left, 0.19f, &leftNode, &centerNode);
		ImGuiID leftBottomNode = 0;
		ImGui::DockBuilderSplitNode(leftNode, ImGuiDir_Down, 0.42f, &leftBottomNode, &leftNode);
		dock("Hierarchy", m_ShowHierarchy, leftNode);
		dock("Asset Browser", m_ShowAssetBrowser, leftBottomNode);
		dock("Asset Overview", m_ShowAssetOverview, leftBottomNode);

		ImGuiID rightNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Right, 0.32f, &rightNode, &centerNode);
		ImGuiID rightBottomNode = 0;
		ImGui::DockBuilderSplitNode(rightNode, ImGuiDir_Down, 0.48f, &rightBottomNode, &rightNode);
		dock("Inspector", m_ShowInspector, rightNode);
		dock("Materials", m_ShowMaterials, rightBottomNode);
		dock("Character", m_ShowCharacter, rightBottomNode);
		dock("Physics", m_ShowPhysics, rightBottomNode);
		dock("Input", m_ShowInput, rightBottomNode);
		dock("Validation", m_ShowValidation, rightBottomNode);

		ImGuiID bottomNode = 0;
		ImGui::DockBuilderSplitNode(centerNode, ImGuiDir_Down, 0.42f, &bottomNode, &centerNode);
		dock("Viewport", m_ShowViewport, centerNode);
		dock("Animation Graph", m_ShowAnimationGraph, bottomNode);
		dock("Timeline", m_ShowTimeline, bottomNode);
	}
	ImGui::DockBuilderFinish(dockSpaceId);
}

bool RigEditorLayer::ApplyAssetLayoutDock(size_t layoutIndex)
{
	if (layoutIndex >= m_AssetLayouts.size() || m_AssetLayouts[layoutIndex].DockNodes.empty())
		return false;
	const std::vector<AssetDockNode>& nodes = m_AssetLayouts[layoutIndex].DockNodes;
	const ImGuiID dockSpaceId = AssetDockSpaceIdGet(layoutIndex);
	ImGui::DockBuilderRemoveNode(dockSpaceId);
	ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(dockSpaceId, ImGui::GetMainViewport()->WorkSize);
	std::function<void(ImGuiID, int)> apply = [&](ImGuiID nodeId, int index)
	{
		if (index < 0 || index >= static_cast<int>(nodes.size()))
			return;
		const AssetDockNode& node = nodes[static_cast<std::size_t>(index)];
		if (node.Split && node.First >= 0 && node.Second >= 0)
		{
			ImGuiID first = 0;
			ImGuiID second = 0;
			ImGui::DockBuilderSplitNode(nodeId, node.Horizontal ? ImGuiDir_Left : ImGuiDir_Up,
				std::clamp(node.Ratio, 0.05f, 0.95f), &first, &second);
			apply(first, node.First);
			apply(second, node.Second);
		}
		else
		{
			for (const std::string& window : node.Windows)
				ImGui::DockBuilderDockWindow(window.c_str(), nodeId);
		}
	};
	apply(dockSpaceId, 0);
	ImGui::DockBuilderFinish(dockSpaceId);
	return true;
}

bool RigEditorLayer::CaptureAssetLayoutDock(size_t layoutIndex)
{
	if (layoutIndex >= m_AssetLayouts.size())
		return false;
	ImGuiDockNode* root = ImGui::DockBuilderGetNode(AssetDockSpaceIdGet(layoutIndex));
	if (!root)
		return false;

	std::vector<AssetDockNode> nodes;
	std::function<int(ImGuiDockNode*)> capture = [&](ImGuiDockNode* node) -> int
	{
		const int index = static_cast<int>(nodes.size());
		nodes.emplace_back();
		if (node->ChildNodes[0] && node->ChildNodes[1])
		{
			const int axis = node->SplitAxis == ImGuiAxis_X ? 0 : 1;
			const float firstSize = (std::max)(0.0f, node->ChildNodes[0]->SizeRef[axis]);
			const float secondSize = (std::max)(0.0f, node->ChildNodes[1]->SizeRef[axis]);
			const float total = firstSize + secondSize;
			AssetDockNode split;
			split.Split = true;
			split.Horizontal = node->SplitAxis == ImGuiAxis_X;
			split.Ratio = std::clamp(total > 0.0f ? firstSize / total : 0.5f, 0.05f, 0.95f);
			nodes[static_cast<std::size_t>(index)] = split;
			const int first = capture(node->ChildNodes[0]);
			const int second = capture(node->ChildNodes[1]);
			nodes[static_cast<std::size_t>(index)].First = first;
			nodes[static_cast<std::size_t>(index)].Second = second;
		}
		else
		{
			for (int w = 0; w < node->Windows.Size; ++w)
			{
				if (node->Windows[w] && node->Windows[w]->Name)
					nodes[static_cast<std::size_t>(index)].Windows.push_back(node->Windows[w]->Name);
			}
		}
		return index;
	};
	capture(root);

	const std::vector<AssetDockNode>& previous = m_AssetLayouts[layoutIndex].DockNodes;
	if (previous.size() == nodes.size())
	{
		bool compatible = true;
		for (size_t index = 0; index < nodes.size(); ++index)
			compatible &= previous[index].Split == nodes[index].Split;
		if (compatible)
		{
			for (size_t index = 0; index < nodes.size(); ++index)
			{
				if (nodes[index].Split)
					continue;
				for (const std::string& window : previous[index].Windows)
				{
					if (std::find(nodes[index].Windows.begin(), nodes[index].Windows.end(), window) ==
						nodes[index].Windows.end())
						nodes[index].Windows.push_back(window);
				}
			}
		}
	}

	bool changed = previous.size() != nodes.size();
	if (!changed)
	{
		for (size_t index = 0; index < nodes.size(); ++index)
		{
			const AssetDockNode& a = previous[index];
			const AssetDockNode& b = nodes[index];
			changed |= a.Split != b.Split || a.Horizontal != b.Horizontal ||
				std::abs(a.Ratio - b.Ratio) > 0.001f || a.First != b.First || a.Second != b.Second ||
				a.Windows != b.Windows;
		}
	}
	if (changed)
		m_AssetLayouts[layoutIndex].DockNodes = std::move(nodes);
	return changed;
}

void RigEditorLayer::EnsureAssetPanelsInDockSpace()
{
	if (m_ActiveAssetLayout >= m_AssetLayouts.size())
		return;
	const ImGuiID dockSpaceId = AssetDockSpaceIdGet(m_ActiveAssetLayout);
	ImGuiDockNode* root = ImGui::DockBuilderGetNode(dockSpaceId);
	if (!root)
		return;
	const struct PanelInfo
	{
		const char* Name;
		bool Visible;
	};
	const PanelInfo panels[] = {
		{ "Hierarchy", m_ShowHierarchy },
		{ "Viewport", m_ShowViewport },
		{ "Inspector", m_ShowInspector },
		{ "Animation Graph", m_ShowAnimationGraph },
		{ "Timeline", m_ShowTimeline },
		{ "Asset Overview", m_ShowAssetOverview },
		{ "Asset Browser", m_ShowAssetBrowser },
		{ "Materials", m_ShowMaterials },
		{ "Character", m_ShowCharacter },
		{ "Physics", m_ShowPhysics },
		{ "Input", m_ShowInput },
		{ "Validation", m_ShowValidation },
	};
	std::function<ImGuiDockNode*(ImGuiDockNode*, const char*)> findNodeWithWindow =
		[&](ImGuiDockNode* node, const char* windowName) -> ImGuiDockNode*
	{
		if (!node)
			return nullptr;
		for (int w = 0; w < node->Windows.Size; ++w)
		{
			if (node->Windows[w] && std::strcmp(node->Windows[w]->Name, windowName) == 0)
				return node;
		}
		if (ImGuiDockNode* found = findNodeWithWindow(node->ChildNodes[0], windowName))
			return found;
		return findNodeWithWindow(node->ChildNodes[1], windowName);
	};
	bool docked = false;
	for (const PanelInfo& panel : panels)
	{
		if (!panel.Visible)
			continue;
		ImGuiID windowDockId = 0;
		if (ImGuiWindow* window = ImGui::FindWindowByName(panel.Name))
			windowDockId = window->DockId;
		else if (ImGuiWindowSettings* settings = ImGui::FindWindowSettingsByID(ImHashStr(panel.Name)))
			windowDockId = settings->DockId;
		ImGuiDockNode* node = windowDockId != 0 ? ImGui::DockBuilderGetNode(windowDockId) : nullptr;
		if (node && ImGui::DockNodeGetRootNode(node) == root)
			continue;
		ImGuiDockNode* target = nullptr;
		if (!target)
			target = findNodeWithWindow(root, "Inspector");
		if (!target)
			target = findNodeWithWindow(root, "Animation Graph");
		if (!target)
			target = findNodeWithWindow(root, "Hierarchy");
		if (!target)
			target = ImGui::DockBuilderGetCentralNode(dockSpaceId);
		if (!target)
			target = root;
		ImGui::DockBuilderDockWindow(panel.Name, target->ID);
		docked = true;
	}
	if (docked)
		ImGui::DockBuilderFinish(dockSpaceId);
}

void RigEditorLayer::ResetAssetLayoutDefaults(size_t layoutIndex)
{
	m_ShowHierarchy = true;
	m_ShowViewport = true;
	m_ShowInspector = true;
	m_ShowAnimationGraph = true;
	m_ShowTimeline = true;
	m_ShowAssetOverview = true;
	m_ShowAssetBrowser = true;
	m_ShowMaterials = true;
	m_ShowCharacter = true;
	m_ShowPhysics = true;
	m_ShowInput = true;
	m_ShowValidation = true;
	if (layoutIndex < m_AssetLayouts.size())
	{
		m_AssetLayouts[layoutIndex].VisibilityMask = AssetLayoutVisibilityMaskGet();
		m_AssetLayouts[layoutIndex].DockNodes.clear();
	}
	m_AssetLayoutDirty = true;
	m_AssetLayoutInitialized = true;
}

void RigEditorLayer::SwitchAssetLayout(size_t layoutIndex)
{
	if (layoutIndex >= m_AssetLayouts.size() || layoutIndex == m_ActiveAssetLayout)
		return;
	CaptureAssetLayoutDock(m_ActiveAssetLayout);
	m_ActiveAssetLayout = layoutIndex;
	AssetLayoutVisibilityApply(m_AssetLayouts[layoutIndex].VisibilityMask);
	m_AssetLayoutDirty = true;
	m_AssetLayoutInitialized = true;
	m_GuiInput.ResetDrag();
	SaveAssetLayouts();
	RUNE_INFO("Switched Asset Editor layout to '{}'", m_AssetLayouts[layoutIndex].Name);
}

void RigEditorLayer::AddAssetLayout(const std::string& name)
{
	std::string clean = AssetSanitizeLayoutName(name);
	if (clean.empty())
		clean = "Layout";
	std::string unique = clean;
	for (unsigned suffix = 2;; ++suffix)
	{
		bool taken = false;
		for (const AssetLayout& layout : m_AssetLayouts)
			taken |= layout.Name == unique;
		if (!taken)
			break;
		unique = clean + " (" + std::to_string(suffix) + ")";
	}
	CaptureAssetLayoutDock(m_ActiveAssetLayout);
	AssetLayout layout;
	layout.Id = m_NextAssetLayoutId++;
	layout.Name = unique;
	layout.VisibilityMask = AssetLayoutVisibilityMaskGet();
	if (m_ActiveAssetLayout < m_AssetLayouts.size())
		layout.DockNodes = m_AssetLayouts[m_ActiveAssetLayout].DockNodes;
	m_AssetLayouts.push_back(std::move(layout));
	m_ActiveAssetLayout = m_AssetLayouts.size() - 1;
	m_AssetLayoutDirty = true;
	m_AssetLayoutInitialized = true;
	m_GuiInput.ResetDrag();
	SaveAssetLayouts();
	RUNE_INFO("Created Asset Editor layout '{}'", unique);
}

void RigEditorLayer::RenameAssetLayout(size_t layoutIndex, const std::string& name)
{
	if (layoutIndex >= m_AssetLayouts.size())
		return;
	const std::string clean = AssetSanitizeLayoutName(name);
	if (clean.empty() || clean == m_AssetLayouts[layoutIndex].Name)
		return;
	std::string unique = clean;
	for (unsigned suffix = 2;; ++suffix)
	{
		bool taken = false;
		for (size_t index = 0; index < m_AssetLayouts.size(); ++index)
			taken |= index != layoutIndex && m_AssetLayouts[index].Name == unique;
		if (!taken)
			break;
		unique = clean + " (" + std::to_string(suffix) + ")";
	}
	m_AssetLayouts[layoutIndex].Name = unique;
	SaveAssetLayouts();
}

void RigEditorLayer::DeleteAssetLayout(size_t layoutIndex)
{
	if (layoutIndex >= m_AssetLayouts.size() || m_AssetLayouts.size() <= 1)
		return;
	m_AssetLayouts.erase(m_AssetLayouts.begin() + static_cast<std::ptrdiff_t>(layoutIndex));
	if (m_ActiveAssetLayout == layoutIndex)
	{
		m_ActiveAssetLayout = (std::min)(layoutIndex, m_AssetLayouts.size() - 1);
		AssetLayoutVisibilityApply(m_AssetLayouts[m_ActiveAssetLayout].VisibilityMask);
		m_AssetLayoutDirty = true;
		m_AssetLayoutInitialized = true;
		m_GuiInput.ResetDrag();
	}
	else if (m_ActiveAssetLayout > layoutIndex)
		--m_ActiveAssetLayout;
	SaveAssetLayouts();
}

void RigEditorLayer::SelectCharacterTab(int tabIndex)
{
	m_PendingCharacterTab = glm::clamp(tabIndex, 0, 7);
}

void RigEditorLayer::SelectPanelByName(const std::string& name)
{
	std::string lower = name;
	for (char& c : lower)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	static const std::pair<const char*, const char*> aliases[] = {
		{ "hierarchy", "Hierarchy" }, { "viewport", "Viewport" }, { "inspector", "Inspector" },
		{ "graph", "Animation Graph" }, { "animation graph", "Animation Graph" },
		{ "timeline", "Timeline" }, { "animation", "Timeline" },
		{ "overview", "Asset Overview" }, { "asset overview", "Asset Overview" },
		{ "browser", "Asset Browser" }, { "asset browser", "Asset Browser" },
		{ "materials", "Materials" }, { "character", "Character" }, { "physics", "Physics" },
		{ "input", "Input" }, { "validation", "Validation" },
	};
	for (const auto& [alias, canonical] : aliases)
	{
		if (lower == alias)
		{
			m_PendingAssetPanelName = canonical;
			return;
		}
	}
	m_PendingAssetPanelName.clear();
}

void RigEditorLayer::SelectLayoutByName(const std::string& name)
{
	m_PendingAssetLayoutName = name;
}

void RigEditorLayer::SelectBoneByName(const std::string& name)
{
	if (name.empty())
		return;
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (!skeleton)
		return;
	for (int index = 0; index < static_cast<int>(skeleton->joints.size()); ++index)
	{
		if (skeleton->joints[static_cast<std::size_t>(index)].name == name)
		{
			m_SelectedBone = index;
			m_ExpandBone = skeleton->joints[static_cast<std::size_t>(index)].parent;
			return;
		}
	}
}

void RigEditorLayer::SetPreviewCharacter(bool enabled)
{
	if (!m_Owner)
	{
		m_PreviewCharacter = enabled;
		return;
	}
	if (m_PreviewCharacter == enabled)
		return;
	m_PreviewCharacter = enabled;
	m_PreviewFramed = false;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	if (m_PreviewCharacter)
	{
		RebuildPhysics();
		if (registry.Alive(m_EntityId))
		{
			if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
				animation->Playing = true;
		}
	}
	else if (m_Owner->m_PhysicsWorld)
	{
		m_Owner->m_PhysicsWorld->CharacterControllerReset(m_EntityId);
	}
}

void RigEditorLayer::OnUpdate(float ts)
{
	if (!m_Owner)
	{
		// The main editor window closed; close this window on the next frame.
		if (auto* window = GetOwner())
			Rune::Application::Get().WindowRequestClose(window);
		return;
	}
	if (m_PreviewCharacter && m_Owner->m_PhysicsWorld && m_Owner->m_PhysicsWorld->IsInitialized() &&
		!m_Owner->m_IsPlaying)
	{
		if (auto* window = GetOwner(); window &&
			glfwGetWindowAttrib(window->GetHandle(), GLFW_FOCUSED) == GLFW_TRUE)
			Rune::InputSystemGet().Update(window->GetHandle(), ts);
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		// Preview movement is relative to the visible Rig Editor camera. Scene
		// follow cameras are left untouched so preview never fights Play/editor.
		const float previewCameraYaw = m_Camera.YawRadiansGet();
		Rune::CharacterControllersUpdate(m_Owner->m_Scene, assets, *m_Owner->m_PhysicsWorld, ts,
			false, &previewCameraYaw);
	}
	if (m_PreviewPhysics && m_Owner->m_PhysicsWorld && m_Owner->m_PhysicsWorld->IsInitialized() &&
		!m_Owner->m_IsPlaying)
	{
		m_Owner->m_PhysicsWorld->Step(m_Owner->m_Scene, ts);
	}
	if ((m_PreviewCharacter || m_Owner->m_IsPlaying) && m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
	{
		if (const auto* character = m_Owner->m_Scene.RegistryGet().TryGet<Rune::CharacterControllerComponent>(m_EntityId))
		{
			float inputX = 0.0f;
			float inputY = 0.0f;
			CharacterUi::InputSampleGet(*character, inputX, inputY);
			m_CharacterTelemetry.Sample(*character, inputX, inputY, ts);
			const std::size_t eventCount = character->Events.size();
			if (eventCount < m_TelemetryEventCursor)
				m_TelemetryEventCursor = eventCount;
			for (std::size_t index = m_TelemetryEventCursor; index < eventCount; ++index)
				m_CharacterTelemetry.MarkEvent(character->Events[index]);
			m_TelemetryEventCursor = eventCount;
		}
	}
}

void RigEditorLayer::RebuildPhysics()
{
	if (!m_Owner)
		return;
	m_Owner->m_PhysicsRebuildPending = false;
	if (m_Owner->m_PhysicsWorld)
		m_Owner->m_PhysicsWorld->Rebuild(m_Owner->m_Scene);
}

void RigEditorLayer::ClearPhysicsPreview()
{
	if (!m_Owner)
		return;
	if (auto* animation = m_Owner->m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(m_EntityId))
		animation->PhysicsOverrides.clear();
	RebuildPhysics();
}

RigEditorLayer::RigSnapshot RigEditorLayer::CaptureSnapshot() const
{
	RigSnapshot snapshot;
	if (!m_Owner)
		return snapshot;
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	snapshot.Valid = true;
	if (skeleton)
	{
		snapshot.SkeletonId = SkeletonIdGet();
		snapshot.Skeleton = *skeleton;
	}
	snapshot.SceneText = m_Owner->m_Scene.SaveToString();
	snapshot.InputActions = Rune::InputSystemGet().ActionsGet();
	snapshot.Entity = m_EntityId;
	snapshot.SelectedBone = m_SelectedBone;
	return snapshot;
}

void RigEditorLayer::ApplySnapshot(const RigSnapshot& snapshot)
{
	if (!m_Owner || !snapshot.Valid)
		return;
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (snapshot.SkeletonId != Rune::INVALID_ASSET_ID && !snapshot.Skeleton.joints.empty())
		assets.SkeletonSet(snapshot.SkeletonId, snapshot.Skeleton);
	Rune::InputSystemGet().ActionsSet(snapshot.InputActions);
	std::unordered_map<Rune::EntityId, Rune::EntityId> remap;
	if (!m_Owner->m_Scene.LoadFromString(snapshot.SceneText, &remap))
		return;
	const auto mapped = remap.find(snapshot.Entity);
	if (mapped != remap.end())
	{
		m_EntityId = mapped->second;
		m_Owner->m_SelectedEntity = m_EntityId;
	}
	m_SelectedBone = snapshot.SelectedBone;
	m_ExpandBone = -1;
	m_RenameBone = -1;
	m_DragEditActive = false;
	m_PendingReparent = false;
	m_PendingAddBoneParent = -2;
	m_PendingDeleteBone = -1;
	m_Owner->ValidatePhysicsSelection();
	RebuildPhysics();
}

void RigEditorLayer::HistoryPushCurrent()
{
	const RigSnapshot current = CaptureSnapshot();
	if (!current.Valid)
		return;
	m_UndoStack.push_back(current);
	if (m_UndoStack.size() > 64)
		m_UndoStack.erase(m_UndoStack.begin());
	m_RedoStack.clear();
}

void RigEditorLayer::HistoryPushLastIdle()
{
	if (!m_LastIdleSnapshot.Valid)
	{
		HistoryPushCurrent();
		return;
	}
	m_UndoStack.push_back(m_LastIdleSnapshot);
	if (m_UndoStack.size() > 64)
		m_UndoStack.erase(m_UndoStack.begin());
	m_RedoStack.clear();
}

void RigEditorLayer::HistoryUndo()
{
	if (m_UndoStack.empty())
		return;
	const RigSnapshot current = CaptureSnapshot();
	RigSnapshot snapshot = std::move(m_UndoStack.back());
	m_UndoStack.pop_back();
	if (current.Valid)
		m_RedoStack.push_back(current);
	ApplySnapshot(snapshot);
	m_LastIdleSnapshot = CaptureSnapshot();
}

void RigEditorLayer::HistoryRedo()
{
	if (m_RedoStack.empty())
		return;
	const RigSnapshot current = CaptureSnapshot();
	RigSnapshot snapshot = std::move(m_RedoStack.back());
	m_RedoStack.pop_back();
	if (current.Valid)
		m_UndoStack.push_back(current);
	ApplySnapshot(snapshot);
	m_LastIdleSnapshot = CaptureSnapshot();
}

const Rune::ModelAsset* RigEditorLayer::ModelGet() const
{
	if (!m_Owner || !m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
		return nullptr;
	const auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(m_EntityId);
	return mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
}

const Rune::SkeletonAsset* RigEditorLayer::SkeletonGet() const
{
	const Rune::ModelAsset* model = ModelGet();
	if (!model || m_SkeletonSlot < 0 ||
		m_SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
	{
		return nullptr;
	}
	return Rune::Application::Get().AssetRegistryGet().SkeletonTryGet(
		model->skeletonIds[static_cast<std::size_t>(m_SkeletonSlot)]);
}

Rune::AssetId RigEditorLayer::SkeletonIdGet() const
{
	const Rune::ModelAsset* model = ModelGet();
	if (!model || m_SkeletonSlot < 0 ||
		m_SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
	{
		return Rune::INVALID_ASSET_ID;
	}
	return model->skeletonIds[static_cast<std::size_t>(m_SkeletonSlot)];
}

void RigEditorLayer::FrameInViewport()
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ModelAsset* model = ModelGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (registry.Alive(m_EntityId) && skeleton && m_SelectedBone >= 0 &&
		m_SelectedBone < static_cast<int>(skeleton->joints.size()))
	{
		const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
		std::vector<glm::mat4> jointWorlds;
		Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		if (m_SelectedBone < static_cast<int>(jointWorlds.size()))
		{
			m_Camera.FramePosition(
				glm::vec3(jointWorlds[static_cast<std::size_t>(m_SelectedBone)][3]));
			return;
		}
	}

	if (registry.Alive(m_EntityId))
	{
		const glm::mat4 entityWorld = EntityWorldTransformGet(m_Owner->m_Scene, m_EntityId);
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(m_EntityId);
		const Rune::ModelAsset* entityModel = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		glm::vec3 boundsMin((std::numeric_limits<float>::max)());
		glm::vec3 boundsMax((std::numeric_limits<float>::lowest)());
		bool hasBounds = false;
		if (entityModel)
		{
			for (const Rune::ModelMesh& modelMesh : entityModel->meshes)
			{
				const Rune::MeshAsset* meshAsset = assets.MeshTryGet(modelMesh.Mesh);
				if (!meshAsset || !meshAsset->hasBounds)
					continue;
				const glm::mat4 meshWorld = entityWorld * modelMesh.LocalTransform;
				for (int corner = 0; corner < 8; ++corner)
				{
					const glm::vec3 localPoint(
						(corner & 1) ? meshAsset->boundsMax.x : meshAsset->boundsMin.x,
						(corner & 2) ? meshAsset->boundsMax.y : meshAsset->boundsMin.y,
						(corner & 4) ? meshAsset->boundsMax.z : meshAsset->boundsMin.z);
					const glm::vec3 worldPoint(meshWorld * glm::vec4(localPoint, 1.0f));
					boundsMin = glm::min(boundsMin, worldPoint);
					boundsMax = glm::max(boundsMax, worldPoint);
				}
				hasBounds = true;
			}
		}
		if (hasBounds)
		{
			const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
			const float radius = glm::length(boundsMax - boundsMin) * 0.5f;
			m_Camera.FrameExtents(center, radius);
		}
		else
			m_Camera.FramePosition(glm::vec3(entityWorld[3]));
		return;
	}
	m_Camera.Reset();
}

void RigEditorLayer::RenderRigBoneNode(const Rune::SkeletonAsset& skeleton, int jointIndex,
	const std::vector<std::vector<int>>& children)
{
	const Rune::SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(jointIndex)];
	const bool hasChildren = !children[static_cast<std::size_t>(jointIndex)].empty();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (!hasChildren)
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	if (m_SelectedBone == jointIndex)
		flags |= ImGuiTreeNodeFlags_Selected;

	const std::string label = BoneNameGet(skeleton, jointIndex) +
		(joint.control ? "  [Control]" : "");
	ImGui::PushID(jointIndex);
	if (m_ExpandBone == jointIndex)
	{
		ImGui::SetNextItemOpen(true, ImGuiCond_Always);
		m_ExpandBone = -1;
	}
	const bool open = ImGui::TreeNodeEx("##bone", flags, "%s", label.c_str());
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
		m_SelectedBone = jointIndex;
	if (ImGui::BeginPopupContextItem("##bone_context"))
	{
		ImGui::TextDisabled("%s", label.c_str());
		ImGui::Separator();
		if (ImGui::MenuItem("Add Child Bone"))
			m_PendingAddBoneParent = jointIndex;
		if (ImGui::MenuItem("Rename Bone"))
		{
			m_SelectedBone = jointIndex;
			m_FocusRename = true;
		}
		ImGui::Separator();
		const bool canDelete = CanDeleteBoneSubtree(skeleton, jointIndex);
		const char* deleteLabel = hasChildren ? "Delete Bone and Children" : "Delete Bone";
		if (ImGui::MenuItem(deleteLabel, nullptr, false, canDelete))
			m_PendingDeleteBone = jointIndex;
		if (!canDelete)
			ImGui::SetItemTooltip("Imported bones cannot be deleted; only editor-added bones can be removed.");
		ImGui::EndPopup();
	}
	if (ImGui::BeginDragDropSource())
	{
		RigBoneDragPayload payload{ m_EntityId, m_SkeletonSlot, jointIndex };
		ImGui::SetDragDropPayload(RigBoneDragPayloadType, &payload, sizeof(payload));
		ImGui::Text("%s", label.c_str());
		ImGui::TextDisabled("Drop on another bone in this skeleton to reparent");
		ImGui::EndDragDropSource();
	}
	AcceptRigBoneDrop(jointIndex);
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
		m_SelectedBone = jointIndex;
	if (open && hasChildren)
	{
		for (const int child : children[static_cast<std::size_t>(jointIndex)])
			RenderRigBoneNode(skeleton, child, children);
		ImGui::TreePop();
	}
	ImGui::PopID();
}

void RigEditorLayer::AcceptRigBoneDrop(int jointIndex)
{
	if (!m_Owner || !ImGui::BeginDragDropTarget())
		return;

	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	if (payload && payload->IsDataType(RigBoneDragPayloadType) &&
		payload->DataSize == sizeof(RigBoneDragPayload) && payload->Data)
	{
		const auto& source = *static_cast<const RigBoneDragPayload*>(payload->Data);
		if (source.Entity == m_EntityId && source.SkeletonSlot == m_SkeletonSlot)
		{
			const Rune::SkeletonAsset* skeleton = SkeletonGet();
			if (skeleton && CanReparentBone(*skeleton, source.BoneIndex, jointIndex))
			{
				DrawDropHighlight(IM_COL32(80, 220, 120, 255));
				if (ImGui::AcceptDragDropPayload(RigBoneDragPayloadType))
				{
					m_PendingSource = source.BoneIndex;
					m_PendingTarget = jointIndex;
					m_PendingReparent = true;
				}
			}
		}
	}
	ImGui::EndDragDropTarget();
}

void RigEditorLayer::ReparentBone(int boneIndex, int newParentBoneIndex)
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	if (!registry.Alive(m_EntityId))
		return;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ModelAsset* model = ModelGet();
	if (!model || m_SkeletonSlot < 0 ||
		m_SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
	{
		return;
	}
	const Rune::AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(m_SkeletonSlot)];
	const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
	if (!skeleton || !CanReparentBone(*skeleton, boneIndex, newParentBoneIndex))
		return;

	// Preserve the bone's current world transform by expressing its local
	// transform relative to the new parent. The offset is applied after
	// animation sampling so the pose does not snap when parented elsewhere.
	HistoryPushCurrent();
	const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
	std::vector<glm::mat4> jointWorlds;
	Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
	const int jointCount = static_cast<int>(skeleton->joints.size());
	if (static_cast<int>(jointWorlds.size()) != jointCount)
		return;

	const Rune::SkeletonJoint& draggedJoint = skeleton->joints[static_cast<std::size_t>(boneIndex)];
	const int oldParent = draggedJoint.parent;
	const glm::mat4 oldOffset = draggedJoint.localOffset;
	const glm::mat4 newParentWorld = jointWorlds[static_cast<std::size_t>(newParentBoneIndex)];
	glm::mat4 newOffset;
	if (oldParent >= 0 && oldParent < jointCount)
	{
		newOffset = glm::inverse(newParentWorld) *
			jointWorlds[static_cast<std::size_t>(oldParent)] * oldOffset;
	}
	else
	{
		newOffset = glm::inverse(newParentWorld) * oldOffset * draggedJoint.rootBind;
	}

	const std::string draggedName = BoneNameGet(*skeleton, boneIndex);
	const std::string parentName = BoneNameGet(*skeleton, newParentBoneIndex);
	if (!assets.SkeletonBoneReparent(skeletonId, boneIndex, newParentBoneIndex, newOffset))
		return;

	if (auto* mutableAnimation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
	{
		mutableAnimation->BoneOverrides.clear();
		mutableAnimation->PhysicsOverrides.clear();
	}

	// Keep the drop target open next frame so the moved bone stays visible.
	m_ExpandBone = newParentBoneIndex;
	RebuildPhysics();

	const auto* name = registry.TryGet<Rune::NameComponent>(m_EntityId);
	RUNE_INFO("Reparented bone '{}' under '{}' on '{}'",
		draggedName, parentName, name ? name->Name.c_str() : "Entity");
}

void RigEditorLayer::AddBone(int parentIndex)
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (!skeleton)
		return;
	const int jointCount = static_cast<int>(skeleton->joints.size());
	if (parentIndex < -1 || parentIndex >= jointCount)
		parentIndex = -1;

	HistoryPushCurrent();
	glm::mat4 localBind(1.0f);
	if (parentIndex >= 0)
	{
		// Child bones start at a short local offset along the parent's Y axis.
		localBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.08f, 0.0f));
	}
	else
	{
		glm::vec3 position(0.2f, 0.2f, 0.0f);
		if (m_SelectedBone >= 0 && m_SelectedBone < jointCount)
		{
			std::vector<glm::mat4> bindWorlds;
			Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, nullptr, 0.0f, nullptr, bindWorlds);
			if (m_SelectedBone < static_cast<int>(bindWorlds.size()))
				position = glm::vec3(bindWorlds[static_cast<std::size_t>(m_SelectedBone)][3]) + glm::vec3(0.0f, 0.15f, 0.0f);
		}
		localBind = glm::translate(glm::mat4(1.0f), position);
	}

	const int newIndex = assets.SkeletonBoneAdd(SkeletonIdGet(), "", parentIndex, localBind);
	if (newIndex < 0)
		return;

	m_SelectedBone = newIndex;
	m_ExpandBone = parentIndex >= 0 ? parentIndex : -1;
	m_RenameBone = -1;
	if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
	{
		animation->BoneOverrides.clear();
		animation->PhysicsOverrides.clear();
	}
	RebuildPhysics();

	RUNE_INFO("Added bone '{}' under '{}' on '{}'",
		BoneNameGet(*SkeletonGet(), newIndex),
		parentIndex >= 0 ? BoneNameGet(*SkeletonGet(), parentIndex).c_str() : "root",
		registry.TryGet<Rune::NameComponent>(m_EntityId)
			? registry.TryGet<Rune::NameComponent>(m_EntityId)->Name.c_str()
			: "Entity");
}

void RigEditorLayer::DeleteBone(int boneIndex)
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::AssetId skeletonId = SkeletonIdGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (!skeleton || !assets.SkeletonBoneRemovable(skeletonId, boneIndex))
		return;

	const std::string removedName = BoneNameGet(*skeleton, boneIndex);
	HistoryPushCurrent();
	std::vector<int> oldToNew;
	if (!assets.SkeletonBoneRemove(skeletonId, boneIndex, &oldToNew))
		return;

	if (m_SelectedBone >= 0 && m_SelectedBone < static_cast<int>(oldToNew.size()))
		m_SelectedBone = oldToNew[static_cast<std::size_t>(m_SelectedBone)];
	else
		m_SelectedBone = -1;
	m_ExpandBone = -1;
	RemapSkeletonReferences(skeletonId, oldToNew);
	if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
	{
		animation->BoneOverrides.clear();
		animation->PhysicsOverrides.clear();
		if (const Rune::SkeletonAsset* remaining = SkeletonGet())
		{
			animation->IkWeights.resize(remaining->ikSolvers.size(), 1.0f);
			animation->IkEnabled.resize(remaining->ikSolvers.size(), 1);
		}
	}
	RebuildPhysics();

	RUNE_INFO("Deleted bone '{}' on '{}'", removedName,
		registry.TryGet<Rune::NameComponent>(m_EntityId)
			? registry.TryGet<Rune::NameComponent>(m_EntityId)->Name.c_str()
			: "Entity");
}

void RigEditorLayer::RemapSkeletonReferences(Rune::AssetId skeletonId, const std::vector<int>& oldToNew)
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	auto remapIndex = [&](int oldIndex) -> int {
		if (oldIndex < 0 || oldIndex >= static_cast<int>(oldToNew.size()))
			return -1;
		return oldToNew[static_cast<std::size_t>(oldIndex)];
	};

	registry.EachEntity([&](Rune::EntityId entity) {
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
		const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model)
			return;
		int skeletonSlot = -1;
		for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
		{
			if (model->skeletonIds[static_cast<std::size_t>(slot)] == skeletonId)
			{
				skeletonSlot = slot;
				break;
			}
		}
		if (skeletonSlot < 0)
			return;

		if (auto* animation = registry.TryGet<Rune::AnimationComponent>(entity))
		{
			std::vector<Rune::BoneTransformOverride> overrides;
			overrides.reserve(animation->BoneOverrides.size());
			for (Rune::BoneTransformOverride overrideValue : animation->BoneOverrides)
			{
				const int mapped = remapIndex(static_cast<int>(overrideValue.jointIndex));
				if (mapped < 0)
					continue;
				overrideValue.jointIndex = static_cast<std::uint32_t>(mapped);
				overrides.push_back(overrideValue);
			}
			animation->BoneOverrides = std::move(overrides);
			std::vector<Rune::BoneTransformOverride> physicsOverrides;
			physicsOverrides.reserve(animation->PhysicsOverrides.size());
			for (Rune::BoneTransformOverride physicsOverride : animation->PhysicsOverrides)
			{
				const int mapped = remapIndex(static_cast<int>(physicsOverride.jointIndex));
				if (mapped < 0)
					continue;
				physicsOverride.jointIndex = static_cast<std::uint32_t>(mapped);
				physicsOverrides.push_back(physicsOverride);
			}
			animation->PhysicsOverrides = std::move(physicsOverrides);
		}

		if (auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity))
		{
			std::vector<Rune::ColliderData> colliders;
			colliders.reserve(body->Colliders.size());
			for (Rune::ColliderData collider : body->Colliders)
			{
				if (collider.Target == Rune::ColliderTarget::Bone && collider.SkeletonSlot == skeletonSlot)
				{
					const int mapped = remapIndex(collider.BoneIndex);
					if (mapped < 0)
						continue;
					collider.BoneIndex = mapped;
				}
				colliders.push_back(std::move(collider));
			}
			body->Colliders = std::move(colliders);

			for (std::size_t solverIndex = 0; solverIndex < body->Solvers.size();)
			{
				Rune::PhysicsSolver& solver = body->Solvers[solverIndex];
				if (solver.SkeletonSlot != skeletonSlot)
				{
					++solverIndex;
					continue;
				}
				if (solver.RootBone >= 0)
				{
					const int mapped = remapIndex(solver.RootBone);
					if (mapped < 0)
					{
						body->Solvers.erase(body->Solvers.begin() + static_cast<std::ptrdiff_t>(solverIndex));
						continue;
					}
					solver.RootBone = mapped;
				}
				std::vector<Rune::PhysicsBoneOverride> keptOverrides;
				for (Rune::PhysicsBoneOverride boneOverride : solver.BoneOverrides)
				{
					if (boneOverride.SkeletonSlot != skeletonSlot)
					{
						keptOverrides.push_back(boneOverride);
						continue;
					}
					const int mapped = remapIndex(boneOverride.BoneIndex);
					if (mapped < 0)
						continue;
					boneOverride.BoneIndex = mapped;
					keptOverrides.push_back(boneOverride);
				}
				solver.BoneOverrides = std::move(keptOverrides);
				++solverIndex;
			}
		}
	});

	registry.EachEntity([&](Rune::EntityId entity) {
		auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!body || body->Constraints.empty())
			return;
		std::vector<Rune::PhysicsConstraint> constraints;
		constraints.reserve(body->Constraints.size());
		for (Rune::PhysicsConstraint constraint : body->Constraints)
		{
			bool keep = true;
			const auto remapRef = [&](Rune::PhysicsBodyRef& ref) -> bool {
				if (!ref.IsBone())
					return true;
				const auto* targetMesh = registry.TryGet<Rune::MeshComponent>(ref.Entity);
				const Rune::ModelAsset* targetModel = targetMesh ? assets.ModelTryGet(targetMesh->Model) : nullptr;
				if (!targetModel || ref.SkeletonSlot < 0 ||
					ref.SkeletonSlot >= static_cast<int>(targetModel->skeletonIds.size()) ||
					targetModel->skeletonIds[static_cast<std::size_t>(ref.SkeletonSlot)] != skeletonId)
				{
					return true;
				}
				const int mapped = remapIndex(ref.BoneIndex);
				if (mapped < 0)
					return false;
				ref.BoneIndex = mapped;
				return true;
			};
			keep &= remapRef(constraint.BodyA);
			keep &= remapRef(constraint.BodyB);
			if (keep)
				constraints.push_back(std::move(constraint));
		}
		body->Constraints = std::move(constraints);
	});
}

void RigEditorLayer::RenderHierarchyPanel()
{
	if (!m_Owner)
		return;

	auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ModelAsset* model = ModelGet();
	const auto* name = registry.Alive(m_EntityId)
		? registry.TryGet<Rune::NameComponent>(m_EntityId)
		: nullptr;

	ImGui::SeparatorText("Hierarchy");
	ImGui::Text("Entity: %s", name ? name->Name.c_str() : "Entity");
	if (!model)
	{
		ImGui::TextDisabled("The mesh asset is no longer available.");
		return;
	}
	ImGui::Text("Model: %s", model->name.c_str());
	ImGui::TextDisabled("%zu material(s)  ·  %zu clip(s)  ·  %zu skeleton(s)",
		model->materialIds.size(), model->animationIds.size(), model->skeletonIds.size());

	const auto skeletonAt = [&](int slot) -> const Rune::SkeletonAsset*
	{
		if (slot < 0 || slot >= static_cast<int>(model->skeletonIds.size()))
			return nullptr;
		return assets.SkeletonTryGet(model->skeletonIds[static_cast<std::size_t>(slot)]);
	};
	if (!skeletonAt(m_SkeletonSlot))
	{
		m_SkeletonSlot = -1;
		for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
		{
			if (skeletonAt(slot))
			{
				m_SkeletonSlot = slot;
				break;
			}
		}
		m_SelectedBone = -1;
	}
	const Rune::SkeletonAsset* skeleton = skeletonAt(m_SkeletonSlot);

	if (model->skeletonIds.size() > 1)
	{
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("##rigSkeletonSlot", skeleton
				? (skeleton->name + "##slot" + std::to_string(m_SkeletonSlot)).c_str()
				: "Select Skeleton"))
		{
			for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
			{
				const Rune::SkeletonAsset* entry = skeletonAt(slot);
				if (!entry)
					continue;
				const bool selected = slot == m_SkeletonSlot;
				const std::string label = entry->name + "##slot" + std::to_string(slot);
				if (ImGui::Selectable(label.c_str(), selected) && !selected)
				{
					m_SkeletonSlot = slot;
					m_SelectedBone = -1;
					m_ExpandBone = -1;
					FrameInViewport();
				}
			}
			ImGui::EndCombo();
		}
	}
	if (!skeleton)
	{
		m_SelectedBone = -1;
		ImGui::Separator();
		ImGui::TextDisabled("No loaded skeleton: previewing a non-skinned mesh.");
		ImGui::TextDisabled("Use Materials, Timeline, Asset Browser and Asset Overview.");
		return;
	}

	ImGui::Text("Skeleton: %s (%zu joints)", skeleton->name.c_str(), skeleton->joints.size());
	ImGui::TextDisabled("Drag a bone onto another bone to reparent it.");
	ImGui::TextDisabled("Right-click a bone to add, rename or delete it.");
	ImGui::Separator();

	const int jointCount = static_cast<int>(skeleton->joints.size());
	std::vector<std::vector<int>> children(static_cast<std::size_t>(jointCount));
	for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
	{
		const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
		if (parent >= 0 && parent < jointCount && parent != jointIndex)
			children[static_cast<std::size_t>(parent)].push_back(jointIndex);
	}
	for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
	{
		const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
		if (parent < 0 || parent >= jointCount || parent == jointIndex)
			RenderRigBoneNode(*skeleton, jointIndex, children);
	}

	const ImVec2 remaining = ImGui::GetContentRegionAvail();
	ImGui::InvisibleButton("##rig_hierarchy_background",
		ImVec2((std::max)(remaining.x, 1.0f), (std::max)(remaining.y, 24.0f)));
	if (ImGui::BeginPopupContextItem("##rig_hierarchy_background_menu"))
	{
		if (ImGui::MenuItem("Add Bone"))
			m_PendingAddBoneParent = -1;
		ImGui::EndPopup();
	}

	if (m_PendingReparent)
	{
		m_PendingReparent = false;
		ReparentBone(m_PendingSource, m_PendingTarget);
	}
	if (m_PendingDeleteBone >= 0)
	{
		const int boneIndex = m_PendingDeleteBone;
		m_PendingDeleteBone = -1;
		DeleteBone(boneIndex);
		return;
	}
	if (m_PendingAddBoneParent != -2)
	{
		const int parentIndex = m_PendingAddBoneParent;
		m_PendingAddBoneParent = -2;
		AddBone(parentIndex);
		return;
	}

	if (m_SelectedBone < 0 || m_SelectedBone >= jointCount)
		m_SelectedBone = -1;
}

void RigEditorLayer::RenderInspectorPanel()
{
	if (!m_Owner)
		return;

	ImGui::SeparatorText("Inspector");
	const Rune::ModelAsset* inspectorModel = ModelGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (!skeleton)
	{
		if (inspectorModel)
		{
			ImGui::Text("Model: %s", inspectorModel->name.c_str());
			ImGui::TextDisabled("%zu mesh(es)  ·  %zu material(s)  ·  %zu clip(s)",
				inspectorModel->meshes.size(), inspectorModel->materialIds.size(),
				inspectorModel->animationIds.size());
			ImGui::TextDisabled("Non-skinned mesh: inspect materials, clips and asset metadata in");
			ImGui::TextDisabled("Materials, Timeline, Asset Browser and Asset Overview.");
		}
		else
			ImGui::TextDisabled("No model or skeleton available.");
		return;
	}
	if (m_SelectedBone < 0 || m_SelectedBone >= static_cast<int>(skeleton->joints.size()))
	{
		ImGui::Text("Skeleton: %s (%zu joints)", skeleton->name.c_str(), skeleton->joints.size());
		ImGui::TextDisabled("Select a bone in the Hierarchy or Viewport to edit its transform,");
		ImGui::TextDisabled("control shape, sockets and bindings.");
		ImGui::TextDisabled("Entity systems live in the Character, Physics, Input, Timeline and");
		ImGui::TextDisabled("Validation panels.");
		return;
	}

	const int selectedBone = m_SelectedBone;
	const int jointCount = static_cast<int>(skeleton->joints.size());
	auto& registry = m_Owner->m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ModelAsset* model = ModelGet();

	ImGui::SeparatorText("Bone");
	if (m_RenameBone != selectedBone)
	{
		m_RenameBone = selectedBone;
		std::snprintf(m_RenameBuffer, sizeof(m_RenameBuffer), "%s",
			BoneNameGet(*skeleton, selectedBone).c_str());
	}
	ImGui::TextUnformatted("Name");
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-1.0f);
	if (m_FocusRename)
	{
		ImGui::SetKeyboardFocusHere();
		m_FocusRename = false;
	}
	if (ImGui::InputText("##boneName", m_RenameBuffer, sizeof(m_RenameBuffer)))
	{
		if (!m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
		if (assets.SkeletonBoneRename(SkeletonIdGet(), selectedBone, m_RenameBuffer))
			skeleton = SkeletonGet();
	}
	if (ImGui::IsItemDeactivatedAfterEdit())
	{
		if (const Rune::SkeletonAsset* refreshed = SkeletonGet())
		{
			if (selectedBone < static_cast<int>(refreshed->joints.size()))
			{
				std::snprintf(m_RenameBuffer, sizeof(m_RenameBuffer), "%s",
					BoneNameGet(*refreshed, selectedBone).c_str());
			}
		}
	}

	bool control = skeleton->joints[static_cast<std::size_t>(selectedBone)].control;
	if (ImGui::Checkbox("Control Bone", &control))
	{
		HistoryPushCurrent();
		if (assets.SkeletonBoneControlSet(SkeletonIdGet(), selectedBone, control))
		{
			if (auto* mutableAnimation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
			{
				mutableAnimation->BoneOverrides.clear();
				mutableAnimation->PhysicsOverrides.clear();
			}
			skeleton = SkeletonGet();
			RebuildPhysics();
		}
	}
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip(
			"Control bones do not deform skin and are excluded from physics solvers,\n"
			"but can drive IK and be targeted by constraints and physics bodies.");
	}

	const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(selectedBone)];
	ImGui::Text("Skeleton: %s", skeleton->name.c_str());
	ImGui::Text("Slot: %d   Index: %d / %zu", m_SkeletonSlot, selectedBone, skeleton->joints.size());
	if (joint.parent >= 0 && joint.parent < jointCount)
		ImGui::Text("Parent: %s", BoneNameGet(*skeleton, joint.parent).c_str());
	else
		ImGui::TextUnformatted("Parent: None");

	std::string childNames;
	int childCount = 0;
	for (int index = 0; index < jointCount; ++index)
	{
		if (skeleton->joints[static_cast<std::size_t>(index)].parent != selectedBone)
			continue;
		if (childCount > 0)
			childNames += ", ";
		childNames += BoneNameGet(*skeleton, index);
		++childCount;
	}
	ImGui::Text("Children: %d", childCount);
	if (childCount > 0)
		ImGui::TextWrapped("%s", childNames.c_str());
	if (joint.reparented)
		ImGui::TextDisabled("Reparented in editor (local offset applied after animation sampling)");

	const glm::mat4& bind = joint.localBind;
	const glm::vec3 bindPosition(bind[3]);
	glm::vec3 bindScale(glm::length(glm::vec3(bind[0])),
		glm::length(glm::vec3(bind[1])), glm::length(glm::vec3(bind[2])));
	if (glm::determinant(glm::mat3(bind)) < 0.0f)
		bindScale.x = -bindScale.x;
	glm::mat3 bindBasis(bind);
	for (int column = 0; column < 3; ++column)
	{
		const float length = glm::length(bindBasis[column]);
		if (length > 0.000001f)
			bindBasis[column] /= length;
	}
	const glm::vec3 bindRotation = Rune::TransformRotationDegreesGet(glm::quat_cast(bindBasis));
	ImGui::SeparatorText("Bind Pose");
	ImGui::Text("Local Position: %.3f, %.3f, %.3f", bindPosition.x, bindPosition.y, bindPosition.z);
	ImGui::Text("Local Rotation: %.1f, %.1f, %.1f", bindRotation.x, bindRotation.y, bindRotation.z);
	ImGui::Text("Local Scale: %.3f, %.3f, %.3f", bindScale.x, bindScale.y, bindScale.z);

	if (joint.control)
	{
		ImGui::TextDisabled("Control Bone (non-deforming)");
		ImGui::SeparatorText("Control Bone Transform");
		glm::vec3 editPosition = bindPosition;
		glm::vec3 editRotation = bindRotation;
		glm::vec3 editScale = bindScale;
		bool transformChanged = false;
		transformChanged |= ImGui::DragFloat3("Local Position##control", &editPosition.x, 0.01f);
		transformChanged |= ImGui::DragFloat3("Local Rotation##control", &editRotation.x, 0.5f);
		transformChanged |= ImGui::DragFloat3("Local Scale##control", &editScale.x, 0.01f);
		if (transformChanged)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
			const glm::mat4 localBind =
				glm::translate(glm::mat4(1.0f), editPosition) *
				Rune::TransformRotationMatrixGet(editRotation) *
				glm::scale(glm::mat4(1.0f), editScale);
			assets.SkeletonBoneBindSet(SkeletonIdGet(), selectedBone, localBind);
			if (auto* mutableAnimation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
				mutableAnimation->BoneOverrides.clear();
			skeleton = SkeletonGet();
		}
		{
			const char* shapes[] = { "None", "Circle", "Square", "Diamond", "Cross" };
			int shape = static_cast<int>(joint.controlShape);
			glm::vec3 styleColor = joint.controlColor;
			float styleSize = joint.controlSize;
			bool styleChanged = false;
			ImGui::SeparatorText("Control Shape");
			if (ImGui::Combo("Shape##controlStyle", &shape, shapes, IM_ARRAYSIZE(shapes)))
				styleChanged = true;
			if (ImGui::ColorEdit3("Color##controlStyle", &styleColor.x))
				styleChanged = true;
			if (ImGui::DragFloat("Size##controlStyle", &styleSize, 0.005f, 0.01f, 1.0f))
				styleChanged = true;
			if (styleChanged)
			{
				if (!m_DragEditActive)
				{
					HistoryPushLastIdle();
					m_DragEditActive = true;
				}
				Rune::SkeletonAsset edited = *SkeletonGet();
				if (selectedBone < static_cast<int>(edited.joints.size()))
				{
					Rune::SkeletonJoint& editedJoint = edited.joints[static_cast<std::size_t>(selectedBone)];
					editedJoint.controlShape = static_cast<Rune::SkeletonControlShape>(shape);
					editedJoint.controlColor = styleColor;
					editedJoint.controlSize = styleSize;
					assets.SkeletonSet(SkeletonIdGet(), edited);
					skeleton = SkeletonGet();
				}
			}
		}
	}

	const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
	std::vector<glm::mat4> bonePoseWorlds;
	Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, bonePoseWorlds);
	if (selectedBone < static_cast<int>(bonePoseWorlds.size()))
	{
		const glm::vec3 worldPosition(bonePoseWorlds[static_cast<std::size_t>(selectedBone)][3]);
		ImGui::SeparatorText("Current Pose");
		ImGui::Text("Position: %.3f, %.3f, %.3f",
			worldPosition.x, worldPosition.y, worldPosition.z);
	}

	RenderSocketSection(*skeleton, SkeletonIdGet());
}

	void RigEditorLayer::SelectInspectedAsset(AssetKind kind, Rune::AssetId id)
	{
		m_InspectedAssetKind = kind;
		m_InspectedAssetId = id;
		if (kind == AssetKind::Material)
		{
			m_MaterialSelected = id;
			m_ShowMaterials = true;
		}
		else if (kind == AssetKind::Texture)
		{
			m_MaterialTextureSelected = id;
			m_ShowMaterials = true;
		}
		else if (kind == AssetKind::Animation)
		{
			m_ShowTimeline = true;
		}
	}

	Rune::AssetId RigEditorLayer::OwnerModelOfAsset(AssetKind kind, Rune::AssetId id) const
	{
		if (id == Rune::INVALID_ASSET_ID)
			return Rune::INVALID_ASSET_ID;
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		if (kind == AssetKind::Model)
			return assets.ModelTryGet(id) ? id : Rune::INVALID_ASSET_ID;
		for (const auto& entry : assets.ModelEntriesGet())
		{
			const Rune::ModelAsset* model = assets.ModelTryGet(entry.first);
			if (!model)
				continue;
			if (kind == AssetKind::Skeleton &&
				std::find(model->skeletonIds.begin(), model->skeletonIds.end(), id) != model->skeletonIds.end())
				return entry.first;
			if (kind == AssetKind::Material &&
				std::find(model->materialIds.begin(), model->materialIds.end(), id) != model->materialIds.end())
				return entry.first;
			if (kind == AssetKind::Animation &&
				std::find(model->animationIds.begin(), model->animationIds.end(), id) != model->animationIds.end())
				return entry.first;
			if (kind == AssetKind::Texture)
			{
				const std::vector<Rune::AssetId> modelTextures = assets.ModelTextureIdsGet(entry.first);
				if (std::find(modelTextures.begin(), modelTextures.end(), id) != modelTextures.end())
					return entry.first;
				for (const Rune::AssetId materialId : model->materialIds)
				{
					const Rune::MaterialAsset* material = assets.MaterialTryGet(materialId);
					if (material && std::find(material->TextureIds.begin(), material->TextureIds.end(), id) !=
						material->TextureIds.end())
						return entry.first;
				}
			}
		}
		return Rune::INVALID_ASSET_ID;
	}

	Rune::EntityId RigEditorLayer::FindEntityForModel(Rune::AssetId modelId) const
	{
		if (!m_Owner || modelId == Rune::INVALID_ASSET_ID)
			return Rune::InvalidEntityId;
		Rune::EntityId found = Rune::InvalidEntityId;
		const auto& registry = m_Owner->m_Scene.RegistryGet();
		registry.EachEntity([&](Rune::EntityId entity)
		{
			if (found != Rune::InvalidEntityId)
				return;
			const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
			if (mesh && mesh->Model == modelId)
				found = entity;
		});
		return found;
	}

	bool RigEditorLayer::OpenModelAsset(Rune::AssetId modelId, Rune::AssetId skeletonId,
		Rune::AssetId animationId, Rune::AssetId materialId)
	{
		if (!m_Owner)
			return false;
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const Rune::ModelAsset* model = assets.ModelTryGet(modelId);
		if (!model)
		{
			m_AssetActionStatus = "Model asset is not loaded.";
			return false;
		}
		Rune::EntityId entity = FindEntityForModel(modelId);
		bool added = false;
		if (entity == Rune::InvalidEntityId)
		{
			entity = m_Owner->AddModelToScene(modelId, model->name);
			added = entity != Rune::InvalidEntityId;
		}
		if (entity == Rune::InvalidEntityId)
		{
			m_AssetActionStatus = "Could not add model to the scene.";
			return false;
		}
		if (m_EntityId != entity)
			OpenEntity(entity);
		else
			m_Owner->SelectEntity(entity);
		if (skeletonId != Rune::INVALID_ASSET_ID)
		{
			const auto it = std::find(model->skeletonIds.begin(), model->skeletonIds.end(), skeletonId);
			if (it != model->skeletonIds.end())
			{
				m_SkeletonSlot = static_cast<int>(std::distance(model->skeletonIds.begin(), it));
				m_SelectedBone = -1;
				m_ExpandBone = -1;
				m_ShowHierarchy = true;
			}
		}
		if (materialId != Rune::INVALID_ASSET_ID)
		{
			m_MaterialSelected = materialId;
			m_ShowMaterials = true;
			m_InspectedAssetKind = AssetKind::Material;
			m_InspectedAssetId = materialId;
		}
		if (animationId != Rune::INVALID_ASSET_ID)
		{
			auto& registry = m_Owner->m_Scene.RegistryGet();
			auto* animation = registry.TryGet<Rune::AnimationComponent>(entity);
			if (!animation)
				animation = &registry.Emplace<Rune::AnimationComponent>(entity);
			animation->Animation = animationId;
			animation->Playing = true;
			animation->Time = 0.0f;
			m_ShowTimeline = true;
			m_InspectedAssetKind = AssetKind::Animation;
			m_InspectedAssetId = animationId;
		}
		if (skeletonId != Rune::INVALID_ASSET_ID)
		{
			m_InspectedAssetKind = AssetKind::Skeleton;
			m_InspectedAssetId = skeletonId;
		}
		m_AssetActionStatus = std::string(added ? "Added and opened '" : "Opened '") + model->name + "'.";
		FrameInViewport();
		return true;
	}

	void RigEditorLayer::OpenAssetInEditor()
	{
		if (m_InspectedAssetKind == AssetKind::None || m_InspectedAssetId == Rune::INVALID_ASSET_ID)
			return;
		if (m_InspectedAssetKind == AssetKind::Script)
		{
			if (m_Owner)
				m_Owner->SelectScript(m_InspectedAssetId);
			return;
		}
		if (m_InspectedAssetKind == AssetKind::Model)
		{
			OpenModelAsset(m_InspectedAssetId);
			return;
		}
		const Rune::AssetId owner = OwnerModelOfAsset(m_InspectedAssetKind, m_InspectedAssetId);
		if (owner == Rune::INVALID_ASSET_ID)
		{
			m_AssetActionStatus = "No scene model owns this asset.";
			return;
		}
		if (m_InspectedAssetKind == AssetKind::Skeleton)
			OpenModelAsset(owner, m_InspectedAssetId);
		else if (m_InspectedAssetKind == AssetKind::Material)
			OpenModelAsset(owner, Rune::INVALID_ASSET_ID, Rune::INVALID_ASSET_ID, m_InspectedAssetId);
		else if (m_InspectedAssetKind == AssetKind::Animation)
			OpenModelAsset(owner, Rune::INVALID_ASSET_ID, m_InspectedAssetId);
		else if (m_InspectedAssetKind == AssetKind::Texture)
		{
			if (OpenModelAsset(owner))
			{
				m_MaterialTextureSelected = m_InspectedAssetId;
				m_ShowMaterials = true;
			}
		}
	}

	void RigEditorLayer::ReleaseMaterialPreview()
	{
		if (m_MaterialPreviewDescriptor != VK_NULL_HANDLE)
			ImGui_ImplVulkan_RemoveTexture(m_MaterialPreviewDescriptor);
		m_MaterialPreviewDescriptor = VK_NULL_HANDLE;
		m_MaterialPreviewView = VK_NULL_HANDLE;
		m_MaterialPreviewId = Rune::INVALID_ASSET_ID;
	}

	void RigEditorLayer::RenderAssetBrowserPanel()
	{
		if (!m_Owner)
			return;
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		ImGui::SeparatorText("Asset Browser");
		ImGui::SetNextItemWidth(160.0f);
		ImGui::InputTextWithHint("##assetSearch", "Search assets...", m_AssetSearch, sizeof(m_AssetSearch));
		ImGui::SameLine();
		ImGui::SetNextItemWidth(110.0f);
		const char* filters[] = { "All", "Models", "Skeletons", "Materials", "Textures", "Animations", "Scripts" };
		ImGui::Combo("##assetFilter", &m_AssetBrowserFilter, filters, IM_ARRAYSIZE(filters));
		const char* filterLabel = filters[glm::clamp(m_AssetBrowserFilter, 0, IM_ARRAYSIZE(filters) - 1)];
		ImGui::TextDisabled("%s", filterLabel);

		auto lowerCopy = [](std::string value)
		{
			for (char& c : value)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return value;
		};
		const std::string search = lowerCopy(m_AssetSearch);
		const auto matches = [&](const std::string& label)
		{
			return search.empty() || lowerCopy(label).find(search) != std::string::npos;
		};
		struct Row
		{
			AssetKind Kind = AssetKind::None;
			Rune::AssetId Id = Rune::INVALID_ASSET_ID;
			std::string Label;
			std::string Detail;
		};
		std::vector<Row> rows;
		const auto addRow = [&](AssetKind kind, Rune::AssetId id, const std::string& label,
			const std::string& detail)
		{
			if (kind == AssetKind::None || id == Rune::INVALID_ASSET_ID)
				return;
			if (!matches(label) && !matches(detail))
				return;
			rows.push_back(Row{ kind, id, label, detail });
		};
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 1)
		{
			for (const auto& entry : assets.ModelEntriesGet())
			{
				const Rune::ModelAsset* model = assets.ModelTryGet(entry.first);
				const std::string detail = model
					? std::to_string(model->meshes.size()) + " mesh, " +
						std::to_string(model->materialIds.size()) + " mat, " +
						std::to_string(model->animationIds.size()) + " clip"
					: "";
				addRow(AssetKind::Model, entry.first, entry.second, detail);
			}
		}
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 2)
		{
			for (const auto& entry : assets.SkeletonEntriesGet())
			{
				const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(entry.first);
				addRow(AssetKind::Skeleton, entry.first, entry.second, skeleton
					? std::to_string(skeleton->joints.size()) + " joints, " +
						std::to_string(skeleton->ikSolvers.size()) + " IK" : "");
			}
		}
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 3)
		{
			for (const auto& entry : assets.MaterialEntriesGet())
			{
				const Rune::MaterialAsset* material = assets.MaterialTryGet(entry.first);
				size_t textures = 0;
				if (material)
					textures = std::count_if(material->TextureIds.begin(), material->TextureIds.end(),
						[](Rune::AssetId id) { return id != Rune::INVALID_ASSET_ID; });
				addRow(AssetKind::Material, entry.first, entry.second,
					textures > 0 ? std::to_string(textures) + " texture slots" : "no textures");
			}
		}
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 4)
		{
			for (const auto& entry : assets.TextureEntriesGet())
			{
				const Rune::TextureAsset* texture = assets.TextureTryGet(entry.first);
				addRow(AssetKind::Texture, entry.first, entry.second,
					texture ? std::to_string(texture->width) + "x" + std::to_string(texture->height) : "");
			}
		}
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 5)
		{
			for (const auto& entry : assets.AnimationEntriesGet())
				addRow(AssetKind::Animation, entry.first, entry.second, "animation clip");
		}
		if (m_AssetBrowserFilter == 0 || m_AssetBrowserFilter == 6)
		{
			for (const Rune::ScriptAsset& script : assets.ScriptsGet())
			{
				if (!script.Alive)
					continue;
				addRow(AssetKind::Script, script.Id, script.Name, Rune::ScriptKindName(script.Kind));
			}
		}

		const float listHeight = (std::max)(120.0f, ImGui::GetContentRegionAvail().y - 150.0f);
		if (ImGui::BeginChild("##assetBrowserList", ImVec2(0.0f, listHeight), true))
		{
			if (rows.empty())
				ImGui::TextDisabled("No matching assets.");
			for (const Row& row : rows)
			{
				ImGui::PushID(static_cast<int>(row.Kind) * 100000 + static_cast<int>(row.Id));
				const bool selected = row.Kind == m_InspectedAssetKind && row.Id == m_InspectedAssetId;
				if (ImGui::Selectable(row.Label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
				{
					SelectInspectedAsset(row.Kind, row.Id);
					if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						OpenAssetInEditor();
				}
				ImGui::SameLine();
				ImGui::TextDisabled("%s", row.Detail.c_str());
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		ImGui::SeparatorText("Selected Asset");
		ImGui::TextDisabled("GLB-owned assets are reimport-managed. Rename/duplicate/delete apply to editor-owned overrides and generated clips.");
		switch (m_InspectedAssetKind)
		{
		case AssetKind::None:
			ImGui::TextDisabled("Select an asset above to inspect or open it.");
			break;
		case AssetKind::Model:
			if (const Rune::ModelAsset* model = assets.ModelTryGet(m_InspectedAssetId))
				ImGui::Text("%s", model->name.c_str());
			if (ImGui::Button("Open Model in Editor"))
				OpenAssetInEditor();
			break;
		case AssetKind::Skeleton:
			if (const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(m_InspectedAssetId))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", skeleton->name.c_str());
				if (ImGui::InputText("Skeleton Name", nameBuffer, sizeof(nameBuffer)))
				{
					Rune::SkeletonAsset copy = *skeleton;
					copy.name = nameBuffer;
					assets.SkeletonSet(m_InspectedAssetId, copy);
					m_AssetActionStatus = "Skeleton renamed (session; import restores source name).";
				}
			}
			if (ImGui::Button("Open Skeleton Owner Model"))
				OpenAssetInEditor();
			break;
		case AssetKind::Material:
			if (const Rune::MaterialAsset* material = assets.MaterialTryGet(m_InspectedAssetId))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", material->name.c_str());
				if (ImGui::InputText("Material Name", nameBuffer, sizeof(nameBuffer)))
				{
					Rune::MaterialAsset copy = *material;
					copy.name = nameBuffer;
					assets.MaterialSet(m_InspectedAssetId, copy);
					auto& registry = m_Owner->m_Scene.RegistryGet();
					registry.EachEntity([&](Rune::EntityId entity)
					{
						if (auto* mesh = registry.TryGet<Rune::MeshComponent>(entity))
						{
							for (Rune::MaterialOverride& overrideValue : mesh->MaterialOverrides)
							{
								if (overrideValue.Material == m_InspectedAssetId)
									overrideValue.Value.name = nameBuffer;
							}
						}
					});
					m_AssetActionStatus = "Material renamed; existing overrides updated.";
				}
			}
			if (ImGui::Button("Open Owner Model & Edit Material"))
				OpenAssetInEditor();
			if (m_Owner)
			{
				auto& registry = m_Owner->m_Scene.RegistryGet();
				if (auto* mesh = registry.TryGet<Rune::MeshComponent>(m_EntityId))
				{
					const auto it = std::find_if(mesh->MaterialOverrides.begin(), mesh->MaterialOverrides.end(),
						[&](const Rune::MaterialOverride& item) { return item.Material == m_InspectedAssetId; });
					if (it != mesh->MaterialOverrides.end())
					{
						ImGui::SameLine();
						if (ImGui::Button("Reset Entity Override"))
						{
							mesh->MaterialOverrides.erase(it);
							m_AssetActionStatus = "Material override reset to asset default.";
						}
					}
				}
			}
			break;
		case AssetKind::Texture:
			if (const Rune::TextureAsset* texture = assets.TextureTryGet(m_InspectedAssetId))
				ImGui::Text("%ux%u texture", texture->width, texture->height);
			if (OwnerModelOfAsset(AssetKind::Texture, m_InspectedAssetId) != Rune::INVALID_ASSET_ID &&
				ImGui::Button("Open Owner Model & Materials"))
				OpenAssetInEditor();
			break;
		case AssetKind::Animation:
			if (const Rune::AnimationAsset* clip = assets.AnimationTryGet(m_InspectedAssetId))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", clip->name.c_str());
				if (ImGui::InputText("Clip Name", nameBuffer, sizeof(nameBuffer)))
				{
					Rune::AnimationAsset copy = *clip;
					copy.name = nameBuffer;
					assets.AnimationSet(m_InspectedAssetId, copy);
					m_AssetActionStatus = copy.generated
						? "Generated clip renamed." : "Imported clip renamed for this session.";
				}
				ImGui::Text("%.2fs  ·  %zu channels%s", clip->duration, clip->channels.size(),
					clip->generated ? "  ·  generated" : "");
				if (ImGui::Button("Preview in Timeline"))
					OpenAssetInEditor();
				const Rune::AssetId ownerModel = OwnerModelOfAsset(AssetKind::Animation, m_InspectedAssetId);
				if (ownerModel != Rune::INVALID_ASSET_ID)
				{
					ImGui::SameLine();
					if (ImGui::Button("Duplicate Clip"))
					{
						const Rune::AssetId copyId = assets.AnimationDuplicate(ownerModel, m_InspectedAssetId);
						if (copyId != Rune::INVALID_ASSET_ID)
						{
							SelectInspectedAsset(AssetKind::Animation, copyId);
							m_AssetActionStatus = "Duplicated clip as generated asset.";
						}
					}
					if (clip->generated)
					{
						ImGui::SameLine();
						if (ImGui::Button("Delete Generated Clip"))
						{
							const Rune::AssetId deleted = m_InspectedAssetId;
							if (assets.AnimationRemoveGenerated(ownerModel, deleted))
							{
								auto& registry = m_Owner->m_Scene.RegistryGet();
								registry.EachEntity([&](Rune::EntityId entity)
								{
									auto* animation = registry.TryGet<Rune::AnimationComponent>(entity);
									if (!animation)
										return;
									if (animation->Animation == deleted)
										animation->Animation = Rune::INVALID_ASSET_ID;
									for (Rune::AnimationState& state : animation->States)
									{
										if (state.Clip == deleted) state.Clip = Rune::INVALID_ASSET_ID;
										if (state.SecondClip == deleted) state.SecondClip = Rune::INVALID_ASSET_ID;
										if (state.ThirdClip == deleted) state.ThirdClip = Rune::INVALID_ASSET_ID;
										if (state.FourthClip == deleted) state.FourthClip = Rune::INVALID_ASSET_ID;
										for (Rune::AnimationBlendNode& node : state.BlendNodes)
											if (node.Clip == deleted) node.Clip = Rune::INVALID_ASSET_ID;
									}
									for (Rune::AnimationLayer& layer : animation->Layers)
										if (layer.Clip == deleted) layer.Clip = Rune::INVALID_ASSET_ID;
								});
								m_InspectedAssetKind = AssetKind::None;
								m_InspectedAssetId = Rune::INVALID_ASSET_ID;
								m_AssetActionStatus = "Deleted generated clip and cleared references.";
							}
						}
					}
				}
			}
			break;
		case AssetKind::Script:
			if (const Rune::ScriptAsset* script = assets.ScriptTryGet(m_InspectedAssetId))
			{
				ImGui::Text("%s", script->Name.c_str());
				ImGui::TextDisabled("%s  ·  %s", Rune::ScriptKindName(script->Kind),
					script->SourcePath.empty() ? "(memory)" : script->SourcePath.filename().string().c_str());
				if (ImGui::Button("Open Script in Main Editor"))
					OpenAssetInEditor();
				ImGui::SameLine();
				if (ImGui::Button("Delete Script"))
				{
					if (assets.ScriptDelete(m_InspectedAssetId))
					{
						m_InspectedAssetKind = AssetKind::None;
						m_InspectedAssetId = Rune::INVALID_ASSET_ID;
						m_AssetActionStatus = "Marked script deleted.";
					}
				}
			}
			break;
		}
		if (!m_AssetActionStatus.empty())
			ImGui::TextWrapped("%s", m_AssetActionStatus.c_str());
	}

	void RigEditorLayer::RenderAssetOverviewPanel()
	{
		if (!m_Owner)
			return;
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		ImGui::SeparatorText("Asset Overview");
		AssetKind kind = m_InspectedAssetKind;
		Rune::AssetId id = m_InspectedAssetId;
		if (kind == AssetKind::None && m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
		{
			if (const auto* mesh = m_Owner->m_Scene.RegistryGet().TryGet<Rune::MeshComponent>(m_EntityId))
			{
				kind = AssetKind::Model;
				id = mesh->Model;
			}
		}
		if (kind == AssetKind::None || id == Rune::INVALID_ASSET_ID)
		{
			ImGui::TextDisabled("Select an asset in Asset Browser or open a mesh entity.");
			return;
		}
		if (kind == AssetKind::Model)
		{
			const Rune::ModelAsset* model = assets.ModelTryGet(id);
			if (!model)
			{
				ImGui::TextDisabled("Model asset is not loaded.");
				return;
			}
			ImGui::Text("%s", model->name.c_str());
			ImGui::TextDisabled("Model asset #%u", id);
			const std::filesystem::path source = assets.ModelSourcePathGet(id);
			if (!source.empty())
				ImGui::TextWrapped("Source: %s", source.string().c_str());
			size_t vertices = 0;
			size_t indices = 0;
			for (const Rune::ModelMesh& modelMesh : model->meshes)
			{
				if (const Rune::MeshAsset* mesh = assets.MeshTryGet(modelMesh.Mesh))
				{
					vertices += mesh->vertexCount;
					indices += mesh->indexCount;
				}
			}
			ImGui::Text("Meshes: %zu   Vertices: %zu   Indices: %zu", model->meshes.size(), vertices, indices);
			ImGui::Text("Materials: %zu   Skeletons: %zu   Clips: %zu",
				model->materialIds.size(), model->skeletonIds.size(), model->animationIds.size());
			if (model->hasBounds)
			{
				const glm::vec3 size = model->boundsMax - model->boundsMin;
				ImGui::Text("Bounds: %.2f x %.2f x %.2f", size.x, size.y, size.z);
			}
			if (ImGui::Button("Open Owner Entity & Model"))
				OpenModelAsset(id);
			ImGui::SeparatorText("Asset Lists");
			for (const Rune::AssetId materialId : model->materialIds)
			{
				const Rune::MaterialAsset* material = assets.MaterialTryGet(materialId);
				if (ImGui::Selectable((material ? material->name : "Material #" + std::to_string(materialId)).c_str()))
					SelectInspectedAsset(AssetKind::Material, materialId);
			}
			for (const Rune::AssetId skeletonId : model->skeletonIds)
			{
				const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
				ImGui::PushID(static_cast<int>(skeletonId) + 500);
				if (ImGui::Selectable(skeleton ? skeleton->name.c_str() : "Skeleton"))
					SelectInspectedAsset(AssetKind::Skeleton, skeletonId);
				ImGui::PopID();
			}
			for (const Rune::AssetId animationId : model->animationIds)
			{
				const Rune::AnimationAsset* clip = assets.AnimationTryGet(animationId);
				ImGui::PushID(static_cast<int>(animationId) + 900);
				if (ImGui::Selectable(clip ? clip->name.c_str() : "Clip"))
					SelectInspectedAsset(AssetKind::Animation, animationId);
				ImGui::PopID();
			}
			return;
		}
		if (kind == AssetKind::Skeleton)
		{
			const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(id);
			if (!skeleton)
			{
				ImGui::TextDisabled("Skeleton asset is not loaded.");
				return;
			}
			ImGui::Text("%s", skeleton->name.c_str());
			ImGui::TextDisabled("Skeleton asset #%u  ·  owner model #%u", id, OwnerModelOfAsset(kind, id));
			size_t controls = 0;
			for (const Rune::SkeletonJoint& joint : skeleton->joints)
				controls += joint.control ? 1 : 0;
			ImGui::Text("Joints: %zu (%zu control)   IK: %zu   Rig constraints: %zu   Sockets: %zu",
				skeleton->joints.size(), controls, skeleton->ikSolvers.size(),
				skeleton->rigConstraints.size(), skeleton->sockets.size());
			std::vector<std::string> issues;
			const bool humanoidValid = Rune::SkeletonHumanoidValidate(*skeleton, issues);
			ImGui::TextColored(humanoidValid ? ImVec4(0.5f, 0.9f, 0.6f, 1.0f) : ImVec4(0.98f, 0.73f, 0.30f, 1.0f),
				humanoidValid ? "Humanoid profile valid" : "Humanoid profile incomplete (%d issue(s))",
				static_cast<int>(issues.size()));
			if (ImGui::Button("Open Skeleton"))
				OpenAssetInEditor();
			return;
		}
		if (kind == AssetKind::Material)
		{
			const Rune::MaterialAsset* material = assets.MaterialTryGet(id);
			if (!material)
			{
				ImGui::TextDisabled("Material asset is not loaded.");
				return;
			}
			ImGui::Text("%s", material->name.c_str());
			ImGui::TextDisabled("Material asset #%u  ·  owner model #%u", id, OwnerModelOfAsset(kind, id));
			ImGui::ColorButton("##overviewMaterialColor", ImVec4(material->baseColorFactor.r,
				material->baseColorFactor.g, material->baseColorFactor.b, material->baseColorFactor.a));
			ImGui::SameLine();
			ImGui::Text("Metallic %.2f   Roughness %.2f", material->metallicFactor, material->roughnessFactor);
			const char* alphaNames[] = { "Opaque", "Mask", "Blend" };
			ImGui::Text("Alpha: %s  ·  Double Sided: %s  ·  Unlit: %s",
				alphaNames[static_cast<int>(glm::clamp(static_cast<int>(material->alphaMode), 0, 2))],
				material->doubleSided ? "yes" : "no", material->unlit ? "yes" : "no");
			const size_t textures = std::count_if(material->TextureIds.begin(), material->TextureIds.end(),
				[](Rune::AssetId textureId) { return textureId != Rune::INVALID_ASSET_ID; });
			ImGui::Text("Assigned texture slots: %zu / %zu", textures, Rune::MaterialTextureCount);
			if (ImGui::Button("Open Owner Model & Edit"))
				OpenAssetInEditor();
			if (ImGui::Button("Inspect Textures"))
			{
				m_MaterialSelected = id;
				m_ShowMaterials = true;
			}
			return;
		}
		if (kind == AssetKind::Texture)
		{
			const Rune::TextureAsset* texture = assets.TextureTryGet(id);
			if (!texture)
			{
				ImGui::TextDisabled("Texture asset is not loaded.");
				return;
			}
			ImGui::Text("Texture #%u", id);
			const std::filesystem::path source = assets.TextureSourcePathGet(id);
			ImGui::TextWrapped("Source: %s", source.empty() ? "(embedded)" : source.string().c_str());
			ImGui::Text("Size: %ux%u   Format: %d", texture->width, texture->height,
				static_cast<int>(texture->format));
			const Rune::AssetId owner = OwnerModelOfAsset(kind, id);
			ImGui::TextDisabled("Owner model: %u", owner);
			if (owner != Rune::INVALID_ASSET_ID && ImGui::Button("Open Owner Model"))
				OpenAssetInEditor();
			if (ImGui::Button("Show in Materials"))
			{
				m_MaterialTextureSelected = id;
				m_ShowMaterials = true;
			}
			return;
		}
		if (kind == AssetKind::Animation)
		{
			const Rune::AnimationAsset* clip = assets.AnimationTryGet(id);
			if (!clip)
			{
				ImGui::TextDisabled("Animation asset is not loaded.");
				return;
			}
			ImGui::Text("%s", clip->name.c_str());
			ImGui::TextDisabled("Animation asset #%u  ·  owner model #%u%s", id,
				OwnerModelOfAsset(kind, id), clip->generated ? "  ·  generated" : "");
			size_t keys = 0;
			for (const Rune::AnimationChannel& channel : clip->channels)
				keys += channel.keyframes.size();
			ImGui::Text("Duration: %.3fs   Channels: %zu   Keyframes: %zu",
				clip->duration, clip->channels.size(), keys);
			if (ImGui::Button("Preview in Timeline"))
				OpenAssetInEditor();
			return;
		}
		if (kind == AssetKind::Script)
		{
			const Rune::ScriptAsset* script = assets.ScriptTryGet(id);
			if (!script)
			{
				ImGui::TextDisabled("Script asset is not loaded.");
				return;
			}
			ImGui::Text("%s", script->Name.c_str());
			ImGui::TextDisabled("%s  ·  %s", Rune::ScriptKindName(script->Kind),
				script->SourcePath.empty() ? "(memory)" : script->SourcePath.string().c_str());
			ImGui::Text("Source lines: %zu", static_cast<size_t>(std::count(script->Source.begin(),
				script->Source.end(), '\n')) + 1);
			if (ImGui::Button("Open in Main Editor"))
				m_Owner->SelectScript(id);
		}
	}

	void RigEditorLayer::RenderMaterialsTextureSection(Rune::AssetId materialId)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const Rune::MaterialAsset* material = assets.MaterialTryGet(materialId);
		if (!material)
			return;
		ImGui::SeparatorText("Textures");
		const char* slotNames[static_cast<int>(Rune::MaterialTextureSlot::Count)] = {
			"Base Color", "Metal/Rough", "Normal", "Emissive", "Occlusion", "Specular",
			"Specular Color", "Clearcoat", "Clearcoat Rough", "Clearcoat Normal", "Sheen Color",
			"Sheen Rough", "Anisotropy", "Transmission", "Thickness", "Diffuse Trans",
			"Diffuse Trans Color", "Iridescence", "Iridescence Thick"
		};
		bool anyAssigned = false;
		for (int slotIndex = 0; slotIndex < static_cast<int>(Rune::MaterialTextureSlot::Count); ++slotIndex)
		{
			const Rune::AssetId textureId = material->TextureIds[static_cast<std::size_t>(slotIndex)];
			if (textureId == Rune::INVALID_ASSET_ID)
				continue;
			anyAssigned = true;
			const Rune::TextureAsset* texture = assets.TextureTryGet(textureId);
			const std::string label = std::string(slotNames[slotIndex]) + ": Texture #" +
				std::to_string(textureId) + "  (" + std::to_string(texture ? texture->width : 0) + "x" +
				std::to_string(texture ? texture->height : 0) + ")";
			ImGui::PushID(slotIndex + 5200);
			if (ImGui::Selectable(label.c_str(), m_MaterialTextureSelected == textureId))
				m_MaterialTextureSelected = textureId;
			ImGui::PopID();
		}
		if (!anyAssigned)
			ImGui::TextDisabled("No textures assigned to this material.");

		const auto textureEntries = assets.TextureEntriesGet();
		const Rune::TextureAsset* selectedTexture = assets.TextureTryGet(m_MaterialTextureSelected);
		const std::string previewLabel = selectedTexture
			? "Texture #" + std::to_string(m_MaterialTextureSelected) : "Inspect a texture...";
		if (ImGui::BeginCombo("Inspect Texture", previewLabel.c_str()))
		{
			for (const auto& [id, label] : textureEntries)
			{
				const std::string item = label + "##materialTextureInspect" + std::to_string(id);
				if (ImGui::Selectable(item.c_str(), id == m_MaterialTextureSelected))
					m_MaterialTextureSelected = id;
			}
			ImGui::EndCombo();
		}
		selectedTexture = assets.TextureTryGet(m_MaterialTextureSelected);
		if (!selectedTexture)
			return;
		if (m_MaterialPreviewDescriptor == VK_NULL_HANDLE || m_MaterialPreviewId != m_MaterialTextureSelected ||
			m_MaterialPreviewView != selectedTexture->view)
		{
			ReleaseMaterialPreview();
			if (selectedTexture->view != VK_NULL_HANDLE)
			{
				m_MaterialPreviewDescriptor = ImGui_ImplVulkan_AddTexture(selectedTexture->sampler,
					selectedTexture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				m_MaterialPreviewId = m_MaterialTextureSelected;
				m_MaterialPreviewView = selectedTexture->view;
			}
		}
		if (m_MaterialPreviewDescriptor != VK_NULL_HANDLE)
		{
			const float maxSize = 190.0f;
			const float aspect = selectedTexture->height > 0
				? static_cast<float>(selectedTexture->width) / static_cast<float>(selectedTexture->height) : 1.0f;
			const ImVec2 size = aspect >= 1.0f
				? ImVec2(maxSize, maxSize / aspect) : ImVec2(maxSize * aspect, maxSize);
			ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_MaterialPreviewDescriptor)), size);
		}
		ImGui::Text("Texture #%u  ·  %ux%u  ·  format %d", m_MaterialTextureSelected,
			selectedTexture->width, selectedTexture->height, static_cast<int>(selectedTexture->format));
		const std::filesystem::path source = assets.TextureSourcePathGet(m_MaterialTextureSelected);
		ImGui::TextWrapped("Source: %s", source.empty() ? "(embedded)" : source.string().c_str());
		int usedBy = 0;
		for (const auto& [id, label] : assets.MaterialEntriesGet())
		{
			const Rune::MaterialAsset* entryMaterial = assets.MaterialTryGet(id);
			if (entryMaterial && std::find(entryMaterial->TextureIds.begin(), entryMaterial->TextureIds.end(),
				m_MaterialTextureSelected) != entryMaterial->TextureIds.end())
			{
				ImGui::PushID(static_cast<int>(id) + 5600);
				ImGui::BulletText("%s", label.c_str());
				ImGui::PopID();
				++usedBy;
			}
		}
		if (usedBy == 0)
			ImGui::TextDisabled("Not referenced by any loaded material.");
	}

	void RigEditorLayer::RenderMaterialsPanel()
	{
		if (!m_Owner)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		const Rune::ModelAsset* model = ModelGet();
		ImGui::SeparatorText("Materials");
		if (!model || model->materialIds.empty())
		{
			ImGui::TextDisabled("This entity has no material assets.");
			return;
		}
		if (m_InspectedAssetKind == AssetKind::Material &&
			std::find(model->materialIds.begin(), model->materialIds.end(), m_InspectedAssetId) != model->materialIds.end())
		{
			m_MaterialSelected = m_InspectedAssetId;
		}
		if (std::find(model->materialIds.begin(), model->materialIds.end(), m_MaterialSelected) == model->materialIds.end())
			m_MaterialSelected = model->materialIds.front();
		const auto materialLabel = [&](Rune::AssetId id) -> std::string
		{
			const Rune::MaterialAsset* material = assets.MaterialTryGet(id);
			return material && !material->name.empty() ? material->name : "Material #" + std::to_string(id);
		};
		if (ImGui::BeginCombo("Material Slot", materialLabel(m_MaterialSelected).c_str()))
		{
			for (const Rune::AssetId id : model->materialIds)
			{
				const std::string item = materialLabel(id) + "##materialSlot" + std::to_string(id);
				if (ImGui::Selectable(item.c_str(), id == m_MaterialSelected))
					m_MaterialSelected = id;
			}
			ImGui::EndCombo();
		}
		auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_EntityId);
		if (!meshComponent)
			return;
		const Rune::AssetId materialId = m_MaterialSelected;
		const Rune::MaterialAsset* baseMaterial = assets.MaterialTryGet(materialId);
		if (!baseMaterial)
		{
			ImGui::TextDisabled("Selected material is not loaded.");
			return;
		}
		auto overrideIt = std::find_if(meshComponent->MaterialOverrides.begin(), meshComponent->MaterialOverrides.end(),
			[materialId](const Rune::MaterialOverride& item) { return item.Material == materialId; });
		bool hasOverride = overrideIt != meshComponent->MaterialOverrides.end();
		Rune::MaterialAsset working = hasOverride ? overrideIt->Value : *baseMaterial;
		ImGui::Text("%s", materialLabel(materialId).c_str());
		ImGui::TextDisabled("Material #%u  ·  %s", materialId,
			hasOverride ? "Entity override (saved with scene)" : "Shared asset default");
		if (hasOverride && ImGui::IsItemHovered())
			ImGui::SetTooltip("Edits create a per-entity MaterialOverride saved in the scene.");
		char nameBuffer[128]{};
		std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", working.name.c_str());
		bool changed = false;
		if (ImGui::InputText("Material Name", nameBuffer, sizeof(nameBuffer)))
		{
			working.name = nameBuffer;
			changed = true;
		}
		EditorUi::MaterialEditorFields(working, assets, changed);
		if (changed)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
			if (hasOverride)
				overrideIt->Value = working;
			else
			{
				meshComponent->MaterialOverrides.push_back(Rune::MaterialOverride{ materialId, working });
				hasOverride = true;
			}
		}
		if (hasOverride)
		{
			ImGui::Separator();
			if (ImGui::Button("Reset to Asset Default"))
			{
				HistoryPushLastIdle();
				meshComponent->MaterialOverrides.erase(
					std::remove_if(meshComponent->MaterialOverrides.begin(), meshComponent->MaterialOverrides.end(),
						[materialId](const Rune::MaterialOverride& item) { return item.Material == materialId; }),
					meshComponent->MaterialOverrides.end());
				hasOverride = false;
			}
		}
		RenderMaterialsTextureSection(materialId);
	}

	void RigEditorLayer::RenderAnimationTimelineWidget(Rune::AnimationComponent& animation,
		const Rune::ModelAsset* model, bool& changed)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const Rune::AnimationState* currentState = nullptr;
		for (const Rune::AnimationState& state : animation.States)
		{
			if (state.Name == animation.CurrentState)
			{
				currentState = &state;
				break;
			}
		}
		if (!currentState && !animation.States.empty() && animation.CurrentState.empty())
			currentState = &animation.States.front();
		Rune::AssetId clipId = animation.Animation;
		if (currentState)
		{
			clipId = currentState->Clip != Rune::INVALID_ASSET_ID
				? currentState->Clip : (model ? model->primaryAnimationId : Rune::INVALID_ASSET_ID);
			if (currentState->BindPose)
				clipId = Rune::INVALID_ASSET_ID;
		}
		else if (clipId == Rune::INVALID_ASSET_ID && model)
			clipId = model->primaryAnimationId;
		const Rune::AnimationAsset* activeClip = assets.AnimationTryGet(clipId);
		const float duration = activeClip && activeClip->duration > 0.0001f ? activeClip->duration : 0.0f;

		ImGui::AlignTextToFramePadding();
		if (ImGui::Button(animation.Playing ? "Pause" : "Play"))
		{
			animation.Playing = !animation.Playing;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Stop"))
		{
			animation.Playing = false;
			animation.Time = 0.0f;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("|<"))
		{
			animation.Playing = false;
			animation.Time = 0.0f;
			changed = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Go to start");
		ImGui::SameLine();
		if (ImGui::SmallButton("-1f"))
		{
			animation.Playing = false;
			animation.Time = (std::max)(0.0f, animation.Time - 1.0f / 30.0f);
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+1f"))
		{
			animation.Playing = false;
			animation.Time = duration > 0.0f
				? (std::min)(duration, animation.Time + 1.0f / 30.0f) : animation.Time;
			changed = true;
		}
		ImGui::SameLine();
		ImGui::Checkbox("Loop##timeline", &animation.Loop);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(90.0f);
		ImGui::DragFloat("Speed##timeline", &animation.Speed, 0.01f, -10.0f, 10.0f);
		ImGui::SameLine();
		ImGui::TextDisabled("Time %.3f / %.3f s", animation.Time, duration);
		if (activeClip)
			ImGui::TextDisabled("Active: %s%s", activeClip->name.c_str(),
				activeClip->generated ? "  [generated]" : "");
		else
			ImGui::TextDisabled("No active clip (bind pose / no clip).");

		const ImVec2 rulerSize(ImGui::GetContentRegionAvail().x, 54.0f);
		const ImVec2 rulerMin = ImGui::GetCursorScreenPos();
		const ImVec2 rulerMax(rulerMin.x + rulerSize.x, rulerMin.y + rulerSize.y);
		ImGui::InvisibleButton("##animationTimelineRuler", rulerSize);
		const ImGuiIO& io = ImGui::GetIO();
		const bool rulerActive = ImGui::IsItemActive();
		if (duration > 0.0f && rulerActive && ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			const float normalized = glm::clamp((io.MousePos.x - rulerMin.x) / (std::max)(rulerSize.x, 1.0f), 0.0f, 1.0f);
			animation.Time = normalized * duration;
			animation.Playing = false;
			changed = true;
		}
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(rulerMin, rulerMax, IM_COL32(24, 26, 32, 235), 3.0f);
		draw->AddRect(rulerMin, rulerMax, IM_COL32(90, 98, 112, 255), 3.0f);
		const int tickCount = 8;
		for (int tick = 0; tick <= tickCount; ++tick)
		{
			const float t = static_cast<float>(tick) / static_cast<float>(tickCount);
			const float x = rulerMin.x + t * rulerSize.x;
			draw->AddLine(ImVec2(x, rulerMin.y + 20.0f), ImVec2(x, rulerMin.y + (tick % 2 == 0 ? rulerSize.y : 28.0f)),
				IM_COL32(255, 255, 255, tick % 2 == 0 ? 70 : 35));
			if (tick % 2 == 0 && duration > 0.0f)
			{
				char tickLabel[32]{};
				std::snprintf(tickLabel, sizeof(tickLabel), "%.2f", t * duration);
				draw->AddText(ImVec2(x + 2.0f, rulerMin.y + 3.0f), IM_COL32(190, 198, 212, 220), tickLabel);
			}
		}
		std::vector<std::pair<float, std::string>> markers;
		if (currentState)
		{
			for (const Rune::AnimationStateEvent& event : currentState->Events)
			{
				if (event.Enabled)
					markers.emplace_back(event.Time, event.Name);
			}
		}
		for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
		{
			if (binding.Enabled && binding.Source == Rune::AnimationEventSourceType::StateTime &&
				(binding.SourceState.empty() ||
					(currentState && binding.SourceState == currentState->Name)))
				markers.emplace_back(binding.Time, binding.Event);
		}
		if (duration > 0.0f)
		{
			for (const auto& [time, name] : markers)
			{
				const float t = glm::clamp(time / duration, 0.0f, 1.0f);
				const float x = rulerMin.x + t * rulerSize.x;
				draw->AddTriangleFilled(ImVec2(x, rulerMin.y + 36.0f), ImVec2(x - 5.0f, rulerMin.y + 46.0f),
					ImVec2(x + 5.0f, rulerMin.y + 46.0f), IM_COL32(255, 190, 80, 255));
				draw->AddLine(ImVec2(x, rulerMin.y + 20.0f), ImVec2(x, rulerMin.y + 36.0f),
					IM_COL32(255, 190, 80, 180));
			}
			const float playheadX = rulerMin.x +
				glm::clamp(duration > 0.0f ? animation.Time / duration : 0.0f, 0.0f, 1.0f) * rulerSize.x;
			draw->AddLine(ImVec2(playheadX, rulerMin.y), ImVec2(playheadX, rulerMax.y), IM_COL32(120, 235, 150, 255), 2.0f);
		}
		if (ImGui::IsItemHovered())
		{
			std::string tooltip = "Click/drag to scrub";
			for (const auto& [time, name] : markers)
				tooltip += "\n" + name + " @ " + std::to_string(time) + "s";
			ImGui::SetTooltip("%s", tooltip.c_str());
		}

		if (model && !model->animationIds.empty())
		{
			ImGui::SeparatorText("Clips");
			for (const Rune::AssetId id : model->animationIds)
			{
				const Rune::AnimationAsset* clip = assets.AnimationTryGet(id);
				if (!clip)
					continue;
				ImGui::PushID(static_cast<int>(id) + 5800);
				const std::string label = clip->name + "  (" + std::to_string(clip->duration).substr(0, 5) +
					"s)" + (clip->generated ? "  [generated]" : "");
				if (ImGui::Selectable(label.c_str(), animation.Animation == id))
				{
					animation.Animation = id;
					animation.Time = 0.0f;
					animation.Playing = true;
					changed = true;
				}
				ImGui::PopID();
			}
			if (animation.Animation == Rune::INVALID_ASSET_ID)
				ImGui::TextDisabled("Using model primary clip.");
		}

		ImGui::SeparatorText("Current State");
		if (animation.States.empty())
			ImGui::TextDisabled("No states: direct clip playback.");
		else
		{
			const char* preview = animation.CurrentState.empty() ? "(first state)" : animation.CurrentState.c_str();
			if (ImGui::BeginCombo("Preview State", preview))
			{
				for (const Rune::AnimationState& state : animation.States)
				{
					if (ImGui::Selectable(state.Name.c_str(), animation.CurrentState == state.Name))
					{
						animation.CurrentState = state.Name;
						animation.Time = 0.0f;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::TextDisabled("Previous: %s  ·  Transition: %.2f / %.2f s",
				animation.PreviousState.empty() ? "-" : animation.PreviousState.c_str(),
				animation.TransitionElapsed, animation.TransitionDuration);
		}
		if (changed && !m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
	}

	void RigEditorLayer::RenderAnimationTimelinePanel()
	{
		if (!m_Owner)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
		const Rune::ModelAsset* model = ModelGet();
		ImGui::SeparatorText("Timeline");
		if (!animation)
		{
			if (!model || model->animationIds.empty())
			{
				ImGui::TextDisabled("This entity has no animation component or model clips.");
				return;
			}
			if (ImGui::Button("Add Animation Component"))
			{
				HistoryPushCurrent();
				animation = &registry.Emplace<Rune::AnimationComponent>(m_EntityId);
				animation->Playing = true;
			}
			else
				return;
		}
		bool changed = false;
		RenderAnimationTimelineWidget(*animation, model, changed);
		RenderAnimationControllerSection(model);
	}

	void RigEditorLayer::RenderCharacterPanel()
	{
		if (!m_Owner)
			return;
		ImGui::SeparatorText("Character");
		const Rune::SkeletonAsset* skeleton = SkeletonGet();
		if (!skeleton)
		{
			ImGui::TextDisabled("Character setup requires a mesh with a loaded skeleton.");
			return;
		}
		const Rune::AssetId skeletonId = SkeletonIdGet();
		RenderCharacterSection(*skeleton, skeletonId);
		RenderHumanoidSection(*skeleton, skeletonId);
		RenderIkSolverSection(*skeleton, skeletonId);
	}

	void RigEditorLayer::RenderPhysicsPanel()
	{
		if (!m_Owner)
			return;
		ImGui::SeparatorText("Physics");
		RenderPhysicsSolverSection();
		const Rune::SkeletonAsset* skeleton = SkeletonGet();
		if (skeleton)
		{
			RenderRigConstraintSection(*skeleton, SkeletonIdGet());
			if (m_SelectedBone >= 0 && m_SelectedBone < static_cast<int>(skeleton->joints.size()))
				m_Owner->RenderRigBonePhysicsInspector(m_EntityId, m_SkeletonSlot, m_SelectedBone);
			else
				ImGui::TextDisabled("Select a bone in the Hierarchy to edit its colliders and constraints.");
		}
	}

	void RigEditorLayer::RenderInputPanel()
	{
		if (!m_Owner)
			return;
		ImGui::SeparatorText("Input");
		RenderInputActionsSection();
		const Rune::SkeletonAsset* skeleton = SkeletonGet();
		if (skeleton && m_SelectedBone >= 0 && m_SelectedBone < static_cast<int>(skeleton->joints.size()) &&
			skeleton->joints[static_cast<std::size_t>(m_SelectedBone)].control)
			RenderControlBindingSection(*skeleton, SkeletonIdGet(), m_SelectedBone);
		else if (skeleton)
			ImGui::TextDisabled("Select a control bone to edit its Control Bindings.");
	}

	void RigEditorLayer::RenderValidationPanel()
	{
		if (!m_Owner)
			return;
		ImGui::SeparatorText("Validation");
		const Rune::SkeletonAsset* skeleton = SkeletonGet();
		if (skeleton)
			RenderValidationSection(*skeleton, SkeletonIdGet());
		else
		{
			const Rune::ModelAsset* model = ModelGet();
			if (!model)
			{
				ImGui::TextDisabled("No loaded model asset to validate.");
				return;
			}
			ImGui::TextDisabled("Model: %s", model->name.c_str());
			if (model->meshes.empty())
				ImGui::BulletText("Model has no mesh instances.");
			if (model->materialIds.empty())
				ImGui::BulletText("Model has no material assets.");
			if (model->animationIds.empty())
				ImGui::TextDisabled("No animation clips loaded.");
			else
				ImGui::TextDisabled("%zu animation clip(s) loaded.", model->animationIds.size());
		}
	}

void RigEditorLayer::RenderIkSolverSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
{
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const int jointCount = static_cast<int>(skeleton.joints.size());
	ImGui::SeparatorText("IK Solvers");

	auto boneLabel = [&](int boneIndex) -> std::string {
		if (boneIndex < 0 || boneIndex >= jointCount)
			return "None";
		std::string label = BoneNameGet(skeleton, boneIndex);
		if (skeleton.joints[static_cast<std::size_t>(boneIndex)].control)
			label += " [Control]";
		return label;
	};
	auto boneCombo = [&](const char* label, int& value) -> bool {
		bool changed = false;
		ImGui::PushID(label);
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("##bone", boneLabel(value).c_str()))
		{
			if (ImGui::Selectable("None", value < 0))
			{
				value = -1;
				changed = true;
			}
			for (int boneIndex = 0; boneIndex < jointCount; ++boneIndex)
			{
				const std::string item = boneLabel(boneIndex) + "##" + std::to_string(boneIndex);
				if (ImGui::Selectable(item.c_str(), value == boneIndex))
				{
					value = boneIndex;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();
		return changed;
	};

	int firstControl = -1;
	for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
	{
		if (skeleton.joints[static_cast<std::size_t>(jointIndex)].control)
		{
			firstControl = jointIndex;
			break;
		}
	}
	const bool selectedDeformBone = m_SelectedBone >= 0 && m_SelectedBone < jointCount &&
		!skeleton.joints[static_cast<std::size_t>(m_SelectedBone)].control;
	const bool canCreateSolver = selectedDeformBone && firstControl >= 0;
	ImGui::BeginDisabled(!canCreateSolver);
	if (ImGui::Button("Create IK Solver"))
	{
		HistoryPushCurrent();
		Rune::SkeletonIkSolver solver;
		solver.name = "IK " + std::to_string(skeleton.ikSolvers.size() + 1);
		solver.type = Rune::SkeletonIkType::TwoBone;
		solver.endBone = m_SelectedBone;
		solver.targetBone = firstControl;
		solver.chainLength = 2;
		solver.iterations = 16;
		solver.enabled = true;
		assets.SkeletonIkSolverAdd(skeletonId, solver);
	}
	ImGui::SameLine();
	if (ImGui::Button("Auto IK Chain (Selected Bone)"))
	{
		HistoryPushCurrent();
		const int endBone = m_SelectedBone;
		const int parent = skeleton.joints[static_cast<std::size_t>(endBone)].parent;
		const int grandParent = parent >= 0 ? skeleton.joints[static_cast<std::size_t>(parent)].parent : -1;
		std::vector<glm::mat4> bindWorlds;
		Rune::EvaluateSkeletonJointWorldMatrices(skeleton, nullptr, 0.0f, nullptr, bindWorlds);
		const glm::vec3 endPosition = endBone < static_cast<int>(bindWorlds.size())
			? glm::vec3(bindWorlds[static_cast<std::size_t>(endBone)][3]) : glm::vec3(0.0f);
		const std::string controlName = skeleton.joints[static_cast<std::size_t>(endBone)].name + "_IK";
		const int controlBone = assets.SkeletonControlBoneAdd(skeletonId, controlName, -1,
			glm::translate(glm::mat4(1.0f), endPosition));
		if (controlBone >= 0)
		{
			if (const Rune::SkeletonAsset* updated = assets.SkeletonTryGet(skeletonId))
			{
				if (controlBone < static_cast<int>(updated->joints.size()))
				{
					Rune::SkeletonAsset edited = *updated;
					Rune::SkeletonJoint& controlJoint = edited.joints[static_cast<std::size_t>(controlBone)];
					controlJoint.controlShape = Rune::SkeletonControlShape::Diamond;
					controlJoint.controlColor = glm::vec3(1.0f, 0.72f, 0.2f);
					controlJoint.controlSize = 0.1f;
					assets.SkeletonSet(skeletonId, edited);
				}
			}
			Rune::SkeletonIkSolver solver;
			solver.name = "IK " + skeleton.joints[static_cast<std::size_t>(endBone)].name;
			solver.type = grandParent >= 0 ? Rune::SkeletonIkType::TwoBone : Rune::SkeletonIkType::Ccd;
			solver.endBone = endBone;
			solver.targetBone = controlBone;
			solver.chainRootBone = grandParent >= 0 ? grandParent : parent;
			solver.chainLength = 2;
			solver.iterations = 16;
			solver.enabled = true;
			assets.SkeletonIkSolverAdd(skeletonId, solver);
		}
	}
	ImGui::EndDisabled();
	if (!canCreateSolver)
		ImGui::TextDisabled("Select a deform bone; mark a bone as Control Bone for the IK target, or use Auto IK Chain.");
	if (skeleton.ikSolvers.empty())
	{
		ImGui::TextDisabled("Select a bone and create a solver;");
		ImGui::TextDisabled("use a Control Bone as the default target.");
		return;
	}

	auto* animation = m_Owner ? m_Owner->m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(m_EntityId) : nullptr;
	if (animation)
	{
		if (animation->IkWeights.size() < skeleton.ikSolvers.size())
			animation->IkWeights.resize(skeleton.ikSolvers.size(), 1.0f);
		if (animation->IkEnabled.size() < skeleton.ikSolvers.size())
			animation->IkEnabled.resize(skeleton.ikSolvers.size(), 1);
	}

	int removeIndex = -1;
	for (int solverIndex = 0; solverIndex < static_cast<int>(skeleton.ikSolvers.size()); ++solverIndex)
	{
		Rune::SkeletonIkSolver solver = skeleton.ikSolvers[static_cast<std::size_t>(solverIndex)];
		bool changed = false;
		ImGui::PushID(solverIndex);
		ImGui::Separator();
		changed |= ImGui::Checkbox("Enabled##ik", &solver.enabled);
		ImGui::SameLine();
		if (ImGui::SmallButton("Remove##ik"))
		{
			removeIndex = solverIndex;
		}
		char nameBuffer[128]{};
		std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", solver.name.c_str());
		if (ImGui::InputText("Name##ik", nameBuffer, sizeof(nameBuffer)))
		{
			solver.name = nameBuffer;
			changed = true;
		}
		const char* types[] = { "Two Bone", "CCD", "FABRIK", "Aim" };
		int type = static_cast<int>(solver.type);
		if (ImGui::Combo("Type##ik", &type, types, IM_ARRAYSIZE(types)))
		{
			solver.type = static_cast<Rune::SkeletonIkType>(type);
			changed = true;
		}
		ImGui::Text("End Bone");
		changed |= boneCombo("End Bone", solver.endBone);
		ImGui::Text("Target Bone");
		changed |= boneCombo("Target Bone", solver.targetBone);
		ImGui::Text("Chain Root");
		changed |= boneCombo("Chain Root", solver.chainRootBone);
		ImGui::SetNextItemWidth(110.0f);
		changed |= ImGui::DragInt("Chain Length", &solver.chainLength, 0.2f, 1, 8);
		ImGui::SetNextItemWidth(110.0f);
		changed |= ImGui::DragInt("Iterations", &solver.iterations, 0.5f, 1, 64);
		ImGui::Text("Pole Bone");
		changed |= boneCombo("Pole Bone", solver.poleBone);
		changed |= ImGui::DragFloat3("Pole Vector", &solver.poleVector.x, 0.02f);
		changed |= ImGui::DragFloat("Weight##ik", &solver.weight, 0.01f, 0.0f, 1.0f);
		changed |= ImGui::DragFloat("Max Joint Angle", &solver.maxAngleDegrees, 1.0f, 0.0f, 180.0f);
		changed |= ImGui::Checkbox("Stretch##ik", &solver.stretch);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Two Bone stretches chain scale when the target is beyond reach.");
		const auto& ikActions = Rune::InputSystemGet().ActionsGet();
		const char* switchPreview = solver.switchAction.empty() ? "None (Always On)" : solver.switchAction.c_str();
		if (ImGui::BeginCombo("IK/FK Switch Action", switchPreview))
		{
			if (ImGui::Selectable("None (Always On)", solver.switchAction.empty()))
			{
				solver.switchAction.clear();
				changed = true;
			}
			for (const Rune::InputAction& action : ikActions)
			{
				if (ImGui::Selectable(action.Name.c_str(), solver.switchAction == action.Name))
				{
					solver.switchAction = action.Name;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Action value blends FK (0) to IK (1). Leave None for an always-enabled solver.");
		if (animation)
		{
			bool runtimeEnabled = animation->IkEnabled[static_cast<std::size_t>(solverIndex)] != 0;
			float runtimeWeight = animation->IkWeights[static_cast<std::size_t>(solverIndex)];
			if (ImGui::Checkbox("Preview Enabled", &runtimeEnabled))
				animation->IkEnabled[static_cast<std::size_t>(solverIndex)] = runtimeEnabled ? 1 : 0;
			if (ImGui::DragFloat("Preview Weight", &runtimeWeight, 0.01f, 0.0f, 1.0f))
				animation->IkWeights[static_cast<std::size_t>(solverIndex)] = runtimeWeight;
			if (ImGui::SmallButton("Reset Preview Override"))
			{
				animation->IkWeights[static_cast<std::size_t>(solverIndex)] = solver.weight;
				animation->IkEnabled[static_cast<std::size_t>(solverIndex)] = solver.enabled ? 1 : 0;
			}
		}
		ImGui::PopID();
		if (changed)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
			assets.SkeletonIkSolverUpdate(skeletonId, solverIndex, solver);
		}
	}
	if (removeIndex >= 0)
	{
		HistoryPushCurrent();
		assets.SkeletonIkSolverRemove(skeletonId, removeIndex);
		if (animation)
		{
			if (removeIndex < static_cast<int>(animation->IkWeights.size()))
				animation->IkWeights.erase(animation->IkWeights.begin() + removeIndex);
			if (removeIndex < static_cast<int>(animation->IkEnabled.size()))
				animation->IkEnabled.erase(animation->IkEnabled.begin() + removeIndex);
		}
	}
}

	void RigEditorLayer::RenderRigConstraintSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const int jointCount = static_cast<int>(skeleton.joints.size());
		ImGui::SeparatorText("Rig Constraints");
		const auto boneLabel = [&](int boneIndex) -> std::string {
			if (boneIndex < 0 || boneIndex >= jointCount)
				return "None";
			std::string label = BoneNameGet(skeleton, boneIndex);
			if (skeleton.joints[static_cast<std::size_t>(boneIndex)].control)
				label += " [Control]";
			return label;
		};
		const auto boneCombo = [&](const char* label, int& value) {
			bool changed = false;
			ImGui::PushID(label);
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##bone", boneLabel(value).c_str()))
			{
				if (ImGui::Selectable("None", value < 0))
				{
					value = -1;
					changed = true;
				}
				for (int boneIndex = 0; boneIndex < jointCount; ++boneIndex)
				{
					const std::string item = boneLabel(boneIndex) + "##" + std::to_string(boneIndex);
					if (ImGui::Selectable(item.c_str(), value == boneIndex))
					{
						value = boneIndex;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return changed;
		};

		int defaultSource = -1;
		for (int index = 0; index < jointCount; ++index)
		{
			if (skeleton.joints[static_cast<std::size_t>(index)].control && index != m_SelectedBone)
			{
				defaultSource = index;
				break;
			}
		}
		if (defaultSource < 0 && m_SelectedBone >= 0 && m_SelectedBone < jointCount)
			defaultSource = skeleton.joints[static_cast<std::size_t>(m_SelectedBone)].parent;
		ImGui::BeginDisabled(m_SelectedBone < 0 || defaultSource < 0);
		if (ImGui::Button("Add Rig Constraint (Selected Bone)"))
		{
			HistoryPushCurrent();
			Rune::SkeletonRigConstraint constraint;
			constraint.name = "Rig Constraint " + std::to_string(skeleton.rigConstraints.size() + 1);
			constraint.type = Rune::SkeletonRigConstraintType::CopyTransform;
			constraint.targetBone = m_SelectedBone;
			constraint.sourceBone = defaultSource;
			assets.SkeletonRigConstraintAdd(skeletonId, constraint);
		}
		ImGui::EndDisabled();
		if (skeleton.rigConstraints.empty())
		{
			ImGui::TextDisabled("No animation-space rig constraints.");
			return;
		}

		int removeIndex = -1;
		for (int index = 0; index < static_cast<int>(skeleton.rigConstraints.size()); ++index)
		{
			Rune::SkeletonRigConstraint constraint = skeleton.rigConstraints[static_cast<std::size_t>(index)];
			bool changed = false;
			ImGui::PushID(index);
			const std::string header = constraint.name + "##rigConstraint" + std::to_string(index);
			if (ImGui::CollapsingHeader(header.c_str()))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", constraint.name.c_str());
				if (ImGui::InputText("Name##rig", nameBuffer, sizeof(nameBuffer)))
				{
					constraint.name = nameBuffer;
					changed = true;
				}
				const char* types[] = { "Copy Transform", "Aim", "Parent" };
				int type = static_cast<int>(constraint.type);
				if (ImGui::Combo("Type##rig", &type, types, IM_ARRAYSIZE(types)))
				{
					constraint.type = static_cast<Rune::SkeletonRigConstraintType>(type);
					changed = true;
				}
				ImGui::Text("Target Bone");
				changed |= boneCombo("Target Bone", constraint.targetBone);
				ImGui::Text("Source Bone");
				changed |= boneCombo("Source Bone", constraint.sourceBone);
				if (constraint.type != Rune::SkeletonRigConstraintType::Aim)
				{
					changed |= ImGui::Checkbox("Copy Position", &constraint.copyPosition);
					changed |= ImGui::Checkbox("Copy Rotation", &constraint.copyRotation);
					changed |= ImGui::Checkbox("Copy Scale", &constraint.copyScale);
				}
				changed |= ImGui::DragFloat("Weight##rig", &constraint.weight, 0.01f, 0.0f, 1.0f);
				changed |= ImGui::Checkbox("Enabled##rig", &constraint.enabled);
				const Rune::TransformDecomposition offset = Rune::TransformDecomposeGet(constraint.offset);
				glm::vec3 offsetPos = offset.Position;
				glm::vec3 offsetRot = Rune::TransformRotationDegreesGet(offset.Rotation);
				glm::vec3 offsetScale = offset.Scale;
				bool offsetChanged = false;
				offsetChanged |= ImGui::DragFloat3("Offset Position", &offsetPos.x, 0.01f);
				offsetChanged |= ImGui::DragFloat3("Offset Rotation", &offsetRot.x, 0.5f);
				offsetChanged |= ImGui::DragFloat3("Offset Scale", &offsetScale.x, 0.01f);
				if (offsetChanged)
				{
					constraint.offset = glm::translate(glm::mat4(1.0f), offsetPos) *
						Rune::TransformRotationMatrixGet(offsetRot) *
						glm::scale(glm::mat4(1.0f), offsetScale);
					changed = true;
				}
				if (ImGui::SmallButton("Remove##rigConstraint"))
					removeIndex = index;
			}
			ImGui::PopID();
			if (changed)
			{
				if (!m_DragEditActive)
				{
					HistoryPushLastIdle();
					m_DragEditActive = true;
				}
				assets.SkeletonRigConstraintUpdate(skeletonId, index, constraint);
			}
		}
		if (removeIndex >= 0)
		{
			HistoryPushCurrent();
			assets.SkeletonRigConstraintRemove(skeletonId, removeIndex);
		}
	}

	void RigEditorLayer::RenderSocketSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const int jointCount = static_cast<int>(skeleton.joints.size());
		ImGui::SeparatorText("Sockets");
		ImGui::BeginDisabled(m_SelectedBone < 0 || m_SelectedBone >= jointCount);
		if (ImGui::Button("Add Socket (Selected Bone)"))
		{
			HistoryPushCurrent();
			Rune::SkeletonSocket socket;
			socket.name = "Socket " + std::to_string(skeleton.sockets.size() + 1);
			socket.boneIndex = m_SelectedBone;
			assets.SkeletonSocketAdd(skeletonId, socket);
		}
		ImGui::EndDisabled();
		if (skeleton.sockets.empty())
		{
			ImGui::TextDisabled("No sockets.");
			return;
		}
		int removeIndex = -1;
		for (int index = 0; index < static_cast<int>(skeleton.sockets.size()); ++index)
		{
			const Rune::SkeletonSocket& stored = skeleton.sockets[static_cast<std::size_t>(index)];
			if (m_SelectedBone >= 0 && stored.boneIndex != m_SelectedBone)
				continue;
			Rune::SkeletonSocket socket = stored;
			bool changed = false;
			ImGui::PushID(index);
			if (ImGui::CollapsingHeader(socket.name.c_str()))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", socket.name.c_str());
				if (ImGui::InputText("Name##socket", nameBuffer, sizeof(nameBuffer)))
				{
					socket.name = nameBuffer;
					changed = true;
				}
				int bone = socket.boneIndex;
				if (ImGui::BeginCombo("Bone##socket", BoneNameGet(skeleton, bone).c_str()))
				{
					for (int boneIndex = 0; boneIndex < jointCount; ++boneIndex)
					{
						const std::string item = BoneNameGet(skeleton, boneIndex) + "##" + std::to_string(boneIndex);
						if (ImGui::Selectable(item.c_str(), bone == boneIndex))
						{
							socket.boneIndex = boneIndex;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
				const Rune::TransformDecomposition local = Rune::TransformDecomposeGet(socket.localTransform);
				glm::vec3 position = local.Position;
				glm::vec3 rotation = Rune::TransformRotationDegreesGet(local.Rotation);
				glm::vec3 scale = local.Scale;
				bool localChanged = false;
				localChanged |= ImGui::DragFloat3("Local Position", &position.x, 0.01f);
				localChanged |= ImGui::DragFloat3("Local Rotation", &rotation.x, 0.5f);
				localChanged |= ImGui::DragFloat3("Local Scale", &scale.x, 0.01f);
				if (localChanged)
				{
					socket.localTransform = glm::translate(glm::mat4(1.0f), position) *
						Rune::TransformRotationMatrixGet(rotation) * glm::scale(glm::mat4(1.0f), scale);
					changed = true;
				}
				if (ImGui::SmallButton("Remove##socket"))
					removeIndex = index;
			}
			ImGui::PopID();
			if (changed)
			{
				if (!m_DragEditActive)
				{
					HistoryPushLastIdle();
					m_DragEditActive = true;
				}
				assets.SkeletonSocketUpdate(skeletonId, index, socket);
			}
		}
		if (removeIndex >= 0)
		{
			HistoryPushCurrent();
			assets.SkeletonSocketRemove(skeletonId, removeIndex);
		}
	}

	void RigEditorLayer::RenderControlBindingSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId, int boneIndex)
	{
		if (boneIndex < 0 || boneIndex >= static_cast<int>(skeleton.joints.size()) ||
			!skeleton.joints[static_cast<std::size_t>(boneIndex)].control)
		{
			return;
		}
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		std::vector<Rune::SkeletonControlBinding> bindings =
			skeleton.joints[static_cast<std::size_t>(boneIndex)].controlBindings;
		ImGui::SeparatorText("Control Bindings");
		const std::string header = "Input Bindings##controlBinding" + std::to_string(boneIndex);
		if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
			return;
		const auto& actions = Rune::InputSystemGet().ActionsGet();
		if (ImGui::Button("Add Input Binding"))
		{
			HistoryPushCurrent();
			Rune::SkeletonControlBinding binding;
			binding.inputAction = actions.empty() ? "" : actions.front().Name;
			bindings.push_back(std::move(binding));
			assets.SkeletonBoneControlBindingsSet(skeletonId, boneIndex, bindings);
			return;
		}
		const char* channels[] = {
			"Position X", "Position Y", "Position Z",
			"Rotation X", "Rotation Y", "Rotation Z", "Scale Uniform"
		};
		int removeIndex = -1;
		bool changed = false;
		for (int index = 0; index < static_cast<int>(bindings.size()); ++index)
		{
			Rune::SkeletonControlBinding& binding = bindings[static_cast<std::size_t>(index)];
			ImGui::PushID(index);
			const char* preview = binding.inputAction.empty() ? "None" : binding.inputAction.c_str();
			if (ImGui::BeginCombo("Action", preview))
			{
				if (ImGui::Selectable("None", binding.inputAction.empty()))
				{
					binding.inputAction.clear();
					changed = true;
				}
				for (const Rune::InputAction& action : actions)
				{
					if (ImGui::Selectable(action.Name.c_str(), binding.inputAction == action.Name))
					{
						binding.inputAction = action.Name;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			const char* targets[] = { "Bone Channel", "Animation Parameter", "IK Weight" };
			int target = static_cast<int>(binding.target);
			if (ImGui::Combo("Target", &target, targets, IM_ARRAYSIZE(targets)))
			{
				binding.target = static_cast<Rune::SkeletonControlBindingTarget>(target);
				changed = true;
			}
			if (binding.target == Rune::SkeletonControlBindingTarget::BoneChannel)
			{
				int channel = static_cast<int>(binding.channel);
				if (ImGui::Combo("Channel", &channel, channels, IM_ARRAYSIZE(channels)))
				{
					binding.channel = static_cast<Rune::SkeletonControlChannel>(channel);
					changed = true;
				}
			}
			else if (binding.target == Rune::SkeletonControlBindingTarget::AnimParameter)
			{
				const Rune::AnimationComponent* animation = m_Owner
					? m_Owner->m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(m_EntityId) : nullptr;
				const char* paramPreview = binding.targetName.empty() ? "None" : binding.targetName.c_str();
				if (ImGui::BeginCombo("Parameter", paramPreview))
				{
					if (ImGui::Selectable("None", binding.targetName.empty()))
					{
						binding.targetName.clear();
						changed = true;
					}
					if (animation)
					{
						for (const Rune::AnimationParameter& parameter : animation->Parameters)
						{
							if (ImGui::Selectable(parameter.Name.c_str(), binding.targetName == parameter.Name))
							{
								binding.targetName = parameter.Name;
								changed = true;
							}
						}
					}
					ImGui::EndCombo();
				}
			}
			else
			{
				const char* solverPreview = binding.targetName.empty() ? "None" : binding.targetName.c_str();
				if (ImGui::BeginCombo("IK Solver", solverPreview))
				{
					if (ImGui::Selectable("None", binding.targetName.empty()))
					{
						binding.targetName.clear();
						changed = true;
					}
					for (const Rune::SkeletonIkSolver& solver : skeleton.ikSolvers)
					{
						if (ImGui::Selectable(solver.name.c_str(), binding.targetName == solver.name))
						{
							binding.targetName = solver.name;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
			}
			if (ImGui::DragFloat("Scale", &binding.scale, 0.01f))
				changed = true;
			if (ImGui::Checkbox("Enabled##binding", &binding.enabled))
				changed = true;
			if (ImGui::SmallButton("Remove##binding"))
				removeIndex = index;
			ImGui::PopID();
		}
		if (removeIndex >= 0)
		{
			HistoryPushCurrent();
			bindings.erase(bindings.begin() + removeIndex);
			changed = true;
		}
		else if (changed && !m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
		if (changed)
			assets.SkeletonBoneControlBindingsSet(skeletonId, boneIndex, bindings);
	}

	void RigEditorLayer::RenderCharacterFootConfig(const char* label, Rune::CharacterFootIkConfig& foot,
		const Rune::SkeletonAsset& skeleton, const Rune::CharacterFootIkState* state)
	{
		ImGui::PushID(label);
		const bool open = ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen);
		if (!open)
		{
			ImGui::PopID();
			return;
		}
		char nameBuffer[64]{};
		std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", foot.Name.c_str());
		if (ImGui::InputText("Entry Name", nameBuffer, sizeof(nameBuffer)))
			foot.Name = nameBuffer;
		ImGui::Checkbox("Enabled##foot", &foot.Enabled);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::BeginDisabled(!foot.Enabled);
		ImGui::SliderFloat("##weight", &foot.Weight, 0.0f, 1.0f, "Weight %.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::EndDisabled();
		if (state)
		{
			if (!foot.Enabled)
				ImGui::TextDisabled("Runtime: entry disabled");
			else if (state->Applied)
				ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.55f, 1.0f), "Runtime: grounded, weight %.2f", state->Weight);
			else if (state->Grounded)
				ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Runtime: ground hit (zero weight)");
			else
				ImGui::TextDisabled("Runtime: no ground hit / not grounded");
		}

		const int jointCount = static_cast<int>(skeleton.joints.size());
		auto boneRow = [&](const char* caption, std::string& value, const char* tooltip) {
			bool changed = false;
			ImGui::PushID(caption);
			CU::PropLabel(caption, tooltip);
			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-FLT_MIN);
			const char* preview = value.empty() ? "None" : value.c_str();
			if (ImGui::BeginCombo("##bone", preview))
			{
				if (ImGui::Selectable("None", value.empty()))
				{
					value.clear();
					changed = true;
				}
				for (int index = 0; index < jointCount; ++index)
				{
					const std::string boneName = BoneNameGet(skeleton, index);
					const std::string item = boneName + "##" + std::to_string(index);
					if (ImGui::Selectable(item.c_str(), value == boneName))
					{
						value = boneName;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return changed;
		};
		if (CU::BeginProperties("##footProperties", 108.0f))
		{
			boneRow("Foot Bone", foot.FootBone, "Bone whose world position is raycast toward the ground.");
			boneRow("IK Control", foot.ControlBone, "Control bone moved to the ground hit; target it with a Two Bone/CCD solver.");
			boneRow("Chain Root", foot.ChainRootBone, "Optional upper leg bone used for the foot IK chain.");
			CU::PropSliderFloat("Ray Distance", &foot.RaycastDistance, 0.05f, 6.0f, "%.2f m",
				"Maximum downward raycast length from the foot bone.");
			CU::PropSliderFloat("Ground Offset", &foot.GroundOffset, -0.5f, 0.5f, "%.3f m",
				"Vertical offset added to the ground hit point.");
			CU::PropCheckbox("Align To Ground", &foot.AlignToGround,
				"Rotate the IK control to match the ground normal.");
			ImGui::EndTable();
		}
		ImGui::PopID();
	}

	void RigEditorLayer::RenderHumanoidSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		if (!ImGui::CollapsingHeader("Humanoid Profile##humanoid"))
			return;
		if (ImGui::Button("Auto-Detect Humanoid Roles"))
		{
			HistoryPushCurrent();
			Rune::SkeletonAsset copy = skeleton;
			Rune::SkeletonHumanoidAutoDetect(copy);
			assets.SkeletonSet(skeletonId, copy);
			return;
		}
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (!skeleton.humanoid.assigned)
		{
			ImGui::TextDisabled("No humanoid roles assigned. Use Auto-Detect.");
			return;
		}
		{
			std::vector<std::string> issues;
			if (Rune::SkeletonHumanoidValidate(skeleton, issues))
				ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.55f, 1.0f), "Humanoid profile valid.");
			else
			{
				ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Humanoid profile issues:");
				for (const std::string& issue : issues)
					ImGui::TextWrapped("- %s", issue.c_str());
			}
			ImGui::Separator();
		}
		const auto roleCombo = [&](const char* label, int& value) {
			bool changed = false;
			ImGui::PushID(label);
			const std::string previewString = (value >= 0 && value < jointCount)
				? BoneNameGet(skeleton, value) : std::string("None");
			if (ImGui::BeginCombo(label, previewString.c_str()))
			{
				if (ImGui::Selectable("None", value < 0))
				{
					value = -1;
					changed = true;
				}
				for (int index = 0; index < jointCount; ++index)
				{
					const std::string item = BoneNameGet(skeleton, index) + "##" + std::to_string(index);
					if (ImGui::Selectable(item.c_str(), value == index))
					{
						value = index;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return changed;
		};
		Rune::SkeletonHumanoidProfile profile = skeleton.humanoid;
		bool changed = false;
		changed |= roleCombo("Hips", profile.hips);
		changed |= roleCombo("Spine", profile.spine);
		changed |= roleCombo("Chest", profile.chest);
		changed |= roleCombo("Neck", profile.neck);
		changed |= roleCombo("Head", profile.head);
		changed |= roleCombo("Left Shoulder", profile.leftShoulder);
		changed |= roleCombo("Left Upper Arm", profile.leftUpperArm);
		changed |= roleCombo("Left Lower Arm", profile.leftLowerArm);
		changed |= roleCombo("Left Hand", profile.leftHand);
		changed |= roleCombo("Right Shoulder", profile.rightShoulder);
		changed |= roleCombo("Right Upper Arm", profile.rightUpperArm);
		changed |= roleCombo("Right Lower Arm", profile.rightLowerArm);
		changed |= roleCombo("Right Hand", profile.rightHand);
		changed |= roleCombo("Left Upper Leg", profile.leftUpperLeg);
		changed |= roleCombo("Left Lower Leg", profile.leftLowerLeg);
		changed |= roleCombo("Left Foot", profile.leftFoot);
		changed |= roleCombo("Right Upper Leg", profile.rightUpperLeg);
		changed |= roleCombo("Right Lower Leg", profile.rightLowerLeg);
		changed |= roleCombo("Right Foot", profile.rightFoot);
		if (changed)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
			profile.assigned = true;
			Rune::SkeletonAsset copy = skeleton;
			copy.humanoid = profile;
			assets.SkeletonSet(skeletonId, copy);
		}
	}

	void RigEditorLayer::RenderCharacterSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
	{
		(void)skeletonId;
		if (!m_Owner)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		ImGui::SeparatorText("Character Controller");
		auto* character = registry.TryGet<Rune::CharacterControllerComponent>(m_EntityId);
		if (!character)
		{
			if (ImGui::Button("Set Up Character (Auto)"))
			{
				m_PendingCharacterSetup = true;
				m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::ThirdPerson);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip(
					"Creates/links a CharacterController, fits the capsule from the bind pose,\n"
					"creates foot IK controls/solvers, default input actions, a locomotion state\n"
					"machine from clip names and a follow camera. Existing controller values are kept.");
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Top Down"))
			{
				m_PendingCharacterSetup = true;
				m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::TopDown);
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Side Scroller"))
			{
				m_PendingCharacterSetup = true;
				m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::SideScroller);
			}
			if (!m_CharacterSetupReport.empty())
				ImGui::TextWrapped("%s", m_CharacterSetupReport.c_str());
			if (ImGui::Button("Add Character Controller"))
			{
				HistoryPushCurrent();
				character = &registry.Emplace<Rune::CharacterControllerComponent>(m_EntityId);
				character->SkeletonSlot = (std::max)(0, m_SkeletonSlot);
			}
			ImGui::TextDisabled("Set Up Character creates and links the full controller stack.");
			return;
		}
		if (!ImGui::CollapsingHeader("Character Controller##characterController", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		bool changed = false;
		const auto& actions = Rune::InputSystemGet().ActionsGet();
		auto propActionRow = [&](const char* label, std::string& value, const char* tooltip) {
			bool result = false;
			ImGui::PushID(label);
			CU::PropLabel(label, tooltip);
			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-FLT_MIN);
			const char* preview = value.empty() ? "None" : value.c_str();
			if (ImGui::BeginCombo("##action", preview))
			{
				if (ImGui::Selectable("None", value.empty()))
				{
					value.clear();
					result = true;
				}
				for (const Rune::InputAction& action : actions)
				{
					if (ImGui::Selectable(action.Name.c_str(), value == action.Name))
					{
						value = action.Name;
						result = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return result;
		};
		float inputX = 0.0f;
		float inputY = 0.0f;
		CU::InputSampleGet(*character, inputX, inputY);
		const float speed = CU::HorizontalSpeedGet(*character);
		const char* motion = CU::MotionStateGet(*character);
		float visualYawDegrees = 0.0f;
		if (m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
		{
			const glm::mat4 world = Rune::EntityWorldTransformGet(m_Owner->m_Scene, m_EntityId);
			glm::vec3 forward = glm::vec3(world * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f));
			if (glm::dot(forward, forward) > 0.0001f)
			{
				forward = glm::normalize(forward);
				const float offset = character->ModelForwardOffsetAssigned
					? glm::radians(character->ModelForwardYawOffsetDegrees) : 0.0f;
				visualYawDegrees = glm::degrees(std::atan2(-forward.x, -forward.z) + offset);
			}
		}
		auto* follow = Rune::CharacterFollowCameraFind(m_Owner->m_Scene, m_EntityId);
		const float cameraYawDegrees = follow ? follow->Yaw : 0.0f;

		std::vector<CU::PillItem> statusPills;
		statusPills.push_back({ motion, true, CU::MotionStateColorGet(*character), "Current motion state." });
		if (character->Grounded)
			statusPills.push_back({ "Grounded", true, CU::GoodColor(), "Capsule is on the ground." });
		statusPills.push_back({ character->UseInput ? "Input: Actions" : "Input: External", character->UseInput,
			CU::AccentColor(), "Input source: project Input Actions or script/external input." });
		if (character->Crouching)
			statusPills.push_back({ "Crouching", true, CU::WarnColor(), "Crouch is active." });
		if (character->Jumping)
			statusPills.push_back({ "Jumping", true, CU::WarnColor(), "Jumping is active." });
		if (character->Sliding)
			statusPills.push_back({ "Sliding", true, CU::WarnColor(), "Slide movement is active." });
		if (character->CrouchBlocked)
			statusPills.push_back({ "Stand Blocked", true, CU::BadColor(), "Overhead geometry keeps the character crouched." });
		if (character->WallHit)
			statusPills.push_back({ "Wall", true, CU::BadColor(), "Capsule is touching a wall." });
		if (character->MovementMode != Rune::CharacterMovementMode::Grounded)
			statusPills.push_back({ CU::MovementModeName(character->MovementMode), true, CU::AccentColor(),
				"Current movement mode." });
		if (!character->GroundSurface.empty() && character->GroundSurface != "Default")
			statusPills.push_back({ character->GroundSurface.c_str(), true, CU::GoodColor(),
				"Surface reported by the ground rigid body." });
		if (character->EnableRootMotion)
			statusPills.push_back({ "Root Motion", true, CU::AccentColor(), "Root motion is enabled." });
		CU::PillRow("characterStatusPills", statusPills);

		const auto tabFlags = [&](int index) {
			return m_PendingCharacterTab == index ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
		};
		if (ImGui::BeginTabBar("##characterTabs"))
		{
			if (ImGui::BeginTabItem("Overview", nullptr, tabFlags(0)))
			{
				if (ImGui::BeginTable("##characterOverviewTop", 2, ImGuiTableFlags_SizingStretchSame |
					ImGuiTableFlags_NoPadOuterX))
				{
					ImGui::TableNextColumn();
					CU::CapsuleDiagram(*character, visualYawDegrees, cameraYawDegrees, 180.0f);
					ImGui::TableSetColumnIndex(1);
					char valueText[64]{};
					std::snprintf(valueText, sizeof(valueText), "%.2f m/s", speed);
					CU::MetricCard("SPEED", valueText, motion, CU::AccentColor(), 54.0f);
					ImGui::Dummy(ImVec2(0.0f, 4.0f));
					std::snprintf(valueText, sizeof(valueText), "%+.2f m/s", character->Velocity.y);
					CU::MetricCard("VERTICAL", valueText, character->Grounded ? "grounded" : "airborne",
						character->Velocity.y < -0.1f ? CU::BadColor() :
						character->Velocity.y > 0.1f ? CU::GoodColor() : CU::MutedColor(), 54.0f);
					ImGui::Dummy(ImVec2(0.0f, 4.0f));
					std::snprintf(valueText, sizeof(valueText), "%.2f, %.2f", inputX, inputY);
					CU::MetricCard("INPUT", valueText,
						character->UseInput ? character->ActionMove.c_str() : "External",
						CU::WarnColor(), 54.0f);
					ImGui::EndTable();
				}
				ImGui::Spacing();
				CU::TelemetryGraph(m_CharacterTelemetry, 174.0f);
				if (!m_PreviewCharacter && !m_Owner->m_IsPlaying)
					ImGui::TextWrapped("Enable Preview Character in the top bar or press Play to record telemetry.");
				else
					ImGui::TextDisabled("Window: last %.0f s. Hover graph for values.",
						CU::TelemetryBuffer::WindowSeconds);
				ImGui::InputText("Telemetry CSV##telemetryPath", m_TelemetryExportPath,
					sizeof(m_TelemetryExportPath));
				if (ImGui::Button("Export Telemetry CSV") && m_TelemetryExportPath[0])
					m_CharacterTelemetry.SaveCsv(m_TelemetryExportPath);
				ImGui::SameLine();
				if (ImGui::Button("Clear Telemetry"))
				{
					m_CharacterTelemetry.Clear();
					m_TelemetryEventCursor = 0;
				}
				if (m_Owner->m_PhysicsWorld)
				{
					if (ImGui::Button("Reset Physics State"))
					{
						m_Owner->m_PhysicsWorld->CharacterControllerReset(m_EntityId);
						character->Velocity = glm::vec3(0.0f);
						character->Grounded = false;
						character->JumpCount = 0;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Resets Jolt CharacterVirtual, velocity, grounded state and jump count.");
				}
				if (ImGui::CollapsingHeader("Setup Presets##characterSetup"))
				{
					if (ImGui::Button("Third Person"))
					{
						m_PendingCharacterSetup = true;
						m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::ThirdPerson);
					}
					ImGui::SameLine();
					if (ImGui::Button("Top Down"))
					{
						m_PendingCharacterSetup = true;
						m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::TopDown);
					}
					ImGui::SameLine();
					if (ImGui::Button("Side Scroller"))
					{
						m_PendingCharacterSetup = true;
						m_PendingCharacterPreset = static_cast<int>(Rune::CharacterPreset::SideScroller);
					}
					ImGui::TextDisabled("Presets keep existing controller values and fill missing links.");
					ImGui::SeparatorText("Custom Preset Library");
					ImGui::InputText("Preset File##characterPresetPath", m_CharacterPresetPath,
						sizeof(m_CharacterPresetPath));
					if (ImGui::Button("Save Preset") && m_CharacterPresetPath[0])
					{
						Rune::CharacterPresetConfig preset;
						if (Rune::CharacterPresetCapture(m_Owner->m_Scene, m_EntityId, preset) &&
							Rune::CharacterPresetSaveFile(m_CharacterPresetPath, preset))
							m_CharacterSetupReport = "Saved character preset to " +
								std::string(m_CharacterPresetPath);
					}
					ImGui::SameLine();
					if (ImGui::Button("Load Preset") && m_CharacterPresetPath[0])
					{
						Rune::CharacterPresetConfig preset;
						if (Rune::CharacterPresetLoadFile(m_CharacterPresetPath, preset))
						{
							HistoryPushCurrent();
							if (Rune::CharacterPresetApply(m_Owner->m_Scene, m_EntityId, preset))
							{
								changed = true;
								m_CharacterSetupReport = "Loaded character preset '" + preset.Name + "'";
							}
						}
					}
					if (!m_CharacterSetupReport.empty())
						ImGui::TextWrapped("%s", m_CharacterSetupReport.c_str());
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Body", nullptr, tabFlags(1)))
			{
				ImGui::SeparatorText("Shape");
				if (CU::BeginProperties("##bodyShape"))
				{
					changed |= CU::PropCheckbox("Enabled", &character->Enabled, "Enable or disable character movement simulation.");
					CU::PropLabel("Shape", "Collision shape used by the Jolt character controller.");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-FLT_MIN);
					static const char* bodyShapes[] = { "Capsule", "Sphere", "Box" };
					int shapeIndex = static_cast<int>(character->Shape);
					if (ImGui::Combo("##shape", &shapeIndex, bodyShapes, IM_ARRAYSIZE(bodyShapes)))
					{
						character->Shape = static_cast<Rune::CharacterBodyShape>(glm::clamp(shapeIndex, 0, 2));
						changed = true;
					}
					changed |= CU::PropFloat("Radius", &character->Radius, 0.01f, 0.05f, 5.0f, "%.2f m",
						"Capsule/sphere radius.");
					if (character->Shape == Rune::CharacterBodyShape::Box)
					{
						changed |= CU::PropFloat("Half X", &character->BoxHalfExtents.x, 0.01f, 0.02f, 5.0f, "%.2f m");
						changed |= CU::PropFloat("Half Y", &character->BoxHalfExtents.y, 0.01f, 0.02f, 5.0f, "%.2f m");
						changed |= CU::PropFloat("Half Z", &character->BoxHalfExtents.z, 0.01f, 0.02f, 5.0f, "%.2f m");
						character->Height = character->BoxHalfExtents.y * 2.0f;
					}
					else
					{
						changed |= CU::PropFloat("Height", &character->Height, 0.01f, 0.2f, 10.0f, "%.2f m",
							"Standing capsule height, including caps.");
					}
					changed |= CU::PropFloat("Center Offset", &character->CenterOffset, 0.01f, -5.0f, 5.0f, "%.2f m",
						"Shape bottom offset from the entity's feet origin.");
					changed |= CU::PropInt("Skeleton Slot", &character->SkeletonSlot, 0.1f, 0, 16,
						"Skeleton slot on the model used by foot IK and animation.");
					CU::PropLabel("Movement Mode", "Current movement mode; scripts can change it at runtime.");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-FLT_MIN);
					static const char* movementModes[] = { "Grounded", "Ladder", "Swim", "Fly", "Slide" };
					int movementMode = static_cast<int>(character->MovementMode);
					if (ImGui::Combo("##movementMode", &movementMode, movementModes, IM_ARRAYSIZE(movementModes)))
					{
						character->MovementMode = static_cast<Rune::CharacterMovementMode>(glm::clamp(movementMode, 0, 4));
						character->Sliding = character->MovementMode == Rune::CharacterMovementMode::Slide;
						changed = true;
					}
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Movement Physics");
				if (CU::BeginProperties("##bodyPhysics"))
				{
					changed |= CU::PropFloat("Mass", &character->Mass, 0.5f, 1.0f, 1000.0f, "%.0f kg",
						"Character mass used for push interactions.");
					changed |= CU::PropFloat("Gravity Scale", &character->GravityScale, 0.05f, 0.0f, 10.0f, "%.2f x",
						"Multiplier on world gravity.");
					changed |= CU::PropFloat("Max Slope", &character->MaxSlopeDegrees, 0.5f, 1.0f, 89.0f, "%.0f°",
						"Steepest walkable ground angle.");
					changed |= CU::PropFloat("Step Height", &character->StepHeight, 0.01f, 0.0f, 2.0f, "%.2f m",
						"Maximum ledge height the character can step over.");
					changed |= CU::PropFloat("Snap To Ground", &character->SnapToGround, 0.01f, 0.0f, 2.0f, "%.2f m",
						"Distance to keep the capsule attached to ground when walking downhill.");
					changed |= CU::PropFloat("Skin Width", &character->SkinWidth, 0.002f, 0.001f, 0.25f, "%.3f m",
						"Collision skin thickness.");
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Collision");
				if (CU::BeginProperties("##bodyCollision"))
				{
					int collisionLayer = static_cast<int>(character->CollisionLayer);
					if (CU::PropInt("Layer", &collisionLayer, 0.1f, 0, 31, "Collision layer index (0-31)."))
					{
						character->CollisionLayer = static_cast<std::uint32_t>(glm::clamp(collisionLayer, 0, 31));
						changed = true;
					}
					ImU32 mask = static_cast<ImU32>(character->CollisionMask);
					if (CU::PropUInt("Mask", &mask, "Bitmask of layers this character collides with."))
					{
						character->CollisionMask = static_cast<std::uint32_t>(mask);
						changed = true;
					}
					changed |= CU::PropFloat("Push Strength", &character->PushStrength, 1.0f, 0.0f, 10000.0f, "%.0f",
						"Impulse applied to dynamic bodies the character pushes.");
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Move", nullptr, tabFlags(2)))
			{
				CU::SpeedLadder(*character, speed, 98.0f);
				ImGui::SeparatorText("Locomotion");
				if (CU::BeginProperties("##movementLocomotion"))
				{
					changed |= CU::PropFloat("Walk Speed", &character->WalkSpeed, 0.05f, 0.0f, 30.0f, "%.2f m/s");
					changed |= CU::PropFloat("Run Speed", &character->RunSpeed, 0.05f, 0.0f, 30.0f, "%.2f m/s");
					changed |= CU::PropFloat("Sprint Speed", &character->SprintSpeed, 0.05f, 0.0f, 40.0f, "%.2f m/s");
					changed |= CU::PropFloat("Crouch Speed", &character->CrouchSpeed, 0.05f, 0.0f, 20.0f, "%.2f m/s");
					changed |= CU::PropFloat("Crouch Height", &character->CrouchHeight, 0.01f, 0.2f, 10.0f, "%.2f m");
					changed |= CU::PropFloat("Ladder Speed", &character->LadderSpeed, 0.05f, 0.0f, 20.0f, "%.2f m/s");
					changed |= CU::PropFloat("Swim Speed", &character->SwimSpeed, 0.05f, 0.0f, 20.0f, "%.2f m/s");
					changed |= CU::PropFloat("Fly Speed", &character->FlySpeed, 0.05f, 0.0f, 40.0f, "%.2f m/s");
					changed |= CU::PropFloat("Slide Speed", &character->SlideSpeed, 0.1f, 0.0f, 50.0f, "%.2f m/s");
					changed |= CU::PropFloat("Slide Deceleration", &character->SlideDeceleration, 0.1f, 0.0f, 100.0f, "%.1f m/s²");
					changed |= CU::PropFloat("Acceleration", &character->Acceleration, 0.1f, 0.0f, 200.0f, "%.1f m/s²",
						"Ground acceleration toward target speed.");
					changed |= CU::PropFloat("Deceleration", &character->Deceleration, 0.1f, 0.0f, 200.0f, "%.1f m/s²",
						"Ground deceleration when input stops.");
					changed |= CU::PropSliderFloat("Air Control", &character->AirControl, 0.0f, 1.0f, "%.2f",
						"Fraction of ground control available while airborne.");
					changed |= CU::PropFloat("Rotation Speed", &character->RotationSpeed, 5.0f, 0.0f, 2000.0f, "%.0f°/s",
						"Yaw turn rate used by facing modes.");
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Facing");
				if (CU::BeginProperties("##movementFacing"))
				{
					ImGui::PushID("FacingMode");
					CU::PropLabel("Facing Mode", "How the visual model turns relative to movement or camera.");
					ImGui::TableSetColumnIndex(1);
					ImGui::SetNextItemWidth(-FLT_MIN);
					static const char* facingModes[] = { "None", "Face Movement", "Face Camera" };
					int facingMode = static_cast<int>(character->FacingMode);
					if (ImGui::Combo("##facing", &facingMode, facingModes, IM_ARRAYSIZE(facingModes)))
					{
						character->FacingMode = static_cast<Rune::CharacterFacingMode>(glm::clamp(facingMode, 0, 2));
						changed = true;
					}
					ImGui::PopID();
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Jump");
				{
					char apex[32] = "—";
					char airTime[32] = "—";
					const float gravity = 9.81f * character->GravityScale;
					if (gravity > 0.01f && character->JumpVelocity > 0.0f)
					{
						std::snprintf(apex, sizeof(apex), "%.2f m",
							character->JumpVelocity * character->JumpVelocity / (2.0f * gravity));
						std::snprintf(airTime, sizeof(airTime), "%.2f s",
							2.0f * character->JumpVelocity / gravity);
					}
					char jumps[16]{};
					std::snprintf(jumps, sizeof(jumps), "%d", character->MaxJumpCount);
					const CU::MetricCardData cards[] = {
						{ "JUMP APEX", apex, "peak height", CU::GoodColor() },
						{ "AIR TIME", airTime, "full arc", CU::AccentColor() },
						{ "MAX JUMPS", jumps, "chain", CU::WarnColor() },
					};
					CU::MetricRow("jumpStats", cards, 3, 52.0f);
				}
				if (CU::BeginProperties("##movementJump"))
				{
					changed |= CU::PropFloat("Jump Velocity", &character->JumpVelocity, 0.05f, 0.0f, 30.0f, "%.2f m/s",
						"Initial upward velocity when jumping.");
					changed |= CU::PropInt("Max Jumps", &character->MaxJumpCount, 0.1f, 1, 8,
						"Air jumps allowed before touching the ground.");
					changed |= CU::PropFloat("Coyote Time", &character->CoyoteTime, 0.005f, 0.0f, 1.0f, "%.3f s",
						"Grace period for jumping after leaving a ledge.");
					changed |= CU::PropFloat("Jump Buffer", &character->JumpBuffer, 0.005f, 0.0f, 1.0f, "%.3f s",
						"Early jump presses are remembered for this long.");
					changed |= CU::PropCheckbox("Variable Jump Height", &character->VariableJumpHeight,
						"Cut upward velocity when the jump action is released early.");
					ImGui::BeginDisabled(!character->VariableJumpHeight);
					changed |= CU::PropFloat("Release Gravity", &character->JumpReleaseGravityMultiplier,
						0.05f, 1.0f, 10.0f, "%.2f x", "Gravity multiplier after the jump action is released.");
					ImGui::EndDisabled();
					changed |= CU::PropFloat("Interaction Distance", &character->InteractionDistance,
						0.05f, 0.1f, 20.0f, "%.2f m", "Forward trace distance used by the Interact action.");
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Root Motion");
				if (CU::BeginProperties("##movementRootMotion"))
				{
					changed |= CU::PropCheckbox("Enable Root Motion", &character->EnableRootMotion,
						"Let animation root motion drive movement/yaw.");
					ImGui::BeginDisabled(!character->EnableRootMotion);
					changed |= CU::PropSliderFloat("Root Motion Scale", &character->RootMotionScale, 0.0f, 5.0f, "%.2f x",
						"Scale applied to animation root motion.");
					ImGui::EndDisabled();
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Input", nullptr, tabFlags(3)))
			{
				if (ImGui::BeginTable("##characterInputTop", 2, ImGuiTableFlags_SizingStretchSame |
					ImGuiTableFlags_NoPadOuterX))
				{
					ImGui::TableNextColumn();
					CU::InputPad(inputX, inputY, character->UseInput, 132.0f);
					ImGui::TableSetColumnIndex(1);
					CU::MetricCard("INPUT SOURCE", character->UseInput ? "Actions" : "External",
						character->UseInput ? "Use Input Actions" : "Script / CharacterInputSet",
						CU::AccentColor(), 54.0f);
					ImGui::Dummy(ImVec2(0.0f, 4.0f));
					char inputText[64]{};
					std::snprintf(inputText, sizeof(inputText), "%.2f, %.2f", inputX, inputY);
					CU::MetricCard("MOVE AXIS", inputText, character->ActionMove.c_str(), CU::WarnColor(), 54.0f);
					ImGui::Dummy(ImVec2(0.0f, 4.0f));
					const Rune::InputSystem& inputSystem = Rune::InputSystemGet();
					std::vector<CU::PillItem> actionPills;
					actionPills.push_back({ "Jump", inputSystem.ValueGet(character->ActionJump) > 0.5f, CU::GoodColor(),
						"Current Jump action value." });
					actionPills.push_back({ "Sprint", inputSystem.ValueGet(character->ActionSprint) > 0.5f,
						CU::AccentColor(), "Current Sprint action value." });
					actionPills.push_back({ "Crouch", inputSystem.ValueGet(character->ActionCrouch) > 0.5f,
						CU::WarnColor(), "Current Crouch action value." });
					CU::PillRow("characterActionPills", actionPills);
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Input Actions");
				if (CU::BeginProperties("##characterInputProperties"))
				{
					changed |= CU::PropCheckbox("Use Input Actions", &character->UseInput,
						"Disable to drive movement only through scripts or CharacterInputSet.");
					changed |= CU::PropCheckbox("Camera Relative", &character->CameraRelative,
						"Move relative to the follow camera yaw instead of world axes.");
					changed |= propActionRow("Move Action", character->ActionMove, "Axis2D action used for movement.");
					changed |= propActionRow("Jump Action", character->ActionJump, "Bool action used to jump.");
					changed |= propActionRow("Sprint Action", character->ActionSprint, "Bool action held to sprint.");
					changed |= propActionRow("Crouch Action", character->ActionCrouch, "Bool action held to crouch.");
					changed |= propActionRow("Slide Action", character->ActionSlide, "Bool action that starts a slide.");
					changed |= propActionRow("Drop Through Action", character->ActionDropThrough,
						"Trigger action that temporarily ignores one-way platforms.");
					changed |= propActionRow("Interact Action", character->ActionInteract,
						"Trigger action that traces forward and emits Interact events.");
					ImGui::EndTable();
				}
				ImGui::TextWrapped("Scripts can call CharacterInputSet / rune.setCharacterInput while Use Input is off.");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Anim", nullptr, tabFlags(4)))
			{
				if (const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
				{
					CU::MetricCard("ANIMATION STATE",
						animation->CurrentState.empty() ? "None" : animation->CurrentState.c_str(),
						animation->Playing ? "Playing" : "Paused",
						animation->Playing ? CU::GoodColor() : CU::MutedColor(), 52.0f);
					ImGui::Spacing();
				}
				if (CU::BeginProperties("##characterAnimation"))
				{
					changed |= CU::PropCheckbox("Drive Parameters", &character->DriveAnimationParameters,
						"Automatically write movement parameters into the Animation Controller.");
					ImGui::EndTable();
				}
				ImGui::SeparatorText("State Machine Inputs");
				if (CU::BeginProperties("##characterAnimationStateParams"))
				{
					changed |= CU::PropText("Speed Param", character->ParamSpeed, "Float: horizontal speed.");
					changed |= CU::PropText("Grounded Param", character->ParamGrounded, "Bool: capsule grounded.");
					changed |= CU::PropText("Vertical Velocity Param", character->ParamVerticalVelocity,
						"Float: vertical velocity.");
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Action Inputs");
				if (CU::BeginProperties("##characterAnimationActionParams"))
				{
					changed |= CU::PropText("Jump Param", character->ParamJump, "Trigger: jump requested.");
					changed |= CU::PropText("Crouch Param", character->ParamCrouch, "Bool: crouching.");
					changed |= CU::PropText("Move X Param", character->ParamMoveX, "Float: local move X.");
					changed |= CU::PropText("Move Y Param", character->ParamMoveY, "Float: local move Y.");
					ImGui::EndTable();
				}
				if (ImGui::Button("Apply Locomotion Animation Preset"))
				{
					if (!m_DragEditActive)
					{
						HistoryPushLastIdle();
						m_DragEditActive = true;
					}
					auto& assets = Rune::Application::Get().AssetRegistryGet();
					Rune::CharacterAnimationPresetApply(m_Owner->m_Scene, assets, m_EntityId, character->SkeletonSlot);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Builds Idle/Walk/Run/Jump/Fall/Land/Crouch states from clip names when no states exist.");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("IK", nullptr, tabFlags(5)))
			{
				if (ImGui::Checkbox("Foot IK Enabled", &character->FootIkEnabled))
					changed = true;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Raycast under each configured foot/end effector and move its IK control bone to the ground hit.");
				if (const Rune::SkeletonAsset* live = SkeletonGet())
				{
					if (character->FootIkEntries.empty())
						ImGui::TextDisabled("No foot IK targets. Add one below (works for humanoids, quadrupeds and multi-leg rigs).");
					int removeFootIndex = -1;
					for (int index = 0; index < static_cast<int>(character->FootIkEntries.size()); ++index)
					{
						Rune::CharacterFootIkConfig& foot = character->FootIkEntries[static_cast<std::size_t>(index)];
						const Rune::CharacterFootIkState* footState =
							index < static_cast<int>(character->FootIkStates.size())
							? &character->FootIkStates[static_cast<std::size_t>(index)] : nullptr;
						const std::string entryName = foot.Name.empty()
							? "Foot " + std::to_string(index + 1) : foot.Name;
						const std::string headerLabel = entryName + "##footIk" + std::to_string(index);
						RenderCharacterFootConfig(headerLabel.c_str(), foot, *live, footState);
						ImGui::PushID(index + 9200);
						if (ImGui::SmallButton("Move Up") && index > 0)
						{
							HistoryPushCurrent();
							std::swap(character->FootIkEntries[static_cast<std::size_t>(index)],
								character->FootIkEntries[static_cast<std::size_t>(index - 1)]);
							changed = true;
						}
						ImGui::SameLine();
						ImGui::BeginDisabled(index + 1 >= static_cast<int>(character->FootIkEntries.size()));
						if (ImGui::SmallButton("Move Down"))
						{
							HistoryPushCurrent();
							std::swap(character->FootIkEntries[static_cast<std::size_t>(index)],
								character->FootIkEntries[static_cast<std::size_t>(index + 1)]);
							changed = true;
						}
						ImGui::EndDisabled();
						ImGui::SameLine();
						if (ImGui::SmallButton("Remove Foot IK"))
							removeFootIndex = index;
						ImGui::PopID();
					}
					if (removeFootIndex >= 0)
					{
						HistoryPushCurrent();
						character->FootIkEntries.erase(character->FootIkEntries.begin() + removeFootIndex);
						changed = true;
					}
					if (ImGui::Button("Add Foot IK Entry"))
					{
						HistoryPushCurrent();
						Rune::CharacterFootIkConfig foot;
						foot.Name = "Foot " + std::to_string(character->FootIkEntries.size() + 1);
						character->FootIkEntries.push_back(std::move(foot));
						changed = true;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Adds another independent raycast/control-bone foot target (for example a quadruped's third and fourth legs).");
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Cam", nullptr, tabFlags(6)))
			{
				if (follow)
				{
					std::vector<CU::PillItem> cameraPills;
					cameraPills.push_back({ follow->Enabled ? "Camera Enabled" : "Camera Disabled", follow->Enabled,
						CU::GoodColor(), "Follow camera enabled state." });
					cameraPills.push_back({ follow->Collision ? "Collision" : "No Collision", follow->Collision,
						CU::AccentColor(), "Camera collision against scene geometry." });
					cameraPills.push_back({ "Follow Camera", true, CU::AccentColor(),
						"FollowCameraComponent owns framing and look settings." });
					CU::PillRow("characterCameraPills", cameraPills);
					CU::PitchRangeWidget(*follow, 36.0f);
					ImGui::Spacing();
					if (CU::BeginProperties("##cameraMode"))
					{
						CU::PropLabel("Mode", "Follow, shoulder, aim (zoomed FOV), or lock-on target.");
						ImGui::TableSetColumnIndex(1);
						ImGui::SetNextItemWidth(-FLT_MIN);
						static const char* cameraModes[] = { "Follow", "Shoulder", "Aim", "Lock-On" };
						int mode = static_cast<int>(follow->Mode);
						if (ImGui::Combo("##cameraModeCombo", &mode, cameraModes, IM_ARRAYSIZE(cameraModes)))
						{
							follow->Mode = static_cast<Rune::FollowCameraMode>(glm::clamp(mode, 0, 3));
							changed = true;
						}
						changed |= CU::PropCheckbox("Collision", &follow->Collision,
							"Pull the camera in when scene geometry blocks the view.");
						ImGui::BeginDisabled(!follow->Collision);
						changed |= CU::PropFloat("Collision Radius", &follow->CollisionRadius, 0.01f, 0.01f, 2.0f, "%.2f m");
						int camLayer = static_cast<int>(follow->CollisionLayer);
						if (CU::PropInt("Collision Layer", &camLayer, 0.1f, 0, 31))
						{
							follow->CollisionLayer = static_cast<std::uint32_t>(glm::clamp(camLayer, 0, 31));
							changed = true;
						}
						ImU32 camMask = static_cast<ImU32>(follow->CollisionMask);
						if (CU::PropUInt("Collision Mask", &camMask, "Layers the camera collision trace tests."))
						{
							follow->CollisionMask = static_cast<std::uint32_t>(camMask);
							changed = true;
						}
						ImGui::EndDisabled();
						if (ImGui::Button("Shake Test"))
						{
							Rune::CharacterCameraShakeAdd(m_Owner->m_Scene, m_EntityId, 0.08f, 0.35f);
						}
						ImGui::EndTable();
					}
					if (ImGui::Button("Fit To Capsule"))
					{
						follow->Distance = (std::max)(3.5f, character->Height * 1.65f);
						follow->PivotHeight = character->CenterOffset + character->Height * 0.62f;
						changed = true;
					}
					ImGui::SameLine();
					if (ImGui::Button("Create / Link Follow Camera") && m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
					{
						if (Rune::FollowCameraComponent* linked =
							Rune::CharacterFollowCameraEnsure(m_Owner->m_Scene, m_EntityId))
							linked->Target = m_EntityId;
						changed = true;
					}
					ImGui::SeparatorText("Look");
					if (CU::BeginProperties("##cameraLook"))
					{
						changed |= propActionRow("Look Action", follow->ActionLook, "Axis2D action rotating Yaw/Pitch.");
						changed |= propActionRow("Aim Action", follow->ActionAim, "Axis2D/Bool action that zooms the camera.");
						{
							char lockBuffer[32]{};
							std::snprintf(lockBuffer, sizeof(lockBuffer), "%llu",
								static_cast<unsigned long long>(follow->LockTarget));
							CU::PropLabel("Lock Target ID", "Entity ID to track in Lock-On mode.");
							ImGui::TableSetColumnIndex(1);
							ImGui::SetNextItemWidth(-FLT_MIN);
							if (ImGui::InputText("##lockTarget", lockBuffer, sizeof(lockBuffer),
								ImGuiInputTextFlags_CharsDecimal))
							{
								char* end = nullptr;
								const unsigned long long parsed = std::strtoull(lockBuffer, &end, 10);
								if (end && end != lockBuffer)
								{
									follow->LockTarget = static_cast<Rune::EntityId>(parsed);
									changed = true;
								}
							}
						}
						changed |= CU::PropFloat("Sensitivity", &follow->Sensitivity, 1.0f, 1.0f, 720.0f, "%.0f°/s",
							"Look rotation speed in degrees per second.");
						changed |= CU::PropSliderFloat("Min Pitch", &follow->MinPitch, -89.0f, 0.0f, "%.0f°",
							"Lowest allowed camera pitch.");
						changed |= CU::PropSliderFloat("Max Pitch", &follow->MaxPitch, 0.0f, 89.0f, "%.0f°",
							"Highest allowed camera pitch.");
						ImGui::EndTable();
					}
					ImGui::SeparatorText("Framing");
					if (CU::BeginProperties("##cameraFraming"))
					{
						changed |= CU::PropSliderFloat("Distance", &follow->Distance, 0.5f, 50.0f, "%.2f m",
							"Target distance from the pivot.");
						char currentDistance[48]{};
						if (follow->CurrentDistance >= 0.0f)
							std::snprintf(currentDistance, sizeof(currentDistance), "%.2f m", follow->CurrentDistance);
						else
							std::snprintf(currentDistance, sizeof(currentDistance), "—");
						CU::PropValue("Current Distance", currentDistance);
						changed |= CU::PropFloat("Pivot Height", &follow->PivotHeight, 0.02f, 0.0f, 10.0f, "%.2f m");
						changed |= CU::PropFloat("Height Offset", &follow->HeightOffset, 0.02f, -5.0f, 5.0f, "%.2f m");
						changed |= CU::PropFloat("Shoulder Offset", &follow->ShoulderOffset, 0.01f, -3.0f, 3.0f, "%.2f m");
						changed |= CU::PropSliderFloat("Aim Distance Scale", &follow->AimDistanceScale, 0.1f, 2.0f, "%.2f x");
						changed |= CU::PropFloat("Base FOV", &follow->BaseFov, 0.5f, 20.0f, 140.0f, "%.0f°");
						changed |= CU::PropFloat("Aim FOV", &follow->AimFov, 0.5f, 10.0f, 140.0f, "%.0f°");
						changed |= CU::PropSliderFloat("Follow Lag", &follow->Lag, 0.0f, 60.0f, "%.1f",
							"Position smoothing rate; higher snaps faster.");
						changed |= CU::PropCheckbox("Enabled", &follow->Enabled, "Enable follow camera updates.");
						ImGui::EndTable();
					}
				}
				else
				{
					ImGui::TextDisabled("No follow camera linked.");
					if (ImGui::Button("Create / Link Follow Camera") && m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
					{
						if (Rune::FollowCameraComponent* linked =
							Rune::CharacterFollowCameraEnsure(m_Owner->m_Scene, m_EntityId))
							linked->Target = m_EntityId;
						changed = true;
					}
					ImGui::TextDisabled("Create one or disable Camera Relative to move without a camera.");
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Debug", nullptr, tabFlags(7)))
			{
				ImGui::SeparatorText("Runtime State");
				if (CU::BeginProperties("##characterDebugState"))
				{
					CU::PropValue("Grounded", character->Grounded ? "Yes" : "No");
					CU::PropValue("Steep Slope", character->OnSteepSlope ? "Yes" : "No");
					CU::PropValue("Wall Hit", character->WallHit ? "Yes" : "No");
					CU::PropValue("Crouching", character->Crouching ? "Yes" : "No");
					CU::PropValue("Jumping", character->Jumping ? "Yes" : "No");
					char buffer[96]{};
					std::snprintf(buffer, sizeof(buffer), "%d", character->JumpCount);
					CU::PropValue("Jump Count", buffer);
					std::snprintf(buffer, sizeof(buffer), "%.2f / %.2f s", character->CoyoteTimer, character->CoyoteTime);
					CU::PropValue("Coyote Timer", buffer);
					std::snprintf(buffer, sizeof(buffer), "%.2f / %.2f s", character->JumpBufferTimer, character->JumpBuffer);
					CU::PropValue("Jump Buffer", buffer);
					std::snprintf(buffer, sizeof(buffer), "%.2f, %.2f, %.2f",
						character->GroundNormal.x, character->GroundNormal.y, character->GroundNormal.z);
					CU::PropValue("Ground Normal", buffer);
					std::snprintf(buffer, sizeof(buffer), "%.2f, %.2f, %.2f",
						character->Velocity.x, character->Velocity.y, character->Velocity.z);
					CU::PropValue("Velocity", buffer);
					ImGui::EndTable();
				}
				ImGui::SeparatorText("Model Forward");
				if (CU::BeginProperties("##characterDebugForward"))
				{
					if (CU::PropFloat("Forward Offset", &character->ModelForwardYawOffsetDegrees,
						1.0f, -180.0f, 180.0f, "%.0f°",
						"Yaw offset from controller heading to the visual model's forward axis."))
					{
						character->ModelForwardOffsetAssigned = true;
						changed = true;
					}
					ImGui::EndTable();
				}
				if (ImGui::Button("Re-detect Model Forward"))
				{
					character->ModelForwardOffsetAssigned = false;
					changed = true;
				}
				ImGui::TextDisabled("Auto-detected from mesh bounds unless assigned manually.");
				ImGui::SeparatorText("Events");
				const std::size_t queuedEvents = character->Events.size();
				ImGui::Text("%zu queued", queuedEvents);
				if (queuedEvents > 0)
				{
					if (ImGui::BeginChild("##characterEvents", ImVec2(0.0f, 88.0f), true))
					{
						for (std::size_t i = 0; i < queuedEvents; ++i)
							ImGui::BulletText("%s", character->Events[i].c_str());
					}
					ImGui::EndChild();
				}
				if (ImGui::Button("Reset Controller Physics State") && m_Owner->m_PhysicsWorld)
				{
					m_Owner->m_PhysicsWorld->CharacterControllerReset(m_EntityId);
					character->Velocity = glm::vec3(0.0f);
					character->Grounded = false;
					character->JumpCount = 0;
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		m_PendingCharacterTab = -1;
		if (changed)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
		}
	}

	void RigEditorLayer::RenderAnimationStateGraphSection(Rune::AnimationComponent& animation, bool& changed)
	{
		const float paneHeight = ImGui::GetWindowHeight();
		ImGui::SeparatorText("State Graph");

		const int stateCount = static_cast<int>(animation.States.size());
		const auto stateIndexFind = [&](const std::string& name) -> int
		{
			for (int index = 0; index < stateCount; ++index)
			{
				if (animation.States[static_cast<std::size_t>(index)].Name == name)
					return index;
			}
			return -1;
		};
		const auto defaultPos = [&](int index) -> ImVec2
		{
			return ImVec2(24.0f + static_cast<float>(index % 2) * 154.0f,
				18.0f + static_cast<float>(index / 2) * 62.0f);
		};
		const auto stateWorldPos = [&](int index) -> ImVec2
		{
			const Rune::AnimationState& state = animation.States[static_cast<std::size_t>(index)];
			if (state.GraphX == 0.0f && state.GraphY == 0.0f)
				return defaultPos(index);
			return ImVec2(state.GraphX, state.GraphY);
		};
		const auto transitionConditionText = [&](const Rune::AnimationTransition& transition) -> std::string
		{
			if (!transition.Conditions.empty())
				return std::to_string(transition.Conditions.size()) +
					(transition.Conditions.size() == 1 ? " condition" : " conditions");
			if (!transition.Parameter.empty())
				return transition.Parameter;
			if (transition.ExitTime >= 0.0f)
				return "exit " + std::to_string(static_cast<int>(transition.ExitTime * 100.0f)) + "%";
			return {};
		};
		const auto transitionEventNames = [&](int transitionIndex) -> std::string
		{
			std::vector<std::string> names;
			for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
					binding.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
					binding.TransitionIndex == transitionIndex)
				{
					if (std::find(names.begin(), names.end(), binding.Event) == names.end())
						names.push_back(binding.Event);
				}
			}
			std::string text;
			for (const std::string& name : names)
				text += (text.empty() ? "" : ", ") + name;
			return text;
		};
		const auto stateEventCount = [&](const std::string& stateName) -> int
		{
			int count = 0;
			for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::StateEnter ||
					binding.Source == Rune::AnimationEventSourceType::StateExit ||
					binding.Source == Rune::AnimationEventSourceType::StateTime) &&
					binding.SourceState == stateName)
					++count;
			}
			return count;
		};

		const auto selectedStateIndices = [&]() -> std::vector<int>
		{
			std::vector<int> selected;
			for (const int index : m_GraphSelectedStateSet)
			{
				if (index >= 0 && index < stateCount &&
					std::find(selected.begin(), selected.end(), index) == selected.end())
					selected.push_back(index);
			}
			if (m_GraphSelectedState >= 0 && m_GraphSelectedState < stateCount &&
				std::find(selected.begin(), selected.end(), m_GraphSelectedState) == selected.end())
				selected.push_back(m_GraphSelectedState);
			return selected;
		};
		const auto stateSelected = [&](int index) -> bool
		{
			return index == m_GraphSelectedState ||
				std::find(m_GraphSelectedStateSet.begin(), m_GraphSelectedStateSet.end(), index) !=
				m_GraphSelectedStateSet.end();
		};
		const auto uniqueStateName = [&](const std::string& base) -> std::string
		{
			std::string candidate = base;
			for (unsigned suffix = 2;; ++suffix)
			{
				bool taken = false;
				for (const Rune::AnimationState& state : animation.States)
					taken |= state.Name == candidate;
				if (!taken)
					return candidate;
				candidate = base + " " + std::to_string(suffix);
			}
		};
		const auto copyGraphSelection = [&]()
		{
			const std::vector<int> selected = selectedStateIndices();
			if (selected.empty())
				return;
			m_GraphClipboardStates.clear();
			m_GraphClipboardTransitions.clear();
			m_GraphClipboardBindings.clear();
			std::vector<std::string> selectedNames;
			for (const int index : selected)
			{
				m_GraphClipboardStates.push_back(animation.States[static_cast<std::size_t>(index)]);
				selectedNames.push_back(animation.States[static_cast<std::size_t>(index)].Name);
			}
			std::vector<int> oldTransitionIndices;
			for (int index = 0; index < static_cast<int>(animation.Transitions.size()); ++index)
			{
				const Rune::AnimationTransition& transition =
					animation.Transitions[static_cast<std::size_t>(index)];
				const bool fromSelected = !transition.FromState.empty() &&
					std::find(selectedNames.begin(), selectedNames.end(), transition.FromState) != selectedNames.end();
				const bool toSelected = std::find(selectedNames.begin(), selectedNames.end(), transition.ToState) !=
					selectedNames.end();
				if (!toSelected || (!transition.FromState.empty() && !fromSelected))
					continue;
				oldTransitionIndices.push_back(index);
				m_GraphClipboardTransitions.push_back(transition);
			}
			for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::StateEnter ||
					binding.Source == Rune::AnimationEventSourceType::StateExit ||
					binding.Source == Rune::AnimationEventSourceType::StateTime) &&
					std::find(selectedNames.begin(), selectedNames.end(), binding.SourceState) != selectedNames.end())
				{
					m_GraphClipboardBindings.push_back(binding);
				}
				else if ((binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
					binding.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
					binding.TransitionIndex >= 0)
				{
					for (int local = 0; local < static_cast<int>(oldTransitionIndices.size()); ++local)
					{
						if (oldTransitionIndices[static_cast<std::size_t>(local)] == binding.TransitionIndex)
						{
							Rune::AnimationEventBinding copy = binding;
							copy.TransitionIndex = local;
							m_GraphClipboardBindings.push_back(std::move(copy));
							break;
						}
					}
				}
			}
			m_AssetActionStatus = "Copied " + std::to_string(m_GraphClipboardStates.size()) + " state(s).";
		};
		const auto pasteGraphClipboard = [&]()
		{
			if (m_GraphClipboardStates.empty())
				return;
			HistoryPushCurrent();
			std::vector<std::string> oldNames;
			std::vector<std::string> newNames;
			for (const Rune::AnimationState& source : m_GraphClipboardStates)
			{
				oldNames.push_back(source.Name);
				newNames.push_back(uniqueStateName(source.Name + " Copy"));
			}
			const auto mappedName = [&](const std::string& oldName) -> std::string
			{
				for (size_t index = 0; index < oldNames.size(); ++index)
				{
					if (oldNames[index] == oldName)
						return newNames[index];
				}
				return oldName;
			};
			std::vector<int> newStateIndices;
			for (size_t index = 0; index < m_GraphClipboardStates.size(); ++index)
			{
				Rune::AnimationState copy = m_GraphClipboardStates[index];
				copy.Name = newNames[index];
				if (copy.GraphX == 0.0f && copy.GraphY == 0.0f)
				{
					const ImVec2 pos = defaultPos(static_cast<int>(animation.States.size()));
					copy.GraphX = pos.x + 22.0f;
					copy.GraphY = pos.y + 22.0f;
				}
				else
				{
					copy.GraphX += 24.0f;
					copy.GraphY += 24.0f;
				}
				newStateIndices.push_back(static_cast<int>(animation.States.size()));
				animation.States.push_back(std::move(copy));
			}
			std::vector<int> newTransitionIndices;
			for (Rune::AnimationTransition transition : m_GraphClipboardTransitions)
			{
				if (!transition.FromState.empty())
					transition.FromState = mappedName(transition.FromState);
				transition.ToState = mappedName(transition.ToState);
				newTransitionIndices.push_back(static_cast<int>(animation.Transitions.size()));
				animation.Transitions.push_back(std::move(transition));
			}
			for (Rune::AnimationEventBinding binding : m_GraphClipboardBindings)
			{
				if (binding.Source == Rune::AnimationEventSourceType::StateEnter ||
					binding.Source == Rune::AnimationEventSourceType::StateExit ||
					binding.Source == Rune::AnimationEventSourceType::StateTime)
				{
					binding.SourceState = mappedName(binding.SourceState);
					animation.EventBindings.push_back(std::move(binding));
				}
				else if (binding.TransitionIndex >= 0 &&
					binding.TransitionIndex < static_cast<int>(newTransitionIndices.size()))
				{
					binding.TransitionIndex = newTransitionIndices[static_cast<std::size_t>(binding.TransitionIndex)];
					animation.EventBindings.push_back(std::move(binding));
				}
			}
			m_GraphSelectedStateSet = newStateIndices;
			m_GraphSelectedState = newStateIndices.empty() ? -1 : newStateIndices.front();
			m_GraphSelectedTransition = -1;
			m_GraphDragState = -1;
			changed = true;
		};
		const auto deleteGraphSelection = [&]()
		{
			std::vector<int> selected = selectedStateIndices();
			if (selected.empty() && m_GraphSelectedTransition < 0)
				return;
			HistoryPushCurrent();
			std::vector<std::string> deletedNames;
			for (const int index : selected)
				deletedNames.push_back(animation.States[static_cast<std::size_t>(index)].Name);
			const auto isDeletedName = [&](const std::string& name)
			{
				return !name.empty() && std::find(deletedNames.begin(), deletedNames.end(), name) != deletedNames.end();
			};
			std::vector<int> transitionRemap(animation.Transitions.size(), -1);
			std::vector<Rune::AnimationTransition> keptTransitions;
			for (int index = 0; index < static_cast<int>(animation.Transitions.size()); ++index)
			{
				const Rune::AnimationTransition& transition =
					animation.Transitions[static_cast<std::size_t>(index)];
				const bool remove = index == m_GraphSelectedTransition ||
					isDeletedName(transition.FromState) || isDeletedName(transition.ToState);
				if (remove)
					continue;
				transitionRemap[static_cast<std::size_t>(index)] = static_cast<int>(keptTransitions.size());
				keptTransitions.push_back(transition);
			}
			std::vector<Rune::AnimationEventBinding> keptBindings;
			for (Rune::AnimationEventBinding binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::StateEnter ||
					binding.Source == Rune::AnimationEventSourceType::StateExit ||
					binding.Source == Rune::AnimationEventSourceType::StateTime) &&
					isDeletedName(binding.SourceState))
					continue;
				if ((binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
					binding.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
					binding.TransitionIndex >= 0)
				{
					if (binding.TransitionIndex >= static_cast<int>(transitionRemap.size()) ||
						transitionRemap[static_cast<std::size_t>(binding.TransitionIndex)] < 0)
						continue;
					binding.TransitionIndex = transitionRemap[static_cast<std::size_t>(binding.TransitionIndex)];
				}
				keptBindings.push_back(std::move(binding));
			}
			std::sort(selected.rbegin(), selected.rend());
			for (int index : selected)
			{
				if (index >= 0 && index < static_cast<int>(animation.States.size()))
					animation.States.erase(animation.States.begin() + index);
			}
			animation.Transitions = std::move(keptTransitions);
			animation.EventBindings = std::move(keptBindings);
			if (isDeletedName(animation.CurrentState))
				animation.CurrentState = animation.States.empty() ? std::string() : animation.States.front().Name;
			m_GraphSelectedStateSet.clear();
			m_GraphSelectedState = -1;
			m_GraphSelectedTransition = -1;
			m_GraphDragState = -1;
			changed = true;
		};
		const auto alignSelectedStates = [&](bool vertical)
		{
			std::vector<int> selected = selectedStateIndices();
			if (selected.size() < 2)
				return;
			HistoryPushCurrent();
			float average = 0.0f;
			for (const int index : selected)
			{
				const ImVec2 pos = stateWorldPos(index);
				average += vertical ? pos.x : pos.y;
			}
			average /= static_cast<float>(selected.size());
			for (const int index : selected)
			{
				const ImVec2 pos = stateWorldPos(index);
				Rune::AnimationState& state = animation.States[static_cast<std::size_t>(index)];
				state.GraphX = vertical ? average : pos.x;
				state.GraphY = vertical ? pos.y : average;
			}
			changed = true;
		};
		const auto distributeSelectedStates = [&](bool horizontal)
		{
			std::vector<int> selected = selectedStateIndices();
			if (selected.size() < 3)
				return;
			HistoryPushCurrent();
			std::sort(selected.begin(), selected.end(), [&](int a, int b)
			{
				const ImVec2 pa = stateWorldPos(a);
				const ImVec2 pb = stateWorldPos(b);
				return horizontal ? pa.x < pb.x : pa.y < pb.y;
			});
			const ImVec2 first = stateWorldPos(selected.front());
			const ImVec2 last = stateWorldPos(selected.back());
			for (size_t index = 1; index + 1 < selected.size(); ++index)
			{
				const float t = static_cast<float>(index) / static_cast<float>(selected.size() - 1);
				Rune::AnimationState& state = animation.States[static_cast<std::size_t>(selected[index])];
				const ImVec2 pos = stateWorldPos(selected[index]);
				state.GraphX = horizontal ? first.x + (last.x - first.x) * t : pos.x;
				state.GraphY = horizontal ? pos.y : first.y + (last.y - first.y) * t;
			}
			changed = true;
		};

		bool centerSearchMatch = false;
		bool graphStructureMutated = false;
		if (ImGui::SmallButton(m_GraphLinkMode ? "Link Mode: pick target" : "Link Transition"))
		{
			m_GraphLinkMode = !m_GraphLinkMode;
			m_GraphLinkSource = -1;
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(110.0f);
		if (ImGui::InputTextWithHint("##stateGraphSearch", "Find state...", m_GraphSearch, sizeof(m_GraphSearch),
			ImGuiInputTextFlags_EnterReturnsTrue))
			centerSearchMatch = true;
		ImGui::SameLine();
		ImGui::Checkbox("Snap", &m_GraphSnapToGrid);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Snap dragged state nodes to a 32 px grid");
		if (ImGui::SmallButton("Auto Layout"))
		{
			HistoryPushCurrent();
			for (int index = 0; index < stateCount; ++index)
			{
				const ImVec2 pos = defaultPos(index);
				animation.States[static_cast<std::size_t>(index)].GraphX = pos.x;
				animation.States[static_cast<std::size_t>(index)].GraphY = pos.y;
			}
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Reset View"))
		{
			m_StateGraphPanX = 0.0f;
			m_StateGraphPanY = 0.0f;
			m_StateGraphZoom = 1.0f;
		}

		ImGui::AlignTextToFramePadding();
		if (m_GraphLinkMode && m_GraphLinkSource >= 0 && m_GraphLinkSource < stateCount)
		{
			ImGui::Text("From: %s",
				animation.States[static_cast<std::size_t>(m_GraphLinkSource)].Name.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton("Cancel Link"))
			{
				m_GraphLinkSource = -1;
				m_GraphLinkMode = false;
			}
		}
		else if (m_GraphLinkMode)
			ImGui::TextDisabled("Click a source state, then a destination state.");
		if (ImGui::SmallButton("Copy"))
			copyGraphSelection();
		ImGui::SameLine();
		ImGui::BeginDisabled(m_GraphClipboardStates.empty());
		if (ImGui::SmallButton("Paste"))
		{
			pasteGraphClipboard();
			graphStructureMutated = true;
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::SmallButton("Duplicate"))
		{
			copyGraphSelection();
			pasteGraphClipboard();
			graphStructureMutated = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Delete"))
		{
			deleteGraphSelection();
			graphStructureMutated = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Align..."))
			ImGui::OpenPopup("##stateAlignPopup");
		if (ImGui::BeginPopup("##stateAlignPopup"))
		{
			if (ImGui::MenuItem("Align X (vertical column)", nullptr, false,
				selectedStateIndices().size() >= 2))
				alignSelectedStates(true);
			if (ImGui::MenuItem("Align Y (horizontal row)", nullptr, false,
				selectedStateIndices().size() >= 2))
				alignSelectedStates(false);
			if (ImGui::MenuItem("Distribute X", nullptr, false, selectedStateIndices().size() >= 3))
				distributeSelectedStates(true);
			if (ImGui::MenuItem("Distribute Y", nullptr, false, selectedStateIndices().size() >= 3))
				distributeSelectedStates(false);
			ImGui::EndPopup();
		}

		const bool graphShortcutContext = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
			!ImGui::IsAnyItemActive();
		if (graphShortcutContext)
		{
			const ImGuiIO& shortcutIo = ImGui::GetIO();
			if (shortcutIo.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false))
				copyGraphSelection();
			else if (shortcutIo.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false))
			{
				pasteGraphClipboard();
				graphStructureMutated = true;
			}
			else if (shortcutIo.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
			{
				copyGraphSelection();
				pasteGraphClipboard();
				graphStructureMutated = true;
			}
			else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
			{
				deleteGraphSelection();
				graphStructureMutated = true;
			}
		}
		if (graphStructureMutated)
			return;

		if (animation.States.empty())
		{
			ImGui::TextDisabled("Add states in the Animation Controller inspector to build the state graph.");
			ImGui::TextDisabled("Right-click an edge or use Link Transition to author transitions.");
			return;
		}

		const float canvasHeight = glm::clamp(paneHeight * 0.42f, 170.0f, 320.0f);
		const ImVec2 canvasOuter(ImGui::GetContentRegionAvail().x, canvasHeight);
		ImGui::BeginChild("##stateGraphCanvas", canvasOuter, true,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 canvasMin = origin;
		const ImVec2 canvasMax(origin.x + canvasSize.x, origin.y + canvasSize.y);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		ImGui::InvisibleButton("##stateGraphBackground", canvasSize);
		const bool canvasActivated = ImGui::IsItemActivated();
		const ImGuiIO& io = ImGui::GetIO();
		const bool canvasHovered = ImGui::IsMouseHoveringRect(canvasMin, canvasMax) &&
			(ImGui::IsWindowHovered() || canvasActivated);

		if (canvasHovered && io.MouseWheel != 0.0f)
		{
			const ImVec2 worldBefore((io.MousePos.x - origin.x - m_StateGraphPanX) /
				glm::clamp(m_StateGraphZoom, 0.35f, 2.5f),
				(io.MousePos.y - origin.y - m_StateGraphPanY) /
				glm::clamp(m_StateGraphZoom, 0.35f, 2.5f));
			m_StateGraphZoom = glm::clamp(m_StateGraphZoom * (1.0f + io.MouseWheel * 0.12f), 0.35f, 2.5f);
			m_StateGraphPanX = io.MousePos.x - origin.x - worldBefore.x * m_StateGraphZoom;
			m_StateGraphPanY = io.MousePos.y - origin.y - worldBefore.y * m_StateGraphZoom;
		}
		if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
		{
			m_StateGraphPanX += io.MouseDelta.x;
			m_StateGraphPanY += io.MouseDelta.y;
		}

		const float zoom = glm::clamp(m_StateGraphZoom, 0.35f, 2.5f);
		std::string stateSearchQuery = m_GraphSearch;
		for (char& c : stateSearchQuery)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (centerSearchMatch && !stateSearchQuery.empty())
		{
			for (int index = 0; index < stateCount; ++index)
			{
				std::string candidate = animation.States[static_cast<std::size_t>(index)].Name;
				for (char& c : candidate)
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				if (candidate.find(stateSearchQuery) == std::string::npos)
					continue;
				m_GraphSelectedStateSet = { index };
				m_GraphSelectedState = index;
				m_GraphSelectedTransition = -1;
				const ImVec2 pos = stateWorldPos(index);
				m_StateGraphPanX = canvasSize.x * 0.5f - (pos.x + 58.0f) * zoom;
				m_StateGraphPanY = canvasSize.y * 0.5f - (pos.y + 17.0f) * zoom;
				break;
			}
		}
		const auto worldToScreen = [&](const ImVec2& world) -> ImVec2
		{
			return ImVec2(origin.x + m_StateGraphPanX + world.x * zoom,
				origin.y + m_StateGraphPanY + world.y * zoom);
		};
		const ImVec2 nodeWorldSize(116.0f, 34.0f);
		const ImVec2 anyWorldSize(92.0f, 22.0f);
		const auto stateRect = [&](int index) -> std::pair<ImVec2, ImVec2>
		{
			const ImVec2 min = worldToScreen(stateWorldPos(index));
			return std::make_pair(min, ImVec2(min.x + nodeWorldSize.x * zoom, min.y + nodeWorldSize.y * zoom));
		};
		float anyWorldY = 18.0f;
		for (int index = 0; index < stateCount; ++index)
		{
			const ImVec2 pos = stateWorldPos(index);
			const Rune::AnimationState& state = animation.States[static_cast<std::size_t>(index)];
			const float stateY = (state.GraphX == 0.0f && state.GraphY == 0.0f)
				? defaultPos(index).y : pos.y;
			anyWorldY = (std::max)(anyWorldY, stateY + nodeWorldSize.y + 18.0f);
		}
		const auto anyRect = [&]() -> std::pair<ImVec2, ImVec2>
		{
			const ImVec2 min = worldToScreen(ImVec2(24.0f, anyWorldY));
			return std::make_pair(min, ImVec2(min.x + anyWorldSize.x * zoom, min.y + anyWorldSize.y * zoom));
		};
		const auto transitionEndpoints = [&](int transitionIndex, ImVec2& start, ImVec2& end) -> bool
		{
			const Rune::AnimationTransition& transition =
				animation.Transitions[static_cast<std::size_t>(transitionIndex)];
			const int toIndex = stateIndexFind(transition.ToState);
			if (toIndex < 0)
				return false;
			const int fromIndex = transition.FromState.empty() ? -1 : stateIndexFind(transition.FromState);
			const auto toBounds = stateRect(toIndex);
			end = ImVec2(toBounds.first.x, (toBounds.first.y + toBounds.second.y) * 0.5f);
			if (fromIndex >= 0)
			{
				const auto fromBounds = stateRect(fromIndex);
				start = ImVec2(fromBounds.second.x, (fromBounds.first.y + fromBounds.second.y) * 0.5f);
			}
			else
			{
				const auto bounds = anyRect();
				start = ImVec2(bounds.second.x, (bounds.first.y + bounds.second.y) * 0.5f);
			}
			return true;
		};
		const auto transitionLabel = [&](int transitionIndex) -> std::string
		{
			const Rune::AnimationTransition& transition =
				animation.Transitions[static_cast<std::size_t>(transitionIndex)];
			std::string label = transitionConditionText(transition);
			const std::string events = transitionEventNames(transitionIndex);
			if (!events.empty())
				label += (label.empty() ? "" : "  ") + std::string("[") + events + "]";
			return label;
		};
		const auto pointInRect = [](const ImVec2& point, const ImVec2& min, const ImVec2& max)
		{
			return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y;
		};
		const auto pointSegmentDistance = [](const ImVec2& point, const ImVec2& start, const ImVec2& end)
		{
			const float vx = end.x - start.x;
			const float vy = end.y - start.y;
			const float lengthSquared = vx * vx + vy * vy;
			if (lengthSquared < 0.0001f)
				return std::sqrt((point.x - start.x) * (point.x - start.x) +
					(point.y - start.y) * (point.y - start.y));
			const float t = glm::clamp(((point.x - start.x) * vx + (point.y - start.y) * vy) /
				lengthSquared, 0.0f, 1.0f);
			const float dx = point.x - (start.x + vx * t);
			const float dy = point.y - (start.y + vy * t);
			return std::sqrt(dx * dx + dy * dy);
		};

		int hitState = -1;
		int hitTransition = -1;
		if (canvasHovered && (canvasActivated || ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
		{
			for (int index = stateCount - 1; index >= 0; --index)
			{
				const auto bounds = stateRect(index);
				if (pointInRect(io.MousePos, bounds.first, bounds.second))
				{
					hitState = index;
					break;
				}
			}
			if (hitState < 0)
			{
				float bestDistance = 9.0f;
				for (int index = 0; index < static_cast<int>(animation.Transitions.size()); ++index)
				{
					ImVec2 start;
					ImVec2 end;
					if (!transitionEndpoints(index, start, end))
						continue;
					float distance = pointSegmentDistance(io.MousePos, start, end);
					const std::string label = transitionLabel(index);
					if (!label.empty())
					{
						const ImVec2 labelPos((start.x + end.x) * 0.5f + 4.0f,
							(start.y + end.y) * 0.5f - 14.0f);
						const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str(), nullptr, false, 0.0f);
						if (pointInRect(io.MousePos, ImVec2(labelPos.x - 3.0f, labelPos.y - 2.0f),
							ImVec2(labelPos.x + labelSize.x + 3.0f, labelPos.y + labelSize.y + 2.0f)))
							distance = 0.0f;
					}
					if (distance < bestDistance)
					{
						bestDistance = distance;
						hitTransition = index;
					}
				}
			}
			if (m_GraphLinkMode)
			{
				if (hitState >= 0)
				{
					if (m_GraphLinkSource < 0)
					{
						m_GraphLinkSource = hitState;
						m_GraphSelectedState = hitState;
						m_GraphSelectedStateSet = { hitState };
						m_GraphSelectedTransition = -1;
					}
					else if (m_GraphLinkSource != hitState)
					{
						HistoryPushCurrent();
						Rune::AnimationTransition transition;
						transition.FromState = animation.States[
							static_cast<std::size_t>(m_GraphLinkSource)].Name;
						transition.ToState = animation.States[static_cast<std::size_t>(hitState)].Name;
						transition.Compare = Rune::AnimationTransitionCompare::True;
						animation.Transitions.push_back(std::move(transition));
						m_GraphSelectedTransition = static_cast<int>(animation.Transitions.size()) - 1;
						m_GraphSelectedState = hitState;
						m_GraphSelectedStateSet = { hitState };
						m_GraphLinkSource = -1;
						m_GraphLinkMode = false;
						changed = true;
					}
				}
			}
			else if (hitState >= 0)
			{
				const bool alreadySelected = stateSelected(hitState);
				if (io.KeyCtrl)
				{
					const auto it = std::find(m_GraphSelectedStateSet.begin(), m_GraphSelectedStateSet.end(), hitState);
					if (it != m_GraphSelectedStateSet.end())
					{
						m_GraphSelectedStateSet.erase(it);
						if (m_GraphSelectedState == hitState)
							m_GraphSelectedState = m_GraphSelectedStateSet.empty() ? -1 : m_GraphSelectedStateSet.back();
					}
					else
					{
						if (!alreadySelected)
							m_GraphSelectedStateSet.push_back(hitState);
						m_GraphSelectedState = hitState;
					}
				}
				else
				{
					if (!alreadySelected)
					{
						m_GraphSelectedStateSet.clear();
						m_GraphSelectedStateSet.push_back(hitState);
					}
					m_GraphSelectedState = hitState;
				}
				m_GraphSelectedTransition = -1;
				m_GraphDragState = m_GraphSelectedState == hitState ? hitState : -1;
			}
			else if (hitTransition >= 0)
			{
				m_GraphSelectedTransition = hitTransition;
				m_GraphSelectedState = -1;
				m_GraphSelectedStateSet.clear();
				m_GraphDragState = -1;
			}
			else
			{
				m_GraphSelectedTransition = -1;
				m_GraphDragState = -1;
				if (!m_GraphLinkMode)
				{
					m_GraphBoxSelecting = true;
					m_GraphBoxStart = io.MousePos;
					m_GraphBoxEnd = io.MousePos;
					if (!io.KeyCtrl)
					{
						m_GraphSelectedState = -1;
						m_GraphSelectedStateSet.clear();
					}
				}
			}
		}
		if (m_GraphBoxSelecting)
		{
			m_GraphBoxEnd = io.MousePos;
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				const float boxWidth = std::abs(m_GraphBoxEnd.x - m_GraphBoxStart.x);
				const float boxHeight = std::abs(m_GraphBoxEnd.y - m_GraphBoxStart.y);
				if (boxWidth > 4.0f || boxHeight > 4.0f)
				{
					const ImVec2 boxMin((std::min)(m_GraphBoxStart.x, m_GraphBoxEnd.x),
						(std::min)(m_GraphBoxStart.y, m_GraphBoxEnd.y));
					const ImVec2 boxMax((std::max)(m_GraphBoxStart.x, m_GraphBoxEnd.x),
						(std::max)(m_GraphBoxStart.y, m_GraphBoxEnd.y));
					if (!io.KeyCtrl)
					{
						m_GraphSelectedState = -1;
						m_GraphSelectedStateSet.clear();
					}
					for (int index = 0; index < stateCount; ++index)
					{
						const auto bounds = stateRect(index);
						const bool intersects = bounds.second.x >= boxMin.x && bounds.first.x <= boxMax.x &&
							bounds.second.y >= boxMin.y && bounds.first.y <= boxMax.y;
						if (!intersects)
							continue;
						if (std::find(m_GraphSelectedStateSet.begin(), m_GraphSelectedStateSet.end(), index) ==
							m_GraphSelectedStateSet.end())
							m_GraphSelectedStateSet.push_back(index);
						if (m_GraphSelectedState < 0)
							m_GraphSelectedState = index;
					}
				}
				else if (!io.KeyCtrl)
				{
					m_GraphSelectedState = -1;
					m_GraphSelectedStateSet.clear();
				}
				m_GraphBoxSelecting = false;
			}
		}
		if (m_GraphDragState >= 0)
		{
			if (m_GraphDragState < stateCount && ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
					(io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
				{
					std::vector<int> moving = selectedStateIndices();
					if (std::find(moving.begin(), moving.end(), m_GraphDragState) == moving.end())
						moving.push_back(m_GraphDragState);
					for (const int index : moving)
					{
						if (index < 0 || index >= stateCount)
							continue;
						Rune::AnimationState& state = animation.States[static_cast<std::size_t>(index)];
						if (state.GraphX == 0.0f && state.GraphY == 0.0f)
						{
							const ImVec2 pos = defaultPos(index);
							state.GraphX = pos.x;
							state.GraphY = pos.y;
						}
						state.GraphX += io.MouseDelta.x / zoom;
						state.GraphY += io.MouseDelta.y / zoom;
						if (m_GraphSnapToGrid)
						{
							state.GraphX = std::round(state.GraphX / 32.0f) * 32.0f;
							state.GraphY = std::round(state.GraphY / 32.0f) * 32.0f;
						}
					}
					changed = true;
				}
			}
			else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				m_GraphDragState = -1;
		}
		if (m_GraphSelectedState >= stateCount)
			m_GraphSelectedState = -1;
		m_GraphSelectedStateSet.erase(std::remove_if(m_GraphSelectedStateSet.begin(), m_GraphSelectedStateSet.end(),
			[&](int index) { return index < 0 || index >= stateCount; }), m_GraphSelectedStateSet.end());
		if (m_GraphSelectedTransition >= static_cast<int>(animation.Transitions.size()))
			m_GraphSelectedTransition = -1;

		draw->PushClipRect(canvasMin, canvasMax, true);
		const float gridStep = 32.0f * zoom;
		const float firstGridX = canvasMin.x + std::fmod(m_StateGraphPanX, gridStep);
		const float firstGridY = canvasMin.y + std::fmod(m_StateGraphPanY, gridStep);
		for (float x = firstGridX; x < canvasMax.x; x += gridStep)
			draw->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMax.y), IM_COL32(255, 255, 255, 14));
		for (float y = firstGridY; y < canvasMax.y; y += gridStep)
			draw->AddLine(ImVec2(canvasMin.x, y), ImVec2(canvasMax.x, y), IM_COL32(255, 255, 255, 14));

		bool usesAnyState = false;
		for (const Rune::AnimationTransition& transition : animation.Transitions)
			usesAnyState = usesAnyState || transition.FromState.empty();
		if (usesAnyState)
		{
			const auto bounds = anyRect();
			draw->AddRectFilled(bounds.first, bounds.second, IM_COL32(44, 48, 56, 235), 3.0f);
			draw->AddRect(bounds.first, bounds.second, IM_COL32(105, 112, 125, 255), 3.0f);
			draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * zoom,
				ImVec2(bounds.first.x + 6.0f * zoom, bounds.first.y + 3.0f * zoom),
				IM_COL32(220, 228, 238, 245), "Any State");
		}

		const auto transitionIsLive = [&](int index) -> bool
		{
			if (index == animation.ActiveTransitionIndex)
				return true;
			if (animation.TransitionDuration > 0.0f &&
				animation.TransitionElapsed < animation.TransitionDuration &&
				index >= 0 && index < static_cast<int>(animation.Transitions.size()))
			{
				const Rune::AnimationTransition& transition =
					animation.Transitions[static_cast<std::size_t>(index)];
				if (transition.ToState == animation.CurrentState)
				{
					if (transition.FromState.empty())
						return !animation.PreviousState.empty();
					return transition.FromState == animation.PreviousState;
				}
			}
			return false;
		};
		for (int index = 0; index < static_cast<int>(animation.Transitions.size()); ++index)
		{
			ImVec2 start;
			ImVec2 end;
			if (!transitionEndpoints(index, start, end))
				continue;
			const Rune::AnimationTransition& transition =
				animation.Transitions[static_cast<std::size_t>(index)];
			const bool selected = index == m_GraphSelectedTransition;
			const bool liveTransition = transitionIsLive(index);
			const bool fromAny = transition.FromState.empty();
			const ImU32 linkColor = liveTransition ? IM_COL32(120, 235, 150, 255)
				: selected ? IM_COL32(255, 210, 100, 255)
				: fromAny ? IM_COL32(170, 180, 195, 190) : IM_COL32(110, 180, 255, 220);
			draw->AddLine(start, end, linkColor, liveTransition ? 3.4f : selected ? 3.0f : 1.6f);
			const float dx = end.x - start.x;
			const float dy = end.y - start.y;
			const float length = std::sqrt(dx * dx + dy * dy);
			if (length > 1.0f)
			{
				const ImVec2 unit(dx / length, dy / length);
				const ImVec2 perp(-unit.y, unit.x);
				draw->AddTriangleFilled(end,
					ImVec2(end.x - unit.x * 9.0f + perp.x * 4.0f, end.y - unit.y * 9.0f + perp.y * 4.0f),
					ImVec2(end.x - unit.x * 9.0f - perp.x * 4.0f, end.y - unit.y * 9.0f - perp.y * 4.0f),
					linkColor);
			}
			std::string label = transitionLabel(index);
			if (liveTransition)
				label += (label.empty() ? "" : "  ") + std::string("LIVE");
			if (!label.empty())
			{
				const ImVec2 labelPos((start.x + end.x) * 0.5f + 4.0f, (start.y + end.y) * 0.5f - 14.0f);
				const ImVec2 textSize = ImGui::CalcTextSize(label.c_str(), nullptr, false, 0.0f);
				draw->AddRectFilled(ImVec2(labelPos.x - 3.0f, labelPos.y - 2.0f),
					ImVec2(labelPos.x + textSize.x + 3.0f, labelPos.y + textSize.y + 2.0f),
					IM_COL32(24, 26, 32, selected ? 235 : 185), 3.0f);
				draw->AddText(labelPos, selected ? IM_COL32(255, 225, 150, 255) : linkColor, label.c_str());
			}
		}

		const std::string selectedEventName = (m_EventGraphSelectedEvent >= 0 &&
			m_EventGraphSelectedEvent < static_cast<int>(animation.EventDefinitions.size()))
			? animation.EventDefinitions[static_cast<std::size_t>(m_EventGraphSelectedEvent)].Name
			: std::string();
		for (int index = 0; index < stateCount; ++index)
		{
			Rune::AnimationState& state = animation.States[static_cast<std::size_t>(index)];
			const auto bounds = stateRect(index);
			const bool hovered = canvasHovered && pointInRect(io.MousePos, bounds.first, bounds.second);
			const bool selected = stateSelected(index);
			const bool isCurrent = animation.CurrentState == state.Name;
			const bool isPrevious = animation.PreviousState == state.Name && !isCurrent &&
				animation.TransitionDuration > 0.0f && animation.TransitionElapsed < animation.TransitionDuration;
			bool searchMatch = false;
			if (!stateSearchQuery.empty())
			{
				std::string candidate = state.Name;
				for (char& c : candidate)
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				searchMatch = candidate.find(stateSearchQuery) != std::string::npos;
			}
			bool eventLinkedSelection = false;
			if (!selectedEventName.empty())
			{
				for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
				{
					if (binding.Event == selectedEventName &&
						(binding.Source == Rune::AnimationEventSourceType::StateEnter ||
							binding.Source == Rune::AnimationEventSourceType::StateExit ||
							binding.Source == Rune::AnimationEventSourceType::StateTime))
					{
						eventLinkedSelection |= binding.SourceState == state.Name;
					}
					else if (binding.Event == selectedEventName &&
						(binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
							binding.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
						binding.TransitionIndex >= 0 &&
						binding.TransitionIndex < static_cast<int>(animation.Transitions.size()))
					{
						const Rune::AnimationTransition& transition =
							animation.Transitions[static_cast<std::size_t>(binding.TransitionIndex)];
						eventLinkedSelection |= transition.FromState == state.Name || transition.ToState == state.Name;
					}
				}
			}
			const ImU32 fill = isCurrent ? IM_COL32(52, 112, 76, 230)
				: selected ? IM_COL32(70, 86, 116, 235)
				: isPrevious ? IM_COL32(78, 66, 42, 235) : IM_COL32(46, 50, 58, 235);
			const ImU32 border = hovered ? IM_COL32(255, 210, 100, 255)
				: selected ? IM_COL32(150, 205, 255, 255)
				: isCurrent ? IM_COL32(120, 235, 150, 255)
				: isPrevious ? IM_COL32(240, 160, 80, 255)
				: searchMatch ? IM_COL32(255, 215, 100, 255)
				: eventLinkedSelection ? IM_COL32(240, 175, 90, 255) : IM_COL32(120, 128, 140, 255);
			draw->AddRectFilled(bounds.first, bounds.second, fill, 4.0f);
			draw->AddRect(bounds.first, bounds.second, border, 4.0f, 0,
				hovered || selected || isCurrent || searchMatch || eventLinkedSelection ? 2.0f : 1.0f);
			if (isCurrent)
			{
				draw->AddCircleFilled(ImVec2(bounds.second.x - 9.0f * zoom, bounds.first.y + 9.0f * zoom),
					3.5f * zoom, IM_COL32(120, 235, 150, 255));
			}
			else if (isPrevious)
			{
				draw->AddCircleFilled(ImVec2(bounds.second.x - 9.0f * zoom, bounds.first.y + 9.0f * zoom),
					3.5f * zoom, IM_COL32(240, 160, 80, 255));
			}
			draw->PushClipRect(bounds.first, bounds.second, true);
			draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * zoom,
				ImVec2(bounds.first.x + 7.0f * zoom, bounds.first.y + 4.0f * zoom),
				IM_COL32(235, 238, 244, 255), state.Name.c_str());
			const int bindings = stateEventCount(state.Name);
			if (bindings > 0)
			{
				const std::string badge = std::to_string(bindings) +
					(bindings == 1 ? " event" : " events");
				draw->AddText(ImGui::GetFont(), std::max(8.0f, ImGui::GetFontSize() * zoom * 0.72f),
					ImVec2(bounds.first.x + 7.0f * zoom, bounds.first.y + 21.0f * zoom),
					IM_COL32(245, 195, 105, 235), badge.c_str());
			}
			draw->PopClipRect();
		}
		if (m_GraphBoxSelecting)
		{
			const ImVec2 boxMin((std::min)(m_GraphBoxStart.x, m_GraphBoxEnd.x),
				(std::min)(m_GraphBoxStart.y, m_GraphBoxEnd.y));
			const ImVec2 boxMax((std::max)(m_GraphBoxStart.x, m_GraphBoxEnd.x),
				(std::max)(m_GraphBoxStart.y, m_GraphBoxEnd.y));
			draw->AddRectFilled(boxMin, boxMax, IM_COL32(90, 150, 230, 45));
			draw->AddRect(boxMin, boxMax, IM_COL32(150, 205, 255, 230));
		}
		if (canvasSize.x > 220.0f && canvasSize.y > 140.0f)
		{
			const ImVec2 mapSize(112.0f, 72.0f);
			const ImVec2 mapMin(canvasMax.x - mapSize.x - 10.0f, canvasMax.y - mapSize.y - 10.0f);
			const ImVec2 mapMax(mapMin.x + mapSize.x, mapMin.y + mapSize.y);
			ImVec2 worldMin(nodeWorldSize.x, nodeWorldSize.y);
			ImVec2 worldMax(0.0f, 0.0f);
			for (int index = 0; index < stateCount; ++index)
			{
				const ImVec2 pos = stateWorldPos(index);
				worldMin.x = (std::min)(worldMin.x, pos.x);
				worldMin.y = (std::min)(worldMin.y, pos.y);
				worldMax.x = (std::max)(worldMax.x, pos.x + nodeWorldSize.x);
				worldMax.y = (std::max)(worldMax.y, pos.y + nodeWorldSize.y);
			}
			if (usesAnyState)
			{
				worldMin.y = (std::min)(worldMin.y, anyWorldY);
				worldMax.y = (std::max)(worldMax.y, anyWorldY + anyWorldSize.y);
			}
			worldMin.x -= 16.0f;
			worldMin.y -= 16.0f;
			worldMax.x += 16.0f;
			worldMax.y += 16.0f;
			const ImVec2 worldSpan((std::max)(worldMax.x - worldMin.x, 1.0f),
				(std::max)(worldMax.y - worldMin.y, 1.0f));
			const float mapScale = (std::min)((mapSize.x - 8.0f) / worldSpan.x,
				(mapSize.y - 8.0f) / worldSpan.y);
			const ImVec2 mapOrigin(mapMin.x + 4.0f + (mapSize.x - 8.0f - worldSpan.x * mapScale) * 0.5f,
				mapMin.y + 4.0f + (mapSize.y - 8.0f - worldSpan.y * mapScale) * 0.5f);
			const auto mapPoint = [&](const ImVec2& world) -> ImVec2
			{
				return ImVec2(mapOrigin.x + (world.x - worldMin.x) * mapScale,
					mapOrigin.y + (world.y - worldMin.y) * mapScale);
			};
			draw->AddRectFilled(mapMin, mapMax, IM_COL32(16, 18, 24, 210), 3.0f);
			draw->AddRect(mapMin, mapMax, IM_COL32(100, 108, 125, 230), 3.0f);
			const ImVec2 viewMinWorld(-m_StateGraphPanX / zoom, -m_StateGraphPanY / zoom);
			const ImVec2 viewMaxWorld(viewMinWorld.x + canvasSize.x / zoom,
				viewMinWorld.y + canvasSize.y / zoom);
			const ImVec2 viewMin = mapPoint(viewMinWorld);
			const ImVec2 viewMax = mapPoint(viewMaxWorld);
			draw->AddRect(viewMin, viewMax, IM_COL32(255, 210, 100, 220), 2.0f);
			for (int index = 0; index < stateCount; ++index)
			{
				const ImVec2 pos = stateWorldPos(index);
				const ImVec2 min = mapPoint(pos);
				const ImVec2 max = mapPoint(ImVec2(pos.x + nodeWorldSize.x, pos.y + nodeWorldSize.y));
				const bool isCurrent = animation.States[static_cast<std::size_t>(index)].Name ==
					animation.CurrentState;
				const ImU32 color = isCurrent ? IM_COL32(120, 235, 150, 240)
					: stateSelected(index) ? IM_COL32(150, 205, 255, 240)
					: IM_COL32(170, 178, 195, 210);
				draw->AddRectFilled(min, max, color, 1.5f);
			}
			draw->AddText(ImVec2(mapMin.x + 5.0f, mapMin.y + 3.0f), IM_COL32(190, 198, 212, 200), "MAP");
		}
		draw->PopClipRect();
		ImGui::EndChild();

		const auto beginEventLink = [&](Rune::AnimationEventSourceType source,
			const std::string& stateName, int transitionIndex)
		{
			m_EventGraphLinkMode = true;
			m_EventGraphLinkSourceValid = true;
			m_EventGraphLinkSourceType = source;
			m_EventGraphLinkSourceState = stateName;
			m_EventGraphLinkSourceTransition = transitionIndex;
			m_EventGraphSelectedSource = true;
			m_EventGraphSelectedSourceType = source;
			m_EventGraphSelectedSourceState = stateName;
			m_EventGraphSelectedSourceTransition = transitionIndex;
			m_EventGraphSelectedEvent = -1;
			m_EventGraphSelectedEdge = -1;
		};
		const auto selectEventByName = [&](const std::string& eventName)
		{
			for (int index = 0; index < static_cast<int>(animation.EventDefinitions.size()); ++index)
			{
				if (animation.EventDefinitions[static_cast<std::size_t>(index)].Name == eventName)
				{
					m_EventGraphSelectedEvent = index;
					m_EventGraphSelectedEdge = -1;
					m_EventGraphSelectedSource = false;
					return;
				}
			}
		};

		if (m_GraphSelectedTransition >= 0 &&
			m_GraphSelectedTransition < static_cast<int>(animation.Transitions.size()))
		{
			Rune::AnimationTransition& transition =
				animation.Transitions[static_cast<std::size_t>(m_GraphSelectedTransition)];
			ImGui::SeparatorText("Selected Transition");
			ImGui::Text("%s -> %s", transition.FromState.empty() ? "Any State" : transition.FromState.c_str(),
				transition.ToState.c_str());
			const std::string conditionText = transitionConditionText(transition);
			if (!conditionText.empty())
				ImGui::TextDisabled("Condition: %s", conditionText.c_str());
			std::vector<std::string> linkedEvents;
			for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
					binding.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
					binding.TransitionIndex == m_GraphSelectedTransition &&
					std::find(linkedEvents.begin(), linkedEvents.end(), binding.Event) == linkedEvents.end())
					linkedEvents.push_back(binding.Event);
			}
			if (linkedEvents.empty())
				ImGui::TextDisabled("No events bound to this transition.");
			else
			{
				ImGui::TextDisabled("Bound events:");
				ImGui::SameLine();
				for (int index = 0; index < static_cast<int>(linkedEvents.size()); ++index)
				{
					ImGui::PushID(index + 4400);
					if (ImGui::SmallButton(linkedEvents[static_cast<std::size_t>(index)].c_str()))
						selectEventByName(linkedEvents[static_cast<std::size_t>(index)]);
					ImGui::PopID();
					if (index + 1 < static_cast<int>(linkedEvents.size()))
						ImGui::SameLine();
				}
			}
			if (ImGui::SmallButton("Link Event (Transition Start)"))
				beginEventLink(Rune::AnimationEventSourceType::TransitionStart, "",
					m_GraphSelectedTransition);
			ImGui::SameLine();
			if (ImGui::SmallButton("Link Event (Transition End)"))
				beginEventLink(Rune::AnimationEventSourceType::TransitionEnd, "",
					m_GraphSelectedTransition);
			if (m_EventGraphLinkMode)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("Pick an Event node in the Event Graph.");
			}
			ImGui::Separator();
			RenderTransitionInlineEditor(animation, m_GraphSelectedTransition, changed);
		}
		else if (m_GraphSelectedState >= 0 && m_GraphSelectedState < stateCount)
		{
			const Rune::AnimationState& state = animation.States[static_cast<std::size_t>(m_GraphSelectedState)];
			ImGui::SeparatorText("Selected State");
			ImGui::Text("%s", state.Name.c_str());
			std::vector<std::string> linkedEvents;
			for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
			{
				if ((binding.Source == Rune::AnimationEventSourceType::StateEnter ||
					binding.Source == Rune::AnimationEventSourceType::StateExit ||
					binding.Source == Rune::AnimationEventSourceType::StateTime) &&
					binding.SourceState == state.Name &&
					std::find(linkedEvents.begin(), linkedEvents.end(), binding.Event) == linkedEvents.end())
					linkedEvents.push_back(binding.Event);
			}
			if (linkedEvents.empty())
				ImGui::TextDisabled("No events bound to this state.");
			else
			{
				ImGui::TextDisabled("Bound events:");
				ImGui::SameLine();
				for (int index = 0; index < static_cast<int>(linkedEvents.size()); ++index)
				{
					ImGui::PushID(index + 4600);
					if (ImGui::SmallButton(linkedEvents[static_cast<std::size_t>(index)].c_str()))
						selectEventByName(linkedEvents[static_cast<std::size_t>(index)]);
					ImGui::PopID();
					if (index + 1 < static_cast<int>(linkedEvents.size()))
						ImGui::SameLine();
				}
			}
			if (ImGui::SmallButton("Link Event (Enter)"))
				beginEventLink(Rune::AnimationEventSourceType::StateEnter, state.Name, -1);
			ImGui::SameLine();
			if (ImGui::SmallButton("Exit"))
				beginEventLink(Rune::AnimationEventSourceType::StateExit, state.Name, -1);
			ImGui::SameLine();
			if (ImGui::SmallButton("Time"))
				beginEventLink(Rune::AnimationEventSourceType::StateTime, state.Name, -1);
			if (m_EventGraphLinkMode)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("Pick an Event node in the Event Graph.");
			}
		}
	}

	void RigEditorLayer::RenderLayerMaskPainter(Rune::AnimationLayer& layer,
		const Rune::SkeletonAsset& skeleton, const Rune::ModelAsset* model, bool& changed)
	{
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (jointCount <= 0)
			return;
		if (layer.BoneMask.size() != static_cast<std::size_t>(jointCount))
			layer.BoneMask.resize(static_cast<std::size_t>(jointCount), 1);
		ImGui::SeparatorText("Bone Mask Painting");
		if (ImGui::SmallButton(m_LayerMaskBrushValue == 1 ? "Paint [on]" : "Paint"))
			m_LayerMaskBrushValue = 1;
		ImGui::SameLine();
		if (ImGui::SmallButton(m_LayerMaskBrushValue == 0 ? "Erase [on]" : "Erase"))
			m_LayerMaskBrushValue = 0;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(90.0f);
		ImGui::DragFloat("Brush", &m_LayerMaskBrushRadius, 0.5f, 6.0f, 48.0f, "%.0f px");
		ImGui::SameLine();
		if (ImGui::SmallButton("Fill All"))
		{
			std::fill(layer.BoneMask.begin(), layer.BoneMask.end(), static_cast<std::uint8_t>(1));
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Invert"))
		{
			for (std::uint8_t& value : layer.BoneMask)
				value = value ? 0 : 1;
			changed = true;
		}
		ImGui::TextDisabled("Left-drag paints; Ctrl/right-drag erases. Painted bones drive only this layer.");

		const ImVec2 canvasSize(ImGui::GetContentRegionAvail().x, 240.0f);
		if (!ImGui::BeginChild("##layerMaskCanvas", canvasSize, true))
		{
			ImGui::EndChild();
			return;
		}
		const ImVec2 drawSize = ImGui::GetContentRegionAvail();
		const ImVec2 drawMin = ImGui::GetCursorScreenPos();
		const ImVec2 drawMax(drawMin.x + drawSize.x, drawMin.y + drawSize.y);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		ImGui::InvisibleButton("##layerMaskSurface", drawSize);
		const bool canvasHovered = ImGui::IsItemHovered();
		const bool canvasActive = ImGui::IsItemActive();
		const ImGuiIO& io = ImGui::GetIO();

		std::vector<glm::mat4> worlds;
		Rune::EvaluateSkeletonJointWorldMatrices(skeleton, nullptr, 0.0f, nullptr, worlds);
		std::vector<ImVec2> jointPoints(static_cast<std::size_t>(jointCount), drawMin);
		float minX = (std::numeric_limits<float>::max)();
		float minY = (std::numeric_limits<float>::max)();
		float maxX = (std::numeric_limits<float>::lowest)();
		float maxY = (std::numeric_limits<float>::lowest)();
		for (int index = 0; index < jointCount; ++index)
		{
			const glm::vec3 position = index < static_cast<int>(worlds.size())
				? glm::vec3(worlds[static_cast<std::size_t>(index)][3]) : glm::vec3(0.0f);
			minX = (std::min)(minX, position.x);
			minY = (std::min)(minY, position.y);
			maxX = (std::max)(maxX, position.x);
			maxY = (std::max)(maxY, position.y);
		}
		const float spanX = (std::max)(maxX - minX, 0.001f);
		const float spanY = (std::max)(maxY - minY, 0.001f);
		const float margin = 28.0f;
		const float scale = (std::min)((drawSize.x - margin * 2.0f) / spanX,
			(std::max)(1.0f, (drawSize.y - margin * 2.0f) / spanY));
		const float offsetX = drawMin.x + margin + (drawSize.x - margin * 2.0f - spanX * scale) * 0.5f;
		const float offsetY = drawMin.y + margin + (drawSize.y - margin * 2.0f - spanY * scale) * 0.5f;
		for (int index = 0; index < jointCount; ++index)
		{
			const glm::vec3 position = index < static_cast<int>(worlds.size())
				? glm::vec3(worlds[static_cast<std::size_t>(index)][3]) : glm::vec3(0.0f);
			jointPoints[static_cast<std::size_t>(index)] = ImVec2(
				offsetX + (position.x - minX) * scale,
				drawMax.y - margin - (position.y - minY) * scale);
		}

		draw->AddRectFilled(drawMin, drawMax, IM_COL32(20, 22, 28, 235), 3.0f);
		draw->AddRect(drawMin, drawMax, IM_COL32(85, 92, 108, 255), 3.0f);
		for (int index = 0; index < jointCount; ++index)
		{
			const int parent = skeleton.joints[static_cast<std::size_t>(index)].parent;
			if (parent < 0 || parent >= jointCount)
				continue;
			const bool childEnabled = layer.BoneMask[static_cast<std::size_t>(index)] != 0;
			draw->AddLine(jointPoints[static_cast<std::size_t>(parent)],
				jointPoints[static_cast<std::size_t>(index)],
				childEnabled ? IM_COL32(110, 190, 230, 190) : IM_COL32(90, 86, 92, 170), 1.8f);
		}
		int hoveredJoint = -1;
		float hoveredDistance = 16.0f;
		if (canvasHovered || canvasActive)
		{
			for (int index = 0; index < jointCount; ++index)
			{
				const ImVec2 delta(io.MousePos.x - jointPoints[static_cast<std::size_t>(index)].x,
					io.MousePos.y - jointPoints[static_cast<std::size_t>(index)].y);
				const float distance = std::sqrt(delta.x * delta.x + delta.y * delta.y);
				if (distance < hoveredDistance)
				{
					hoveredDistance = distance;
					hoveredJoint = index;
				}
			}
		}
		if ((canvasHovered || canvasActive) && (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
			ImGui::IsMouseDown(ImGuiMouseButton_Right)))
		{
			const int brush = (io.KeyCtrl || ImGui::IsMouseDown(ImGuiMouseButton_Right))
				? 0 : m_LayerMaskBrushValue;
			bool painted = false;
			for (int index = 0; index < jointCount; ++index)
			{
				const ImVec2 delta(io.MousePos.x - jointPoints[static_cast<std::size_t>(index)].x,
					io.MousePos.y - jointPoints[static_cast<std::size_t>(index)].y);
				if (delta.x * delta.x + delta.y * delta.y > m_LayerMaskBrushRadius * m_LayerMaskBrushRadius)
					continue;
				if (layer.BoneMask[static_cast<std::size_t>(index)] != brush)
				{
					layer.BoneMask[static_cast<std::size_t>(index)] = brush ? 1 : 0;
					painted = true;
				}
			}
			if (painted)
			{
				if (!m_DragEditActive)
				{
					HistoryPushLastIdle();
					m_DragEditActive = true;
				}
				changed = true;
			}
		}
		for (int index = 0; index < jointCount; ++index)
		{
			const ImVec2 center = jointPoints[static_cast<std::size_t>(index)];
			const bool enabled = layer.BoneMask[static_cast<std::size_t>(index)] != 0;
			const bool hovered = index == hoveredJoint;
			const ImU32 fill = enabled ? IM_COL32(66, 150, 205, 255) : IM_COL32(68, 62, 66, 235);
			const ImU32 border = hovered ? IM_COL32(255, 220, 120, 255)
				: skeleton.joints[static_cast<std::size_t>(index)].control
				? IM_COL32(130, 240, 255, 255) : IM_COL32(160, 175, 195, 255);
			draw->AddCircleFilled(center, 7.0f, fill);
			draw->AddCircle(center, 7.0f, border, 0, hovered ? 2.5f : 1.5f);
			const std::string& name = skeleton.joints[static_cast<std::size_t>(index)].name;
			if (!name.empty())
			{
				draw->AddText(ImGui::GetFont(), 10.0f, ImVec2(center.x + 9.0f, center.y - 6.0f),
					enabled ? IM_COL32(205, 228, 242, 230) : IM_COL32(145, 145, 150, 200), name.c_str());
			}
		}
		if (canvasHovered || canvasActive)
		{
			const ImU32 brushColor = (io.KeyCtrl || ImGui::IsMouseDown(ImGuiMouseButton_Right)) ||
				m_LayerMaskBrushValue == 0 ? IM_COL32(255, 130, 120, 200) : IM_COL32(120, 235, 170, 200);
			draw->AddCircle(io.MousePos, m_LayerMaskBrushRadius, brushColor, 0, 1.5f);
		}
		if (hoveredJoint >= 0)
		{
			const std::string& name = skeleton.joints[static_cast<std::size_t>(hoveredJoint)].name;
			ImGui::SetTooltip("%s  ·  %s", name.c_str(),
				layer.BoneMask[static_cast<std::size_t>(hoveredJoint)] ? "included" : "masked out");
		}
		ImGui::EndChild();
	}

	void RigEditorLayer::RenderTransitionInlineEditor(Rune::AnimationComponent& animation,
		int transitionIndex, bool& changed)
	{
		if (transitionIndex < 0 || transitionIndex >= static_cast<int>(animation.Transitions.size()))
			return;
		Rune::AnimationTransition& transition = animation.Transitions[static_cast<std::size_t>(transitionIndex)];
		ImGui::PushID("inlineTransition");
		ImGui::SeparatorText("Transition Conditions");
		const char* compares[] = { "Greater", "Less", "True", "False", "Trigger" };
		const char* interrupts[] = { "None", "Source", "Destination", "Both" };
		const char* easings[] = { "Linear", "Smooth Step" };
		const auto stateCombo = [&](const char* label, std::string& value, bool allowAny) -> bool
		{
			bool result = false;
			const std::string preview = value.empty() ? (allowAny ? "(Any State)" : "(Select State)") : value;
			if (ImGui::BeginCombo(label, preview.c_str()))
			{
				if (allowAny && ImGui::Selectable("(Any State)", value.empty()))
				{
					value.clear();
					result = true;
				}
				for (const Rune::AnimationState& state : animation.States)
				{
					if (ImGui::Selectable(state.Name.c_str(), value == state.Name))
					{
						value = state.Name;
						result = true;
					}
				}
				ImGui::EndCombo();
			}
			return result;
		};
		const auto parameterCombo = [&](const char* label, std::string& value) -> bool
		{
			bool result = false;
			const char* preview = value.empty() ? "Always" : value.c_str();
			if (ImGui::BeginCombo(label, preview))
			{
				if (ImGui::Selectable("Always", value.empty()))
				{
					value.clear();
					result = true;
				}
				for (const Rune::AnimationParameter& parameter : animation.Parameters)
				{
					if (ImGui::Selectable(parameter.Name.c_str(), value == parameter.Name))
					{
						value = parameter.Name;
						result = true;
					}
				}
				ImGui::EndCombo();
			}
			return result;
		};
		changed |= stateCombo("From State", transition.FromState, true);
		changed |= stateCombo("To State", transition.ToState, false);
		changed |= ImGui::DragFloat("Crossfade", &transition.Duration, 0.01f, 0.0f, 10.0f);
		changed |= ImGui::DragFloat("Transition Offset", &transition.Offset, 0.01f, 0.0f, 100.0f);
		bool useExitTime = transition.ExitTime >= 0.0f;
		if (ImGui::Checkbox("Use Exit Time", &useExitTime))
		{
			transition.ExitTime = useExitTime ? 0.8f : -1.0f;
			changed = true;
		}
		if (useExitTime && ImGui::DragFloat("Exit Time (0-1)", &transition.ExitTime, 0.01f, 0.0f, 1.0f))
			changed = true;
		int interrupt = static_cast<int>(transition.Interrupt);
		if (ImGui::Combo("Interrupt", &interrupt, interrupts, IM_ARRAYSIZE(interrupts)))
		{
			transition.Interrupt = static_cast<Rune::AnimationTransitionInterrupt>(glm::clamp(interrupt, 0, 3));
			changed = true;
		}
		int easing = static_cast<int>(transition.Easing);
		if (ImGui::Combo("Easing", &easing, easings, IM_ARRAYSIZE(easings)))
		{
			transition.Easing = static_cast<Rune::AnimationTransitionEasing>(glm::clamp(easing, 0, 1));
			changed = true;
		}
		if (transition.Conditions.empty())
		{
			ImGui::TextDisabled("Single condition (legacy)");
			changed |= parameterCombo("Parameter", transition.Parameter);
			int compare = static_cast<int>(transition.Compare);
			if (ImGui::Combo("Compare", &compare, compares, IM_ARRAYSIZE(compares)))
			{
				transition.Compare = static_cast<Rune::AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
				changed = true;
			}
			if (transition.Compare != Rune::AnimationTransitionCompare::True &&
				transition.Compare != Rune::AnimationTransitionCompare::False &&
				transition.Compare != Rune::AnimationTransitionCompare::Trigger)
			{
				if (ImGui::DragFloat("Threshold", &transition.Threshold, 0.01f))
					changed = true;
			}
			if (ImGui::SmallButton("Convert To Condition List"))
			{
				Rune::AnimationTransitionCondition condition;
				condition.Parameter = transition.Parameter;
				condition.Compare = transition.Compare;
				condition.Threshold = transition.Threshold;
				transition.Conditions.push_back(std::move(condition));
				transition.Parameter.clear();
				transition.Compare = Rune::AnimationTransitionCompare::True;
				transition.Threshold = 0.0f;
				changed = true;
			}
		}
		else
		{
			changed |= ImGui::Checkbox("All Conditions (AND)", &transition.AllConditions);
			int removeCondition = -1;
			for (int conditionIndex = 0; conditionIndex < static_cast<int>(transition.Conditions.size()); ++conditionIndex)
			{
				Rune::AnimationTransitionCondition& condition =
					transition.Conditions[static_cast<std::size_t>(conditionIndex)];
				ImGui::PushID(conditionIndex + 700);
				changed |= parameterCombo("Condition Parameter", condition.Parameter);
				int compare = static_cast<int>(condition.Compare);
				if (ImGui::Combo("Condition Compare", &compare, compares, IM_ARRAYSIZE(compares)))
				{
					condition.Compare = static_cast<Rune::AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
					changed = true;
				}
				if (condition.Compare == Rune::AnimationTransitionCompare::Greater ||
					condition.Compare == Rune::AnimationTransitionCompare::Less)
				{
					if (ImGui::DragFloat("Condition Threshold", &condition.Threshold, 0.01f))
						changed = true;
				}
				if (ImGui::SmallButton("Remove Condition"))
					removeCondition = conditionIndex;
				ImGui::PopID();
			}
			if (removeCondition >= 0)
			{
				transition.Conditions.erase(transition.Conditions.begin() + removeCondition);
				changed = true;
			}
			if (ImGui::SmallButton("Add Condition"))
			{
				Rune::AnimationTransitionCondition condition;
				if (!animation.Parameters.empty())
					condition.Parameter = animation.Parameters.front().Name;
				transition.Conditions.push_back(std::move(condition));
				changed = true;
			}
		}
		if (ImGui::SmallButton("Remove Transition"))
		{
			HistoryPushCurrent();
			animation.Transitions.erase(animation.Transitions.begin() + transitionIndex);
			std::vector<Rune::AnimationEventBinding> keptBindings;
			for (Rune::AnimationEventBinding binding : animation.EventBindings)
			{
				if (binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
					binding.Source == Rune::AnimationEventSourceType::TransitionEnd)
				{
					if (binding.TransitionIndex == transitionIndex)
						continue;
					if (binding.TransitionIndex > transitionIndex)
						--binding.TransitionIndex;
				}
				keptBindings.push_back(std::move(binding));
			}
			animation.EventBindings = std::move(keptBindings);
			if (m_GraphSelectedTransition == transitionIndex)
				m_GraphSelectedTransition = -1;
			else if (m_GraphSelectedTransition > transitionIndex)
				--m_GraphSelectedTransition;
			changed = true;
			ImGui::PopID();
			return;
		}
		ImGui::PopID();
	}

	void RigEditorLayer::RenderAnimationGraphPanel()
	{
		if (!m_Owner)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		auto* animation = registry.Alive(m_EntityId)
			? registry.TryGet<Rune::AnimationComponent>(m_EntityId)
			: nullptr;
		if (!animation)
		{
			ImGui::TextDisabled("No Animation Component on this entity.");
			if (m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
			{
				if (ImGui::Button("Add Animation Component"))
				{
					HistoryPushCurrent();
					auto& added = registry.Emplace<Rune::AnimationComponent>(m_EntityId);
					added.Playing = false;
				}
			}
			return;
		}

		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("View");
		ImGui::SameLine();
		ImGui::RadioButton("Both##graphView", &m_GraphViewMode, 0);
		ImGui::SameLine();
		ImGui::RadioButton("State##graphView", &m_GraphViewMode, 1);
		ImGui::SameLine();
		ImGui::RadioButton("Event##graphView", &m_GraphViewMode, 2);
		ImGui::SameLine();
		if (m_GraphSelectedState >= 0 &&
			m_GraphSelectedState < static_cast<int>(animation->States.size()))
		{
			ImGui::TextDisabled("State: %s",
				animation->States[static_cast<std::size_t>(m_GraphSelectedState)].Name.c_str());
		}
		else if (m_GraphSelectedTransition >= 0 &&
			m_GraphSelectedTransition < static_cast<int>(animation->Transitions.size()))
		{
			ImGui::TextDisabled("Transition #%d", m_GraphSelectedTransition);
		}
		else
		{
			ImGui::TextDisabled("Shared selection links both graphs.");
		}
		ImGui::Checkbox("Live Debug & Test", &m_GraphShowDebug);
		if (m_GraphShowDebug)
		{
			if (ImGui::BeginChild("##graphDebug", ImVec2(0.0f, 86.0f), true))
			{
				ImGui::TextDisabled("Live: State '%s'  Previous '%s'  Transition %.2f / %.2f s  Active events %d",
					animation->CurrentState.empty() ? "-" : animation->CurrentState.c_str(),
					animation->PreviousState.empty() ? "-" : animation->PreviousState.c_str(),
					animation->TransitionElapsed, animation->TransitionDuration,
					static_cast<int>(animation->ActiveEventRecords.size()));
				if (animation->Parameters.empty())
					ImGui::TextDisabled("No parameters. Add parameters in the Timeline panel's Animation Controller.");
				else
				{
					for (int index = 0; index < static_cast<int>(animation->Parameters.size()); ++index)
					{
						Rune::AnimationParameter& parameter =
							animation->Parameters[static_cast<std::size_t>(index)];
						ImGui::PushID(index + 6500);
						if (parameter.Type == Rune::AnimationParameterType::Float)
						{
							ImGui::SetNextItemWidth(90.0f);
							ImGui::DragFloat("##paramValue", &parameter.Value, 0.05f);
						}
						else if (parameter.Type == Rune::AnimationParameterType::Bool)
						{
							bool value = parameter.Value != 0.0f;
							if (ImGui::Checkbox("##paramValue", &value))
								parameter.Value = value ? 1.0f : 0.0f;
						}
						else
						{
							if (ImGui::SmallButton("Fire"))
								parameter.Value = 1.0f;
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("Fire trigger '%s'", parameter.Name.c_str());
						}
						ImGui::SameLine();
						ImGui::Text("%s", parameter.Name.c_str());
						ImGui::SameLine();
						ImGui::TextDisabled("= %.2f", parameter.Value);
						ImGui::PopID();
					}
				}
				ImGui::Separator();
				const ImVec2 emitAvail = ImGui::GetContentRegionAvail();
				ImGui::SetNextItemWidth((std::min)(160.0f, (std::max)(80.0f, emitAvail.x * 0.35f)));
				ImGui::InputTextWithHint("##emitPayload", "Emit payload override...", m_GraphEmitPayload,
					sizeof(m_GraphEmitPayload));
				ImGui::SameLine();
				if (animation->EventDefinitions.empty())
					ImGui::TextDisabled("No event definitions to emit.");
				else
				{
					ImGui::TextDisabled("Emit:");
					for (int index = 0; index < static_cast<int>(animation->EventDefinitions.size()); ++index)
					{
						Rune::AnimationEventDefinition& definition =
							animation->EventDefinitions[static_cast<std::size_t>(index)];
						ImGui::SameLine();
						ImGui::PushID(index + 6700);
						if (ImGui::SmallButton(definition.Name.c_str()))
							Rune::AnimationEventEmit(*animation, definition.Name, m_GraphEmitPayload);
						if (ImGui::IsItemHovered())
						{
							ImGui::SetTooltip("Emit '%s' (priority %d, default payload '%s')",
								definition.Name.c_str(), definition.Priority,
								definition.DefaultPayload.c_str());
						}
						ImGui::PopID();
					}
				}
			}
			ImGui::EndChild();
		}

		const ImVec2 available = ImGui::GetContentRegionAvail();
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		bool changed = false;
		if (m_GraphViewMode == 0)
		{
			const float stateWidth = (std::max)(240.0f, (available.x - spacing) * 0.42f);
			ImGui::BeginChild("##animationGraphStatePane", ImVec2(stateWidth, available.y), true);
			RenderAnimationStateGraphSection(*animation, changed);
			ImGui::EndChild();
			ImGui::SameLine();
			ImGui::BeginChild("##animationGraphEventPane", ImVec2(0.0f, available.y), true);
			RenderAnimationEventGraphSection(*animation, changed);
			ImGui::EndChild();
		}
		else if (m_GraphViewMode == 1)
		{
			RenderAnimationStateGraphSection(*animation, changed);
		}
		else
		{
			RenderAnimationEventGraphSection(*animation, changed);
		}
		if (changed && !m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
	}

	void RigEditorLayer::RenderAnimationEventGraphSection(Rune::AnimationComponent& animation, bool& changed)
	{
		const float eventPaneHeight = ImGui::GetWindowHeight();
		ImGui::SeparatorText("Event Graph");

		struct SourceNodeLocal
		{
			Rune::AnimationEventSourceType Source = Rune::AnimationEventSourceType::StateEnter;
			std::string State;
			int TransitionIndex = -1;
			std::string Label;
		};
		const auto sourceName = [](Rune::AnimationEventSourceType source) -> const char* {
			switch (source)
			{
			case Rune::AnimationEventSourceType::StateTime: return "State Time";
			case Rune::AnimationEventSourceType::StateEnter: return "State Enter";
			case Rune::AnimationEventSourceType::StateExit: return "State Exit";
			case Rune::AnimationEventSourceType::TransitionStart: return "Transition Start";
			case Rune::AnimationEventSourceType::TransitionEnd: return "Transition End";
			case Rune::AnimationEventSourceType::GraphEnter: return "Graph Enter";
			case Rune::AnimationEventSourceType::GraphExit: return "Graph Exit";
			case Rune::AnimationEventSourceType::Manual: return "Manual";
			}
			return "Event";
		};
		const auto payloadTypeName = [](Rune::AnimationEventPayloadType type) -> const char* {
			switch (type)
			{
			case Rune::AnimationEventPayloadType::String: return "String";
			case Rune::AnimationEventPayloadType::Float: return "Float";
			case Rune::AnimationEventPayloadType::Int: return "Int";
			case Rune::AnimationEventPayloadType::Bool: return "Bool";
			case Rune::AnimationEventPayloadType::Vector2: return "Vector2";
			case Rune::AnimationEventPayloadType::Vector3: return "Vector3";
			}
			return "String";
		};
		const char* compareNames[] = { "Greater", "Less", "True", "False", "Trigger" };
		const auto compareName = [&](Rune::AnimationTransitionCompare compare) -> const char* {
			return compareNames[static_cast<int>(glm::clamp(static_cast<int>(compare), 0, 4))];
		};
		const auto bindingSourceText = [&](const Rune::AnimationEventBinding& binding) -> std::string {
			std::string text = sourceName(binding.Source);
			if ((binding.Source == Rune::AnimationEventSourceType::StateEnter ||
				binding.Source == Rune::AnimationEventSourceType::StateExit ||
				binding.Source == Rune::AnimationEventSourceType::StateTime))
				text += binding.SourceState.empty() ? " [Any State]" : " [" + binding.SourceState + "]";
			else if (binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
				binding.Source == Rune::AnimationEventSourceType::TransitionEnd)
				text += binding.TransitionIndex >= 0 ? " [#" + std::to_string(binding.TransitionIndex) + "]" : " [Any]";
			return text;
		};
		const auto bindingConditionText = [&](const Rune::AnimationEventBinding& binding) -> std::string {
			if (!binding.UseCondition)
				return "Always";
			if (binding.ConditionParameter.empty())
				return "Condition (always)";
			char buffer[160]{};
			std::snprintf(buffer, sizeof(buffer), "%s %s %.3g", binding.ConditionParameter.c_str(),
				compareName(binding.ConditionCompare), binding.ConditionThreshold);
			return buffer;
		};
		const auto bindingEdgeLabel = [&](const Rune::AnimationEventBinding& binding) -> std::string {
			std::string label = bindingConditionText(binding);
			if (binding.Source == Rune::AnimationEventSourceType::StateTime)
			{
				char timeBuffer[48]{};
				std::snprintf(timeBuffer, sizeof(timeBuffer), "t=%.2f  ", binding.Time);
				label = timeBuffer + label;
			}
			if (binding.UsePayloadOverride)
				label += "  payload='" + binding.PayloadOverride + "'";
			return label;
		};

		std::vector<SourceNodeLocal> allSources;
		const auto addSource = [&](Rune::AnimationEventSourceType source, const std::string& state,
			int transitionIndex, const std::string& label) {
			SourceNodeLocal node;
			node.Source = source;
			node.State = state;
			node.TransitionIndex = transitionIndex;
			node.Label = label;
			allSources.push_back(std::move(node));
		};
		addSource(Rune::AnimationEventSourceType::GraphEnter, "", -1, "Graph Enter");
		addSource(Rune::AnimationEventSourceType::GraphExit, "", -1, "Graph Exit");
		addSource(Rune::AnimationEventSourceType::StateEnter, "", -1, "Any State Enter");
		addSource(Rune::AnimationEventSourceType::StateExit, "", -1, "Any State Exit");
		addSource(Rune::AnimationEventSourceType::StateTime, "", -1, "Any State Time");
		for (const Rune::AnimationState& state : animation.States)
		{
			addSource(Rune::AnimationEventSourceType::StateEnter, state.Name, -1, state.Name + " Enter");
			addSource(Rune::AnimationEventSourceType::StateExit, state.Name, -1, state.Name + " Exit");
			addSource(Rune::AnimationEventSourceType::StateTime, state.Name, -1, state.Name + " Time");
		}
		for (int transitionIndex = 0; transitionIndex < static_cast<int>(animation.Transitions.size()); ++transitionIndex)
		{
			const Rune::AnimationTransition& transition =
				animation.Transitions[static_cast<std::size_t>(transitionIndex)];
			addSource(Rune::AnimationEventSourceType::TransitionStart, "", transitionIndex,
				"T#" + std::to_string(transitionIndex) + " " + transition.ToState + " Start");
			addSource(Rune::AnimationEventSourceType::TransitionEnd, "", transitionIndex,
				"T#" + std::to_string(transitionIndex) + " " + transition.ToState + " End");
		}
		addSource(Rune::AnimationEventSourceType::TransitionStart, "", -1, "Any Transition Start");
		addSource(Rune::AnimationEventSourceType::TransitionEnd, "", -1, "Any Transition End");

		const auto sourceEquals = [](const Rune::AnimationEventBinding& binding, const SourceNodeLocal& node) {
			if (binding.Source != node.Source)
				return false;
			if (binding.Source == Rune::AnimationEventSourceType::StateEnter ||
				binding.Source == Rune::AnimationEventSourceType::StateExit ||
				binding.Source == Rune::AnimationEventSourceType::StateTime)
				return binding.SourceState == node.State;
			if (binding.Source == Rune::AnimationEventSourceType::TransitionStart ||
				binding.Source == Rune::AnimationEventSourceType::TransitionEnd)
				return binding.TransitionIndex == node.TransitionIndex;
			return true;
		};
		std::vector<int> visibleSourceIndices;
		for (int index = 0; index < static_cast<int>(allSources.size()); ++index)
		{
			const SourceNodeLocal& node = allSources[static_cast<std::size_t>(index)];
			bool visible = m_EventGraphLinkMode ||
				(node.Source == Rune::AnimationEventSourceType::GraphEnter && node.Label == "Graph Enter") ||
				(node.Source == Rune::AnimationEventSourceType::GraphExit && node.Label == "Graph Exit");
			const bool sourceStateSelection = (node.Source == Rune::AnimationEventSourceType::StateEnter ||
				node.Source == Rune::AnimationEventSourceType::StateExit ||
				node.Source == Rune::AnimationEventSourceType::StateTime) && !node.State.empty() &&
				m_GraphSelectedState >= 0 && m_GraphSelectedState < static_cast<int>(animation.States.size()) &&
				animation.States[static_cast<std::size_t>(m_GraphSelectedState)].Name == node.State;
			const bool sourceTransitionSelection = (node.Source == Rune::AnimationEventSourceType::TransitionStart ||
				node.Source == Rune::AnimationEventSourceType::TransitionEnd) &&
				node.TransitionIndex >= 0 && node.TransitionIndex == m_GraphSelectedTransition;
			const bool linkSourceSelection = m_EventGraphLinkSourceValid &&
				m_EventGraphLinkSourceType == node.Source &&
				m_EventGraphLinkSourceState == node.State &&
				m_EventGraphLinkSourceTransition == node.TransitionIndex;
			visible = visible || sourceStateSelection || sourceTransitionSelection || linkSourceSelection;
			if (!visible)
			{
				for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
				{
					if (sourceEquals(binding, node))
					{
						visible = true;
						break;
					}
				}
			}
			if (visible)
				visibleSourceIndices.push_back(index);
		}

		if (ImGui::SmallButton(m_EventGraphLinkMode ? "Event Link Mode: pick event" : "Link Event Edge"))
		{
			m_EventGraphLinkMode = !m_EventGraphLinkMode;
			m_EventGraphLinkSourceValid = false;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Add Event"))
		{
			HistoryPushCurrent();
			Rune::AnimationEventDefinition definition;
			definition.Name = "Event " + std::to_string(animation.EventDefinitions.size() + 1);
			definition.GraphX = 230.0f;
			definition.GraphY = 20.0f + static_cast<float>(animation.EventDefinitions.size()) * 52.0f;
			animation.EventDefinitions.push_back(std::move(definition));
			m_EventGraphSelectedEvent = static_cast<int>(animation.EventDefinitions.size()) - 1;
			m_EventGraphSelectedEdge = -1;
			m_EventGraphSelectedSource = false;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Reset Event Graph View"))
		{
			animation.EventGraphPanX = 0.0f;
			animation.EventGraphPanY = 0.0f;
			animation.EventGraphZoom = 1.0f;
			changed = true;
		}
		if (m_EventGraphLinkMode)
		{
			ImGui::TextDisabled("%s", m_EventGraphLinkSourceValid
				? ("Pick an event definition node (from " +
					std::string(sourceName(m_EventGraphLinkSourceType)) +
					(m_EventGraphLinkSourceState.empty() ? "" : " [" + m_EventGraphLinkSourceState + "]") +
					(m_EventGraphLinkSourceTransition >= 0
						? " [#" + std::to_string(m_EventGraphLinkSourceTransition) + "]" : "") +
					").").c_str()
				: "Click a source node, then an event node.");
			ImGui::SameLine();
			if (ImGui::SmallButton("Cancel Event Link"))
			{
				m_EventGraphLinkMode = false;
				m_EventGraphLinkSourceValid = false;
			}
		}
		else
		{
			ImGui::TextDisabled("Middle-drag pan, wheel zoom, click/drag event nodes, click edge labels, double-click edge to edit conditions.");
		}
		if (m_EventGraphSelectedEvent >= static_cast<int>(animation.EventDefinitions.size()))
			m_EventGraphSelectedEvent = -1;
		if (m_EventGraphSelectedEdge >= static_cast<int>(animation.EventBindings.size()))
			m_EventGraphSelectedEdge = -1;

		const float zoom = glm::clamp(animation.EventGraphZoom, 0.35f, 2.5f);
		const float canvasHeight = glm::clamp(eventPaneHeight * 0.42f, 170.0f, 320.0f);
		const ImVec2 canvasSize(ImGui::GetContentRegionAvail().x, canvasHeight);
		ImGui::BeginChild("##eventGraphCanvas", canvasSize, true,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 canvasMin = origin;
		const ImVec2 canvasMax(origin.x + canvasSize.x, origin.y + canvasSize.y);
		ImGui::InvisibleButton("##eventGraphBackground", canvasSize);
		const bool canvasActivated = ImGui::IsItemActivated();
		const ImGuiIO& io = ImGui::GetIO();
		const bool canvasHovered = ImGui::IsMouseHoveringRect(canvasMin, canvasMax) &&
			(ImGui::IsWindowHovered() || canvasActivated);
		const ImVec2 pan(animation.EventGraphPanX, animation.EventGraphPanY);
		const auto worldToScreen = [&](const ImVec2& world) {
			return ImVec2(origin.x + pan.x + world.x * zoom, origin.y + pan.y + world.y * zoom);
		};
		const auto screenToWorld = [&](const ImVec2& screen) {
			return ImVec2((screen.x - origin.x - pan.x) / zoom, (screen.y - origin.y - pan.y) / zoom);
		};
		if (canvasHovered && io.MouseWheel != 0.0f)
		{
			const ImVec2 worldBefore = screenToWorld(io.MousePos);
			const float nextZoom = glm::clamp(zoom * (1.0f + io.MouseWheel * 0.12f), 0.35f, 2.5f);
			animation.EventGraphZoom = nextZoom;
			animation.EventGraphPanX = io.MousePos.x - origin.x - worldBefore.x * nextZoom;
			animation.EventGraphPanY = io.MousePos.y - origin.y - worldBefore.y * nextZoom;
			changed = true;
		}
		if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
		{
			animation.EventGraphPanX += io.MouseDelta.x;
			animation.EventGraphPanY += io.MouseDelta.y;
			changed = true;
		}
		const float activeZoom = glm::clamp(animation.EventGraphZoom, 0.35f, 2.5f);
		const auto worldToScreenNow = [&](const ImVec2& world) {
			return ImVec2(origin.x + animation.EventGraphPanX + world.x * activeZoom,
				origin.y + animation.EventGraphPanY + world.y * activeZoom);
		};
		const auto eventWorldPos = [&](int index) {
			const Rune::AnimationEventDefinition& definition =
				animation.EventDefinitions[static_cast<std::size_t>(index)];
			if (definition.GraphX == 0.0f && definition.GraphY == 0.0f)
				return ImVec2(230.0f, 20.0f + static_cast<float>(index) * 52.0f);
			return ImVec2(definition.GraphX, definition.GraphY);
		};
		const ImVec2 eventNodeWorldSize(132.0f, 30.0f);
		const ImVec2 sourceNodeWorldSize(164.0f, 22.0f);
		const auto sourceWorldPos = [&](int visibleIndex) {
			return ImVec2(10.0f, 10.0f + static_cast<float>(visibleIndex) * 28.0f);
		};
		const auto eventRect = [&](int index) {
			const ImVec2 min = worldToScreenNow(eventWorldPos(index));
			return std::pair<ImVec2, ImVec2>(min, ImVec2(min.x + eventNodeWorldSize.x * activeZoom,
				min.y + eventNodeWorldSize.y * activeZoom));
		};
		const auto sourceRect = [&](int visibleIndex) {
			const ImVec2 min = worldToScreenNow(sourceWorldPos(visibleIndex));
			return std::pair<ImVec2, ImVec2>(min, ImVec2(min.x + sourceNodeWorldSize.x * activeZoom,
				min.y + sourceNodeWorldSize.y * activeZoom));
		};
		const auto eventIndexFind = [&](const std::string& name) -> int {
			for (int index = 0; index < static_cast<int>(animation.EventDefinitions.size()); ++index)
			{
				if (animation.EventDefinitions[static_cast<std::size_t>(index)].Name == name)
					return index;
			}
			return -1;
		};
		const auto visibleSourceFind = [&](const Rune::AnimationEventBinding& binding) -> int {
			for (int visibleIndex = 0; visibleIndex < static_cast<int>(visibleSourceIndices.size()); ++visibleIndex)
			{
				const SourceNodeLocal& node =
					allSources[static_cast<std::size_t>(visibleSourceIndices[static_cast<std::size_t>(visibleIndex)])];
				if (sourceEquals(binding, node))
					return visibleIndex;
			}
			return -1;
		};
		const auto pointInRect = [](const ImVec2& point, const ImVec2& min, const ImVec2& max) {
			return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y;
		};
		const auto pointSegmentDistance = [](const ImVec2& point, const ImVec2& start, const ImVec2& end) {
			const float vx = end.x - start.x;
			const float vy = end.y - start.y;
			const float lengthSquared = vx * vx + vy * vy;
			if (lengthSquared < 0.0001f)
				return std::sqrt((point.x - start.x) * (point.x - start.x) +
					(point.y - start.y) * (point.y - start.y));
			const float t = glm::clamp(((point.x - start.x) * vx + (point.y - start.y) * vy) /
				lengthSquared, 0.0f, 1.0f);
			const float dx = point.x - (start.x + vx * t);
			const float dy = point.y - (start.y + vy * t);
			return std::sqrt(dx * dx + dy * dy);
		};
		const auto edgeEndpoints = [&](int bindingIndex, ImVec2& start, ImVec2& end) -> bool {
			const Rune::AnimationEventBinding& binding =
				animation.EventBindings[static_cast<std::size_t>(bindingIndex)];
			const int eventIndex = eventIndexFind(binding.Event);
			const int sourceVisible = visibleSourceFind(binding);
			if (eventIndex < 0 || sourceVisible < 0)
				return false;
			const auto sourceBounds = sourceRect(sourceVisible);
			const auto eventBounds = eventRect(eventIndex);
			start = ImVec2(sourceBounds.second.x, (sourceBounds.first.y + sourceBounds.second.y) * 0.5f);
			end = ImVec2(eventBounds.first.x, (eventBounds.first.y + eventBounds.second.y) * 0.5f);
			return true;
		};

		const auto syncStateGraphSelection = [&](const SourceNodeLocal& node)
		{
			if (node.Source == Rune::AnimationEventSourceType::TransitionStart ||
				node.Source == Rune::AnimationEventSourceType::TransitionEnd)
			{
				m_GraphSelectedStateSet.clear();
				if (node.TransitionIndex >= 0 &&
					node.TransitionIndex < static_cast<int>(animation.Transitions.size()))
				{
					m_GraphSelectedTransition = node.TransitionIndex;
					const Rune::AnimationTransition& transition =
						animation.Transitions[static_cast<std::size_t>(node.TransitionIndex)];
					m_GraphSelectedState = -1;
					for (int index = 0; index < static_cast<int>(animation.States.size()); ++index)
					{
						if (!transition.FromState.empty() &&
							animation.States[static_cast<std::size_t>(index)].Name == transition.FromState)
						{
							m_GraphSelectedState = index;
							break;
						}
					}
				}
			}
			else if ((node.Source == Rune::AnimationEventSourceType::StateEnter ||
				node.Source == Rune::AnimationEventSourceType::StateExit ||
				node.Source == Rune::AnimationEventSourceType::StateTime) && !node.State.empty())
			{
				for (int index = 0; index < static_cast<int>(animation.States.size()); ++index)
				{
					if (animation.States[static_cast<std::size_t>(index)].Name == node.State)
					{
						m_GraphSelectedState = index;
						m_GraphSelectedStateSet = { index };
						m_GraphSelectedTransition = -1;
						break;
					}
				}
			}
		};
		bool requestEdgePopup = false;
		if (canvasHovered && (canvasActivated || ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
		{
			int hitEvent = -1;
			for (int index = static_cast<int>(animation.EventDefinitions.size()) - 1; index >= 0; --index)
			{
				const auto bounds = eventRect(index);
				if (pointInRect(io.MousePos, bounds.first, bounds.second))
				{
					hitEvent = index;
					break;
				}
			}
			int hitSource = -1;
			for (int visibleIndex = static_cast<int>(visibleSourceIndices.size()) - 1; visibleIndex >= 0; --visibleIndex)
			{
				const auto bounds = sourceRect(visibleIndex);
				if (pointInRect(io.MousePos, bounds.first, bounds.second))
				{
					hitSource = visibleIndex;
					break;
				}
			}
			int hitEdge = -1;
			if (hitEvent < 0 && hitSource < 0)
			{
				float bestDistance = 9.0f;
				for (int bindingIndex = 0; bindingIndex < static_cast<int>(animation.EventBindings.size()); ++bindingIndex)
				{
					ImVec2 start;
					ImVec2 end;
					if (!edgeEndpoints(bindingIndex, start, end))
						continue;
					float distance = pointSegmentDistance(io.MousePos, start, end);
					const std::string label = bindingEdgeLabel(
						animation.EventBindings[static_cast<std::size_t>(bindingIndex)]);
					const ImVec2 labelPos((start.x + end.x) * 0.5f + 4.0f, (start.y + end.y) * 0.5f - 14.0f);
					const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str(), nullptr, false, 0.0f);
					if (pointInRect(io.MousePos, ImVec2(labelPos.x - 3.0f, labelPos.y - 2.0f),
						ImVec2(labelPos.x + labelSize.x + 3.0f, labelPos.y + labelSize.y + 2.0f)))
						distance = 0.0f;
					if (distance < bestDistance)
					{
						bestDistance = distance;
						hitEdge = bindingIndex;
					}
				}
			}
			if (m_EventGraphLinkMode && hitSource >= 0)
			{
				const SourceNodeLocal& node =
					allSources[static_cast<std::size_t>(visibleSourceIndices[static_cast<std::size_t>(hitSource)])];
				m_EventGraphLinkSourceValid = true;
				m_EventGraphLinkSourceType = node.Source;
				m_EventGraphLinkSourceState = node.State;
				m_EventGraphLinkSourceTransition = node.TransitionIndex;
				m_EventGraphSelectedSource = true;
				m_EventGraphSelectedSourceType = node.Source;
				m_EventGraphSelectedSourceState = node.State;
				m_EventGraphSelectedSourceTransition = node.TransitionIndex;
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedEdge = -1;
				syncStateGraphSelection(node);
			}
			else if (m_EventGraphLinkMode && hitEvent >= 0 && m_EventGraphLinkSourceValid)
			{
				HistoryPushCurrent();
				Rune::AnimationEventBinding binding;
				binding.Source = m_EventGraphLinkSourceType;
				binding.SourceState = m_EventGraphLinkSourceState;
				binding.TransitionIndex = m_EventGraphLinkSourceTransition;
				binding.Event = animation.EventDefinitions[static_cast<std::size_t>(hitEvent)].Name;
				animation.EventBindings.push_back(binding);
				m_EventGraphSelectedEdge = static_cast<int>(animation.EventBindings.size()) - 1;
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedSource = false;
				m_EventGraphLinkMode = false;
				m_EventGraphLinkSourceValid = false;
				changed = true;
			}
			else if (hitEvent >= 0)
			{
				m_EventGraphSelectedEvent = hitEvent;
				m_EventGraphSelectedEdge = -1;
				m_EventGraphSelectedSource = false;
				m_EventGraphDragEvent = hitEvent;
			}
			else if (hitSource >= 0)
			{
				const SourceNodeLocal& node =
					allSources[static_cast<std::size_t>(visibleSourceIndices[static_cast<std::size_t>(hitSource)])];
				m_EventGraphSelectedSource = true;
				m_EventGraphSelectedSourceType = node.Source;
				m_EventGraphSelectedSourceState = node.State;
				m_EventGraphSelectedSourceTransition = node.TransitionIndex;
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedEdge = -1;
				syncStateGraphSelection(node);
			}
			else if (hitEdge >= 0)
			{
				m_EventGraphSelectedEdge = hitEdge;
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedSource = false;
				if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
					requestEdgePopup = true;
			}
			else
			{
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedEdge = -1;
				m_EventGraphSelectedSource = false;
			}
		}
		if (m_EventGraphDragEvent >= 0)
		{
			if (m_EventGraphDragEvent < static_cast<int>(animation.EventDefinitions.size()) &&
				ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				Rune::AnimationEventDefinition& definition =
					animation.EventDefinitions[static_cast<std::size_t>(m_EventGraphDragEvent)];
				const bool unset = definition.GraphX == 0.0f && definition.GraphY == 0.0f;
				if (unset)
				{
					const ImVec2 position = eventWorldPos(m_EventGraphDragEvent);
					definition.GraphX = position.x;
					definition.GraphY = position.y;
				}
				if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
					(io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
				{
					definition.GraphX += io.MouseDelta.x / activeZoom;
					definition.GraphY += io.MouseDelta.y / activeZoom;
					changed = true;
				}
			}
			else
				m_EventGraphDragEvent = -1;
		}
		else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			m_EventGraphDragEvent = -1;
		}

		// Canvas grid.
		draw->PushClipRect(canvasMin, canvasMax, true);
		const float gridStep = 32.0f * activeZoom;
		const float firstGridX = canvasMin.x + std::fmod(animation.EventGraphPanX, gridStep);
		const float firstGridY = canvasMin.y + std::fmod(animation.EventGraphPanY, gridStep);
		for (float x = firstGridX; x < canvasMax.x; x += gridStep)
			draw->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMax.y), IM_COL32(255, 255, 255, 14));
		for (float y = firstGridY; y < canvasMax.y; y += gridStep)
			draw->AddLine(ImVec2(canvasMin.x, y), ImVec2(canvasMax.x, y), IM_COL32(255, 255, 255, 14));
		const float nodeFontSize = glm::clamp(12.0f * activeZoom, 8.0f, 20.0f);
		const float smallFontSize = glm::clamp(10.0f * activeZoom, 7.0f, 16.0f);
		std::vector<std::string> recentDispatchedEvents;
		for (auto it = animation.EventTrace.rbegin();
			it != animation.EventTrace.rend() && recentDispatchedEvents.size() < 6; ++it)
		{
			if (std::find(recentDispatchedEvents.begin(), recentDispatchedEvents.end(), it->Name) ==
				recentDispatchedEvents.end())
				recentDispatchedEvents.push_back(it->Name);
		}
		const auto eventRecentlyDispatched = [&](const std::string& name)
		{
			return std::find(recentDispatchedEvents.begin(), recentDispatchedEvents.end(), name) !=
				recentDispatchedEvents.end();
		};
		// Edges first so nodes stay on top.
		for (int bindingIndex = 0; bindingIndex < static_cast<int>(animation.EventBindings.size()); ++bindingIndex)
		{
			const Rune::AnimationEventBinding& binding =
				animation.EventBindings[static_cast<std::size_t>(bindingIndex)];
			ImVec2 start;
			ImVec2 end;
			if (!edgeEndpoints(bindingIndex, start, end))
				continue;
			const bool selected = bindingIndex == m_EventGraphSelectedEdge;
			const bool pulseEdge = binding.Enabled && eventRecentlyDispatched(binding.Event);
			const ImU32 color = !binding.Enabled ? IM_COL32(115, 120, 130, 150)
				: pulseEdge ? IM_COL32(255, 220, 120, 255)
				: selected ? IM_COL32(255, 210, 100, 255)
				: binding.UseCondition ? IM_COL32(150, 190, 255, 220) : IM_COL32(120, 205, 160, 210);
			draw->AddLine(start, end, color, pulseEdge ? 2.8f : selected ? 3.0f : 1.6f);
			const float dx = end.x - start.x;
			const float dy = end.y - start.y;
			const float length = std::sqrt(dx * dx + dy * dy);
			if (length > 1.0f)
			{
				const ImVec2 unit(dx / length, dy / length);
				const ImVec2 perpendicular(-unit.y, unit.x);
				draw->AddTriangleFilled(end,
					ImVec2(end.x - unit.x * 9.0f + perpendicular.x * 4.0f, end.y - unit.y * 9.0f + perpendicular.y * 4.0f),
					ImVec2(end.x - unit.x * 9.0f - perpendicular.x * 4.0f, end.y - unit.y * 9.0f - perpendicular.y * 4.0f),
					color);
			}
			const std::string label = bindingEdgeLabel(binding);
			const ImVec2 labelPos((start.x + end.x) * 0.5f + 4.0f, (start.y + end.y) * 0.5f - 14.0f);
			const ImVec2 textSize = ImGui::CalcTextSize(label.c_str(), nullptr, false, 0.0f);
			draw->AddRectFilled(ImVec2(labelPos.x - 3.0f, labelPos.y - 2.0f),
				ImVec2(labelPos.x + textSize.x + 3.0f, labelPos.y + textSize.y + 2.0f),
				IM_COL32(24, 26, 32, selected ? 235 : 190), 3.0f);
			draw->AddText(labelPos, selected ? IM_COL32(255, 225, 150, 255) : color, label.c_str());
		}
		// Event nodes.
		for (int index = 0; index < static_cast<int>(animation.EventDefinitions.size()); ++index)
		{
			const Rune::AnimationEventDefinition& definition =
				animation.EventDefinitions[static_cast<std::size_t>(index)];
			const auto bounds = eventRect(index);
			const bool selected = index == m_EventGraphSelectedEvent;
			const bool hovered = canvasHovered && pointInRect(io.MousePos, bounds.first, bounds.second);
			const bool pulseEvent = definition.Enabled && eventRecentlyDispatched(definition.Name);
			const ImU32 fill = !definition.Enabled ? IM_COL32(52, 52, 58, 220)
				: pulseEvent ? IM_COL32(74, 68, 34, 245)
				: selected ? IM_COL32(64, 86, 124, 240) : IM_COL32(40, 54, 78, 235);
			const ImU32 border = hovered ? IM_COL32(255, 210, 100, 255)
				: pulseEvent ? IM_COL32(255, 220, 120, 255)
				: selected ? IM_COL32(120, 190, 255, 255) : IM_COL32(110, 140, 185, 255);
			draw->AddRectFilled(bounds.first, bounds.second, fill, 4.0f);
			draw->AddRect(bounds.first, bounds.second, border, 4.0f, 0,
				pulseEvent || selected || hovered ? 2.4f : 1.0f);
			std::string title = definition.Name.empty() ? "(unnamed event)" : definition.Name;
			std::string subtitle = std::string(payloadTypeName(definition.PayloadType)) +
				"  P" + std::to_string(definition.Priority) +
				(definition.DefaultPayload.empty() ? "" : "  '" + definition.DefaultPayload + "'");
			if (pulseEvent)
				subtitle += "  LIVE";
			draw->PushClipRect(bounds.first, bounds.second, true);
			draw->AddText(ImGui::GetFont(), nodeFontSize,
				ImVec2(bounds.first.x + 7.0f * activeZoom, bounds.first.y + 2.0f * activeZoom),
				IM_COL32(235, 240, 248, 255), title.c_str());
			draw->AddText(ImGui::GetFont(), smallFontSize,
				ImVec2(bounds.first.x + 7.0f * activeZoom, bounds.first.y + 17.0f * activeZoom),
				IM_COL32(170, 190, 215, 230), subtitle.c_str());
			draw->PopClipRect();
		}
		// Source nodes.
		for (int visibleIndex = 0; visibleIndex < static_cast<int>(visibleSourceIndices.size()); ++visibleIndex)
		{
			const SourceNodeLocal& node =
				allSources[static_cast<std::size_t>(visibleSourceIndices[static_cast<std::size_t>(visibleIndex)])];
			const auto bounds = sourceRect(visibleIndex);
			const bool selectedSource = m_EventGraphSelectedSource &&
				m_EventGraphSelectedSourceType == node.Source &&
				m_EventGraphSelectedSourceState == node.State &&
				m_EventGraphSelectedSourceTransition == node.TransitionIndex;
			const bool selectedAsLink = m_EventGraphLinkSourceValid &&
				m_EventGraphLinkSourceType == node.Source &&
				m_EventGraphLinkSourceState == node.State &&
				m_EventGraphLinkSourceTransition == node.TransitionIndex;
			const bool hovered = canvasHovered && pointInRect(io.MousePos, bounds.first, bounds.second);
			const ImU32 fill = selectedAsLink ? IM_COL32(104, 88, 42, 240)
				: selectedSource ? IM_COL32(70, 86, 116, 235) : IM_COL32(44, 48, 56, 235);
			const ImU32 border = hovered ? IM_COL32(255, 210, 100, 255)
				: selectedAsLink ? IM_COL32(255, 200, 90, 255) : IM_COL32(105, 112, 125, 255);
			draw->AddRectFilled(bounds.first, bounds.second, fill, 3.0f);
			draw->AddRect(bounds.first, bounds.second, border, 3.0f, 0, selectedAsLink || hovered ? 2.0f : 1.0f);
			draw->PushClipRect(bounds.first, bounds.second, true);
			draw->AddText(ImGui::GetFont(), smallFontSize,
				ImVec2(bounds.first.x + 5.0f * activeZoom, bounds.first.y + 3.0f * activeZoom),
				IM_COL32(220, 228, 238, 245), node.Label.c_str());
			draw->PopClipRect();
		}
		draw->PopClipRect();
		ImGui::EndChild();

		if (m_EventGraphLinkSourceValid && !m_EventGraphLinkMode)
			m_EventGraphLinkSourceValid = false;
		if (m_EventGraphSelectedEdge >= 0 && m_EventGraphSelectedEdge < static_cast<int>(animation.EventBindings.size()))
		{
			Rune::AnimationEventBinding& binding =
				animation.EventBindings[static_cast<std::size_t>(m_EventGraphSelectedEdge)];
			ImGui::SeparatorText("Selected Event Edge");
			if (ImGui::Checkbox("Enabled##eventEdge", &binding.Enabled))
				changed = true;
			ImGui::SameLine();
			ImGui::TextDisabled("%s -> %s", bindingSourceText(binding).c_str(), binding.Event.c_str());
			ImGui::TextDisabled("Condition: %s", bindingConditionText(binding).c_str());
			if (binding.Source == Rune::AnimationEventSourceType::StateTime)
			{
				if (ImGui::DragFloat("Time (seconds)", &binding.Time, 0.01f, 0.0f, 100000.0f))
					changed = true;
			}
			if (ImGui::SmallButton("Edit Condition / Payload..."))
				requestEdgePopup = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove Edge"))
			{
				HistoryPushCurrent();
				animation.EventBindings.erase(animation.EventBindings.begin() + m_EventGraphSelectedEdge);
				m_EventGraphSelectedEdge = -1;
				requestEdgePopup = false;
				changed = true;
			}
		}
		if (m_EventGraphSelectedEvent >= 0 &&
			m_EventGraphSelectedEvent < static_cast<int>(animation.EventDefinitions.size()))
		{
			Rune::AnimationEventDefinition& definition =
				animation.EventDefinitions[static_cast<std::size_t>(m_EventGraphSelectedEvent)];
			ImGui::SeparatorText("Selected Event Definition");
			char nameBuffer[128]{};
			std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", definition.Name.c_str());
			const std::string previousName = definition.Name;
			if (ImGui::InputText("Event Name", nameBuffer, sizeof(nameBuffer)))
			{
				definition.Name = nameBuffer;
				for (Rune::AnimationEventBinding& binding : animation.EventBindings)
				{
					if (binding.Event == previousName)
						binding.Event = definition.Name;
				}
				for (Rune::AnimationState& state : animation.States)
				{
					for (Rune::AnimationStateEvent& event : state.Events)
					{
						if (event.Name == previousName)
							event.Name = definition.Name;
					}
				}
				changed = true;
			}
			const char* payloadTypes[] = { "String", "Float", "Int", "Bool", "Vector2", "Vector3" };
			int payloadType = static_cast<int>(definition.PayloadType);
			if (ImGui::Combo("Payload Type", &payloadType, payloadTypes, IM_ARRAYSIZE(payloadTypes)))
			{
				definition.PayloadType = static_cast<Rune::AnimationEventPayloadType>(glm::clamp(payloadType, 0, 5));
				changed = true;
			}
			char defaultPayload[160]{};
			std::snprintf(defaultPayload, sizeof(defaultPayload), "%s", definition.DefaultPayload.c_str());
			if (ImGui::InputText("Default Payload", defaultPayload, sizeof(defaultPayload)))
			{
				definition.DefaultPayload = defaultPayload;
				changed = true;
			}
			char description[256]{};
			std::snprintf(description, sizeof(description), "%s", definition.Description.c_str());
			if (ImGui::InputText("Description", description, sizeof(description)))
			{
				definition.Description = description;
				changed = true;
			}
			if (ImGui::DragInt("Priority", &definition.Priority, 0.1f, -100, 100))
				changed = true;
			if (ImGui::Checkbox("Definition Enabled", &definition.Enabled))
				changed = true;
			if (ImGui::SmallButton("Delete Event Definition"))
			{
				HistoryPushCurrent();
				const std::string deletedName = definition.Name;
				animation.EventBindings.erase(std::remove_if(animation.EventBindings.begin(),
					animation.EventBindings.end(),
					[&](const Rune::AnimationEventBinding& binding) { return binding.Event == deletedName; }),
					animation.EventBindings.end());
				animation.EventDefinitions.erase(animation.EventDefinitions.begin() + m_EventGraphSelectedEvent);
				m_EventGraphSelectedEvent = -1;
				m_EventGraphSelectedEdge = -1;
				requestEdgePopup = false;
				changed = true;
			}
		}
		if (m_EventGraphSelectedSource)
		{
			ImGui::SeparatorText("Selected Event Source");
			ImGui::TextDisabled("%s", sourceName(m_EventGraphSelectedSourceType));
			if (ImGui::SmallButton("Delete Source Bindings"))
			{
				HistoryPushCurrent();
				animation.EventBindings.erase(std::remove_if(animation.EventBindings.begin(),
					animation.EventBindings.end(),
					[&](const Rune::AnimationEventBinding& binding) {
						return binding.Source == m_EventGraphSelectedSourceType &&
							binding.SourceState == m_EventGraphSelectedSourceState &&
							binding.TransitionIndex == m_EventGraphSelectedSourceTransition;
					}),
					animation.EventBindings.end());
				m_EventGraphSelectedSource = false;
				m_EventGraphSelectedEdge = -1;
				requestEdgePopup = false;
				changed = true;
			}
		}

		const auto renderEdgeConditionEditor = [&](Rune::AnimationEventBinding& binding) {
			if (ImGui::Checkbox("Use Condition", &binding.UseCondition))
				changed = true;
			ImGui::BeginDisabled(!binding.UseCondition);
			if (ImGui::BeginCombo("Condition Parameter", binding.ConditionParameter.empty()
				? "(none)" : binding.ConditionParameter.c_str()))
			{
				if (ImGui::Selectable("(none)", binding.ConditionParameter.empty()))
				{
					binding.ConditionParameter.clear();
					changed = true;
				}
				for (const Rune::AnimationParameter& parameter : animation.Parameters)
				{
					if (ImGui::Selectable(parameter.Name.c_str(), binding.ConditionParameter == parameter.Name))
					{
						binding.ConditionParameter = parameter.Name;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			int compare = static_cast<int>(binding.ConditionCompare);
			if (ImGui::Combo("Condition Compare", &compare, compareNames, IM_ARRAYSIZE(compareNames)))
			{
				binding.ConditionCompare = static_cast<Rune::AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
				changed = true;
			}
			if (ImGui::DragFloat("Condition Threshold", &binding.ConditionThreshold, 0.01f))
				changed = true;
			ImGui::EndDisabled();
			if (binding.Source == Rune::AnimationEventSourceType::StateTime &&
				ImGui::DragFloat("Binding Time (seconds)", &binding.Time, 0.01f, 0.0f, 100000.0f))
				changed = true;
			if (ImGui::Checkbox("Use Payload Override", &binding.UsePayloadOverride))
				changed = true;
			ImGui::BeginDisabled(!binding.UsePayloadOverride);
			char payloadBuffer[160]{};
			std::snprintf(payloadBuffer, sizeof(payloadBuffer), "%s", binding.PayloadOverride.c_str());
			if (ImGui::InputText("Payload Override", payloadBuffer, sizeof(payloadBuffer)))
			{
				binding.PayloadOverride = payloadBuffer;
				changed = true;
			}
			ImGui::EndDisabled();
			if (ImGui::Checkbox("Edge Enabled", &binding.Enabled))
				changed = true;
		};
		if (requestEdgePopup && m_EventGraphSelectedEdge >= 0 &&
			m_EventGraphSelectedEdge < static_cast<int>(animation.EventBindings.size()))
			ImGui::OpenPopup("Event Edge Conditions##eventGraphEdgePopup");
		if (ImGui::BeginPopup("Event Edge Conditions##eventGraphEdgePopup"))
		{
			if (m_EventGraphSelectedEdge >= 0 &&
				m_EventGraphSelectedEdge < static_cast<int>(animation.EventBindings.size()))
			{
				Rune::AnimationEventBinding& binding =
					animation.EventBindings[static_cast<std::size_t>(m_EventGraphSelectedEdge)];
				ImGui::TextDisabled("%s -> %s", bindingSourceText(binding).c_str(), binding.Event.c_str());
				renderEdgeConditionEditor(binding);
				if (ImGui::SmallButton("Close Edge Editor"))
					ImGui::CloseCurrentPopup();
			}
			else
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}

		// Event markers summary (state-time events and time-based edges).
		ImGui::SeparatorText("Event Markers");
		bool markerFound = false;
		for (const Rune::AnimationState& state : animation.States)
		{
			for (const Rune::AnimationStateEvent& event : state.Events)
			{
				if (!event.Enabled)
					continue;
				markerFound = true;
				ImGui::TextDisabled("%s @ %.2fs  %s%s", state.Name.c_str(), event.Time, event.Name.c_str(),
					event.Payload.empty() ? "" : ("  '" + event.Payload + "'").c_str());
			}
		}
		for (const Rune::AnimationEventBinding& binding : animation.EventBindings)
		{
			if (binding.Source != Rune::AnimationEventSourceType::StateTime || !binding.Enabled)
				continue;
			markerFound = true;
			ImGui::TextDisabled("%s @ %.2fs -> %s", bindingSourceText(binding).c_str(), binding.Time,
				binding.Event.c_str());
		}
		if (!markerFound)
			ImGui::TextDisabled("No enabled state-time events.");

		// Event graph validation.
		std::vector<std::string> eventIssues;
		Rune::AnimationEventGraphValidate(animation, eventIssues);
		if (eventIssues.empty())
			ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.55f, 1.0f), "Event graph valid.");
		else
		{
			ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Event graph issues (%d):",
				static_cast<int>(eventIssues.size()));
			for (const std::string& issue : eventIssues)
				ImGui::TextWrapped("- %s", issue.c_str());
		}

		// Runtime event trace / consume debugging.
		ImGui::SeparatorText("Event Trace");
		ImGui::TextDisabled("Active queue: %d (highest priority consumed first; stable by emission order)",
			static_cast<int>(animation.ActiveEventRecords.size()));
		if (animation.EventTrace.empty())
			ImGui::TextDisabled("No events dispatched yet.");
		else
		{
			if (ImGui::BeginChild("##eventTraceList", ImVec2(0.0f, 96.0f), true))
			{
				const int total = static_cast<int>(animation.EventTrace.size());
				for (int index = total - 1; index >= (std::max)(0, total - 10); --index)
				{
					const Rune::AnimationEventRecord& record =
						animation.EventTrace[static_cast<std::size_t>(index)];
					ImGui::TextDisabled("#%d %s  [%s]  p=%d  %s  %s%s", record.Sequence, record.Name.c_str(),
						sourceName(record.Source), record.Priority, record.SourceLabel.c_str(),
						record.Consumed ? "consumed" : "pending",
						record.Payload.empty() ? "" : ("  '" + record.Payload + "'").c_str());
				}
			}
			ImGui::EndChild();
			if (ImGui::SmallButton("Clear Event Trace"))
				animation.EventTrace.clear();
		}
	}

	void RigEditorLayer::RenderAnimationControllerSection(const Rune::ModelAsset* model)
	{
		if (!m_Owner)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
		ImGui::SeparatorText("Animation Controller");
		if (!animation)
		{
			if (ImGui::Button("Add Animation Component"))
			{
				HistoryPushCurrent();
				animation = &registry.Emplace<Rune::AnimationComponent>(m_EntityId);
				animation->Playing = false;
			}
			return;
		}
		if (!ImGui::CollapsingHeader("Animation Controller##animController", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		const std::vector<Rune::AssetId> clips = model ? model->animationIds : std::vector<Rune::AssetId>{};
		const auto clipLabel = [&](Rune::AssetId id) -> std::string {
			if (id == Rune::INVALID_ASSET_ID)
				return "Model Primary";
			const Rune::AnimationAsset* clip = assets.AnimationTryGet(id);
			return clip ? clip->name : "Clip " + std::to_string(id);
		};
		const auto clipCombo = [&](const char* label, Rune::AssetId& id, bool allowNone) {
			bool changed = false;
			ImGui::PushID(label);
			if (ImGui::BeginCombo(label, clipLabel(id).c_str()))
			{
				if (allowNone && ImGui::Selectable("None", id == Rune::INVALID_ASSET_ID))
				{
					id = Rune::INVALID_ASSET_ID;
					changed = true;
				}
				else if (!allowNone && ImGui::Selectable("Model Primary", id == Rune::INVALID_ASSET_ID))
				{
					id = Rune::INVALID_ASSET_ID;
					changed = true;
				}
				for (const Rune::AssetId clipId : clips)
				{
					const std::string item = clipLabel(clipId) + "##" + std::to_string(clipId);
					if (ImGui::Selectable(item.c_str(), id == clipId))
					{
						id = clipId;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return changed;
		};

		bool changed = false;
		changed |= ImGui::Checkbox("Playing##anim", &animation->Playing);
		changed |= ImGui::DragFloat("Time##anim", &animation->Time, 0.01f);
		changed |= ImGui::DragFloat("Speed##anim", &animation->Speed, 0.01f, -10.0f, 10.0f);
		changed |= ImGui::Checkbox("Loop##anim", &animation->Loop);
		if (ImGui::BeginCombo("Direct Clip", clipLabel(animation->Animation).c_str()))
		{
			if (ImGui::Selectable("Model Primary", animation->Animation == Rune::INVALID_ASSET_ID))
			{
				animation->Animation = Rune::INVALID_ASSET_ID;
				changed = true;
			}
			for (const Rune::AssetId clipId : clips)
			{
				const std::string item = clipLabel(clipId) + "##direct" + std::to_string(clipId);
				if (ImGui::Selectable(item.c_str(), animation->Animation == clipId))
				{
					animation->Animation = clipId;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}

		if (ImGui::CollapsingHeader("Retarget Animation (Humanoid)##retargetAnimHeader"))
		{
			ImGui::PushID("retargetAnimation");
			Rune::AssetId targetModelId = Rune::INVALID_ASSET_ID;
			if (const auto* mesh = registry.TryGet<Rune::MeshComponent>(m_EntityId))
				targetModelId = mesh->Model;
			const Rune::SkeletonAsset* targetSkeleton = SkeletonGet();
			const std::vector<std::pair<Rune::AssetId, std::string>> modelEntries = assets.ModelEntriesGet();

			if (m_RetargetSourceModel == Rune::INVALID_ASSET_ID ||
				!assets.ModelTryGet(m_RetargetSourceModel))
			{
				m_RetargetSourceModel = Rune::INVALID_ASSET_ID;
				m_RetargetSourceSkeletonSlot = 0;
				m_RetargetSourceClip = Rune::INVALID_ASSET_ID;
				for (const auto& entry : modelEntries)
				{
					const Rune::ModelAsset* candidate = assets.ModelTryGet(entry.first);
					if (entry.first != targetModelId && candidate &&
						!candidate->animationIds.empty() && !candidate->skeletonIds.empty())
					{
						m_RetargetSourceModel = entry.first;
						break;
					}
				}
				if (m_RetargetSourceModel == Rune::INVALID_ASSET_ID)
				{
					for (const auto& entry : modelEntries)
					{
						const Rune::ModelAsset* candidate = assets.ModelTryGet(entry.first);
						if (candidate && !candidate->animationIds.empty() && !candidate->skeletonIds.empty())
						{
							m_RetargetSourceModel = entry.first;
							break;
						}
					}
				}
				if (m_RetargetSourceModel == Rune::INVALID_ASSET_ID && !modelEntries.empty())
					m_RetargetSourceModel = modelEntries.front().first;
			}
			const Rune::ModelAsset* sourceModel = assets.ModelTryGet(m_RetargetSourceModel);
			const std::string sourceModelLabel = sourceModel ? sourceModel->name : "Select source model";
			if (ImGui::BeginCombo("Source Model", sourceModelLabel.c_str()))
			{
				if (modelEntries.empty())
					ImGui::TextDisabled("No ready models loaded.");
				for (const auto& entry : modelEntries)
				{
					const std::string label = entry.second + "##retargetSource" + std::to_string(entry.first);
					if (ImGui::Selectable(label.c_str(), entry.first == m_RetargetSourceModel))
					{
						m_RetargetSourceModel = entry.first;
						m_RetargetSourceSkeletonSlot = 0;
						m_RetargetSourceClip = Rune::INVALID_ASSET_ID;
						m_RetargetReport.clear();
					}
				}
				ImGui::EndCombo();
			}
			if (sourceModel)
			{
				if (m_RetargetSourceSkeletonSlot < 0 ||
					m_RetargetSourceSkeletonSlot >= static_cast<int>(sourceModel->skeletonIds.size()))
					m_RetargetSourceSkeletonSlot = 0;
			}
			if (sourceModel && sourceModel->skeletonIds.size() > 1)
			{
				const Rune::SkeletonAsset* slotSkeleton = m_RetargetSourceSkeletonSlot >= 0 &&
					m_RetargetSourceSkeletonSlot < static_cast<int>(sourceModel->skeletonIds.size())
					? assets.SkeletonTryGet(sourceModel->skeletonIds[static_cast<std::size_t>(m_RetargetSourceSkeletonSlot)])
					: nullptr;
				const std::string slotLabel = slotSkeleton ? slotSkeleton->name : "Skeleton";
				if (ImGui::BeginCombo("Source Skeleton Slot", slotLabel.c_str()))
				{
					for (int slotIndex = 0; slotIndex < static_cast<int>(sourceModel->skeletonIds.size()); ++slotIndex)
					{
						const Rune::SkeletonAsset* slot = assets.SkeletonTryGet(
							sourceModel->skeletonIds[static_cast<std::size_t>(slotIndex)]);
						const std::string label = (slot ? slot->name : "Skeleton " + std::to_string(slotIndex)) +
							"##retargetSlot" + std::to_string(slotIndex);
						if (ImGui::Selectable(label.c_str(), slotIndex == m_RetargetSourceSkeletonSlot))
						{
							m_RetargetSourceSkeletonSlot = slotIndex;
							m_RetargetSourceClip = Rune::INVALID_ASSET_ID;
							m_RetargetReport.clear();
						}
					}
					ImGui::EndCombo();
				}
			}
			Rune::AssetId sourceSkeletonId = Rune::INVALID_ASSET_ID;
			if (sourceModel && m_RetargetSourceSkeletonSlot >= 0 &&
				m_RetargetSourceSkeletonSlot < static_cast<int>(sourceModel->skeletonIds.size()))
			{
				sourceSkeletonId = sourceModel->skeletonIds[static_cast<std::size_t>(m_RetargetSourceSkeletonSlot)];
			}
			const Rune::SkeletonAsset* sourceSkeleton = assets.SkeletonTryGet(sourceSkeletonId);

			std::vector<std::string> targetIssues;
			std::vector<std::string> sourceIssues;
			bool targetValid = targetSkeleton &&
				Rune::SkeletonHumanoidValidate(*targetSkeleton, targetIssues);
			bool sourceValid = sourceSkeleton &&
				Rune::SkeletonHumanoidValidate(*sourceSkeleton, sourceIssues);
			if (targetSkeleton && !targetValid)
			{
				if (ImGui::SmallButton("Auto-Detect / Repair Target Roles"))
				{
					HistoryPushCurrent();
					Rune::SkeletonAsset copy = *targetSkeleton;
					Rune::SkeletonHumanoidAutoDetect(copy);
					assets.SkeletonSet(SkeletonIdGet(), copy);
					targetSkeleton = SkeletonGet();
					targetValid = targetSkeleton &&
						Rune::SkeletonHumanoidValidate(*targetSkeleton, targetIssues);
				}
			}
			if (sourceSkeleton && sourceSkeletonId != SkeletonIdGet() && !sourceValid)
			{
				if (ImGui::SmallButton("Auto-Detect / Repair Source Roles"))
				{
					HistoryPushCurrent();
					Rune::SkeletonAsset copy = *sourceSkeleton;
					Rune::SkeletonHumanoidAutoDetect(copy);
					assets.SkeletonSet(sourceSkeletonId, copy);
					sourceSkeleton = assets.SkeletonTryGet(sourceSkeletonId);
					sourceValid = sourceSkeleton &&
						Rune::SkeletonHumanoidValidate(*sourceSkeleton, sourceIssues);
				}
			}
			if (!targetValid && targetSkeleton)
			{
				for (const std::string& issue : targetIssues)
					ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Target: %s", issue.c_str());
			}
			if (!sourceValid && sourceSkeleton)
			{
				for (const std::string& issue : sourceIssues)
					ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Source: %s", issue.c_str());
			}

			Rune::AssetId sourceClipId = m_RetargetSourceClip;
			if (sourceModel && !sourceModel->animationIds.empty())
			{
				const Rune::AnimationAsset* selectedClip = assets.AnimationTryGet(sourceClipId);
				const std::string clipPreview = selectedClip ? selectedClip->name : "Select source clip";
				if (ImGui::BeginCombo("Source Clip", clipPreview.c_str()))
				{
					for (const Rune::AssetId clipId : sourceModel->animationIds)
					{
						const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
						const std::string label = (clip ? clip->name : "Clip " + std::to_string(clipId)) +
							"##retargetClip" + std::to_string(clipId);
						if (ImGui::Selectable(label.c_str(), clipId == sourceClipId))
						{
							m_RetargetSourceClip = clipId;
							m_RetargetReport.clear();
						}
					}
					ImGui::EndCombo();
				}
			}
			else
				ImGui::TextDisabled("Select a source model with animation clips.");
			if (m_RetargetSourceClip != sourceClipId)
				sourceClipId = m_RetargetSourceClip;
			const Rune::AnimationAsset* sourceClip = assets.AnimationTryGet(sourceClipId);

			ImGui::DragFloat("Sample Rate (Hz)", &m_RetargetSampleRate, 1.0f, 1.0f, 120.0f, "%.0f");
			ImGui::Checkbox("Retarget Root Translation", &m_RetargetRootTranslation);
			if (m_RetargetRootTranslation)
			{
				ImGui::DragFloat("Root Translation Scale", &m_RetargetRootScale, 0.01f, 0.0f, 5.0f,
					"%.2f (0 = auto)");
			}
			const bool canRetarget = targetSkeleton && sourceSkeleton && targetValid && sourceValid &&
				sourceClip && !sourceClip->channels.empty() && targetModelId != Rune::INVALID_ASSET_ID;
			ImGui::BeginDisabled(!canRetarget);
			if (ImGui::Button("Retarget Clip to Current Skeleton"))
			{
				Rune::AnimationAsset retargeted;
				Rune::AnimationRetargetOptions options;
				options.SampleRate = m_RetargetSampleRate;
				options.RetargetRootTranslation = m_RetargetRootTranslation;
				options.RootTranslationScale = m_RetargetRootScale;
				Rune::AnimationRetargetResult result;
				if (Rune::AnimationRetargetHumanoid(*sourceSkeleton, *targetSkeleton, *sourceClip,
					retargeted, options, &result))
				{
					const std::string sourceName = sourceClip->name;
					const Rune::AssetId newClipId = assets.AnimationAdd(targetModelId, std::move(retargeted));
					if (newClipId != Rune::INVALID_ASSET_ID)
					{
						animation->Animation = newClipId;
						animation->Playing = true;
						changed = true;
						m_RetargetReport = "Retargeted '" + sourceName + "' -> '" +
							assets.AnimationGet(newClipId).name + "' (" +
							std::to_string(result.MappedRoles) + " roles, " +
							std::to_string(result.TargetBoneCount) + " target bones). Assigned as Direct Clip.";
						if (!result.MissingRoles.empty())
							m_RetargetReport += " Missing roles: " + result.MissingRoles + ".";
					}
					else
						m_RetargetReport = "Retarget succeeded but the target model could not store the clip.";
				}
				else
					m_RetargetReport = "Retarget failed: source/target humanoid profiles or clip are invalid.";
			}
			ImGui::EndDisabled();
			if (!m_RetargetReport.empty())
				ImGui::TextWrapped("%s", m_RetargetReport.c_str());
			ImGui::TextDisabled("Generated clips are saved with the project and appear in target clip pickers.");
			ImGui::PopID();
		}

		ImGui::SeparatorText("Graphs");
		ImGui::TextWrapped("State Graph and Event Graph live together in the Animation Graph panel.");
		if (ImGui::Button(m_ShowAnimationGraph ? "Focus Animation Graph" : "Open Animation Graph"))
		{
			m_ShowAnimationGraph = true;
			m_FocusAnimationGraphRequested = true;
		}

		// Parameters
		ImGui::SeparatorText("Parameters");
		int removeParam = -1;
		for (int index = 0; index < static_cast<int>(animation->Parameters.size()); ++index)
		{
			Rune::AnimationParameter& parameter = animation->Parameters[static_cast<std::size_t>(index)];
			ImGui::PushID(index + 1000);
			char nameBuffer[128]{};
			std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.Name.c_str());
			if (ImGui::InputText("Name##param", nameBuffer, sizeof(nameBuffer)))
			{
				parameter.Name = nameBuffer;
				changed = true;
			}
			const char* paramTypes[] = { "Bool", "Float", "Trigger" };
			int type = static_cast<int>(parameter.Type);
			if (ImGui::Combo("Type##param", &type, paramTypes, IM_ARRAYSIZE(paramTypes)))
			{
				parameter.Type = static_cast<Rune::AnimationParameterType>(type);
				changed = true;
			}
			if (ImGui::DragFloat("Value##param", &parameter.Value, 0.01f))
				changed = true;
			if (ImGui::DragFloat("Default##param", &parameter.DefaultValue, 0.01f))
				changed = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove##param"))
				removeParam = index;
			ImGui::PopID();
		}
		if (removeParam >= 0)
		{
			HistoryPushCurrent();
			animation->Parameters.erase(animation->Parameters.begin() + removeParam);
		}
		ImGui::InputText("New Parameter", m_NewParameterName, sizeof(m_NewParameterName));
		if (ImGui::Button("Add Parameter"))
		{
			HistoryPushCurrent();
			Rune::AnimationParameter parameter;
			parameter.Name = m_NewParameterName[0] ? m_NewParameterName : "Parameter";
			animation->Parameters.push_back(std::move(parameter));
		}

		// States
		ImGui::SeparatorText("States");
		int removeState = -1;
		for (int index = 0; index < static_cast<int>(animation->States.size()); ++index)
		{
			Rune::AnimationState& state = animation->States[static_cast<std::size_t>(index)];
			ImGui::PushID(index + 2000);
			const std::string stateHeader = state.Name + "##animState" + std::to_string(index);
			if (ImGui::CollapsingHeader(stateHeader.c_str()))
			{
				char nameBuffer[128]{};
				std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", state.Name.c_str());
				if (ImGui::InputText("Name##state", nameBuffer, sizeof(nameBuffer)))
				{
					state.Name = nameBuffer;
					changed = true;
				}
				ImGui::Text("Clip");
				changed |= clipCombo("Clip##state", state.Clip, false);
				ImGui::Text("Second Clip (1D / 2D X+)");
				changed |= clipCombo("Second Clip##state", state.SecondClip, true);
				ImGui::Text("Third Clip (2D Y+)");
				changed |= clipCombo("Third Clip##state", state.ThirdClip, true);
				ImGui::Text("Fourth Clip (2D X+ Y+)");
				changed |= clipCombo("Fourth Clip##state", state.FourthClip, true);
				char blendBuffer[128]{};
				std::snprintf(blendBuffer, sizeof(blendBuffer), "%s", state.BlendParameter.c_str());
				if (ImGui::InputText("Blend Parameter X", blendBuffer, sizeof(blendBuffer)))
				{
					state.BlendParameter = blendBuffer;
					changed = true;
				}
				char blendYBuffer[128]{};
				std::snprintf(blendYBuffer, sizeof(blendYBuffer), "%s", state.BlendParameterY.c_str());
				if (ImGui::InputText("Blend Parameter Y (2D)", blendYBuffer, sizeof(blendYBuffer)))
				{
					state.BlendParameterY = blendYBuffer;
					changed = true;
				}
				char speedParamBuffer[128]{};
				std::snprintf(speedParamBuffer, sizeof(speedParamBuffer), "%s", state.SpeedParameter.c_str());
				if (ImGui::InputText("Speed Parameter", speedParamBuffer, sizeof(speedParamBuffer)))
				{
					state.SpeedParameter = speedParamBuffer;
					changed = true;
				}
				changed |= ImGui::Checkbox("Loop##state", &state.Loop);
				changed |= ImGui::DragFloat("Speed##state", &state.Speed, 0.01f, -10.0f, 10.0f);
				const char* rootModes[] = { "None", "Horizontal", "Vertical", "Full", "Rotation Only" };
				int rootMode = static_cast<int>(state.RootMotionMode);
				if (rootMode == 0 && state.RootMotion)
					rootMode = static_cast<int>(Rune::AnimationRootMotionMode::Horizontal);
				if (ImGui::Combo("Root Motion Mode", &rootMode, rootModes, IM_ARRAYSIZE(rootModes)))
				{
					state.RootMotionMode = static_cast<Rune::AnimationRootMotionMode>(rootMode);
					state.RootMotion = rootMode != 0;
					changed = true;
				}
				changed |= ImGui::Checkbox("Root Motion Lock Rotation", &state.RootMotionLockRotation);
				changed |= ImGui::Checkbox("Bind Pose", &state.BindPose);
				int removeEvent = -1;
				for (int eventIndex = 0; eventIndex < static_cast<int>(state.Events.size()); ++eventIndex)
				{
					Rune::AnimationStateEvent& event = state.Events[static_cast<std::size_t>(eventIndex)];
					ImGui::PushID(eventIndex);
					if (ImGui::DragFloat("Event Time", &event.Time, 0.01f, 0.0f, 100000.0f))
						changed = true;
					char eventName[128]{};
					std::snprintf(eventName, sizeof(eventName), "%s", event.Name.c_str());
					if (ImGui::InputText("Event Name", eventName, sizeof(eventName)))
					{
						event.Name = eventName;
						changed = true;
					}
					char payloadBuffer[128]{};
					std::snprintf(payloadBuffer, sizeof(payloadBuffer), "%s", event.Payload.c_str());
					if (ImGui::InputText("Event Payload", payloadBuffer, sizeof(payloadBuffer)))
					{
						event.Payload = payloadBuffer;
						changed = true;
					}
					if (ImGui::SmallButton("Remove Event"))
						removeEvent = eventIndex;
					ImGui::PopID();
				}
				if (removeEvent >= 0)
					state.Events.erase(state.Events.begin() + removeEvent);
				if (ImGui::SmallButton("Add Event"))
				{
					HistoryPushCurrent();
					state.Events.push_back(Rune::AnimationStateEvent{ animation->Time, "Event", "" });
				}
				ImGui::SeparatorText("Blend Nodes (arbitrary 2D)");
				int removeBlendNode = -1;
				for (int nodeIndex = 0; nodeIndex < static_cast<int>(state.BlendNodes.size()); ++nodeIndex)
				{
					Rune::AnimationBlendNode& node = state.BlendNodes[static_cast<std::size_t>(nodeIndex)];
					ImGui::PushID(nodeIndex + 600);
					char nodeName[128]{};
					std::snprintf(nodeName, sizeof(nodeName), "%s", node.Name.c_str());
					if (ImGui::InputText("Node Name", nodeName, sizeof(nodeName)))
					{
						node.Name = nodeName;
						changed = true;
					}
					changed |= clipCombo("Node Clip", node.Clip, false);
					if (ImGui::DragFloat("Node X", &node.X, 0.01f))
						changed = true;
					if (ImGui::DragFloat("Node Y", &node.Y, 0.01f))
						changed = true;
					if (ImGui::SmallButton("Remove Blend Node"))
						removeBlendNode = nodeIndex;
					ImGui::PopID();
				}
				if (removeBlendNode >= 0)
				{
					state.BlendNodes.erase(state.BlendNodes.begin() + removeBlendNode);
					changed = true;
				}
				if (ImGui::SmallButton("Add Blend Node"))
				{
					HistoryPushCurrent();
					Rune::AnimationBlendNode node;
					node.Name = "Node " + std::to_string(state.BlendNodes.size() + 1);
					node.Clip = state.Clip;
					node.X = 0.5f;
					node.Y = 0.5f;
					state.BlendNodes.push_back(std::move(node));
				}
				if (ImGui::SmallButton("Remove State"))
					removeState = index;
			}
			ImGui::PopID();
		}
		if (removeState >= 0)
		{
			HistoryPushCurrent();
			animation->States.erase(animation->States.begin() + removeState);
		}
		ImGui::InputText("New State", m_NewStateName, sizeof(m_NewStateName));
		if (ImGui::Button("Add State"))
		{
			HistoryPushCurrent();
			Rune::AnimationState state;
			state.Name = m_NewStateName[0] ? m_NewStateName : "State";
			state.Clip = Rune::INVALID_ASSET_ID;
			animation->States.push_back(std::move(state));
			if (animation->CurrentState.empty())
				animation->CurrentState = animation->States.back().Name;
		}

		// Transitions
		ImGui::SeparatorText("Transitions");
		const auto parameterCombo = [&](const char* label, std::string& value) {
			bool result = false;
			const char* preview = value.empty() ? "Always" : value.c_str();
			if (ImGui::BeginCombo(label, preview))
			{
				if (ImGui::Selectable("Always", value.empty()))
				{
					value.clear();
					result = true;
				}
				for (const Rune::AnimationParameter& parameter : animation->Parameters)
				{
					if (ImGui::Selectable(parameter.Name.c_str(), value == parameter.Name))
					{
						value = parameter.Name;
						result = true;
					}
				}
				ImGui::EndCombo();
			}
			return result;
		};
		const char* compares[] = { "Greater", "Less", "True", "False", "Trigger" };
		const char* interrupts[] = { "None", "Source", "Destination", "Both" };
		const char* easings[] = { "Linear", "Smooth Step" };
		int removeTransition = -1;
		for (int index = 0; index < static_cast<int>(animation->Transitions.size()); ++index)
		{
			Rune::AnimationTransition& transition = animation->Transitions[static_cast<std::size_t>(index)];
			ImGui::PushID(index + 3000);
			ImGui::Separator();
			const std::string summary = (transition.FromState.empty() ? "Any" : transition.FromState) +
				" -> " + transition.ToState + "##transition";
			if (ImGui::CollapsingHeader(summary.c_str()))
			{
				if (ImGui::BeginCombo("From", transition.FromState.empty() ? "(Any State)" : transition.FromState.c_str()))
				{
					if (ImGui::Selectable("(Any State)", transition.FromState.empty()))
					{
						transition.FromState.clear();
						changed = true;
					}
					for (const Rune::AnimationState& state : animation->States)
					{
						if (ImGui::Selectable(state.Name.c_str(), transition.FromState == state.Name))
						{
							transition.FromState = state.Name;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
				if (ImGui::BeginCombo("To", transition.ToState.c_str()))
				{
					for (const Rune::AnimationState& state : animation->States)
					{
						if (ImGui::Selectable(state.Name.c_str(), transition.ToState == state.Name))
						{
							transition.ToState = state.Name;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
				changed |= ImGui::DragFloat("Crossfade", &transition.Duration, 0.01f, 0.0f, 10.0f);
				changed |= ImGui::DragFloat("Transition Offset", &transition.Offset, 0.01f, 0.0f, 100.0f);
				bool useExitTime = transition.ExitTime >= 0.0f;
				if (ImGui::Checkbox("Use Exit Time", &useExitTime))
				{
					transition.ExitTime = useExitTime ? 0.8f : -1.0f;
					changed = true;
				}
				if (useExitTime && ImGui::DragFloat("Exit Time (0-1)", &transition.ExitTime, 0.01f, 0.0f, 1.0f))
					changed = true;
				int interrupt = static_cast<int>(transition.Interrupt);
				if (ImGui::Combo("Interrupt", &interrupt, interrupts, IM_ARRAYSIZE(interrupts)))
				{
					transition.Interrupt = static_cast<Rune::AnimationTransitionInterrupt>(interrupt);
					changed = true;
				}
				int easing = static_cast<int>(transition.Easing);
				if (ImGui::Combo("Easing", &easing, easings, IM_ARRAYSIZE(easings)))
				{
					transition.Easing = static_cast<Rune::AnimationTransitionEasing>(easing);
					changed = true;
				}
				if (transition.Conditions.empty())
				{
					ImGui::TextDisabled("Single condition (legacy)");
					changed |= parameterCombo("Parameter", transition.Parameter);
					int compare = static_cast<int>(transition.Compare);
					if (ImGui::Combo("Compare", &compare, compares, IM_ARRAYSIZE(compares)))
					{
						transition.Compare = static_cast<Rune::AnimationTransitionCompare>(compare);
						changed = true;
					}
					changed |= ImGui::DragFloat("Threshold", &transition.Threshold, 0.01f);
					if (ImGui::SmallButton("Convert To Condition List"))
					{
						Rune::AnimationTransitionCondition condition;
						condition.Parameter = transition.Parameter;
						condition.Compare = transition.Compare;
						condition.Threshold = transition.Threshold;
						transition.Conditions.push_back(std::move(condition));
						transition.Parameter.clear();
						transition.Compare = Rune::AnimationTransitionCompare::True;
						transition.Threshold = 0.0f;
						changed = true;
					}
				}
				else
				{
					if (ImGui::Checkbox("All Conditions (AND)", &transition.AllConditions))
						changed = true;
					int removeCondition = -1;
					for (int conditionIndex = 0;
						conditionIndex < static_cast<int>(transition.Conditions.size()); ++conditionIndex)
					{
						Rune::AnimationTransitionCondition& condition =
							transition.Conditions[static_cast<std::size_t>(conditionIndex)];
						ImGui::PushID(conditionIndex + 700);
						changed |= parameterCombo("Condition Parameter", condition.Parameter);
						int compare = static_cast<int>(condition.Compare);
						if (ImGui::Combo("Condition Compare", &compare, compares, IM_ARRAYSIZE(compares)))
						{
							condition.Compare = static_cast<Rune::AnimationTransitionCompare>(compare);
							changed = true;
						}
						if (ImGui::DragFloat("Condition Threshold", &condition.Threshold, 0.01f))
							changed = true;
						if (ImGui::SmallButton("Remove Condition"))
							removeCondition = conditionIndex;
						ImGui::PopID();
					}
					if (removeCondition >= 0)
					{
						transition.Conditions.erase(transition.Conditions.begin() + removeCondition);
						changed = true;
					}
					if (ImGui::SmallButton("Add Condition"))
					{
						Rune::AnimationTransitionCondition condition;
						if (!animation->Parameters.empty())
							condition.Parameter = animation->Parameters.front().Name;
						transition.Conditions.push_back(std::move(condition));
						changed = true;
					}
				}
				if (ImGui::SmallButton("Remove Transition"))
					removeTransition = index;
			}
			ImGui::PopID();
		}
		if (removeTransition >= 0)
		{
			HistoryPushCurrent();
			animation->Transitions.erase(animation->Transitions.begin() + removeTransition);
		}
		if (ImGui::Button("Add Transition"))
		{
			HistoryPushCurrent();
			Rune::AnimationTransition transition;
			transition.ToState = animation->States.empty() ? "" : animation->States.front().Name;
			transition.Compare = Rune::AnimationTransitionCompare::True;
			animation->Transitions.push_back(std::move(transition));
		}

		// Additive / blend layers
		ImGui::SeparatorText("Layers");
		const Rune::SkeletonAsset* layerSkeleton = SkeletonGet();
		int removeLayer = -1;
		for (int index = 0; index < static_cast<int>(animation->Layers.size()); ++index)
		{
			Rune::AnimationLayer& layer = animation->Layers[static_cast<std::size_t>(index)];
			ImGui::PushID(index + 4000);
			changed |= ImGui::Checkbox("Enabled##layer", &layer.Enabled);
			char nameBuffer[128]{};
			std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", layer.Name.c_str());
			if (ImGui::InputText("Name##layer", nameBuffer, sizeof(nameBuffer)))
			{
				layer.Name = nameBuffer;
				changed = true;
			}
			ImGui::Text("Clip");
			changed |= clipCombo("Layer Clip", layer.Clip, true);
			if (ImGui::DragFloat("Weight##layer", &layer.Weight, 0.01f, 0.0f, 1.0f))
				changed = true;
			if (ImGui::Checkbox("Additive##layer", &layer.Additive))
				changed = true;
			if (layerSkeleton)
			{
				const std::string maskPreviewString = (layer.MaskRootBone >= 0 &&
					layer.MaskRootBone < static_cast<int>(layerSkeleton->joints.size()))
					? BoneNameGet(*layerSkeleton, layer.MaskRootBone) : std::string("Whole Skeleton");
				if (ImGui::BeginCombo("Bone Mask Root", maskPreviewString.c_str()))
				{
					if (ImGui::Selectable("Whole Skeleton", layer.MaskRootBone < 0))
					{
						layer.MaskRootBone = -1;
						layer.MaskDepth = -1;
						changed = true;
					}
					for (int jointIndex = 0; jointIndex < static_cast<int>(layerSkeleton->joints.size()); ++jointIndex)
					{
						const std::string item = BoneNameGet(*layerSkeleton, jointIndex) + "##" + std::to_string(jointIndex);
						if (ImGui::Selectable(item.c_str(), layer.MaskRootBone == jointIndex))
						{
							layer.MaskRootBone = jointIndex;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
				if (layer.MaskRootBone >= 0 && ImGui::DragInt("Mask Depth (-1 = all)", &layer.MaskDepth, 0.2f, -1, 32))
					changed = true;
				const int jointCount = static_cast<int>(layerSkeleton->joints.size());
				if (ImGui::SmallButton("Enable Bone Mask Painting"))
				{
					layer.BoneMask.assign(static_cast<std::size_t>(jointCount), 1);
					changed = true;
				}
				if (!layer.BoneMask.empty())
				{
					ImGui::SameLine();
					if (ImGui::SmallButton("Clear Bone Mask"))
					{
						layer.BoneMask.clear();
						changed = true;
					}
					else
						RenderLayerMaskPainter(layer, *layerSkeleton, model, changed);
				}
			}
			if (ImGui::SmallButton("Remove Layer"))
				removeLayer = index;
			ImGui::PopID();
		}
		if (removeLayer >= 0)
		{
			HistoryPushCurrent();
			animation->Layers.erase(animation->Layers.begin() + removeLayer);
		}
		if (ImGui::Button("Add Layer"))
		{
			HistoryPushCurrent();
			Rune::AnimationLayer layer;
			layer.Name = "Layer " + std::to_string(animation->Layers.size() + 1);
			layer.Clip = clips.empty() ? Rune::INVALID_ASSET_ID : clips.front();
			animation->Layers.push_back(std::move(layer));
		}

		if (animation->States.empty())
		{
			ImGui::TextDisabled("No states: direct clip playback is active.");
		}
		else
		{
			const char* currentPreview = animation->CurrentState.empty() ? "(First State)" : animation->CurrentState.c_str();
			if (ImGui::BeginCombo("Current State", currentPreview))
			{
				for (const Rune::AnimationState& state : animation->States)
				{
					if (ImGui::Selectable(state.Name.c_str(), animation->CurrentState == state.Name))
					{
						animation->CurrentState = state.Name;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
		}

		if (changed)
		{
			if (!m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
		}
	}

	void RigEditorLayer::RenderInputActionsSection()
	{
		ImGui::SeparatorText("Input Actions");
		if (!ImGui::CollapsingHeader("Input Actions##globalInputActions"))
			return;
		auto& input = Rune::InputSystemGet();
		auto& actions = input.ActionsGet();
		bool changed = false;

		// Interactive capture: poll new key/mouse/button presses and apply to
		// the binding or composite key that requested capture.
		if (m_CaptureAction >= 0 && m_CaptureBinding >= 0 &&
			m_CaptureAction < static_cast<int>(actions.size()))
		{
			const Rune::InputCapture capture = input.CapturePoll();
			if (capture.Available)
			{
				Rune::InputAction& action = actions[static_cast<std::size_t>(m_CaptureAction)];
				if (m_CaptureBinding < static_cast<int>(action.Bindings.size()))
				{
					Rune::InputBinding& binding = action.Bindings[static_cast<std::size_t>(m_CaptureBinding)];
					input.ActionRebind(action.Name, m_CaptureBinding, capture.Type, capture.Code, binding.Component);
					changed = true;
				}
				m_CaptureAction = -1;
				m_CaptureBinding = -1;
			}
		}
		else if (m_CaptureCompositeAction >= 0 && m_CaptureCompositeKey >= 0 &&
			m_CaptureCompositeAction < static_cast<int>(actions.size()))
		{
			const Rune::InputCapture capture = input.CapturePoll();
			if (capture.Available)
			{
				if (capture.Type == Rune::InputSourceType::Key)
				{
					actions[static_cast<std::size_t>(m_CaptureCompositeAction)]
						.CompositeKeys[static_cast<std::size_t>(m_CaptureCompositeKey)] = capture.Code;
					changed = true;
				}
				m_CaptureCompositeAction = -1;
				m_CaptureCompositeKey = -1;
			}
		}

		ImGui::SeparatorText("Device Profile");
		ImGui::InputText("Profile##inputDeviceProfile", m_DeviceProfileName, sizeof(m_DeviceProfileName));
		ImGui::SameLine();
		if (ImGui::Button("Apply Profile"))
		{
			input.DeviceProfileSet(m_DeviceProfileName);
			changed = true;
		}
		ImGui::TextDisabled("Actions marked with this profile (or Default) are active.");

		ImGui::SeparatorText("Contexts");
		auto& contexts = input.ContextsGet();
		for (Rune::InputContext& context : contexts)
		{
			char label[160]{};
			std::snprintf(label, sizeof(label), "%s##context", context.Name.c_str());
			if (ImGui::Checkbox(label, &context.Enabled))
				changed = true;
		}
		ImGui::InputText("New Context", m_NewContextName, sizeof(m_NewContextName));
		if (ImGui::Button("Add Context") && m_NewContextName[0])
		{
			input.ContextSetEnabled(m_NewContextName, true);
			m_NewContextName[0] = '\0';
			changed = true;
		}

		ImGui::SeparatorText("Actions");
		ImGui::InputText("Action Name", m_NewActionName, sizeof(m_NewActionName));
		const char* types[] = { "Bool", "Trigger", "Axis1D", "Axis2D" };
		ImGui::Combo("Action Type", &m_NewActionType, types, IM_ARRAYSIZE(types));
		if (ImGui::Button("Add Action"))
		{
			if (m_NewActionName[0])
			{
				HistoryPushCurrent();
				input.ActionAdd(m_NewActionName, static_cast<Rune::InputActionType>(m_NewActionType));
				m_NewActionName[0] = '\0';
			}
		}
		if (ImGui::Button("Ensure Default Character Actions"))
		{
			HistoryPushCurrent();
			input.ActionsEnsureDefaults();
			changed = true;
		}
		int removeAction = -1;
		const char* sources[] = { "Key", "MouseButton", "GamepadButton", "GamepadAxis", "MouseAxis" };
		const char* modifiers[] = { "None", "Shift", "Ctrl", "Alt" };
		const char* composites[] = { "None", "2D Keys (WASD)" };
		for (int index = 0; index < static_cast<int>(actions.size()); ++index)
		{
			Rune::InputAction& action = actions[static_cast<std::size_t>(index)];
			ImGui::PushID(index);
			ImGui::Separator();
			ImGui::Text("%s", action.Name.c_str());
			ImGui::SameLine();
			int type = static_cast<int>(action.Type);
			if (ImGui::BeginCombo("##actionType", Rune::InputSystem::TypeNameGet(action.Type)))
			{
				for (int option = 0; option < IM_ARRAYSIZE(types); ++option)
				{
					if (ImGui::Selectable(types[option], option == type))
					{
						action.Type = static_cast<Rune::InputActionType>(option);
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove##action"))
				removeAction = index;

			if (ImGui::BeginCombo("Context", action.Context.empty() ? "(None)" : action.Context.c_str()))
			{
				for (const Rune::InputContext& context : contexts)
				{
					if (ImGui::Selectable(context.Name.c_str(), action.Context == context.Name))
					{
						action.Context = context.Name;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			if (ImGui::Checkbox("Enabled##inputAction", &action.Enabled))
				changed = true;
			if (ImGui::DragFloat("Dead Zone", &action.DeadZone, 0.005f, 0.0f, 0.95f))
				changed = true;
			if (ImGui::DragFloat("Response Curve", &action.ResponseExponent, 0.01f, 0.1f, 4.0f))
				changed = true;
			const char* behaviors[] = { "Normal", "Hold", "Tap", "Repeat" };
			int behavior = static_cast<int>(action.Behavior);
			if (ImGui::Combo("Behavior", &behavior, behaviors, IM_ARRAYSIZE(behaviors)))
			{
				action.Behavior = static_cast<Rune::InputActionBehavior>(glm::clamp(behavior, 0, 3));
				changed = true;
			}
			if (action.Behavior == Rune::InputActionBehavior::Hold ||
				action.Behavior == Rune::InputActionBehavior::Tap)
			{
				if (ImGui::DragFloat("Hold Threshold", &action.HoldThreshold, 0.005f, 0.0f, 2.0f))
					changed = true;
			}
			if (action.Behavior == Rune::InputActionBehavior::Repeat)
			{
				if (ImGui::DragFloat("Repeat Interval", &action.RepeatInterval, 0.005f, 0.01f, 2.0f))
					changed = true;
			}
			{
				char profileBuffer[64]{};
				std::snprintf(profileBuffer, sizeof(profileBuffer), "%s", action.DeviceProfile.c_str());
				if (ImGui::InputText("Device Profile", profileBuffer, sizeof(profileBuffer)))
				{
					action.DeviceProfile = profileBuffer[0] ? profileBuffer : "Default";
					changed = true;
				}
				const char* chordPreview = action.RequiredHeldAction.empty() ? "(None)" : action.RequiredHeldAction.c_str();
				if (ImGui::BeginCombo("Required Held Action", chordPreview))
				{
					if (ImGui::Selectable("(None)", action.RequiredHeldAction.empty()))
					{
						action.RequiredHeldAction.clear();
						changed = true;
					}
					for (const Rune::InputAction& other : actions)
					{
						if (other.Name == action.Name)
							continue;
						if (ImGui::Selectable(other.Name.c_str(), action.RequiredHeldAction == other.Name))
						{
							action.RequiredHeldAction = other.Name;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
			}

			if (action.Type == Rune::InputActionType::Axis2D)
			{
				int composite = static_cast<int>(action.Composite);
				if (ImGui::Combo("Composite", &composite, composites, IM_ARRAYSIZE(composites)))
				{
					action.Composite = static_cast<Rune::InputCompositeType>(composite);
					changed = true;
				}
				if (action.Composite == Rune::InputCompositeType::Axis2DKeys)
				{
					const char* keyLabels[4] = { "Up", "Down", "Left", "Right" };
					for (int keyIndex = 0; keyIndex < 4; ++keyIndex)
					{
						ImGui::PushID(keyIndex + 900);
						const bool capturing = m_CaptureCompositeAction == index &&
							m_CaptureCompositeKey == keyIndex;
						const std::string buttonLabel = capturing
							? std::string("Press key...##composite")
							: Rune::InputSystem::KeyNameGet(action.CompositeKeys[static_cast<std::size_t>(keyIndex)]) + "##composite";
						if (ImGui::Button(buttonLabel.c_str()))
						{
							m_CaptureAction = -1;
							m_CaptureBinding = -1;
							m_CaptureCompositeAction = index;
							m_CaptureCompositeKey = keyIndex;
						}
						ImGui::SameLine();
						ImGui::Text("Composite %s", keyLabels[keyIndex]);
						if (capturing && ImGui::SmallButton("Cancel##compositeCapture"))
						{
							m_CaptureCompositeAction = -1;
							m_CaptureCompositeKey = -1;
						}
						ImGui::PopID();
					}
				}
			}

			int removeBinding = -1;
			for (int bindingIndex = 0; bindingIndex < static_cast<int>(action.Bindings.size()); ++bindingIndex)
			{
				Rune::InputBinding& binding = action.Bindings[static_cast<std::size_t>(bindingIndex)];
				ImGui::PushID(bindingIndex + 500);
				ImGui::Separator();
				const bool capturing = m_CaptureAction == index && m_CaptureBinding == bindingIndex;
				const std::string bindingLabel = capturing
					? std::string("Press a key / mouse / gamepad button...")
					: Rune::InputSystem::BindingLabelGet(binding);
				ImGui::TextUnformatted(bindingLabel.c_str());
				if (capturing)
				{
					if (ImGui::SmallButton("Cancel##capture"))
					{
						m_CaptureAction = -1;
						m_CaptureBinding = -1;
					}
				}
				else if (ImGui::SmallButton("Bind##capture"))
				{
					m_CaptureCompositeAction = -1;
					m_CaptureCompositeKey = -1;
					m_CaptureAction = index;
					m_CaptureBinding = bindingIndex;
				}
				int source = static_cast<int>(binding.Type);
				if (ImGui::Combo("Source", &source, sources, IM_ARRAYSIZE(sources)))
				{
					binding.Type = static_cast<Rune::InputSourceType>(source);
					changed = true;
				}
				int modifier = static_cast<int>(binding.Modifier);
				if (ImGui::Combo("Modifier", &modifier, modifiers, IM_ARRAYSIZE(modifiers)))
				{
					binding.Modifier = static_cast<Rune::InputModifier>(modifier);
					changed = true;
				}
				if (ImGui::DragInt("Code", &binding.Code, 1, 0, 512))
					changed = true;
				if (action.Type == Rune::InputActionType::Axis2D ||
					binding.Type == Rune::InputSourceType::GamepadAxis ||
					binding.Type == Rune::InputSourceType::MouseAxis)
				{
					if (ImGui::DragInt("Component / Axis", &binding.Component, 1, 0, 1))
						changed = true;
				}
				if (ImGui::DragFloat("Scale##binding", &binding.Scale, 0.01f))
					changed = true;
				if (ImGui::Checkbox("Invert", &binding.Invert))
					changed = true;
				if (ImGui::SmallButton("Remove##binding"))
					removeBinding = bindingIndex;
				const int conflict = input.BindingConflictActionGet(action.Name, bindingIndex);
				if (conflict >= 0 && conflict < static_cast<int>(actions.size()))
				{
					ImGui::SameLine();
					ImGui::TextColored(ImVec4(0.98f, 0.73f, 0.30f, 1.0f), "Conflict: %s",
						actions[static_cast<std::size_t>(conflict)].Name.c_str());
				}
				ImGui::PopID();
			}
			if (removeBinding >= 0)
			{
				action.Bindings.erase(action.Bindings.begin() + removeBinding);
				changed = true;
			}
			if (ImGui::SmallButton("Add Binding"))
			{
				action.Bindings.push_back(Rune::InputBinding{});
				changed = true;
			}
			ImGui::PopID();
		}
		if (removeAction >= 0)
		{
			actions.erase(actions.begin() + removeAction);
			m_CaptureAction = -1;
			m_CaptureBinding = -1;
			changed = true;
		}
		if (changed && !m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
	}

	void RigEditorLayer::RenderValidationSection(const Rune::SkeletonAsset& skeleton, Rune::AssetId skeletonId)
	{
		if (!ImGui::CollapsingHeader("Validation##rigValidation", ImGuiTreeNodeFlags_DefaultOpen))
			return;
		std::vector<std::string> issues;
		const int jointCount = static_cast<int>(skeleton.joints.size());
		const auto& inputActions = Rune::InputSystemGet().ActionsGet();
		for (int index = 0; index < static_cast<int>(skeleton.ikSolvers.size()); ++index)
		{
			const Rune::SkeletonIkSolver& solver = skeleton.ikSolvers[static_cast<std::size_t>(index)];
			if (solver.endBone < 0 || solver.endBone >= jointCount || solver.targetBone < 0 || solver.targetBone >= jointCount)
				issues.push_back("IK '" + solver.name + "' has an invalid end/target bone.");
			else if (solver.endBone == solver.targetBone)
				issues.push_back("IK '" + solver.name + "' end and target are the same bone.");
			if (solver.chainRootBone >= 0)
			{
				bool ancestor = false;
				int current = solver.endBone >= 0 && solver.endBone < jointCount
					? skeleton.joints[static_cast<std::size_t>(solver.endBone)].parent : -1;
				int guard = 0;
				while (current >= 0 && current < jointCount && guard++ <= jointCount)
				{
					if (current == solver.chainRootBone)
					{
						ancestor = true;
						break;
					}
					current = skeleton.joints[static_cast<std::size_t>(current)].parent;
				}
				if (!ancestor)
					issues.push_back("IK '" + solver.name + "' chain root is not an ancestor of its end bone.");
			}
			if (solver.poleBone >= jointCount)
				issues.push_back("IK '" + solver.name + "' pole bone is out of range.");
		}
		for (const Rune::SkeletonRigConstraint& constraint : skeleton.rigConstraints)
		{
			if (constraint.targetBone < 0 || constraint.targetBone >= jointCount ||
				constraint.sourceBone < 0 || constraint.sourceBone >= jointCount)
			{
				issues.push_back("Rig constraint '" + constraint.name + "' has an invalid endpoint.");
			}
			else if (constraint.targetBone == constraint.sourceBone)
			{
				issues.push_back("Rig constraint '" + constraint.name + "' targets its own source.");
			}
		}
		for (int index = 0; index < jointCount; ++index)
		{
			const Rune::SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(index)];
			if (joint.control)
			{
				for (const Rune::SkeletonControlBinding& binding : joint.controlBindings)
				{
					if (!binding.inputAction.empty() &&
						std::none_of(inputActions.begin(), inputActions.end(),
							[&](const Rune::InputAction& action) { return action.Name == binding.inputAction; }))
					{
						issues.push_back("Bone '" + BoneNameGet(skeleton, index) + "' binds missing input action '" + binding.inputAction + "'.");
					}
				}
			}
			else if (!joint.controlBindings.empty())
			{
				issues.push_back("Bone '" + BoneNameGet(skeleton, index) + "' has input bindings but is not a control bone.");
			}
		}
		for (const Rune::SkeletonSocket& socket : skeleton.sockets)
		{
			if (socket.boneIndex < 0 || socket.boneIndex >= jointCount)
				issues.push_back("Socket '" + socket.name + "' references an invalid bone.");
		}
		if (m_Owner)
		{
			const auto* body = m_Owner->m_Scene.RegistryGet().TryGet<Rune::RigidBodyComponent>(m_EntityId);
			if (body)
			{
				for (const Rune::PhysicsSolver& solver : body->Solvers)
				{
					if (solver.SkeletonSlot != m_SkeletonSlot)
						continue;
					if (solver.RootBone >= jointCount)
						issues.push_back("Physics solver '" + solver.Name + "' root bone is out of range.");
					if (solver.Type == Rune::PhysicsSolverType::PhysicalAnimation && solver.DriveStrength <= 0.0f)
						issues.push_back("Physical animation solver '" + solver.Name + "' has zero drive strength.");
					for (const Rune::PhysicsBoneOverride& overrideValue : solver.BoneOverrides)
					{
						if (overrideValue.BoneIndex < 0 || overrideValue.BoneIndex >= jointCount)
							issues.push_back("Physics solver '" + solver.Name + "' has an invalid bone override.");
					}
				}
				for (const Rune::PhysicsConstraint& constraint : body->Constraints)
				{
					const auto validRef = [&](const Rune::PhysicsBodyRef& ref) {
						return ref.IsValid() && ref.Entity != Rune::InvalidEntityId;
					};
					if (!validRef(constraint.BodyA) || !validRef(constraint.BodyB))
						issues.push_back("Constraint '" + constraint.Name + "' has an invalid endpoint.");
					else if (constraint.BodyA == constraint.BodyB)
						issues.push_back("Constraint '" + constraint.Name + "' connects a body to itself.");
				}
			}
			const auto* animation = m_Owner->m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(m_EntityId);
			if (animation && !animation->States.empty())
			{
				auto stateExists = [&](const std::string& name) {
					return std::any_of(animation->States.begin(), animation->States.end(),
						[&](const Rune::AnimationState& state) { return state.Name == name; });
				};
				for (const Rune::AnimationTransition& transition : animation->Transitions)
				{
					if (transition.ToState.empty() || !stateExists(transition.ToState))
						issues.push_back("Transition targets missing state '" + transition.ToState + "'.");
					if (!transition.FromState.empty() && !stateExists(transition.FromState))
						issues.push_back("Transition source state '" + transition.FromState + "' is missing.");
					if (!transition.Parameter.empty() &&
						std::none_of(animation->Parameters.begin(), animation->Parameters.end(),
							[&](const Rune::AnimationParameter& p) { return p.Name == transition.Parameter; }))
					{
						issues.push_back("Transition references missing parameter '" + transition.Parameter + "'.");
					}
					for (const Rune::AnimationTransitionCondition& condition : transition.Conditions)
					{
						if (condition.Parameter.empty())
							continue;
						if (std::none_of(animation->Parameters.begin(), animation->Parameters.end(),
							[&](const Rune::AnimationParameter& p) { return p.Name == condition.Parameter; }))
						{
							issues.push_back("Transition condition references missing parameter '" +
								condition.Parameter + "'.");
						}
					}
				}
				if (animation->CurrentState.empty() || !stateExists(animation->CurrentState))
					issues.push_back("Current state is not set to a valid state.");
			}
			if (const auto* character = m_Owner->m_Scene.RegistryGet().TryGet<Rune::CharacterControllerComponent>(m_EntityId))
			{
				const auto actionExists = [&](const std::string& name) {
					return name.empty() || std::any_of(inputActions.begin(), inputActions.end(),
						[&](const Rune::InputAction& action) { return action.Name == name; });
				};
				if (character->Radius <= 0.02f || character->Height < character->Radius * 2.0f)
					issues.push_back("Character capsule dimensions are invalid (height must exceed 2 * radius).");
				if (character->UseInput)
				{
					for (const std::string* actionName : { &character->ActionMove, &character->ActionJump,
						&character->ActionSprint, &character->ActionCrouch })
					{
						if (!actionName->empty() && !actionExists(*actionName))
							issues.push_back("Character references missing input action '" + *actionName + "'.");
					}
				}
				if (const auto* follow = Rune::CharacterFollowCameraFind(m_Owner->m_Scene, m_EntityId);
					follow && !follow->ActionLook.empty() && !actionExists(follow->ActionLook))
					issues.push_back("Follow camera references missing input action '" + follow->ActionLook + "'.");
				const auto footValid = [&](const Rune::CharacterFootIkConfig& foot, const std::string& label) {
					if (!character->FootIkEnabled || !foot.Enabled)
						return;
					if (foot.FootBone.empty() || foot.ControlBone.empty())
					{
						issues.push_back("Character foot IK '" + label + "' is missing a foot or control bone.");
						return;
					}
					if (std::none_of(skeleton.joints.begin(), skeleton.joints.end(),
						[&](const Rune::SkeletonJoint& joint) { return joint.name == foot.FootBone; }))
						issues.push_back("Character foot IK '" + label + "' foot bone '" + foot.FootBone + "' is missing.");
					const auto controlIt = std::find_if(skeleton.joints.begin(), skeleton.joints.end(),
						[&](const Rune::SkeletonJoint& joint) { return joint.name == foot.ControlBone; });
					if (controlIt == skeleton.joints.end())
						issues.push_back("Character foot IK '" + label + "' IK control '" + foot.ControlBone + "' is missing.");
					else if (!controlIt->control)
						issues.push_back("Character foot IK '" + label + "' IK target '" + foot.ControlBone + "' is not a control bone.");
					if (!foot.ChainRootBone.empty() &&
						std::none_of(skeleton.joints.begin(), skeleton.joints.end(),
							[&](const Rune::SkeletonJoint& joint) { return joint.name == foot.ChainRootBone; }))
						issues.push_back("Character foot IK '" + label + "' chain root '" + foot.ChainRootBone + "' is missing.");
				};
				for (std::size_t footIndex = 0; footIndex < character->FootIkEntries.size(); ++footIndex)
				{
					const Rune::CharacterFootIkConfig& foot = character->FootIkEntries[footIndex];
					const std::string label = foot.Name.empty() ? "Foot " + std::to_string(footIndex + 1) : foot.Name;
					footValid(foot, label);
					for (std::size_t other = 0; other < footIndex; ++other)
					{
						const Rune::CharacterFootIkConfig& previous = character->FootIkEntries[other];
						if (previous.Enabled && foot.Enabled && !foot.ControlBone.empty() &&
							previous.ControlBone == foot.ControlBone)
							issues.push_back("Character foot IK entries '" + previous.Name + "' and '" + label +
								"' share IK control bone '" + foot.ControlBone + "'.");
						if (previous.Enabled && foot.Enabled && !foot.FootBone.empty() &&
							previous.FootBone == foot.FootBone)
							issues.push_back("Character foot IK entries '" + previous.Name + "' and '" + label +
								"' use the same foot bone '" + foot.FootBone + "'.");
					}
				}
				if (character->FootIkEnabled && character->FootIkEntries.empty())
					issues.push_back("Foot IK is enabled but no foot IK entries are configured.");
				const auto* animation = m_Owner->m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(m_EntityId);
				if (character->DriveAnimationParameters && animation && !animation->States.empty())
				{
					const auto hasParameter = [&](const std::string& name) {
						return name.empty() || std::any_of(animation->Parameters.begin(), animation->Parameters.end(),
							[&](const Rune::AnimationParameter& parameter) { return parameter.Name == name; });
					};
					for (const std::string* parameterName : { &character->ParamSpeed, &character->ParamGrounded,
						&character->ParamVerticalVelocity, &character->ParamJump, &character->ParamCrouch })
					{
						if (!hasParameter(*parameterName))
							issues.push_back("Animation controller is missing character parameter '" + *parameterName + "'.");
					}
				}
			}
		}
		if (issues.empty())
			ImGui::TextDisabled("No validation issues.");
		else
		{
			ImGui::TextDisabled("%zu issue(s) — click to inspect the related bone/panel.",
				issues.size());
			for (int issueIndex = 0; issueIndex < static_cast<int>(issues.size()); ++issueIndex)
			{
				const std::string& issue = issues[static_cast<std::size_t>(issueIndex)];
				ImGui::PushID(issueIndex + 4300);
				const std::string label = "• " + issue;
				if (ImGui::Selectable(label.c_str(), false, 0, ImVec2(0.0f, 0.0f)))
				{
					// Select a referenced bone when the message names one.
					for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
					{
						const std::string& jointName = skeleton.joints[static_cast<std::size_t>(jointIndex)].name;
						if (!jointName.empty() && issue.find("'" + jointName + "'") != std::string::npos)
						{
							m_SelectedBone = jointIndex;
							m_ExpandBone = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
							m_FocusPanelRequest = "Hierarchy";
							break;
						}
					}
					if (issue.find("IK ") != std::string::npos ||
						issue.find("Character") != std::string::npos ||
						issue.find("Follow camera") != std::string::npos ||
						issue.find("Foot IK") != std::string::npos ||
						issue.find("foot IK") != std::string::npos)
					{
						m_ShowCharacter = true;
						m_FocusPanelRequest = "Character";
					}
					else if (issue.find("Transition") != std::string::npos ||
						issue.find("Current state") != std::string::npos ||
						issue.find("Animation controller") != std::string::npos)
					{
						m_ShowTimeline = true;
						m_ShowAnimationGraph = true;
						m_FocusPanelRequest = "Timeline";
					}
					else if (issue.find("Physics") != std::string::npos ||
						issue.find("Constraint") != std::string::npos ||
						issue.find("Rig constraint") != std::string::npos)
					{
						m_ShowPhysics = true;
						m_FocusPanelRequest = "Physics";
					}
					else if (issue.find("input action") != std::string::npos ||
						issue.find("input bindings") != std::string::npos)
					{
						m_ShowInput = true;
						m_FocusPanelRequest = "Input";
					}
					else if (issue.find("Socket") != std::string::npos)
					{
						m_ShowInspector = true;
						m_FocusPanelRequest = "Inspector";
					}
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", issue.c_str());
				ImGui::PopID();
			}
		}
	}

void RigEditorLayer::RenderPhysicsSolverSection()
{
	if (!m_Owner)
		return;
	auto& registry = m_Owner->m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	if (!skeleton)
		return;
	const int jointCount = static_cast<int>(skeleton->joints.size());

	ImGui::SeparatorText("Physics Solvers");
	ImGui::TextDisabled("Ragdoll simulates freely; Physical Animation drives bones toward");
	ImGui::TextDisabled("the animated/IK pose with spring-damper forces.");
	const char* solverTypes[] = { "Ragdoll", "Physical Animation" };
	static int newSolverType = 0;
	ImGui::Combo("New Solver Type", &newSolverType, solverTypes, IM_ARRAYSIZE(solverTypes));

	auto addSolver = [&](bool wholeSkeleton) {
		HistoryPushCurrent();
		Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(m_EntityId);
		if (!targetBody)
			targetBody = &registry.Emplace<Rune::RigidBodyComponent>(m_EntityId);
		Rune::PhysicsSolver solver;
		solver.Type = static_cast<Rune::PhysicsSolverType>(glm::clamp(newSolverType, 0, 1));
		solver.SkeletonSlot = m_SkeletonSlot;
		solver.RootBone = wholeSkeleton ? -1 : m_SelectedBone;
		const bool selectedIsControl = m_SelectedBone >= 0 && m_SelectedBone < jointCount &&
			skeleton->joints[static_cast<std::size_t>(m_SelectedBone)].control;
		solver.Depth = wholeSkeleton ? -1 : (selectedIsControl ? 0 : -1);
		solver.IncludeControlBones = selectedIsControl;
		solver.Enabled = true;
		solver.GravityScale = 1.0f;
		solver.LinearDamping = 0.05f;
		solver.AngularDamping = 0.1f;
		solver.DriveStrength = 20.0f;
		solver.DriveDamping = 2.0f;
		const char* prefix = solver.Type == Rune::PhysicsSolverType::PhysicalAnimation ? "Physical " : "Ragdoll ";
		solver.Name = prefix + std::to_string(targetBody->Solvers.size() + 1);
		targetBody->Solvers.push_back(solver);
		const int solverIndex = static_cast<int>(targetBody->Solvers.size()) - 1;
		const Rune::PhysicsSolverBuildResult result =
			Rune::PhysicsSolverBuild(m_Owner->m_Scene, assets, m_EntityId, solverIndex);
		if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
		{
			animation->BoneOverrides.clear();
			animation->PhysicsOverrides.clear();
		}
		RUNE_INFO("Added physics solver '{}': {} bone colliders, {} joints",
			solver.Name, result.BoneColliders, result.Constraints);
		RebuildPhysics();
	};

	const bool canAddSelected = m_SelectedBone >= 0 && m_SelectedBone < jointCount;
	ImGui::BeginDisabled(!canAddSelected);
	if (ImGui::Button("Add Solver (Selected Bone)"))
		addSolver(false);
	ImGui::EndDisabled();
	if (!canAddSelected && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Select a bone in the hierarchy. Root selection covers all descendants.");
	ImGui::SameLine();
	if (ImGui::Button("Add Whole-Skeleton Solver"))
		addSolver(true);

	auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_EntityId);
	if (!body)
	{
		ImGui::TextDisabled("No physics solvers on this entity.");
		return;
	}

	auto boneLabel = [&](int boneIndex) -> std::string {
		if (boneIndex < 0)
			return "All Bones";
		std::string label = BoneNameGet(*skeleton, boneIndex);
		if (skeleton->joints[static_cast<std::size_t>(boneIndex)].control)
			label += " [Control]";
		return label;
	};
	const auto skeletonBoneCombo = [&](const char* label, int& value, int idOffset) {
		bool changed = false;
		ImGui::PushID(idOffset);
		if (ImGui::BeginCombo(label, boneLabel(value).c_str()))
		{
			if (ImGui::Selectable("All Bones", value < 0))
			{
				value = -1;
				changed = true;
			}
			for (int boneIndex = 0; boneIndex < jointCount; ++boneIndex)
			{
				const std::string item = boneLabel(boneIndex) + "##" + std::to_string(boneIndex);
				if (ImGui::Selectable(item.c_str(), value == boneIndex))
				{
					value = boneIndex;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();
		return changed;
	};

	int removeSolver = -1;
	bool changed = false;
	int shown = 0;
	for (int solverIndex = 0; solverIndex < static_cast<int>(body->Solvers.size()); ++solverIndex)
	{
		Rune::PhysicsSolver& solver = body->Solvers[static_cast<std::size_t>(solverIndex)];
		if (solver.SkeletonSlot != m_SkeletonSlot)
			continue;
		ImGui::PushID(solverIndex);
		const std::string header = solver.Name + "##physicsSolver" + std::to_string(solverIndex);
		if (ImGui::CollapsingHeader(header.c_str(),
			shown == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None))
		{
			if (ImGui::Checkbox("Enabled##solver", &solver.Enabled))
				changed = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove Solver"))
				removeSolver = solverIndex;
			char nameBuffer[128]{};
			std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", solver.Name.c_str());
			if (ImGui::InputText("Name##solver", nameBuffer, sizeof(nameBuffer)))
			{
				solver.Name = nameBuffer;
				changed = true;
			}
			int type = static_cast<int>(solver.Type);
			if (ImGui::Combo("Type##solver", &type, solverTypes, IM_ARRAYSIZE(solverTypes)))
			{
				solver.Type = static_cast<Rune::PhysicsSolverType>(type);
				changed = true;
			}
			if (skeletonBoneCombo("Root Bone", solver.RootBone, 100))
				changed = true;
			if (ImGui::DragInt("Depth", &solver.Depth, 0.2f, -1, 64))
			{
				solver.Depth = (std::max)(-1, solver.Depth);
				changed = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("-1 = root and all descendants; 0 = root bone only; 1 = one generation below root.");
			if (ImGui::Checkbox("Include Control Bones", &solver.IncludeControlBones))
				changed = true;
			if (ImGui::DragFloat("Gravity Scale##solver", &solver.GravityScale, 0.05f, -10.0f, 10.0f))
				changed = true;
			if (ImGui::DragFloat("Linear Damping", &solver.LinearDamping, 0.01f, 0.0f, 10.0f))
				changed = true;
			if (ImGui::DragFloat("Angular Damping", &solver.AngularDamping, 0.01f, 0.0f, 10.0f))
				changed = true;
			if (solver.Type == Rune::PhysicsSolverType::PhysicalAnimation)
			{
				if (ImGui::DragFloat("Drive Strength", &solver.DriveStrength, 0.1f, 0.0f, 500.0f))
					changed = true;
				if (ImGui::DragFloat("Drive Damping", &solver.DriveDamping, 0.05f, 0.0f, 100.0f))
					changed = true;
				if (ImGui::DragFloat("Max Drive Force (0=inf)", &solver.MaxDriveForce, 1.0f, 0.0f, 100000.0f))
					changed = true;
			}
			if (ImGui::Button("Build Colliders & Joints"))
			{
				HistoryPushCurrent();
				const Rune::PhysicsSolverBuildResult result =
					Rune::PhysicsSolverBuild(m_Owner->m_Scene, assets, m_EntityId, solverIndex);
				RUNE_INFO("Built physics solver '{}': {} bone colliders, {} joints",
					solver.Name, result.BoneColliders, result.Constraints);
				changed = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Adds missing mesh-fitted convex hull colliders and aligned parent/child constraints for this solver branch.");

			ImGui::SeparatorText("Per-Bone Overrides");
			int removeOverride = -1;
			for (int overrideIndex = 0; overrideIndex < static_cast<int>(solver.BoneOverrides.size()); ++overrideIndex)
			{
				Rune::PhysicsBoneOverride& boneOverride = solver.BoneOverrides[static_cast<std::size_t>(overrideIndex)];
				ImGui::PushID(overrideIndex + 500);
				const std::string overrideHeader = boneLabel(boneOverride.BoneIndex) + "##boneOverride" + std::to_string(overrideIndex);
				if (ImGui::CollapsingHeader(overrideHeader.c_str()))
				{
					if (skeletonBoneCombo("Bone", boneOverride.BoneIndex, 200))
						changed = true;
					if (ImGui::DragFloat("Mass Scale", &boneOverride.MassScale, 0.02f, 0.01f, 100.0f))
						changed = true;
					if (ImGui::DragFloat("Gravity Scale##bone", &boneOverride.GravityScale, 0.02f, -10.0f, 10.0f))
						changed = true;
					if (ImGui::DragFloat("Linear Damping##bone", &boneOverride.LinearDamping, 0.01f, -1.0f, 10.0f))
						changed = true;
					if (ImGui::DragFloat("Angular Damping##bone", &boneOverride.AngularDamping, 0.01f, -1.0f, 10.0f))
						changed = true;
					if (ImGui::DragFloat("Drive Scale", &boneOverride.DriveStrengthScale, 0.02f, 0.0f, 10.0f))
						changed = true;
					if (ImGui::Checkbox("Collision Enabled", &boneOverride.CollisionEnabled))
						changed = true;
					int layer = static_cast<int>(boneOverride.CollisionLayer);
					if (boneOverride.CollisionLayer == 0xFFFFFFFFu)
						ImGui::TextDisabled("Collision Layer: Entity Default");
					else if (ImGui::DragInt("Collision Layer", &layer, 1, 0, 31))
					{
						boneOverride.CollisionLayer = static_cast<std::uint32_t>(glm::clamp(layer, 0, 31));
						changed = true;
					}
					if (ImGui::SmallButton("Use Entity Collision Layer"))
					{
						boneOverride.CollisionLayer = 0xFFFFFFFFu;
						changed = true;
					}
					if (ImGui::DragInt("Collision Mask", reinterpret_cast<int*>(&boneOverride.CollisionMask), 1, -2147483647, 2147483647))
						changed = true;
					if (ImGui::SmallButton("Remove Override"))
						removeOverride = overrideIndex;
				}
				ImGui::PopID();
			}
			if (removeOverride >= 0)
			{
				HistoryPushCurrent();
				solver.BoneOverrides.erase(solver.BoneOverrides.begin() + removeOverride);
				changed = true;
			}
			ImGui::BeginDisabled(!canAddSelected);
			if (ImGui::SmallButton("Add Override for Selected Bone"))
			{
				HistoryPushCurrent();
				const bool exists = std::any_of(solver.BoneOverrides.begin(), solver.BoneOverrides.end(),
					[&](const Rune::PhysicsBoneOverride& entry) {
						return entry.SkeletonSlot == m_SkeletonSlot && entry.BoneIndex == m_SelectedBone;
					});
				if (!exists)
				{
					Rune::PhysicsBoneOverride boneOverride;
					boneOverride.SkeletonSlot = m_SkeletonSlot;
					boneOverride.BoneIndex = m_SelectedBone;
					solver.BoneOverrides.push_back(boneOverride);
					changed = true;
				}
			}
			ImGui::EndDisabled();
		}
		ImGui::PopID();
		++shown;
	}
	if (shown == 0)
		ImGui::TextDisabled("No physics solvers on this skeleton.");

	if (removeSolver >= 0 && removeSolver < static_cast<int>(body->Solvers.size()))
	{
		HistoryPushCurrent();
		body->Solvers.erase(body->Solvers.begin() + removeSolver);
		if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
		{
			animation->BoneOverrides.clear();
			animation->PhysicsOverrides.clear();
		}
		changed = true;
	}

	if (changed)
	{
		if (!m_DragEditActive)
		{
			HistoryPushLastIdle();
			m_DragEditActive = true;
		}
		if (ImGui::IsAnyItemActive())
		{
			m_Owner->m_PhysicsRebuildPending = true;
		}
		else
		{
			RebuildPhysics();
		}
	}
}

	void RigEditorLayer::PickBoneInViewport(const ImVec2& imageMin, const ImVec2& imageSize, Rune::ViewportCamera& camera)
	{
		if (!m_Owner)
			return;
		const Rune::SkeletonAsset* skeleton = SkeletonGet();
		const Rune::ModelAsset* model = ModelGet();
		if (!skeleton || !model)
			return;
		auto& registry = m_Owner->m_Scene.RegistryGet();
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
		std::vector<glm::mat4> jointWorlds;
		Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		const Rune::AssetId skeletonId = SkeletonIdGet();
		glm::mat4 meshLocal(1.0f);
		for (const Rune::ModelMesh& mesh : model->meshes)
		{
			if (mesh.Skeleton == skeletonId)
			{
				meshLocal = mesh.LocalTransform;
				break;
			}
		}
		const glm::mat4 baseWorld = Rune::EntityWorldTransformGet(m_Owner->m_Scene, m_EntityId) * meshLocal;
		const glm::mat4 viewProjection = camera.Projection * camera.View;
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		int bestBone = -1;
		float bestDistance = 14.0f;
		for (int boneIndex = 0; boneIndex < static_cast<int>(jointWorlds.size()); ++boneIndex)
		{
			const glm::vec3 worldPosition(baseWorld * jointWorlds[static_cast<std::size_t>(boneIndex)] *
				glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
			const glm::vec4 clip = viewProjection * glm::vec4(worldPosition, 1.0f);
			if (clip.w <= 0.0001f)
				continue;
			const glm::vec3 ndc = glm::vec3(clip) / clip.w;
			const float sx = imageMin.x + (ndc.x * 0.5f + 0.5f) * imageSize.x;
			const float sy = imageMin.y + (ndc.y * 0.5f + 0.5f) * imageSize.y;
			const float distance = std::sqrt((sx - mouse.x) * (sx - mouse.x) + (sy - mouse.y) * (sy - mouse.y));
			if (distance < bestDistance)
			{
				bestDistance = distance;
				bestBone = boneIndex;
			}
		}
		if (bestBone >= 0)
			m_SelectedBone = bestBone;
	}

void RigEditorLayer::RenderViewportPanel()
{
	if (!m_ViewportRenderer)
		return;

	const ImVec2 available = ImGui::GetContentRegionAvail();
	if (available.x <= 1.0f || available.y <= 1.0f)
		return;

	const ImVec2 displayScale = ImGui::GetIO().DisplayFramebufferScale;
	const uint32_t width = static_cast<uint32_t>((std::max)(0.0f, available.x * displayScale.x));
	const uint32_t height = static_cast<uint32_t>((std::max)(0.0f, available.y * displayScale.y));
	const bool resized = m_ViewportRenderer->Resize(width, height);
	if (resized || m_ViewportTexture == VK_NULL_HANDLE)
	{
		if (m_ViewportTexture != VK_NULL_HANDLE)
		{
			ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
			m_ViewportTexture = VK_NULL_HANDLE;
		}
		if (m_ViewportRenderer->IsValid())
		{
			m_ViewportTexture = ImGui_ImplVulkan_AddTexture(
				m_ViewportRenderer->ColorViewGet(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
	}

	if (m_ViewportTexture == VK_NULL_HANDLE)
	{
		ImGui::TextDisabled("Rig viewport unavailable");
		return;
	}

	ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_ViewportTexture)), available);
	const ImVec2 imageMin = ImGui::GetItemRectMin();
	const ImVec2 imageSize = ImGui::GetItemRectSize();
	const bool viewportHovered = ImGui::IsItemHovered();
	const bool viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	const float aspectRatio = available.y > 0.001f ? available.x / available.y : 16.0f / 9.0f;
	Rune::ViewportCamera camera = m_Camera.CameraGet(aspectRatio);
	const Rune::GuiInputFrame viewportInput = m_GuiInput.UpdateViewport(
		ImGui::GetIO(), viewportHovered, viewportFocused, true, true);
	if (viewportInput.DragMode == Rune::ViewportDragMode::Pan)
		m_Camera.Pan(viewportInput.DragDeltaX, viewportInput.DragDeltaY, available.y);
	else if (viewportInput.DragMode == Rune::ViewportDragMode::Orbit)
		m_Camera.Orbit(viewportInput.DragDeltaX, viewportInput.DragDeltaY);
	if (viewportInput.ZoomDelta != 0.0f)
		m_Camera.Zoom(viewportInput.ZoomDelta);
	if (viewportInput.ViewAxis == 1)
		m_Camera.SetView(viewportInput.ViewMirrored ? 180.0f : 0.0f, 0.0f);
	else if (viewportInput.ViewAxis == 3)
		m_Camera.SetView(viewportInput.ViewMirrored ? -90.0f : 90.0f, 0.0f);
	else if (viewportInput.ViewAxis == 7)
		m_Camera.SetView(0.0f, viewportInput.ViewMirrored ? -89.0f : 89.0f);
	if (viewportInput.ToggleOrthographic)
		m_Camera.ToggleOrthographic();
	if (viewportInput.FrameSelected)
		FrameInViewport();
	if (m_PreviewCharacter && m_Owner && m_Owner->m_Scene.RegistryGet().Alive(m_EntityId))
	{
		const auto& registry = m_Owner->m_Scene.RegistryGet();
		const glm::mat4 world = Rune::EntityWorldTransformGet(m_Owner->m_Scene, m_EntityId);
		glm::vec3 focus = glm::vec3(world[3]) + glm::vec3(0.0f, 1.0f, 0.0f);
		float radius = 1.0f;
		if (const auto* character = registry.TryGet<Rune::CharacterControllerComponent>(m_EntityId))
		{
			focus = glm::vec3(world[3]) + glm::vec3(0.0f,
				character->CenterOffset + character->Height * 0.5f, 0.0f);
			radius = character->Height * 0.5f + character->Radius;
		}
		if (!m_PreviewFramed)
		{
			m_Camera.FrameExtents(focus, radius);
			m_PreviewFramed = true;
		}
		else
			m_Camera.FramePosition(focus);
	}

	if (viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		!ImGuizmo::IsOver() && !ImGuizmo::IsUsing())
	{
		camera = m_Camera.CameraGet(aspectRatio);
		PickBoneInViewport(imageMin, imageSize, camera);
	}

	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	const Rune::ModelAsset* model = ModelGet();
	const bool validSelection = skeleton && model && m_SelectedBone >= 0 &&
		m_SelectedBone < static_cast<int>(skeleton->joints.size());
	if (validSelection && m_Owner)
	{
		auto& registry = m_Owner->m_Scene.RegistryGet();
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(m_SelectedBone)];
		glm::mat4 gizmoWorld(1.0f);
		bool hasGizmoTarget = false;
		glm::mat4 baseWorld(1.0f);
		glm::mat4 parentFrame(1.0f);
		const Rune::AssetId skeletonId = SkeletonIdGet();
		glm::mat4 meshLocal(1.0f);
		for (const Rune::ModelMesh& mesh : model->meshes)
		{
			if (mesh.Skeleton == skeletonId)
			{
				meshLocal = mesh.LocalTransform;
				break;
			}
		}
		baseWorld = Rune::EntityWorldTransformGet(m_Owner->m_Scene, m_EntityId) * meshLocal;
		std::vector<glm::mat4> jointWorlds;
		const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_EntityId);
		Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		glm::mat4 jointWorld(1.0f);
		if (m_SelectedBone < static_cast<int>(jointWorlds.size()))
			jointWorld = jointWorlds[static_cast<std::size_t>(m_SelectedBone)];
		if (joint.parent >= 0 && joint.parent < static_cast<int>(jointWorlds.size()))
			parentFrame = jointWorlds[static_cast<std::size_t>(joint.parent)];
		else
			parentFrame = joint.rootBind;

		const auto referencesSelectedBone = [&](const Rune::PhysicsBodyRef& ref) {
			return ref.IsBone() && ref.Entity == m_EntityId &&
				ref.SkeletonSlot == m_SkeletonSlot && ref.BoneIndex == m_SelectedBone;
		};
		auto* constraintBody = registry.TryGet<Rune::RigidBodyComponent>(m_EntityId);
		Rune::PhysicsConstraint* gizmoConstraint = nullptr;
		if (m_Owner->m_RigConstraintGizmo && constraintBody &&
			m_Owner->m_RigSelectedConstraint >= 0 &&
			m_Owner->m_RigSelectedConstraint < static_cast<int>(constraintBody->Constraints.size()))
		{
			Rune::PhysicsConstraint& candidate =
				constraintBody->Constraints[static_cast<std::size_t>(m_Owner->m_RigSelectedConstraint)];
			if (referencesSelectedBone(candidate.BodyA) || referencesSelectedBone(candidate.BodyB))
				gizmoConstraint = &candidate;
		}
		const int constraintHandle = m_Owner->m_RigConstraintHandle;
		const bool constraintAxisHandle = gizmoConstraint && constraintHandle == 2;
		glm::mat4 constraintFrameA(1.0f);
		glm::mat4 constraintFrameB(1.0f);
		if (gizmoConstraint)
		{
			constraintFrameA = Rune::PhysicsBodyWorldTransformGet(m_Owner->m_Scene, assets, gizmoConstraint->BodyA);
			constraintFrameB = Rune::PhysicsBodyWorldTransformGet(m_Owner->m_Scene, assets, gizmoConstraint->BodyB);
			if (constraintHandle == 0)
			{
				gizmoWorld = constraintFrameA * glm::translate(glm::mat4(1.0f), gizmoConstraint->LocalAnchorA);
				hasGizmoTarget = true;
			}
			else if (constraintHandle == 1)
			{
				gizmoWorld = constraintFrameB * glm::translate(glm::mat4(1.0f), gizmoConstraint->LocalAnchorB);
				hasGizmoTarget = true;
			}
			else
			{
				const glm::vec3 anchorWorld = glm::vec3(constraintFrameA *
					glm::vec4(gizmoConstraint->LocalAnchorA, 1.0f));
				glm::vec3 axisWorld = glm::vec3(constraintFrameA * glm::vec4(gizmoConstraint->Axis, 0.0f));
				if (glm::length(axisWorld) < 0.000001f)
					axisWorld = glm::vec3(constraintFrameA * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
				axisWorld = glm::normalize(axisWorld);
				const glm::vec3 reference = std::abs(axisWorld.y) < 0.95f
					? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
				const glm::vec3 basisZ = glm::normalize(glm::cross(axisWorld, reference));
				const glm::vec3 basisY = glm::normalize(glm::cross(basisZ, axisWorld));
				gizmoWorld = glm::mat4(1.0f);
				gizmoWorld[0] = glm::vec4(axisWorld, 0.0f);
				gizmoWorld[1] = glm::vec4(basisY, 0.0f);
				gizmoWorld[2] = glm::vec4(basisZ, 0.0f);
				gizmoWorld[3] = glm::vec4(anchorWorld, 1.0f);
				hasGizmoTarget = true;
			}
		}
		if (!hasGizmoTarget && m_ColliderGizmo)
		{
			const auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_EntityId);
			if (body)
			{
				for (int index = 0; index < static_cast<int>(body->Colliders.size()); ++index)
				{
					const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(index)];
					if (collider.Target == Rune::ColliderTarget::Bone && collider.BoneIndex == m_SelectedBone &&
						collider.SkeletonSlot == m_SkeletonSlot)
					{
						gizmoWorld = Rune::PhysicsColliderWorldTransformGet(m_Owner->m_Scene, assets, m_EntityId,
							static_cast<std::size_t>(index));
						hasGizmoTarget = true;
						break;
					}
				}
			}
		}
		if (!hasGizmoTarget && joint.control)
		{
			gizmoWorld = baseWorld * jointWorld;
			hasGizmoTarget = true;
		}

		if (hasGizmoTarget)
		{
			const ImGuizmo::OPERATION operation = gizmoConstraint
				? (constraintAxisHandle ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE)
				: (m_GizmoOperation == 1 ? ImGuizmo::ROTATE
					: m_GizmoOperation == 2 ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE);
			const ImGuizmo::MODE mode = gizmoConstraint
				? (constraintAxisHandle ? ImGuizmo::LOCAL : ImGuizmo::WORLD)
				: (m_GizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD);
			ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
			ImGuizmo::SetRect(imageMin.x, imageMin.y, imageSize.x, imageSize.y);
			ImGuizmo::SetOrthographic(m_Camera.OrthographicGet());
			const bool usingGizmo = ImGuizmo::IsUsing();
			const bool manipulated = ImGuizmo::Manipulate(
				glm::value_ptr(camera.View), glm::value_ptr(camera.GizmoProjection),
				operation, mode, glm::value_ptr(gizmoWorld));
			if (ImGuizmo::IsUsing() && !m_DragEditActive)
			{
				HistoryPushLastIdle();
				m_DragEditActive = true;
			}
			if (manipulated)
			{
				if (gizmoConstraint)
				{
					if (constraintHandle == 0)
					{
						gizmoConstraint->LocalAnchorA = glm::vec3(
							glm::inverse(constraintFrameA) * glm::vec4(glm::vec3(gizmoWorld[3]), 1.0f));
					}
					else if (constraintHandle == 1)
					{
						gizmoConstraint->LocalAnchorB = glm::vec3(
							glm::inverse(constraintFrameB) * glm::vec4(glm::vec3(gizmoWorld[3]), 1.0f));
					}
					else
					{
						glm::vec3 axisWorld = glm::vec3(gizmoWorld * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
						if (glm::length(axisWorld) > 0.000001f)
						{
							const glm::vec3 localAxis = glm::vec3(
								glm::inverse(constraintFrameA) * glm::vec4(glm::normalize(axisWorld), 0.0f));
							if (glm::length(localAxis) > 0.000001f)
								gizmoConstraint->Axis = glm::normalize(localAxis);
						}
					}
					RebuildPhysics();
				}
				else if (m_ColliderGizmo)
				{
					auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_EntityId);
					if (body)
					{
						for (Rune::ColliderData& collider : body->Colliders)
						{
							if (collider.Target == Rune::ColliderTarget::Bone && collider.BoneIndex == m_SelectedBone &&
								collider.SkeletonSlot == m_SkeletonSlot)
							{
								const glm::mat4 frameWorld = baseWorld * jointWorld;
								const glm::mat4 local = glm::inverse(frameWorld) * gizmoWorld;
								const Rune::TransformDecomposition decomposition = Rune::TransformDecomposeGet(local);
								collider.LocalPosition = decomposition.Position;
								collider.LocalRotation = Rune::TransformRotationDegreesGet(decomposition.Rotation);
								break;
							}
						}
					}
					RebuildPhysics();
				}
				else if (joint.control)
				{
					const glm::mat4 newSkeletonWorld = glm::inverse(baseWorld) * gizmoWorld;
					const glm::mat4 newLocal = glm::inverse(parentFrame) * newSkeletonWorld;
					assets.SkeletonBoneBindSet(SkeletonIdGet(), m_SelectedBone, newLocal);
					if (auto* mutableAnimation = registry.TryGet<Rune::AnimationComponent>(m_EntityId))
						mutableAnimation->BoneOverrides.clear();
					RebuildPhysics();
				}
			}
			(void)usingGizmo;
		}
	}
}

void RigEditorLayer::OnRenderCommandBuffer(VkCommandBuffer commandBuffer)
{
	if (!m_Owner || m_EntityId == Rune::InvalidEntityId ||
		!m_ViewportRenderer || !m_ViewportRenderer->IsValid())
	{
		return;
	}
	auto& registry = m_Owner->m_Scene.RegistryGet();
	if (!registry.Alive(m_EntityId))
		return;

	Rune::PhysicsDebugSettings settings;
	settings.Enabled = true;
	settings.Bones = m_ShowBones;
	settings.Colliders = true;
	settings.BoneColliders = true;
	settings.Constraints = true;
	settings.ConstraintAxes = true;
	settings.IkLinks = m_ShowIkLinks;
	settings.Sockets = m_ShowSockets;
	settings.RigConstraints = m_ShowRigConstraints;
	settings.SolverBones = m_ShowSolverBones;
	settings.ControlShapes = m_ShowControlShapes;
	settings.CharacterControllers = m_ShowCharacterDebug;
	settings.CharacterDebug = m_ShowCharacterDebug;
	settings.SelectionOnly = true;
	settings.SelectedEntity = m_EntityId;
	settings.SelectedSkeletonSlot = m_SkeletonSlot;
	settings.SelectedBone = m_SelectedBone;
	m_ViewportRenderer->PhysicsDebugSettingsSet(settings);

	const VkExtent2D extent = m_ViewportRenderer->ExtentGet();
	const float aspectRatio = extent.height > 0
		? static_cast<float>(extent.width) / static_cast<float>(extent.height)
		: 16.0f / 9.0f;
	m_ViewportRenderer->Render(commandBuffer, m_Owner->m_Scene,
		Rune::Application::Get().AssetRegistryGet(), m_Camera.CameraGet(aspectRatio), m_EntityId);
}

void RigEditorLayer::RenderAssetEditorMenuBar(bool& requestUndo, bool& requestRedo)
{
	if (!ImGui::BeginMainMenuBar())
		return;

	if (ImGui::BeginMenu("Edit"))
	{
		if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !m_UndoStack.empty()))
			requestUndo = true;
		if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !m_RedoStack.empty()))
			requestRedo = true;
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("View"))
	{
		ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
		ImGui::MenuItem("Hierarchy", nullptr, &m_ShowHierarchy);
		ImGui::MenuItem("Viewport", nullptr, &m_ShowViewport);
		ImGui::MenuItem("Inspector", nullptr, &m_ShowInspector);
		ImGui::MenuItem("Animation Graph", nullptr, &m_ShowAnimationGraph);
		ImGui::MenuItem("Timeline", nullptr, &m_ShowTimeline);
		ImGui::MenuItem("Asset Overview", nullptr, &m_ShowAssetOverview);
		ImGui::MenuItem("Asset Browser", nullptr, &m_ShowAssetBrowser);
		ImGui::MenuItem("Materials", nullptr, &m_ShowMaterials);
		ImGui::MenuItem("Character", nullptr, &m_ShowCharacter);
		ImGui::MenuItem("Physics", nullptr, &m_ShowPhysics);
		ImGui::MenuItem("Input", nullptr, &m_ShowInput);
		ImGui::MenuItem("Validation", nullptr, &m_ShowValidation);
		ImGui::Separator();
		ImGui::MenuItem("Bones", nullptr, &m_ShowBones);
		ImGui::MenuItem("IK Links", nullptr, &m_ShowIkLinks);
		ImGui::MenuItem("Sockets", nullptr, &m_ShowSockets);
		ImGui::MenuItem("Rig Constraints", nullptr, &m_ShowRigConstraints);
		ImGui::MenuItem("Solver Bones", nullptr, &m_ShowSolverBones);
		ImGui::MenuItem("Control Shapes", nullptr, &m_ShowControlShapes);
		ImGui::MenuItem("Character Debug", nullptr, &m_ShowCharacterDebug);
		ImGui::Separator();
		bool previewPhysics = m_PreviewPhysics;
		if (ImGui::MenuItem("Preview Physics", nullptr, &previewPhysics))
		{
			m_PreviewPhysics = previewPhysics;
			if (!m_PreviewPhysics)
				ClearPhysicsPreview();
			else
				RebuildPhysics();
		}
		bool previewCharacter = m_PreviewCharacter;
		if (ImGui::MenuItem("Preview Character", nullptr, &previewCharacter))
			SetPreviewCharacter(previewCharacter);
		ImGui::PopItemFlag();
		ImGui::Separator();
		if (ImGui::MenuItem("Reset Layout"))
			m_AssetLayoutResetRequested = true;
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Layout"))
	{
		for (size_t index = 0; index < m_AssetLayouts.size(); ++index)
		{
			ImGui::PushID(static_cast<int>(m_AssetLayouts[index].Id));
			if (ImGui::MenuItem(m_AssetLayouts[index].Name.c_str(), nullptr, index == m_ActiveAssetLayout) &&
				index != m_ActiveAssetLayout)
				SwitchAssetLayout(index);
			ImGui::PopID();
		}
		ImGui::Separator();
		if (ImGui::MenuItem("New Layout from Current..."))
		{
			m_AssetLayoutAdding = true;
			m_AssetLayoutFocusName = true;
			std::snprintf(m_AssetLayoutNameBuffer, sizeof(m_AssetLayoutNameBuffer), "Layout %u",
				m_NextAssetLayoutId);
		}
		if (ImGui::MenuItem("Reset Current Layout"))
			m_AssetLayoutResetRequested = true;
		if (ImGui::MenuItem("Close Current Layout", nullptr, false, m_AssetLayouts.size() > 1))
			DeleteAssetLayout(m_ActiveAssetLayout);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Help"))
	{
		ImGui::TextDisabled("Asset Editor");
		ImGui::Separator();
		ImGui::TextDisabled("Panels dock and tab like the main editor.");
		ImGui::TextDisabled("Use Layouts above or the ribbon to switch or save workspaces.");
		ImGui::TextDisabled("Animation Graph: State and Event graphs share selection and links.");
		ImGui::TextDisabled("Ctrl+Z / Ctrl+Y: Undo / Redo");
		ImGui::EndMenu();
	}
	ImGui::EndMainMenuBar();
}

void RigEditorLayer::RenderAssetEditorLayoutRibbon()
{
	ImGui::AlignTextToFramePadding();
	ImGui::TextDisabled("Layouts");
	ImGui::SameLine();

	size_t deleteIndex = m_AssetLayouts.size();
	for (size_t index = 0; index < m_AssetLayouts.size(); ++index)
	{
		AssetLayout& layout = m_AssetLayouts[index];
		const bool active = index == m_ActiveAssetLayout;
		ImGui::PushID(static_cast<int>(layout.Id));
		if (active)
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
		if (ImGui::Button(layout.Name.c_str()) && !active)
			SwitchAssetLayout(index);
		if (active)
			ImGui::PopStyleColor();
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
		{
			std::snprintf(m_AssetLayoutNameBuffer, sizeof(m_AssetLayoutNameBuffer), "%s", layout.Name.c_str());
			ImGui::OpenPopup("AssetLayoutContext");
		}
		if (ImGui::BeginPopup("AssetLayoutContext"))
		{
			ImGui::TextDisabled("Rename Layout");
			ImGui::SetNextItemWidth(180.0f);
			const bool submitted = ImGui::InputText("##AssetLayoutName", m_AssetLayoutNameBuffer,
				sizeof(m_AssetLayoutNameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
			const bool edited = ImGui::IsItemDeactivatedAfterEdit();
			if (submitted || edited)
				RenameAssetLayout(index, m_AssetLayoutNameBuffer);
			if (submitted)
				ImGui::CloseCurrentPopup();
			ImGui::Separator();
			if (ImGui::MenuItem("Reset Layout"))
				m_AssetLayoutResetRequested = true;
			if (ImGui::MenuItem("Close Layout", nullptr, false, m_AssetLayouts.size() > 1))
				deleteIndex = index;
			ImGui::EndPopup();
		}
		ImGui::PopID();
		ImGui::SameLine();
	}

	if (deleteIndex < m_AssetLayouts.size())
	{
		DeleteAssetLayout(deleteIndex);
		m_AssetLayoutNameBuffer[0] = '\0';
	}

	if (!m_AssetLayoutAdding)
	{
		if (ImGui::Button("+##assetLayout"))
		{
			m_AssetLayoutAdding = true;
			m_AssetLayoutFocusName = true;
			std::snprintf(m_AssetLayoutNameBuffer, sizeof(m_AssetLayoutNameBuffer), "Layout %u",
				m_NextAssetLayoutId);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("New layout from the current docking arrangement");
	}
	else
	{
		ImGui::SetNextItemWidth(140.0f);
		if (m_AssetLayoutFocusName)
		{
			ImGui::SetKeyboardFocusHere();
			m_AssetLayoutFocusName = false;
		}
		const bool submitted = ImGui::InputText("##AssetNewLayoutName", m_AssetLayoutNameBuffer,
			sizeof(m_AssetLayoutNameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (submitted)
		{
			AddAssetLayout(m_AssetLayoutNameBuffer);
			m_AssetLayoutAdding = false;
			m_AssetLayoutNameBuffer[0] = '\0';
		}
		else if (ImGui::IsItemDeactivated())
		{
			m_AssetLayoutAdding = false;
			m_AssetLayoutNameBuffer[0] = '\0';
		}
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("Reset##assetLayoutReset"))
		m_AssetLayoutResetRequested = true;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Restore the default dock arrangement for the active layout");
}

void RigEditorLayer::RenderAssetEditorToolbar(bool& requestUndo, bool& requestRedo)
{
	const Rune::ModelAsset* model = ModelGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	auto& registry = m_Owner->m_Scene.RegistryGet();
	const auto* nameComponent = registry.Alive(m_EntityId)
		? registry.TryGet<Rune::NameComponent>(m_EntityId)
		: nullptr;
	const std::string entityName = nameComponent ? nameComponent->Name : std::string("Entity");

	const float rowHeight = ImGui::GetFrameHeight();
	const float padding = 3.0f;
	const float spacing = ImGui::GetStyle().ItemSpacing.y;
	const float height = rowHeight * 2.0f + spacing + padding * 2.0f;
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, padding));
	const bool open = ImGui::BeginViewportSideBar("##AssetEditorToolbar", ImGui::GetMainViewport(), ImGuiDir_Up,
		height, flags);
	if (!open)
	{
		ImGui::End();
		ImGui::PopStyleVar();
		return;
	}

	ImGui::AlignTextToFramePadding();
	if (ImGui::Button("Frame"))
		FrameInViewport();
	ImGui::SameLine();
	ImGui::BeginDisabled(m_UndoStack.empty());
	if (ImGui::Button("Undo"))
		requestUndo = true;
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(m_RedoStack.empty());
	if (ImGui::Button("Redo"))
		requestRedo = true;
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (ImGui::Button("Overlays"))
		ImGui::OpenPopup("##assetOverlayMenu");
	if (ImGui::BeginPopup("##assetOverlayMenu"))
	{
		ImGui::TextDisabled("Viewport Overlays");
		ImGui::Separator();
		ImGui::Checkbox("Bones", &m_ShowBones);
		ImGui::Checkbox("IK Links", &m_ShowIkLinks);
		ImGui::Checkbox("Sockets", &m_ShowSockets);
		ImGui::Checkbox("Rig Constraints", &m_ShowRigConstraints);
		ImGui::Checkbox("Solver Bones", &m_ShowSolverBones);
		ImGui::Checkbox("Control Shapes", &m_ShowControlShapes);
		ImGui::Checkbox("Character Debug", &m_ShowCharacterDebug);
		ImGui::EndPopup();
	}
	ImGui::SameLine();
	if (ImGui::Checkbox("Preview Physics", &m_PreviewPhysics))
	{
		if (!m_PreviewPhysics)
			ClearPhysicsPreview();
		else
			RebuildPhysics();
	}
	bool previewCharacter = m_PreviewCharacter;
	if (ImGui::SameLine(), ImGui::Checkbox("Preview Character", &previewCharacter))
		SetPreviewCharacter(previewCharacter);
	ImGui::SameLine();
	ImGui::TextDisabled("|");
	ImGui::SameLine();
	ImGui::Text("Asset Editor  |  %s%s%s",
		entityName.c_str(),
		model ? "  |  " : "",
		model ? model->name.c_str() : "");
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip(
			"Asset Viewport Camera\n"
			"MMB drag: Orbit\n"
			"Shift + MMB drag: Pan\n"
			"Mouse wheel: Zoom\n"
			"Left click: Pick bone\n"
			"Numpad 1 / 3 / 7: Front / Right / Top\n"
			"Numpad 5: Perspective / Orthographic\n"
			"F, Home or Numpad .: Frame Rig / Selected Bone\n\n"
			"Ctrl+Z / Ctrl+Y: Undo / Redo asset edits\n"
			"Panels (Hierarchy, Viewport, Inspector, Animation Graph) dock and tab.\n"
			"Colliders and constraints are shown only for the selected bone.");
	}

	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Gizmo");
	ImGui::SameLine();
	ImGui::RadioButton("Move##gizmo", &m_GizmoOperation, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Rotate##gizmo", &m_GizmoOperation, 1);
	ImGui::SameLine();
	ImGui::RadioButton("Scale##gizmo", &m_GizmoOperation, 2);
	ImGui::SameLine();
	ImGui::Checkbox("Local##gizmo", &m_GizmoLocal);
	ImGui::SameLine();
	ImGui::Checkbox("Collider Gizmo", &m_ColliderGizmo);
	ImGui::SameLine();
	ImGui::Checkbox("Constraint Gizmo", &m_Owner->m_RigConstraintGizmo);
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip(
			"Control Bone mode moves the selected control bone's bind transform.\n"
			"Collider Gizmo moves the first collider on the selected bone.\n"
			"Constraint Gizmo edits the active constraint handle (Anchor A, Anchor B or Axis)\n"
			"chosen under Inspector > Bone Physics > Constraints.\n"
			"Drag edits are recorded in Undo/Redo.");
	}
	ImGui::SameLine();
	ImGui::TextDisabled("|");
	ImGui::SameLine();
	RenderAssetEditorLayoutRibbon();
	ImGui::End();
	ImGui::PopStyleVar();
}

void RigEditorLayer::OnImGuiRender()
{
	if (!m_Owner)
		return;
	if (!m_AssetLayoutsLoaded)
		LoadAssetLayouts();
	bool pendingPanelFocus = false;
	if (!m_PendingAssetLayoutName.empty())
	{
		for (size_t index = 0; index < m_AssetLayouts.size(); ++index)
		{
			std::string current = m_AssetLayouts[index].Name;
			std::string wanted = m_PendingAssetLayoutName;
			for (char& c : current)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			for (char& c : wanted)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			if (current == wanted)
			{
				if (index != m_ActiveAssetLayout)
					SwitchAssetLayout(index);
				break;
			}
		}
		m_PendingAssetLayoutName.clear();
	}
	if (!m_PendingAssetPanelName.empty())
	{
		const std::string& panel = m_PendingAssetPanelName;
		m_ShowHierarchy |= panel == "Hierarchy";
		m_ShowViewport |= panel == "Viewport";
		m_ShowInspector |= panel == "Inspector";
		m_ShowAnimationGraph |= panel == "Animation Graph";
		m_ShowTimeline |= panel == "Timeline";
		m_ShowAssetOverview |= panel == "Asset Overview";
		m_ShowAssetBrowser |= panel == "Asset Browser";
		m_ShowMaterials |= panel == "Materials";
		m_ShowCharacter |= panel == "Character";
		m_ShowPhysics |= panel == "Physics";
		m_ShowInput |= panel == "Input";
		m_ShowValidation |= panel == "Validation";
		m_FocusPanelRequest = panel;
		m_PendingAssetPanelName.clear();
		pendingPanelFocus = true;
	}

	ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
	ImGuizmo::BeginFrame();

	const Rune::ModelAsset* model = ModelGet();
	const Rune::SkeletonAsset* skeleton = SkeletonGet();
	bool requestUndo = false;
	bool requestRedo = false;

	const ImGuiIO& io = ImGui::GetIO();
	if (!ImGui::IsAnyItemActive() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
		requestUndo = true;
	else if (!ImGui::IsAnyItemActive() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
		requestRedo = true;

	const unsigned beforeMenuVisibility = AssetLayoutVisibilityMaskGet();
	RenderAssetEditorMenuBar(requestUndo, requestRedo);
	RenderAssetEditorToolbar(requestUndo, requestRedo);
	const bool menuVisibilityChanged = AssetLayoutVisibilityMaskGet() != beforeMenuVisibility;

	ImGui::DockSpaceOverViewport(AssetDockSpaceIdGet(m_ActiveAssetLayout), ImGui::GetMainViewport(),
		ImGuiDockNodeFlags_PassthruCentralNode);

	bool layoutAppliedThisFrame = false;
	if (!m_AssetLayoutInitialized)
	{
		if (!ApplyAssetLayoutDock(m_ActiveAssetLayout))
			BuildAssetLayout(m_ActiveAssetLayout, true);
		m_AssetLayoutInitialized = true;
		layoutAppliedThisFrame = true;
	}
	if (m_AssetLayoutResetRequested)
	{
		ResetAssetLayoutDefaults(m_ActiveAssetLayout);
		m_AssetLayoutResetRequested = false;
		m_AssetLayoutDirty = true;
		SaveAssetLayouts();
	}
	if (m_AssetLayoutDirty)
	{
		if (!ApplyAssetLayoutDock(m_ActiveAssetLayout))
			BuildAssetLayout(m_ActiveAssetLayout, true);
		m_AssetLayoutDirty = false;
		layoutAppliedThisFrame = true;
	}
	if (menuVisibilityChanged)
	{
		SyncActiveAssetLayoutMask();
		EnsureAssetPanelsInDockSpace();
		CaptureAssetLayoutDock(m_ActiveAssetLayout);
		SaveAssetLayouts();
	}
	if (pendingPanelFocus)
	{
		SyncActiveAssetLayoutMask();
		EnsureAssetPanelsInDockSpace();
	}

	const auto applyFocusRequest = [&](const char* panelName)
	{
		if (m_FocusPanelRequest != panelName)
			return;
		ImGuiWindow* window = ImGui::FindWindowByName(panelName);
		if (!window)
			return;
		ImGui::FocusWindow(window);
		if (window->DockNode)
		{
			window->DockNode->SelectedTabId = window->TabId;
			if (window->DockNode->TabBar)
			{
				window->DockNode->TabBar->SelectedTabId = window->TabId;
				window->DockNode->TabBar->NextSelectedTabId = window->TabId;
			}
		}
		m_FocusPanelRequest.clear();
	};
	applyFocusRequest("Hierarchy");
	if (m_ShowHierarchy)
	{
		if (ImGui::Begin("Hierarchy", &m_ShowHierarchy))
			RenderHierarchyPanel();
		ImGui::End();
	}
	applyFocusRequest("Viewport");
	if (m_ShowViewport)
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		const bool viewportOpen = ImGui::Begin("Viewport", &m_ShowViewport,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleVar();
		if (viewportOpen)
		{
			if (model)
				RenderViewportPanel();
			else
				ImGui::TextDisabled("Open a mesh entity or asset to preview it here.");
		}
		ImGui::End();
	}
	applyFocusRequest("Inspector");
	if (m_ShowInspector)
	{
		if (ImGui::Begin("Inspector", &m_ShowInspector))
			RenderInspectorPanel();
		ImGui::End();
	}
	if (m_ShowAnimationGraph)
	{
		if (m_FocusAnimationGraphRequested)
		{
			ImGui::SetNextWindowFocus();
			m_FocusAnimationGraphRequested = false;
		}
		applyFocusRequest("Animation Graph");
		if (ImGui::Begin("Animation Graph", &m_ShowAnimationGraph))
			RenderAnimationGraphPanel();
		ImGui::End();
	}
	applyFocusRequest("Timeline");
	if (m_ShowTimeline)
	{
		if (ImGui::Begin("Timeline", &m_ShowTimeline))
			RenderAnimationTimelinePanel();
		ImGui::End();
	}
	applyFocusRequest("Asset Overview");
	if (m_ShowAssetOverview)
	{
		if (ImGui::Begin("Asset Overview", &m_ShowAssetOverview))
			RenderAssetOverviewPanel();
		ImGui::End();
	}
	applyFocusRequest("Asset Browser");
	if (m_ShowAssetBrowser)
	{
		if (ImGui::Begin("Asset Browser", &m_ShowAssetBrowser))
			RenderAssetBrowserPanel();
		ImGui::End();
	}
	applyFocusRequest("Materials");
	if (m_ShowMaterials)
	{
		if (ImGui::Begin("Materials", &m_ShowMaterials))
			RenderMaterialsPanel();
		ImGui::End();
	}
	applyFocusRequest("Character");
	if (m_ShowCharacter)
	{
		if (ImGui::Begin("Character", &m_ShowCharacter))
			RenderCharacterPanel();
		ImGui::End();
	}
	applyFocusRequest("Physics");
	if (m_ShowPhysics)
	{
		if (ImGui::Begin("Physics", &m_ShowPhysics))
			RenderPhysicsPanel();
		ImGui::End();
	}
	applyFocusRequest("Input");
	if (m_ShowInput)
	{
		if (ImGui::Begin("Input", &m_ShowInput))
			RenderInputPanel();
		ImGui::End();
	}
	applyFocusRequest("Validation");
	if (m_ShowValidation)
	{
		if (ImGui::Begin("Validation", &m_ShowValidation))
			RenderValidationPanel();
		ImGui::End();
	}

	if (AssetLayoutVisibilityMaskGet() !=
		(m_ActiveAssetLayout < m_AssetLayouts.size() ? m_AssetLayouts[m_ActiveAssetLayout].VisibilityMask : 0u))
	{
		SyncActiveAssetLayoutMask();
		CaptureAssetLayoutDock(m_ActiveAssetLayout);
		SaveAssetLayouts();
	}
	if (!layoutAppliedThisFrame && CaptureAssetLayoutDock(m_ActiveAssetLayout))
		SaveAssetLayouts();

	if (m_PendingCharacterSetup && m_Owner)
	{
		m_PendingCharacterSetup = false;
		HistoryPushCurrent();
		auto& assets = Rune::Application::Get().AssetRegistryGet();
		std::string report;
		const auto preset = static_cast<Rune::CharacterPreset>(glm::clamp(m_PendingCharacterPreset, 0, 2));
		if (Rune::CharacterSetupEntity(m_Owner->m_Scene, assets, m_EntityId, report, preset))
		{
			RebuildPhysics();
			m_LastIdleSnapshot = CaptureSnapshot();
		}
		m_CharacterSetupReport = report;
	}
	if (requestUndo || requestRedo)
	{
		if (requestUndo)
			HistoryUndo();
		else
			HistoryRedo();
		m_DragEditActive = false;
	}
	else if (!ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing())
	{
		m_DragEditActive = false;
		m_LastIdleSnapshot = CaptureSnapshot();
	}
}

