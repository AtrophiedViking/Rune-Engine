#pragma once
#include "ECS/Components.h"
#include <glm/glm.hpp>

namespace Rune
{
	class Scene;
	class AssetRegistry;
	struct SkeletonAsset;

	struct RagdollBuildResult
	{
		int BoneColliders = 0;
		int Constraints = 0;
	};

	// Builds a complete ragdoll rig for one skeleton on an entity:
	// - fits one capsule/sphere collider to every bone in the skeleton
	// - creates aligned parent/child swing-twist joints at each bone pivot
	// - enables Ragdoll on the entity rigid body
	// Existing entity colliders and unrelated constraints are preserved.
	RagdollBuildResult RagdollBuild(
		Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot = 0);

	// Fits an existing bone collider's shape/offset/orientation to its bone.
	bool RagdollFitColliderToBone(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider);
}
