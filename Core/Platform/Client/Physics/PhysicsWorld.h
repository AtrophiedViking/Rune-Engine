#pragma once
#include "ECS/Entity.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <glm/glm.hpp>

namespace Rune
{
	class Scene;
	class AssetRegistry;

	struct PhysicsContactEvent
	{
		EntityId EntityA = InvalidEntityId;
		EntityId EntityB = InvalidEntityId;
		int SkeletonSlotA = -1;
		int BoneA = -1;
		int SkeletonSlotB = -1;
		int BoneB = -1;
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f };
		float Impulse = 0.0f;
		bool Sensor = false;
	};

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

		// Contacts collected during the most recent Step.
		const std::vector<PhysicsContactEvent>& ContactsGet() const;
		void ContactsClear();

		// Applies an impulse to an entity compound body or one of its bone bodies.
		bool ImpulseApply(const Scene& scene, EntityId entity, int skeletonSlot, int boneIndex,
			const glm::vec3& impulse);

		struct RaycastHit
		{
			bool Hit = false;
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = -1;
			int BoneIndex = -1;
			glm::vec3 Point{ 0.0f };
			glm::vec3 Normal{ 0.0f };
			float Distance = 0.0f;
		};
		// Rays from origin along normalized direction up to maxDistance, skipping ignoreEntity.
		// collisionMask/layer follow the same layer rules as character moves; an
		// empty mask disables layer filtering.
		bool Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			RaycastHit& hit, EntityId ignoreEntity = InvalidEntityId,
			std::uint32_t collisionMask = 0xFFFFFFFFu, std::int32_t collisionLayer = -1) const;
		bool Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			RaycastHit& hit, const std::vector<EntityId>& ignoreEntities,
			std::uint32_t collisionMask = 0xFFFFFFFFu, std::int32_t collisionLayer = -1) const;

		// Shape queries using the same layer/mask rules and hit record.
		bool SphereCast(const glm::vec3& origin, float radius, const glm::vec3& direction,
			float maxDistance, RaycastHit& hit, EntityId ignoreEntity = InvalidEntityId,
			std::uint32_t collisionMask = 0xFFFFFFFFu, std::int32_t collisionLayer = -1) const;
		bool CapsuleCast(const glm::vec3& origin, float radius, float height, const glm::vec3& direction,
			float maxDistance, RaycastHit& hit, EntityId ignoreEntity = InvalidEntityId,
			std::uint32_t collisionMask = 0xFFFFFFFFu, std::int32_t collisionLayer = -1) const;
		bool OverlapSphere(const glm::vec3& origin, float radius, std::vector<EntityId>& outEntities,
			EntityId ignoreEntity = InvalidEntityId, std::uint32_t collisionMask = 0xFFFFFFFFu,
			std::int32_t collisionLayer = -1) const;
		// Returns true when a shape swept from origin to origin+direction is blocked.
		bool QueryBlocked(const glm::vec3& origin, const glm::vec3& direction, float radius,
			float height, float maxDistance, EntityId ignoreEntity = InvalidEntityId,
			std::uint32_t collisionMask = 0xFFFFFFFFu, std::int32_t collisionLayer = -1) const;

		struct CharacterSettings
		{
			float Radius = 0.35f;
			float Height = 1.8f;
			float CenterOffset = 0.0f;
			float Mass = 70.0f;
			float GravityScale = 1.0f;
			float MaxSlopeDegrees = 50.0f;
			float StepHeight = 0.4f;
			float SnapToGround = 0.35f;
			float SkinWidth = 0.02f;
			float PushStrength = 100.0f;
			std::uint32_t CollisionLayer = 1;
			std::uint32_t CollisionMask = 0xFFFFFFFFu;
			int Shape = 0; // CharacterBodyShape
			glm::vec3 BoxHalfExtents{ 0.35f, 0.9f, 0.35f };
			bool IgnoreOneWay = false;
			bool FreeVertical = false;
			float ExtraGravityScale = 1.0f; // Runtime-only; does not rebuild the shape.
		};

		struct CharacterState
		{
			bool Initialized = false;
			bool Grounded = false;
			bool OnSteepSlope = false;
			bool WallHit = false;
			glm::vec3 Velocity{ 0.0f };
			glm::vec3 GroundNormal{ 0.0f, 1.0f, 0.0f };
			glm::vec3 GroundVelocity{ 0.0f };
			glm::vec3 GroundAngularVelocity{ 0.0f };
			float GroundFriction = 0.5f;
			EntityId GroundEntity = InvalidEntityId;
		};

		// Persistent Jolt CharacterVirtual step: accelerates no horizontal motion
		// itself (desiredVelocity is world-space x/z velocity) and applies gravity,
		// ground snapping, stairs and jump. Writes the resolved pose back to ECS.
		bool CharacterControllerStep(Scene& scene, EntityId entity, const CharacterSettings& settings,
			const glm::vec3& desiredVelocity, bool jump, float deltaTime, CharacterState& state);
		void CharacterControllerStateGet(EntityId entity, CharacterState& state) const;
		void CharacterControllerReset(EntityId entity = InvalidEntityId);

		// Moves a kinematic/dynamic capsule character using Jolt CharacterVirtual and
		// writes the resolved transform back to ECS. Returns the resulting world position.
		bool CharacterMove(Scene& scene, EntityId entity, const glm::vec3& displacement,
			float deltaTime, float radius = 0.35f, float height = 1.8f);

	private:
		void ClearBodies();
		void CreateConstraints(const Scene& scene);

		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
