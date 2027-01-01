#include "EditorCamera.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace Rune
{
	namespace
	{
		constexpr float MinPitch = -89.0f;
		constexpr float MaxPitch = 89.0f;
		constexpr float MinDistance = 0.05f;
		constexpr float MaxDistance = 1000.0f;
		constexpr float OrbitSensitivity = 0.30f;
	}

	EditorCamera::EditorCamera()
	{
		Reset();
	}

	void EditorCamera::Reset()
	{
		m_Target = { 0.0f, 0.65f, 0.0f };
		m_Distance = 2.4f;
		m_YawDegrees = 0.0f;
		m_PitchDegrees = 12.0f;
		m_FieldOfView = 60.0f;
		m_NearClip = 0.05f;
		m_FarClip = 1000.0f;
		m_OrthoHeight = 2.0f;
		m_Orthographic = false;
	}

	glm::vec3 EditorCamera::ForwardGet() const
	{
		const float yaw = glm::radians(m_YawDegrees);
		const float pitch = glm::radians(m_PitchDegrees);
		const glm::vec3 offset{
			std::cos(pitch) * std::sin(yaw),
			std::sin(pitch),
			std::cos(pitch) * std::cos(yaw)
		};
		return -glm::normalize(offset);
	}

	glm::vec3 EditorCamera::RightGet() const
	{
		return glm::normalize(glm::cross(ForwardGet(), glm::vec3(0.0f, 1.0f, 0.0f)));
	}

	glm::vec3 EditorCamera::UpGet() const
	{
		return glm::normalize(glm::cross(RightGet(), ForwardGet()));
	}

	glm::vec3 EditorCamera::PositionGet() const
	{
		return m_Target - ForwardGet() * m_Distance;
	}

	void EditorCamera::Orbit(float deltaX, float deltaY)
	{
		m_YawDegrees -= deltaX * OrbitSensitivity;
		m_PitchDegrees = std::clamp(m_PitchDegrees + deltaY * OrbitSensitivity, MinPitch, MaxPitch);
	}

	void EditorCamera::Pan(float deltaX, float deltaY, float viewportHeight)
	{
		if (viewportHeight <= 0.0f)
			return;

		const float visibleHeight = m_Orthographic
			? m_OrthoHeight
			: 2.0f * m_Distance * std::tan(glm::radians(m_FieldOfView) * 0.5f);
		const float worldPerPixel = visibleHeight / viewportHeight;
		m_Target -= RightGet() * (deltaX * worldPerPixel);
		m_Target += UpGet() * (deltaY * worldPerPixel);
	}

	void EditorCamera::Zoom(float wheel)
	{
		if (wheel == 0.0f)
			return;

		const float factor = std::pow(0.9f, wheel);
		if (m_Orthographic)
			m_OrthoHeight = std::clamp(m_OrthoHeight * factor, MinDistance, MaxDistance);
		else
			m_Distance = std::clamp(m_Distance * factor, MinDistance, MaxDistance);
	}

	void EditorCamera::SetView(float yawDegrees, float pitchDegrees)
	{
		m_YawDegrees = yawDegrees;
		m_PitchDegrees = std::clamp(pitchDegrees, MinPitch, MaxPitch);
	}

	void EditorCamera::ToggleOrthographic()
	{
		m_Orthographic = !m_Orthographic;
		if (m_Orthographic)
		{
			const float visibleHeight = 2.0f * m_Distance * std::tan(glm::radians(m_FieldOfView) * 0.5f);
			m_OrthoHeight = visibleHeight;
		}
	}

	void EditorCamera::FramePosition(const glm::vec3& position)
	{
		m_Target = position;
	}

	void EditorCamera::FrameExtents(const glm::vec3& position, float radius)
	{
		m_Target = position;
		const float halfFov = glm::radians(m_FieldOfView) * 0.5f;
		const float fit = (std::max)(radius, 0.1f) / (std::max)(0.05f, std::tan(halfFov));
		m_Distance = std::clamp(fit * 1.25f, 0.5f, 100.0f);
	}

	ViewportCamera EditorCamera::CameraGet(float aspectRatio) const
	{
		aspectRatio = (std::max)(aspectRatio, 0.001f);
		const glm::vec3 position = PositionGet();
		const glm::vec3 up = UpGet();
		const glm::mat4 view = glm::lookAtRH(position, m_Target, up);

		glm::mat4 projection;
		glm::mat4 gizmoProjection;
		if (m_Orthographic)
		{
			const float halfHeight = m_OrthoHeight * 0.5f;
			const float halfWidth = halfHeight * aspectRatio;
			projection = glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, m_NearClip, m_FarClip);
			gizmoProjection = glm::orthoRH_NO(-halfWidth, halfWidth, -halfHeight, halfHeight, m_NearClip, m_FarClip);
		}
		else
		{
			projection = glm::perspectiveRH_ZO(glm::radians(m_FieldOfView), aspectRatio, m_NearClip, m_FarClip);
			gizmoProjection = glm::perspectiveRH_NO(glm::radians(m_FieldOfView), aspectRatio, m_NearClip, m_FarClip);
		}
		projection[1][1] *= -1.0f; // Vulkan clip-space Y
		return { view, projection, gizmoProjection, projection * view, position };
	}
}
