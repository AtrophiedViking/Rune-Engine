#pragma once
#include "ECS/Components.h"
#include <vector>

namespace Rune
{
	class Scene;
	struct SkeletonAsset;

	// Collects the bone indices affected by one physics solver for a skeleton
	// slot. RootBone == -1 selects the whole skeleton; Depth limits how many
	// generations below RootBone are included (-1 = all descendants).
	void PhysicsSolverBoneIndicesGet(
		const SkeletonAsset& skeleton,
		const PhysicsSolver& solver,
		int skeletonSlot,
		std::vector<int>& outBoneIndices);

	bool PhysicsEntityHasEnabledSolver(const RigidBodyComponent& body);

	// True when any enabled constraint anywhere in the scene references the
	// entity's compound body as a constraint endpoint. Such an entity keeps its
	// body alive even when a physics solver is active so control bones and other
	// systems can anchor to it.
	bool PhysicsEntityBodyReferencedByConstraint(const Scene& scene, EntityId entity);

	// The entity compound body is suppressed for solver-driven rigs unless
	// another constraint explicitly targets it. This keeps a partial/full rig
	// rooted while bone bodies simulate, without making the entity body
	// unreachable to control bone constraints.
	bool PhysicsEntityBodySuppressed(
		const Scene& scene,
		EntityId entity,
		const RigidBodyComponent& body);
}
