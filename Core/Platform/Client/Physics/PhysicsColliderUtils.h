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

	// World transform of a physics body origin: either the entity compound body
	// (collider < 0) or a bone collider body (collider >= 0). The transform
	// includes the collider's bone-local fit offset/rotation.
	glm::mat4 PhysicsBodyWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		const PhysicsBodyRef& bodyRef,
		ColliderPoseCache* poseCache = nullptr);

	struct BoneColliderAttachment
	{
		const SkeletonAsset* Skeleton = nullptr;
		int JointIndex = -1;
		glm::mat4 EntityWorld{ 1.0f };
		glm::mat4 MeshLocal{ 1.0f };
		glm::mat4 ColliderLocal{ 1.0f };
	};

	// Resolve a bone collider back to its skeleton/joint and the model-space
	// transforms needed to convert a Jolt body pose into a joint pose.
	bool BoneColliderAttachmentGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		std::size_t colliderIndex,
		BoneColliderAttachment& out);
}
