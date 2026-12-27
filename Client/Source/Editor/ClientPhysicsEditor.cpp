#include "ClientLayer.h"
#include "Application-Client.h"
#include "Physics/PhysicsWorld.h"
#include "Physics/PhysicsColliderUtils.h"
#include "Physics/RagdollBuilder.h"
#include "Animation/AnimationSampler.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "log/log.h"
#include "imgui.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cstdio>
#include <string>

namespace
{
	const Rune::SkeletonAsset* EntitySkeletonGet(const Rune::Registry& registry, const Rune::AssetRegistry& assets,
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

	std::string BoneNameGet(const Rune::SkeletonAsset* skeleton, int boneIndex)
	{
		if (!skeleton || boneIndex < 0 || boneIndex >= static_cast<int>(skeleton->joints.size()))
			return "Unknown Bone";
		return skeleton->joints[static_cast<std::size_t>(boneIndex)].name;
	}

	struct PhysicsBodyChoice
	{
		Rune::PhysicsBodyRef Ref;
		std::string Label;
	};

	std::vector<PhysicsBodyChoice> PhysicsBodyChoicesGet(const Rune::Scene& scene, const Rune::AssetRegistry& assets)
	{
		std::vector<PhysicsBodyChoice> choices;
		const Rune::Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](Rune::EntityId entity) {
			const auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
			if (!body || !body->Enabled)
				return;
			const auto* name = registry.TryGet<Rune::NameComponent>(entity);
			const std::string entityName = name ? name->Name : "Entity";

			// Non-ragdoll entities always have an entity body (EmptyShape when
			// colliderless), so constraints can reference them directly.
			if (!body->Ragdoll)
				choices.push_back({ Rune::PhysicsBodyRef{ entity, -1 }, entityName + " (Entity)" });

			for (std::size_t index = 0; index < body->Colliders.size(); ++index)
			{
				const Rune::ColliderData& collider = body->Colliders[index];
				if (!collider.Enabled || collider.Target != Rune::ColliderTarget::Bone)
					continue;
				const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, entity, collider.SkeletonSlot);
				choices.push_back({
					Rune::PhysicsBodyRef{ entity, static_cast<int>(index) },
					entityName + " / " + BoneNameGet(skeleton, collider.BoneIndex) + " (Bone Collider)"
				});
			}
		});
		return choices;
	}

	int PhysicsBodyChoiceFind(const std::vector<PhysicsBodyChoice>& choices, const Rune::PhysicsBodyRef& ref)
	{
		for (int index = 0; index < static_cast<int>(choices.size()); ++index)
		{
			if (choices[static_cast<std::size_t>(index)].Ref.Entity == ref.Entity &&
				choices[static_cast<std::size_t>(index)].Ref.Collider == ref.Collider)
				return index;
		}
		return -1;
	}

	bool PhysicsBodyRefUsableGet(const Rune::Registry& registry, const Rune::PhysicsBodyRef& ref)
	{
		if (ref.Entity == Rune::InvalidEntityId || !registry.Alive(ref.Entity))
			return false;
		const auto* body = registry.TryGet<Rune::RigidBodyComponent>(ref.Entity);
		if (ref.Collider < 0)
			return !body || (body->Enabled && !body->Ragdoll); // Missing body is created for entity endpoints.
		if (!body || !body->Enabled)
			return false;
		if (ref.Collider >= static_cast<int>(body->Colliders.size()))
			return false;
		const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(ref.Collider)];
		return collider.Enabled && collider.Target == Rune::ColliderTarget::Bone;
	}

	struct PhysicsFieldEditResult
	{
		bool Changed = false;
		bool RemoveRequested = false;
	};

	PhysicsFieldEditResult RenderColliderFields(Rune::Scene& scene, Rune::EntityId entity,
		Rune::ColliderData& collider, const Rune::AssetRegistry& assets, const Rune::ModelAsset* modelAsset)
	{
		PhysicsFieldEditResult result;
		auto& registry = scene.RegistryGet();
		const char* colliderTypes[] = { "Box", "Sphere", "Capsule" };
		const char* targetTypes[] = { "Entity", "Bone" };

		char nameBuffer[128]{};
		std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", collider.Name.c_str());
		if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
			collider.Name = nameBuffer;

		int target = static_cast<int>(collider.Target);
		if (ImGui::Combo("Target", &target, targetTypes, IM_ARRAYSIZE(targetTypes)))
		{
			collider.Target = static_cast<Rune::ColliderTarget>(target);
			if (collider.Target == Rune::ColliderTarget::Bone)
			{
				collider.SkeletonSlot = 0;
				if (collider.BoneIndex < 0)
					collider.BoneIndex = 0;
			}
			result.Changed = true;
		}

		if (collider.Target == Rune::ColliderTarget::Bone)
		{
			const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, entity, collider.SkeletonSlot);
			if (skeleton)
			{
				if (modelAsset && modelAsset->skeletonIds.size() > 1)
				{
					const int slotCount = static_cast<int>(modelAsset->skeletonIds.size());
					if (ImGui::SliderInt("Skeleton Slot", &collider.SkeletonSlot, 0, slotCount - 1))
					{
						if (collider.SkeletonSlot < 0)
							collider.SkeletonSlot = 0;
						if (collider.SkeletonSlot >= slotCount)
							collider.SkeletonSlot = slotCount - 1;
						collider.BoneIndex = 0;
						skeleton = EntitySkeletonGet(registry, assets, entity, collider.SkeletonSlot);
						result.Changed = true;
					}
				}
				if (collider.BoneIndex < 0 || collider.BoneIndex >= static_cast<int>(skeleton->joints.size()))
					collider.BoneIndex = 0;

				if (ImGui::BeginCombo("Bone", BoneNameGet(skeleton, collider.BoneIndex).c_str()))
				{
					for (int jointIndex = 0; jointIndex < static_cast<int>(skeleton->joints.size()); ++jointIndex)
					{
						const bool selected = jointIndex == collider.BoneIndex;
						if (ImGui::Selectable(skeleton->joints[static_cast<std::size_t>(jointIndex)].name.c_str(), selected))
						{
							collider.BoneIndex = jointIndex;
							result.Changed = true;
						}
						if (selected)
							ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
			}
			else
			{
				ImGui::TextDisabled("Entity has no skeleton; bone collider unavailable");
			}
		}

		int shape = static_cast<int>(collider.Shape);
		if (ImGui::Combo("Shape", &shape, colliderTypes, IM_ARRAYSIZE(colliderTypes)))
		{
			collider.Shape = static_cast<Rune::ColliderType>(shape);
			result.Changed = true;
		}
		if (collider.Shape == Rune::ColliderType::Box)
		{
			if (ImGui::DragFloat3("Shape Size", &collider.ShapeSize.x, 0.05f, 0.01f, 1000.0f))
				result.Changed = true;
		}
		else
		{
			if (ImGui::DragFloat("Radius", &collider.Radius, 0.02f, 0.01f, 1000.0f))
				result.Changed = true;
			if (collider.Shape == Rune::ColliderType::Capsule &&
				ImGui::DragFloat("Height", &collider.Height, 0.05f, 0.02f, 1000.0f))
				result.Changed = true;
		}

		if (ImGui::DragFloat3("Local Position", &collider.LocalPosition.x, 0.05f))
			result.Changed = true;
		if (ImGui::DragFloat3("Local Rotation", &collider.LocalRotation.x, 0.5f))
			result.Changed = true;
		if (ImGui::Checkbox("Shape Enabled", &collider.Enabled))
			result.Changed = true;

		const char* fitLabel = collider.Target == Rune::ColliderTarget::Bone ? "Fit to Bone" : "Fit to Model Bounds";
		if (ImGui::Button(fitLabel))
		{
			if (collider.Target == Rune::ColliderTarget::Bone)
			{
				if (Rune::RagdollFitColliderToBone(scene, assets, entity, collider))
					result.Changed = true;
			}
			else if (modelAsset && modelAsset->hasBounds)
			{
				const glm::vec3 extent = glm::abs(modelAsset->boundsMax - modelAsset->boundsMin);
				collider.ShapeSize = {
					(std::max)(extent.x, 0.01f),
					(std::max)(extent.y, 0.01f),
					(std::max)(extent.z, 0.01f)
				};
				collider.Radius = (std::max)((std::max)(extent.x, extent.z) * 0.5f, 0.01f);
				collider.Height = (std::max)(extent.y, 0.02f);
				result.Changed = true;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Reset Shape"))
		{
			collider.ShapeSize = { 1.0f, 1.0f, 1.0f };
			collider.Radius = 0.5f;
			collider.Height = 1.0f;
			collider.LocalPosition = { 0.0f, 0.0f, 0.0f };
			collider.LocalRotation = { 0.0f, 0.0f, 0.0f };
			result.Changed = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Remove Collider"))
			result.RemoveRequested = true;
		return result;
	}

	PhysicsFieldEditResult RenderConstraintFields(Rune::Scene& scene, Rune::PhysicsConstraint& constraint,
		const Rune::AssetRegistry& assets, const std::vector<PhysicsBodyChoice>& bodyChoices)
	{
		PhysicsFieldEditResult result;
		auto endpointCombo = [&](const char* label, Rune::PhysicsBodyRef& ref) {
			const int current = PhysicsBodyChoiceFind(bodyChoices, ref);
			const char* preview = current >= 0 ? bodyChoices[static_cast<std::size_t>(current)].Label.c_str() : "None";
			if (ImGui::BeginCombo(label, preview))
			{
				for (int choiceIndex = 0; choiceIndex < static_cast<int>(bodyChoices.size()); ++choiceIndex)
				{
					const PhysicsBodyChoice& choice = bodyChoices[static_cast<std::size_t>(choiceIndex)];
					if (ImGui::Selectable(choice.Label.c_str(), choiceIndex == current))
					{
						ref = choice.Ref;
						result.Changed = true;
					}
					if (choiceIndex == current)
						ImGui::SetItemDefaultFocus();
				}
				if (bodyChoices.empty())
					ImGui::TextDisabled("No physics bodies available");
				ImGui::EndCombo();
			}
		};

		char nameBuffer[128]{};
		std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", constraint.Name.c_str());
		if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
			constraint.Name = nameBuffer;

		const char* constraintTypes[] = { "Fixed", "Point", "Hinge", "Slider", "Swing Twist" };
		int type = static_cast<int>(constraint.Type);
		if (ImGui::Combo("Type", &type, constraintTypes, IM_ARRAYSIZE(constraintTypes)))
		{
			const auto previous = constraint.Type;
			constraint.Type = static_cast<Rune::ConstraintType>(type);
			if (constraint.Type != previous)
			{
				if (constraint.Type == Rune::ConstraintType::Hinge &&
					constraint.LimitsMin == -180.0f && constraint.LimitsMax == 180.0f)
				{
					constraint.LimitsMin = -45.0f;
					constraint.LimitsMax = 45.0f;
				}
				else if (constraint.Type == Rune::ConstraintType::Slider &&
					constraint.LimitsMin == -180.0f && constraint.LimitsMax == 180.0f)
				{
					constraint.LimitsMin = -1.0f;
					constraint.LimitsMax = 1.0f;
				}
				else if (constraint.Type == Rune::ConstraintType::SwingTwist &&
					constraint.LimitsMin == -180.0f && constraint.LimitsMax == 180.0f)
				{
					constraint.LimitsMin = -35.0f;
					constraint.LimitsMax = 35.0f;
					constraint.ConeAngle = 40.0f;
					constraint.Friction = 0.05f;
				}
			}
			result.Changed = true;
		}

		endpointCombo("Body A", constraint.BodyA);
		endpointCombo("Body B", constraint.BodyB);
		if (ImGui::DragFloat3("Anchor A", &constraint.LocalAnchorA.x, 0.05f))
			result.Changed = true;
		if (ImGui::DragFloat3("Anchor B", &constraint.LocalAnchorB.x, 0.05f))
			result.Changed = true;

		if (constraint.Type == Rune::ConstraintType::Hinge ||
			constraint.Type == Rune::ConstraintType::Slider ||
			constraint.Type == Rune::ConstraintType::SwingTwist)
		{
			if (ImGui::DragFloat3("Axis", &constraint.Axis.x, 0.05f))
				result.Changed = true;
			if (constraint.Type == Rune::ConstraintType::Hinge)
			{
				if (ImGui::DragFloat2("Limits (deg)", &constraint.LimitsMin, 0.5f, -180.0f, 180.0f))
					result.Changed = true;
			}
			else if (constraint.Type == Rune::ConstraintType::Slider)
			{
				if (ImGui::DragFloat2("Limits (m)", &constraint.LimitsMin, 0.05f, -1000.0f, 1000.0f))
					result.Changed = true;
			}
			else
			{
				if (ImGui::DragFloat("Swing Cone (deg)", &constraint.ConeAngle, 0.5f, 0.0f, 180.0f))
					result.Changed = true;
				if (ImGui::DragFloat2("Twist Limits (deg)", &constraint.LimitsMin, 0.5f, -180.0f, 180.0f))
					result.Changed = true;
			}
			if (ImGui::DragFloat("Joint Friction", &constraint.Friction, 0.01f, 0.0f, 1000.0f))
				result.Changed = true;
		}

		if (ImGui::Button("Align Anchor B to A"))
		{
			const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(scene, assets, constraint.BodyA);
			const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(scene, assets, constraint.BodyB);
			const glm::vec3 worldAnchorA = glm::vec3(worldA * glm::vec4(constraint.LocalAnchorA, 1.0f));
			constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(worldAnchorA, 1.0f));
			result.Changed = true;
		}

		if (ImGui::DragInt("Solver Priority", &constraint.Priority, 1, 0, 1000))
			result.Changed = true;
		if (ImGui::Checkbox("Constraint Enabled", &constraint.Enabled))
			result.Changed = true;
		if (ImGui::Button("Remove Constraint"))
			result.RemoveRequested = true;
		return result;
	}
}

bool ClientLayer::ResolveBoneBodyRef(const BoneDragInfo& bone, Rune::PhysicsBodyRef& resolved,
	bool& needsCollider) const
{
	resolved = {};
	needsCollider = false;
	const auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(bone.Entity) || bone.SkeletonSlot < 0 || bone.BoneIndex < 0)
		return false;
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(bone.Entity);
	const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
	if (!model || bone.SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
		return false;
	const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(
		model->skeletonIds[static_cast<std::size_t>(bone.SkeletonSlot)]);
	if (!skeleton || bone.BoneIndex >= static_cast<int>(skeleton->joints.size()))
		return false;

	const auto* body = registry.TryGet<Rune::RigidBodyComponent>(bone.Entity);
	if (body && !body->Enabled)
		return false;
	if (body)
	{
		for (int index = 0; index < static_cast<int>(body->Colliders.size()); ++index)
		{
			const Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(index)];
			if (collider.Enabled && collider.Target == Rune::ColliderTarget::Bone &&
				collider.SkeletonSlot == bone.SkeletonSlot && collider.BoneIndex == bone.BoneIndex)
			{
				resolved = { bone.Entity, index };
				return true;
			}
		}
	}

	needsCollider = true;
	resolved = { bone.Entity, -1 };
	return true;
}

Rune::PhysicsBodyRef ClientLayer::EnsureBoneCollider(const BoneDragInfo& bone)
{
	auto& registry = m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (!registry.Alive(bone.Entity))
		return {};

	Rune::RigidBodyComponent* body = registry.TryGet<Rune::RigidBodyComponent>(bone.Entity);
	if (!body)
		body = &registry.Emplace<Rune::RigidBodyComponent>(bone.Entity);

	Rune::ColliderData collider;
	collider.Name = "Bone Collider";
	collider.Target = Rune::ColliderTarget::Bone;
	collider.Shape = Rune::ColliderType::Capsule;
	collider.SkeletonSlot = bone.SkeletonSlot;
	collider.BoneIndex = bone.BoneIndex;
	const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, bone.Entity, bone.SkeletonSlot);
	const std::string boneName = BoneNameGet(skeleton, bone.BoneIndex);
	if (!boneName.empty())
		collider.Name += " (" + boneName + ")";
	Rune::RagdollFitColliderToBone(m_Scene, assets, bone.Entity, collider);
	body->Colliders.push_back(std::move(collider));
	return { bone.Entity, static_cast<int>(body->Colliders.size()) - 1 };
}

