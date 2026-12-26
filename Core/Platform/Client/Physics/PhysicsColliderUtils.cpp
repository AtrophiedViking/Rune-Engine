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
		struct SkeletonBinding
		{
			const SkeletonAsset* Skeleton = nullptr;
			const AnimationAsset* Animation = nullptr;
			float Time = 0.0f;
			const std::vector<BoneTransformOverride>* Overrides = nullptr;
		};

		void ResolveSkeletonBinding(
			const Scene& scene,
			const AssetRegistry& assets,
			EntityId entity,
			int skeletonSlot,
			const ModelAsset& model,
			SkeletonBinding& out)
		{
			std::size_t slot = static_cast<std::size_t>((std::max)(0, skeletonSlot));
			if (slot >= model.skeletonIds.size())
				slot = 0;
			if (slot >= model.skeletonIds.size())
				return;

			const AssetId skeletonId = model.skeletonIds[slot];
			out.Skeleton = assets.SkeletonTryGet(skeletonId);
			if (!out.Skeleton)
				return;

			const Registry& registry = scene.RegistryGet();
			const AnimationComponent* animationComponent = registry.TryGet<AnimationComponent>(entity);
			const AssetId clipId = animationComponent && animationComponent->Animation != INVALID_ASSET_ID
				? animationComponent->Animation
				: model.primaryAnimationId;
			out.Animation = assets.AnimationTryGet(clipId);
			out.Time = animationComponent ? animationComponent->Time : 0.0f;
			out.Overrides = animationComponent ? &animationComponent->BoneOverrides : nullptr;
		}
	}

	glm::mat4 PhysicsColliderLocalTransformGet(const ColliderData& collider)
	{
		return glm::translate(glm::mat4(1.0f), collider.LocalPosition)
			* TransformRotationMatrixGet(collider.LocalRotation);
	}

	const std::vector<glm::mat4>& ColliderPoseCache::JointWorldMatricesGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot)
	{
		const Key key{ entity, skeletonSlot };
		if (const auto it = m_JointWorlds.find(key); it != m_JointWorlds.end())
			return it->second;

		std::vector<glm::mat4>& worlds = m_JointWorlds[key];
		const Registry& registry = scene.RegistryGet();
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model)
			return worlds;

		SkeletonBinding binding{};
		ResolveSkeletonBinding(scene, assets, entity, skeletonSlot, *model, binding);
		if (!binding.Skeleton)
			return worlds;

		EvaluateSkeletonJointWorldMatrices(
			*binding.Skeleton, binding.Animation, binding.Time, binding.Overrides, worlds);
		return worlds;
	}

	bool BoneColliderAttachmentGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		std::size_t colliderIndex,
		BoneColliderAttachment& out)
	{
		out = BoneColliderAttachment{};
		const Registry& registry = scene.RegistryGet();
		const auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body || colliderIndex >= body->Colliders.size())
			return false;

		const ColliderData& collider = body->Colliders[colliderIndex];
		out.EntityWorld = EntityWorldTransformGet(scene, entity);
		out.ColliderLocal = PhysicsColliderLocalTransformGet(collider);
		if (collider.Target != ColliderTarget::Bone)
			return false;

		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model)
			return false;

		std::size_t slot = static_cast<std::size_t>((std::max)(0, collider.SkeletonSlot));
		if (slot >= model->skeletonIds.size())
			slot = 0;
		if (slot >= model->skeletonIds.size())
			return false;

		const AssetId skeletonId = model->skeletonIds[slot];
		const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
		if (!skeleton || collider.BoneIndex < 0 ||
			collider.BoneIndex >= static_cast<int>(skeleton->joints.size()))
			return false;

		out.Skeleton = skeleton;
		out.JointIndex = collider.BoneIndex;
		for (const ModelMesh& modelMesh : model->meshes)
		{
			if (modelMesh.Skeleton == skeletonId)
			{
				out.MeshLocal = modelMesh.LocalTransform;
				break;
			}
		}
		return true;
	}

	glm::mat4 PhysicsBodyWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		const PhysicsBodyRef& bodyRef,
		ColliderPoseCache* poseCache)
	{
		if (bodyRef.Entity == InvalidEntityId)
			return glm::mat4(1.0f);
		if (bodyRef.Collider < 0)
			return EntityWorldTransformGet(scene, bodyRef.Entity);
		return PhysicsColliderWorldTransformGet(
			scene, assets, bodyRef.Entity, static_cast<std::size_t>(bodyRef.Collider), poseCache);
	}

	glm::mat4 PhysicsColliderWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		std::size_t colliderIndex,
		ColliderPoseCache* poseCache)
	{
		const Registry& registry = scene.RegistryGet();
		const auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body || colliderIndex >= body->Colliders.size())
			return glm::mat4(1.0f);

		const ColliderData& collider = body->Colliders[colliderIndex];
		const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
		const glm::mat4 colliderLocal = PhysicsColliderLocalTransformGet(collider);
		if (collider.Target != ColliderTarget::Bone)
			return entityWorld * colliderLocal;

		BoneColliderAttachment attachment{};
		if (!BoneColliderAttachmentGet(scene, assets, entity, colliderIndex, attachment))
			return entityWorld * colliderLocal;

		const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
		const glm::mat4 meshLocal = attachment.MeshLocal;

		if (poseCache)
		{
			const std::vector<glm::mat4>& jointWorlds =
				poseCache->JointWorldMatricesGet(scene, assets, entity, collider.SkeletonSlot);
			if (attachment.JointIndex >= 0 && attachment.JointIndex < static_cast<int>(jointWorlds.size()))
				return attachment.EntityWorld * meshLocal * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)] * attachment.ColliderLocal;
			return attachment.EntityWorld * meshLocal * attachment.ColliderLocal;
		}

		if (!model)
			return attachment.EntityWorld * meshLocal * attachment.ColliderLocal;

		SkeletonBinding binding{};
		ResolveSkeletonBinding(scene, assets, entity, collider.SkeletonSlot, *model, binding);
		if (!binding.Skeleton)
			return attachment.EntityWorld * meshLocal * attachment.ColliderLocal;

		std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(
			*binding.Skeleton, binding.Animation, binding.Time, binding.Overrides, jointWorlds);
		if (attachment.JointIndex < 0 || attachment.JointIndex >= static_cast<int>(jointWorlds.size()))
			return attachment.EntityWorld * meshLocal * attachment.ColliderLocal;

		return attachment.EntityWorld * meshLocal * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)] * attachment.ColliderLocal;
	}
}
