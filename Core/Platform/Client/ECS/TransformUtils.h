#pragma once
#include "Components.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Rune
{
	class Scene;

	// Shared transform conventions: rotations are Euler degrees applied as
	// Rz * Ry * Rx, matching TransformComponent and glTF/editor controls.
	glm::mat4 TransformRotationMatrixGet(const glm::vec3& eulerDegrees);
	glm::vec3 TransformRotationDegreesGet(const glm::quat& rotation);
	glm::vec3 TransformRotationDegreesGet(const glm::mat4& rotationMatrix);
	glm::mat4 TransformMatrixGet(const TransformComponent& transform);

	struct TransformDecomposition
	{
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f };
	};

	// Splits an affine transform into translation, orthonormal rotation and
	// column scale. Handles scaled joint/entity matrices without letting scale
	// contaminate the quaternion used by physics or IK.
	TransformDecomposition TransformDecomposeGet(const glm::mat4& matrix);

	// Resolves the full parent hierarchy into a model/world matrix.
	glm::mat4 EntityWorldTransformGet(const Scene& scene, EntityId entity);
}