void ClientLayer::RenderPhysicsControls()
{
	auto& registry = m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_SelectedEntity);
	if (!body)
	{
		ImGui::TextDisabled("No rigid body");
		if (ImGui::Button("Add Rigid Body"))
		{
			auto& added = registry.Emplace<Rune::RigidBodyComponent>(m_SelectedEntity);
			Rune::ColliderData collider;
			collider.Name = "Collider";
			added.Colliders.push_back(collider);
			m_PhysicsRebuildPending = false;
			if (m_PhysicsWorld)
				m_PhysicsWorld->Rebuild(m_Scene);
		}
		return;
	}

	bool changed = false;
	const char* motionTypes[] = { "Static", "Kinematic", "Dynamic" };
	int motion = static_cast<int>(body->Motion);
	if (ImGui::Combo("Motion", &motion, motionTypes, IM_ARRAYSIZE(motionTypes)))
	{
		body->Motion = static_cast<Rune::RigidBodyType>(motion);
		changed = true;
	}
	if (ImGui::DragFloat("Mass", &body->Mass, 0.05f, 0.001f, 100000.0f))
		changed = true;
	if (ImGui::DragFloat("Friction", &body->Friction, 0.05f, 0.0f, 10.0f))
		changed = true;
	if (ImGui::DragFloat("Restitution", &body->Restitution, 0.05f, 0.0f, 2.0f))
		changed = true;
	if (ImGui::DragFloat("Gravity Scale", &body->GravityScale, 0.05f, -10.0f, 10.0f))
		changed = true;
	if (ImGui::Checkbox("Enabled", &body->Enabled))
		changed = true;
	if (ImGui::Checkbox("Ragdoll (Dynamic Bone Colliders)", &body->Ragdoll))
	{
		changed = true;
		if (body->Ragdoll)
		{
			bool hasBoneCollider = false;
			bool hasBoneConstraint = false;
			for (const Rune::ColliderData& collider : body->Colliders)
			{
				if (collider.Target == Rune::ColliderTarget::Bone)
					hasBoneCollider = true;
			}
			for (const Rune::PhysicsConstraint& constraint : body->Constraints)
			{
				if (constraint.BodyA.Entity == m_SelectedEntity &&
					constraint.BodyB.Entity == m_SelectedEntity &&
					constraint.BodyA.Collider >= 0 && constraint.BodyB.Collider >= 0)
					hasBoneConstraint = true;
			}
			if (!hasBoneCollider || !hasBoneConstraint)
			{
				const Rune::RagdollBuildResult result = Rune::RagdollBuild(m_Scene, assets, m_SelectedEntity, 0);
				if (result.BoneColliders > 0)
				{
					RUNE_INFO("Built ragdoll: {} bone colliders, {} aligned joints",
						result.BoneColliders, result.Constraints);
				}
			}
		}
		else if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_SelectedEntity))
		{
			animation->BoneOverrides.clear();
		}
	}
	if (body->Ragdoll)
		ImGui::TextDisabled("Dynamic bone colliders drive the skeleton pose.");
	if (ImGui::Button("Build Ragdoll From Skeleton"))
	{
		const Rune::RagdollBuildResult result = Rune::RagdollBuild(m_Scene, assets, m_SelectedEntity, 0);
		if (result.BoneColliders > 0)
		{
			RUNE_INFO("Built ragdoll: {} bone colliders, {} aligned joints",
				result.BoneColliders, result.Constraints);
			changed = true;
		}
		else
		{
			RUNE_WARN("Cannot build ragdoll: selected entity has no skeleton");
		}
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Fits colliders along each bone and aligns swing-twist joints at bone pivots.");

	const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
	const Rune::ModelAsset* modelAsset = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;

	ImGui::SeparatorText("Colliders");
	int removeCollider = -1;

	for (int colliderIndex = 0; colliderIndex < static_cast<int>(body->Colliders.size()); ++colliderIndex)
	{
		Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
		ImGui::PushID(colliderIndex);
		const std::string header = collider.Name + "##collider" + std::to_string(colliderIndex);
		if (ImGui::CollapsingHeader(header.c_str(),
			colliderIndex == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None))
		{
			const PhysicsFieldEditResult result = RenderColliderFields(m_Scene, m_SelectedEntity, collider, assets, modelAsset);
			if (result.Changed)
				changed = true;
			if (result.RemoveRequested)
				removeCollider = colliderIndex;
		}
		ImGui::PopID();
	}

	if (removeCollider >= 0 && removeCollider < static_cast<int>(body->Colliders.size()))
	{
		RemoveColliderFromEntity(m_SelectedEntity, removeCollider, false);
		return;
	}

	if (ImGui::Button("Add Collider"))
	{
		Rune::ColliderData collider;
		collider.Name = "Collider " + std::to_string(body->Colliders.size() + 1);
		body->Colliders.push_back(collider);
		changed = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Add Bone Collider"))
	{
		const Rune::SkeletonAsset* skeleton = EntitySkeletonGet(registry, assets, m_SelectedEntity, 0);
		if (skeleton)
		{
			Rune::ColliderData collider;
			collider.Name = "Bone Collider";
			collider.Target = Rune::ColliderTarget::Bone;
			collider.SkeletonSlot = 0;
			collider.BoneIndex = 0;
			Rune::RagdollFitColliderToBone(m_Scene, assets, m_SelectedEntity, collider);
			body->Colliders.push_back(collider);
			changed = true;
		}
		else
		{
			RUNE_WARN("Cannot add bone collider: selected entity has no skeleton");
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Reset Properties"))
	{
		body->Mass = 1.0f;
		body->Friction = 0.5f;
		body->Restitution = 0.0f;
		body->GravityScale = 1.0f;
		changed = true;
	}

	ImGui::SeparatorText("Constraints");
	const std::vector<PhysicsBodyChoice> bodyChoices = PhysicsBodyChoicesGet(m_Scene, assets);
	int removeConstraint = -1;
	for (int constraintIndex = 0; constraintIndex < static_cast<int>(body->Constraints.size()); ++constraintIndex)
	{
		Rune::PhysicsConstraint& constraint = body->Constraints[static_cast<std::size_t>(constraintIndex)];
		ImGui::PushID(constraintIndex + 1000);
		const std::string header = constraint.Name + "##constraint" + std::to_string(constraintIndex);
		if (ImGui::CollapsingHeader(header.c_str(),
			constraintIndex == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None))
		{
			const PhysicsFieldEditResult result = RenderConstraintFields(m_Scene, constraint, assets, bodyChoices);
			if (result.Changed)
				changed = true;
			if (result.RemoveRequested)
				removeConstraint = constraintIndex;
		}
		ImGui::PopID();
	}

	if (removeConstraint >= 0 && removeConstraint < static_cast<int>(body->Constraints.size()))
	{
		RemoveConstraintFromEntity(m_SelectedEntity, removeConstraint, false);
		return;
	}

	if (ImGui::Button("Add Constraint"))
	{
		Rune::PhysicsConstraint constraint;
		constraint.Name = "Constraint " + std::to_string(body->Constraints.size() + 1);
		constraint.Type = Rune::ConstraintType::Fixed;
		const int entityBodyIndex = PhysicsBodyChoiceFind(bodyChoices, Rune::PhysicsBodyRef{ m_SelectedEntity, -1 });
		if (entityBodyIndex >= 0)
			constraint.BodyA = bodyChoices[static_cast<std::size_t>(entityBodyIndex)].Ref;
		else if (!bodyChoices.empty())
			constraint.BodyA = bodyChoices.front().Ref;
		if (!bodyChoices.empty())
		{
			const int otherIndex = PhysicsBodyChoiceFind(bodyChoices, constraint.BodyA) == 0 && bodyChoices.size() > 1 ? 1 : 0;
			constraint.BodyB = bodyChoices[static_cast<std::size_t>(otherIndex)].Ref;
		}
		if (constraint.BodyA.Entity != Rune::InvalidEntityId &&
			constraint.BodyB.Entity != Rune::InvalidEntityId)
		{
			// Place both anchors on the same world point in the current pose so the
			// constraint starts aligned instead of snapping at the first step.
			const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyA);
			const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyB);
			const glm::vec3 anchorWorld = glm::vec3(worldA * glm::vec4(constraint.LocalAnchorA, 1.0f));
			constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(anchorWorld, 1.0f));
			if (constraint.BodyA.Collider >= 0 && constraint.BodyB.Collider >= 0)
			{
				constraint.Type = Rune::ConstraintType::SwingTwist;
				constraint.ConeAngle = 40.0f;
				constraint.LimitsMin = -35.0f;
				constraint.LimitsMax = 35.0f;
				constraint.Friction = 0.05f;
			}
		}
		body->Constraints.push_back(std::move(constraint));
		changed = true;
	}

	if (changed)
	{
		// Drag edits rebuild once the widget is released instead of every frame.
		if (ImGui::IsAnyItemActive())
			m_PhysicsRebuildPending = true;
		else if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
	}

	if (ImGui::Button("Remove Rigid Body"))
	{
		if (auto* animation = registry.TryGet<Rune::AnimationComponent>(m_SelectedEntity))
			animation->BoneOverrides.clear();
		registry.Remove<Rune::RigidBodyComponent>(m_SelectedEntity);
		ClearPhysicsSelection();
		m_PhysicsRebuildPending = false;
		if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
	}
}

