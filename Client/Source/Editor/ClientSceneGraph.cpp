#include "ClientLayer.h"
#include "Application-Client.h"
#include "Assets/AssetRegistry.h"
#include "Animation/AnimationSampler.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "Editor/EditorTransform.h"
#include "log/log.h"
#include "imgui.h"
#include <algorithm>
#include <string>
#include <utility>
#include <glm/glm.hpp>

namespace
{
	constexpr const char* EntityDragPayload = "RUNE_ENTITY";
	constexpr const char* ColliderDragPayloadType = "RUNE_COLLIDER";
	constexpr const char* BoneDragPayloadType = "RUNE_BONE";

	struct ColliderDragPayload
	{
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int ColliderIndex = -1;
	};

	struct BoneDragPayload
	{
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int SkeletonSlot = 0;
		int BoneIndex = -1;
	};

	Rune::PhysicsBodyRef ColliderBodyRefGet(const Rune::Registry& registry, Rune::EntityId entity, int colliderIndex)
	{
		const auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!body || colliderIndex < 0 || colliderIndex >= static_cast<int>(body->Colliders.size()))
			return {};
		const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
		return Rune::PhysicsBodyRef{ entity, collider.Target == Rune::ColliderTarget::Bone ? colliderIndex : -1 };
	}

	bool EntityBodyAvailableGet(const Rune::Registry& registry, Rune::EntityId entity)
	{
		const auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!body)
			return true; // Drop creates a rigid body for the target entity.
		return body->Enabled && !body->Ragdoll;
	}

	void DrawDropHighlight()
	{
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
			IM_COL32(255, 180, 60, 255), 0.0f, 0, 2.0f);
	}

	const Rune::SkeletonAsset* EntitySkeletonGet(
		const Rune::Registry& registry, const Rune::AssetRegistry& assets,
		Rune::EntityId entity, int skeletonSlot)
	{
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
		const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model || model->skeletonIds.empty())
			return nullptr;
		std::size_t slot = static_cast<std::size_t>((std::max)(0, skeletonSlot));
		if (slot >= model->skeletonIds.size())
			slot = 0;
		return assets.SkeletonTryGet(model->skeletonIds[slot]);
	}

	const char* ColliderShapeName(Rune::ColliderType shape)
	{
		switch (shape)
		{
		case Rune::ColliderType::Box: return "Box";
		case Rune::ColliderType::Sphere: return "Sphere";
		case Rune::ColliderType::Capsule: return "Capsule";
		}
		return "Shape";
	}

	const char* ConstraintTypeName(Rune::ConstraintType type)
	{
		switch (type)
		{
		case Rune::ConstraintType::Fixed: return "Fixed";
		case Rune::ConstraintType::Point: return "Point";
		case Rune::ConstraintType::Hinge: return "Hinge";
		case Rune::ConstraintType::Slider: return "Slider";
		case Rune::ConstraintType::SwingTwist: return "Swing Twist";
		}
		return "Constraint";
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

}

