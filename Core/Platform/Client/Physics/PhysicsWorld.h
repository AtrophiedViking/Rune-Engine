#pragma once
#include <cstddef>
#include <memory>
#include <glm/glm.hpp>

namespace Rune
{
	class Scene;
	class AssetRegistry;

	// Owns the Jolt PhysicsSystem and maps ECS rigid bodies to Jolt bodies.
	class PhysicsWorld
	{
	public:
		PhysicsWorld();
		~PhysicsWorld();
		PhysicsWorld(const PhysicsWorld&) = delete;
		PhysicsWorld& operator=(const PhysicsWorld&) = delete;

		bool Initialize();
		void Shutdown();
		bool IsInitialized() const;

		// Recreate all Jolt bodies from the current ECS components.
		void Rebuild(const Scene& scene);

		// Step the fixed-step simulation and write dynamic transforms back to ECS.
		void Step(Scene& scene, float deltaTime);

		glm::vec3 GravityGet() const;
		void GravitySet(const glm::vec3& gravity);
		float FixedTimestepGet() const;
		void FixedTimestepSet(float seconds);
		int MaxSubStepsGet() const;
		void MaxSubStepsSet(int steps);
		void AccumulatorReset();

		std::size_t BodyCountGet() const;

	private:
		void ClearBodies();
		void CreateConstraints(const Scene& scene);

		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
