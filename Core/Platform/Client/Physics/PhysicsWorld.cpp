#include "PhysicsWorld.h"
#include "PhysicsColliderUtils.h"
#include "PhysicsSolverUtils.h"
#include "Animation/AnimationSampler.h"
#include "Application-Client.h"
#include "Assets/AssetRegistry.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "ECS/Resource/Scene.h"
#include "log/log.h"

#include <Jolt/Jolt.h>
JPH_SUPPRESS_WARNINGS
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Constraints/Constraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace Rune
{
	namespace
	{
		std::mutex g_JoltMutex;
		int g_JoltReferences = 0;

		void JoltTrace(const char* format, ...)
		{
			char buffer[1024]{};
			va_list args;
			va_start(args, format);
			std::vsnprintf(buffer, sizeof(buffer), format, args);
			va_end(args);
			RUNE_WARN("Jolt: {}", buffer);
		}

#if defined(JPH_ENABLE_ASSERTS)
		bool JoltAssertFailed(const char* expression, const char* message, const char* file, JPH::uint line)
		{
			RUNE_ERROR("Jolt assert: {}:{} ({}) {}", file, line, expression, message ? message : "");
			return true;
		}
#endif

		void AcquireJolt()
		{
			std::lock_guard lock(g_JoltMutex);
			if (g_JoltReferences++ != 0)
				return;

			JPH::RegisterDefaultAllocator();
			JPH::Trace = JoltTrace;
			JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = JoltAssertFailed;)
			JPH::Factory::sInstance = new JPH::Factory();
			JPH::RegisterTypes();
		}

		void ReleaseJolt()
		{
			std::lock_guard lock(g_JoltMutex);
			if (--g_JoltReferences != 0)
				return;

			JPH::UnregisterTypes();
			delete JPH::Factory::sInstance;
			JPH::Factory::sInstance = nullptr;
		}

		glm::quat RotationGet(const glm::mat4& matrix)
		{
			return TransformDecomposeGet(matrix).Rotation;
		}

		glm::vec3 ScaleGet(const glm::mat4& matrix)
		{
			const glm::vec3 scale = TransformDecomposeGet(matrix).Scale;
			return {
				(std::max)(std::abs(scale.x), 0.0001f),
				(std::max)(std::abs(scale.y), 0.0001f),
				(std::max)(std::abs(scale.z), 0.0001f)
			};
		}

		JPH::ShapeRefC ShapeScale(const JPH::ShapeRefC& shape, const glm::vec3& scale)
		{
			if (!shape)
				return shape;
			if (std::abs(scale.x - 1.0f) < 0.0001f &&
				std::abs(scale.y - 1.0f) < 0.0001f &&
				std::abs(scale.z - 1.0f) < 0.0001f)
			{
				return shape;
			}
			const JPH::Shape::ShapeResult result = shape->ScaleShape(JPH::Vec3(scale.x, scale.y, scale.z));
			if (result.IsValid())
				return result.Get();
			RUNE_WARN("Failed to scale physics shape; using unscaled shape");
			return shape;
		}

		glm::vec3 EulerDegreesGet(const glm::quat& rotation)
		{
			return TransformRotationDegreesGet(rotation);
		}

		JPH::Quat QuatFromEulerDegrees(const glm::vec3& euler)
		{
			const glm::quat rotation = glm::quat_cast(TransformRotationMatrixGet(euler));
			return JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w);
		}

		JPH::ShapeRefC ShapeCreate(const ColliderData& collider)
		{
			switch (collider.Shape)
			{
			case ColliderType::Sphere:
				return new JPH::SphereShape((std::max)(0.01f, collider.Radius));
			case ColliderType::Capsule:
			{
				const float radius = (std::max)(0.01f, collider.Radius);
				const float halfHeight = (std::max)(radius + 0.01f, collider.Height * 0.5f);
				return new JPH::CapsuleShape((std::max)(0.01f, halfHeight - radius), radius);
			}
			case ColliderType::ConvexHull:
			{
				if (collider.HullPoints.size() >= 4)
				{
					JPH::Array<JPH::Vec3> points;
					points.reserve(collider.HullPoints.size());
					for (const glm::vec3& point : collider.HullPoints)
						points.push_back(JPH::Vec3(point.x, point.y, point.z));
					JPH::ConvexHullShapeSettings settings(points, 0.02f);
					const JPH::Shape::ShapeResult result = settings.Create();
					if (result.IsValid())
						return result.Get();
					RUNE_WARN("Convex hull collider '{}' is degenerate; using its bounding box", collider.Name);
				}
				// Fallback: use generated hull bounds or authored shape size as a box.
				glm::vec3 extent = collider.ShapeSize;
				if (collider.HullPoints.size() >= 2)
				{
					glm::vec3 boundsMin = collider.HullPoints.front();
					glm::vec3 boundsMax = collider.HullPoints.front();
					for (const glm::vec3& point : collider.HullPoints)
					{
						boundsMin = glm::min(boundsMin, point);
						boundsMax = glm::max(boundsMax, point);
					}
					extent = boundsMax - boundsMin;
					const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
					JPH::StaticCompoundShapeSettings fallback;
					fallback.AddShape(
						JPH::Vec3(center.x, center.y, center.z),
						JPH::Quat::sIdentity(),
						new JPH::BoxShape(JPH::Vec3(
							(std::max)(0.01f, extent.x * 0.5f),
							(std::max)(0.01f, extent.y * 0.5f),
							(std::max)(0.01f, extent.z * 0.5f))));
					const JPH::Shape::ShapeResult fallbackResult = fallback.Create();
					if (fallbackResult.IsValid())
						return fallbackResult.Get();
					return new JPH::BoxShape(JPH::Vec3(
						(std::max)(0.01f, extent.x * 0.5f),
						(std::max)(0.01f, extent.y * 0.5f),
						(std::max)(0.01f, extent.z * 0.5f)));
				}
				return new JPH::BoxShape(JPH::Vec3(
					(std::max)(0.01f, extent.x * 0.5f),
					(std::max)(0.01f, extent.y * 0.5f),
					(std::max)(0.01f, extent.z * 0.5f)));
			}
			case ColliderType::Box:
			default:
				return new JPH::BoxShape(JPH::Vec3(
					(std::max)(0.01f, collider.ShapeSize.x * 0.5f),
					(std::max)(0.01f, collider.ShapeSize.y * 0.5f),
					(std::max)(0.01f, collider.ShapeSize.z * 0.5f)));
			}
		}

		float ShapeVolumeGet(const ColliderData& collider)
		{
			constexpr float pi = 3.14159265358979323846f;
			switch (collider.Shape)
			{
			case ColliderType::Sphere:
			{
				const float radius = (std::max)(0.01f, collider.Radius);
				return (4.0f / 3.0f) * pi * radius * radius * radius;
			}
			case ColliderType::Capsule:
			{
				const float radius = (std::max)(0.01f, collider.Radius);
				const float height = (std::max)(2.0f * radius, collider.Height);
				const float cylinderHeight = (std::max)(0.0f, height - 2.0f * radius);
				return pi * radius * radius * cylinderHeight + (4.0f / 3.0f) * pi * radius * radius * radius;
			}
			case ColliderType::ConvexHull:
			{
				if (collider.HullPoints.size() >= 2)
				{
					glm::vec3 boundsMin = collider.HullPoints.front();
					glm::vec3 boundsMax = collider.HullPoints.front();
					for (const glm::vec3& point : collider.HullPoints)
					{
						boundsMin = glm::min(boundsMin, point);
						boundsMax = glm::max(boundsMax, point);
					}
					const glm::vec3 extent = glm::max(boundsMax - boundsMin, glm::vec3(0.01f));
					// AABB volume is a stable mass-distribution approximation for irregular hulls.
					return extent.x * extent.y * extent.z * 0.75f;
				}
				return (std::max)(0.01f, collider.ShapeSize.x) *
					(std::max)(0.01f, collider.ShapeSize.y) *
					(std::max)(0.01f, collider.ShapeSize.z);
			}
			case ColliderType::Box:
			default:
				return (std::max)(0.01f, collider.ShapeSize.x) *
					(std::max)(0.01f, collider.ShapeSize.y) *
					(std::max)(0.01f, collider.ShapeSize.z);
			}
		}

		struct BoneKey
		{
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = -1;
			int BoneIndex = -1;

			bool operator==(const BoneKey& other) const = default;
		};

		struct BoneKeyHash
		{
			std::size_t operator()(const BoneKey& key) const
			{
				std::size_t hash = static_cast<std::size_t>(key.Entity) * 1099511628211ull;
				hash ^= static_cast<std::size_t>(key.SkeletonSlot + 0x9e3779b9);
				hash ^= static_cast<std::size_t>(key.BoneIndex + 0x85ebca6b) * 0xc2b2ae35ull;
				return hash;
			}
		};

		struct BoneBodyRecord
		{
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = -1;
			int BoneIndex = -1;
			JPH::BodyID Body;
			bool Dynamic = false;
			bool DriveToAnimation = false;
			float DriveStrength = 0.0f;
			float DriveDamping = 0.0f;
			float MaxDriveForce = 0.0f;
			float Mass = 1.0f;
			JPH::ShapeRefC BaseShape;
			glm::vec3 AppliedScale{ 1.0f };
		};

		struct SensorBodyRecord
		{
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = -1;
			int BoneIndex = -1;
			JPH::BodyID Body;
			glm::mat4 LocalTransform{ 1.0f };
			JPH::ShapeRefC BaseShape;
			glm::vec3 AppliedScale{ 1.0f };
		};

		struct CollisionEntry
		{
			EntityId Entity = InvalidEntityId;
			std::uint32_t Layer = 0;
			std::uint32_t Mask = 0xFFFFFFFFu;
		};

		struct ContactBodyInfo
		{
			EntityId Entity = InvalidEntityId;
			int SkeletonSlot = -1;
			int BoneIndex = -1;
			bool Sensor = false;
			std::uint32_t CollisionLayer = 0;
			std::uint32_t CollisionMask = 0xFFFFFFFFu;
		};

		struct PhysicsCallbacks
		{
			std::unordered_map<std::uint32_t, CollisionEntry> Entries;
			std::unordered_set<std::uint64_t> ConnectedPairs;
			std::unordered_map<std::uint32_t, ContactBodyInfo> BodiesByBodyId;
			std::unordered_map<std::uint32_t, ContactBodyInfo> BodiesByGroupId;
			std::mutex ContactMutex;
			std::vector<PhysicsContactEvent> Contacts;
		};

		struct MaskedGroupFilter final : JPH::GroupFilter
		{
			PhysicsCallbacks* Callbacks = nullptr;

			bool CanCollide(const JPH::CollisionGroup& group1, const JPH::CollisionGroup& group2) const override
			{
				if (!Callbacks)
					return true;
				const std::uint32_t id1 = group1.GetGroupID();
				const std::uint32_t id2 = group2.GetGroupID();
				if (id1 == JPH::CollisionGroup::cInvalidGroup || id2 == JPH::CollisionGroup::cInvalidGroup)
					return true;
				if (id1 == id2)
					return false;
				const auto it1 = Callbacks->Entries.find(id1);
				const auto it2 = Callbacks->Entries.find(id2);
				if (it1 == Callbacks->Entries.end() || it2 == Callbacks->Entries.end())
					return true;
				if (it1->second.Entity == it2->second.Entity)
				{
					const std::uint64_t a = (std::min)(id1, id2);
					const std::uint64_t b = (std::max)(id1, id2);
					return Callbacks->ConnectedPairs.contains((a << 32) | b);
				}
				const std::uint32_t layer1 = (std::min)(it1->second.Layer, 31u);
				const std::uint32_t layer2 = (std::min)(it2->second.Layer, 31u);
				return ((it1->second.Mask >> layer2) & 1u) != 0u &&
					((it2->second.Mask >> layer1) & 1u) != 0u;
			}
		};

		struct ContactListenerImpl final : JPH::ContactListener
		{
			PhysicsCallbacks* Callbacks = nullptr;

			void RecordContact(const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings)
			{
				if (!Callbacks)
					return;
				const auto it1 = Callbacks->BodiesByBodyId.find(body1.GetID().GetIndexAndSequenceNumber());
				const auto it2 = Callbacks->BodiesByBodyId.find(body2.GetID().GetIndexAndSequenceNumber());
				if (it1 == Callbacks->BodiesByBodyId.end() || it2 == Callbacks->BodiesByBodyId.end())
					return;
				PhysicsContactEvent event;
				event.EntityA = it1->second.Entity;
				event.EntityB = it2->second.Entity;
				event.SkeletonSlotA = it1->second.SkeletonSlot;
				event.BoneA = it1->second.BoneIndex;
				event.SkeletonSlotB = it2->second.SkeletonSlot;
				event.BoneB = it2->second.BoneIndex;
				event.Sensor = settings.mIsSensor || it1->second.Sensor || it2->second.Sensor;
				if (manifold.mRelativeContactPointsOn1.size() > 0)
				{
					const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
					event.Point = glm::vec3(point.GetX(), point.GetY(), point.GetZ());
				}
				else
				{
					event.Point = glm::vec3(manifold.mBaseOffset.GetX(), manifold.mBaseOffset.GetY(), manifold.mBaseOffset.GetZ());
				}
				event.Normal = glm::vec3(manifold.mWorldSpaceNormal.GetX(),
					manifold.mWorldSpaceNormal.GetY(), manifold.mWorldSpaceNormal.GetZ());
				if (!event.Sensor)
				{
					const JPH::Vec3 relativeVelocity = body1.GetLinearVelocity() - body2.GetLinearVelocity();
					const float normalSpeed = std::abs(relativeVelocity.Dot(manifold.mWorldSpaceNormal));
					const float inverseMass1 = body1.GetMotionType() == JPH::EMotionType::Dynamic
						? body1.GetMotionPropertiesUnchecked()->GetInverseMassUnchecked() : 0.0f;
					const float inverseMass2 = body2.GetMotionType() == JPH::EMotionType::Dynamic
						? body2.GetMotionPropertiesUnchecked()->GetInverseMassUnchecked() : 0.0f;
					const float effectiveMass = inverseMass1 + inverseMass2 > 0.000001f
						? 1.0f / (inverseMass1 + inverseMass2) : 0.0f;
					event.Impulse = normalSpeed * effectiveMass;
				}
				std::lock_guard lock(Callbacks->ContactMutex);
				Callbacks->Contacts.push_back(event);
			}

			void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override
			{
				RecordContact(body1, body2, manifold, settings);
			}

			void OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override
			{
				RecordContact(body1, body2, manifold, settings);
			}
		};

		struct ObjectLayerPairFilterImpl final : JPH::ObjectLayerPairFilter
		{
			bool ShouldCollide(JPH::ObjectLayer object1, JPH::ObjectLayer object2) const override
			{
				if (object1 == 2 || object2 == 2)
					return false;
				return object1 != 0 || object2 != 0;
			}
		};

		struct BroadPhaseLayerInterfaceImpl final : JPH::BroadPhaseLayerInterface
		{
			BroadPhaseLayerInterfaceImpl()
			{
				mObjectToBroadPhase[0] = JPH::BroadPhaseLayer(0);
				mObjectToBroadPhase[1] = JPH::BroadPhaseLayer(1);
			}

			JPH::uint GetNumBroadPhaseLayers() const override { return 2; }

			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
			{
				return mObjectToBroadPhase[layer == 0 ? 0 : 1];
			}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
			{
				return static_cast<JPH::BroadPhaseLayer::Type>(layer) == 0 ? "NON_MOVING" : "MOVING";
			}
#endif

			JPH::BroadPhaseLayer mObjectToBroadPhase[2];
		};

		struct ObjectVsBroadPhaseLayerFilterImpl final : JPH::ObjectVsBroadPhaseLayerFilter
		{
			bool ShouldCollide(JPH::ObjectLayer objectLayer, JPH::BroadPhaseLayer broadPhaseLayer) const override
			{
				if (objectLayer == 2)
					return false;
				return objectLayer != 0 || static_cast<JPH::BroadPhaseLayer::Type>(broadPhaseLayer) != 0;
			}
		};

	}

	struct PhysicsWorld::Impl
	{
		struct KinematicTarget
		{
			JPH::BodyID Body;
			JPH::RVec3 StartPosition;
			JPH::Quat StartRotation;
			JPH::RVec3 Position;
			JPH::Quat Rotation;
		};

		struct CharacterEntry
		{
			std::unique_ptr<JPH::CharacterVirtual> Character;
			CharacterSettings Settings;
			CharacterState State;
		};
		std::unordered_map<EntityId, CharacterEntry> Characters;

		BroadPhaseLayerInterfaceImpl BroadPhaseLayerInterface;
		ObjectVsBroadPhaseLayerFilterImpl ObjectVsBroadPhaseLayerFilter;
		ObjectLayerPairFilterImpl ObjectLayerPairFilter;
		PhysicsCallbacks Callbacks;
		JPH::Ref<MaskedGroupFilter> GroupFilter;
		ContactListenerImpl ContactListener;
		std::vector<JPH::Ref<JPH::GroupFilterTable>> GroupFilters;
		JPH::PhysicsSystem PhysicsSystem;
		std::unique_ptr<JPH::TempAllocatorImpl> TempAllocator;
		std::unique_ptr<JPH::JobSystemThreadPool> JobSystem;
		std::unordered_map<EntityId, JPH::BodyID> EntityBodies;
		std::unordered_map<EntityId, glm::vec3> EntityScales;
		std::unordered_map<BoneKey, JPH::BodyID, BoneKeyHash> BoneBodies;
		std::unordered_map<BoneKey, glm::vec3, BoneKeyHash> BoneScales;
		std::vector<BoneBodyRecord> BoneBodyList;
		std::vector<SensorBodyRecord> SensorBodyList;
		std::vector<KinematicTarget> KinematicTargets;
		std::vector<JPH::Constraint*> Constraints;
		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		float FixedTimestep = 1.0f / 60.0f;
		int MaxSubSteps = 4;
		float Accumulator = 0.0f;
		std::uint32_t NextGroupId = 1;
		bool Initialized = false;
	};

	PhysicsWorld::PhysicsWorld() = default;

	PhysicsWorld::~PhysicsWorld()
	{
		Shutdown();
	}

	bool PhysicsWorld::Initialize()
	{
		if (m_Impl && m_Impl->Initialized)
			return true;

		AcquireJolt();

		auto impl = std::make_unique<Impl>();
		impl->TempAllocator = std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);
		const unsigned int workerCount = (std::max)(1u, std::thread::hardware_concurrency() - 1u);
		impl->JobSystem = std::make_unique<JPH::JobSystemThreadPool>(
			JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, static_cast<int>(workerCount));

		impl->GroupFilter = new MaskedGroupFilter();
		impl->GroupFilter->Callbacks = &impl->Callbacks;
		impl->ContactListener.Callbacks = &impl->Callbacks;
		impl->PhysicsSystem.Init(1024, 0, 1024, 1024,
			impl->BroadPhaseLayerInterface,
			impl->ObjectVsBroadPhaseLayerFilter,
			impl->ObjectLayerPairFilter);
		impl->PhysicsSystem.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
		impl->PhysicsSystem.SetContactListener(&impl->ContactListener);
		impl->Initialized = true;

		m_Impl = std::move(impl);
		RUNE_INFO("Jolt Physics initialized");
		return true;
	}

	void PhysicsWorld::Shutdown()
	{
		if (!m_Impl)
			return;

		ClearBodies();
		m_Impl.reset();
		RUNE_INFO("Jolt Physics shut down");
		ReleaseJolt();
	}

	void PhysicsWorld::ClearBodies()
	{
		if (!m_Impl)
			return;

		auto& system = m_Impl->PhysicsSystem;
		for (JPH::Constraint* constraint : m_Impl->Constraints)
		{
			if (constraint)
				system.RemoveConstraint(constraint);
		}
		m_Impl->Constraints.clear();

		auto& interface = system.GetBodyInterface();
		auto destroy = [&](const JPH::BodyID& bodyId) {
			if (bodyId.IsInvalid())
				return;
			if (interface.IsAdded(bodyId))
				interface.RemoveBody(bodyId);
			interface.DestroyBody(bodyId);
		};
		for (const auto& [entity, bodyId] : m_Impl->EntityBodies)
			destroy(bodyId);
		m_Impl->EntityBodies.clear();
		m_Impl->EntityScales.clear();

		for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
			destroy(record.Body);
		for (const SensorBodyRecord& record : m_Impl->SensorBodyList)
			destroy(record.Body);
		m_Impl->BoneBodies.clear();
		m_Impl->BoneScales.clear();
		m_Impl->BoneBodyList.clear();
		m_Impl->SensorBodyList.clear();
		m_Impl->GroupFilters.clear();
		m_Impl->Callbacks.Entries.clear();
		m_Impl->Callbacks.ConnectedPairs.clear();
		m_Impl->Callbacks.BodiesByBodyId.clear();
		m_Impl->Callbacks.BodiesByGroupId.clear();
		{
			std::lock_guard lock(m_Impl->Callbacks.ContactMutex);
			m_Impl->Callbacks.Contacts.clear();
		}
		m_Impl->NextGroupId = 1;
		m_Impl->KinematicTargets.clear();
		m_Impl->Accumulator = 0.0f;
		m_Impl->Characters.clear();
	}

	bool PhysicsWorld::IsInitialized() const
	{
		return m_Impl && m_Impl->Initialized;
	}

	std::size_t PhysicsWorld::BodyCountGet() const
	{
		if (!m_Impl)
			return 0;
		return m_Impl->EntityBodies.size() + m_Impl->BoneBodies.size();
	}

	glm::vec3 PhysicsWorld::GravityGet() const
	{
		return m_Impl ? m_Impl->Gravity : glm::vec3(0.0f, -9.81f, 0.0f);
	}

	void PhysicsWorld::GravitySet(const glm::vec3& gravity)
	{
		if (!IsInitialized())
			return;
		m_Impl->Gravity = gravity;
		m_Impl->PhysicsSystem.SetGravity(JPH::Vec3(gravity.x, gravity.y, gravity.z));
	}

	float PhysicsWorld::FixedTimestepGet() const
	{
		return m_Impl ? m_Impl->FixedTimestep : 1.0f / 60.0f;
	}

	void PhysicsWorld::FixedTimestepSet(float seconds)
	{
		if (!m_Impl)
			return;
		m_Impl->FixedTimestep = glm::clamp(seconds, 1.0f / 240.0f, 0.1f);
	}

	int PhysicsWorld::MaxSubStepsGet() const
	{
		return m_Impl ? m_Impl->MaxSubSteps : 4;
	}

	void PhysicsWorld::MaxSubStepsSet(int steps)
	{
		if (!m_Impl)
			return;
		m_Impl->MaxSubSteps = glm::clamp(steps, 1, 16);
	}

	void PhysicsWorld::AccumulatorReset()
	{
		if (m_Impl)
			m_Impl->Accumulator = 0.0f;
	}

	void PhysicsWorld::Rebuild(const Scene& scene)
	{
		if (!IsInitialized())
			return;

		ClearBodies();
		const Registry& registry = scene.RegistryGet();
		const AssetRegistry& assets = Application::Get().AssetRegistryGet();
		auto& interface = m_Impl->PhysicsSystem.GetBodyInterface();
		ColliderPoseCache poseCache;

		// Constraints reference bones and entity bodies directly. A bone body is
		// created for every bone that has a bone collider, is referenced by an
		// enabled constraint, or is driven by an enabled physics solver.
		std::unordered_set<BoneKey, BoneKeyHash> referencedBones;
		std::unordered_set<EntityId> referencedBoneEntities;
		std::unordered_set<EntityId> referencedEntities;
		registry.EachEntity([&](EntityId entity) {
			const auto* ownerBody = registry.TryGet<RigidBodyComponent>(entity);
			if (!ownerBody || !ownerBody->Enabled)
				return;
			for (const PhysicsConstraint& constraint : ownerBody->Constraints)
			{
				if (!constraint.Enabled)
					continue;
				if (constraint.BodyA.IsBone())
				{
					referencedBones.insert(BoneKey{ constraint.BodyA.Entity, constraint.BodyA.SkeletonSlot, constraint.BodyA.BoneIndex });
					referencedBoneEntities.insert(constraint.BodyA.Entity);
				}
				else if (constraint.BodyA.IsValid())
					referencedEntities.insert(constraint.BodyA.Entity);
				if (constraint.BodyB.IsBone())
				{
					referencedBones.insert(BoneKey{ constraint.BodyB.Entity, constraint.BodyB.SkeletonSlot, constraint.BodyB.BoneIndex });
					referencedBoneEntities.insert(constraint.BodyB.Entity);
				}
				else if (constraint.BodyB.IsValid())
					referencedEntities.insert(constraint.BodyB.Entity);
			}
		});

		registry.EachEntity([&](EntityId entity) {
			const RigidBodyComponent* storedBody = registry.TryGet<RigidBodyComponent>(entity);
			RigidBodyComponent defaultBody;
			const bool hasStoredBody = storedBody != nullptr;
			const RigidBodyComponent* body = storedBody;
			if (body)
			{
				if (!body->Enabled)
					return;
			}
			else
			{
				// Cross-entity constraints may target a skeleton bone (including a
				// control bone) on an entity without its own RigidBodyComponent.
				// Give that bone a kinematic body using default settings.
				if (!referencedBoneEntities.contains(entity))
					return;
				body = &defaultBody;
			}

			const bool hasEnabledSolver = hasStoredBody && PhysicsEntityHasEnabledSolver(*body);
			const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
			const TransformDecomposition entityTransform = TransformDecomposeGet(entityWorld);
			const glm::vec3 position(entityTransform.Position);
			const glm::quat rotation = entityTransform.Rotation;
			const glm::vec3 entityScale = ScaleGet(entityWorld);

			std::unordered_map<BoneKey, std::vector<int>, BoneKeyHash> collidersByBone;
			for (int colliderIndex = 0; colliderIndex < static_cast<int>(body->Colliders.size()); ++colliderIndex)
			{
				const ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
				if (!collider.Enabled || collider.Target != ColliderTarget::Bone ||
					collider.SkeletonSlot < 0 || collider.BoneIndex < 0)
					continue;
				collidersByBone[BoneKey{ entity, collider.SkeletonSlot, collider.BoneIndex }].push_back(colliderIndex);
			}

			std::unordered_map<BoneKey, const PhysicsSolver*, BoneKeyHash> dynamicBones;
			if (hasEnabledSolver)
			{
				if (const auto* mesh = registry.TryGet<MeshComponent>(entity))
				{
					if (const ModelAsset* model = assets.ModelTryGet(mesh->Model))
					{
						for (const PhysicsSolver& solver : body->Solvers)
						{
							if (!solver.Enabled || solver.SkeletonSlot < 0 ||
								solver.SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
								continue;
							const SkeletonAsset* skeleton = assets.SkeletonTryGet(
								model->skeletonIds[static_cast<std::size_t>(solver.SkeletonSlot)]);
							if (!skeleton)
								continue;
							std::vector<int> solverBones;
							PhysicsSolverBoneIndicesGet(*skeleton, solver, solver.SkeletonSlot, solverBones);
							for (const int boneIndex : solverBones)
							{
								const BoneKey key{ entity, solver.SkeletonSlot, boneIndex };
								dynamicBones.try_emplace(key, &solver);
							}
						}
					}
				}
			}

			const bool suppressEntityBody = !dynamicBones.empty() && !referencedEntities.contains(entity);

			struct BoneBuild
			{
				int SkeletonSlot = -1;
				int BoneIndex = -1;
				std::vector<int> Colliders;
				double Volume = 0.0;
				const PhysicsSolver* Solver = nullptr;
				glm::mat4 World{ 1.0f };
				glm::vec3 Scale{ 1.0f };
			};
			std::vector<BoneBuild> boneBuilds;
			if (const auto* mesh = registry.TryGet<MeshComponent>(entity))
			{
				if (const ModelAsset* model = assets.ModelTryGet(mesh->Model))
				{
					for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
					{
						const SkeletonAsset* skeleton = assets.SkeletonTryGet(
							model->skeletonIds[static_cast<std::size_t>(slot)]);
						if (!skeleton)
							continue;
						for (int boneIndex = 0; boneIndex < static_cast<int>(skeleton->joints.size()); ++boneIndex)
						{
							const BoneKey key{ entity, slot, boneIndex };
							const auto colliderIt = collidersByBone.find(key);
							const auto dynamicIt = dynamicBones.find(key);
							const bool hasColliders = colliderIt != collidersByBone.end() && !colliderIt->second.empty();
							const bool isDynamic = dynamicIt != dynamicBones.end();
							if (!hasColliders && !referencedBones.contains(key) && !isDynamic)
								continue;

							BoneBuild build;
							build.SkeletonSlot = slot;
							build.BoneIndex = boneIndex;
							build.Solver = isDynamic ? dynamicIt->second : nullptr;
							if (hasColliders)
							{
								build.Colliders = colliderIt->second;
								for (const int colliderIndex : build.Colliders)
								{
									const ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
									if (!collider.Enabled || collider.IsSensor)
										continue;
									build.Volume += ShapeVolumeGet(collider);
								}
							}
							boneBuilds.push_back(std::move(build));
						}
					}
				}
			}

			for (BoneBuild& build : boneBuilds)
			{
				build.World = PhysicsBoneWorldTransformGet(
					scene, assets, entity, build.SkeletonSlot, build.BoneIndex, &poseCache);
				build.Scale = ScaleGet(build.World);
				// Shape and collider offsets are authored in unscaled bone-local space.
				build.Volume *= static_cast<double>(build.Scale.x) *
					static_cast<double>(build.Scale.y) * static_cast<double>(build.Scale.z);
			}

			// One shared masked group filter covers collision layers/masks, same-entity
			// suppression and CollideConnected overrides.
			auto configureCollisionGroup = [&](JPH::BodyCreationSettings& settings, EntityId owner,
				int slot, int bone, bool sensor, std::uint32_t collisionLayer,
				std::uint32_t collisionMask, std::uint32_t& outGroupId) {
				outGroupId = m_Impl->NextGroupId++;
				settings.mCollisionGroup.SetGroupFilter(m_Impl->GroupFilter.GetPtr());
				settings.mCollisionGroup.SetGroupID(outGroupId);
				settings.mCollisionGroup.SetSubGroupID(0);
				const std::uint32_t layer = (std::min)(collisionLayer, 31u);
				const CollisionEntry entry{ owner, layer, collisionMask };
				m_Impl->Callbacks.Entries.emplace(outGroupId, entry);
				m_Impl->Callbacks.BodiesByGroupId.emplace(outGroupId,
					ContactBodyInfo{ owner, slot, bone, sensor });
			};
			auto trackCreatedBody = [&](const JPH::BodyID& bodyId, std::uint32_t groupId) {
				if (bodyId.IsInvalid())
					return;
				const auto info = m_Impl->Callbacks.BodiesByGroupId.find(groupId);
				if (info != m_Impl->Callbacks.BodiesByGroupId.end())
				{
					ContactBodyInfo stamp = info->second;
					if (const auto entryIt = m_Impl->Callbacks.Entries.find(groupId);
						entryIt != m_Impl->Callbacks.Entries.end())
					{
						stamp.CollisionLayer = entryIt->second.Layer;
						stamp.CollisionMask = entryIt->second.Mask;
					}
					m_Impl->Callbacks.BodiesByBodyId[bodyId.GetIndexAndSequenceNumber()] = stamp;
				}
			};
			auto createSensorBody = [&](const ColliderData& collider, const glm::mat4& frameWorld,
				const glm::vec3& frameScale, int slot, int bone) {
				JPH::ShapeRefC sensorShape = ShapeCreate(collider);
				if (!sensorShape)
					return;
				sensorShape = ShapeScale(sensorShape, frameScale);
				const glm::mat4 local = PhysicsColliderLocalTransformGet(collider);
				const glm::mat4 world = frameWorld * local;
				const TransformDecomposition decomposition = TransformDecomposeGet(world);
				JPH::BodyCreationSettings settings(
					sensorShape.GetPtr(),
					JPH::RVec3(decomposition.Position.x, decomposition.Position.y, decomposition.Position.z),
					JPH::Quat(decomposition.Rotation.x, decomposition.Rotation.y, decomposition.Rotation.z, decomposition.Rotation.w),
					JPH::EMotionType::Kinematic, 1);
				settings.mIsSensor = true;
				settings.mFriction = body->Friction;
				settings.mRestitution = body->Restitution;
				settings.mGravityFactor = 0.0f;
				settings.mLinearDamping = 0.0f;
				settings.mAngularDamping = 0.0f;
				std::uint32_t groupId = 0;
				configureCollisionGroup(settings, entity, slot, bone, true,
					collider.CollisionLayer, collider.CollisionMask, groupId);
				const JPH::BodyID bodyId = interface.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
				if (bodyId.IsInvalid())
					return;
				trackCreatedBody(bodyId, groupId);
				m_Impl->SensorBodyList.push_back({
					entity, slot, bone, bodyId, local, sensorShape, frameScale });
			};

			JPH::StaticCompoundShapeSettings compound;
			int entityColliderCount = 0;
			for (const ColliderData& collider : body->Colliders)
			{
				if (!collider.Enabled || collider.Target != ColliderTarget::Entity)
					continue;
				if (collider.IsSensor)
				{
					createSensorBody(collider, entityWorld, entityScale, -1, -1);
					continue;
				}
				JPH::ShapeRefC child = ShapeCreate(collider);
				compound.AddShape(
					JPH::Vec3(collider.LocalPosition.x, collider.LocalPosition.y, collider.LocalPosition.z),
					QuatFromEulerDegrees(collider.LocalRotation),
					child.GetPtr());
				++entityColliderCount;
			}

			if (!suppressEntityBody && hasStoredBody)
			{
				JPH::ShapeRefC shape;
				JPH::Shape::ShapeResult shapeResult;
				if (entityColliderCount > 0)
				{
					shapeResult = compound.Create();
					if (shapeResult.IsValid())
						shape = shapeResult.Get();
					else
						RUNE_WARN("Failed to create compound collider shape for entity {}", entity);
				}
				else
				{
					// Colliderless entities still need a body so constraints can
					// attach to them. EmptyShape provides a collisionless frame.
					shape = new JPH::EmptyShape();
				}

				if (shape)
				{
					if (entityColliderCount > 0)
						shape = ShapeScale(shape, entityScale);
					const bool dynamic = body->Motion == RigidBodyType::Dynamic;
					const bool kinematic = body->Motion == RigidBodyType::Kinematic;
					const JPH::EMotionType motion = dynamic ? JPH::EMotionType::Dynamic
						: kinematic ? JPH::EMotionType::Kinematic
						: JPH::EMotionType::Static;
					const JPH::ObjectLayer layer = body->Motion == RigidBodyType::Static ? 0 : 1;
					JPH::BodyCreationSettings settings(
						shape.GetPtr(),
						JPH::RVec3(position.x, position.y, position.z),
						JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w),
						motion,
						layer);
					settings.mFriction = body->Friction;
					settings.mRestitution = body->Restitution;
					settings.mGravityFactor = body->GravityScale;
					settings.mUserData = entity;
					std::uint32_t groupId = 0;
					configureCollisionGroup(settings, entity, -1, -1, false,
						body->CollisionLayer, body->CollisionMask, groupId);
					if (dynamic)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
						settings.mMassPropertiesOverride.mMass = (std::max)(0.001f, body->Mass);
					}
					const JPH::BodyID bodyId = interface.CreateAndAddBody(settings,
						motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
					if (!bodyId.IsInvalid())
					{
						m_Impl->EntityBodies.emplace(entity, bodyId);
						m_Impl->EntityScales.emplace(entity, entityScale);
						trackCreatedBody(bodyId, groupId);
					}
				}
			}

			// One Jolt body per bone, at the bone pivot. Bone colliders on that
			// bone become compound child shapes in bone-local space. Bones covered
			// by an enabled solver simulate dynamically and drive the skeleton;
			// other bones remain kinematic and follow animation/IK.
			double totalDynamicVolume = 0.0;
			std::size_t dynamicBoneCount = 0;
			for (const BoneBuild& build : boneBuilds)
			{
				if (build.Solver)
				{
					totalDynamicVolume += build.Volume;
					++dynamicBoneCount;
				}
			}
			const auto overrideFind = [&](const PhysicsSolver* solver, int slot, int bone) -> const PhysicsBoneOverride* {
				if (!solver)
					return nullptr;
				for (const PhysicsBoneOverride& entry : solver->BoneOverrides)
				{
					if (entry.SkeletonSlot == slot && entry.BoneIndex == bone)
						return &entry;
				}
				return nullptr;
			};

			for (std::size_t buildIndex = 0; buildIndex < boneBuilds.size(); ++buildIndex)
			{
				const BoneBuild& build = boneBuilds[buildIndex];
				const bool isDynamic = build.Solver != nullptr;
				const PhysicsBoneOverride* overrideValue = overrideFind(build.Solver, build.SkeletonSlot, build.BoneIndex);
				const bool collisionEnabled = !overrideValue || overrideValue->CollisionEnabled;
				const std::uint32_t boneLayer = overrideValue && overrideValue->CollisionLayer != 0xFFFFFFFFu
					? overrideValue->CollisionLayer : body->CollisionLayer;
				const std::uint32_t boneMask = overrideValue ? overrideValue->CollisionMask : body->CollisionMask;

				int solidColliderCount = 0;
				for (const int colliderIndex : build.Colliders)
				{
					const ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
					if (!collider.Enabled)
						continue;
					if (collider.IsSensor)
					{
						createSensorBody(collider, build.World, build.Scale, build.SkeletonSlot, build.BoneIndex);
						continue;
					}
					++solidColliderCount;
				}

				JPH::ShapeRefC shape;
				if (solidColliderCount == 0)
				{
					shape = new JPH::EmptyShape();
				}
				else
				{
					JPH::StaticCompoundShapeSettings boneCompound;
					for (const int colliderIndex : build.Colliders)
					{
						const ColliderData& collider = body->Colliders[static_cast<std::size_t>(colliderIndex)];
						if (!collider.Enabled || collider.IsSensor)
							continue;
						JPH::ShapeRefC child = ShapeCreate(collider);
						boneCompound.AddShape(
							JPH::Vec3(collider.LocalPosition.x, collider.LocalPosition.y, collider.LocalPosition.z),
							QuatFromEulerDegrees(collider.LocalRotation),
							child.GetPtr());
					}
					const JPH::Shape::ShapeResult shapeResult = boneCompound.Create();
					if (!shapeResult.IsValid())
					{
						RUNE_WARN("Failed to create compound bone shape for entity {} bone {}",
							entity, build.BoneIndex);
						continue;
					}
					shape = shapeResult.Get();
				}
				const JPH::ShapeRefC baseShape = shape;
				if (solidColliderCount > 0)
					shape = ShapeScale(baseShape, build.Scale);

				const TransformDecomposition boneTransform = TransformDecomposeGet(build.World);
				const glm::vec3 bonePosition = boneTransform.Position;
				const glm::quat boneRotation = boneTransform.Rotation;
				JPH::BodyCreationSettings settings(
					shape.GetPtr(),
					JPH::RVec3(bonePosition.x, bonePosition.y, bonePosition.z),
					JPH::Quat(boneRotation.x, boneRotation.y, boneRotation.z, boneRotation.w),
					isDynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic,
					collisionEnabled ? 1 : 2);
				settings.mFriction = body->Friction;
				settings.mRestitution = body->Restitution;
				const float solverGravity = build.Solver ? build.Solver->GravityScale : 1.0f;
				const float overrideGravity = overrideValue ? overrideValue->GravityScale : 1.0f;
				settings.mGravityFactor = isDynamic ? body->GravityScale * solverGravity * overrideGravity : 0.0f;
				settings.mUserData = entity;
				const float solverLinear = build.Solver ? build.Solver->LinearDamping : 0.05f;
				const float solverAngular = build.Solver ? build.Solver->AngularDamping : 0.05f;
				settings.mLinearDamping = isDynamic
					? (overrideValue && overrideValue->LinearDamping >= 0.0f ? overrideValue->LinearDamping : solverLinear) : 0.05f;
				settings.mAngularDamping = isDynamic
					? (overrideValue && overrideValue->AngularDamping >= 0.0f ? overrideValue->AngularDamping : solverAngular) : 0.05f;
				float mass = (std::max)(0.005f, body->Mass / static_cast<float>((std::max)(std::size_t{ 1 }, dynamicBoneCount)));
				if (isDynamic)
				{
					const float volumeMass = totalDynamicVolume > 0.0000001 && build.Volume > 0.0
						? static_cast<float>(body->Mass * (build.Volume / totalDynamicVolume))
						: body->Mass / static_cast<float>((std::max)(std::size_t{ 1 }, dynamicBoneCount));
					mass = (std::max)(0.005f, volumeMass) * (overrideValue ? (std::max)(0.01f, overrideValue->MassScale) : 1.0f);
					settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
					settings.mMassPropertiesOverride.mMass = mass;
				}
				std::uint32_t groupId = 0;
				configureCollisionGroup(settings, entity, build.SkeletonSlot, build.BoneIndex, false,
					boneLayer, boneMask, groupId);
				const JPH::BodyID bodyId = interface.CreateAndAddBody(settings, JPH::EActivation::Activate);
				if (!bodyId.IsInvalid())
				{
					const BoneKey key{ entity, build.SkeletonSlot, build.BoneIndex };
					m_Impl->BoneBodies.emplace(key, bodyId);
					m_Impl->BoneScales.emplace(key, build.Scale);
					trackCreatedBody(bodyId, groupId);
					const bool driveToAnimation = isDynamic && build.Solver &&
						build.Solver->Type == PhysicsSolverType::PhysicalAnimation;
					const float driveScale = overrideValue ? overrideValue->DriveStrengthScale : 1.0f;
					m_Impl->BoneBodyList.push_back({
						entity, build.SkeletonSlot, build.BoneIndex, bodyId, isDynamic,
						driveToAnimation,
						build.Solver ? build.Solver->DriveStrength * driveScale : 0.0f,
						build.Solver ? build.Solver->DriveDamping : 0.0f,
						build.Solver ? build.Solver->MaxDriveForce : 0.0f,
						mass, baseShape, build.Scale });
				}
			}
		});

		CreateConstraints(scene);

		// Bodies are removed and re-added on every rebuild without stepping the
		// simulation (editor mode), so Jolt's quadtree is otherwise never
		// maintained: removed nodes stay allocated until the tree is rebuilt and
		// individual AddBody calls form a degenerate chain that exhausts the node
		// pool ("QuadTree: Out of nodes!" abort). OptimizeBroadPhase discards the
		// old trees and rebuilds a balanced one from the current bodies.
		m_Impl->PhysicsSystem.OptimizeBroadPhase();

		const std::size_t dynamicBones = static_cast<std::size_t>(std::count_if(
			m_Impl->BoneBodyList.begin(), m_Impl->BoneBodyList.end(),
			[](const BoneBodyRecord& record) { return record.Dynamic; }));
		RUNE_DEBUG("Physics world rebuilt: {} bodies ({} entity, {} bone, {} dynamic), {} constraints",
			BodyCountGet(), m_Impl->EntityBodies.size(), m_Impl->BoneBodies.size(), dynamicBones,
			m_Impl->Constraints.size());
	}

	void PhysicsWorld::CreateConstraints(const Scene& scene)
	{
		const Registry& registry = scene.RegistryGet();
		const auto& lockInterface = m_Impl->PhysicsSystem.GetBodyLockInterfaceNoLock();

		auto bodyIdGet = [&](const PhysicsBodyRef& ref) -> JPH::BodyID {
			if (!ref.IsValid())
				return JPH::BodyID();
			if (ref.IsBone())
			{
				const auto it = m_Impl->BoneBodies.find(
					BoneKey{ ref.Entity, ref.SkeletonSlot, ref.BoneIndex });
				return it != m_Impl->BoneBodies.end() ? it->second : JPH::BodyID();
			}
			const auto it = m_Impl->EntityBodies.find(ref.Entity);
			return it != m_Impl->EntityBodies.end() ? it->second : JPH::BodyID();
		};
		auto bodyScaleGet = [&](const PhysicsBodyRef& ref) -> glm::vec3 {
			if (!ref.IsValid())
				return glm::vec3(1.0f);
			if (ref.IsBone())
			{
				const auto it = m_Impl->BoneScales.find(
					BoneKey{ ref.Entity, ref.SkeletonSlot, ref.BoneIndex });
				return it != m_Impl->BoneScales.end() ? it->second : glm::vec3(1.0f);
			}
			const auto it = m_Impl->EntityScales.find(ref.Entity);
			return it != m_Impl->EntityScales.end() ? it->second : glm::vec3(1.0f);
		};

		registry.EachEntity([&](EntityId owner) {
			const auto* body = registry.TryGet<RigidBodyComponent>(owner);
			if (!body || !body->Enabled)
				return;
			for (const PhysicsConstraint& constraint : body->Constraints)
			{
				if (!constraint.Enabled)
					continue;
				const JPH::BodyID idA = bodyIdGet(constraint.BodyA);
				const JPH::BodyID idB = bodyIdGet(constraint.BodyB);
				if (idA.IsInvalid() || idB.IsInvalid() || idA == idB)
					continue;
				JPH::Body* bodyA = lockInterface.TryGetBody(idA);
				JPH::Body* bodyB = lockInterface.TryGetBody(idB);
				if (!bodyA || !bodyB)
					continue;

				// Define anchors in the actual body frames that Jolt created. This
				// keeps bone-local anchors attached to the moving bone collider
				// instead of re-evaluating animation state during constraint setup.
				const JPH::Quat rotA = bodyA->GetRotation();
				const JPH::Quat rotB = bodyB->GetRotation();
				const JPH::RVec3 posA = bodyA->GetPosition();
				const JPH::RVec3 posB = bodyB->GetPosition();
				auto localAnchorToWorld = [](const JPH::RVec3& origin, const JPH::Quat& rotation,
					const glm::vec3& local, const glm::vec3& scale) {
					const JPH::Vec3 scaled(local.x * scale.x, local.y * scale.y, local.z * scale.z);
					const JPH::Vec3 offset = rotation * scaled;
					return JPH::RVec3(origin.GetX() + offset.GetX(), origin.GetY() + offset.GetY(), origin.GetZ() + offset.GetZ());
				};
				const glm::vec3 scaleA = bodyScaleGet(constraint.BodyA);
				const glm::vec3 scaleB = bodyScaleGet(constraint.BodyB);
				const JPH::RVec3 anchorA = localAnchorToWorld(posA, rotA, constraint.LocalAnchorA, scaleA);
				const JPH::RVec3 anchorB = localAnchorToWorld(posB, rotB, constraint.LocalAnchorB, scaleB);

				JPH::Vec3 axis = rotA * JPH::Vec3(
					constraint.Axis.x * scaleA.x,
					constraint.Axis.y * scaleA.y,
					constraint.Axis.z * scaleA.z);
				axis = axis.LengthSq() > 0.000001f ? axis.Normalized() : JPH::Vec3::sAxisX();
				JPH::Vec3 normal = rotA * JPH::Vec3::sAxisY();
				normal -= axis * axis.Dot(normal);
				if (normal.LengthSq() < 0.000001f)
				{
					normal = rotA * JPH::Vec3::sAxisZ();
					normal -= axis * axis.Dot(normal);
				}
				normal = normal.LengthSq() > 0.000001f ? normal.Normalized() : JPH::Vec3::sAxisZ();

				JPH::Constraint* created = nullptr;
				switch (constraint.Type)
				{
				case ConstraintType::Point:
				{
					JPH::PointConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::WorldSpace;
					settings.mPoint1 = anchorA;
					settings.mPoint2 = anchorB;
					created = settings.Create(*bodyA, *bodyB);
					break;
				}
				case ConstraintType::Hinge:
				{
					JPH::HingeConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::WorldSpace;
					settings.mPoint1 = anchorA;
					settings.mPoint2 = anchorB;
					settings.mHingeAxis1 = settings.mHingeAxis2 = axis;
					settings.mNormalAxis1 = settings.mNormalAxis2 = normal;
					settings.mLimitsMin = glm::radians(constraint.LimitsMin);
					settings.mLimitsMax = glm::radians(constraint.LimitsMax);
					settings.mMaxFrictionTorque = (std::max)(0.0f, constraint.Friction);
					settings.mMotorSettings.mSpringSettings.mFrequency = (std::max)(0.0f, constraint.MotorFrequency);
					settings.mMotorSettings.mSpringSettings.mDamping = (std::max)(0.0f, constraint.MotorDamping);
					settings.mMotorSettings.SetTorqueLimit((std::max)(0.0f, constraint.MotorMaxForce));
					created = settings.Create(*bodyA, *bodyB);
					if (created && constraint.MotorEnabled)
					{
						if (auto* hinge = static_cast<JPH::HingeConstraint*>(created))
						{
							hinge->SetMotorState(JPH::EMotorState::Position);
							hinge->SetTargetAngle(glm::radians(constraint.MotorTarget));
						}
					}
					break;
				}
				case ConstraintType::Slider:
				{
					JPH::SliderConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::WorldSpace;
					settings.mAutoDetectPoint = false;
					settings.mPoint1 = anchorA;
					settings.mPoint2 = anchorB;
					settings.mSliderAxis1 = settings.mSliderAxis2 = axis;
					settings.mNormalAxis1 = settings.mNormalAxis2 = normal;
					settings.mLimitsMin = constraint.LimitsMin;
					settings.mLimitsMax = constraint.LimitsMax;
					settings.mMaxFrictionForce = (std::max)(0.0f, constraint.Friction);
					settings.mMotorSettings.mSpringSettings.mFrequency = (std::max)(0.0f, constraint.MotorFrequency);
					settings.mMotorSettings.mSpringSettings.mDamping = (std::max)(0.0f, constraint.MotorDamping);
					settings.mMotorSettings.SetForceLimit((std::max)(0.0f, constraint.MotorMaxForce));
					created = settings.Create(*bodyA, *bodyB);
					if (created && constraint.MotorEnabled)
					{
						if (auto* slider = static_cast<JPH::SliderConstraint*>(created))
						{
							slider->SetMotorState(JPH::EMotorState::Position);
							slider->SetTargetPosition(constraint.MotorTarget);
						}
					}
					break;
				}
				case ConstraintType::SwingTwist:
				{
					JPH::SwingTwistConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::WorldSpace;
					settings.mPosition1 = anchorA;
					settings.mPosition2 = anchorB;
					settings.mTwistAxis1 = settings.mTwistAxis2 = axis;
					settings.mPlaneAxis1 = settings.mPlaneAxis2 = normal;
					settings.mSwingType = JPH::ESwingType::Cone;
					const float cone = glm::radians(glm::clamp(constraint.ConeAngle, 0.0f, 180.0f));
					settings.mNormalHalfConeAngle = cone;
					settings.mPlaneHalfConeAngle = cone;
					settings.mTwistMinAngle = glm::radians(glm::clamp(constraint.LimitsMin, -180.0f, 180.0f));
					settings.mTwistMaxAngle = glm::radians(glm::clamp(constraint.LimitsMax, -180.0f, 180.0f));
					settings.mMaxFrictionTorque = (std::max)(0.0f, constraint.Friction);
					settings.mSwingMotorSettings.mSpringSettings.mFrequency = (std::max)(0.0f, constraint.MotorFrequency);
					settings.mSwingMotorSettings.mSpringSettings.mDamping = (std::max)(0.0f, constraint.MotorDamping);
					settings.mSwingMotorSettings.SetTorqueLimit((std::max)(0.0f, constraint.MotorMaxForce));
					settings.mTwistMotorSettings.mSpringSettings.mFrequency = (std::max)(0.0f, constraint.MotorFrequency);
					settings.mTwistMotorSettings.mSpringSettings.mDamping = (std::max)(0.0f, constraint.MotorDamping);
					settings.mTwistMotorSettings.SetTorqueLimit((std::max)(0.0f, constraint.MotorMaxForce));
					created = settings.Create(*bodyA, *bodyB);
					if (created && constraint.MotorEnabled)
					{
						if (auto* swingTwist = static_cast<JPH::SwingTwistConstraint*>(created))
						{
							swingTwist->SetTwistMotorState(JPH::EMotorState::Position);
							swingTwist->SetTargetOrientationCS(JPH::Quat::sRotation(
								JPH::Vec3::sAxisX(), glm::radians(constraint.MotorTarget)));
						}
					}
					break;
				}
				case ConstraintType::Fixed:
				default:
				{
					// Never auto-detect the anchor: for two kinematic or dynamic
					// bodies Jolt would otherwise snap the joint to the center of mass.
					JPH::FixedConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::WorldSpace;
					settings.mAutoDetectPoint = false;
					settings.mPoint1 = anchorA;
					settings.mPoint2 = anchorB;
					// Both bodies must use the same world reference frame. Jolt then
					// stores the current relative orientation as the rest pose.
					settings.mAxisX1 = settings.mAxisX2 = JPH::Vec3::sAxisX();
					settings.mAxisY1 = settings.mAxisY2 = JPH::Vec3::sAxisY();
					created = settings.Create(*bodyA, *bodyB);
					break;
				}
				}
				if (created)
				{
					created->SetConstraintPriority(static_cast<JPH::uint>((std::max)(0, constraint.Priority)));
					if (constraint.CollideConnected)
					{
						const std::uint32_t idA = bodyA->GetCollisionGroup().GetGroupID();
						const std::uint32_t idB = bodyB->GetCollisionGroup().GetGroupID();
						if (idA != JPH::CollisionGroup::cInvalidGroup && idB != JPH::CollisionGroup::cInvalidGroup && idA != idB)
						{
							const std::uint64_t low = (std::min)(idA, idB);
							const std::uint64_t high = (std::max)(idA, idB);
							m_Impl->Callbacks.ConnectedPairs.insert((low << 32) | high);
						}
					}
					m_Impl->PhysicsSystem.AddConstraint(created);
					m_Impl->Constraints.push_back(created);
				}
			}
		});
	}

	void PhysicsWorld::Step(Scene& scene, float deltaTime)
	{
		if (!IsInitialized())
			return;

		auto& interface = m_Impl->PhysicsSystem.GetBodyInterface();
		Registry& registry = scene.RegistryGet();
		const AssetRegistry& assets = Application::Get().AssetRegistryGet();

		// Evaluate each skeleton once per frame, then reuse its joint transforms for
		// every bone collider on that entity.
		ColliderPoseCache poseCache;
		ColliderPoseCache targetPoseCache(false);
		m_Impl->KinematicTargets.clear();
		{
			std::lock_guard lock(m_Impl->Callbacks.ContactMutex);
			m_Impl->Callbacks.Contacts.clear();
		}

		std::unordered_map<BoneKey, TransformDecomposition, BoneKeyHash> driveTargets;
		for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
		{
			if (!record.DriveToAnimation || !registry.Alive(record.Entity))
				continue;
			const glm::mat4 targetWorld = PhysicsBoneWorldTransformGet(
				scene, assets, record.Entity, record.SkeletonSlot, record.BoneIndex, &targetPoseCache);
			driveTargets.emplace(BoneKey{ record.Entity, record.SkeletonSlot, record.BoneIndex },
				TransformDecomposeGet(targetWorld));
		}

		for (const auto& [entity, bodyId] : m_Impl->EntityBodies)
		{
			if (!registry.Alive(entity))
				continue;
			const auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body || body->Motion != RigidBodyType::Kinematic || !body->Enabled)
				continue;

			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const glm::vec3 position(world[3]);
			const glm::quat rotation = RotationGet(world);
			JPH::RVec3 startPosition;
			JPH::Quat startRotation;
			interface.GetPositionAndRotation(bodyId, startPosition, startRotation);
			m_Impl->KinematicTargets.push_back({
				bodyId,
				startPosition,
				startRotation,
				JPH::RVec3(position.x, position.y, position.z),
				JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w)
			});
		}

		for (BoneBodyRecord& record : m_Impl->BoneBodyList)
		{
			if (!registry.Alive(record.Entity) || record.Dynamic)
				continue;
			const auto* bodyComponent = registry.TryGet<RigidBodyComponent>(record.Entity);
			if (!bodyComponent || !bodyComponent->Enabled)
				continue;
			const glm::mat4 world = PhysicsBoneWorldTransformGet(
				scene, assets, record.Entity, record.SkeletonSlot, record.BoneIndex, &poseCache);
			const TransformDecomposition transform = TransformDecomposeGet(world);
			const glm::vec3 position = transform.Position;
			const glm::quat rotation = transform.Rotation;
			const glm::vec3 newScale = ScaleGet(world);
			const glm::vec3& applied = record.AppliedScale;
			if (std::abs(newScale.x - applied.x) > 0.0001f ||
				std::abs(newScale.y - applied.y) > 0.0001f ||
				std::abs(newScale.z - applied.z) > 0.0001f)
			{
				if (record.BaseShape)
				{
					const JPH::ShapeRefC scaledShape = ShapeScale(record.BaseShape, newScale);
					interface.SetShape(record.Body, scaledShape.GetPtr(), false, JPH::EActivation::DontActivate);
				}
				record.AppliedScale = newScale;
				m_Impl->BoneScales[BoneKey{ record.Entity, record.SkeletonSlot, record.BoneIndex }] = newScale;
			}
			JPH::RVec3 startPosition;
			JPH::Quat startRotation;
			interface.GetPositionAndRotation(record.Body, startPosition, startRotation);
			m_Impl->KinematicTargets.push_back({
				record.Body,
				startPosition,
				startRotation,
				JPH::RVec3(position.x, position.y, position.z),
				JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w)
			});
		}

		for (SensorBodyRecord& record : m_Impl->SensorBodyList)
		{
			if (!registry.Alive(record.Entity))
				continue;
			glm::mat4 frameWorld = EntityWorldTransformGet(scene, record.Entity);
			glm::vec3 frameScale = ScaleGet(frameWorld);
			if (record.BoneIndex >= 0)
			{
				frameWorld = PhysicsBoneWorldTransformGet(
					scene, assets, record.Entity, record.SkeletonSlot, record.BoneIndex, &poseCache);
				frameScale = ScaleGet(frameWorld);
			}
			if (std::abs(frameScale.x - record.AppliedScale.x) > 0.0001f ||
				std::abs(frameScale.y - record.AppliedScale.y) > 0.0001f ||
				std::abs(frameScale.z - record.AppliedScale.z) > 0.0001f)
			{
				if (record.BaseShape)
				{
					const JPH::ShapeRefC scaled = ShapeScale(record.BaseShape, frameScale);
					interface.SetShape(record.Body, scaled.GetPtr(), false, JPH::EActivation::DontActivate);
				}
				record.AppliedScale = frameScale;
			}
			const glm::mat4 world = frameWorld * record.LocalTransform;
			const TransformDecomposition transform = TransformDecomposeGet(world);
			JPH::RVec3 startPosition;
			JPH::Quat startRotation;
			interface.GetPositionAndRotation(record.Body, startPosition, startRotation);
			m_Impl->KinematicTargets.push_back({
				record.Body,
				startPosition,
				startRotation,
				JPH::RVec3(transform.Position.x, transform.Position.y, transform.Position.z),
				JPH::Quat(transform.Rotation.x, transform.Rotation.y, transform.Rotation.z, transform.Rotation.w)
			});
		}

		const float fixedStep = m_Impl->FixedTimestep;
		const int maxSubSteps = m_Impl->MaxSubSteps;
		m_Impl->Accumulator += (std::max)(0.0f, (std::min)(deltaTime, 0.1f));
		int stepsToRun = (std::min)(maxSubSteps, static_cast<int>(m_Impl->Accumulator / fixedStep));
		for (int step = 0; step < stepsToRun; ++step)
		{
			const float alpha = static_cast<float>(step + 1) / static_cast<float>(stepsToRun);
			// Move kinematic targets across the frame instead of teleporting once
			// and reporting zero velocity on subsequent substeps.
			for (const auto& target : m_Impl->KinematicTargets)
			{
				const JPH::RVec3 position =
					target.StartPosition + (target.Position - target.StartPosition) * alpha;
				const JPH::Quat rotation = target.StartRotation.SLERP(target.Rotation, alpha);
				interface.MoveKinematic(target.Body, position, rotation, fixedStep);
			}
			for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
			{
				if (!record.Dynamic || !record.DriveToAnimation || record.DriveStrength <= 0.0001f)
					continue;
				const auto targetIt = driveTargets.find(BoneKey{ record.Entity, record.SkeletonSlot, record.BoneIndex });
				if (targetIt == driveTargets.end())
					continue;
				JPH::RVec3 currentPosition;
				JPH::Quat currentRotation;
				interface.GetPositionAndRotation(record.Body, currentPosition, currentRotation);
				const JPH::Vec3 positionError = JPH::Vec3(
					targetIt->second.Position.x - static_cast<float>(currentPosition.GetX()),
					targetIt->second.Position.y - static_cast<float>(currentPosition.GetY()),
					targetIt->second.Position.z - static_cast<float>(currentPosition.GetZ()));
				JPH::Quat targetRotation(targetIt->second.Rotation.x, targetIt->second.Rotation.y,
					targetIt->second.Rotation.z, targetIt->second.Rotation.w);
				JPH::Quat deltaRotation = targetRotation * currentRotation.Conjugated();
				if (deltaRotation.GetW() < 0.0f)
					deltaRotation = -deltaRotation;
				const float angle = 2.0f * std::acos(glm::clamp(deltaRotation.GetW(), -1.0f, 1.0f));
				JPH::Vec3 errorAxis = deltaRotation.GetXYZ();
				const float axisLength = errorAxis.Length();
				const JPH::Vec3 rotationError = axisLength > 0.000001f
					? errorAxis * (angle / axisLength) : JPH::Vec3::sZero();
				JPH::Vec3 force = (positionError * record.DriveStrength -
					interface.GetLinearVelocity(record.Body) * record.DriveDamping) * record.Mass;
				JPH::Vec3 torque = (rotationError * record.DriveStrength -
					interface.GetAngularVelocity(record.Body) * record.DriveDamping) * record.Mass;
				if (record.MaxDriveForce > 0.0f)
				{
					const float maxForce = record.MaxDriveForce;
					if (force.Length() > maxForce)
						force = force.Normalized() * maxForce;
					if (torque.Length() > maxForce)
						torque = torque.Normalized() * maxForce;
				}
				interface.AddForceAndTorque(record.Body, force, torque, JPH::EActivation::Activate);
			}
			m_Impl->PhysicsSystem.Update(fixedStep, 1, m_Impl->TempAllocator.get(), m_Impl->JobSystem.get());
		}
		if (stepsToRun > 0)
		{
			m_Impl->Accumulator -= fixedStep * static_cast<float>(stepsToRun);
			if (stepsToRun == maxSubSteps && m_Impl->Accumulator >= fixedStep)
				m_Impl->Accumulator = 0.0f;
		}

		for (const auto& [entity, bodyId] : m_Impl->EntityBodies)
		{
			if (!registry.Alive(entity))
				continue;
			const auto* body = registry.TryGet<RigidBodyComponent>(entity);
			auto* transform = registry.TryGet<TransformComponent>(entity);
			if (!body || !transform || body->Motion != RigidBodyType::Dynamic || !body->Enabled)
				continue;

			JPH::RVec3 position;
			JPH::Quat rotation;
			interface.GetPositionAndRotation(bodyId, position, rotation);

			const glm::quat worldRotation(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ());
			glm::vec3 localPosition(position.GetX(), position.GetY(), position.GetZ());
			glm::quat localRotation = worldRotation;

			if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
				hierarchy && hierarchy->Parent != InvalidEntityId)
			{
				const glm::mat4 parentWorld = EntityWorldTransformGet(scene, hierarchy->Parent);
				const glm::vec4 local = glm::inverse(parentWorld) * glm::vec4(localPosition, 1.0f);
				localPosition = glm::vec3(local);
				localRotation = glm::inverse(RotationGet(parentWorld)) * worldRotation;
			}

			transform->Position = localPosition;
			transform->Rotation = EulerDegreesGet(localRotation);
		}

		// Solver sync: convert simulated dynamic bone body poses directly into
		// local joint transforms on the entity's AnimationComponent. Kinematic
		// bones outside any solver are skipped, so partial physical animation
		// blends seamlessly with the animated/IK pose.
		registry.EachEntity([&](EntityId entity) {
			auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body || !body->Enabled)
				return;
			const bool hasDynamicBone = std::any_of(m_Impl->BoneBodyList.begin(), m_Impl->BoneBodyList.end(),
				[&](const BoneBodyRecord& record) { return record.Entity == entity && record.Dynamic; });
			if (!hasDynamicBone)
			{
				if (auto* staleAnimation = registry.TryGet<AnimationComponent>(entity))
					staleAnimation->PhysicsOverrides.clear();
				return;
			}
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
			if (!model)
				return;
			auto* animation = registry.TryGet<AnimationComponent>(entity);
			if (!animation)
			{
				if (model->primarySkeletonId == INVALID_ASSET_ID)
					return;
				animation = &registry.Emplace<AnimationComponent>(entity);
			}

			struct DynamicJointPose
			{
				int JointIndex = -1;
				glm::vec3 ModelPosition{ 0.0f };
				glm::quat ModelRotation{ 1.0f, 0.0f, 0.0f, 0.0f };
			};
			struct DynamicGroup
			{
				const SkeletonAsset* Skeleton = nullptr;
				std::vector<DynamicJointPose> Joints;
			};
			std::vector<DynamicGroup> groups;

			for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
			{
				if (record.Entity != entity || !record.Dynamic)
					continue;
				BoneAttachment attachment{};
				if (!BoneAttachmentGet(scene, assets, entity, record.SkeletonSlot, record.BoneIndex, attachment) ||
					!attachment.Skeleton || attachment.JointIndex < 0)
					continue;

				JPH::RVec3 position;
				JPH::Quat rotation;
				interface.GetPositionAndRotation(record.Body, position, rotation);
				const glm::vec3 worldPosition(position.GetX(), position.GetY(), position.GetZ());
				const glm::quat worldRotation(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ());
				const glm::mat4 modelToWorld = attachment.EntityWorld * attachment.MeshLocal;
				const TransformDecomposition modelTransform = TransformDecomposeGet(modelToWorld);
				DynamicJointPose pose;
				pose.JointIndex = attachment.JointIndex;
				pose.ModelPosition = glm::vec3(glm::inverse(modelToWorld) * glm::vec4(worldPosition, 1.0f));
				pose.ModelRotation = glm::inverse(modelTransform.Rotation) * worldRotation;

				auto groupIt = std::find_if(groups.begin(), groups.end(),
					[&](const DynamicGroup& group) { return group.Skeleton == attachment.Skeleton; });
				if (groupIt == groups.end())
				{
					groups.push_back(DynamicGroup{ attachment.Skeleton, {} });
					groupIt = groups.end() - 1;
				}
				groupIt->Joints.push_back(pose);
			}

			// Rebuild the simulated pose from scratch so removed/disconnected
			// colliders never leave stale local overrides behind. Control/script
			// overrides stay in BoneOverrides and are evaluated in the base pose.
			animation->PhysicsOverrides.clear();
			animation->PhysicsOverrides.reserve(body->Colliders.size());

			for (const DynamicGroup& group : groups)
			{
				const SkeletonAsset* skeleton = group.Skeleton;
				if (!skeleton)
					continue;
				std::vector<glm::mat4> baseWorlds;
				EvaluateSkeletonJointWorldMatrices(*skeleton, animation, model, assets, baseWorlds, false);
				if (baseWorlds.empty())
					continue;

				std::vector<glm::mat4> worlds = baseWorlds;
				std::vector<std::uint8_t> dynamicJoint(skeleton->joints.size(), 0);
				std::vector<glm::mat4> dynamicWorld(skeleton->joints.size());
				for (const DynamicJointPose& pose : group.Joints)
				{
					if (pose.JointIndex < 0 || pose.JointIndex >= static_cast<int>(skeleton->joints.size()))
						continue;
					const std::size_t index = static_cast<std::size_t>(pose.JointIndex);
					const glm::vec3 baseScale = TransformDecomposeGet(baseWorlds[index]).Scale;
					const glm::vec3 scale{
						(std::max)(std::abs(baseScale.x), 0.0001f),
						(std::max)(std::abs(baseScale.y), 0.0001f),
						(std::max)(std::abs(baseScale.z), 0.0001f)
					};
					dynamicJoint[index] = 1;
					dynamicWorld[index] =
						glm::translate(glm::mat4(1.0f), pose.ModelPosition) *
						glm::mat4_cast(pose.ModelRotation) *
						glm::scale(glm::mat4(1.0f), scale);
				}

				std::vector<std::int32_t> order;
				if (skeleton->evaluationOrder.size() == skeleton->joints.size())
				{
					order = skeleton->evaluationOrder;
				}
				else
				{
					order.resize(skeleton->joints.size());
					for (std::size_t i = 0; i < order.size(); ++i)
						order[i] = static_cast<std::int32_t>(i);
				}

				for (const std::int32_t jointIndex : order)
				{
					if (jointIndex < 0 || jointIndex >= static_cast<int>(skeleton->joints.size()))
						continue;
					const std::size_t index = static_cast<std::size_t>(jointIndex);
					const std::int32_t parent = skeleton->joints[index].parent;
					const glm::mat4 parentWorld = parent >= 0 && parent < static_cast<int>(worlds.size())
						? worlds[static_cast<std::size_t>(parent)]
						: glm::mat4(1.0f);

					if (dynamicJoint[index])
					{
						const glm::mat4& jointWorld = dynamicWorld[index];
						const glm::mat4 localTransform = glm::inverse(parentWorld) * jointWorld;
						worlds[index] = jointWorld;
						animation->PhysicsOverrides.push_back(BoneTransformOverride{
							static_cast<std::uint32_t>(jointIndex), localTransform, true, true });
					}
					else if (parent >= 0 && parent < static_cast<int>(baseWorlds.size()))
					{
						const glm::mat4 baseLocal =
							glm::inverse(baseWorlds[static_cast<std::size_t>(parent)]) *
							baseWorlds[index];
						worlds[index] = worlds[static_cast<std::size_t>(parent)] * baseLocal;
					}
					else
					{
						worlds[index] = baseWorlds[index];
					}
				}
			}
		});
	}

	const std::vector<PhysicsContactEvent>& PhysicsWorld::ContactsGet() const
	{
		static const std::vector<PhysicsContactEvent> empty;
		return m_Impl ? m_Impl->Callbacks.Contacts : empty;
	}

	void PhysicsWorld::ContactsClear()
	{
		if (!m_Impl)
			return;
		std::lock_guard lock(m_Impl->Callbacks.ContactMutex);
		m_Impl->Callbacks.Contacts.clear();
	}

	bool PhysicsWorld::ImpulseApply(const Scene& scene, EntityId entity, int skeletonSlot, int boneIndex,
		const glm::vec3& impulse)
	{
		if (!IsInitialized())
			return false;
		auto& interface = m_Impl->PhysicsSystem.GetBodyInterface();
		JPH::BodyID bodyId;
		if (boneIndex >= 0)
		{
			const auto it = m_Impl->BoneBodies.find(BoneKey{ entity, skeletonSlot, boneIndex });
			if (it == m_Impl->BoneBodies.end())
				return false;
			bodyId = it->second;
		}
		else
		{
			const auto it = m_Impl->EntityBodies.find(entity);
			if (it == m_Impl->EntityBodies.end())
				return false;
			bodyId = it->second;
		}
		(void)scene;
		interface.AddImpulse(bodyId, JPH::Vec3(impulse.x, impulse.y, impulse.z));
		return true;
	}

	struct PhysicsQueryBodyFilter final : JPH::BodyFilter
	{
		const PhysicsCallbacks* Callbacks = nullptr;
		const std::vector<EntityId>* Ignore = nullptr;
		std::uint32_t Mask = 0xFFFFFFFFu;
		std::int32_t Layer = -1;
		bool ShouldCollide(const JPH::BodyID& bodyId) const override
		{
			if (!Callbacks)
				return true;
			const auto it = Callbacks->BodiesByBodyId.find(bodyId.GetIndexAndSequenceNumber());
			if (it == Callbacks->BodiesByBodyId.end())
				return true;
			if (Ignore)
			{
				for (const EntityId ignored : *Ignore)
				{
					if (ignored != InvalidEntityId && it->second.Entity == ignored)
						return false;
				}
			}
			if (Mask != 0u && it->second.CollisionLayer < 32 &&
				(Mask & (1u << it->second.CollisionLayer)) == 0)
				return false;
			if (Layer >= 0 && Layer < 32 &&
				(it->second.CollisionMask & (1u << Layer)) == 0)
				return false;
			return true;
		}
	};

	bool PhysicsWorld::Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		RaycastHit& hit, EntityId ignoreEntity, std::uint32_t collisionMask,
		std::int32_t collisionLayer) const
	{
		const std::vector<EntityId> ignore = ignoreEntity == InvalidEntityId
			? std::vector<EntityId>{} : std::vector<EntityId>{ ignoreEntity };
		return Raycast(origin, direction, maxDistance, hit, ignore, collisionMask, collisionLayer);
	}

	bool PhysicsWorld::Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		RaycastHit& hit, const std::vector<EntityId>& ignoreEntities, std::uint32_t collisionMask,
		std::int32_t collisionLayer) const
	{
		hit = RaycastHit{};
		if (!IsInitialized() || maxDistance <= 0.0001f)
			return false;
		const float directionLength = glm::length(direction);
		if (directionLength < 0.0001f)
			return false;
		const glm::vec3 normalizedDirection = direction / directionLength;
		PhysicsQueryBodyFilter bodyFilter;
		bodyFilter.Callbacks = &m_Impl->Callbacks;
		bodyFilter.Ignore = &ignoreEntities;
		bodyFilter.Mask = collisionMask;
		bodyFilter.Layer = collisionLayer;
		JPH::RRayCast ray(JPH::RVec3(origin.x, origin.y, origin.z),
			JPH::Vec3(normalizedDirection.x * maxDistance, normalizedDirection.y * maxDistance,
				normalizedDirection.z * maxDistance));
		JPH::RayCastResult result;
		JPH::DefaultBroadPhaseLayerFilter broadPhaseFilter(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectFilter(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		if (!m_Impl->PhysicsSystem.GetNarrowPhaseQueryNoLock().CastRay(
			ray, result, broadPhaseFilter, objectFilter, bodyFilter))
		{
			return false;
		}
		const JPH::RVec3 pointJolt = ray.GetPointOnRay(result.mFraction);
		hit.Hit = true;
		hit.Point = glm::vec3(pointJolt.GetX(), pointJolt.GetY(), pointJolt.GetZ());
		hit.Distance = result.mFraction * maxDistance;
		const auto infoIt = m_Impl->Callbacks.BodiesByBodyId.find(result.mBodyID.GetIndexAndSequenceNumber());
		if (infoIt != m_Impl->Callbacks.BodiesByBodyId.end())
		{
			hit.Entity = infoIt->second.Entity;
			hit.SkeletonSlot = infoIt->second.SkeletonSlot;
			hit.BoneIndex = infoIt->second.BoneIndex;
		}
		if (const JPH::Body* body = m_Impl->PhysicsSystem.GetBodyLockInterfaceNoLock().TryGetBody(result.mBodyID))
		{
			const JPH::Vec3 normal = body->GetWorldSpaceSurfaceNormal(result.mSubShapeID2, pointJolt);
			hit.Normal = glm::vec3(normal.GetX(), normal.GetY(), normal.GetZ());
		}
		return true;
	}

	bool PhysicsWorld::SphereCast(const glm::vec3& origin, float radius, const glm::vec3& direction,
		float maxDistance, RaycastHit& hit, EntityId ignoreEntity, std::uint32_t collisionMask,
		std::int32_t collisionLayer) const
	{
		hit = RaycastHit{};
		const float directionLength = glm::length(direction);
		if (!IsInitialized() || directionLength < 0.0001f || maxDistance <= 0.0001f)
			return false;
		const glm::vec3 unitDirection = direction / directionLength;
		JPH::SphereShape shape((std::max)(0.01f, radius));
		const JPH::RShapeCast shapeCast(&shape, JPH::Vec3::sOne(),
			JPH::RMat44::sTranslation(JPH::RVec3(origin.x, origin.y, origin.z)),
			JPH::Vec3(unitDirection.x * maxDistance, unitDirection.y * maxDistance,
				unitDirection.z * maxDistance));
		JPH::ShapeCastSettings settings;
		JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
		const std::vector<EntityId> ignore = ignoreEntity == InvalidEntityId
			? std::vector<EntityId>{} : std::vector<EntityId>{ ignoreEntity };
		PhysicsQueryBodyFilter filter;
		filter.Callbacks = &m_Impl->Callbacks;
		filter.Ignore = &ignore;
		filter.Mask = collisionMask;
		filter.Layer = collisionLayer;
		JPH::DefaultBroadPhaseLayerFilter broadPhase(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectLayer(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		m_Impl->PhysicsSystem.GetNarrowPhaseQueryNoLock().CastShape(shapeCast, settings,
			shapeCast.mCenterOfMassStart.GetTranslation(), collector, broadPhase, objectLayer, filter);
		if (!collector.HadHit())
			return false;
		const JPH::ShapeCastResult& result = collector.mHit;
		const JPH::RVec3 point = shapeCast.mCenterOfMassStart.GetTranslation() +
			shapeCast.mDirection * result.mFraction;
		hit.Hit = true;
		hit.Point = glm::vec3(point.GetX(), point.GetY(), point.GetZ());
		hit.Distance = result.mFraction * maxDistance;
		hit.Normal = glm::vec3(result.mPenetrationAxis.GetX(), result.mPenetrationAxis.GetY(),
			result.mPenetrationAxis.GetZ());
		if (glm::length(hit.Normal) > 0.0001f)
			hit.Normal = -glm::normalize(hit.Normal);
		const auto infoIt = m_Impl->Callbacks.BodiesByBodyId.find(result.mBodyID2.GetIndexAndSequenceNumber());
		if (infoIt != m_Impl->Callbacks.BodiesByBodyId.end())
		{
			hit.Entity = infoIt->second.Entity;
			hit.SkeletonSlot = infoIt->second.SkeletonSlot;
			hit.BoneIndex = infoIt->second.BoneIndex;
		}
		return true;
	}

	bool PhysicsWorld::CapsuleCast(const glm::vec3& origin, float radius, float height,
		const glm::vec3& direction, float maxDistance, RaycastHit& hit, EntityId ignoreEntity,
		std::uint32_t collisionMask, std::int32_t collisionLayer) const
	{
		hit = RaycastHit{};
		const float directionLength = glm::length(direction);
		if (!IsInitialized() || directionLength < 0.0001f || maxDistance <= 0.0001f)
			return false;
		const float safeRadius = (std::max)(0.02f, radius);
		const float safeHeight = (std::max)(safeRadius * 2.0f + 0.02f, height);
		const glm::vec3 unitDirection = direction / directionLength;
		JPH::CapsuleShape shape((std::max)(0.01f, safeHeight * 0.5f - safeRadius), safeRadius);
		JPH::RMat44 start = JPH::RMat44::sTranslation(
			JPH::RVec3(origin.x, origin.y + safeHeight * 0.5f, origin.z));
		JPH::RShapeCast shapeCast(&shape, JPH::Vec3::sOne(), start,
			JPH::Vec3(unitDirection.x * maxDistance, unitDirection.y * maxDistance,
				unitDirection.z * maxDistance));
		JPH::ShapeCastSettings settings;
		JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
		const std::vector<EntityId> ignore = ignoreEntity == InvalidEntityId
			? std::vector<EntityId>{} : std::vector<EntityId>{ ignoreEntity };
		PhysicsQueryBodyFilter filter;
		filter.Callbacks = &m_Impl->Callbacks;
		filter.Ignore = &ignore;
		filter.Mask = collisionMask;
		filter.Layer = collisionLayer;
		JPH::DefaultBroadPhaseLayerFilter broadPhase(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectLayer(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		m_Impl->PhysicsSystem.GetNarrowPhaseQueryNoLock().CastShape(shapeCast, settings,
			shapeCast.mCenterOfMassStart.GetTranslation(), collector, broadPhase, objectLayer, filter);
		if (!collector.HadHit())
			return false;
		const JPH::ShapeCastResult& result = collector.mHit;
		const JPH::RVec3 point = shapeCast.mCenterOfMassStart.GetTranslation() +
			shapeCast.mDirection * result.mFraction;
		hit.Hit = true;
		hit.Point = glm::vec3(point.GetX(), point.GetY(), point.GetZ());
		hit.Distance = result.mFraction * maxDistance;
		const auto infoIt = m_Impl->Callbacks.BodiesByBodyId.find(result.mBodyID2.GetIndexAndSequenceNumber());
		if (infoIt != m_Impl->Callbacks.BodiesByBodyId.end())
		{
			hit.Entity = infoIt->second.Entity;
			hit.SkeletonSlot = infoIt->second.SkeletonSlot;
			hit.BoneIndex = infoIt->second.BoneIndex;
		}
		return true;
	}

	bool PhysicsWorld::OverlapSphere(const glm::vec3& origin, float radius,
		std::vector<EntityId>& outEntities, EntityId ignoreEntity, std::uint32_t collisionMask,
		std::int32_t collisionLayer) const
	{
		outEntities.clear();
		if (!IsInitialized() || radius <= 0.0001f)
			return false;
		JPH::SphereShape shape(radius);
		JPH::CollideShapeSettings settings;
		JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
		const std::vector<EntityId> ignore = ignoreEntity == InvalidEntityId
			? std::vector<EntityId>{} : std::vector<EntityId>{ ignoreEntity };
		PhysicsQueryBodyFilter filter;
		filter.Callbacks = &m_Impl->Callbacks;
		filter.Ignore = &ignore;
		filter.Mask = collisionMask;
		filter.Layer = collisionLayer;
		JPH::DefaultBroadPhaseLayerFilter broadPhase(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectLayer(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		m_Impl->PhysicsSystem.GetNarrowPhaseQueryNoLock().CollideShape(&shape, JPH::Vec3::sOne(),
			JPH::RMat44::sTranslation(JPH::RVec3(origin.x, origin.y, origin.z)), settings,
			JPH::RVec3(origin.x, origin.y, origin.z), collector, broadPhase, objectLayer, filter);
		for (const JPH::CollideShapeResult& result : collector.mHits)
		{
			const auto infoIt = m_Impl->Callbacks.BodiesByBodyId.find(
				result.mBodyID2.GetIndexAndSequenceNumber());
			if (infoIt == m_Impl->Callbacks.BodiesByBodyId.end())
				continue;
			if (infoIt->second.Entity != InvalidEntityId)
				outEntities.push_back(infoIt->second.Entity);
		}
		std::sort(outEntities.begin(), outEntities.end());
		outEntities.erase(std::unique(outEntities.begin(), outEntities.end()), outEntities.end());
		return !outEntities.empty();
	}

	bool PhysicsWorld::QueryBlocked(const glm::vec3& origin, const glm::vec3& direction, float radius,
		float height, float maxDistance, EntityId ignoreEntity, std::uint32_t collisionMask,
		std::int32_t collisionLayer) const
	{
		RaycastHit hit;
		return CapsuleCast(origin, radius, height, direction, maxDistance, hit, ignoreEntity,
			collisionMask, collisionLayer);
	}

	namespace
	{
		bool CharacterSettingsEqual(const PhysicsWorld::CharacterSettings& a, const PhysicsWorld::CharacterSettings& b)
		{
			return a.Shape == b.Shape && a.BoxHalfExtents == b.BoxHalfExtents &&
				a.Radius == b.Radius && a.Height == b.Height && a.CenterOffset == b.CenterOffset &&
				a.Mass == b.Mass && a.GravityScale == b.GravityScale &&
				a.MaxSlopeDegrees == b.MaxSlopeDegrees && a.StepHeight == b.StepHeight &&
				a.SnapToGround == b.SnapToGround && a.SkinWidth == b.SkinWidth &&
				a.PushStrength == b.PushStrength && a.CollisionLayer == b.CollisionLayer &&
				a.CollisionMask == b.CollisionMask && a.IgnoreOneWay == b.IgnoreOneWay &&
				a.FreeVertical == b.FreeVertical;
		}
	}

	bool PhysicsWorld::CharacterControllerStep(Scene& scene, EntityId entity, const CharacterSettings& settings,
		const glm::vec3& desiredVelocity, bool jump, float deltaTime, CharacterState& state)
	{
		state = CharacterState{};
		if (!IsInitialized() || deltaTime <= 0.000001f || entity == InvalidEntityId)
			return false;
		Registry& registry = scene.RegistryGet();
		auto* transform = registry.TryGet<TransformComponent>(entity);
		if (!transform || !registry.Alive(entity))
			return false;

		const float safeRadius = (std::max)(0.02f, settings.Radius);
		const float safeHeight = (std::max)(safeRadius * 2.0f + 0.02f, settings.Height);
		CharacterSettings normalized = settings;
		normalized.Radius = safeRadius;
		normalized.Height = safeHeight;

		auto& entry = m_Impl->Characters[entity];
		if (!entry.Character || !CharacterSettingsEqual(entry.Settings, normalized))
		{
			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const glm::vec3 worldPosition(world[3]);
			const glm::quat worldRotation = RotationGet(world);
			JPH::CharacterVirtualSettings virtualSettings;
			float shapeBottom = 0.0f;
			if (normalized.Shape == 2) // Box
			{
				const glm::vec3 extents((std::max)(0.02f, normalized.BoxHalfExtents.x),
					(std::max)(0.02f, normalized.BoxHalfExtents.y),
					(std::max)(0.02f, normalized.BoxHalfExtents.z));
				virtualSettings.mShape = new JPH::BoxShape(
					JPH::Vec3(extents.x, extents.y, extents.z));
				shapeBottom = extents.y;
				virtualSettings.mShapeOffset = JPH::Vec3(0.0f, shapeBottom + normalized.CenterOffset, 0.0f);
			}
			else if (normalized.Shape == 1) // Sphere
			{
				virtualSettings.mShape = new JPH::SphereShape(safeRadius);
				shapeBottom = safeRadius;
				virtualSettings.mShapeOffset = JPH::Vec3(0.0f, shapeBottom + normalized.CenterOffset, 0.0f);
			}
			else // Capsule
			{
				virtualSettings.mShape = new JPH::CapsuleShape(
					(std::max)(0.01f, safeHeight * 0.5f - safeRadius), safeRadius);
				shapeBottom = safeHeight * 0.5f;
				virtualSettings.mShapeOffset = JPH::Vec3(0.0f, shapeBottom + normalized.CenterOffset, 0.0f);
			}
			virtualSettings.mMaxSlopeAngle = glm::radians(glm::clamp(normalized.MaxSlopeDegrees, 1.0f, 89.0f));
			virtualSettings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(),
				-(std::max)(shapeBottom + normalized.CenterOffset, 0.01f));
			virtualSettings.mMass = (std::max)(1.0f, normalized.Mass);
			virtualSettings.mMaxStrength = (std::max)(0.0f, normalized.PushStrength);
			virtualSettings.mCharacterPadding = glm::clamp(normalized.SkinWidth, 0.001f, 0.25f);
			virtualSettings.mCollisionTolerance = glm::clamp(normalized.SkinWidth, 0.001f, 0.25f);
			entry.Character = std::make_unique<JPH::CharacterVirtual>(&virtualSettings,
				JPH::RVec3(worldPosition.x, worldPosition.y, worldPosition.z),
				JPH::Quat(worldRotation.x, worldRotation.y, worldRotation.z, worldRotation.w),
				&m_Impl->PhysicsSystem);
			entry.Settings = normalized;
			entry.State = {};
			entry.State.Initialized = true;
		}

		JPH::CharacterVirtual& character = *entry.Character;
		const glm::mat4 worldNow = EntityWorldTransformGet(scene, entity);
		const glm::quat rotationNow = RotationGet(worldNow);
		character.SetRotation(JPH::Quat(rotationNow.x, rotationNow.y, rotationNow.z, rotationNow.w));

		// Determine vertical velocity from the persistent state. Jolt applies
		// gravity when supported; we integrate it in air and carry platform y.
		glm::vec3 velocity = entry.State.Velocity;
		const float extraGravity = (std::max)(0.0f, normalized.ExtraGravityScale);
		const float gravityY = m_Impl->Gravity.y * normalized.GravityScale * extraGravity;
		const bool wasGrounded = entry.State.Grounded;
		if (normalized.FreeVertical)
		{
			velocity.y = desiredVelocity.y;
		}
		else if (jump)
		{
			velocity.y = desiredVelocity.y;
		}
		else if (wasGrounded)
		{
			if (desiredVelocity.y > 0.01f)
				velocity.y = desiredVelocity.y;
			else
				velocity.y = character.GetGroundVelocity().GetY() + desiredVelocity.y;
		}
		else
		{
			velocity.y += gravityY * deltaTime;
			velocity.y = (std::max)(velocity.y, -60.0f);
		}
		velocity.x = desiredVelocity.x;
		velocity.z = desiredVelocity.z;
		character.SetLinearVelocity(JPH::Vec3(velocity.x, velocity.y, velocity.z));

		struct CharacterBodyFilter final : JPH::BodyFilter
		{
			const PhysicsCallbacks* Callbacks = nullptr;
			const Registry* RegistryPtr = nullptr;
			EntityId Self = InvalidEntityId;
			std::uint32_t Layer = 1;
			std::uint32_t Mask = 0xFFFFFFFFu;
			bool ignoreOneWay = false;

			bool ShouldCollide(const JPH::BodyID& bodyId) const override
			{
				if (!Callbacks)
					return true;
				const auto it = Callbacks->BodiesByBodyId.find(bodyId.GetIndexAndSequenceNumber());
				if (it == Callbacks->BodiesByBodyId.end())
					return true;
				if (it->second.Entity == Self)
					return false;
				if (RegistryPtr && it->second.Entity != InvalidEntityId)
				{
					if (const auto* body = RegistryPtr->TryGet<RigidBodyComponent>(it->second.Entity))
					{
						if (!body->Enabled)
							return false;
						if (ignoreOneWay && body->OneWayPlatform)
							return false;
						const std::uint32_t bodyLayer = body->CollisionLayer;
						if (bodyLayer < 32 && (Mask & (1u << bodyLayer)) == 0)
							return false;
						if (Layer < 32 && (body->CollisionMask & (1u << Layer)) == 0)
							return false;
					}
				}
				return true;
			}
		};

		JPH::DefaultBroadPhaseLayerFilter broadPhaseFilter(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectFilter(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		CharacterBodyFilter bodyFilter;
		bodyFilter.Callbacks = &m_Impl->Callbacks;
		bodyFilter.RegistryPtr = &registry;
		bodyFilter.Self = entity;
		bodyFilter.Layer = normalized.CollisionLayer;
		bodyFilter.Mask = normalized.CollisionMask;
		bodyFilter.ignoreOneWay = normalized.IgnoreOneWay;
		JPH::ShapeFilter shapeFilter;
		JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
		updateSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -(std::max)(0.0f, normalized.SnapToGround), 0.0f);
		if (normalized.StepHeight > 0.001f)
		{
			updateSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, normalized.StepHeight, 0.0f);
			updateSettings.mWalkStairsMinStepForward = 0.02f;
			updateSettings.mWalkStairsStepForwardTest = (std::max)(0.15f, safeRadius);
		}
		else
		{
			updateSettings.mWalkStairsStepUp = JPH::Vec3::sZero();
		}
		const JPH::Vec3 stepGravity = normalized.FreeVertical
			? JPH::Vec3::sZero()
			: JPH::Vec3(m_Impl->Gravity.x * normalized.GravityScale * extraGravity,
				gravityY, m_Impl->Gravity.z * normalized.GravityScale * extraGravity);
		character.ExtendedUpdate(deltaTime, stepGravity,
			updateSettings, broadPhaseFilter, objectFilter, bodyFilter, shapeFilter, *m_Impl->TempAllocator);

		const JPH::RVec3 resolved = character.GetPosition();
		const JPH::Quat resolvedRotation = character.GetRotation();
		const JPH::Vec3 resolvedVelocity = character.GetLinearVelocity();
		const auto groundState = character.GetGroundState();
		state.Initialized = true;
		state.Grounded = groundState == JPH::CharacterBase::EGroundState::OnGround;
		state.OnSteepSlope = groundState == JPH::CharacterBase::EGroundState::OnSteepGround;
		const JPH::Vec3 groundNormal = character.GetGroundNormal();
		const JPH::Vec3 groundVelocity = character.GetGroundVelocity();
		state.GroundNormal = glm::vec3(groundNormal.GetX(), groundNormal.GetY(), groundNormal.GetZ());
		if (glm::length(state.GroundNormal) < 0.0001f)
			state.GroundNormal = glm::vec3(0.0f, 1.0f, 0.0f);
		state.GroundVelocity = glm::vec3(groundVelocity.GetX(), groundVelocity.GetY(), groundVelocity.GetZ());
		state.Velocity = glm::vec3(resolvedVelocity.GetX(), resolvedVelocity.GetY(), resolvedVelocity.GetZ());
		for (const JPH::CharacterContact& contact : character.GetActiveContacts())
		{
			if (!contact.mHadCollision)
				continue;
			const float vertical = std::abs(contact.mContactNormal.GetY());
			if (vertical < 0.35f)
			{
				state.WallHit = true;
			}
			else if (contact.mContactNormal.GetY() > 0.35f)
			{
				const auto bodyIt = m_Impl->Callbacks.BodiesByBodyId.find(
					contact.mBodyB.GetIndexAndSequenceNumber());
				if (bodyIt != m_Impl->Callbacks.BodiesByBodyId.end())
				{
					state.GroundEntity = bodyIt->second.Entity;
					if (const auto* body = registry.TryGet<RigidBodyComponent>(state.GroundEntity))
						state.GroundFriction = body->Friction;
				}
				if (const JPH::Body* groundBody =
					m_Impl->PhysicsSystem.GetBodyLockInterfaceNoLock().TryGetBody(contact.mBodyB))
				{
					const JPH::Vec3 angular = groundBody->GetAngularVelocity();
					state.GroundAngularVelocity = glm::vec3(angular.GetX(), angular.GetY(), angular.GetZ());
				}
			}
		}
		entry.State = state;

		glm::mat4 local = glm::translate(glm::mat4(1.0f),
			glm::vec3(resolved.GetX(), resolved.GetY(), resolved.GetZ())) *
			glm::mat4_cast(glm::quat(resolvedRotation.GetW(), resolvedRotation.GetX(),
				resolvedRotation.GetY(), resolvedRotation.GetZ()));
		if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
			hierarchy && hierarchy->Parent != InvalidEntityId)
		{
			local = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * local;
		}
		const TransformDecomposition decomposition = TransformDecomposeGet(local);
		transform->Position = decomposition.Position;
		transform->Rotation = EulerDegreesGet(decomposition.Rotation);
		return true;
	}

	void PhysicsWorld::CharacterControllerStateGet(EntityId entity, CharacterState& state) const
	{
		state = CharacterState{};
		if (!m_Impl)
			return;
		const auto it = m_Impl->Characters.find(entity);
		if (it != m_Impl->Characters.end())
			state = it->second.State;
	}

	void PhysicsWorld::CharacterControllerReset(EntityId entity)
	{
		if (!m_Impl)
			return;
		if (entity == InvalidEntityId)
			m_Impl->Characters.clear();
		else
			m_Impl->Characters.erase(entity);
	}

	bool PhysicsWorld::CharacterMove(Scene& scene, EntityId entity, const glm::vec3& displacement,
		float deltaTime, float radius, float height)
	{
		if (!IsInitialized() || deltaTime <= 0.000001f)
			return false;
		Registry& registry = scene.RegistryGet();
		auto* transform = registry.TryGet<TransformComponent>(entity);
		if (!transform || !registry.Alive(entity))
			return false;

		const glm::mat4 world = EntityWorldTransformGet(scene, entity);
		const glm::vec3 worldPosition(world[3]);
		const glm::quat worldRotation = RotationGet(world);
		const float safeRadius = (std::max)(0.02f, radius);
		const float safeHeight = (std::max)(safeRadius * 2.0f + 0.02f, height);
		JPH::CharacterVirtualSettings settings;
		settings.mShape = new JPH::CapsuleShape((std::max)(0.01f, safeHeight * 0.5f - safeRadius), safeRadius);
		settings.mShapeOffset = JPH::Vec3(0.0f, safeHeight * 0.5f, 0.0f);
		settings.mMaxSlopeAngle = glm::radians(50.0f);
		settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(std::max)(safeHeight * 0.5f, 0.01f));
		JPH::CharacterVirtual character(&settings,
			JPH::RVec3(worldPosition.x, worldPosition.y, worldPosition.z),
			JPH::Quat(worldRotation.x, worldRotation.y, worldRotation.z, worldRotation.w),
			&m_Impl->PhysicsSystem);
		character.SetLinearVelocity(JPH::Vec3(displacement.x / deltaTime,
			displacement.y / deltaTime, displacement.z / deltaTime));
		JPH::DefaultBroadPhaseLayerFilter broadPhaseFilter(
			m_Impl->PhysicsSystem.GetObjectVsBroadPhaseLayerFilter(), 1);
		JPH::DefaultObjectLayerFilter objectFilter(
			m_Impl->PhysicsSystem.GetObjectLayerPairFilter(), 1);
		JPH::BodyFilter bodyFilter;
		JPH::ShapeFilter shapeFilter;
		character.ExtendedUpdate(deltaTime,
			JPH::Vec3(m_Impl->Gravity.x, m_Impl->Gravity.y, m_Impl->Gravity.z),
			JPH::CharacterVirtual::ExtendedUpdateSettings{},
			broadPhaseFilter, objectFilter, bodyFilter, shapeFilter, *m_Impl->TempAllocator);

		const JPH::RVec3 resolved = character.GetPosition();
		const JPH::Quat resolvedRotation = character.GetRotation();
		glm::mat4 local = glm::translate(glm::mat4(1.0f),
			glm::vec3(resolved.GetX(), resolved.GetY(), resolved.GetZ())) *
			glm::mat4_cast(glm::quat(resolvedRotation.GetW(), resolvedRotation.GetX(),
				resolvedRotation.GetY(), resolvedRotation.GetZ()));
		if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
			hierarchy && hierarchy->Parent != InvalidEntityId)
		{
			local = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * local;
		}
		const TransformDecomposition decomposition = TransformDecomposeGet(local);
		transform->Position = decomposition.Position;
		transform->Rotation = EulerDegreesGet(decomposition.Rotation);
		return true;
	}
}
