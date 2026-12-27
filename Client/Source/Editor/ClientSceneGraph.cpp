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
#include "imgui_internal.h"
#include <algorithm>
#include <string>
#include <utility>
#include <glm/glm.hpp>

namespace
{
	constexpr const char* EntityDragPayload = "RUNE_ENTITY";
	constexpr const char* ColliderDragPayloadType = "RUNE_COLLIDER";
	constexpr const char* ConstraintDragPayloadType = "RUNE_CONSTRAINT";
	constexpr const char* BoneDragPayloadType = "RUNE_BONE";

	struct ColliderDragPayload
	{
		Rune::EntityId Entity = Rune::InvalidEntityId;
		int ColliderIndex = -1;
	};

	struct ConstraintDragPayload
	{
		Rune::EntityId Owner = Rune::InvalidEntityId;
		int ConstraintIndex = -1;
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

	bool BodyRefsEqual(const Rune::PhysicsBodyRef& a, const Rune::PhysicsBodyRef& b)
	{
		return a.Entity == b.Entity && a.Collider == b.Collider;
	}

	bool PhysicsBodyRefUsableGet(const Rune::Registry& registry, const Rune::PhysicsBodyRef& ref)
	{
		if (ref.Entity == Rune::InvalidEntityId || !registry.Alive(ref.Entity))
			return false;
		const auto* body = registry.TryGet<Rune::RigidBodyComponent>(ref.Entity);
		if (ref.Collider < 0)
			return !body || (body->Enabled && !body->Ragdoll);
		if (!body || !body->Enabled)
			return false;
		if (ref.Collider >= static_cast<int>(body->Colliders.size()))
			return false;
		const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(ref.Collider)];
		return collider.Enabled && collider.Target == Rune::ColliderTarget::Bone;
	}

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

	bool ColliderPayloadGet(const ImGuiPayload* payload, const Rune::Registry& registry, Rune::PhysicsBodyRef& ref)
	{
		if (!payload || !payload->IsDataType(ColliderDragPayloadType) ||
			payload->DataSize != sizeof(ColliderDragPayload) || !payload->Data)
		{
			return false;
		}
		const auto& source = *static_cast<const ColliderDragPayload*>(payload->Data);
		ref = ColliderBodyRefGet(registry, source.Entity, source.ColliderIndex);
		return ref.Entity != Rune::InvalidEntityId;
	}

	bool ConstraintPayloadGet(const ImGuiPayload* payload, ConstraintDragPayload& constraint)
	{
		if (!payload || !payload->IsDataType(ConstraintDragPayloadType) ||
			payload->DataSize != sizeof(ConstraintDragPayload) || !payload->Data)
		{
			return false;
		}
		constraint = *static_cast<const ConstraintDragPayload*>(payload->Data);
		return constraint.Owner != Rune::InvalidEntityId && constraint.ConstraintIndex >= 0;
	}

	bool BonePayloadGet(const ImGuiPayload* payload, BoneDragPayload& bone)
	{
		if (!payload || !payload->IsDataType(BoneDragPayloadType) ||
			payload->DataSize != sizeof(BoneDragPayload) || !payload->Data)
		{
			return false;
		}
		bone = *static_cast<const BoneDragPayload*>(payload->Data);
		return bone.Entity != Rune::InvalidEntityId &&
			bone.SkeletonSlot >= 0 && bone.BoneIndex >= 0;
	}

	std::string PhysicsBodyRefLabelGet(const Rune::Registry& registry, const Rune::AssetRegistry& assets,
		const Rune::PhysicsBodyRef& ref);

	bool EntityBodyAvailableGet(const Rune::Registry& registry, Rune::EntityId entity)
	{
		return PhysicsBodyRefUsableGet(registry, Rune::PhysicsBodyRef{ entity, -1 });
	}

