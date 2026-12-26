#include "RagdollBuilder.h"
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
			const AssetId clipId = animation && animation->Animation != INVALID_ASSET_ID
				? animation->Animation
				: model->primaryAnimationId;
			const AnimationAsset* clip = assets.AnimationTryGet(clipId);
			EvaluateSkeletonJointWorldMatrices(
				*skeleton,
				clip,
				animation ? animation->Time : 0.0f,
				animation ? &animation->BoneOverrides : nullptr,
				outJointWorlds);
			return skeleton;
		}

		float ModelScaleGet(const ModelAsset* model)
		{
			if (!model || !model->hasBounds)
				return 1.0f;
			const float size = glm::length(model->boundsMax - model->boundsMin);
			return size > 0.001f ? size : 1.0f;
		}

		void FitColliderShape(
			ColliderData& collider,
			const SkeletonAsset& skeleton,
			int jointIndex,
			const std::vector<glm::mat4>& jointWorlds,
			float modelScale)
		{
			if (jointIndex < 0 || jointIndex >= static_cast<int>(skeleton.joints.size()) ||
				jointIndex >= static_cast<int>(jointWorlds.size()))
				return;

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
				collider.Radius = radius;
				// Capsule spans the bone segment from joint to child joint.
				collider.Height = (std::max)(length + 2.0f * radius, 2.0f * radius + 0.01f);
				collider.LocalPosition = deltaLocal * 0.5f;
				collider.LocalRotation = TransformRotationDegreesGet(orientation);
				return;
			}

			// Leaf bone: fit a sphere around the joint.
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
			collider.Radius = radius;
			collider.Height = radius * 2.0f;
			collider.LocalPosition = glm::vec3(0.0f);
			collider.LocalRotation = glm::vec3(0.0f);
		}
	}

	bool RagdollFitColliderToBone(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider)
	{
		if (collider.Target != ColliderTarget::Bone)
			return false;
		const ModelAsset* model = nullptr;
		std::vector<glm::mat4> jointWorlds;
		const SkeletonAsset* skeleton = EntitySkeletonGet(scene, assets, entity, collider.SkeletonSlot, model, jointWorlds);
		if (!skeleton)
			return false;
		FitColliderShape(collider, *skeleton, collider.BoneIndex, jointWorlds, ModelScaleGet(model));
		return true;
	}

	RagdollBuildResult RagdollBuild(
		Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot)
	{
		RagdollBuildResult result{};
		auto& registry = scene.RegistryGet();
		auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body)
			body = &registry.Emplace<RigidBodyComponent>(entity);

		const ModelAsset* model = nullptr;
		std::vector<glm::mat4> jointWorlds;
		const SkeletonAsset* skeleton = EntitySkeletonGet(scene, assets, entity, skeletonSlot, model, jointWorlds);
		if (!skeleton || jointWorlds.size() != skeleton->joints.size() || skeleton->joints.empty())
			return result;

		const int resolvedSlot = [&]() {
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			const ModelAsset* localModel = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
			if (localModel && skeletonSlot >= 0 && skeletonSlot < static_cast<int>(localModel->skeletonIds.size()))
				return skeletonSlot;
			return 0;
		}();
		const float modelScale = ModelScaleGet(model);
		const int jointCount = static_cast<int>(skeleton->joints.size());

		// Preserve entity colliders and bone colliders belonging to other
		// skeletons, while replacing the bone colliders/constraints generated for
		// this skeleton slot.
		std::vector<ColliderData> colliders;
		colliders.reserve(body->Colliders.size() + static_cast<std::size_t>(jointCount));
		std::vector<int> colliderRemap(body->Colliders.size(), -1);
		for (int index = 0; index < static_cast<int>(body->Colliders.size()); ++index)
		{
			const ColliderData& collider = body->Colliders[static_cast<std::size_t>(index)];
			if (collider.Target == ColliderTarget::Bone && collider.SkeletonSlot == resolvedSlot)
				continue;
			colliderRemap[static_cast<std::size_t>(index)] = static_cast<int>(colliders.size());
			colliders.push_back(collider);
		}

		auto remapEndpoint = [&](PhysicsBodyRef& ref) -> bool {
			if (ref.Entity != entity || ref.Collider < 0)
				return true;
			if (ref.Collider >= static_cast<int>(colliderRemap.size()))
				return false;
			const int mapped = colliderRemap[static_cast<std::size_t>(ref.Collider)];
			if (mapped < 0)
				return false;
			ref.Collider = mapped;
			return true;
		};

		std::vector<PhysicsConstraint> constraints;
		constraints.reserve(body->Constraints.size() + static_cast<std::size_t>(jointCount));
		for (PhysicsConstraint constraint : body->Constraints)
		{
			if (!remapEndpoint(constraint.BodyA) || !remapEndpoint(constraint.BodyB))
				continue;
			constraints.push_back(std::move(constraint));
		}

		std::vector<int> jointCollider(static_cast<std::size_t>(jointCount), -1);
		for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
		{
			ColliderData collider;
			collider.Name = skeleton->joints[static_cast<std::size_t>(jointIndex)].name + " Collider";
			collider.Target = ColliderTarget::Bone;
			collider.SkeletonSlot = resolvedSlot;
			collider.BoneIndex = jointIndex;
			FitColliderShape(collider, *skeleton, jointIndex, jointWorlds, modelScale);
			jointCollider[static_cast<std::size_t>(jointIndex)] = static_cast<int>(colliders.size());
			colliders.push_back(std::move(collider));
			++result.BoneColliders;
		}

		// Priority increases toward the root, matching Jolt's ragdoll solver setup.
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

		for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
		{
			const int parent = skeleton->joints[static_cast<std::size_t>(jointIndex)].parent;
			if (parent < 0 || parent >= jointCount)
				continue;
			const int parentCollider = jointCollider[static_cast<std::size_t>(parent)];
			const int childCollider = jointCollider[static_cast<std::size_t>(jointIndex)];
			if (parentCollider < 0 || childCollider < 0)
				continue;

			const glm::mat4 bodyParent = jointWorlds[static_cast<std::size_t>(parent)] *
				PhysicsColliderLocalTransformGet(colliders[static_cast<std::size_t>(parentCollider)]);
			const glm::mat4 bodyChild = jointWorlds[static_cast<std::size_t>(jointIndex)] *
				PhysicsColliderLocalTransformGet(colliders[static_cast<std::size_t>(childCollider)]);
			const glm::vec3 pivotWorld(jointWorlds[static_cast<std::size_t>(jointIndex)][3]);
			const glm::vec3 anchorP = glm::vec3(glm::inverse(bodyParent) * glm::vec4(pivotWorld, 1.0f));
			const glm::vec3 anchorC = glm::vec3(glm::inverse(bodyChild) * glm::vec4(pivotWorld, 1.0f));

			glm::vec3 direction = glm::vec3(jointWorlds[static_cast<std::size_t>(jointIndex)][3]) -
				glm::vec3(jointWorlds[static_cast<std::size_t>(parent)][3]);
			if (glm::length(direction) < 0.000001f)
				direction = glm::vec3(bodyParent * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
			direction = glm::length(direction) > 0.000001f
				? glm::normalize(direction)
				: glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::quat bodyParentRotation = RotationQuatGet(bodyParent);
			glm::vec3 axisLocal = glm::inverse(bodyParentRotation) * direction;
			axisLocal = glm::length(axisLocal) > 0.000001f ? glm::normalize(axisLocal) : glm::vec3(0.0f, 1.0f, 0.0f);

			PhysicsConstraint constraint;
			constraint.Name = skeleton->joints[static_cast<std::size_t>(parent)].name + " -> " +
				skeleton->joints[static_cast<std::size_t>(jointIndex)].name;
			constraint.Type = ConstraintType::SwingTwist;
			constraint.BodyA = PhysicsBodyRef{ entity, parentCollider };
			constraint.BodyB = PhysicsBodyRef{ entity, childCollider };
			constraint.LocalAnchorA = anchorP;
			constraint.LocalAnchorB = anchorC;
			constraint.Axis = axisLocal;
			constraint.ConeAngle = 40.0f;
			constraint.LimitsMin = -35.0f;
			constraint.LimitsMax = 35.0f;
			constraint.Friction = 0.05f;
			constraint.Priority = subtreeHeight[static_cast<std::size_t>(jointIndex)] + 1;
			constraints.push_back(std::move(constraint));
			++result.Constraints;
		}

		body->Colliders = std::move(colliders);
		body->Constraints = std::move(constraints);
		body->Ragdoll = true;
		return result;
	}
}
