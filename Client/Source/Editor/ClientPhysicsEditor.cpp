#include "ClientLayer.h"
#include "Application-Client.h"
#include "Physics/PhysicsWorld.h"
#include "Physics/PhysicsColliderUtils.h"
#include "Physics/PhysicsSolverBuilder.h"
#include "Physics/PhysicsSolverUtils.h"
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

			// Every entity exposes its compound body (EmptyShape when colliderless).
			// When a solver is active the body is suppressed only if no constraint
			// references it, so choosing it here keeps it alive and constrainable.
			choices.push_back({ Rune::PhysicsBodyRef::EntityTarget(entity), entityName + " (Entity)" });

			// Bone endpoints reference skeleton joints directly, independent of
			// collider setup. This includes editor-created control bones.
			const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(entity);
			const Rune::ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
			if (!model)
				return;
			for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
			{
				const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(
					model->skeletonIds[static_cast<std::size_t>(slot)]);
				if (!skeleton)
					continue;
				for (int boneIndex = 0; boneIndex < static_cast<int>(skeleton->joints.size()); ++boneIndex)
				{
					const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(boneIndex)];
					std::string label = entityName + " / " + skeleton->name;
					if (model->skeletonIds.size() > 1)
						label += " #" + std::to_string(slot);
					label += " / " + (joint.name.empty() ? "Bone " + std::to_string(boneIndex) : joint.name);
					label += joint.control ? " (Control Bone)" : " (Bone)";
					choices.push_back({
						Rune::PhysicsBodyRef::BoneTarget(entity, slot, boneIndex),
						std::move(label)
					});
				}
			}
		});
		return choices;
	}

	int PhysicsBodyChoiceFind(const std::vector<PhysicsBodyChoice>& choices, const Rune::PhysicsBodyRef& ref)
	{
		for (int index = 0; index < static_cast<int>(choices.size()); ++index)
		{
			if (choices[static_cast<std::size_t>(index)].Ref == ref)
				return index;
		}
		return -1;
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
		const char* colliderTypes[] = { "Box", "Sphere", "Capsule", "Convex Hull" };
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
			const Rune::ColliderType previousShape = collider.Shape;
			collider.Shape = static_cast<Rune::ColliderType>(shape);
			if (collider.Shape != Rune::ColliderType::ConvexHull && collider.Shape != Rune::ColliderType::Capsule)
				collider.HullPoints.clear();
			if (collider.Shape == Rune::ColliderType::ConvexHull && previousShape != Rune::ColliderType::ConvexHull)
			{
				collider.HullPoints.clear();
				collider.LocalPosition = glm::vec3(0.0f);
				collider.LocalRotation = glm::vec3(0.0f);
			}
			result.Changed = true;
		}
		if (collider.Shape == Rune::ColliderType::ConvexHull)
		{
			ImGui::Text("Hull Points: %zu", collider.HullPoints.size());
			ImGui::DragFloat3("Shape Size", &collider.ShapeSize.x, 0.05f, 0.01f, 1000.0f);
			ImGui::TextDisabled("Use Fit to generate hull points from mesh vertices.");
		}
		else if (collider.Shape == Rune::ColliderType::Box)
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

		if (collider.Shape != Rune::ColliderType::ConvexHull)
		{
			if (ImGui::DragFloat3("Local Position", &collider.LocalPosition.x, 0.05f))
				result.Changed = true;
			if (ImGui::DragFloat3("Local Rotation", &collider.LocalRotation.x, 0.5f))
				result.Changed = true;
		}
		else
		{
			ImGui::TextDisabled("Hull points are stored in collider-local space.");
		}
		if (ImGui::Checkbox("Shape Enabled", &collider.Enabled))
			result.Changed = true;
		ImGui::SameLine();
		if (ImGui::Checkbox("Sensor / Trigger", &collider.IsSensor))
			result.Changed = true;
		int colliderLayer = static_cast<int>(collider.CollisionLayer);
		if (ImGui::DragInt("Collision Layer", &colliderLayer, 1, 0, 31))
		{
			collider.CollisionLayer = static_cast<std::uint32_t>(glm::clamp(colliderLayer, 0, 31));
			result.Changed = true;
		}
		int colliderMask = static_cast<int>(collider.CollisionMask);
		if (ImGui::DragInt("Collision Mask", &colliderMask, 1, -2147483647, 2147483647))
		{
			collider.CollisionMask = static_cast<std::uint32_t>(colliderMask);
			result.Changed = true;
		}

		const char* fitLabel = collider.Target == Rune::ColliderTarget::Bone ? "Fit to Bone" : "Fit to Model";
		if (collider.Shape == Rune::ColliderType::ConvexHull)
			fitLabel = collider.Target == Rune::ColliderTarget::Bone ? "Fit Hull to Bone" : "Fit Hull to Model";
		if (ImGui::Button(fitLabel))
		{
			if (collider.Target == Rune::ColliderTarget::Bone)
			{
				if (Rune::PhysicsFitColliderToBone(scene, assets, entity, collider))
					result.Changed = true;
			}
			else if (collider.Shape == Rune::ColliderType::ConvexHull)
			{
				if (Rune::PhysicsColliderHullFit(scene, assets, entity, collider))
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
			collider.HullPoints.clear();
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

		endpointCombo("Endpoint A", constraint.BodyA);
		endpointCombo("Endpoint B", constraint.BodyB);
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
			if (constraint.Type == Rune::ConstraintType::Hinge ||
				constraint.Type == Rune::ConstraintType::Slider ||
				constraint.Type == Rune::ConstraintType::SwingTwist)
			{
				if (ImGui::Checkbox("Motor Enabled", &constraint.MotorEnabled))
					result.Changed = true;
				if (ImGui::DragFloat("Motor Frequency", &constraint.MotorFrequency, 0.05f, 0.0f, 100.0f))
					result.Changed = true;
				if (ImGui::DragFloat("Motor Damping", &constraint.MotorDamping, 0.05f, 0.0f, 20.0f))
					result.Changed = true;
				if (constraint.Type == Rune::ConstraintType::SwingTwist)
				{
					if (ImGui::DragFloat("Motor Target (deg)", &constraint.MotorTarget, 0.5f, -180.0f, 180.0f))
						result.Changed = true;
				}
				else if (constraint.Type == Rune::ConstraintType::Slider)
				{
					if (ImGui::DragFloat("Motor Target (m)", &constraint.MotorTarget, 0.01f, -100.0f, 100.0f))
						result.Changed = true;
				}
				else if (ImGui::DragFloat("Motor Target (deg)", &constraint.MotorTarget, 0.5f, -180.0f, 180.0f))
					result.Changed = true;
				if (ImGui::DragFloat("Motor Max Force", &constraint.MotorMaxForce, 1.0f, 0.0f, 100000.0f))
					result.Changed = true;
			}
		}
		if (ImGui::Checkbox("Collide Connected", &constraint.CollideConnected))
			result.Changed = true;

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
	if (ImGui::Checkbox("One-Way Platform", &body->OneWayPlatform))
		changed = true;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Character drop-through actions ignore this body while active.");
	{
		char surface[64]{};
		std::snprintf(surface, sizeof(surface), "%s", body->SurfaceName.c_str());
		if (ImGui::InputText("Surface", surface, sizeof(surface)))
		{
			body->SurfaceName = surface[0] ? surface : "Default";
			changed = true;
		}
	}
	int bodyLayer = static_cast<int>(body->CollisionLayer);
	if (ImGui::DragInt("Collision Layer", &bodyLayer, 1, 0, 31))
	{
		body->CollisionLayer = static_cast<std::uint32_t>(glm::clamp(bodyLayer, 0, 31));
		changed = true;
	}
	int bodyMask = static_cast<int>(body->CollisionMask);
	if (ImGui::DragInt("Collision Mask", &bodyMask, 1, -2147483647, 2147483647))
	{
		body->CollisionMask = static_cast<std::uint32_t>(bodyMask);
		changed = true;
	}
	if (!body->Solvers.empty())
	{
		int enabledSolvers = 0;
		for (const Rune::PhysicsSolver& solver : body->Solvers)
			enabledSolvers += solver.Enabled ? 1 : 0;
		ImGui::Text("%zu physics solver(s), %d enabled", body->Solvers.size(), enabledSolvers);
	}
	ImGui::TextDisabled("Add and edit physics solvers from the Asset Editor window.");
	ImGui::TextDisabled("Partial ragdolls, control-bone solvers and convex hulls live there.");

	const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
	const Rune::ModelAsset* modelAsset = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;

	ImGui::SeparatorText("Colliders");
	int removeCollider = -1;
	bool firstEntityCollider = true;

	for (int colliderIndex = 0; colliderIndex < static_cast<int>(body->Colliders.size()); ++colliderIndex)
	{
		Rune::ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
		if (collider.Target == Rune::ColliderTarget::Bone)
			continue;
		ImGui::PushID(colliderIndex);
		const std::string header = collider.Name + "##collider" + std::to_string(colliderIndex);
		if (ImGui::CollapsingHeader(header.c_str(),
			firstEntityCollider ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None))
		{
			const PhysicsFieldEditResult result = RenderColliderFields(m_Scene, m_SelectedEntity, collider, assets, modelAsset);
			if (result.Changed)
				changed = true;
			if (result.RemoveRequested)
				removeCollider = colliderIndex;
		}
		ImGui::PopID();
		firstEntityCollider = false;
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
	if (ImGui::Button("Reset Properties"))
	{
		body->Mass = 1.0f;
		body->Friction = 0.5f;
		body->Restitution = 0.0f;
		body->GravityScale = 1.0f;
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

void ClientLayer::AddColliderToEntity(Rune::EntityId entity, Rune::ColliderType shape)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	Rune::RigidBodyComponent* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	if (!body)
		body = &registry.Emplace<Rune::RigidBodyComponent>(entity);

	Rune::ColliderData collider;
	collider.Name = "Collider " + std::to_string(body->Colliders.size() + 1);
	collider.Shape = shape;
	if (shape == Rune::ColliderType::ConvexHull)
		Rune::PhysicsColliderHullFit(m_Scene, Rune::Application::Get().AssetRegistryGet(), entity, collider);
	body->Colliders.push_back(std::move(collider));
	m_SelectedEntity = entity;
	m_PhysicsSelection = PhysicsSelection::Collider;
	m_SelectedColliderIndex = static_cast<int>(body->Colliders.size()) - 1;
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

	if (changed)
	{
		if (ImGui::IsAnyItemActive())
			m_PhysicsRebuildPending = true;
		else if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
	}
}


void ClientLayer::RenderRigBonePhysicsInspector(Rune::EntityId entity, int skeletonSlot, int selectedBone)
{
	if (selectedBone < 0)
		return;

	auto& registry = m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	if (!registry.Alive(entity))
		return;
	const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
	const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
	if (!model || skeletonSlot < 0 ||
		skeletonSlot >= static_cast<int>(model->skeletonIds.size()))
	{
		return;
	}
	const Rune::SkeletonAsset* skeleton = assets.SkeletonTryGet(
		model->skeletonIds[static_cast<std::size_t>(skeletonSlot)]);
	if (!skeleton || selectedBone >= static_cast<int>(skeleton->joints.size()))
		return;

	const Rune::SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(selectedBone)];
	const std::string boneName = joint.name.empty()
		? "Bone " + std::to_string(selectedBone)
		: joint.name;
	const auto* entityName = registry.TryGet<Rune::NameComponent>(entity);

	ImGui::PushID("rigBonePhysics");
	ImGui::PushID(selectedBone);
	ImGui::SeparatorText("Bone Physics");
	ImGui::Text("%s / %s", entityName ? entityName->Name.c_str() : "Entity", boneName.c_str());
	ImGui::TextDisabled("Shown for the bone selected in the Asset Editor.");

	bool changed = false;
	auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);

	const auto isSelectedBoneCollider = [&](const Rune::ColliderData& collider) {
		return collider.Target == Rune::ColliderTarget::Bone &&
			collider.SkeletonSlot == skeletonSlot &&
			collider.BoneIndex == selectedBone;
	};

	std::vector<int> selectedColliderIndices;
	if (body)
	{
		for (int index = 0; index < static_cast<int>(body->Colliders.size()); ++index)
		{
			if (isSelectedBoneCollider(body->Colliders[static_cast<std::size_t>(index)]))
				selectedColliderIndices.push_back(index);
		}
	}

	ImGui::SeparatorText("Colliders");
	int removeCollider = -1;
	int shownColliderCount = 0;
	for (const int colliderIndex : selectedColliderIndices)
	{
		auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!currentBody || colliderIndex >= static_cast<int>(currentBody->Colliders.size()))
			break;
		Rune::ColliderData& collider = currentBody->Colliders[static_cast<std::size_t>(colliderIndex)];
		ImGui::PushID(colliderIndex);
		const std::string header = collider.Name + "##rigBoneCollider" + std::to_string(colliderIndex);
		if (ImGui::CollapsingHeader(header.c_str(),
			shownColliderCount == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None))
		{
			const PhysicsFieldEditResult result =
				RenderColliderFields(m_Scene, entity, collider, assets, model);
			if (result.Changed)
				changed = true;
			if (result.RemoveRequested)
				removeCollider = colliderIndex;
		}
		ImGui::PopID();
		++shownColliderCount;
	}
	if (removeCollider >= 0)
	{
		RemoveColliderFromEntity(entity, removeCollider, false);
		ImGui::PopID();
		ImGui::PopID();
		return;
	}

	if (ImGui::Button("Add Bone Convex Hull Collider"))
	{
		Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!targetBody)
			targetBody = &registry.Emplace<Rune::RigidBodyComponent>(entity);
		Rune::ColliderData collider;
		collider.Name = "Bone Hull (" + boneName + ")";
		collider.Target = Rune::ColliderTarget::Bone;
		collider.Shape = Rune::ColliderType::ConvexHull;
		collider.SkeletonSlot = skeletonSlot;
		collider.BoneIndex = selectedBone;
		Rune::PhysicsFitColliderToBone(m_Scene, assets, entity, collider);
		targetBody->Colliders.push_back(std::move(collider));
		changed = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Add Capsule Collider"))
	{
		Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!targetBody)
			targetBody = &registry.Emplace<Rune::RigidBodyComponent>(entity);
		Rune::ColliderData collider;
		collider.Name = "Bone Collider (" + boneName + ")";
		collider.Target = Rune::ColliderTarget::Bone;
		collider.Shape = Rune::ColliderType::Capsule;
		collider.SkeletonSlot = skeletonSlot;
		collider.BoneIndex = selectedBone;
		Rune::PhysicsFitColliderToBone(m_Scene, assets, entity, collider);
		targetBody->Colliders.push_back(std::move(collider));
		changed = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Fits a capsule/sphere from the bone segment.");

	body = registry.TryGet<Rune::RigidBodyComponent>(entity);
	const auto referencesSelectedBone = [&](const Rune::PhysicsBodyRef& ref) {
		return ref.IsBone() &&
			ref.Entity == entity &&
			ref.SkeletonSlot == skeletonSlot &&
			ref.BoneIndex == selectedBone;
	};

	ImGui::SeparatorText("Constraints");
	std::vector<int> constraintIndices;
	if (body)
	{
		for (int index = 0; index < static_cast<int>(body->Constraints.size()); ++index)
		{
			const Rune::PhysicsConstraint& constraint = body->Constraints[static_cast<std::size_t>(index)];
			if (referencesSelectedBone(constraint.BodyA) || referencesSelectedBone(constraint.BodyB))
				constraintIndices.push_back(index);
		}
	}

	const std::vector<PhysicsBodyChoice> bodyChoices = PhysicsBodyChoicesGet(m_Scene, assets);
	int removeConstraint = -1;
	int shownConstraintCount = 0;
	for (const int constraintIndex : constraintIndices)
	{
		auto* currentBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!currentBody || constraintIndex >= static_cast<int>(currentBody->Constraints.size()))
			break;
		Rune::PhysicsConstraint& constraint =
			currentBody->Constraints[static_cast<std::size_t>(constraintIndex)];
		const bool selectedForGizmo = m_RigSelectedConstraint == constraintIndex;
		ImGui::PushID(constraintIndex + 1000);
		if (selectedForGizmo)
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.9f, 1.0f, 1.0f));
		const std::string header = (selectedForGizmo ? "[Gizmo] " : "") + constraint.Name +
			"##rigBoneConstraint" + std::to_string(constraintIndex);
		const bool constraintOpen = ImGui::CollapsingHeader(header.c_str(),
			shownConstraintCount == 0 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
		if (selectedForGizmo)
			ImGui::PopStyleColor();
		if (constraintOpen)
		{
			const auto beginHandle = [&](int handle, const char* label) {
				const bool active = selectedForGizmo && m_RigConstraintHandle == handle;
				if (ImGui::SmallButton(active ? (std::string("[") + label + "]").c_str() : label))
				{
					m_RigSelectedConstraint = constraintIndex;
					m_RigConstraintHandle = handle;
					m_RigConstraintGizmo = true;
				}
				ImGui::SameLine();
			};
			beginHandle(0, "Anchor A Gizmo");
			beginHandle(1, "Anchor B Gizmo");
			if (constraint.Type == Rune::ConstraintType::Hinge ||
				constraint.Type == Rune::ConstraintType::Slider ||
				constraint.Type == Rune::ConstraintType::SwingTwist)
				beginHandle(2, "Axis Gizmo");
			if (selectedForGizmo && ImGui::SmallButton("Clear Gizmo"))
			{
				m_RigSelectedConstraint = -1;
				m_RigConstraintGizmo = false;
			}
			else
				ImGui::NewLine();
			if (selectedForGizmo)
			{
				ImGui::TextColored(ImVec4(0.45f, 0.9f, 1.0f, 1.0f),
					"Viewport handle active: %s (drag the gizmo in the Rig Viewport).",
					m_RigConstraintHandle == 0 ? "Anchor A" :
					m_RigConstraintHandle == 1 ? "Anchor B" : "Axis");
			}
			const PhysicsFieldEditResult result =
				RenderConstraintFields(m_Scene, constraint, assets, bodyChoices);
			if (result.Changed)
				changed = true;
			if (result.RemoveRequested)
				removeConstraint = constraintIndex;
		}
		ImGui::PopID();
		++shownConstraintCount;
	}
	if (removeConstraint >= 0)
	{
		if (m_RigSelectedConstraint == removeConstraint)
		{
			m_RigSelectedConstraint = -1;
			m_RigConstraintGizmo = false;
		}
		else if (m_RigSelectedConstraint > removeConstraint)
			--m_RigSelectedConstraint;
		RemoveConstraintFromEntity(entity, removeConstraint, false);
		ImGui::PopID();
		ImGui::PopID();
		return;
	}

	const int parentBone = joint.parent;
	const bool hasParent = parentBone >= 0 && parentBone < static_cast<int>(skeleton->joints.size());
	ImGui::BeginDisabled(!hasParent);
	if (ImGui::Button("Add Constraint to Parent"))
	{
		Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!targetBody)
			targetBody = &registry.Emplace<Rune::RigidBodyComponent>(entity);
		Rune::PhysicsConstraint constraint;
		constraint.Name = "Constraint " + std::to_string(targetBody->Constraints.size() + 1);
		constraint.Type = Rune::ConstraintType::SwingTwist;
		constraint.BodyA = Rune::PhysicsBodyRef::BoneTarget(entity, skeletonSlot, selectedBone);
		constraint.BodyB = Rune::PhysicsBodyRef::BoneTarget(entity, skeletonSlot, parentBone);
		constraint.LimitsMin = -35.0f;
		constraint.LimitsMax = 35.0f;
		constraint.ConeAngle = 40.0f;
		constraint.Friction = 0.05f;
		const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyA);
		const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyB);
		const glm::vec3 anchorWorld = glm::vec3(worldA * glm::vec4(constraint.LocalAnchorA, 1.0f));
		constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(anchorWorld, 1.0f));
		targetBody->Constraints.push_back(std::move(constraint));
		m_RigSelectedConstraint = static_cast<int>(targetBody->Constraints.size()) - 1;
		m_RigConstraintHandle = 0;
		m_RigConstraintGizmo = true;
		changed = true;
	}
	ImGui::EndDisabled();
	if (!hasParent && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Root bone has no parent joint to constrain.");
	if (ImGui::Button("Constrain to Entity Body (Fixed)"))
	{
		Rune::RigidBodyComponent* targetBody = registry.TryGet<Rune::RigidBodyComponent>(entity);
		if (!targetBody)
			targetBody = &registry.Emplace<Rune::RigidBodyComponent>(entity);
		Rune::PhysicsConstraint constraint;
		constraint.Name = "Constraint " + std::to_string(targetBody->Constraints.size() + 1);
		constraint.Type = Rune::ConstraintType::Fixed;
		constraint.BodyA = Rune::PhysicsBodyRef::BoneTarget(entity, skeletonSlot, selectedBone);
		constraint.BodyB = Rune::PhysicsBodyRef::EntityTarget(entity);
		const glm::mat4 worldA = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyA);
		const glm::mat4 worldB = Rune::PhysicsBodyWorldTransformGet(m_Scene, assets, constraint.BodyB);
		const glm::vec3 anchorWorld = glm::vec3(worldA[3]);
		constraint.LocalAnchorA = { 0.0f, 0.0f, 0.0f };
		constraint.LocalAnchorB = glm::vec3(glm::inverse(worldB) * glm::vec4(anchorWorld, 1.0f));
		targetBody->Constraints.push_back(std::move(constraint));
		m_RigSelectedConstraint = static_cast<int>(targetBody->Constraints.size()) - 1;
		m_RigConstraintHandle = 0;
		m_RigConstraintGizmo = true;
		changed = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Anchor this bone (including control bones) to the entity rigid body. The entity body is kept active while constrained.");

	if (changed)
	{
		if (ImGui::IsAnyItemActive())
			m_PhysicsRebuildPending = true;
		else if (m_PhysicsWorld)
			m_PhysicsWorld->Rebuild(m_Scene);
	}

	ImGui::PopID();
	ImGui::PopID();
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

	// Constraints target bones directly, so removing a collider never invalidates
	// or reindexes them.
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