	void DrawDropHighlight(ImU32 color = IM_COL32(255, 180, 60, 255))
	{
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
			color, 0.0f, 0, 2.0f);
	}

	// ImGui rejects tree-node label clicks while Ctrl/Shift/Alt are held so
	// applications can implement multi-selection. Re-arm the node as active on
	// the press frame so modifier drags (reparent vs. constraint) still start.
	void ArmTreeDragWithModifiers()
	{
		const ImGuiIO& io = ImGui::GetIO();
		if (!(io.KeyCtrl || io.KeyAlt))
			return;
		if (!ImGui::IsItemHovered() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			return;
		ImGuiContext* context = ImGui::GetCurrentContext();
		if (!context || !context->CurrentWindow)
			return;
		ImGui::SetActiveID(ImGui::GetItemID(), context->CurrentWindow);
		context->ActiveIdMouseButton = ImGuiMouseButton_Left;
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

	const char* ColliderShapeName(Rune::ColliderType shape);

	std::string PhysicsBodyRefLabelGet(const Rune::Registry& registry, const Rune::AssetRegistry& assets,
		const Rune::PhysicsBodyRef& ref)
	{
		if (ref.Entity == Rune::InvalidEntityId)
			return "None";
		const auto* name = registry.TryGet<Rune::NameComponent>(ref.Entity);
		const std::string entityName = name ? name->Name : "Entity";
		if (ref.Collider < 0)
			return entityName + " (Entity)";
		const auto* body = registry.TryGet<Rune::RigidBodyComponent>(ref.Entity);
		if (!body || ref.Collider >= static_cast<int>(body->Colliders.size()))
			return entityName + " (Missing Collider)";
		const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(ref.Collider)];
		if (collider.Target == Rune::ColliderTarget::Bone)
		{
			const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, ref.Entity, collider.SkeletonSlot);
			if (skeleton && collider.BoneIndex >= 0 &&
				collider.BoneIndex < static_cast<int>(skeleton->joints.size()))
			{
				const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(collider.BoneIndex)];
				const std::string boneName = joint.name.empty()
					? "Bone " + std::to_string(collider.BoneIndex)
					: joint.name;
				return entityName + " / " + boneName + " (Bone Collider)";
			}
			return entityName + " / Bone " + std::to_string(collider.BoneIndex) + " (Bone Collider)";
		}
		return entityName + " / " + collider.Name + " (" + ColliderShapeName(collider.Shape) + ")";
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
	if (!m_IsPlaying)
		ArmTreeDragWithModifiers();
	if (!m_IsPlaying && ImGui::BeginDragDropSource())
	{
		BoneDragPayload payload{ entity, skeletonSlot, jointIndex };
		ImGui::SetDragDropPayload(BoneDragPayloadType, &payload, sizeof(payload));
		const auto* name = m_Scene.RegistryGet().TryGet<Rune::NameComponent>(entity);
		ImGui::Text("%s / %s", name ? name->Name.c_str() : "Entity", label.c_str());
		ImGui::TextDisabled("Drop on same-skeleton bone: reparent (Ctrl/Alt: constrain)\nDrop on another skeleton: constraint\nDrop on entity, collider or constraint to bind");
		ImGui::EndDragDropSource();
	}
	if (!m_IsPlaying)
		AcceptBoneDrop(entity, skeletonSlot, jointIndex);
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

	auto& registry = m_Scene.RegistryGet();
	const ImGuiPayload* payload = ImGui::GetDragDropPayload();

	Rune::EntityId child = Rune::InvalidEntityId;
	Rune::PhysicsBodyRef colliderRef;
	ConstraintDragPayload constraint;
	BoneDragPayload boneSource;
	if (EntityPayloadGet(payload, child))
	{
		const bool constraintDrop = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyAlt;
		if (constraintDrop && parent != Rune::InvalidEntityId)
		{
			const Rune::PhysicsBodyRef sourceRef{ child, -1 };
			const Rune::PhysicsBodyRef targetRef{ parent, -1 };
			if (child != parent && PhysicsBodyRefUsableGet(registry, sourceRef) &&
				PhysicsBodyRefUsableGet(registry, targetRef))
			{
				DrawDropHighlight();
				if (ImGui::AcceptDragDropPayload(EntityDragPayload))
					CreateConstraintBetweenBodies(parent, sourceRef, targetRef);
			}
		}
		else if (m_Scene.CanSetParent(child, parent))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(EntityDragPayload))
				ReparentEntity(child, parent);
		}
	}
	else if (ColliderPayloadGet(payload, registry, colliderRef) && parent != Rune::InvalidEntityId)
	{
		const Rune::PhysicsBodyRef targetRef{ parent, -1 };
		if (!BodyRefsEqual(colliderRef, targetRef) &&
			PhysicsBodyRefUsableGet(registry, colliderRef) &&
			EntityBodyAvailableGet(registry, parent))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(ColliderDragPayloadType))
				CreateConstraintBetweenBodies(parent, colliderRef, targetRef);
		}
	}
	else if (ConstraintPayloadGet(payload, constraint) && parent != Rune::InvalidEntityId &&
		constraint.Owner != parent)
	{
		const auto* sourceBody = registry.TryGet<Rune::RigidBodyComponent>(constraint.Owner);
		if (sourceBody && constraint.ConstraintIndex < static_cast<int>(sourceBody->Constraints.size()))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(ConstraintDragPayloadType))
				MoveConstraintToEntity(constraint.Owner, constraint.ConstraintIndex, parent);
		}
	}
	else if (BonePayloadGet(payload, boneSource) && parent != Rune::InvalidEntityId)
	{
		const Rune::PhysicsBodyRef targetRef{ parent, -1 };
		Rune::PhysicsBodyRef resolvedBone;
		bool needsBoneCollider = false;
		if (PhysicsBodyRefUsableGet(registry, targetRef) &&
			ResolveBoneBodyRef({ boneSource.Entity, boneSource.SkeletonSlot, boneSource.BoneIndex },
				resolvedBone, needsBoneCollider))
		{
			(void)needsBoneCollider;
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(BoneDragPayloadType))
			{
				const BoneDragInfo sourceBone{ boneSource.Entity, boneSource.SkeletonSlot, boneSource.BoneIndex };
				CreateConstraintBetweenBodies(parent, { boneSource.Entity, -1 }, targetRef, &sourceBone, nullptr);
			}
		}
	}
	ImGui::EndDragDropTarget();
}

