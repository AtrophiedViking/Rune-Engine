#pragma once
#include "ECS/Entity.h"
#include <glm/glm.hpp>
#include <string>

namespace Rune
{
	struct SkeletonAsset;
	class AssetRegistry;
	class Scene;

	bool RigSkeletonResolve(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const SkeletonAsset*& outSkeleton, glm::mat4* outModelWorld = nullptr);

	bool RigBoneWorldMatrixGet(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, int boneIndex, glm::mat4& outWorld);
	bool RigBoneWorldMatrixGetByName(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, glm::mat4& outWorld);
	bool RigSocketWorldMatrixGet(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& socketName, glm::mat4& outWorld);

	bool RigControlBoneLocalTransformSet(Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, const glm::vec3& position,
		const glm::vec3& rotationDegrees, const glm::vec3& scale, bool setPosition,
		bool setRotation, bool setScale);
	bool RigControlBoneLocalTransformReset(Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName);

	bool RigPhysicsSolverConfigure(Scene& scene, EntityId entity, const std::string& solverName,
		int enabled, float strength);
	bool RigBoneIndexFindByEntity(const Scene& scene, const AssetRegistry& assets, EntityId entity,
		int skeletonSlot, const std::string& boneName, int& outBoneIndex);

	void RigSocketAttachmentsUpdate(Scene& scene, const AssetRegistry& assets);

	class PhysicsWorld;
	// Raycasts downward from the foot bone, then positions an independent control
	// bone at the ground hit (+groundOffset). Use with a Two Bone/CCD IK solver.
	bool RigFootPlacementSolve(Scene& scene, const AssetRegistry& assets, PhysicsWorld& physics,
		EntityId entity, int skeletonSlot, const std::string& footBone,
		const std::string& controlBone, float maxDistance = 2.0f, float groundOffset = 0.0f,
		float weight = 1.0f, const glm::vec3* groundNormal = nullptr,
		glm::vec3* outGroundPoint = nullptr, glm::vec3* outGroundNormal = nullptr);
}
