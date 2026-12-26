#include "EditorTransform.h"
#include "ECS/Components.h"
#include "imgui.h"
#include "ImGuizmo.h"
#include <glm/gtc/type_ptr.hpp>

namespace Rune
{
	void EditorTransformApply(TransformComponent& transform, const glm::mat4& localMatrix)
	{
		float translation[3]{};
		float rotation[3]{};
		float scale[3]{};
		ImGuizmo::DecomposeMatrixToComponents(
			glm::value_ptr(localMatrix), translation, rotation, scale);
		transform.Position = { translation[0], translation[1], translation[2] };
		transform.Rotation = { rotation[0], rotation[1], rotation[2] };
		transform.Scale = { scale[0], scale[1], scale[2] };
	}
}
