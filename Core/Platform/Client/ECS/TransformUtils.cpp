#include "TransformUtils.h"
#include "Resource/Scene.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace Rune
{
	glm::mat4 TransformRotationMatrixGet(const glm::vec3& eulerDegrees)
	{
		const glm::vec3 radians = glm::radians(eulerDegrees);
		glm::mat4 matrix = glm::rotate(glm::mat4(1.0f), radians.z, glm::vec3(0.0f, 0.0f, 1.0f));
		matrix = glm::rotate(matrix, radians.y, glm::vec3(0.0f, 1.0f, 0.0f));
		matrix = glm::rotate(matrix, radians.x, glm::vec3(1.0f, 0.0f, 0.0f));
		return matrix;
	}

	glm::vec3 TransformRotationDegreesGet(const glm::quat& rotation)
	{
		const glm::mat3 matrix = glm::mat3_cast(glm::normalize(rotation));
		const float r20 = matrix[0][2];
		const float r21 = matrix[1][2];
		const float r22 = matrix[2][2];
		const float r10 = matrix[0][1];
		const float r00 = matrix[0][0];
		const float r01 = matrix[1][0];
		const float r11 = matrix[1][1];
		const float y = std::asin(glm::clamp(-r20, -1.0f, 1.0f));
		float x = 0.0f;
		float z = 0.0f;
		if (std::abs(r20) < 0.99999f)
		{
			x = std::atan2(r21, r22);
			z = std::atan2(r10, r00);
		}
		else
		{
			z = std::atan2(-r01, r11);
		}
		return glm::degrees(glm::vec3(x, y, z));
	}

	glm::vec3 TransformRotationDegreesGet(const glm::mat4& rotationMatrix)
	{
		return TransformRotationDegreesGet(TransformDecomposeGet(rotationMatrix).Rotation);
	}

	glm::mat4 TransformMatrixGet(const TransformComponent& transform)
	{
		glm::mat4 matrix = glm::translate(glm::mat4(1.0f), transform.Position)
			* TransformRotationMatrixGet(transform.Rotation);
		return glm::scale(matrix, transform.Scale);
	}

	TransformDecomposition TransformDecomposeGet(const glm::mat4& matrix)
	{
		TransformDecomposition out;
		out.Position = glm::vec3(matrix[3]);
		const glm::vec3 column0(matrix[0]);
		const glm::vec3 column1(matrix[1]);
		const glm::vec3 column2(matrix[2]);
		out.Scale = {
			glm::length(column0),
			glm::length(column1),
			glm::length(column2)
		};
		if (glm::determinant(glm::mat3(matrix)) < 0.0f)
			out.Scale.x = -out.Scale.x;

		const glm::vec3 inverseScale{
			std::abs(out.Scale.x) > 0.000001f ? 1.0f / out.Scale.x : 0.0f,
			std::abs(out.Scale.y) > 0.000001f ? 1.0f / out.Scale.y : 0.0f,
			std::abs(out.Scale.z) > 0.000001f ? 1.0f / out.Scale.z : 0.0f
		};
		const glm::mat3 rotationMatrix(
			column0 * inverseScale.x,
			column1 * inverseScale.y,
			column2 * inverseScale.z);
		out.Rotation = glm::quat_cast(rotationMatrix);
		const float rotationLength = glm::length(out.Rotation);
		if (!std::isfinite(rotationLength) || rotationLength < 0.000001f)
			out.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		else
			out.Rotation = glm::normalize(out.Rotation);
		return out;
	}

	glm::mat4 EntityWorldTransformGet(const Scene& scene, EntityId entity)
	{
		const Registry& registry = scene.RegistryGet();
		glm::mat4 transform(1.0f);
		EntityId current = entity;
		std::size_t guard = 0;
		while (current != InvalidEntityId && guard++ < 1024)
		{
			if (const auto* local = registry.TryGet<TransformComponent>(current))
				transform = TransformMatrixGet(*local) * transform;

			const auto* hierarchy = registry.TryGet<HierarchyComponent>(current);
			current = hierarchy ? hierarchy->Parent : InvalidEntityId;
		}
		return transform;
	}
}
