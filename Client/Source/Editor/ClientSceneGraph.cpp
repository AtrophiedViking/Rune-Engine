#include "ClientLayer.h"
#include "RigEditorLayer.h"
#include "Application-Client.h"
#include "Assets/AssetRegistry.h"
#include "Animation/AnimationSampler.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "Editor/EditorTransform.h"
#include "log/log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <string>
#include <utility>
#include <glm/glm.hpp>

namespace
{
	constexpr const char* EntityDragPayload = "RUNE_ENTITY";
	bool EntityPayloadGet(const ImGuiPayload* payload, Rune::EntityId& entity)
	{
		if (!payload || !payload->IsDataType(EntityDragPayload) ||
			payload->DataSize != sizeof(Rune::EntityId) || !payload->Data)
		{
			return false;
		}
		entity = *static_cast<const Rune::EntityId*>(payload->Data);
		return entity != Rune::InvalidEntityId;
	}

	void DrawDropHighlight(ImU32 color = IM_COL32(255, 180, 60, 255))
	{
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
			color, 0.0f, 0, 2.0f);
	}

	const char* ColliderShapeName(Rune::ColliderType shape)
	{
		switch (shape)
		{
		case Rune::ColliderType::Box: return "Box";
		case Rune::ColliderType::Sphere: return "Sphere";
		case Rune::ColliderType::Capsule: return "Capsule";
		case Rune::ColliderType::ConvexHull: return "Convex Hull";
		}
		return "Shape";
	}
}

void ClientLayer::OpenRigEditor(Rune::EntityId entity)
{
	auto& registry = m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
	const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
	if (!model)
		return;

	if (auto existing = m_RigEditorWindow.lock())
	{
		if (auto* rigLayer = existing->GetLayer<RigEditorLayer>())
		{
			rigLayer->OpenEntity(entity);
			if (!m_PendingRigBone.empty())
				rigLayer->SelectBoneByName(m_PendingRigBone);
			if (m_PendingRigCharacterTab >= 0)
				rigLayer->SelectCharacterTab(m_PendingRigCharacterTab);
			if (m_PendingRigPreviewCharacter)
				rigLayer->SetPreviewCharacter(true);
			if (!m_StartupAssetPanel.empty())
			{
				rigLayer->SelectPanelByName(m_StartupAssetPanel);
				m_StartupAssetPanel.clear();
			}
			if (!m_StartupAssetLayout.empty())
			{
				rigLayer->SelectLayoutByName(m_StartupAssetLayout);
				m_StartupAssetLayout.clear();
			}
			m_PendingRigBone.clear();
			m_PendingRigCharacterTab = -1;
			m_PendingRigPreviewCharacter = false;
			glfwFocusWindow(existing->GetHandle());
			return;
		}
	}

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	Rune::WindowConfig config;
	config.Title = "Asset Editor - " + std::string(name ? name->Name : "Entity");
	config.Width = 1500;
	config.Height = 900;
	config.Gui.EnableDocking = true;
	config.Gui.LayoutFile.clear();
	auto window = Rune::Application::Get().WindowCreate(config);
	if (!window)
		return;
	window->PushLayer<RigEditorLayer>(*this, entity);
	if (auto* rigLayer = window->GetLayer<RigEditorLayer>())
	{
		rigLayer->ConfigureContext();
		if (!m_PendingRigBone.empty())
			rigLayer->SelectBoneByName(m_PendingRigBone);
		if (m_PendingRigCharacterTab >= 0)
			rigLayer->SelectCharacterTab(m_PendingRigCharacterTab);
		if (m_PendingRigPreviewCharacter)
			rigLayer->SetPreviewCharacter(true);
		if (!m_StartupAssetPanel.empty())
		{
			rigLayer->SelectPanelByName(m_StartupAssetPanel);
			m_StartupAssetPanel.clear();
		}
		if (!m_StartupAssetLayout.empty())
		{
			rigLayer->SelectLayoutByName(m_StartupAssetLayout);
			m_StartupAssetLayout.clear();
		}
	}
	m_PendingRigBone.clear();
	m_PendingRigCharacterTab = -1;
	m_PendingRigPreviewCharacter = false;
	m_RigEditorWindow = window;
	glfwFocusWindow(window->GetHandle());
}

