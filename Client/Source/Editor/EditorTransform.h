#pragma once
#include <glm/glm.hpp>

namespace Rune
{
	struct TransformComponent;

	// Applies an editor/gizmo matrix to an ECS transform. Kept in the editor
	// layer because decomposition matches ImGuizmo's Euler conventions.
	void EditorTransformApply(TransformComponent& transform, const glm::mat4& localMatrix);
}