void ClientLayer::AddColliderToEntity(Rune::EntityId entity, Rune::ColliderType shape, Rune::ColliderTarget target)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (target == Rune::ColliderTarget::Bone &&
		!EntitySkeletonGet(registry, assets, entity, 0))
	{
		const auto* name = registry.TryGet<Rune::NameComponent>(entity);
		RUNE_WARN("Cannot add bone collider: '{}' has no skeleton",
			name ? name->Name.c_str() : "Entity");
		return;
	}

	m_History.Begin(m_Scene, m_SelectedEntity);
	Rune::RigidBodyComponent* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (!body)
		body = &registry.Emplace<Rune::RigidBodyComponent>(entity);

	Rune::ColliderData collider;
	collider.Target = target;
	if (target == Rune::ColliderTarget::Bone)
	{
		collider.Name = "Bone Collider";
		collider.Shape = Rune::ColliderType::Capsule;
		collider.SkeletonSlot = 0;
		collider.BoneIndex = 0;
		Rune::RagdollFitColliderToBone(m_Scene, assets, entity, collider);
	}
	else
	{
		collider.Name = "Collider " + std::to_string(body->Colliders.size() + 1);
		collider.Shape = shape;
	}
	body->Colliders.push_back(std::move(collider));
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Collider;
	m_SelectedColliderIndex = static_cast<int>(body->Colliders.size()) - 1;
	m_SelectedConstraintIndex = -1;
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
}

