#pragma once
#include "ECS/Entity.h"

namespace Rune
{
	struct PhysicsDebugSettings
	{
		bool Enabled = true;
		bool Bones = false;
		bool Colliders = true;
		bool BoneColliders = true;
		bool Constraints = true;
		bool ConstraintAxes = true;
		bool IkLinks = true;
		bool Sockets = true;
		bool RigConstraints = true;
		bool SolverBones = true;
		bool ControlShapes = true;
		bool CharacterControllers = true;
		bool CharacterDebug = true;

		// When SelectionOnly is set, only the selected rig bone, its bone
		// colliders, and constraints referencing that bone are drawn.
		bool SelectionOnly = false;
		EntityId SelectedEntity = InvalidEntityId;
		int SelectedSkeletonSlot = -1;
		int SelectedBone = -1;
	};
}
