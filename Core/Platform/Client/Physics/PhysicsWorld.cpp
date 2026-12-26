#include "PhysicsWorld.h"
#include "PhysicsColliderUtils.h"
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
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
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
			glm::quat rotation = glm::quat_cast(glm::mat3(matrix));
			const float length = glm::length(rotation);
			return length > 0.000001f ? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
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
			case ColliderType::Box:
			default:
				return (std::max)(0.01f, collider.ShapeSize.x) *
					(std::max)(0.01f, collider.ShapeSize.y) *
					(std::max)(0.01f, collider.ShapeSize.z);
			}
		}

		struct BodyKey
		{
			EntityId Entity = InvalidEntityId;
			int Collider = -1;

			bool operator==(const BodyKey& other) const = default;
		};

		struct BodyKeyHash
		{
			std::size_t operator()(const BodyKey& key) const
			{
				return (static_cast<std::size_t>(key.Entity) * 1099511628211ull) ^
					static_cast<std::size_t>(key.Collider + 0x9e3779b9);
			}
		};

		struct BoneBodyRecord
		{
			EntityId Entity = InvalidEntityId;
			int Collider = -1;
			JPH::BodyID Body;
		};

		struct ObjectLayerPairFilterImpl final : JPH::ObjectLayerPairFilter
		{
			bool ShouldCollide(JPH::ObjectLayer object1, JPH::ObjectLayer object2) const override
			{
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
				return mObjectToBroadPhase[layer < 2 ? layer : 1];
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

		BroadPhaseLayerInterfaceImpl BroadPhaseLayerInterface;
		ObjectVsBroadPhaseLayerFilterImpl ObjectVsBroadPhaseLayerFilter;
		ObjectLayerPairFilterImpl ObjectLayerPairFilter;
		std::vector<JPH::Ref<JPH::GroupFilterTable>> GroupFilters;
		JPH::PhysicsSystem PhysicsSystem;
		std::unique_ptr<JPH::TempAllocatorImpl> TempAllocator;
		std::unique_ptr<JPH::JobSystemThreadPool> JobSystem;
		std::unordered_map<EntityId, JPH::BodyID> EntityBodies;
		std::unordered_map<BodyKey, JPH::BodyID, BodyKeyHash> BoneBodies;
		std::vector<BoneBodyRecord> BoneBodyList;
		std::vector<KinematicTarget> KinematicTargets;
		std::vector<JPH::Constraint*> Constraints;
		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		float FixedTimestep = 1.0f / 60.0f;
		int MaxSubSteps = 4;
		float Accumulator = 0.0f;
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

		impl->PhysicsSystem.Init(1024, 0, 1024, 1024,
			impl->BroadPhaseLayerInterface,
			impl->ObjectVsBroadPhaseLayerFilter,
			impl->ObjectLayerPairFilter);
		impl->PhysicsSystem.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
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

		for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
			destroy(record.Body);
		m_Impl->BoneBodies.clear();
		m_Impl->BoneBodyList.clear();
		m_Impl->GroupFilters.clear();
		m_Impl->KinematicTargets.clear();
		m_Impl->Accumulator = 0.0f;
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

		registry.EachEntity([&](EntityId entity) {
			auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body || !body->Enabled)
				return;

			const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
			const glm::vec3 position(entityWorld[3]);
			const glm::quat rotation = RotationGet(entityWorld);

			// Per-entity collision filter: connected bone bodies do not collide
			// with each other, while unconnected limbs may collide.
			const int subgroupCount = static_cast<int>(body->Colliders.size()) + 1;
			JPH::Ref<JPH::GroupFilterTable> groupFilter =
				new JPH::GroupFilterTable(static_cast<JPH::uint>((std::max)(2, subgroupCount)));
			// Colliders on one skeleton overlap at every bone pivot. Disable
			// self-collision within the ragdoll; constraints hold the chain together.
			const int colliderCount = static_cast<int>(body->Colliders.size());
			for (int first = 0; first < colliderCount; ++first)
			{
				groupFilter->DisableCollision(0,
					static_cast<JPH::CollisionGroup::SubGroupID>(first + 1));
				for (int second = first + 1; second < colliderCount; ++second)
				{
					groupFilter->DisableCollision(
						static_cast<JPH::CollisionGroup::SubGroupID>(first + 1),
						static_cast<JPH::CollisionGroup::SubGroupID>(second + 1));
				}
			}
			m_Impl->GroupFilters.push_back(groupFilter);

			auto applyCollisionGroup = [&](JPH::BodyCreationSettings& settings, int subgroup) {
				settings.mCollisionGroup.SetGroupFilter(groupFilter.GetPtr());
				settings.mCollisionGroup.SetGroupID(EntityIndex(entity));
				settings.mCollisionGroup.SetSubGroupID(
					static_cast<JPH::CollisionGroup::SubGroupID>(subgroup));
			};

			JPH::StaticCompoundShapeSettings compound;
			int entityColliderCount = 0;
			for (const ColliderData& collider : body->Colliders)
			{
				if (!collider.Enabled || collider.Target != ColliderTarget::Entity)
					continue;
				JPH::ShapeRefC child = ShapeCreate(collider);
				compound.AddShape(
					JPH::Vec3(collider.LocalPosition.x, collider.LocalPosition.y, collider.LocalPosition.z),
					QuatFromEulerDegrees(collider.LocalRotation),
					child.GetPtr());
				++entityColliderCount;
			}

			const bool ragdoll = body->Ragdoll;
			if (!ragdoll)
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
					applyCollisionGroup(settings, 0);
					if (dynamic)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
						settings.mMassPropertiesOverride.mMass = (std::max)(0.001f, body->Mass);
					}
					const JPH::BodyID bodyId = interface.CreateAndAddBody(settings,
						motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
					if (!bodyId.IsInvalid())
						m_Impl->EntityBodies.emplace(entity, bodyId);
				}
			}

			// Bone colliders follow the animated skeleton as kinematic bodies, or
			// simulate as dynamic ragdoll bodies when Ragdoll is enabled.
			int boneColliderCount = 0;
			double totalBoneVolume = 0.0;
			for (const ColliderData& collider : body->Colliders)
			{
				if (collider.Enabled && collider.Target == ColliderTarget::Bone)
				{
					++boneColliderCount;
					totalBoneVolume += ShapeVolumeGet(collider);
				}
			}
			const JPH::EMotionType boneMotion = ragdoll ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic;
			for (std::size_t index = 0; index < body->Colliders.size(); ++index)
			{
				const ColliderData& collider = body->Colliders[index];
				if (!collider.Enabled || collider.Target != ColliderTarget::Bone)
					continue;
				const glm::mat4 colliderWorld = PhysicsColliderWorldTransformGet(scene, assets, entity, index, &poseCache);
				const glm::vec3 colliderPosition(colliderWorld[3]);
				const glm::quat colliderRotation = RotationGet(colliderWorld);
				JPH::ShapeRefC shape = ShapeCreate(collider);
				JPH::BodyCreationSettings settings(
					shape.GetPtr(),
					JPH::RVec3(colliderPosition.x, colliderPosition.y, colliderPosition.z),
					JPH::Quat(colliderRotation.x, colliderRotation.y, colliderRotation.z, colliderRotation.w),
					boneMotion,
					1);
				settings.mFriction = body->Friction;
				settings.mRestitution = body->Restitution;
				settings.mGravityFactor = ragdoll ? body->GravityScale : 0.0f;
				settings.mUserData = entity;
				settings.mLinearDamping = 0.05f;
				settings.mAngularDamping = ragdoll ? 0.1f : 0.05f;
				if (ragdoll)
				{
					const float volumeMass = totalBoneVolume > 0.0000001
						? static_cast<float>(body->Mass * (ShapeVolumeGet(collider) / totalBoneVolume))
						: body->Mass / static_cast<float>((std::max)(1, boneColliderCount));
					settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
					settings.mMassPropertiesOverride.mMass = (std::max)(0.005f, volumeMass);
				}
				applyCollisionGroup(settings, static_cast<int>(index) + 1);
				const JPH::BodyID bodyId = interface.CreateAndAddBody(settings, JPH::EActivation::Activate);
				if (!bodyId.IsInvalid())
				{
					const BodyKey key{ entity, static_cast<int>(index) };
					m_Impl->BoneBodies.emplace(key, bodyId);
					m_Impl->BoneBodyList.push_back({ entity, static_cast<int>(index), bodyId });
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

		RUNE_DEBUG("Physics world rebuilt: {} bodies ({} entity, {} bone), {} constraints",
			BodyCountGet(), m_Impl->EntityBodies.size(), m_Impl->BoneBodies.size(), m_Impl->Constraints.size());
	}

	void PhysicsWorld::CreateConstraints(const Scene& scene)
	{
		const Registry& registry = scene.RegistryGet();
		const auto& lockInterface = m_Impl->PhysicsSystem.GetBodyLockInterfaceNoLock();

		auto bodyIdGet = [&](const PhysicsBodyRef& ref) -> JPH::BodyID {
			if (ref.Entity == InvalidEntityId)
				return JPH::BodyID();
			if (ref.Collider < 0)
			{
				const auto it = m_Impl->EntityBodies.find(ref.Entity);
				return it != m_Impl->EntityBodies.end() ? it->second : JPH::BodyID();
			}
			const auto it = m_Impl->BoneBodies.find(BodyKey{ ref.Entity, ref.Collider });
			return it != m_Impl->BoneBodies.end() ? it->second : JPH::BodyID();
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
				auto localAnchorToWorld = [](const JPH::RVec3& origin, const JPH::Quat& rotation, const glm::vec3& local) {
					const JPH::Vec3 offset = rotation * JPH::Vec3(local.x, local.y, local.z);
					return JPH::RVec3(origin.GetX() + offset.GetX(), origin.GetY() + offset.GetY(), origin.GetZ() + offset.GetZ());
				};
				const JPH::RVec3 anchorA = localAnchorToWorld(posA, rotA, constraint.LocalAnchorA);
				const JPH::RVec3 anchorB = localAnchorToWorld(posB, rotB, constraint.LocalAnchorB);

				JPH::Vec3 axis = rotA * JPH::Vec3(constraint.Axis.x, constraint.Axis.y, constraint.Axis.z);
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
					created = settings.Create(*bodyA, *bodyB);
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
					created = settings.Create(*bodyA, *bodyB);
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
					created = settings.Create(*bodyA, *bodyB);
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
		m_Impl->KinematicTargets.clear();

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

		for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
		{
			if (!registry.Alive(record.Entity))
				continue;
			const auto* bodyComponent = registry.TryGet<RigidBodyComponent>(record.Entity);
			if (!bodyComponent || !bodyComponent->Enabled || bodyComponent->Ragdoll)
				continue;
			const glm::mat4 world = PhysicsColliderWorldTransformGet(
				scene, assets, record.Entity, static_cast<std::size_t>(record.Collider), &poseCache);
			const glm::vec3 position(world[3]);
			const glm::quat rotation = RotationGet(world);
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

		// Ragdoll sync: convert simulated dynamic bone collider body poses back into
		// local joint transforms on the entity's AnimationComponent. The renderer and
		// bone-collider evaluation then share the same resolved skeleton pose.
		registry.EachEntity([&](EntityId entity) {
			auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body || !body->Enabled || !body->Ragdoll)
				return;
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

			const AssetId clipId = animation->Animation != INVALID_ASSET_ID
				? animation->Animation
				: model->primaryAnimationId;
			const AnimationAsset* clip = assets.AnimationTryGet(clipId);

			struct DynamicGroup
			{
				const SkeletonAsset* Skeleton = nullptr;
				std::vector<std::pair<int, glm::mat4>> JointWorlds;
			};
			std::vector<DynamicGroup> groups;

			for (const BoneBodyRecord& record : m_Impl->BoneBodyList)
			{
				if (record.Entity != entity || record.Collider < 0 ||
					record.Collider >= static_cast<int>(body->Colliders.size()))
					continue;
				const ColliderData& collider = body->Colliders[static_cast<std::size_t>(record.Collider)];
				if (!collider.Enabled || collider.Target != ColliderTarget::Bone)
					continue;

				BoneColliderAttachment attachment{};
				if (!BoneColliderAttachmentGet(scene, assets, entity,
					static_cast<std::size_t>(record.Collider), attachment) ||
					!attachment.Skeleton || attachment.JointIndex < 0)
					continue;

				JPH::RVec3 position;
				JPH::Quat rotation;
				interface.GetPositionAndRotation(record.Body, position, rotation);
				const glm::quat worldRotation(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ());
				const glm::mat4 bodyWorld =
					glm::translate(glm::mat4(1.0f), glm::vec3(position.GetX(), position.GetY(), position.GetZ())) *
					glm::mat4_cast(worldRotation);
				const glm::mat4 modelToWorld = attachment.EntityWorld * attachment.MeshLocal;
				// colliderWorld = modelToWorld * jointWorld * colliderLocal
				const glm::mat4 jointWorld =
					glm::inverse(modelToWorld) * bodyWorld * glm::inverse(attachment.ColliderLocal);

				auto groupIt = std::find_if(groups.begin(), groups.end(),
					[&](const DynamicGroup& group) { return group.Skeleton == attachment.Skeleton; });
				if (groupIt == groups.end())
				{
					groups.push_back(DynamicGroup{ attachment.Skeleton, {} });
					groupIt = groups.end() - 1;
				}
				groupIt->JointWorlds.emplace_back(attachment.JointIndex, jointWorld);
			}

			// Rebuild the simulated pose from scratch so removed/disconnected
			// colliders never leave stale local overrides behind.
			animation->BoneOverrides.clear();
			animation->BoneOverrides.reserve(body->Colliders.size());

			for (const DynamicGroup& group : groups)
			{
				const SkeletonAsset* skeleton = group.Skeleton;
				if (!skeleton)
					continue;
				std::vector<glm::mat4> baseWorlds;
				EvaluateSkeletonJointWorldMatrices(*skeleton, clip, animation->Time, nullptr, baseWorlds);
				if (baseWorlds.empty())
					continue;

				std::vector<glm::mat4> worlds = baseWorlds;
				std::vector<std::uint8_t> dynamicJoint(skeleton->joints.size(), 0);
				std::vector<glm::mat4> dynamicWorld(skeleton->joints.size());
				for (const auto& [jointIndex, jointWorld] : group.JointWorlds)
				{
					if (jointIndex >= 0 && jointIndex < static_cast<int>(skeleton->joints.size()))
					{
						dynamicJoint[static_cast<std::size_t>(jointIndex)] = 1;
						dynamicWorld[static_cast<std::size_t>(jointIndex)] = jointWorld;
					}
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
						animation->BoneOverrides.push_back(BoneTransformOverride{
							static_cast<std::uint32_t>(jointIndex), localTransform, true });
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
}