void ClientLayer::AcceptBodyRefDrop(Rune::EntityId ownerEntity, const Rune::PhysicsBodyRef& targetRef,
	int existingConstraintIndex, bool existingBodyA)
{
	if (!ImGui::BeginDragDropTarget())
		return;

	auto& registry = m_Scene.RegistryGet();
	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	Rune::EntityId sourceEntity = Rune::InvalidEntityId;
	Rune::PhysicsBodyRef sourceRef;
	ConstraintDragPayload constraint;
	BoneDragPayload boneSource;
	const bool entityPayload = EntityPayloadGet(payload, sourceEntity);
	if (entityPayload)
		sourceRef = Rune::PhysicsBodyRef{ sourceEntity, -1 };
	const bool colliderPayload = !entityPayload && ColliderPayloadGet(payload, registry, sourceRef);
	BoneDragInfo sourceBone;
	bool bonePayload = false;
	bool boneNeedsCollider = false;
	if (!entityPayload && !colliderPayload && BonePayloadGet(payload, boneSource))
	{
		sourceBone = { boneSource.Entity, boneSource.SkeletonSlot, boneSource.BoneIndex };
		bonePayload = ResolveBoneBodyRef(sourceBone, sourceRef, boneNeedsCollider);
	}
	const bool constraintPayload = !entityPayload && !colliderPayload && !bonePayload &&
		ConstraintPayloadGet(payload, constraint);
	const bool sourceUsable = bonePayload ||
		((entityPayload || colliderPayload) && PhysicsBodyRefUsableGet(registry, sourceRef));

	if (existingConstraintIndex >= 0)
	{
		// Dropping an entity, collider or bone on a constraint endpoint binds that body.
		if ((entityPayload || colliderPayload || bonePayload) && sourceUsable)
		{
			DrawDropHighlight();
			if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(payload->DataType))
			{
				(void)accepted;
				if (bonePayload)
					SetConstraintEndpoint(ownerEntity, existingConstraintIndex, existingBodyA, sourceRef, &sourceBone);
				else
					SetConstraintEndpoint(ownerEntity, existingConstraintIndex, existingBodyA, sourceRef);
			}
		}
	}
	else if (entityPayload || colliderPayload || bonePayload)
	{
		const bool sameRef = bonePayload
			? (!boneNeedsCollider && BodyRefsEqual(sourceRef, targetRef))
			: BodyRefsEqual(sourceRef, targetRef);
		if (!sameRef && sourceUsable && PhysicsBodyRefUsableGet(registry, targetRef))
		{
			DrawDropHighlight();
			if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(payload->DataType))
			{
				(void)accepted;
				if (bonePayload)
					CreateConstraintBetweenBodies(ownerEntity, sourceRef, targetRef, &sourceBone, nullptr);
				else
					CreateConstraintBetweenBodies(ownerEntity, sourceRef, targetRef);
			}
		}
	}
	else if (constraintPayload)
	{
		// Dropping a constraint on a collider retargets its Body B.
		const auto* ownerBody = registry.TryGet<Rune::RigidBodyComponent>(constraint.Owner);
		if (ownerBody && constraint.ConstraintIndex < static_cast<int>(ownerBody->Constraints.size()) &&
			PhysicsBodyRefUsableGet(registry, targetRef))
		{
			DrawDropHighlight();
			if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(ConstraintDragPayloadType))
			{
				(void)accepted;
				SetConstraintEndpoint(constraint.Owner, constraint.ConstraintIndex, false, targetRef);
			}
		}
	}
	ImGui::EndDragDropTarget();
}