void ClientLayer::RenderSceneGraph()
{
	if (!m_ShowSceneGraph)
		return;

	const bool open = ImGui::Begin("Scene Graph", &m_ShowSceneGraph, ImGuiWindowFlags_NoFocusOnAppearing);
	if (open)
	{
		auto& registry = m_Scene.RegistryGet();
		if (!registry.Alive(m_SelectedEntity))
		{
			ClearPhysicsSelection();
			m_SelectedEntity = Rune::InvalidEntityId;
		}
		else
		{
			ValidatePhysicsSelection();
		}

		for (const Rune::EntityId root : m_Scene.RootsGet())
			RenderEntityNode(root);

		if (m_OpenEntityContextMenu)
		{
			ImGui::OpenPopup("##scene_graph_entity_menu");
			m_OpenEntityContextMenu = false;
		}
		if (ImGui::BeginPopup("##scene_graph_entity_menu"))
		{
			RenderEntityContextMenu();
			ImGui::EndPopup();
		}
		if (m_OpenColliderContextMenu)
		{
			ImGui::OpenPopup("##scene_graph_collider_menu");
			m_OpenColliderContextMenu = false;
		}
		if (ImGui::BeginPopup("##scene_graph_collider_menu"))
		{
			RenderColliderContextMenu();
			ImGui::EndPopup();
		}

		ImGui::Spacing();
		const ImVec2 remaining = ImGui::GetContentRegionAvail();
		ImGui::InvisibleButton("##scene_graph_background",
			ImVec2((std::max)(remaining.x, 1.0f), (std::max)(remaining.y, 24.0f)));
		if (!m_IsPlaying)
			AcceptEntityDrop(Rune::InvalidEntityId);
		if (ImGui::BeginPopupContextItem("##scene_graph_background_menu"))
		{
			if (ImGui::MenuItem("Add Entity"))
			{
				m_History.Begin(m_Scene, m_SelectedEntity);
				const Rune::EntityId created = m_Scene.CreateEntity("Entity");
				SelectEntity(created);
				m_History.Commit(m_Scene, m_SelectedEntity);
			}
			ImGui::EndPopup();
		}
	}
	ImGui::End();
}

void ClientLayer::AcceptEntityDrop(Rune::EntityId parent)
{
	if (!ImGui::BeginDragDropTarget())
		return;

	Rune::EntityId child = Rune::InvalidEntityId;
	if (EntityPayloadGet(ImGui::GetDragDropPayload(), child) && m_Scene.CanSetParent(child, parent))
	{
		DrawDropHighlight();
		if (ImGui::AcceptDragDropPayload(EntityDragPayload))
			ReparentEntity(child, parent);
	}
	ImGui::EndDragDropTarget();
}


void ClientLayer::ReparentEntity(Rune::EntityId child, Rune::EntityId parent)
{
	if (m_IsPlaying || !m_Scene.CanSetParent(child, parent))
		return;

	auto& registry = m_Scene.RegistryGet();
	auto* transform = registry.TryGet<Rune::TransformComponent>(child);
	const glm::mat4 worldBefore = transform ? EntityWorldTransformGet(m_Scene, child) : glm::mat4(1.0f);

	m_History.Begin(m_Scene, m_SelectedEntity);
	if (!m_Scene.SetParent(child, parent))
	{
		m_History.Cancel();
		return;
	}

	// Reparenting is an editor operation: keep the child's world pose stable.
	if (transform)
	{
		const glm::mat4 parentWorld = parent != Rune::InvalidEntityId
			? EntityWorldTransformGet(m_Scene, parent)
			: glm::mat4(1.0f);
		Rune::EditorTransformApply(*transform, glm::inverse(parentWorld) * worldBefore);
	}

	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	SelectEntity(child);
	m_History.Commit(m_Scene, m_SelectedEntity);

	const auto* childName = registry.TryGet<Rune::NameComponent>(child);
	const auto* parentName = parent != Rune::InvalidEntityId
		? registry.TryGet<Rune::NameComponent>(parent)
		: nullptr;
	RUNE_INFO("Reparented '{}' to '{}'",
		childName ? childName->Name.c_str() : "Entity",
		parentName ? parentName->Name.c_str() : "Scene Root");
}

