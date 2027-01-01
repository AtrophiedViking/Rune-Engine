#pragma once
#include "ECS/Components.h"
#include <glm/glm.hpp>

namespace Rune
{
	class Scene;
	class AssetRegistry;

	struct PhysicsSolverBuildResult
	{
		int BoneColliders = 0;
		int Constraints = 0;
	};

	// Adds mesh-fitted convex hull colliders and aligned parent/child swing-twist
	// constraints for every bone covered by a physics solver that does not
	// already have them. Existing authored colliders/constraints are preserved.
	// Falls back to a fitted capsule when no usable weighted vertices exist.
	PhysicsSolverBuildResult PhysicsSolverBuild(
		Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int solverIndex);

	// Fits a bone collider to its bone. Convex hull colliders are generated from
	// weighted mesh vertices; other shapes use a capsule/sphere fit.
	bool PhysicsFitColliderToBone(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider);
}
