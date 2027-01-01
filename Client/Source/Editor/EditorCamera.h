#pragma once
#include <glm/glm.hpp>
#include "Renderer/Core/ViewportRenderer.h"

namespace Rune
{
	// Editor-owned viewport camera. It orbits around a focus target and is
	// independent of CameraComponent entities in the scene.
	class EditorCamera
	{
	public:
		EditorCamera();

		ViewportCamera CameraGet(float aspectRatio) const;
		void Reset();

		void Orbit(float deltaX, float deltaY);
		void Pan(float deltaX, float deltaY, float viewportHeight);
		void Zoom(float wheel);
		void SetView(float yawDegrees, float pitchDegrees);
		void ToggleOrthographic();
		void FramePosition(const glm::vec3& position);
		void FrameExtents(const glm::vec3& position, float radius);

		bool OrthographicGet() const { return m_Orthographic; }
		glm::vec3 PositionGet() const;
		glm::vec3 TargetGet() const { return m_Target; }
		float YawRadiansGet() const { return glm::radians(m_YawDegrees); }

	private:
		glm::vec3 ForwardGet() const;
		glm::vec3 RightGet() const;
		glm::vec3 UpGet() const;

		glm::vec3 m_Target{ 0.0f, 0.65f, 0.0f };
		float m_Distance = 2.4f;
		float m_YawDegrees = 0.0f;
		float m_PitchDegrees = 12.0f;
		float m_FieldOfView = 60.0f;
		float m_NearClip = 0.05f;
		float m_FarClip = 1000.0f;
		float m_OrthoHeight = 2.0f;
		bool m_Orthographic = false;
	};
}
