#include "PhysicsSolverBuilder.h"
#include "PhysicsSolverUtils.h"
#include "PhysicsColliderUtils.h"
#include "Animation/AnimationSampler.h"
#include "Assets/AssetRegistry.h"
#include "ECS/Resource/Scene.h"
#include "ECS/TransformUtils.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Rune
{
	namespace
	{
		glm::quat RotationQuatGet(const glm::mat4& matrix)
		{
			glm::mat3 rotation(matrix);
			for (int column = 0; column < 3; ++column)
			{
				const float length = glm::length(rotation[column]);
				if (length > 0.000001f)
					rotation[column] /= length;
			}
			glm::quat result = glm::quat_cast(rotation);
			const float length = glm::length(result);
			return length > 0.000001f ? result / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		glm::quat RotationAlignPositiveY(const glm::vec3& direction)
		{
			const glm::vec3 source(0.0f, 1.0f, 0.0f);
			const float dot = glm::dot(source, direction);
			if (dot > 0.999999f)
				return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			if (dot < -0.999999f)
			{
				glm::vec3 axis = glm::cross(source, glm::vec3(1.0f, 0.0f, 0.0f));
				if (glm::length(axis) < 0.0001f)
					axis = glm::cross(source, glm::vec3(0.0f, 0.0f, 1.0f));
				return glm::angleAxis(3.14159265359f, glm::normalize(axis));
			}
			const glm::vec3 cross = glm::cross(source, direction);
			return glm::normalize(glm::quat(1.0f + dot, cross.x, cross.y, cross.z));
		}

		const SkeletonAsset* EntitySkeletonGet(
			const Scene& scene,
			const AssetRegistry& assets,
			EntityId entity,
			int skeletonSlot,
			const ModelAsset*& outModel,
			std::vector<glm::mat4>& outJointWorlds)
		{
			outModel = nullptr;
			outJointWorlds.clear();
			const Registry& registry = scene.RegistryGet();
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
			if (!model || model->skeletonIds.empty())
				return nullptr;
			outModel = model;

			std::size_t slot = static_cast<std::size_t>((std::max)(0, skeletonSlot));
			if (slot >= model->skeletonIds.size())
				slot = 0;
			const SkeletonAsset* skeleton = assets.SkeletonTryGet(model->skeletonIds[slot]);
			if (!skeleton || skeleton->joints.empty())
				return nullptr;

			const auto* animation = registry.TryGet<AnimationComponent>(entity);
			EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, outJointWorlds);
			return skeleton;
		}

		float ModelScaleGet(const ModelAsset* model)
		{
			if (!model || !model->hasBounds)
				return 1.0f;
			const float size = glm::length(model->boundsMax - model->boundsMin);
			return size > 0.001f ? size : 1.0f;
		}

		void FitCapsuleOrSphere(
			ColliderData& collider,
			const SkeletonAsset& skeleton,
			int jointIndex,
			const std::vector<glm::mat4>& jointWorlds,
			float modelScale)
		{
			if (jointIndex < 0 || jointIndex >= static_cast<int>(skeleton.joints.size()) ||
				jointIndex >= static_cast<int>(jointWorlds.size()))
			{
				return;
			}

			const glm::vec3 jointPosition(jointWorlds[static_cast<std::size_t>(jointIndex)][3]);
			const glm::quat jointRotation = RotationQuatGet(jointWorlds[static_cast<std::size_t>(jointIndex)]);

			std::int32_t childIndex = -1;
			float longestChild = 0.0f;
			for (int index = 0; index < static_cast<int>(skeleton.joints.size()); ++index)
			{
				if (skeleton.joints[static_cast<std::size_t>(index)].parent != jointIndex)
					continue;
				const glm::vec3 childPosition(jointWorlds[static_cast<std::size_t>(index)][3]);
				const float distance = glm::length(childPosition - jointPosition);
				if (distance > longestChild)
				{
					longestChild = distance;
					childIndex = index;
				}
			}

			if (childIndex >= 0 && longestChild > 0.003f)
			{
				const glm::vec3 childPosition(jointWorlds[static_cast<std::size_t>(childIndex)][3]);
				const glm::vec3 deltaWorld = childPosition - jointPosition;
				const glm::vec3 deltaLocal = glm::inverse(jointRotation) * deltaWorld;
				const float length = glm::length(deltaLocal);
				const glm::vec3 direction = length > 0.000001f
					? deltaLocal / length
					: glm::vec3(0.0f, 1.0f, 0.0f);
				const float radius = glm::clamp(length * 0.18f,
					(std::max)(0.01f, modelScale * 0.006f),
					(std::max)(0.015f, length * 0.45f));
				const glm::quat orientation = RotationAlignPositiveY(direction);

				collider.Shape = ColliderType::Capsule;
				collider.HullPoints.clear();
				collider.Radius = radius;
				collider.Height = (std::max)(length + 2.0f * radius, 2.0f * radius + 0.01f);
				collider.LocalPosition = deltaLocal * 0.5f;
				collider.LocalRotation = TransformRotationDegreesGet(orientation);
				return;
			}

			float referenceLength = 0.0f;
			const std::int32_t parent = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
			if (parent >= 0 && parent < static_cast<int>(jointWorlds.size()))
			{
				const glm::vec3 parentPosition(jointWorlds[static_cast<std::size_t>(parent)][3]);
				referenceLength = glm::length(jointPosition - parentPosition);
			}
			const float radius = glm::clamp(
				referenceLength > 0.001f ? referenceLength * 0.12f : modelScale * 0.01f,
				(std::max)(0.01f, modelScale * 0.005f),
				(std::max)(0.02f, modelScale * 0.04f));
			collider.Shape = ColliderType::Sphere;
			collider.HullPoints.clear();
			collider.Radius = radius;
			collider.Height = radius * 2.0f;
			collider.LocalPosition = glm::vec3(0.0f);
			collider.LocalRotation = glm::vec3(0.0f);
		}

		bool ConstraintConnectsBones(
			const RigidBodyComponent& body,
			EntityId entity,
			int skeletonSlot,
			int firstBone,
			int secondBone)
		{
			for (const PhysicsConstraint& constraint : body.Constraints)
			{
				if (constraint.BodyA.Entity != entity || constraint.BodyB.Entity != entity ||
					!constraint.BodyA.IsBone() || !constraint.BodyB.IsBone() ||
					constraint.BodyA.SkeletonSlot != skeletonSlot ||
					constraint.BodyB.SkeletonSlot != skeletonSlot)
				{
					continue;
				}
				const int a = constraint.BodyA.BoneIndex;
				const int b = constraint.BodyB.BoneIndex;
				if ((a == firstBone && b == secondBone) || (a == secondBone && b == firstBone))
					return true;
			}
			return false;
		}
	}

	bool PhysicsFitColliderToBone(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider)
	{
		if (collider.Target != ColliderTarget::Bone)
			return false;

		if (collider.Shape == ColliderType::ConvexHull)
		{
			if (PhysicsColliderHullFit(scene, assets, entity, collider))
				return true;
			// No usable weighted geometry for this bone: fall back to a fitted
			// capsule/sphere instead of leaving an empty hull.
			collider.Shape = ColliderType::Capsule;
		}

		const ModelAsset* model = nullptr;
		std::vector<glm::mat4> jointWorlds;
		const SkeletonAsset* skeleton = EntitySkeletonGet(scene, assets, entity, collider.SkeletonSlot, model, jointWorlds);
		if (!skeleton)
			return false;
		FitCapsuleOrSphere(collider, *skeleton, collider.BoneIndex, jointWorlds, ModelScaleGet(model));
		return true;
	}

	PhysicsSolverBuildResult PhysicsSolverBuild(
		Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int solverIndex)
	{
		PhysicsSolverBuildResult result{};
		auto& registry = scene.RegistryGet();
		auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body || solverIndex < 0 || solverIndex >= static_cast<int>(body->Solvers.size()))
			return result;

		const PhysicsSolver& solver = body->Solvers[static_cast<std::size_t>(solverIndex)];
		if (!solver.Enabled)
			return result;

		const SkeletonAsset* skeleton = nullptr;
		const ModelAsset* model = nullptr;
		if (const auto* mesh = registry.TryGet<MeshComponent>(entity))
			model = assets.ModelTryGet(mesh->Model);
		if (!model || solver.SkeletonSlot < 0 ||
			solver.SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
		{
			return result;
		}
		skeleton = assets.SkeletonTryGet(model->skeletonIds[static_cast<std::size_t>(solver.SkeletonSlot)]);
		if (!skeleton || skeleton->joints.empty())
			return result;

		std::vector<int> solverBones;
		PhysicsSolverBoneIndicesGet(*skeleton, solver, solver.SkeletonSlot, solverBones);
		if (solverBones.empty())
			return result;

		std::vector<glm::mat4> jointWorlds;
		EntitySkeletonGet(scene, assets, entity, solver.SkeletonSlot, model, jointWorlds);
		if (jointWorlds.size() != skeleton->joints.size())
		{
			const auto* animation = registry.TryGet<AnimationComponent>(entity);
			EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		}

		// Add one mesh-fitted convex hull collider per solver bone that has none.
		for (const int jointIndex : solverBones)
		{
			bool hasCollider = false;
			for (const ColliderData& collider : body->Colliders)
			{
				if (collider.Target == ColliderTarget::Bone &&
					collider.SkeletonSlot == solver.SkeletonSlot &&
					collider.BoneIndex == jointIndex)
				{
					hasCollider = true;
					break;
				}
			}
			if (hasCollider)
				continue;

			ColliderData collider;
			const std::string boneName = skeleton->joints[static_cast<std::size_t>(jointIndex)].name;
			collider.Name = (boneName.empty() ? "Bone " + std::to_string(jointIndex) : boneName) + " Hull";
			collider.Target = ColliderTarget::Bone;
			collider.SkeletonSlot = solver.SkeletonSlot;
			collider.BoneIndex = jointIndex;
			collider.Shape = ColliderType::ConvexHull;
			PhysicsFitColliderToBone(scene, assets, entity, collider);
			body->Colliders.push_back(std::move(collider));
			++result.BoneColliders;
		}

		const int jointCount = static_cast<int>(skeleton->joints.size());
		std::vector<int> subtreeHeight(static_cast<std::size_t>(jointCount), 0);
		for (int jointIndex = jointCount - 1; jointIndex >= 0; --jointIndex)
		{
			const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
			if (parent >= 0 && parent < jointCount)
			{
				subtreeHeight[static_cast<std::size_t>(parent)] = (std::max)(
					subtreeHeight[static_cast<std::size_t>(parent)],
					subtreeHeight[static_cast<std::size_t>(jointIndex)] + 1);
			}
		}

		// Connect each solver bone to its parent, including a parent outside the
		// solver (which remains a kinematic anchor body).
		for (const int jointIndex : solverBones)
		{
			const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
			if (parent < 0 || parent >= jointCount || parent == jointIndex)
				continue;
			if (ConstraintConnectsBones(*body, entity, solver.SkeletonSlot, parent, jointIndex))
				continue;
			if (parent >= static_cast<int>(jointWorlds.size()) ||
				jointIndex >= static_cast<int>(jointWorlds.size()))
			{
				continue;
			}

			const glm::mat4& parentBoneWorld = jointWorlds[static_cast<std::size_t>(parent)];
			const glm::mat4& childBoneWorld = jointWorlds[static_cast<std::size_t>(jointIndex)];
			const glm::vec3 pivotWorld(childBoneWorld[3]);
			const glm::vec3 anchorP = glm::vec3(glm::inverse(parentBoneWorld) * glm::vec4(pivotWorld, 1.0f));
			const glm::vec3 anchorC = glm::vec3(glm::inverse(childBoneWorld) * glm::vec4(pivotWorld, 1.0f));

			glm::vec3 direction = glm::vec3(childBoneWorld[3]) - glm::vec3(parentBoneWorld[3]);
			if (glm::length(direction) < 0.000001f)
				direction = glm::vec3(parentBoneWorld * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
			direction = glm::length(direction) > 0.000001f
				? glm::normalize(direction)
				: glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::quat parentBoneRotation = RotationQuatGet(parentBoneWorld);
			glm::vec3 axisLocal = glm::inverse(parentBoneRotation) * direction;
			axisLocal = glm::length(axisLocal) > 0.000001f ? glm::normalize(axisLocal) : glm::vec3(0.0f, 1.0f, 0.0f);

			PhysicsConstraint constraint;
			constraint.Name = skeleton->joints[static_cast<std::size_t>(parent)].name + " -> " +
				skeleton->joints[static_cast<std::size_t>(jointIndex)].name;
			constraint.Type = ConstraintType::SwingTwist;
			constraint.BodyA = PhysicsBodyRef::BoneTarget(entity, solver.SkeletonSlot, parent);
			constraint.BodyB = PhysicsBodyRef::BoneTarget(entity, solver.SkeletonSlot, jointIndex);
			constraint.LocalAnchorA = anchorP;
			constraint.LocalAnchorB = anchorC;
			constraint.Axis = axisLocal;
			constraint.ConeAngle = 40.0f;
			constraint.LimitsMin = -35.0f;
			constraint.LimitsMax = 35.0f;
			constraint.Friction = 0.05f;
			constraint.Priority = subtreeHeight[static_cast<std::size_t>(jointIndex)] + 1;
			body->Constraints.push_back(std::move(constraint));
			++result.Constraints;
		}

		return result;
	}
}