void ClientLayer::RenderEntityNode(Rune::EntityId entity)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	const auto* hierarchy = registry.TryGet<Rune::HierarchyComponent>(entity);
	const bool hasChildren = hierarchy && !hierarchy->Children.empty();

	const auto* initialBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
	int entityColliderCount = 0;
	if (initialBody)
	{
		for (const Rune::ColliderData& collider : initialBody->Colliders)
		{
			if (collider.Target != Rune::ColliderTarget::Bone)
				++entityColliderCount;
		}
	}
	const bool hasColliders = entityColliderCount > 0;
	const bool hasContent = hasChildren || hasColliders;

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
	if (!hasContent)
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	if (entity == m_SelectedEntity && m_PhysicsSelection == PhysicsSelection::None)
		flags |= ImGuiTreeNodeFlags_Selected;

	std::string entityLabel = name ? name->Name : "Entity";
	if (const auto* scripts = registry.TryGet<Rune::ScriptComponent>(entity);
		scripts && !scripts->Empty())
	{
		const std::size_t scriptCount = scripts->Scripts.size() + scripts->Behaviors.size();
		entityLabel += "  [" + std::to_string(scriptCount) +
			(scriptCount > 1 ? " scripts]" : " script]");
	}

	const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<uintptr_t>(entity)), flags, "%s",
		entityLabel.c_str());
	if (!m_IsPlaying && ImGui::BeginDragDropSource())
	{
		ImGui::SetDragDropPayload(EntityDragPayload, &entity, sizeof(entity));
		ImGui::Text("%s", name ? name->Name.c_str() : "Entity");
		ImGui::TextDisabled("Drop on another entity to reparent");
		ImGui::EndDragDropSource();
	}
	if (!m_IsPlaying)
		AcceptEntityDrop(entity);
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
	{
		SelectEntity(entity);
		m_ContextEntity = entity;
		m_OpenEntityContextMenu = true;
	}
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
		SelectEntity(entity);

	if (open && hasContent)
	{
		if (hasChildren)
		{
			for (const Rune::EntityId child : hierarchy->Children)
				RenderEntityNode(child);
		}

		if (hasColliders)
		{
			const auto* collidersBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
			const int colliderCount = collidersBody ? static_cast<int>(collidersBody->Colliders.size()) : 0;
			const std::string label = "Colliders (" + std::to_string(entityColliderCount) + ")";
			ImGui::PushID("colliders");
			const bool collidersOpen = ImGui::TreeNodeEx("##colliders",
				ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
			{
				SelectEntity(entity);
				m_ContextEntity = entity;
				m_OpenEntityContextMenu = true;
			}
			if (collidersOpen)
			{
				for (int colliderIndex = 0; colliderIndex < colliderCount; ++colliderIndex)
				{
					const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
					if (!currentBody || colliderIndex >= static_cast<int>(currentBody->Colliders.size()))
						break;
					const Rune::ColliderData collider = currentBody->Colliders[static_cast<std::size_t>(colliderIndex)];
					if (collider.Target == Rune::ColliderTarget::Bone)
						continue;
					const std::string itemLabel = collider.Name + " (" + ColliderShapeName(collider.Shape) + ")";
					const bool isSelected = m_SelectedEntity == entity &&
						m_PhysicsSelection == PhysicsSelection::Collider &&
						m_SelectedColliderIndex == colliderIndex;
					ImGuiTreeNodeFlags itemFlags = ImGuiTreeNodeFlags_Leaf |
						ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
					if (isSelected)
						itemFlags |= ImGuiTreeNodeFlags_Selected;

					ImGui::PushID(colliderIndex);
					ImGui::TreeNodeEx("##collider", itemFlags, "%s", itemLabel.c_str());
					if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
					{
						SelectCollider(entity, colliderIndex);
						m_ContextColliderEntity = entity;
						m_ContextColliderIndex = colliderIndex;
						m_OpenColliderContextMenu = true;
					}
					if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
						SelectCollider(entity, colliderIndex);
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		ImGui::TreePop();
	}
}

void ClientLayer::RenderColliderContextMenu()
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(m_ContextColliderEntity))
	{
		ImGui::TextDisabled("Entity no longer exists");
		return;
	}
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_ContextColliderEntity);
	if (!body || m_ContextColliderIndex < 0 ||
		m_ContextColliderIndex >= static_cast<int>(body->Colliders.size()))
	{
		ImGui::TextDisabled("Collider no longer exists");
		return;
	}

	if (ImGui::MenuItem("Delete Collider"))
		RemoveColliderFromEntity(m_ContextColliderEntity, m_ContextColliderIndex);
}


