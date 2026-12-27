#include "NodeEditorPanel.h"
#include "ScriptEditorPanel.h"
#include "imgui.h"
#include "log/log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>

namespace Rune
{
	namespace
	{
		constexpr float NodeWidth = 190.0f;
		constexpr float NodeTitleHeight = 26.0f;
		constexpr float NodeRowHeight = 20.0f;
		constexpr float NodeBottomPadding = 8.0f;
		constexpr float PinRadius = 5.5f;
		constexpr float PinHitRadius = 10.0f;

		struct NodeGeometry
		{
			ImVec2 Min;
			ImVec2 Size;
			float TitleHeight = 0.0f;
			float RowHeight = 0.0f;
		};

		struct PinHit
		{
			std::uint32_t Node = 0;
			int Pin = -1;
			bool IsOutput = false;
			bool Valid() const { return Node != 0 && Pin >= 0; }
		};

		ScriptNode* NodeFind(ScriptAsset& script, std::uint32_t id)
		{
			for (ScriptNode& node : script.Nodes)
			{
				if (node.Id == id)
					return &node;
			}
			return nullptr;
		}

		const ScriptNode* NodeFind(const ScriptAsset& script, std::uint32_t id)
		{
			for (const ScriptNode& node : script.Nodes)
			{
				if (node.Id == id)
					return &node;
			}
			return nullptr;
		}

		std::uint32_t NextNodeIdGet(const ScriptAsset& script)
		{
			std::uint32_t next = 1;
			for (const ScriptNode& node : script.Nodes)
				next = (std::max)(next, node.Id + 1);
			return next;
		}

		void NodeDelete(ScriptAsset& script, std::uint32_t id)
		{
			std::erase_if(script.Nodes, [&](const ScriptNode& node) { return node.Id == id; });
			std::erase_if(script.Links,
				[&](const ScriptLink& link) { return link.FromNode == id || link.ToNode == id; });
		}

		void LinkAdd(ScriptAsset& script, const ScriptLink& link)
		{
			const bool duplicate = std::any_of(script.Links.begin(), script.Links.end(),
				[&](const ScriptLink& existing) {
					return existing.FromNode == link.FromNode && existing.FromPin == link.FromPin &&
						existing.ToNode == link.ToNode && existing.ToPin == link.ToPin;
				});
			if (duplicate)
				return;
			// Input pins accept a single incoming connection.
			std::erase_if(script.Links, [&](const ScriptLink& existing) {
				return existing.ToNode == link.ToNode && existing.ToPin == link.ToPin;
			});
			script.Links.push_back(link);
		}

		int PinRowCountGet(const ScriptNode& node)
		{
			return static_cast<int>((std::max)(node.Inputs.size(), node.Outputs.size()));
		}

		NodeGeometry NodeGeometryGet(const ScriptNode& node, const ImVec2& origin, float zoom)
		{
			NodeGeometry geometry;
			geometry.TitleHeight = NodeTitleHeight * zoom;
			geometry.RowHeight = NodeRowHeight * zoom;
			const float textHeight = node.Text.empty() ? 0.0f : NodeRowHeight * zoom;
			const float height = geometry.TitleHeight + PinRowCountGet(node) * geometry.RowHeight +
				textHeight + NodeBottomPadding * zoom;
			geometry.Size = ImVec2(NodeWidth * zoom, height);
			geometry.Min = ImVec2(origin.x + node.Position.x * zoom, origin.y + node.Position.y * zoom);
			return geometry;
		}

		ImVec2 InputPinPositionGet(const NodeGeometry& geometry, int pin)
		{
			return ImVec2(geometry.Min.x, geometry.Min.y + geometry.TitleHeight + (pin + 0.5f) * geometry.RowHeight);
		}

		ImVec2 OutputPinPositionGet(const NodeGeometry& geometry, int pin)
		{
			return ImVec2(geometry.Min.x + geometry.Size.x,
				geometry.Min.y + geometry.TitleHeight + (pin + 0.5f) * geometry.RowHeight);
		}

		ImU32 NodeTitleColorGet(const std::string& type)
		{
			if (type.rfind("On ", 0) == 0)
				return IM_COL32(42, 120, 115, 255); // events
			if (type == "Branch")
				return IM_COL32(140, 98, 48, 255); // flow control
			if (type == "Number" || type == "Vector")
				return IM_COL32(98, 78, 140, 255); // values
			return IM_COL32(52, 92, 160, 255); // actions
		}