void ClientLayer::AddConstraintToEntity(Rune::EntityId entity, Rune::ConstraintType type)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	m_History.Begin(m_Scene, m_SelectedEntity);
	Rune::RigidBodyComponent* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (!body)
		body = &registry.Emplace<Rune::RigidBodyComponent>(entity);

	const std::vector<PhysicsBodyChoice> bodyChoices = PhysicsBodyChoicesGet(m_Scene, assets);
	Rune::PhysicsConstraint constraint;
	constraint.Name = "Constraint " + std::to_string(body->Constraints.size() + 1);
	constraint.Type = type;
	if (type == Rune::ConstraintType::Hinge)
	{
		constraint.LimitsMin = -45.0f;
		constraint.LimitsMax = 45.0f;
	}
	else if (type == Rune::ConstraintType::Slider)
	{
		constraint.LimitsMin = -1.0f;
		constraint.LimitsMax = 1.0f;
	}
	else if (type == Rune::ConstraintType::SwingTwist)
	{
		constraint.LimitsMin = -35.0f;
		constraint.LimitsMax = 35.0f;
		constraint.ConeAngle = 40.0f;
		constraint.Friction = 0.05f;
	}

	const int entityBodyIndex = PhysicsBodyChoiceFind(bodyChoices, Rune::PhysicsBodyRef{ entity, -1 });
	if (entityBodyIndex >= 0)
		constraint.BodyA = bodyChoices[static_cast<std::size_t>(entityBodyIndex)].Ref;
	else if (!bodyChoices.empty())
		constraint.BodyA = bodyChoices.front().Ref;
	if (!bodyChoices.empty())
	{
		const int aIndex = PhysicsBodyChoiceFind(bodyChoices, constraint.BodyA);
		const int otherIndex = bodyChoices.size() > 1 && aIndex == 0 ? 1 : 0;
		constraint.BodyB = bodyChoices[static_cast<std::size_t>(otherIndex)].Ref;
	}
	if (constraint.BodyA.Entity != Rune::InvalidEntityId &&
		constraint.BodyB.Entity != Rune::InvalidEntityId)
	{
		// Place both anchors on the same world point in the current pose so the
		// constraint starts aligned instead of snapping at the first step.
		const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyA);
		const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyB);
		const glm::vec3 anchorWorld = glm::vec3(worldA * glm::vec4(constraint.LocalAnchorA, 1.0f));
		constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(anchorWorld, 1.0f));
	}

	body->Constraints.push_back(std::move(constraint));
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Constraint;
	m_SelectedConstraintIndex = static_cast<int>(body->Constraints.size()) - 1;
	m_SelectedColliderIndex = -1;
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
}

