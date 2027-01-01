#pragma once
#include "ECS/Components.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Rune
{
	class Scene;
	class AssetRegistry;

	glm::mat4 PhysicsColliderLocalTransformGet(const ColliderData& collider);

	// Scratch cache for one frame or physics step. Multiple colliders and
	// constraints on the same skeleton reuse a single evaluated pose.
	class ColliderPoseCache
	{
	public:
		explicit ColliderPoseCache(bool applyPhysicsOverrides = true)
			: m_ApplyPhysicsOverrides(applyPhysicsOverrides) {}

		const std::vector<glm::mat4>& JointWorldMatricesGet(
			const Scene& scene,
			const AssetRegistry& assets,
			EntityId entity,
			int skeletonSlot);

	private:
		struct Key
		{
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = 0;
			bool operator==(const Key&) const = default;
		};

		struct KeyHash
		{
			std::size_t operator()(const Key& key) const noexcept
			{
				return (static_cast<std::size_t>(key.Entity) * 1099511628211ull) ^
					static_cast<std::size_t>(key.SkeletonSlot + 0x9e3779b9);
			}
		};

		bool m_ApplyPhysicsOverrides = true;
		std::unordered_map<Key, std::vector<glm::mat4>, KeyHash> m_JointWorlds;
	};

	// World transform of one collider, resolving bone attachments through the
	// entity's mesh/skeleton/animation state.
	glm::mat4 PhysicsColliderWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		std::size_t colliderIndex,
		ColliderPoseCache* poseCache = nullptr);

	// World transform of a constraint endpoint frame: the entity transform for
	// entity endpoints, or the skeleton joint transform for bone endpoints.
	glm::mat4 PhysicsBodyWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		const PhysicsBodyRef& bodyRef,
		ColliderPoseCache* poseCache = nullptr);

	struct BoneAttachment
	{
		const SkeletonAsset* Skeleton = nullptr;
		int SkeletonSlot = -1;
		int JointIndex = -1;
		glm::mat4 EntityWorld{ 1.0f };
		glm::mat4 MeshLocal{ 1.0f };
	};

	// Resolve a bone endpoint to its skeleton/joint and the model-space
	// transforms used to evaluate its world pose.
	bool BoneAttachmentGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot,
		int boneIndex,
		BoneAttachment& out);

	// World transform of a bone pivot (entity world * mesh local * joint world).
	glm::mat4 PhysicsBoneWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot,
		int boneIndex,
		ColliderPoseCache* poseCache = nullptr);

	// Builds a collider-local convex hull source point set from loaded mesh
	// vertices. Entity colliders use the whole model; bone colliders use vertices
	// primarily weighted to that bone, expressed in bone bind-local space.
	// Points are deduplicated and limited to a hull-friendly count. Returns false
	// when the source has fewer than four usable points.
	bool PhysicsColliderHullFit(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider);
}
