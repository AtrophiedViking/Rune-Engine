#include "ClientLayer.h"
#include "Application-Client.h"
#include "Window.h"
#include "Platform/FileDialog.h"
#include "Assets/ProjectFile.h"
#include "Renderer/Core/PipelineManager.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Renderer/VulkanRenderer.h"
#include "Physics/PhysicsWorld.h"
#include "log/log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>

void ClientLayer::RenderMenuBar()
{
	if (!ImGui::BeginMainMenuBar())
		return;

	if (ImGui::BeginMenu("File"))
	{
		if (ImGui::MenuItem("New Scene"))
		{
			m_History.Begin(m_Scene, m_SelectedEntity);
			CreateDefaultScene();
			SelectFirstEntity();
			m_History.Commit(m_Scene, m_SelectedEntity);
			RUNE_INFO("Created new scene in project '{}'", m_ProjectName);
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Open Project...", "Ctrl+O"))
			OpenProject();
		if (ImGui::MenuItem("Save Project", "Ctrl+S"))
			SaveProject(false);
		if (ImGui::MenuItem("Save Project As...", "Ctrl+Shift+S"))
			SaveProject(true);
		ImGui::Separator();
		if (ImGui::MenuItem("Exit"))
			Rune::Application::Get().Stop();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Edit"))
	{
		if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_History.CanUndo()))
			UndoScene();
		if (ImGui::MenuItem("Redo", "Ctrl+Y", false, m_History.CanRedo()))
			RedoScene();
		ImGui::Separator();
		if (ImGui::BeginMenu("Theme"))
		{
			Rune::Gui* gui = GetOwner() ? &GetOwner()->GuiGet() : nullptr;

			// Keep the dropdown open while previewing options.
			if (ImGui::BeginMenu("Colors"))
			{
				const Rune::GuiColorPalette current = gui ? gui->ColorPaletteGet() : Rune::GuiColorPalette::Dark;
				ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
				for (uint32_t i = 0; i < static_cast<uint32_t>(Rune::GuiColorPalette::Count); ++i)
				{
					const auto palette = static_cast<Rune::GuiColorPalette>(i);
					if (palette == Rune::GuiColorPalette::Custom)
						continue;
					if (ImGui::MenuItem(Rune::GuiColorPaletteName(palette), nullptr, palette == current) && gui)
						gui->ColorPaletteSet(palette);
				}
				ImGui::Separator();
				bool customizeChecked = m_ShowThemeCustomize;
				if (ImGui::MenuItem("Customize...", nullptr, &customizeChecked))
				{
					m_ShowThemeCustomize = customizeChecked;
					if (customizeChecked && gui)
						gui->CustomPaletteActivate();
				}
				ImGui::PopItemFlag();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Style"))
			{
				const Rune::GuiStylePreset current = gui ? gui->StylePresetGet() : Rune::GuiStylePreset::Default;
				ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
				for (uint32_t i = 0; i < static_cast<uint32_t>(Rune::GuiStylePreset::Count); ++i)
				{
					const auto style = static_cast<Rune::GuiStylePreset>(i);
					if (ImGui::MenuItem(Rune::GuiStylePresetName(style), nullptr, style == current) && gui)
						gui->StylePresetSet(style);
				}
				ImGui::PopItemFlag();
				ImGui::EndMenu();
			}
			ImGui::EndMenu();
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Gameplay Source (C++)"))
			OpenGameplaySource();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("View"))
	{
		// Toggleable view options keep the dropdown open so several panels can be toggled at once.
		ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
		ImGui::MenuItem("Scene Graph", nullptr, &m_ShowSceneGraph);
		ImGui::MenuItem("Viewport", nullptr, &m_ShowViewport);
		ImGui::MenuItem("Inspector", nullptr, &m_ShowInspector);
		ImGui::MenuItem("Physics", nullptr, &m_ShowPhysicsPanel);
		ImGui::MenuItem("Console", nullptr, &m_ShowConsole);
		ImGui::MenuItem("Asset Drawer", nullptr, &m_ShowAssetDrawer);
		ImGui::MenuItem("Script Editor", nullptr, &m_ShowScriptEditor);
		ImGui::MenuItem("Node Editor", nullptr, &m_ShowNodeEditor);
		ImGui::MenuItem("Transform Gizmo", nullptr, &m_ShowGizmo);
		ImGui::PopItemFlag();
		ImGui::Separator();
		if (ImGui::MenuItem("Frame Selected", "F"))
			FrameSelectedInViewport();
		bool orthographic = m_EditorCamera.OrthographicGet();
		ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
		if (ImGui::MenuItem("Orthographic View", "Numpad 5", &orthographic))
			m_EditorCamera.ToggleOrthographic();
		ImGui::PopItemFlag();
		if (ImGui::MenuItem("Reset Viewport Camera"))
			m_EditorCamera.Reset();
		ImGui::Separator();
		if (ImGui::MenuItem("Reset Layout"))
			m_ResetLayoutRequested = true;
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Renderer"))
	{
		if (ImGui::BeginMenu("Lighting Method"))
		{
			const Rune::LightingMethod current = m_ViewportRenderer
				? m_ViewportRenderer->LightingMethodGet()
				: Rune::LightingMethod::PBR;
			for (uint32_t i = 0; i < static_cast<uint32_t>(Rune::LightingMethod::Count); ++i)
			{
				const auto method = static_cast<Rune::LightingMethod>(i);
				if (ImGui::MenuItem(Rune::LightingMethodName(method), nullptr, method == current) && m_ViewportRenderer)
					m_ViewportRenderer->LightingMethodSet(method);
			}
			ImGui::EndMenu();
		}

		// Toggleable render options keep the dropdown open.
		ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
		bool fullBsdf = m_ViewportRenderer && m_ViewportRenderer->LightingMethodGet() == Rune::LightingMethod::FullBSDF;
		if (ImGui::MenuItem("Full BSDF Pipeline", nullptr, &fullBsdf) && m_ViewportRenderer)
			m_ViewportRenderer->LightingMethodSet(fullBsdf ? Rune::LightingMethod::FullBSDF : Rune::LightingMethod::PBR);

		bool globalIllumination = m_ViewportRenderer && m_ViewportRenderer->GlobalIlluminationGet();
		if (ImGui::MenuItem("Global Illumination (SSR + SSGI)", nullptr, &globalIllumination) && m_ViewportRenderer)
			m_ViewportRenderer->GlobalIlluminationSet(globalIllumination);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Screen-space ray-marched indirect lighting and reflections layered on top of IBL");
		ImGui::PopItemFlag();

		ImGui::Separator();
		RenderPhysicsDebugMenu();
		ImGui::Separator();

		auto* pipelineManager = Rune::Application::Get().RendererGet().PipelineManagerGet();
		auto* lightingPipeline = pipelineManager ? pipelineManager->LightingPipelineGet() : nullptr;
		auto* debugPipeline = pipelineManager ? pipelineManager->GetPipeline(Rune::PipelineType::Debug) : nullptr;
		const bool lightingReady = lightingPipeline && lightingPipeline->IsValid();
		const bool activeReady = lightingReady && m_ViewportRenderer &&
			lightingPipeline->PipelineGet(m_ViewportRenderer->LightingMethodGet()) != VK_NULL_HANDLE;
		ImGui::TextDisabled("Lighting: %s", lightingReady ? "Ready" : "Unavailable");
		ImGui::TextDisabled("Active: %s", activeReady ? "Ready" : "Unavailable");
		ImGui::TextDisabled("Debug: %s", debugPipeline && debugPipeline->IsValid() ? "Ready" : "Unavailable");
		ImGui::EndMenu();
	}

	ImGui::EndMainMenuBar();
}

void ClientLayer::RenderThemeCustomize()
{
	if (!m_ShowThemeCustomize)
		return;
	Rune::Gui* gui = GetOwner() ? &GetOwner()->GuiGet() : nullptr;
	if (!gui)
		return;

	ImGui::SetNextWindowSize(ImVec2(280.0f, 0.0f), ImGuiCond_FirstUseEver);
	if (ImGui::Begin("Customize Colors", &m_ShowThemeCustomize))
	{
		ImVec4 background = gui->CustomBackgroundGet();
		ImVec4 accent = gui->CustomAccentGet();
		bool changed = false;
		if (ImGui::ColorEdit3("Background", &background.x))
			changed = true;
		if (ImGui::ColorEdit3("Accent", &accent.x))
			changed = true;
		if (changed)
			gui->CustomColorsSet(background, accent);

		ImGui::Spacing();
		if (ImGui::Button("Reset"))
			gui->CustomColorsReset();
		ImGui::SameLine();
		ImGui::TextDisabled("Changes apply live and persist");
	}
	ImGui::End();
}

void ClientLayer::RenderPhysicsDebugMenu()
{
	if (!ImGui::BeginMenu("Physics Debug"))
		return;

	ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
	ImGui::MenuItem("Enabled", nullptr, &m_PhysicsDebugSettings.Enabled);

	ImGui::BeginDisabled(!m_PhysicsDebugSettings.Enabled);
	ImGui::MenuItem("Bones", nullptr, &m_PhysicsDebugSettings.Bones);
	ImGui::MenuItem("Colliders", nullptr, &m_PhysicsDebugSettings.Colliders);
	ImGui::MenuItem("Bone Colliders", nullptr, &m_PhysicsDebugSettings.BoneColliders);
	ImGui::MenuItem("Constraints", nullptr, &m_PhysicsDebugSettings.Constraints);
	ImGui::MenuItem("Constraint Axes", nullptr, &m_PhysicsDebugSettings.ConstraintAxes);
	ImGui::MenuItem("IK Links", nullptr, &m_PhysicsDebugSettings.IkLinks);
	ImGui::MenuItem("Sockets", nullptr, &m_PhysicsDebugSettings.Sockets);
	ImGui::MenuItem("Rig Constraints", nullptr, &m_PhysicsDebugSettings.RigConstraints);
	ImGui::MenuItem("Solver Bones", nullptr, &m_PhysicsDebugSettings.SolverBones);
	ImGui::MenuItem("Control Shapes", nullptr, &m_PhysicsDebugSettings.ControlShapes);
	ImGui::MenuItem("Character Controllers", nullptr, &m_PhysicsDebugSettings.CharacterControllers);
	ImGui::MenuItem("Character Debug", nullptr, &m_PhysicsDebugSettings.CharacterDebug);
	ImGui::EndDisabled();
	ImGui::PopItemFlag();

	ImGui::Separator();
	if (ImGui::MenuItem("Reset Settings"))
		m_PhysicsDebugSettings = {};

	ImGui::EndMenu();
}

namespace
{
	constexpr unsigned LayoutBitSceneGraph = 1u << 0;
	constexpr unsigned LayoutBitViewport = 1u << 1;
	constexpr unsigned LayoutBitInspector = 1u << 2;
	constexpr unsigned LayoutBitConsole = 1u << 3;
	constexpr unsigned LayoutBitAssetDrawer = 1u << 4;
	constexpr unsigned LayoutBitScriptEditor = 1u << 5;
	constexpr unsigned LayoutBitNodeEditor = 1u << 6;
	constexpr unsigned LayoutBitPhysics = 1u << 9;
	constexpr unsigned LayoutBitAll = LayoutBitSceneGraph | LayoutBitViewport | LayoutBitInspector |
		LayoutBitConsole | LayoutBitAssetDrawer | LayoutBitScriptEditor | LayoutBitNodeEditor | LayoutBitPhysics;

	std::string TrimLayoutText(const std::string& text)
	{
		const size_t begin = text.find_first_not_of(" \t\r\n");
		if (begin == std::string::npos)
			return {};
		const size_t end = text.find_last_not_of(" \t\r\n");
		return text.substr(begin, end - begin + 1);
	}

	std::string SanitizeLayoutName(const std::string& text)
	{
		std::string clean = TrimLayoutText(text);
		for (char& c : clean)
		{
			if (c == '|' || c == '\n' || c == '\r')
				c = ' ';
		}
		return clean;
	}
}

unsigned ClientLayer::LayoutVisibilityMaskGet() const
{
	return (m_ShowSceneGraph ? LayoutBitSceneGraph : 0u) |
		(m_ShowViewport ? LayoutBitViewport : 0u) |
		(m_ShowInspector ? LayoutBitInspector : 0u) |
		(m_ShowConsole ? LayoutBitConsole : 0u) |
		(m_ShowAssetDrawer ? LayoutBitAssetDrawer : 0u) |
		(m_ShowScriptEditor ? LayoutBitScriptEditor : 0u) |
		(m_ShowNodeEditor ? LayoutBitNodeEditor : 0u) |
		(m_ShowPhysicsPanel ? LayoutBitPhysics : 0u);
}

void ClientLayer::LayoutVisibilityApply(unsigned mask)
{
	m_ShowSceneGraph = (mask & LayoutBitSceneGraph) != 0;
	m_ShowViewport = (mask & LayoutBitViewport) != 0;
	m_ShowInspector = (mask & LayoutBitInspector) != 0;
	m_ShowConsole = (mask & LayoutBitConsole) != 0;
	m_ShowAssetDrawer = (mask & LayoutBitAssetDrawer) != 0;
	m_ShowScriptEditor = (mask & LayoutBitScriptEditor) != 0;
	m_ShowNodeEditor = (mask & LayoutBitNodeEditor) != 0;
	m_ShowPhysicsPanel = (mask & LayoutBitPhysics) != 0;
}

std::string ClientLayer::LayoutsFilePathGet() const
{
	if (!m_ProjectDirectory.empty())
		return (Rune::ProjectLayoutsDirectoryGet(m_ProjectDirectory) / "imgui.layouts").string();
	std::string layoutFile = "imgui.ini";
	if (GetOwner())
	{
		const std::string& configured = GetOwner()->GuiGet().LayoutFileGet();
		if (!configured.empty())
			layoutFile = configured;
	}
	const std::filesystem::path layoutPath(layoutFile);
	const std::filesystem::path parent = layoutPath.parent_path();
	return (parent.empty() ? std::filesystem::path("imgui.layouts") : parent / "imgui.layouts").string();
}

void ClientLayer::LoadLayouts()
{
	m_Layouts.clear();
	m_ActiveLayout = 0;
	m_NextLayoutId = 2;

	std::vector<Layout> saved;
	uint32_t activeId = 0;
	std::ifstream in(LayoutsFilePathGet());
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
		if (key == "NextId")
		{
			try { m_NextLayoutId = std::max<uint32_t>(2, static_cast<uint32_t>(std::stoul(value))); }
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
				std::string name = SanitizeLayoutName(value.substr(second + 1));
				if (name.empty())
					name = "Layout";
				bool duplicate = false;
				for (const Layout& existing : saved)
					duplicate |= existing.Id == id;
				if (!duplicate)
				{
					Layout layout;
					layout.Id = id;
					layout.Name = name;
					layout.VisibilityMask = mask & LayoutBitAll;
					saved.push_back(layout);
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
				LayoutDockNode node;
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
			LayoutDockNode node;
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

	if (saved.empty())
	{
		// First launch: seed the built-in layouts (stable ids 0 = Scene, 1 = Animation).
		Layout scene;
		scene.Id = 0;
		scene.Name = "Scene";
		scene.VisibilityMask = LayoutBitSceneGraph | LayoutBitViewport | LayoutBitInspector | LayoutBitConsole |
			LayoutBitAssetDrawer | LayoutBitScriptEditor | LayoutBitNodeEditor;
		saved.push_back(scene);
		Layout animation;
		animation.Id = 1;
		animation.Name = "Animation";
		animation.VisibilityMask = LayoutBitSceneGraph | LayoutBitViewport | LayoutBitInspector | LayoutBitPhysics;
		saved.push_back(animation);
	}

	m_Layouts = std::move(saved);
	for (const Layout& layout : m_Layouts)
		m_NextLayoutId = std::max<uint32_t>(m_NextLayoutId, layout.Id + 1);
	for (size_t i = 0; i < m_Layouts.size(); ++i)
	{
		if (m_Layouts[i].Id == activeId)
		{
			m_ActiveLayout = i;
			break;
		}
	}
	LayoutVisibilityApply(m_Layouts[m_ActiveLayout].VisibilityMask);
}

void ClientLayer::SaveLayouts()
{
	if (m_Layouts.empty())
		return;
	const std::string path = LayoutsFilePathGet();
	std::error_code ec;
	const std::filesystem::path parent = std::filesystem::path(path).parent_path();
	if (!parent.empty())
		std::filesystem::create_directories(parent, ec);
	std::ofstream out(path, std::ios::trunc);
	if (!out)
	{
		RUNE_WARN("Failed to save layouts to {}", path);
		return;
	}
	out << "NextId=" << m_NextLayoutId << "\n";
	const size_t activeIndex = std::min(m_ActiveLayout, m_Layouts.size() - 1);
	out << "ActiveId=" << m_Layouts[activeIndex].Id << "\n";
	for (const Layout& layout : m_Layouts)
	{
		out << "Layout=" << layout.Id << "|" << layout.VisibilityMask << "|" << SanitizeLayoutName(layout.Name) << "\n";
		for (const LayoutDockNode& node : layout.DockNodes)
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
				for (size_t i = 0; i < node.Windows.size(); ++i)
				{
					if (i > 0)
						out << ",";
					out << node.Windows[i];
				}
				out << "\n";
			}
		}
	}
}

void ClientLayer::CaptureLayoutDock(size_t layoutIndex)
{
	if (layoutIndex >= m_Layouts.size())
		return;
	ImGuiDockNode* root = ImGui::DockBuilderGetNode(WorkspaceDockSpaceIdGet(layoutIndex));
	if (!root)
		return;

	std::vector<LayoutDockNode> nodes;
	std::function<int(ImGuiDockNode*)> capture = [&](ImGuiDockNode* node) -> int
	{
		const int index = static_cast<int>(nodes.size());
		nodes.emplace_back();
		if (node->ChildNodes[0] && node->ChildNodes[1])
		{
			const int axis = node->SplitAxis == ImGuiAxis_X ? 0 : 1;
			const float firstSize = std::max(0.0f, node->ChildNodes[0]->SizeRef[axis]);
			const float secondSize = std::max(0.0f, node->ChildNodes[1]->SizeRef[axis]);
			const float total = firstSize + secondSize;
			LayoutDockNode split;
			split.Split = true;
			split.Horizontal = node->SplitAxis == ImGuiAxis_X;
			split.Ratio = std::clamp(total > 0.0f ? firstSize / total : 0.5f, 0.05f, 0.95f);
			nodes[index] = split;
			const int first = capture(node->ChildNodes[0]);
			const int second = capture(node->ChildNodes[1]);
			nodes[index].First = first;
			nodes[index].Second = second;
		}
		else
		{
			for (int w = 0; w < node->Windows.Size; ++w)
				nodes[index].Windows.push_back(node->Windows[w]->Name);
		}
		return index;
	};
	capture(root);

	// Hidden panels are removed from their dock node's window list by ImGui
	// while the node itself stays in the tree. Keep their saved placement when
	// the tree structure still lines up with the previous capture.
	const std::vector<LayoutDockNode>& previous = m_Layouts[layoutIndex].DockNodes;
	if (previous.size() == nodes.size())
	{
		bool compatible = true;
		for (size_t i = 0; i < nodes.size(); ++i)
			compatible &= previous[i].Split == nodes[i].Split;
		if (compatible)
		{
			for (size_t i = 0; i < nodes.size(); ++i)
			{
				if (nodes[i].Split)
					continue;
				for (const std::string& window : previous[i].Windows)
				{
					if (std::find(nodes[i].Windows.begin(), nodes[i].Windows.end(), window) == nodes[i].Windows.end())
						nodes[i].Windows.push_back(window);
				}
			}
		}
	}
	m_Layouts[layoutIndex].DockNodes = std::move(nodes);
}

bool ClientLayer::ApplyLayoutDock(size_t layoutIndex)
{
	if (layoutIndex >= m_Layouts.size() || m_Layouts[layoutIndex].DockNodes.empty())
		return false;
	const std::vector<LayoutDockNode>& nodes = m_Layouts[layoutIndex].DockNodes;
	const ImGuiID dockSpaceId = WorkspaceDockSpaceIdGet(layoutIndex);
	ImGui::DockBuilderRemoveNode(dockSpaceId);
	ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(dockSpaceId, ImGui::GetMainViewport()->WorkSize);
	std::function<void(ImGuiID, int)> apply = [&](ImGuiID nodeId, int index)
	{
		if (index < 0 || index >= static_cast<int>(nodes.size()))
			return;
		const LayoutDockNode& node = nodes[index];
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

void ClientLayer::EnsurePanelsInDockSpace()
{
	const ImGuiID dockSpaceId = WorkspaceDockSpaceIdGet(m_ActiveLayout);
	ImGuiDockNode* root = ImGui::DockBuilderGetNode(dockSpaceId);
	if (!root)
		return;
	const struct PanelInfo
	{
		const char* Name;
		bool Visible;
	};
	const PanelInfo panels[] = {
		{ "Scene Graph", m_ShowSceneGraph },
		{ "Viewport", m_ShowViewport },
		{ "Inspector", m_ShowInspector },
		{ "Console", m_ShowConsole },
		{ "Asset Drawer", m_ShowAssetDrawer },
		{ "Script Editor", m_ShowScriptEditor },
		{ "Node Editor", m_ShowNodeEditor },
		{ "Physics", m_ShowPhysicsPanel },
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
		// Panel is not part of this layout's dock tree (e.g. it was never shown
		// in this layout): attach it to the bottom tab group when one exists,
		// otherwise the right column or the central node.
		ImGuiDockNode* target = nullptr;
		if (!target)
			target = findNodeWithWindow(root, "Console");
		if (!target)
			target = findNodeWithWindow(root, "Asset Drawer");
		if (!target)
			target = findNodeWithWindow(root, "Inspector");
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

void ClientLayer::SyncActiveLayoutMask()
{
	if (m_ActiveLayout >= m_Layouts.size())
		return;
	const unsigned mask = LayoutVisibilityMaskGet();
	if (m_Layouts[m_ActiveLayout].VisibilityMask != mask)
	{
		m_Layouts[m_ActiveLayout].VisibilityMask = mask;
		SaveLayouts();
	}
}

void ClientLayer::AddLayout(const std::string& name)
{
	std::string clean = SanitizeLayoutName(name);
	if (clean.empty())
		clean = "Layout";
	std::string unique = clean;
	for (unsigned suffix = 2;; ++suffix)
	{
		bool taken = false;
		for (const Layout& layout : m_Layouts)
			taken |= layout.Name == unique;
		if (!taken)
			break;
		unique = clean + " (" + std::to_string(suffix) + ")";
	}
	CaptureLayoutDock(m_ActiveLayout);
	Layout layout;
	layout.Id = m_NextLayoutId++;
	layout.Name = unique;
	layout.VisibilityMask = LayoutVisibilityMaskGet();
	layout.DockNodes = m_Layouts[m_ActiveLayout].DockNodes;
	m_Layouts.push_back(std::move(layout));
	m_ActiveLayout = m_Layouts.size() - 1;
	m_LayoutDirty = true;
	m_LayoutInitialized = true;
	m_GuiInput.ResetDrag();
	m_FocusViewportRequested = true;
	SaveLayouts();
	RUNE_INFO("Created layout '{}'", unique);
}

void ClientLayer::RenameLayout(size_t layoutIndex, const std::string& name)
{
	if (layoutIndex >= m_Layouts.size())
		return;
	const std::string clean = SanitizeLayoutName(name);
	if (clean.empty() || clean == m_Layouts[layoutIndex].Name)
		return;
	std::string unique = clean;
	for (unsigned suffix = 2;; ++suffix)
	{
		bool taken = false;
		for (size_t i = 0; i < m_Layouts.size(); ++i)
			taken |= i != layoutIndex && m_Layouts[i].Name == unique;
		if (!taken)
			break;
		unique = clean + " (" + std::to_string(suffix) + ")";
	}
	RUNE_INFO("Renamed layout '{}' to '{}'", m_Layouts[layoutIndex].Name, unique);
	m_Layouts[layoutIndex].Name = unique;
	SaveLayouts();
}

void ClientLayer::DeleteLayout(size_t layoutIndex)
{
	if (layoutIndex >= m_Layouts.size() || m_Layouts.size() <= 1)
		return;
	const std::string name = m_Layouts[layoutIndex].Name;
	m_Layouts.erase(m_Layouts.begin() + static_cast<std::ptrdiff_t>(layoutIndex));
	if (m_ActiveLayout == layoutIndex)
	{
		m_ActiveLayout = std::min(layoutIndex, m_Layouts.size() - 1);
		LayoutVisibilityApply(m_Layouts[m_ActiveLayout].VisibilityMask);
		m_LayoutDirty = true;
		m_GuiInput.ResetDrag();
		m_FocusViewportRequested = true;
	}
	else if (m_ActiveLayout > layoutIndex)
		--m_ActiveLayout;
	SaveLayouts();
	RUNE_INFO("Closed layout '{}'", name);
}

ImGuiID ClientLayer::WorkspaceDockSpaceIdGet(size_t layoutIndex) const
{
	const uint32_t layoutId = layoutIndex < m_Layouts.size()
		? m_Layouts[layoutIndex].Id
		: static_cast<uint32_t>(layoutIndex);
	return Rune::Gui::MainDockSpaceId + static_cast<ImGuiID>(layoutId);
}

const char* ClientLayer::WorkspaceNameGet(size_t layoutIndex) const
{
	return layoutIndex < m_Layouts.size() ? m_Layouts[layoutIndex].Name.c_str() : "Layout";
}

void ClientLayer::ApplyWorkspaceDefaults(size_t layoutIndex)
{
	m_ShowViewport = true;
	m_ShowInspector = true;
	m_ShowSceneGraph = true;
	m_ShowAssetDrawer = true;
	m_ShowScriptEditor = true;
	m_ShowNodeEditor = true;
	m_ShowGizmo = true;
	m_ShowPhysicsPanel = false;
	const bool animation = layoutIndex < m_Layouts.size() && m_Layouts[layoutIndex].Id == 1;
	if (animation)
	{
		m_ShowConsole = false;
		m_ShowAssetDrawer = false;
		m_ShowPhysicsPanel = true;
	}
	else
	{
		m_ShowConsole = true;
	}
	if (layoutIndex < m_Layouts.size())
	{
		m_Layouts[layoutIndex].VisibilityMask = LayoutVisibilityMaskGet();
		m_Layouts[layoutIndex].DockNodes.clear();
	}
}

void ClientLayer::SwitchWorkspace(size_t layoutIndex)
{
	if (layoutIndex >= m_Layouts.size() || layoutIndex == m_ActiveLayout)
		return;

	CaptureLayoutDock(m_ActiveLayout);
	m_ActiveLayout = layoutIndex;
	LayoutVisibilityApply(m_Layouts[layoutIndex].VisibilityMask);
	m_LayoutDirty = true;
	m_GuiInput.ResetDrag();
	m_FocusViewportRequested = true;
	SaveLayouts();
	RUNE_INFO("Switched layout to '{}'", WorkspaceNameGet(layoutIndex));
}

void ClientLayer::RenderWorkspaceRibbon()
{
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
	const float ribbonPadding = 3.0f;
	const float ribbonHeight = ImGui::GetFrameHeight() + ribbonPadding * 2.0f;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, ribbonPadding));
	const bool open = ImGui::BeginViewportSideBar("##WorkspaceRibbon", ImGui::GetMainViewport(), ImGuiDir_Up,
		ribbonHeight, flags);
	if (!open)
	{
		ImGui::End();
		ImGui::PopStyleVar();
		return;
	}

	ImGui::AlignTextToFramePadding();
	ImGui::TextDisabled("Layouts");
	ImGui::SameLine();

	size_t deleteIndex = m_Layouts.size();
	for (size_t i = 0; i < m_Layouts.size(); ++i)
	{
		Layout& layout = m_Layouts[i];
		const bool active = i == m_ActiveLayout;
		ImGui::PushID(static_cast<int>(layout.Id));
		if (active)
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
		if (ImGui::Button(layout.Name.c_str()) && !active)
			SwitchWorkspace(i);
		if (active)
			ImGui::PopStyleColor();
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
		{
			std::snprintf(m_LayoutNameBuffer, sizeof(m_LayoutNameBuffer), "%s", m_Layouts[i].Name.c_str());
			ImGui::OpenPopup("LayoutContext");
		}
		if (ImGui::BeginPopup("LayoutContext"))
		{
			ImGui::TextDisabled("Rename Layout");
			ImGui::SetNextItemWidth(180.0f);
			const bool submitted = ImGui::InputText("##LayoutName", m_LayoutNameBuffer, sizeof(m_LayoutNameBuffer),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
			const bool edited = ImGui::IsItemDeactivatedAfterEdit();
			if (submitted || edited)
				RenameLayout(i, m_LayoutNameBuffer);
			if (submitted)
				ImGui::CloseCurrentPopup();
			ImGui::Separator();
			if (ImGui::MenuItem("Close Layout", nullptr, false, m_Layouts.size() > 1))
				deleteIndex = i;
			ImGui::EndPopup();
		}
		ImGui::PopID();
		ImGui::SameLine();
	}

	if (deleteIndex < m_Layouts.size())
	{
		DeleteLayout(deleteIndex);
		m_LayoutNameBuffer[0] = '\0';
	}

	if (!m_AddingLayout)
	{
		if (ImGui::Button("+"))
		{
			m_AddingLayout = true;
			m_FocusLayoutName = true;
			std::snprintf(m_LayoutNameBuffer, sizeof(m_LayoutNameBuffer), "Layout %u", m_NextLayoutId);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("New layout — type a name and press Enter");
	}
	else
	{
		ImGui::SetNextItemWidth(150.0f);
		if (m_FocusLayoutName)
		{
			ImGui::SetKeyboardFocusHere();
			m_FocusLayoutName = false;
		}
		const bool submitted = ImGui::InputText("##NewLayoutName", m_LayoutNameBuffer, sizeof(m_LayoutNameBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (submitted)
		{
			AddLayout(m_LayoutNameBuffer);
			m_AddingLayout = false;
			m_LayoutNameBuffer[0] = '\0';
		}
		else if (ImGui::IsItemDeactivated())
		{
			// Clicked away or cancelled: discard the pending layout.
			m_AddingLayout = false;
			m_LayoutNameBuffer[0] = '\0';
		}
	}

	ImGui::End();
	ImGui::PopStyleVar();
}

void ClientLayer::BuildWorkspaceLayout(size_t layoutIndex, bool force)
{
	const ImGuiID dockSpaceId = WorkspaceDockSpaceIdGet(layoutIndex);
	if (!force && ImGui::DockBuilderGetNode(dockSpaceId) != nullptr)
		return;

	const bool animation = layoutIndex < m_Layouts.size() && m_Layouts[layoutIndex].Id == 1;
	const float leftRatio = 0.20f;
	const float rightRatio = animation ? 0.34f : 0.32f;
	const float bottomRatio = animation ? 0.42f : 0.28f;
	const bool rightLowerVisible = m_ShowPhysicsPanel;
	const bool bottomVisible = m_ShowConsole || m_ShowAssetDrawer || m_ShowScriptEditor || m_ShowNodeEditor;

	ImGui::DockBuilderRemoveNode(dockSpaceId);
	ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(dockSpaceId, ImGui::GetMainViewport()->WorkSize);

	if (m_ShowViewport)
	{
		ImGuiID viewportNode = dockSpaceId;

		if (m_ShowSceneGraph)
		{
			ImGuiID leftNode = 0;
			ImGui::DockBuilderSplitNode(viewportNode, ImGuiDir_Left, leftRatio, &leftNode, &viewportNode);
			ImGui::DockBuilderDockWindow("Scene Graph", leftNode);
		}

		if (m_ShowInspector || rightLowerVisible)
		{
			ImGuiID rightNode = 0;
			ImGui::DockBuilderSplitNode(viewportNode, ImGuiDir_Right, rightRatio, &rightNode, &viewportNode);
			ImGuiID rightLowerNode = 0;
			if (m_ShowInspector && rightLowerVisible)
			{
				ImGui::DockBuilderSplitNode(rightNode, ImGuiDir_Down, 0.44f, &rightLowerNode, &rightNode);
				ImGui::DockBuilderDockWindow("Inspector", rightNode);
			}
			else if (m_ShowInspector)
			{
				ImGui::DockBuilderDockWindow("Inspector", rightNode);
			}
			else
			{
				rightLowerNode = rightNode;
			}
			if (rightLowerVisible)
				ImGui::DockBuilderDockWindow("Physics", rightLowerNode);
		}

		if (bottomVisible)
		{
			ImGuiID bottomNode = 0;
			ImGui::DockBuilderSplitNode(viewportNode, ImGuiDir_Down, bottomRatio, &bottomNode, &viewportNode);
			if (m_ShowConsole)
				ImGui::DockBuilderDockWindow("Console", bottomNode);
			if (m_ShowAssetDrawer)
				ImGui::DockBuilderDockWindow("Asset Drawer", bottomNode);
			if (m_ShowScriptEditor)
				ImGui::DockBuilderDockWindow("Script Editor", bottomNode);
			if (m_ShowNodeEditor)
				ImGui::DockBuilderDockWindow("Node Editor", bottomNode);
		}

		ImGui::DockBuilderDockWindow("Viewport", viewportNode);
	}
	else
	{
		if (m_ShowSceneGraph)
			ImGui::DockBuilderDockWindow("Scene Graph", dockSpaceId);
		if (m_ShowInspector)
			ImGui::DockBuilderDockWindow("Inspector", dockSpaceId);
		if (m_ShowPhysicsPanel)
			ImGui::DockBuilderDockWindow("Physics", dockSpaceId);
		if (m_ShowConsole)
			ImGui::DockBuilderDockWindow("Console", dockSpaceId);
		if (m_ShowAssetDrawer)
			ImGui::DockBuilderDockWindow("Asset Drawer", dockSpaceId);
		if (m_ShowScriptEditor)
			ImGui::DockBuilderDockWindow("Script Editor", dockSpaceId);
		if (m_ShowNodeEditor)
			ImGui::DockBuilderDockWindow("Node Editor", dockSpaceId);
	}
	ImGui::DockBuilderFinish(dockSpaceId);
}

void ClientLayer::OpenProject()
{
	std::filesystem::path picked;
	if (!Rune::FolderDialogPick(picked))
		return;

	std::string error;
	if (!Rune::ProjectFileExists(picked))
	{
		RUNE_ERROR("No {} found in '{}'", Rune::ProjectFileName, picked.string());
		return;
	}
	if (!LoadProjectFromDirectory(picked, error))
	{
		RUNE_ERROR("Failed to open project '{}': {}", picked.string(), error);
		return;
	}
	RUNE_INFO("Opened project '{}' from {}", m_ProjectName, m_ProjectDirectory.string());
}

void ClientLayer::SaveProject(bool saveAs)
{
	std::filesystem::path directory = m_ProjectDirectory;
	if (saveAs || directory.empty())
	{
		std::filesystem::path picked;
		if (!Rune::FolderDialogPick(picked))
			return;
		directory = picked;
	}

	std::string error;
	std::string name;
	if (!Rune::ProjectSave(m_Scene, Rune::Application::Get().AssetRegistryGet(), directory, error, &name))
	{
		RUNE_ERROR("Failed to save project to '{}': {}", directory.string(), error);
		return;
	}

	std::error_code ec;
	const std::filesystem::path canonical = std::filesystem::weakly_canonical(directory, ec);
	const std::filesystem::path savedDirectory = ec ? directory.lexically_normal() : canonical;
	const bool changedProject = m_ProjectDirectory.empty() || savedDirectory != m_ProjectDirectory;
	m_ProjectDirectory = savedDirectory;
	m_ProjectName = name;
	if (changedProject)
	{
		// Reload the freshly saved project so models, scripts and layouts all
		// resolve against the new project folder.
		std::string reloadError;
		if (!LoadProjectFromDirectory(savedDirectory, reloadError))
			RUNE_WARN("Project saved to '{}' but reload failed: {}", savedDirectory.string(), reloadError);
	}
	RUNE_INFO("Saved project '{}' to {}", m_ProjectName, m_ProjectDirectory.string());
}