void ClientLayer::RenderSelectedPhysicsInspector()
{
	ValidatePhysicsSelection();
	auto& registry = m_Scene.RegistryGet();
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (m_PhysicsSelection == PhysicsSelection::None)
	{
		ImGui::TextDisabled("No physics item selected");
		return;
	}

	const auto* name = registry.TryGet<Rune::NameComponent>(m_SelectedEntity);
	if (ImGui::Button("Back to Entity"))
	{
		ClearPhysicsSelection();
		return;
	}
	ImGui::SameLine();
	ImGui::TextDisabled("%s", name ? name->Name.c_str() : "Entity");

	if (m_PhysicsSelection == PhysicsSelection::Bone)
	{
		const auto* mesh = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
		const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		const Rune::SkeletonAsset* skeleton = nullptr;
		if (model && m_SelectedBoneSkeletonSlot >= 0 &&
			m_SelectedBoneSkeletonSlot < static_cast<int>(model->skeletonIds.size()))
		{
			skeleton = assets.SkeletonTryGet(
				model->skeletonIds[static_cast<std::size_t>(m_SelectedBoneSkeletonSlot)]);
		}
		if (!skeleton || m_SelectedBoneIndex < 0 ||
			m_SelectedBoneIndex >= static_cast<int>(skeleton->joints.size()))
		{
			ClearPhysicsSelection();
			return;
		}

		auto jointNameGet = [&](int index) -> std::string {
			const Rune::SkeletonJoint& item = skeleton->joints[static_cast<std::size_t>(index)];
			return item.name.empty() ? "Bone " + std::to_string(index) : item.name;
		};
		const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(m_SelectedBoneIndex)];
		ImGui::SeparatorText("Bone");
		ImGui::Text("Name: %s", jointNameGet(m_SelectedBoneIndex).c_str());
		ImGui::Text("Skeleton: %s", skeleton->name.c_str());
		ImGui::Text("Slot: %d   Index: %d / %zu",
			m_SelectedBoneSkeletonSlot, m_SelectedBoneIndex, skeleton->joints.size());
		if (joint.parent >= 0 && joint.parent < static_cast<int>(skeleton->joints.size()))
			ImGui::Text("Parent: %s", jointNameGet(joint.parent).c_str());
		else
			ImGui::TextUnformatted("Parent: None");

		std::string childNames;
		int childCount = 0;
		for (int index = 0; index < static_cast<int>(skeleton->joints.size()); ++index)
		{
			if (skeleton->joints[static_cast<std::size_t>(index)].parent != m_SelectedBoneIndex)
				continue;
			if (childCount > 0)
				childNames += ", ";
			childNames += jointNameGet(index);
			++childCount;
		}
		ImGui::Text("Children: %d", childCount);
		if (childCount > 0)
			ImGui::TextWrapped("%s", childNames.c_str());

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

		const auto* animation = registry.TryGet<Rune::AnimationComponent>(m_SelectedEntity);
		const Rune::AssetId clipId = animation && animation->Animation != Rune::INVALID_ASSET_ID
			? animation->Animation
			: model->primaryAnimationId;
		const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
		Rune::EvaluateSkeletonJointWorldMatrices(*skeleton, clip,
			animation ? animation->Time : 0.0f,
			animation ? &animation->BoneOverrides : nullptr, m_BonePoseWorlds);
		if (m_SelectedBoneIndex < static_cast<int>(m_BonePoseWorlds.size()))
		{
			const glm::vec3 worldPosition(m_BonePoseWorlds[static_cast<std::size_t>(m_SelectedBoneIndex)][3]);
			ImGui::SeparatorText("Current Pose");
			ImGui::Text("World Position: %.3f, %.3f, %.3f",
				worldPosition.x, worldPosition.y, worldPosition.z);
		}

		int attachedColliders = 0;
		if (const auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_SelectedEntity))
		{
			for (const Rune::ColliderData& collider : body->Colliders)
			{
				if (collider.Target == Rune::ColliderTarget::Bone &&
					collider.SkeletonSlot == m_SelectedBoneSkeletonSlot &&
					collider.BoneIndex == m_SelectedBoneIndex && collider.Enabled)
				{
					++attachedColliders;
				}
			}
		}
		ImGui::Text("Bone Colliders: %d", attachedColliders);
		return;
	}

	auto* body = registry.TryGet<Rune::RigidBodyComponent>(m_SelectedEntity);
	if (!body)
	{
		ClearPhysicsSelection();
		ImGui::TextDisabled("No physics item selected");
		return;
	}

	bool changed = false;
	if (m_PhysicsSelection == PhysicsSelection::Collider)
	{
		if (m_SelectedColliderIndex < 0 ||
			m_SelectedColliderIndex >= static_cast<int>(body->Colliders.size()))
		{
			ClearPhysicsSelection();
			return;
		}
		Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(m_SelectedColliderIndex)];
		ImGui::SeparatorText("Collider");
		const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
		const Rune::ModelAsset* modelAsset = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
		ImGui::PushID("focusedCollider");
		const PhysicsFieldEditResult result =
			RenderColliderFields(m_Scene, m_SelectedEntity, collider, assets, modelAsset);
		ImGui::PopID();
		if (result.RemoveRequested)
		{
			RemoveColliderFromEntity(m_SelectedEntity, m_SelectedColliderIndex, false);
		}
		else if (result.Changed)
		{
			changed = true;
		}
	}
	else if (m_PhysicsSelection == PhysicsSelection::Constraint)
	{
		if (m_SelectedConstraintIndex < 0 ||
			m_SelectedConstraintIndex >= static_cast<int>(body->Constraints.size()))
		{
			ClearPhysicsSelection();
			return;
		}
		Rune::PhysicsConstraint& constraint = body->Constraints[static_cast<std::size_t>(m_SelectedConstraintIndex)];
		ImGui::SeparatorText("Constraint");
		const std::vector<PhysicsBodyChoice> bodyChoices = PhysicsBodyChoicesGet(m_Scene, assets);
		ImGui::PushID("focusedConstraint");
		const PhysicsFieldEditResult result = RenderConstraintFields(m_Scene, constraint, assets, bodyChoices);
		ImGui::PopID();
		if (result.RemoveRequested)
		{
			RemoveConstraintFromEntity(m_SelectedEntity, m_SelectedConstraintIndex, false);
		}
		else if (result.Changed)
		{
			changed = true;
		}
	}

	if (changed)
	{
		if (ImGui::IsAnyItemActive())
			m_PhysicsRebuildPending = true;
		else if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
	}
}

