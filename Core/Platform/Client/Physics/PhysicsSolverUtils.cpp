#include "PhysicsSolverUtils.h"
#include "ECS/Resource/Scene.h"
#include "Assets/AssetTypes.h"
#include <algorithm>

namespace Rune
{
	void PhysicsSolverBoneIndicesGet(
		const SkeletonAsset& skeleton,
		const PhysicsSolver& solver,
		int skeletonSlot,
		std::vector<int>& outBoneIndices)
	{
		outBoneIndices.clear();
		if (solver.SkeletonSlot != skeletonSlot)
			return;
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (jointCount <= 0)
			return;

		if (solver.RootBone < 0)
		{
			for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
			{
				const SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(jointIndex)];
				if (joint.control && !solver.IncludeControlBones)
					continue;
				outBoneIndices.push_back(jointIndex);
			}
			return;
		}

		if (solver.RootBone >= jointCount)
			return;

		std::vector<int> depths(static_cast<std::size_t>(jointCount), -1);
		depths[static_cast<std::size_t>(solver.RootBone)] = 0;
		std::vector<int> queue;
		queue.push_back(solver.RootBone);
		for (std::size_t head = 0; head < queue.size(); ++head)
		{
			const int current = queue[head];
			const int depth = depths[static_cast<std::size_t>(current)];
			for (int child = 0; child < jointCount; ++child)
			{
				if (skeleton.joints[static_cast<std::size_t>(child)].parent != current ||
					depths[static_cast<std::size_t>(child)] >= 0)
				{
					continue;
				}
				depths[static_cast<std::size_t>(child)] = depth + 1;
				queue.push_back(child);
			}
		}

		for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
		{
			const int depth = depths[static_cast<std::size_t>(jointIndex)];
			if (depth < 0)
				continue;
			if (solver.Depth >= 0 && depth > solver.Depth)
				continue;
			const SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(jointIndex)];
			// An explicitly selected control bone is always part of its solver.
			if (joint.control && !solver.IncludeControlBones && jointIndex != solver.RootBone)
				continue;
			outBoneIndices.push_back(jointIndex);
		}
	}

	bool PhysicsEntityHasEnabledSolver(const RigidBodyComponent& body)
	{
		return std::any_of(body.Solvers.begin(), body.Solvers.end(),
			[](const PhysicsSolver& solver) { return solver.Enabled; });
	}

	bool PhysicsEntityBodyReferencedByConstraint(const Scene& scene, EntityId entity)
	{
		const Registry& registry = scene.RegistryGet();
		bool referenced = false;
		registry.EachEntity([&](EntityId owner) {
			if (referenced)
				return;
			const auto* body = registry.TryGet<RigidBodyComponent>(owner);
			if (!body || !body->Enabled)
				return;
			for (const PhysicsConstraint& constraint : body->Constraints)
			{
				if (!constraint.Enabled)
					continue;
				if ((!constraint.BodyA.IsBone() && constraint.BodyA.Entity == entity) ||
					(!constraint.BodyB.IsBone() && constraint.BodyB.Entity == entity))
				{
					referenced = true;
					return;
				}
			}
		});
		return referenced;
	}

	bool PhysicsEntityBodySuppressed(
		const Scene& scene,
		EntityId entity,
		const RigidBodyComponent& body)
	{
		if (!PhysicsEntityHasEnabledSolver(body))
			return false;
		return !PhysicsEntityBodyReferencedByConstraint(scene, entity);
	}
}