		float DistanceSquared(const ImVec2& a, const ImVec2& b)
		{
			const float dx = a.x - b.x;
			const float dy = a.y - b.y;
			return dx * dx + dy * dy;
		}

		float DistancePointSegment(const ImVec2& point, const ImVec2& a, const ImVec2& b)
		{
			const float abx = b.x - a.x;
			const float aby = b.y - a.y;
			const float lengthSquared = abx * abx + aby * aby;
			float t = lengthSquared > 0.000001f
				? ((point.x - a.x) * abx + (point.y - a.y) * aby) / lengthSquared
				: 0.0f;
			t = std::clamp(t, 0.0f, 1.0f);
			const ImVec2 closest(a.x + abx * t, a.y + aby * t);
			return std::sqrt(DistanceSquared(point, closest));
		}

		ImVec2 BezierPoint(const ImVec2& p0, const ImVec2& p1, const ImVec2& p2, const ImVec2& p3, float t)
		{
			const float u = 1.0f - t;
			const float w0 = u * u * u;
			const float w1 = 3.0f * u * u * t;
			const float w2 = 3.0f * u * t * t;
			const float w3 = t * t * t;
			return ImVec2(
				w0 * p0.x + w1 * p1.x + w2 * p2.x + w3 * p3.x,
				w0 * p0.y + w1 * p1.y + w2 * p2.y + w3 * p3.y);
		}

		float BezierDistance(const ImVec2& p0, const ImVec2& p1, const ImVec2& p2, const ImVec2& p3, const ImVec2& point)
		{
			float best = std::numeric_limits<float>::max();
			ImVec2 previous = p0;
			for (int step = 1; step <= 24; ++step)
			{
				const ImVec2 current = BezierPoint(p0, p1, p2, p3, static_cast<float>(step) / 24.0f);
				best = (std::min)(best, DistancePointSegment(point, previous, current));
				previous = current;
			}
			return best;
		}

		bool LinkEndpointsGet(const ScriptAsset& script, const ScriptLink& link, const ImVec2& origin, float zoom,
			ImVec2& start, ImVec2& controlA, ImVec2& controlB, ImVec2& end)
		{
			const ScriptNode* from = NodeFind(script, link.FromNode);
			const ScriptNode* to = NodeFind(script, link.ToNode);
			if (!from || !to)
				return false;
			if (link.FromPin < 0 || link.FromPin >= static_cast<int>(from->Outputs.size()) ||
				link.ToPin < 0 || link.ToPin >= static_cast<int>(to->Inputs.size()))
			{
				return false;
			}
			const NodeGeometry fromGeometry = NodeGeometryGet(*from, origin, zoom);
			const NodeGeometry toGeometry = NodeGeometryGet(*to, origin, zoom);
			start = OutputPinPositionGet(fromGeometry, link.FromPin);
			end = InputPinPositionGet(toGeometry, link.ToPin);
			const float handle = (std::max)(46.0f * zoom, std::fabs(end.x - start.x) * 0.5f);
			controlA = ImVec2(start.x + handle, start.y);
			controlB = ImVec2(end.x - handle, end.y);
			return true;
		}

		std::string GraphSignature(const ScriptAsset& script)
		{
			std::ostringstream out;
			out << script.Name << '\n';
			for (const ScriptNode& node : script.Nodes)
			{
				out << node.Id << '\t' << node.Type << '\t' << node.Title << '\t'
					<< node.Position.x << ',' << node.Position.y << '\t' << node.Text << '\t';
				for (const std::string& input : node.Inputs)
					out << input << ',';
				out << '\t';
				for (const std::string& output : node.Outputs)
					out << output << ',';
				out << '\n';
			}
			for (const ScriptLink& link : script.Links)
				out << link.FromNode << ':' << link.FromPin << "->" << link.ToNode << ':' << link.ToPin << '\n';
			return out.str();
		}
	}