void ClientLayer::RenderBoneNode(Rune::EntityId entity, int skeletonSlot,
	const Rune::SkeletonAsset& skeleton, int jointIndex, const std::vector<std::vector<int>>& children)
{
	const Rune::SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(jointIndex)];
	const bool hasChildren = !children[static_cast<std::size_t>(jointIndex)].empty();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (!hasChildren)
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	if (entity == m_SelectedEntity && m_PhysicsSelection == PhysicsSelection::Bone &&
		m_SelectedBoneSkeletonSlot == skeletonSlot && m_SelectedBoneIndex == jointIndex)
	{
		flags |= ImGuiTreeNodeFlags_Selected;
	}

	const std::string label = joint.name.empty()
		? "Bone " + std::to_string(jointIndex)
		: joint.name;
	ImGui::PushID(jointIndex);
	const bool expandTarget = m_ExpandBone.Entity == entity &&
		m_ExpandBone.SkeletonSlot == skeletonSlot && m_ExpandBone.BoneIndex == jointIndex;
	if (expandTarget)
	{
		ImGui::SetNextItemOpen(true, ImGuiCond_Always);
		m_ExpandBone = {};
	}
	const bool open = ImGui::TreeNodeEx("##bone", flags, "%s", label.c_str());
	if (!m_IsPlaying && ImGui::BeginDragDropSource())
	{
		BoneDragPayload payload{ entity, skeletonSlot, jointIndex };
		ImGui::SetDragDropPayload(BoneDragPayloadType, &payload, sizeof(payload));
		const auto* name = m_Scene.RegistryGet().TryGet<Rune::NameComponent>(entity);
		ImGui::Text("%s / %s", name ? name->Name.c_str() : "Entity", label.c_str());
		ImGui::EndDragDropSource();
	}
	if (!m_IsPlaying && ImGui::BeginDragDropTarget())
	{
		const ImGuiPayload* payload = ImGui::GetDragDropPayload();
		if (payload && payload->IsDataType(BoneDragPayloadType) &&
			payload->DataSize == sizeof(BoneDragPayload))
		{
			const BoneDragPayload source = *static_cast<const BoneDragPayload*>(payload->Data);
			if (source.Entity == entity && source.SkeletonSlot == skeletonSlot &&
				CanReparentBone(skeleton, source.BoneIndex, jointIndex))
			{
				DrawDropHighlight();
				if (ImGui::AcceptDragDropPayload(BoneDragPayloadType))
				{
					m_PendingBoneSource = { source.Entity, source.SkeletonSlot, source.BoneIndex };
					m_PendingBoneTarget = { entity, skeletonSlot, jointIndex };
					m_PendingBoneReparent = true;
				}
			}
		}
		ImGui::EndDragDropTarget();
	}
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
		SelectBone(entity, skeletonSlot, jointIndex);
	if (open && hasChildren)
	{
		for (const int child : children[static_cast<std::size_t>(jointIndex)])
			RenderBoneNode(entity, skeletonSlot, skeleton, child, children);
		ImGui::TreePop();
	}
	ImGui::PopID();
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

		if (m_PendingBoneReparent)
		{
			m_PendingBoneReparent = false;
			const BoneDragInfo source = m_PendingBoneSource;
			const BoneDragInfo target = m_PendingBoneTarget;
			if (source.Entity == target.Entity && source.SkeletonSlot == target.SkeletonSlot)
				ReparentBone(source.Entity, source.SkeletonSlot, source.BoneIndex, target.BoneIndex);
		}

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
		if (m_OpenConstraintContextMenu)
		{
			ImGui::OpenPopup("##scene_graph_constraint_menu");
			m_OpenConstraintContextMenu = false;
		}
		if (ImGui::BeginPopup("##scene_graph_constraint_menu"))
		{
			RenderConstraintContextMenu();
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

	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	if (payload && payload->IsDataType(EntityDragPayload) && payload->DataSize == sizeof(Rune::EntityId))
	{
		DrawDropHighlight();
		const Rune::EntityId child = *static_cast<const Rune::EntityId*>(payload->Data);
		if (m_Scene.CanSetParent(child, parent))
		{
			if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(EntityDragPayload))
			{
				(void)accepted;
				ReparentEntity(child, parent);
			}
		}
	}
	else if (payload && payload->IsDataType(ColliderDragPayloadType) &&
		payload->DataSize == sizeof(ColliderDragPayload) &&
		parent != Rune::InvalidEntityId)
	{
		auto& registry = m_Scene.RegistryGet();
		if (EntityBodyAvailableGet(registry, parent))
		{
			DrawDropHighlight();
			const ColliderDragPayload source = *static_cast<const ColliderDragPayload*>(payload->Data);
			if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(ColliderDragPayloadType))
			{
				(void)accepted;
				const Rune::PhysicsBodyRef sourceRef = ColliderBodyRefGet(registry, source.Entity, source.ColliderIndex);
				CreateConstraintBetweenBodies(parent, sourceRef, Rune::PhysicsBodyRef{ parent, -1 });
			}
		}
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

	const auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	const bool hasColliders = body && !body->Colliders.empty();
	const bool hasConstraints = body && !body->Constraints.empty();

	std::vector<std::pair<int, Rune::AssetId>> skeletonSlots;
	if (const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity))
	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		if (const Rune::ModelAsset* model = assets.ModelTryGet(mesh->Model))
		{
			for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
			{
				const Rune::AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(slot)];
				if (skeletonId == Rune::INVALID_ASSET_ID ||
					!assets.SkeletonTryGet(skeletonId))
				{
					continue;
				}
				const bool duplicate = std::any_of(skeletonSlots.begin(), skeletonSlots.end(),
					[&](const std::pair<int, Rune::AssetId>& item) { return item.second == skeletonId; });
				if (!duplicate)
					skeletonSlots.emplace_back(slot, skeletonId);
			}
		}
	}
	std::size_t boneCount = 0;
	{
		const auto& assets = Rune::Application::Get().AssetRegistryGet();
		for (const auto& [slot, skeletonId] : skeletonSlots)
		{
			(void)slot;
			if (const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId))
				boneCount += skeleton->joints.size();
		}
	}
	const bool hasBones = boneCount > 0;
	const bool hasContent = hasChildren || hasBones || hasColliders || hasConstraints;

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
	if (!hasContent)
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	if (entity == m_SelectedEntity && m_PhysicsSelection == PhysicsSelection::None)
		flags |= ImGuiTreeNodeFlags_Selected;

	const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<uintptr_t>(entity)), flags, "%s",
		name ? name->Name.c_str() : "Entity");
	if (!m_IsPlaying && ImGui::BeginDragDropSource())
	{
		ImGui::SetDragDropPayload(EntityDragPayload, &entity, sizeof(entity));
		ImGui::TextUnformatted(name ? name->Name.c_str() : "Entity");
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

		if (hasBones)
		{
			const std::string label = "Bones (" + std::to_string(boneCount) + ")";
			ImGui::PushID("bones");
			if (ImGui::TreeNodeEx("##bones", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str()))
			{
				const auto& assets = Rune::Application::Get().AssetRegistryGet();
				for (const auto& [slot, skeletonId] : skeletonSlots)
				{
					const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
					if (!skeleton || skeleton->joints.empty())
						continue;

					std::vector<std::vector<int>> children(skeleton->joints.size());
					for (int jointIndex = 0; jointIndex < static_cast<int>(skeleton->joints.size()); ++jointIndex)
					{
						const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
						if (parent >= 0 && parent < static_cast<int>(skeleton->joints.size()) && parent != jointIndex)
							children[static_cast<std::size_t>(parent)].push_back(jointIndex);
					}
					ImGui::PushID(slot);
					for (int jointIndex = 0; jointIndex < static_cast<int>(skeleton->joints.size()); ++jointIndex)
					{
						const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
						if (parent < 0 || parent >= static_cast<int>(skeleton->joints.size()) || parent == jointIndex)
							RenderBoneNode(entity, slot, *skeleton, jointIndex, children);
					}
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		if (hasColliders)
		{
			const std::string label = "Colliders (" + std::to_string(body->Colliders.size()) + ")";
			ImGui::PushID("colliders");
			if (ImGui::TreeNodeEx("##colliders", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str()))
			{
				const auto& assets = Rune::Application::Get().AssetRegistryGet();
				for (int colliderIndex = 0; colliderIndex < static_cast<int>(body->Colliders.size()); ++colliderIndex)
				{
					const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
					std::string itemLabel = collider.Name + " (" + ColliderShapeName(collider.Shape);
					if (collider.Target == Rune::ColliderTarget::Bone)
					{
						const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, entity, collider.SkeletonSlot);
						if (skeleton && collider.BoneIndex >= 0 &&
							collider.BoneIndex < static_cast<int>(skeleton->joints.size()))
						{
							itemLabel += " on " + skeleton->joints[static_cast<std::size_t>(collider.BoneIndex)].name;
						}
						else
						{
							itemLabel += " on Bone " + std::to_string(collider.BoneIndex);
						}
					}
					itemLabel += ")";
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
					if (!m_IsPlaying && ImGui::BeginDragDropSource())
					{
						ColliderDragPayload payload{ entity, colliderIndex };
						ImGui::SetDragDropPayload(ColliderDragPayloadType, &payload, sizeof(payload));
						ImGui::TextUnformatted(itemLabel.c_str());
						ImGui::EndDragDropSource();
					}
					if (!m_IsPlaying && ImGui::BeginDragDropTarget())
					{
						const ImGuiPayload* payload = ImGui::GetDragDropPayload();
						if (payload && payload->IsDataType(ColliderDragPayloadType) &&
							payload->DataSize == sizeof(ColliderDragPayload))
						{
							const Rune::PhysicsBodyRef sourceRef = ColliderBodyRefGet(
								registry, static_cast<const ColliderDragPayload*>(payload->Data)->Entity,
								static_cast<const ColliderDragPayload*>(payload->Data)->ColliderIndex);
							const Rune::PhysicsBodyRef targetRef = ColliderBodyRefGet(registry, entity, colliderIndex);
							if (sourceRef.Entity != Rune::InvalidEntityId &&
								(sourceRef.Entity != targetRef.Entity || sourceRef.Collider != targetRef.Collider))
							{
								DrawDropHighlight();
								const ColliderDragPayload source = *static_cast<const ColliderDragPayload*>(payload->Data);
								if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(ColliderDragPayloadType))
								{
									(void)accepted;
									CreateConstraintBetweenBodies(entity,
										ColliderBodyRefGet(registry, source.Entity, source.ColliderIndex), targetRef);
								}
							}
						}
						ImGui::EndDragDropTarget();
					}
					if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
						SelectCollider(entity, colliderIndex);
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		if (hasConstraints)
		{
			const std::string label = "Constraints (" + std::to_string(body->Constraints.size()) + ")";
			ImGui::PushID("constraints");
			if (ImGui::TreeNodeEx("##constraints", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str()))
			{
				for (int constraintIndex = 0; constraintIndex < static_cast<int>(body->Constraints.size()); ++constraintIndex)
				{
					const Rune::PhysicsConstraint& constraint = body->Constraints[static_cast<std::size_t>(constraintIndex)];
					const std::string itemLabel = constraint.Name + " (" + ConstraintTypeName(constraint.Type) + ")";
					const bool isSelected = m_SelectedEntity == entity &&
						m_PhysicsSelection == PhysicsSelection::Constraint &&
						m_SelectedConstraintIndex == constraintIndex;
					ImGuiTreeNodeFlags itemFlags = ImGuiTreeNodeFlags_Leaf |
						ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
					if (isSelected)
						itemFlags |= ImGuiTreeNodeFlags_Selected;

					ImGui::PushID(constraintIndex);
					ImGui::TreeNodeEx("##constraint", itemFlags, "%s", itemLabel.c_str());
					if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
					{
						SelectConstraint(entity, constraintIndex);
						m_ContextConstraintEntity = entity;
						m_ContextConstraintIndex = constraintIndex;
						m_OpenConstraintContextMenu = true;
					}
					if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
						SelectConstraint(entity, constraintIndex);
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
	{
		const Rune::EntityId entity = m_ContextColliderEntity;
		const int colliderIndex = m_ContextColliderIndex;
		m_History.Begin(m_Scene, m_SelectedEntity);

		// Constraints referencing the removed bone collider cannot survive;
		// constraints referencing later colliders shift down with the vector.
		registry.EachEntity([&](Rune::EntityId owner) {
			auto* ownerBody = registry.TryGet<Rune::RigidBodyComponent>(owner);
			if (!ownerBody)
				return;
			auto& constraints = ownerBody->Constraints;
			for (int index = static_cast<int>(constraints.size()) - 1; index >= 0; --index)
			{
				Rune::PhysicsConstraint& constraint = constraints[static_cast<std::size_t>(index)];
				bool remove = false;
				auto updateRef = [&](Rune::PhysicsBodyRef& ref) {
					if (ref.Entity != entity || ref.Collider < 0)
						return;
					if (ref.Collider == colliderIndex)
						remove = true;
					else if (ref.Collider > colliderIndex)
						--ref.Collider;
				};
				updateRef(constraint.BodyA);
				updateRef(constraint.BodyB);
				if (remove)
					constraints.erase(constraints.begin() + index);
			}
		});

		body->Colliders.erase(body->Colliders.begin() + colliderIndex);
		SelectEntity(entity);
		m_PhysicsRebuildPending = false;
		if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
		m_History.Commit(m_Scene, m_SelectedEntity);
		RUNE_INFO("Deleted collider from entity {}", static_cast<unsigned long long>(entity));
	}
}

void ClientLayer::RenderConstraintContextMenu()
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(m_ContextConstraintEntity))
	{
		ImGui::TextDisabled("Entity no longer exists");
		return;
	}
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_ContextConstraintEntity);
	if (!body || m_ContextConstraintIndex < 0 ||
		m_ContextConstraintIndex >= static_cast<int>(body->Constraints.size()))
	{
		ImGui::TextDisabled("Constraint no longer exists");
		return;
	}

	if (ImGui::MenuItem("Delete Constraint"))
	{
		const Rune::EntityId entity = m_ContextConstraintEntity;
		const int constraintIndex = m_ContextConstraintIndex;
		m_History.Begin(m_Scene, m_SelectedEntity);
		body->Constraints.erase(body->Constraints.begin() + constraintIndex);
		SelectEntity(entity);
		m_PhysicsRebuildPending = false;
		if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
		m_History.Commit(m_Scene, m_SelectedEntity);
		RUNE_INFO("Deleted constraint from entity {}", static_cast<unsigned long long>(entity));
	}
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
	if (ImGui::BeginMenu("Add Constraint"))
	{
		static constexpr std::pair<const char*, Rune::ConstraintType> constraintTypes[] = {
			{ "Fixed", Rune::ConstraintType::Fixed },
			{ "Point", Rune::ConstraintType::Point },
			{ "Hinge", Rune::ConstraintType::Hinge },
			{ "Slider", Rune::ConstraintType::Slider },
			{ "Swing Twist", Rune::ConstraintType::SwingTwist },
		};
		for (const auto& [label, type] : constraintTypes)
		{
			if (ImGui::MenuItem(label))
				AddConstraintToEntity(entity, type);
		}
		ImGui::EndMenu();
	}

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

	if (ImGui::BeginMenu("Add Collider"))
	{
		if (ImGui::MenuItem("Box"))
			AddColliderToEntity(entity, Rune::ColliderType::Box);
		if (ImGui::MenuItem("Sphere"))
			AddColliderToEntity(entity, Rune::ColliderType::Sphere);
		if (ImGui::MenuItem("Capsule"))
			AddColliderToEntity(entity, Rune::ColliderType::Capsule);
		ImGui::Separator();
		if (ImGui::MenuItem("Bone Collider"))
			AddColliderToEntity(entity, Rune::ColliderType::Capsule, Rune::ColliderTarget::Bone);
		ImGui::EndMenu();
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

	ImGui::Separator();
	if (ImGui::MenuItem("Delete"))
	{
		SelectEntity(entity);
		DeleteSelectedEntity();
	}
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
	if (model && (model->primaryAnimationId != Rune::INVALID_ASSET_ID ||
		model->primarySkeletonId != Rune::INVALID_ASSET_ID))
	{
		registry.Emplace<Rune::AnimationComponent>(entity);
	}
	else
	{
		registry.Remove<Rune::AnimationComponent>(entity);
	}
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
}

void ClientLayer::ReparentBone(Rune::EntityId entity, int skeletonSlot, int boneIndex, int newParentBoneIndex)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
	const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
	if (!model || skeletonSlot < 0 || skeletonSlot >= static_cast<int>(model->skeletonIds.size()))
		return;
	const Rune::AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(skeletonSlot)];
	const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
	if (!skeleton || !CanReparentBone(*skeleton, boneIndex, newParentBoneIndex))
		return;

	// Preserve the bone's current world transform by expressing its local
	// transform relative to the new parent. The offset is applied after
	// animation sampling so the pose does not snap when parented elsewhere.
	const auto* animation = registry.TryGet<Rune::AnimationComponent>(entity);
	const Rune::AssetId clipId = animation && animation->Animation != Rune::INVALID_ASSET_ID
		? animation->Animation
		: model->primaryAnimationId;
	const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
	std::vector<glm::mat4> jointWorlds;
	Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, clip,
		animation ? animation->Time : 0.0f,
		animation ? &animation->BoneOverrides : nullptr, jointWorlds);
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

	auto boneName = [](const Rune::SkeletonAsset& asset, int index) {
		const Rune::SkeletonJoint& joint = asset.joints[static_cast<std::size_t>(index)];
		return joint.name.empty() ? "Bone " + std::to_string(index) : joint.name;
	};
	const std::string draggedName = boneName(*skeleton, boneIndex);
	const std::string parentName = boneName(*skeleton, newParentBoneIndex);
	if (!assets.SkeletonBoneReparent(skeletonId, boneIndex, newParentBoneIndex, newOffset))
		return;

	if (auto* mutableAnimation = registry.TryGet<Rune::AnimationComponent>(entity))
		mutableAnimation->BoneOverrides.clear();

	// Keep the drop target open next frame so the moved bone stays visible.
	m_ExpandBone = { entity, skeletonSlot, newParentBoneIndex };
	SelectEntity(entity);
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	RUNE_INFO("Reparented bone '{}' under '{}' on '{}'",
		draggedName, parentName, name ? name->Name.c_str() : "Entity");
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

