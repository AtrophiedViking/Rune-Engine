#include "RigRuntime.h"
#include "AnimationSampler.h"
#include "Assets/AssetRegistry.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "ECS/TransformUtils.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace Rune
{
	namespace
	{
		const ModelAsset* EntityModelGet(const Scene& scene, const AssetRegistry& assets, EntityId entity)
		{
			const Registry& registry = scene.RegistryGet();
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			return mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		}

		const SkeletonAsset* EntitySkeletonGet(const Scene& scene, const AssetRegistry& assets,
			EntityId entity, int skeletonSlot, AssetId* outSkeletonId = nullptr)
		{
			const ModelAsset* model = EntityModelGet(scene, assets, entity);
			if (!model || model->skeletonIds.empty())
				return nullptr;
			int slot = skeletonSlot;
			if (slot < 0 || slot >= static_cast<int>(model->skeletonIds.size()))
				slot = 0;
			const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(slot)];
			if (outSkeletonId)
				*outSkeletonId = skeletonId;
			return assets.SkeletonTryGet(skeletonId);
		}

		glm::mat4 ModelWorldMatrixGet(const Scene& scene, const AssetRegistry& assets,
			EntityId entity, AssetId skeletonId)
		{
			glm::mat4 modelWorld = EntityWorldTransformGet(scene, entity);
			const ModelAsset* model = EntityModelGet(scene, assets, entity);
			if (!model || model->meshes.empty())
				return modelWorld;
			for (const ModelMesh& mesh : model->meshes)
			{
				if (mesh.Skeleton == skeletonId)
					return modelWorld * mesh.LocalTransform;
			}
			return modelWorld * model->meshes.front().LocalTransform;
		}

		BoneTransformOverride* OverrideFind(AnimationComponent& animation, int jointIndex)
		{
			for (BoneTransformOverride& boneOverride : animation.BoneOverrides)
			{
				if (static_cast<int>(boneOverride.jointIndex) == jointIndex && boneOverride.enabled)
					return &boneOverride;
			}
			return nullptr;
		}
	}

	bool RigSkeletonResolve(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const SkeletonAsset*& outSkeleton, glm::mat4* outModelWorld)
	{
		AssetId skeletonId = INVALID_ASSET_ID;
		outSkeleton = EntitySkeletonGet(scene, assets, entity, skeletonSlot, &skeletonId);
		if (!outSkeleton)
			return false;
		if (outModelWorld)
			*outModelWorld = ModelWorldMatrixGet(scene, assets, entity, skeletonId);
		return true;
	}

	bool RigBoneIndexFindByEntity(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, int& outBoneIndex)
	{
		const SkeletonAsset* skeleton = nullptr;
		if (!RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton))
			return false;
		return SkeletonBoneIndexFind(*skeleton, boneName, outBoneIndex);
	}

	bool RigBoneWorldMatrixGet(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, int boneIndex, glm::mat4& outWorld)
	{
		const SkeletonAsset* skeleton = nullptr;
		glm::mat4 modelWorld(1.0f);
		if (!RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton, &modelWorld) ||
			boneIndex < 0 || boneIndex >= static_cast<int>(skeleton->joints.size()))
		{
			return false;
		}
		const Registry& registry = scene.RegistryGet();
		const auto* animation = registry.TryGet<AnimationComponent>(entity);
		const ModelAsset* model = EntityModelGet(scene, assets, entity);
		std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		if (boneIndex >= static_cast<int>(jointWorlds.size()))
			return false;
		outWorld = modelWorld * jointWorlds[static_cast<std::size_t>(boneIndex)];
		return true;
	}

	bool RigBoneWorldMatrixGetByName(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, glm::mat4& outWorld)
	{
		int boneIndex = -1;
		if (!RigBoneIndexFindByEntity(scene, assets, entity, skeletonSlot, boneName, boneIndex))
			return false;
		return RigBoneWorldMatrixGet(scene, assets, entity, skeletonSlot, boneIndex, outWorld);
	}

	bool RigSocketWorldMatrixGet(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& socketName, glm::mat4& outWorld)
	{
		const SkeletonAsset* skeleton = nullptr;
		glm::mat4 modelWorld(1.0f);
		if (!RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton, &modelWorld))
			return false;
		const Registry& registry = scene.RegistryGet();
		const auto* animation = registry.TryGet<AnimationComponent>(entity);
		const ModelAsset* model = EntityModelGet(scene, assets, entity);
		std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, jointWorlds);
		glm::mat4 socketSkeletonSpace(1.0f);
		if (!SkeletonSocketWorldMatrixGet(*skeleton, jointWorlds, socketName, socketSkeletonSpace))
			return false;
		outWorld = modelWorld * socketSkeletonSpace;
		return true;
	}

	bool RigControlBoneLocalTransformSet(Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, const glm::vec3& position,
		const glm::vec3& rotationDegrees, const glm::vec3& scale, bool setPosition,
		bool setRotation, bool setScale)
	{
		const SkeletonAsset* skeleton = nullptr;
		if (!RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton))
			return false;
		int boneIndex = -1;
		if (!SkeletonBoneIndexFind(*skeleton, boneName, boneIndex))
			return false;
		Registry& registry = scene.RegistryGet();
		auto* animation = registry.TryGet<AnimationComponent>(entity);
		if (!animation)
			animation = &registry.Emplace<AnimationComponent>(entity);

		glm::vec3 currentPosition;
		glm::quat currentRotation;
		glm::vec3 currentScale;
		if (const BoneTransformOverride* existing = OverrideFind(*animation, boneIndex))
		{
			const TransformDecomposition decomposition = TransformDecomposeGet(existing->localTransform);
			currentPosition = decomposition.Position;
			currentRotation = decomposition.Rotation;
			currentScale = decomposition.Scale;
		}
		else
		{
			const TransformDecomposition decomposition = TransformDecomposeGet(
				skeleton->joints[static_cast<std::size_t>(boneIndex)].localBind);
			currentPosition = decomposition.Position;
			currentRotation = decomposition.Rotation;
			currentScale = decomposition.Scale;
		}

		if (setPosition)
			currentPosition = position;
		if (setRotation)
			currentRotation = glm::quat(glm::mat3(TransformRotationMatrixGet(rotationDegrees)));
		if (setScale)
			currentScale = scale;
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), currentPosition) *
			glm::mat4_cast(currentRotation) * glm::scale(glm::mat4(1.0f), currentScale);
		if (BoneTransformOverride* existing = OverrideFind(*animation, boneIndex))
		{
			existing->localTransform = local;
		}
		else
		{
			animation->BoneOverrides.push_back(BoneTransformOverride{
				static_cast<std::uint32_t>(boneIndex), local, true });
		}
		return true;
	}

	bool RigControlBoneLocalTransformReset(Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName)
	{
		Registry& registry = scene.RegistryGet();
		auto* animation = registry.TryGet<AnimationComponent>(entity);
		const SkeletonAsset* skeleton = nullptr;
		if (!animation || !RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton))
			return false;
		int boneIndex = -1;
		if (!SkeletonBoneIndexFind(*skeleton, boneName, boneIndex))
			return false;
		animation->BoneOverrides.erase(std::remove_if(animation->BoneOverrides.begin(), animation->BoneOverrides.end(),
			[&](const BoneTransformOverride& entry) { return static_cast<int>(entry.jointIndex) == boneIndex; }),
			animation->BoneOverrides.end());
		return true;
	}

	bool RigPhysicsSolverConfigure(Scene& scene, EntityId entity, const std::string& solverName,
		int enabled, float strength)
	{
		Registry& registry = scene.RegistryGet();
		auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body)
			return false;
		PhysicsSolver* target = nullptr;
		for (PhysicsSolver& solver : body->Solvers)
		{
			if (solver.Name == solverName)
			{
				target = &solver;
				break;
			}
		}
		if (!target && !body->Solvers.empty())
			target = &body->Solvers.front();
		if (!target)
			return false;
		if (enabled >= 0)
			target->Enabled = enabled != 0;
		if (strength >= 0.0f)
			target->DriveStrength = strength;
		return true;
	}

	bool RigFootPlacementSolve(Scene& scene, const AssetRegistry& assets, PhysicsWorld& physics,
		EntityId entity, int skeletonSlot, const std::string& footBone,
		const std::string& controlBone, float maxDistance, float groundOffset, float weight,
		const glm::vec3* groundNormal, glm::vec3* outGroundPoint, glm::vec3* outGroundNormal)
	{
		glm::mat4 footWorld(1.0f);
		if (!RigBoneWorldMatrixGetByName(scene, assets, entity, skeletonSlot, footBone, footWorld))
			return false;
		const SkeletonAsset* skeleton = nullptr;
		glm::mat4 modelWorld(1.0f);
		if (!RigSkeletonResolve(scene, assets, entity, skeletonSlot, skeleton, &modelWorld))
			return false;
		int controlIndex = -1;
		if (!SkeletonBoneIndexFind(*skeleton, controlBone, controlIndex))
			return false;
		const glm::vec3 footPosition(footWorld[3]);
		const glm::vec3 origin = footPosition + glm::vec3(0.0f, (std::max)(0.05f, maxDistance * 0.15f), 0.0f);
		PhysicsWorld::RaycastHit hit;
		if (!physics.Raycast(origin, glm::vec3(0.0f, -1.0f, 0.0f), maxDistance, hit, entity))
			return false;
		if (outGroundPoint)
			*outGroundPoint = hit.Point;
		if (outGroundNormal)
			*outGroundNormal = hit.Normal;
		glm::vec3 targetWorld = hit.Point + glm::vec3(0.0f, groundOffset, 0.0f);
		const float blendWeight = glm::clamp(weight, 0.0f, 1.0f);
		if (blendWeight <= 0.0001f)
			return true;
		if (blendWeight < 0.9999f)
		{
			glm::mat4 currentControlWorld(1.0f);
			if (RigBoneWorldMatrixGet(scene, assets, entity, skeletonSlot, controlIndex, currentControlWorld))
				targetWorld = glm::mix(glm::vec3(currentControlWorld[3]), targetWorld, blendWeight);
		}
		const glm::vec3 targetModel = glm::vec3(glm::inverse(modelWorld) * glm::vec4(targetWorld, 1.0f));
		const SkeletonJoint& controlJoint = skeleton->joints[static_cast<std::size_t>(controlIndex)];
		glm::mat4 parentFrame = controlJoint.rootBind;
		if (controlJoint.parent >= 0 && controlJoint.parent < static_cast<int>(skeleton->joints.size()))
		{
			glm::mat4 parentWorldTransform(1.0f);
			if (RigBoneWorldMatrixGet(scene, assets, entity, skeletonSlot, controlJoint.parent, parentWorldTransform))
				parentFrame = glm::inverse(modelWorld) * parentWorldTransform;
		}
		const glm::vec3 localPosition = glm::vec3(glm::inverse(parentFrame) * glm::vec4(targetModel, 1.0f));
		glm::vec3 localRotationDegrees(0.0f);
		bool setRotation = false;
		if (groundNormal && glm::length(*groundNormal) > 0.0001f)
		{
			glm::mat4 currentControlWorld(1.0f);
			if (RigBoneWorldMatrixGet(scene, assets, entity, skeletonSlot, controlIndex, currentControlWorld))
			{
				const glm::vec3 normal = glm::normalize(*groundNormal);
				const float dot = glm::clamp(normal.y, -1.0f, 1.0f);
				glm::quat align(1.0f, 0.0f, 0.0f, 0.0f);
				if (dot < -0.9999f)
					align = glm::angleAxis(3.14159265f, glm::vec3(1.0f, 0.0f, 0.0f));
				else if (dot < 0.9999f)
				{
					const glm::vec3 axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), normal);
					if (glm::length(axis) > 0.0001f)
						align = glm::angleAxis(std::acos(dot), glm::normalize(axis));
				}
				const glm::quat desiredWorld = align * TransformDecomposeGet(currentControlWorld).Rotation;
				const glm::quat parentRotation = TransformDecomposeGet(parentFrame).Rotation;
				const glm::quat localRotation = glm::inverse(parentRotation) * desiredWorld;
				localRotationDegrees = TransformRotationDegreesGet(localRotation);
				setRotation = true;
			}
		}
		return RigControlBoneLocalTransformSet(scene, assets, entity, skeletonSlot, controlBone,
			localPosition, localRotationDegrees, glm::vec3(1.0f), true, setRotation, false);
	}

	void RigSocketAttachmentsUpdate(Scene& scene, const AssetRegistry& assets)
	{
		Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId entity) {
			const auto* attachment = registry.TryGet<SocketAttachmentComponent>(entity);
			if (!attachment || !registry.Alive(entity))
				return;
			glm::mat4 socketWorld(1.0f);
			if (!RigSocketWorldMatrixGet(scene, assets, attachment->Target, attachment->SkeletonSlot,
				attachment->Socket, socketWorld))
			{
				return;
			}
			const glm::mat4 offset = glm::translate(glm::mat4(1.0f), attachment->OffsetPosition) *
				TransformRotationMatrixGet(attachment->OffsetRotation) *
				glm::scale(glm::mat4(1.0f), attachment->OffsetScale);
			glm::mat4 world = socketWorld * offset;
			if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
				hierarchy && hierarchy->Parent != InvalidEntityId)
			{
				world = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * world;
			}
			if (auto* transform = registry.TryGet<TransformComponent>(entity))
			{
				const TransformDecomposition decomposition = TransformDecomposeGet(world);
				transform->Position = glm::vec3(decomposition.Position);
				transform->Rotation = TransformRotationDegreesGet(decomposition.Rotation);
				transform->Scale = decomposition.Scale;
			}
		});
	}
}