	void NodeEditorPanel::Render(AssetRegistry& assets, bool& visible, AssetId& selectedScript)
	{
		if (!visible)
			return;

		if (!ImGui::Begin("Node Editor", &visible, ImGuiWindowFlags_NoFocusOnAppearing))
		{
			ImGui::End();
			return;
		}

		if (selectedScript != INVALID_ASSET_ID && !assets.ScriptTryGet(selectedScript))
			selectedScript = INVALID_ASSET_ID;

		ScriptComboRender(assets, selectedScript, "##NodeEditorCombo", 260.0f);
		ScriptAsset* script = assets.ScriptTryGetMutable(selectedScript);
		if (!script)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("No graph selected");
			ImGui::Separator();
			ImGui::TextWrapped("Right-click an entity in the Scene Graph and choose Add Script -> New Node Graph to create and attach a graph script.");
			ImGui::End();
			return;
		}
		if (script->Kind != ScriptKind::NodeGraph)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("[Lua]");
			ImGui::Separator();
			ImGui::TextWrapped("'%s' is a Lua script. Edit it in the Script Editor.", script->Name.c_str());
			ImGui::End();
			return;
		}
		if (m_ViewScript != script->Id)
		{
			if (ScriptAsset* previous = assets.ScriptTryGetMutable(m_ViewScript);
				previous && previous->Kind == ScriptKind::NodeGraph && previous->Dirty)
			{
				ScriptNodeGraphSourceSync(*previous);
				std::string error;
				if (!assets.ScriptSave(previous->Id, error))
					m_LastError = error;
			}
			m_ViewScript = script->Id;
			m_Pan = ImVec2(0.0f, 0.0f);
			m_Zoom = 1.0f;
			m_FitViewRequested = true;
			m_SelectedNode = 0;
			m_SelectedLink = -1;
			m_DraggingNode = 0;
			m_Linking = false;
			m_PropertyNode = 0;
			m_PropertyScript = INVALID_ASSET_ID;
			m_SaveDelay = 0.0f;
			m_LastError.clear();
		}

		const std::string beforeSignature = GraphSignature(*script);

		if (m_NameScript != script->Id || (!m_NameActive && script->Name != m_NameBuffer))
		{
			m_NameScript = script->Id;
			std::snprintf(m_NameBuffer, sizeof(m_NameBuffer), "%s", script->Name.c_str());
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(200.0f);
		if (ImGui::InputText("Name", m_NameBuffer, sizeof(m_NameBuffer)))
			script->Name = m_NameBuffer;
		m_NameActive = ImGui::IsItemActive();
		ImGui::SameLine();
		ImGui::TextDisabled("| %zu nodes, %zu links | %s", script->Nodes.size(), script->Links.size(),
			script->Dirty ? "modified" : "saved");

		if (ImGui::Button("Add Node"))
			ImGui::OpenPopup("##NodeEditorAddNode");
		if (ImGui::BeginPopup("##NodeEditorAddNode"))
		{
			ImGui::TextDisabled("Add Node");
			ImGui::Separator();
			for (const std::string& type : ScriptNodeTypesGet())
			{
				if (ImGui::MenuItem(type.c_str()))
				{
					const std::uint32_t id = NextNodeIdGet(*script);
					const std::size_t index = script->Nodes.size();
					const glm::vec2 position(
						60.0f + static_cast<float>(index % 3) * 230.0f,
						40.0f + static_cast<float>(index / 3) * 120.0f);
					script->Nodes.push_back(ScriptNodeCreate(id, type, position));
					m_SelectedNode = id;
					m_SelectedLink = -1;
				}
			}
			ImGui::EndPopup();
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Fit View"))
			m_FitViewRequested = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("Reset View"))
		{
			m_Pan = ImVec2(0.0f, 0.0f);
			m_Zoom = 1.0f;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Save"))
		{
			ScriptNodeGraphSourceSync(*script);
			std::string error;
			if (assets.ScriptSave(script->Id, error))
			{
				m_LastError.clear();
				m_SaveDelay = 0.0f;
			}
			else
			{
				m_LastError = error;
			}
		}
		if (!m_LastError.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_LastError.c_str());
		ImGui::Separator();

		const float footerHeight = ImGui::GetFrameHeightWithSpacing() + 12.0f;
		ImGui::BeginChild("##NodeCanvas", ImVec2(0.0f, -footerHeight), true,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			ImGuiIO& io = ImGui::GetIO();
			const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
			const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
			const ImVec2 canvasMax(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);
			const bool mouseInCanvas = io.MousePos.x >= canvasMin.x && io.MousePos.x <= canvasMax.x &&
				io.MousePos.y >= canvasMin.y && io.MousePos.y <= canvasMax.y;

			if (mouseInCanvas && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
			{
				m_Pan.x += io.MouseDelta.x;
				m_Pan.y += io.MouseDelta.y;
			}
			if (mouseInCanvas && io.MouseWheel != 0.0f)
			{
				const ImVec2 localMouse(io.MousePos.x - canvasMin.x, io.MousePos.y - canvasMin.y);
				const ImVec2 world(
					(io.MousePos.x - (canvasMin.x + m_Pan.x)) / m_Zoom,
					(io.MousePos.y - (canvasMin.y + m_Pan.y)) / m_Zoom);
				const float newZoom = std::clamp(m_Zoom * std::pow(1.12f, io.MouseWheel), 0.3f, 2.5f);
				m_Pan.x = localMouse.x - world.x * newZoom;
				m_Pan.y = localMouse.y - world.y * newZoom;
				m_Zoom = newZoom;
			}
			if (m_FitViewRequested)
			{
				m_FitViewRequested = false;
				if (script->Nodes.empty())
				{
					m_Pan = ImVec2(0.0f, 0.0f);
					m_Zoom = 1.0f;
				}
				else
				{
					float minX = std::numeric_limits<float>::max();
					float minY = std::numeric_limits<float>::max();
					float maxX = -std::numeric_limits<float>::max();
					float maxY = -std::numeric_limits<float>::max();
					for (const ScriptNode& node : script->Nodes)
					{
						const NodeGeometry geometry = NodeGeometryGet(node, ImVec2(0.0f, 0.0f), 1.0f);
						minX = (std::min)(minX, geometry.Min.x);
						minY = (std::min)(minY, geometry.Min.y);
						maxX = (std::max)(maxX, geometry.Min.x + geometry.Size.x);
						maxY = (std::max)(maxY, geometry.Min.y + geometry.Size.y);
					}
					const float width = (std::max)(maxX - minX, 1.0f);
					const float height = (std::max)(maxY - minY, 1.0f);
					const float availableX = (std::max)(canvasSize.x - 32.0f, 32.0f);
					const float availableY = (std::max)(canvasSize.y - 32.0f, 32.0f);
					m_Zoom = std::clamp((std::min)(availableX / width, availableY / height), 0.3f, 1.4f);
					m_Pan.x = 16.0f - minX * m_Zoom;
					m_Pan.y = 16.0f - minY * m_Zoom;
				}
			}
			const ImVec2 origin(canvasMin.x + m_Pan.x, canvasMin.y + m_Pan.y);

			ImGui::InvisibleButton("##NodeCanvasInput",
				ImVec2((std::max)(canvasSize.x, 1.0f), (std::max)(canvasSize.y, 1.0f)),
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
			const bool canvasHovered = ImGui::IsItemHovered();

			// Keyboard deletion of the selected node or link.
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput &&
				(ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)))
			{
				if (m_SelectedNode != 0)
				{
					NodeDelete(*script, m_SelectedNode);
					m_SelectedNode = 0;
					m_DraggingNode = 0;
				}
				else if (m_SelectedLink >= 0 && m_SelectedLink < static_cast<int>(script->Links.size()))
				{
					script->Links.erase(script->Links.begin() + m_SelectedLink);
					m_SelectedLink = -1;
				}
			}

			// Hit testing: pins first (topmost node wins), then node bodies, then links.
			PinHit hoveredPin;
			std::uint32_t hoveredNode = 0;
			if (canvasHovered || m_Linking)
			{
				const float pinRadiusSquared = PinHitRadius * PinHitRadius * m_Zoom * m_Zoom;
				for (int i = static_cast<int>(script->Nodes.size()) - 1; i >= 0 && !hoveredPin.Valid(); --i)
				{
					const ScriptNode& node = script->Nodes[static_cast<std::size_t>(i)];
					const NodeGeometry geometry = NodeGeometryGet(node, origin, m_Zoom);
					for (int pin = 0; pin < static_cast<int>(node.Inputs.size()); ++pin)
					{
						if (DistanceSquared(io.MousePos, InputPinPositionGet(geometry, pin)) <= pinRadiusSquared)
						{
							hoveredPin = PinHit{ node.Id, pin, false };
							break;
						}
					}
					if (hoveredPin.Valid())
						break;
					for (int pin = 0; pin < static_cast<int>(node.Outputs.size()); ++pin)
					{
						if (DistanceSquared(io.MousePos, OutputPinPositionGet(geometry, pin)) <= pinRadiusSquared)
						{
							hoveredPin = PinHit{ node.Id, pin, true };
							break;
						}
					}
				}
				for (int i = static_cast<int>(script->Nodes.size()) - 1; i >= 0; --i)
				{
					const ScriptNode& node = script->Nodes[static_cast<std::size_t>(i)];
					const NodeGeometry geometry = NodeGeometryGet(node, origin, m_Zoom);
					if (io.MousePos.x >= geometry.Min.x && io.MousePos.x <= geometry.Min.x + geometry.Size.x &&
						io.MousePos.y >= geometry.Min.y && io.MousePos.y <= geometry.Min.y + geometry.Size.y)
					{
						hoveredNode = node.Id;
						break;
					}
				}
			}

			int hoveredLink = -1;
			if ((canvasHovered || m_Linking) && hoveredNode == 0 && !hoveredPin.Valid())
			{
				float bestDistance = 9.0f * m_Zoom;
				for (int linkIndex = 0; linkIndex < static_cast<int>(script->Links.size()); ++linkIndex)
				{
					ImVec2 start, controlA, controlB, end;
					if (!LinkEndpointsGet(*script, script->Links[static_cast<std::size_t>(linkIndex)], origin, m_Zoom,
						start, controlA, controlB, end))
					{
						continue;
					}
					const float distance = BezierDistance(start, controlA, controlB, end, io.MousePos);
					if (distance < bestDistance)
					{
						bestDistance = distance;
						hoveredLink = linkIndex;
					}
				}
			}

			// Mouse interaction: selection, node dragging, link creation.
			if (canvasHovered || m_DraggingNode != 0 || m_Linking)
			{
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					if (hoveredPin.Valid())
					{
						m_Linking = true;
						m_LinkFromOutput = hoveredPin.IsOutput;
						m_LinkNode = hoveredPin.Node;
						m_LinkPin = hoveredPin.Pin;
						m_SelectedNode = 0;
						m_SelectedLink = -1;
					}
					else if (hoveredNode != 0)
					{
						m_SelectedNode = hoveredNode;
						m_SelectedLink = -1;
						m_DraggingNode = hoveredNode;
					}
					else if (hoveredLink >= 0)
					{
						m_SelectedLink = hoveredLink;
						m_SelectedNode = 0;
					}
					else
					{
						m_SelectedNode = 0;
						m_SelectedLink = -1;
					}
				}

				if (m_DraggingNode != 0)
				{
					if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
					{
						if (ScriptNode* node = NodeFind(*script, m_DraggingNode))
						{
							node->Position.x += io.MouseDelta.x / m_Zoom;
							node->Position.y += io.MouseDelta.y / m_Zoom;
						}
					}
					else
					{
						m_DraggingNode = 0;
					}
				}

				if (m_Linking && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
				{
					if (hoveredPin.Valid() && hoveredPin.Node != m_LinkNode && hoveredPin.IsOutput != m_LinkFromOutput)
					{
						ScriptLink link;
						if (m_LinkFromOutput)
						{
							link.FromNode = m_LinkNode;
							link.FromPin = m_LinkPin;
							link.ToNode = hoveredPin.Node;
							link.ToPin = hoveredPin.Pin;
						}
						else
						{
							link.FromNode = hoveredPin.Node;
							link.FromPin = hoveredPin.Pin;
							link.ToNode = m_LinkNode;
							link.ToPin = m_LinkPin;
						}
						if (NodeFind(*script, link.FromNode) && NodeFind(*script, link.ToNode))
							LinkAdd(*script, link);
					}
					m_Linking = false;
				}
			}

			if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
			{
				if (hoveredNode != 0)
				{
					m_SelectedNode = hoveredNode;
					m_SelectedLink = -1;
					m_ContextNode = hoveredNode;
					ImGui::OpenPopup("##NodeContextMenu");
				}
				else
				{
					m_ContextNode = 0;
					m_ContextCanvasPos = glm::vec2(
						(io.MousePos.x - origin.x) / m_Zoom,
						(io.MousePos.y - origin.y) / m_Zoom);
					ImGui::OpenPopup("##CanvasContextMenu");
				}
			}

			// Canvas drawing.
			drawList->PushClipRect(canvasMin, canvasMax, true);
			drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(22, 24, 29, 255));

			const float gridStep = 32.0f * m_Zoom;
			if (gridStep >= 4.0f)
			{
				const ImU32 gridColor = IM_COL32(255, 255, 255, 14);
				const float startX = m_Pan.x - std::floor(m_Pan.x / gridStep) * gridStep;
				for (float x = startX; x < canvasSize.x; x += gridStep)
				{
					drawList->AddLine(ImVec2(canvasMin.x + x, canvasMin.y), ImVec2(canvasMin.x + x, canvasMax.y), gridColor);
				}
				const float startY = m_Pan.y - std::floor(m_Pan.y / gridStep) * gridStep;
				for (float y = startY; y < canvasSize.y; y += gridStep)
				{
					drawList->AddLine(ImVec2(canvasMin.x, canvasMin.y + y), ImVec2(canvasMax.x, canvasMin.y + y), gridColor);
				}
			}

			const float lineScale = (std::max)(m_Zoom, 0.6f);
			for (int linkIndex = 0; linkIndex < static_cast<int>(script->Links.size()); ++linkIndex)
			{
				ImVec2 start, controlA, controlB, end;
				if (!LinkEndpointsGet(*script, script->Links[static_cast<std::size_t>(linkIndex)], origin, m_Zoom,
					start, controlA, controlB, end))
				{
					continue;
				}
				const bool selected = linkIndex == m_SelectedLink;
				const bool hovered = linkIndex == hoveredLink;
				const ImU32 color = selected
					? IM_COL32(255, 200, 90, 255)
					: hovered ? IM_COL32(205, 214, 228, 255) : IM_COL32(150, 162, 178, 210);
				drawList->AddBezierCubic(start, controlA, controlB, end, color,
					(selected || hovered ? 2.6f : 1.8f) * lineScale);
			}

			ImFont* font = ImGui::GetFont();
			const float titleFontSize = (std::max)(ImGui::GetFontSize() * m_Zoom, 7.0f);
			const float pinFontSize = (std::max)(ImGui::GetFontSize() * m_Zoom * 0.92f, 6.0f);
			const float pinRadius = PinRadius * m_Zoom;
			for (const ScriptNode& node : script->Nodes)
			{
				const NodeGeometry geometry = NodeGeometryGet(node, origin, m_Zoom);
				const ImVec2 max(geometry.Min.x + geometry.Size.x, geometry.Min.y + geometry.Size.y);
				const bool selected = node.Id == m_SelectedNode;

				drawList->AddRectFilled(ImVec2(geometry.Min.x + 3.0f, geometry.Min.y + 4.0f),
					ImVec2(max.x + 3.0f, max.y + 4.0f), IM_COL32(0, 0, 0, 70), 6.0f * m_Zoom);
				drawList->AddRectFilled(geometry.Min, max, IM_COL32(38, 42, 50, 245), 6.0f * m_Zoom);

				drawList->PushClipRect(geometry.Min, max, true);
				drawList->AddRectFilled(geometry.Min, ImVec2(max.x, geometry.Min.y + geometry.TitleHeight),
					NodeTitleColorGet(node.Type), 6.0f * m_Zoom);
				drawList->PushClipRect(ImVec2(geometry.Min.x + 8.0f * m_Zoom, geometry.Min.y),
					ImVec2(max.x - 6.0f * m_Zoom, geometry.Min.y + geometry.TitleHeight), true);
				drawList->AddText(font, titleFontSize,
					ImVec2(geometry.Min.x + 8.0f * m_Zoom, geometry.Min.y + (geometry.TitleHeight - titleFontSize) * 0.5f),
					IM_COL32(240, 243, 248, 255), node.Title.c_str());
				drawList->PopClipRect();

				for (int pin = 0; pin < static_cast<int>(node.Inputs.size()); ++pin)
				{
					const ImVec2 position = InputPinPositionGet(geometry, pin);
					const bool hot = hoveredPin.Valid() && hoveredPin.Node == node.Id &&
						hoveredPin.Pin == pin && !hoveredPin.IsOutput;
					drawList->AddCircleFilled(position, pinRadius,
						hot ? IM_COL32(255, 212, 120, 255) : IM_COL32(118, 172, 232, 255));
					drawList->AddCircle(position, pinRadius, IM_COL32(20, 24, 30, 255));
					drawList->AddText(font, pinFontSize,
						ImVec2(position.x + 9.0f * m_Zoom, position.y - pinFontSize * 0.55f),
						IM_COL32(205, 212, 222, 255), node.Inputs[static_cast<std::size_t>(pin)].c_str());
				}
				for (int pin = 0; pin < static_cast<int>(node.Outputs.size()); ++pin)
				{
					const ImVec2 position = OutputPinPositionGet(geometry, pin);
					const bool hot = hoveredPin.Valid() && hoveredPin.Node == node.Id &&
						hoveredPin.Pin == pin && hoveredPin.IsOutput;
					drawList->AddCircleFilled(position, pinRadius,
						hot ? IM_COL32(255, 212, 120, 255) : IM_COL32(128, 212, 164, 255));
					drawList->AddCircle(position, pinRadius, IM_COL32(20, 24, 30, 255));
					const std::string& label = node.Outputs[static_cast<std::size_t>(pin)];
					const float fontSizeScale = pinFontSize / (std::max)(ImGui::GetFontSize(), 1.0f);
					const ImVec2 baseTextSize = ImGui::CalcTextSize(label.c_str());
					const ImVec2 textSize(baseTextSize.x * fontSizeScale, baseTextSize.y * fontSizeScale);
					drawList->AddText(font, pinFontSize,
						ImVec2(position.x - 9.0f * m_Zoom - textSize.x, position.y - pinFontSize * 0.55f),
						IM_COL32(205, 212, 222, 255), label.c_str());
				}
				if (!node.Text.empty())
				{
					const float textTop = geometry.Min.y + geometry.TitleHeight +
						PinRowCountGet(node) * geometry.RowHeight + 2.0f * m_Zoom;
					drawList->PushClipRect(
						ImVec2(geometry.Min.x + 6.0f * m_Zoom, textTop),
						ImVec2(max.x - 6.0f * m_Zoom, max.y - 2.0f * m_Zoom), true);
					drawList->AddText(font, pinFontSize,
						ImVec2(geometry.Min.x + 8.0f * m_Zoom, textTop),
						IM_COL32(160, 170, 185, 255), node.Text.c_str());
					drawList->PopClipRect();
				}
				drawList->PopClipRect();

				const ImU32 borderColor = selected ? IM_COL32(255, 200, 90, 255) : IM_COL32(12, 14, 18, 220);
				drawList->AddRect(geometry.Min, max, borderColor, 6.0f * m_Zoom, 0,
					(selected ? 2.4f : 1.2f) * lineScale);
			}

			if (m_Linking)
			{
				const ScriptNode* linkNode = NodeFind(*script, m_LinkNode);
				if (linkNode)
				{
					const NodeGeometry geometry = NodeGeometryGet(*linkNode, origin, m_Zoom);
					ImVec2 start;
					ImVec2 end;
					if (m_LinkFromOutput)
					{
						start = OutputPinPositionGet(geometry, m_LinkPin);
						end = io.MousePos;
					}
					else
					{
						start = io.MousePos;
						end = InputPinPositionGet(geometry, m_LinkPin);
					}
					const float handle = (std::max)(46.0f * m_Zoom, std::fabs(end.x - start.x) * 0.5f);
					const ImVec2 controlA(m_LinkFromOutput ? start.x + handle : start.x - handle, start.y);
					const ImVec2 controlB(m_LinkFromOutput ? end.x - handle : end.x + handle, end.y);
					drawList->AddBezierCubic(start, controlA, controlB, end,
						IM_COL32(255, 220, 130, 230), 2.0f * lineScale);
				}
			}
			drawList->PopClipRect();

			if (ImGui::BeginPopup("##NodeContextMenu"))
			{
				ScriptNode* node = NodeFind(*script, m_ContextNode);
				if (!node)
				{
					ImGui::TextDisabled("Node no longer exists");
				}
				else
				{
					ImGui::TextDisabled("%s", node->Title.c_str());
					ImGui::Separator();
					if (ImGui::MenuItem("Duplicate"))
					{
						ScriptNode copy = *node;
						copy.Id = NextNodeIdGet(*script);
						copy.Position += glm::vec2(28.0f, 28.0f);
						script->Nodes.push_back(copy);
						m_SelectedNode = copy.Id;
						m_SelectedLink = -1;
						m_ContextNode = 0;
					}
					if (ImGui::MenuItem("Delete Node"))
					{
						const std::uint32_t id = node->Id;
						node = nullptr;
						NodeDelete(*script, id);
						if (m_SelectedNode == id)
							m_SelectedNode = 0;
						m_ContextNode = 0;
					}
				}
				ImGui::EndPopup();
			}
			if (ImGui::BeginPopup("##CanvasContextMenu"))
			{
				ImGui::TextDisabled("Add Node Here");
				ImGui::Separator();
				for (const std::string& type : ScriptNodeTypesGet())
				{
					if (ImGui::MenuItem(type.c_str()))
					{
						const std::uint32_t id = NextNodeIdGet(*script);
						script->Nodes.push_back(ScriptNodeCreate(id, type, m_ContextCanvasPos));
						m_SelectedNode = id;
						m_SelectedLink = -1;
						m_ContextNode = 0;
					}
				}
				ImGui::EndPopup();
			}
		}
		ImGui::EndChild();

		// Footer: selected node / link properties, or interaction hints.
		if (m_SelectedNode != 0)
		{
			ScriptNode* node = NodeFind(*script, m_SelectedNode);
			if (!node)
			{
				m_SelectedNode = 0;
			}
			else
			{
				if (m_PropertyScript != script->Id || m_PropertyNode != node->Id)
				{
					m_PropertyScript = script->Id;
					m_PropertyNode = node->Id;
					std::snprintf(m_TitleBuffer, sizeof(m_TitleBuffer), "%s", node->Title.c_str());
					std::snprintf(m_TextBuffer, sizeof(m_TextBuffer), "%s", node->Text.c_str());
				}
				else
				{
					if (!m_TitleActive && node->Title != m_TitleBuffer)
						std::snprintf(m_TitleBuffer, sizeof(m_TitleBuffer), "%s", node->Title.c_str());
					if (!m_TextActive && node->Text != m_TextBuffer)
						std::snprintf(m_TextBuffer, sizeof(m_TextBuffer), "%s", node->Text.c_str());
				}
				ImGui::Separator();
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted("Node");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(150.0f);
				if (ImGui::InputText("##NodeTitle", m_TitleBuffer, sizeof(m_TitleBuffer)))
					node->Title = m_TitleBuffer;
				m_TitleActive = ImGui::IsItemActive();
				ImGui::SameLine();
				ImGui::SetNextItemWidth(240.0f);
				if (ImGui::InputTextWithHint("##NodeText", "Parameter / message", m_TextBuffer, sizeof(m_TextBuffer)))
					node->Text = m_TextBuffer;
				m_TextActive = ImGui::IsItemActive();
				ImGui::SameLine();
				if (ImGui::SmallButton("Delete Node"))
				{
					NodeDelete(*script, node->Id);
					m_SelectedNode = 0;
				}
			}
		}
		else if (m_SelectedLink >= 0 && m_SelectedLink < static_cast<int>(script->Links.size()))
		{
			const ScriptLink& link = script->Links[static_cast<std::size_t>(m_SelectedLink)];
			const ScriptNode* from = NodeFind(*script, link.FromNode);
			const ScriptNode* to = NodeFind(*script, link.ToNode);
			ImGui::Separator();
			ImGui::AlignTextToFramePadding();
			ImGui::Text("Link: %s -> %s", from ? from->Title.c_str() : "?", to ? to->Title.c_str() : "?");
			ImGui::SameLine();
			if (ImGui::SmallButton("Delete Link"))
			{
				script->Links.erase(script->Links.begin() + m_SelectedLink);
				m_SelectedLink = -1;
			}
		}
		else
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Middle-drag: pan | Wheel: zoom | Right-click: add node / options | Delete: remove selection");
		}

		const std::string afterSignature = GraphSignature(*script);
		if (afterSignature != beforeSignature)
		{
			script->Dirty = true;
			ScriptNodeGraphSourceSync(*script);
			m_SaveDelay = 0.0f;
		}
		if (script->Dirty)
		{
			m_SaveDelay += ImGui::GetIO().DeltaTime;
			if (m_SaveDelay >= 0.35f)
			{
				ScriptNodeGraphSourceSync(*script);
				std::string error;
				if (assets.ScriptSave(script->Id, error))
				{
					m_LastError.clear();
					RUNE_INFO("Node graph '{}' compiled to Lua and saved", script->Name);
				}
				else
				{
					m_LastError = error;
				}
				m_SaveDelay = 0.0f;
			}
		}

		ImGui::End();
	}
}