bool ClientLayer::CreateConstraintBetweenBodies(Rune::EntityId ownerEntity,
	const Rune::PhysicsBodyRef& bodyA, const Rune::PhysicsBodyRef& bodyB,
	const BoneDragInfo* boneA, const BoneDragInfo* boneB)
{
	auto& registry = m_Scene.RegistryGet();
	Rune::PhysicsBodyRef refA = bodyA;
	Rune::PhysicsBodyRef refB = bodyB;
	bool needsColliderA = false;
	bool needsColliderB = false;
	if (boneA && !ResolveBoneBodyRef(*boneA, refA, needsColliderA))
	{
		RUNE_WARN("Cannot create constraint: source bone is missing or disabled");
		return false;
	}
	if (boneB && !ResolveBoneBodyRef(*boneB, refB, needsColliderB))
	{
		RUNE_WARN("Cannot create constraint: target bone is missing or disabled");
		return false;
	}
	if (refA.Entity == Rune::InvalidEntityId || refB.Entity == Rune::InvalidEntityId)
	{
		RUNE_WARN("Cannot create constraint: both endpoints must be assigned");
		return false;
	}
	const bool sameBone = boneA && boneB &&
		boneA->Entity == boneB->Entity &&
		boneA->SkeletonSlot == boneB->SkeletonSlot &&
		boneA->BoneIndex == boneB->BoneIndex;
	if (sameBone || (!needsColliderA && !needsColliderB &&
		refA.Entity == refB.Entity && refA.Collider == refB.Collider))
	{
		RUNE_WARN("Cannot create constraint between the same physics body");
		return false;
	}

	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const bool usableA = needsColliderA || PhysicsBodyRefUsableGet(registry, refA);
	const bool usableB = needsColliderB || PhysicsBodyRefUsableGet(registry, refB);
	if (!usableA || !usableB)
	{
		RUNE_WARN("Cannot create constraint: endpoint body is disabled, ragdoll-only, or missing its collider");
		return false;
	}
	if (!registry.Alive(ownerEntity))
		return false;

	m_History.Begin(m_Scene, m_SelectedEntity);
	if (needsColliderA)
		refA = EnsureBoneCollider(*boneA);
	if (needsColliderB)
		refB = EnsureBoneCollider(*boneB);
	if ((needsColliderA && refA.Collider < 0) || (needsColliderB && refB.Collider < 0))
	{
		m_History.Cancel();
		RUNE_WARN("Cannot create constraint: failed to create a bone collider");
		return false;
	}
	auto ensureRigidBody = [&](Rune::EntityId entity) -> Rune::RigidBodyComponent* {
		Rune::RigidBodyComponent* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!body)
			body = &registry.Emplace<Rune::RigidBodyComponent>(entity);
		return body;
	};
	if (!boneA && refA.Collider < 0)
		ensureRigidBody(refA.Entity);
	if (!boneB && refB.Collider < 0)
		ensureRigidBody(refB.Entity);
	Rune::RigidBodyComponent* ownerBody = ensureRigidBody(ownerEntity);

	Rune::PhysicsConstraint constraint;
	constraint.Name = "Constraint " + std::to_string(ownerBody->Constraints.size() + 1);
	constraint.BodyA = refA;
	constraint.BodyB = refB;
	constraint.Type = Rune::ConstraintType::Fixed;
	if (refA.Collider >= 0 && refB.Collider >= 0)
	{
		constraint.Type = Rune::ConstraintType::SwingTwist;
		constraint.LimitsMin = -35.0f;
		constraint.LimitsMax = 35.0f;
		constraint.ConeAngle = 40.0f;
		constraint.Friction = 0.05f;
	}
	// Place both anchors on the same world point in the current pose so the
	// constraint starts aligned instead of snapping at the first step.
	const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyA);
	const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyB);
	const glm::vec3 anchorWorld = glm::vec3(worldA * glm::vec4(constraint.LocalAnchorA, 1.0f));
	constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(anchorWorld, 1.0f));

	const std::string constraintName = constraint.Name;
	ownerBody->Constraints.push_back(std::move(constraint));
	m_SelectedEntity = ownerEntity;
	m_PhysicsSelection = PhysicsSelection::Constraint;
	m_SelectedConstraintIndex = static_cast<int>(ownerBody->Constraints.size()) - 1;
	m_SelectedColliderIndex = -1;
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
	RUNE_INFO("Created constraint '{}' on entity {}", constraintName, static_cast<unsigned long long>(ownerEntity));
	return true;
}