void ClientLayer::AcceptBoneDrop(Rune::EntityId entity, int skeletonSlot, int jointIndex)
{
	if (!ImGui::BeginDragDropTarget())
		return;

	auto& registry = m_Scene.RegistryGet();
	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	const BoneDragInfo targetBone{ entity, skeletonSlot, jointIndex };
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::SkeletonAsset* targetSkeleton = EntitySkeletonGet(registry, assets, entity, skeletonSlot);

	BoneDragPayload boneSource;
	Rune::EntityId sourceEntity = Rune::InvalidEntityId;
	Rune::PhysicsBodyRef colliderRef;
	ConstraintDragPayload constraint;
	if (BonePayloadGet(payload, boneSource))
	{
		const BoneDragInfo sourceBone{ boneSource.Entity, boneSource.SkeletonSlot, boneSource.BoneIndex };
		const bool sameEntitySkeleton = sourceBone.Entity == entity &&
			sourceBone.SkeletonSlot == skeletonSlot;
		const bool constraintModifier = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyAlt;

		// Reparenting is a pure skeleton hierarchy operation and must not depend
		// on the entity's physics body state. Ctrl/Alt always forces constraint
		// creation; bone drops across entities/skeletons are constraints because
		// there is no shared hierarchy to reparent within.
		if (!constraintModifier && sameEntitySkeleton && targetSkeleton &&
			CanReparentBone(*targetSkeleton, sourceBone.BoneIndex, jointIndex))
		{
			DrawDropHighlight(IM_COL32(80, 220, 120, 255));
			if (ImGui::AcceptDragDropPayload(BoneDragPayloadType))
			{
				m_PendingBoneSource = sourceBone;
				m_PendingBoneTarget = targetBone;
				m_PendingBoneReparent = true;
			}
		}
		else if ((constraintModifier || !sameEntitySkeleton) &&
			!(sameEntitySkeleton && sourceBone.BoneIndex == jointIndex))
		{
			Rune::PhysicsBodyRef resolvedTarget;
			bool needsTargetCollider = false;
			Rune::PhysicsBodyRef resolvedSource;
			bool needsSourceCollider = false;
			if (ResolveBoneBodyRef(targetBone, resolvedTarget, needsTargetCollider) &&
				ResolveBoneBodyRef(sourceBone, resolvedSource, needsSourceCollider) &&
				!(!needsSourceCollider && !needsTargetCollider &&
					BodyRefsEqual(resolvedSource, resolvedTarget)))
			{
				DrawDropHighlight(IM_COL32(255, 150, 60, 255));
				if (ImGui::AcceptDragDropPayload(BoneDragPayloadType))
				{
					CreateConstraintBetweenBodies(entity, { sourceBone.Entity, -1 },
						{ entity, -1 }, &sourceBone, &targetBone);
				}
			}
		}
	}
	else
	{
		Rune::PhysicsBodyRef resolvedTarget;
		bool needsTargetCollider = false;
		const bool targetValid = ResolveBoneBodyRef(targetBone, resolvedTarget, needsTargetCollider);
		if (targetValid && EntityPayloadGet(payload, sourceEntity))
		{
			const Rune::PhysicsBodyRef sourceRef{ sourceEntity, -1 };
			if (PhysicsBodyRefUsableGet(registry, sourceRef))
			{
				DrawDropHighlight();
				if (ImGui::AcceptDragDropPayload(EntityDragPayload))
					CreateConstraintBetweenBodies(entity, sourceRef, { entity, -1 }, nullptr, &targetBone);
			}
		}
		else if (targetValid && ColliderPayloadGet(payload, registry, colliderRef))
		{
			const bool sameRef = !needsTargetCollider && BodyRefsEqual(colliderRef, resolvedTarget);
			if (!sameRef && PhysicsBodyRefUsableGet(registry, colliderRef))
			{
				DrawDropHighlight();
				if (ImGui::AcceptDragDropPayload(ColliderDragPayloadType))
					CreateConstraintBetweenBodies(entity, colliderRef, { entity, -1 }, nullptr, &targetBone);
			}
		}
		else if (targetValid && ConstraintPayloadGet(payload, constraint))
		{
			const auto* ownerBody = registry.TryGet<Rune::RigidBodyComponent>(constraint.Owner);
			if (ownerBody && constraint.ConstraintIndex < static_cast<int>(ownerBody->Constraints.size()))
			{
				DrawDropHighlight();
				if (ImGui::AcceptDragDropPayload(ConstraintDragPayloadType))
				{
					SetConstraintEndpoint(constraint.Owner, constraint.ConstraintIndex, false,
						{ entity, -1 }, &targetBone);
				}
			}
		}
	}
	ImGui::EndDragDropTarget();
}