void ClientLayer::RenderEntityContextMenu()
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(m_ContextEntity))
	{
		ImGui::TextDisabled("Entity no longer exists");
		return;
	}

	const Rune::EntityId entity = m_ContextEntity;
	int removeCollider = -1;

	if (ImGui::BeginMenu("Add Mesh"))
	{
		const auto modelEntries = Rune::Application::Get().AssetRegistryGet().ModelEntriesGet();
		if (modelEntries.empty())
			ImGui::TextDisabled("No loaded models");
		for (const auto& [modelId, name] : modelEntries)
		{
			const std::string itemLabel = name + "##sceneGraphModel" + std::to_string(modelId);
			if (ImGui::MenuItem(itemLabel.c_str()))
				SetEntityMesh(entity, modelId);
		}
		ImGui::EndMenu();
	}

	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
		const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (model && ImGui::MenuItem("Open Asset Editor"))
			OpenRigEditor(entity);
	}

	if (ImGui::BeginMenu("Add Collider"))
	{
		if (ImGui::MenuItem("Box"))
			AddColliderToEntity(entity, Rune::ColliderType::Box);
		if (ImGui::MenuItem("Sphere"))
			AddColliderToEntity(entity, Rune::ColliderType::Sphere);
		if (ImGui::MenuItem("Capsule"))
			AddColliderToEntity(entity, Rune::ColliderType::Capsule);
		if (ImGui::MenuItem("Convex Hull"))
			AddColliderToEntity(entity, Rune::ColliderType::ConvexHull);
		ImGui::EndMenu();
	}

	{
		const auto* bodyForMenu = registry.TryGet<Rune::RigidBodyComponent>(entity);
		bool hasColliders = false;
		if (bodyForMenu)
		{
			for (const Rune::ColliderData& collider : bodyForMenu->Colliders)
				hasColliders = hasColliders || collider.Target != Rune::ColliderTarget::Bone;
		}
		if (ImGui::BeginMenu("Remove Collider", hasColliders))
		{
			if (const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity))
			{
				const int count = static_cast<int>(currentBody->Colliders.size());
				for (int index = 0; index < count; ++index)
				{
					const Rune::ColliderData& collider = currentBody->Colliders[static_cast<std::size_t>(index)];
					if (collider.Target == Rune::ColliderTarget::Bone)
						continue;
					std::string label = "[" + std::to_string(index + 1) + "] " + collider.Name +
						" (" + ColliderShapeName(collider.Shape) + ")";
					label += "##removeCollider" + std::to_string(index);
					if (ImGui::MenuItem(label.c_str()))
						removeCollider = index;
				}
			}
			ImGui::EndMenu();
		}
	}

	if (ImGui::BeginMenu("Add Light"))
	{
		if (ImGui::MenuItem("Directional Light"))
		{
			m_History.Begin(m_Scene, m_SelectedEntity);
			SelectEntity(entity);
			registry.Emplace<Rune::LightComponent>(entity);
			m_History.Commit(m_Scene, m_SelectedEntity);
		}
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Add Camera"))
	{
		if (ImGui::MenuItem("Camera"))
		{
			m_History.Begin(m_Scene, m_SelectedEntity);
			SelectEntity(entity);
			registry.Emplace<Rune::CameraComponent>(entity);
			m_History.Commit(m_Scene, m_SelectedEntity);
		}
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Add Script"))
	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		bool anyScript = false;
		for (const Rune::ScriptAsset& script : assets.ScriptsGet())
		{
			if (!script.Alive)
				continue;
			anyScript = true;
			const std::string label = script.Name +
				(script.Kind == Rune::ScriptKind::NodeGraph ? " [Graph]" : " [Lua]") +
				"##addScript" + std::to_string(script.Id);
			if (ImGui::MenuItem(label.c_str()))
				AttachScriptToEntity(entity, script.Id);
		}
		if (anyScript)
			ImGui::Separator();
		if (ImGui::MenuItem("New Lua Script"))
			CreateLuaScriptForEntity(entity);
		if (ImGui::MenuItem("New Node Graph"))
			CreateNodeGraphForEntity(entity);

		const std::vector<std::string> behaviors = m_GameplayModule.BehaviorNamesGet();
		ImGui::Separator();
		if (behaviors.empty())
		{
			ImGui::MenuItem(m_GameplayModule.IsLoaded() ? "Native Behaviors (none)" : "Native Behaviors (no gameplay module)",
				nullptr, false, false);
		}
		else if (ImGui::BeginMenu("Native Behaviors (C++)"))
		{
			const Rune::ScriptComponent* current = registry.TryGet<Rune::ScriptComponent>(entity);
			for (const std::string& behavior : behaviors)
			{
				const bool attached = current && std::find(current->Behaviors.begin(), current->Behaviors.end(), behavior) != current->Behaviors.end();
				const std::string label = behavior + "##addBehavior" + behavior;
				if (ImGui::MenuItem(label.c_str(), nullptr, attached) && !attached)
					AttachBehaviorToEntity(entity, behavior);
			}
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}

	if (const auto* scriptComponent = registry.TryGet<Rune::ScriptComponent>(entity);
		scriptComponent && !scriptComponent->Empty() && ImGui::BeginMenu("Remove Script"))
	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		const std::vector<Rune::AssetId> attached = scriptComponent->Scripts;
		for (const Rune::AssetId scriptId : attached)
		{
			const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId);
			const std::string label = (script ? script->Name : "Missing Script #" + std::to_string(scriptId)) +
				(script && script->Kind == Rune::ScriptKind::NodeGraph ? " [Graph]" : " [Lua]") +
				"##removeScript" + std::to_string(scriptId);
			if (ImGui::MenuItem(label.c_str()))
				DetachScriptFromEntity(entity, scriptId);
		}
		const std::vector<std::string> attachedBehaviors = scriptComponent->Behaviors;
		for (const std::string& behavior : attachedBehaviors)
		{
			const std::string label = behavior + " [C++]##removeBehavior" + behavior;
			if (ImGui::MenuItem(label.c_str()))
				DetachBehaviorFromEntity(entity, behavior);
		}
		ImGui::EndMenu();
	}

	ImGui::Separator();
	if (ImGui::MenuItem("Delete"))
	{
		SelectEntity(entity);
		DeleteSelectedEntity();
	}

	if (removeCollider >= 0)
		RemoveColliderFromEntity(entity, removeCollider);
}

void ClientLayer::SetEntityMesh(Rune::EntityId entity, Rune::AssetId modelId)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity) || modelId == Rune::INVALID_ASSET_ID)
		return;

	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (!assets.ModelIsReady(modelId))
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	SelectEntity(entity);
	registry.Emplace<Rune::MeshComponent>(entity, Rune::MeshComponent{ modelId, true });
	const Rune::ModelAsset* model = assets.ModelTryGet(modelId);
	if (!model || (model->primaryAnimationId == Rune::INVALID_ASSET_ID &&
		model->primarySkeletonId == Rune::INVALID_ASSET_ID))
	{
		registry.Remove<Rune::AnimationComponent>(entity);
	}
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
}


void ClientLayer::DeleteSelectedEntity()
{
	if (!m_Scene.RegistryGet().Alive(m_SelectedEntity))
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	m_Scene.DestroyEntity(m_SelectedEntity);
	m_SelectedEntity = Rune::InvalidEntityId;
	ClearPhysicsSelection();
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
}