bool ClientLayer::SetConstraintEndpoint(Rune::EntityId ownerEntity, int constraintIndex, bool bodyA,
	const Rune::PhysicsBodyRef& endpoint, const BoneDragInfo* endpointBone)
{
	auto& registry = m_Scene.RegistryGet();
	Rune::PhysicsBodyRef resolved = endpoint;
	bool needsCollider = false;
	if (endpointBone && !ResolveBoneBodyRef(*endpointBone, resolved, needsCollider))
	{
		RUNE_WARN("Cannot bind constraint endpoint: bone is missing or disabled");
		return false;
	}
	if (!registry.Alive(ownerEntity) || !registry.Alive(resolved.Entity))
		return false;
	auto* ownerBody = registry.TryGet<Rune::RigidBodyComponent>(ownerEntity);
	if (!ownerBody || constraintIndex < 0 || constraintIndex >= static_cast<int>(ownerBody->Constraints.size()))
		return false;
	const Rune::PhysicsBodyRef other = bodyA
		? ownerBody->Constraints[static_cast<std::size_t>(constraintIndex)].BodyB
		: ownerBody->Constraints[static_cast<std::size_t>(constraintIndex)].BodyA;
	if (!needsCollider && other.Entity == resolved.Entity && other.Collider == resolved.Collider)
	{
		RUNE_WARN("Cannot bind both constraint endpoints to the same physics body");
		return false;
	}
	if (!needsCollider && !PhysicsBodyRefUsableGet(registry, resolved))
	{
		RUNE_WARN("Cannot bind constraint endpoint: body is disabled, ragdoll-only, or missing its collider");
		return false;
	}

	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	m_History.Begin(m_Scene, m_SelectedEntity);
	if (needsCollider)
	{
		resolved = EnsureBoneCollider(*endpointBone);
		if (resolved.Collider < 0)
		{
			m_History.Cancel();
			RUNE_WARN("Cannot bind constraint endpoint: failed to create a bone collider");
			return false;
		}
	}
	else if (resolved.Collider < 0 && !registry.TryGet<Rune::RigidBodyComponent>(resolved.Entity))
	{
		registry.Emplace<Rune::RigidBodyComponent>(resolved.Entity);
	}

	ownerBody = registry.TryGet<Rune::RigidBodyComponent>(ownerEntity);
	if (!ownerBody || constraintIndex < 0 || constraintIndex >= static_cast<int>(ownerBody->Constraints.size()))
	{
		m_History.Cancel();
		return false;
	}
	Rune::PhysicsConstraint& constraint = ownerBody->Constraints[static_cast<std::size_t>(constraintIndex)];

	// Keep the existing world anchor of the opposite endpoint fixed while the
	// newly bound body's local anchor is computed in its current pose.
	glm::vec3 anchorWorld{ 0.0f };
	const bool otherValid = other.Entity != Rune::InvalidEntityId;
	if (otherValid)
	{
		const glm::mat4 worldOther = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, other);
		anchorWorld = glm::vec3(worldOther * glm::vec4(bodyA ? constraint.LocalAnchorB : constraint.LocalAnchorA, 1.0f));
	}
	if (bodyA)
		constraint.BodyA = resolved;
	else
		constraint.BodyB = resolved;

	if (otherValid)
	{
		const glm::mat4 worldEndpoint = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, resolved);
		const glm::vec3 localAnchor = glm::vec3(glm::inverse(worldEndpoint) * glm::vec4(anchorWorld, 1.0f));
		if (bodyA)
			constraint.LocalAnchorA = localAnchor;
		else
			constraint.LocalAnchorB = localAnchor;
	}
	else
	{
		if (bodyA)
			constraint.LocalAnchorA = glm::vec3(0.0f);
		else
			constraint.LocalAnchorB = glm::vec3(0.0f);
	}

	m_SelectedEntity = ownerEntity;
	m_PhysicsSelection = PhysicsSelection::Constraint;
	m_SelectedConstraintIndex = constraintIndex;
	m_SelectedColliderIndex = -1;
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
	RUNE_INFO("Bound constraint {} endpoint {} on entity {}", constraintIndex, bodyA ? "A" : "B",
		static_cast<unsigned long long>(ownerEntity));
	return true;
}