void ClientLayer::AcceptConstraintGroupDrop(Rune::EntityId entity)
{
	if (!ImGui::BeginDragDropTarget())
		return;

	auto& registry = m_Scene.RegistryGet();
	const ImGuiPayload* payload = ImGui::GetDragDropPayload();
	const Rune::PhysicsBodyRef targetRef{ entity, -1 };
	Rune::EntityId sourceEntity = Rune::InvalidEntityId;
	Rune::PhysicsBodyRef sourceRef;
	ConstraintDragPayload constraint;
	BoneDragPayload boneSource;
	if (EntityPayloadGet(payload, sourceEntity))
	{
		sourceRef = Rune::PhysicsBodyRef{ sourceEntity, -1 };
		if (sourceEntity != entity && PhysicsBodyRefUsableGet(registry, sourceRef) &&
			EntityBodyAvailableGet(registry, entity))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(EntityDragPayload))
				CreateConstraintBetweenBodies(entity, sourceRef, targetRef);
		}
	}
	else if (ColliderPayloadGet(payload, registry, sourceRef))
	{
		if (PhysicsBodyRefUsableGet(registry, sourceRef) && EntityBodyAvailableGet(registry, entity) &&
			!BodyRefsEqual(sourceRef, targetRef))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(ColliderDragPayloadType))
				CreateConstraintBetweenBodies(entity, sourceRef, targetRef);
		}
	}
	else if (BonePayloadGet(payload, boneSource))
	{
		Rune::PhysicsBodyRef resolvedBone;
		bool needsBoneCollider = false;
		const BoneDragInfo sourceBone{ boneSource.Entity, boneSource.SkeletonSlot, boneSource.BoneIndex };
		if (ResolveBoneBodyRef(sourceBone, resolvedBone, needsBoneCollider) &&
			EntityBodyAvailableGet(registry, entity))
		{
			(void)needsBoneCollider;
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(BoneDragPayloadType))
				CreateConstraintBetweenBodies(entity, { boneSource.Entity, -1 }, targetRef, &sourceBone, nullptr);
		}
	}
	else if (ConstraintPayloadGet(payload, constraint) && constraint.Owner != entity)
	{
		const auto* sourceBody = registry.TryGet<Rune::RigidBodyComponent>(constraint.Owner);
		if (sourceBody && constraint.ConstraintIndex < static_cast<int>(sourceBody->Constraints.size()))
		{
			DrawDropHighlight();
			if (ImGui::AcceptDragDropPayload(ConstraintDragPayloadType))
				MoveConstraintToEntity(constraint.Owner, constraint.ConstraintIndex, entity);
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

	const auto* initialBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
	const bool hasColliders = initialBody && !initialBody->Colliders.empty();
	const bool hasConstraints = initialBody && !initialBody->Constraints.empty();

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
	if (!m_IsPlaying)
		ArmTreeDragWithModifiers();
	if (!m_IsPlaying && ImGui::BeginDragDropSource())
	{
		ImGui::SetDragDropPayload(EntityDragPayload, &entity, sizeof(entity));
		ImGui::Text("%s", name ? name->Name.c_str() : "Entity");
		ImGui::TextDisabled("Drop on entity: reparent (Ctrl/Alt: constraint)\nDrop on a bone, collider or constraint endpoint to bind");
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
			const auto* collidersBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
			const int colliderCount = collidersBody ? static_cast<int>(collidersBody->Colliders.size()) : 0;
			const std::string label = "Colliders (" + std::to_string(colliderCount) + ")";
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
				const auto& assets = Rune::Application::Get().AssetRegistryGet();
				for (int colliderIndex = 0; colliderIndex < colliderCount; ++colliderIndex)
				{
					const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
					if (!currentBody || colliderIndex >= static_cast<int>(currentBody->Colliders.size()))
						break;
					// Copy the fields shown this frame: a drop target below may create a
					// rigid body on another entity and reallocate the component pool.
					const Rune::ColliderData collider = currentBody->Colliders[static_cast<std::size_t>(colliderIndex)];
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
						ImGui::Text("%s", itemLabel.c_str());
						ImGui::TextDisabled("Drop on an entity, bone, collider or constraint endpoint");
						ImGui::EndDragDropSource();
					}
					if (!m_IsPlaying)
						AcceptBodyRefDrop(entity, ColliderBodyRefGet(registry, entity, colliderIndex));
					if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
						SelectCollider(entity, colliderIndex);
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		const auto* constraintsBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		const int constraintCount = constraintsBody ? static_cast<int>(constraintsBody->Constraints.size()) : 0;
		if (constraintCount > 0)
		{
			const std::string label = "Constraints (" + std::to_string(constraintCount) + ")";
			ImGui::PushID("constraints");
			const bool constraintsOpen = ImGui::TreeNodeEx("##constraints",
				ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
			{
				SelectEntity(entity);
				m_ContextEntity = entity;
				m_OpenEntityContextMenu = true;
			}
			if (!m_IsPlaying)
				AcceptConstraintGroupDrop(entity);
			if (constraintsOpen)
			{
				const auto& assets = Rune::Application::Get().AssetRegistryGet();
				for (int constraintIndex = 0; constraintIndex < constraintCount; ++constraintIndex)
				{
					const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
					if (!currentBody || constraintIndex >= static_cast<int>(currentBody->Constraints.size()))
						break;
					// Copy for display: endpoint drops may create rigid bodies on other
					// entities and reallocate the component pool.
					const Rune::PhysicsConstraint constraint =
						currentBody->Constraints[static_cast<std::size_t>(constraintIndex)];
					const std::string itemLabel = constraint.Name + " (" + ConstraintTypeName(constraint.Type) + ")";
					const bool isSelected = m_SelectedEntity == entity &&
						m_PhysicsSelection == PhysicsSelection::Constraint &&
						m_SelectedConstraintIndex == constraintIndex;
					ImGuiTreeNodeFlags itemFlags = ImGuiTreeNodeFlags_OpenOnArrow |
						ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
					if (isSelected)
						itemFlags |= ImGuiTreeNodeFlags_Selected;

					ImGui::PushID(constraintIndex);
					const bool constraintOpen = ImGui::TreeNodeEx("##constraint", itemFlags, "%s", itemLabel.c_str());
					if (!m_IsPlaying && ImGui::BeginDragDropSource())
					{
						ConstraintDragPayload payload{ entity, constraintIndex };
						ImGui::SetDragDropPayload(ConstraintDragPayloadType, &payload, sizeof(payload));
						ImGui::Text("%s", itemLabel.c_str());
						ImGui::TextDisabled("Drop on an entity to move; on a bone, collider or endpoint to bind");
						ImGui::EndDragDropSource();
					}
					if (!m_IsPlaying)
						AcceptBodyRefDrop(entity, {}, constraintIndex, false);
					if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
					{
						SelectConstraint(entity, constraintIndex);
						m_ContextConstraintEntity = entity;
						m_ContextConstraintIndex = constraintIndex;
						m_OpenConstraintContextMenu = true;
					}
					if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
						SelectConstraint(entity, constraintIndex);
					if (constraintOpen)
					{
						ImGuiTreeNodeFlags endpointFlags = ImGuiTreeNodeFlags_Leaf |
							ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
						ImGui::PushID("bodyA");
						ImGui::TreeNodeEx("##endpoint", endpointFlags, "Body A: %s",
							PhysicsBodyRefLabelGet(registry, assets, constraint.BodyA).c_str());
						if (!m_IsPlaying)
							AcceptBodyRefDrop(entity, {}, constraintIndex, true);
						ImGui::PopID();
						ImGui::PushID("bodyB");
						ImGui::TreeNodeEx("##endpoint", endpointFlags, "Body B: %s",
							PhysicsBodyRefLabelGet(registry, assets, constraint.BodyB).c_str());
						if (!m_IsPlaying)
							AcceptBodyRefDrop(entity, {}, constraintIndex, false);
						ImGui::PopID();
						ImGui::TreePop();
					}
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
		RemoveConstraintFromEntity(m_ContextConstraintEntity, m_ContextConstraintIndex);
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
	int removeConstraint = -1;
	int removeCollider = -1;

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

	{
		const auto* bodyForMenu = registry.TryGet<Rune::RigidBodyComponent>(entity);
		const bool hasConstraints = bodyForMenu && !bodyForMenu->Constraints.empty();
		if (ImGui::BeginMenu("Remove Constraint", hasConstraints))
		{
			if (const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity))
			{
				const int count = static_cast<int>(currentBody->Constraints.size());
				for (int index = 0; index < count; ++index)
				{
					const Rune::PhysicsConstraint& constraint = currentBody->Constraints[static_cast<std::size_t>(index)];
					std::string label = "[" + std::to_string(index + 1) + "] " + constraint.Name +
						" (" + ConstraintTypeName(constraint.Type) + ")";
					label += "##removeConstraint" + std::to_string(index);
					if (ImGui::MenuItem(label.c_str()))
						removeConstraint = index;
				}
			}
			ImGui::EndMenu();
		}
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

	{
		const auto* bodyForMenu = registry.TryGet<Rune::RigidBodyComponent>(entity);
		const bool hasColliders = bodyForMenu && !bodyForMenu->Colliders.empty();
		if (ImGui::BeginMenu("Remove Collider", hasColliders))
		{
			if (const auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity))
			{
				const int count = static_cast<int>(currentBody->Colliders.size());
				for (int index = 0; index < count; ++index)
				{
					const Rune::ColliderData& collider = currentBody->Colliders[static_cast<std::size_t>(index)];
					std::string label = "[" + std::to_string(index + 1) + "] " + collider.Name +
						" (" + ColliderShapeName(collider.Shape) + ", " +
						(collider.Target == Rune::ColliderTarget::Bone ? "Bone" : "Entity") + ")";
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

	if (removeConstraint >= 0)
		RemoveConstraintFromEntity(entity, removeConstraint);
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