bool ClientLayer::MoveConstraintToEntity(Rune::EntityId ownerEntity, int constraintIndex, Rune::EntityId targetEntity)
{
	auto& registry = m_Scene.RegistryGet();
	if (ownerEntity == targetEntity || !registry.Alive(ownerEntity) || !registry.Alive(targetEntity))
		return false;
	auto* sourceBody = registry.TryGet<Rune::RigidBodyComponent>(ownerEntity);
	if (!sourceBody || constraintIndex < 0 || constraintIndex >= static_cast<int>(sourceBody->Constraints.size()))
		return false;

	m_History.Begin(m_Scene, m_SelectedEntity);
	Rune::PhysicsConstraint moved = sourceBody->Constraints[static_cast<std::size_t>(constraintIndex)];
	sourceBody->Constraints.erase(sourceBody->Constraints.begin() + constraintIndex);

	Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(targetEntity);
	if (!targetBody)
		targetBody = &registry.Emplace<Rune::RigidBodyComponent>(targetEntity);
	targetBody->Constraints.push_back(std::move(moved));

	m_SelectedEntity = targetEntity;
	m_PhysicsSelection = PhysicsSelection::Constraint;
	m_SelectedConstraintIndex = static_cast<int>(targetBody->Constraints.size()) - 1;
	m_SelectedColliderIndex = -1;
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	m_History.Commit(m_Scene, m_SelectedEntity);
	RUNE_INFO("Moved constraint from entity {} to entity {}",
		static_cast<unsigned long long>(ownerEntity), static_cast<unsigned long long>(targetEntity));
	return true;
}

void ClientLayer::RemoveColliderFromEntity(Rune::EntityId entity, int colliderIndex, bool recordHistory)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (!body || colliderIndex < 0 || colliderIndex >= static_cast<int>(body->Colliders.size()))
		return;

	const std::string colliderName = body->Colliders[static_cast<std::size_t>(colliderIndex)].Name;
	if (recordHistory)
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

	body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (body && colliderIndex < static_cast<int>(body->Colliders.size()))
		body->Colliders.erase(body->Colliders.begin() + colliderIndex);
	SelectEntity(entity);
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	if (recordHistory)
		m_History.Commit(m_Scene, m_SelectedEntity);
	RUNE_INFO("Deleted collider '{}' from entity {}", colliderName, static_cast<unsigned long long>(entity));
}

void ClientLayer::RemoveConstraintFromEntity(Rune::EntityId entity, int constraintIndex, bool recordHistory)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (!body || constraintIndex < 0 || constraintIndex >= static_cast<int>(body->Constraints.size()))
		return;

	const std::string constraintName = body->Constraints[static_cast<std::size_t>(constraintIndex)].Name;
	if (recordHistory)
		m_History.Begin(m_Scene, m_SelectedEntity);
	body->Constraints.erase(body->Constraints.begin() + constraintIndex);
	SelectEntity(entity);
	m_PhysicsRebuildPending = false;
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);
	if (recordHistory)
		m_History.Commit(m_Scene, m_SelectedEntity);
	RUNE_INFO("Deleted constraint '{}' from entity {}", constraintName, static_cast<unsigned long long>(entity));
}

