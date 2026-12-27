#pragma once
#include "Entity.h"
#include "Assets/AssetTypes.h"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace Rune
{
	struct NameComponent
	{
		std::string Name = "Entity";
	};

	struct TransformComponent
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Rotation{ 0.0f }; // Euler degrees
		glm::vec3 Scale{ 1.0f };
	};

	struct HierarchyComponent
	{
		EntityId Parent = InvalidEntityId;
		std::vector<EntityId> Children;
	};

	struct CameraComponent
	{
		float FieldOfView = 60.0f;
		float NearClip = 0.1f;
		float FarClip = 1000.0f;
		bool Primary = true;
	};

	struct LightComponent
	{
		glm::vec3 Direction{ -0.5f, -1.0f, -0.3f };
		glm::vec3 Color{ 1.0f };
		float Intensity = 1.0f;
	};

	struct MaterialOverride
	{
		AssetId Material = INVALID_ASSET_ID;
		MaterialAsset Value;
	};

	struct MeshComponent
	{
		// Model asset ID. The model owns one or more MeshAssets and materials.
		AssetId Model = INVALID_ASSET_ID;
		bool Visible = true;
		std::vector<MaterialOverride> MaterialOverrides;
	};

	struct AnimationComponent
	{
		AssetId Animation = INVALID_ASSET_ID; // INVALID falls back to the mesh's primary clip.
		float Time = 0.0f;
		float Speed = 1.0f;
		bool Loop = true;
		bool Playing = true;
		std::vector<BoneTransformOverride> BoneOverrides;
	};

	// Scripts attached to an entity. Scripts are Lua script assets executed by
	// LuaScriptRuntime; Behaviors are native C++ gameplay behaviors registered by
	// Gameplay.dll and dispatched by GameplayModule. Both can be added and removed
	// from the Scene Graph entity context menu.
	struct ScriptComponent
	{
		std::vector<AssetId> Scripts;
		std::vector<std::string> Behaviors;

		bool Empty() const { return Scripts.empty() && Behaviors.empty(); }
	};

	enum class RigidBodyType
	{
		Static,
		Kinematic,
		Dynamic,
	};

	enum class ColliderType
	{
		Box,
		Sphere,
		Capsule,
	};

	enum class ColliderTarget
	{
		Entity,
		Bone,
	};

	struct ColliderData
	{
		std::string Name = "Collider";
		ColliderTarget Target = ColliderTarget::Entity;
		int SkeletonSlot = 0;
		int BoneIndex = -1;
		ColliderType Shape = ColliderType::Box;
		glm::vec3 ShapeSize{ 1.0f };
		float Radius = 0.5f;
		float Height = 1.0f;
		glm::vec3 LocalPosition{ 0.0f };
		glm::vec3 LocalRotation{ 0.0f }; // Euler degrees
		bool Enabled = true;
	};

	enum class ConstraintType
	{
		Fixed,
		Point,
		Hinge,
		Slider,
		SwingTwist,
	};

	struct PhysicsBodyRef
	{
		EntityId Entity = InvalidEntityId;
		// -1 = entity compound body, >= 0 = bone collider index on that entity.
		int Collider = -1;
	};

	struct PhysicsConstraint
	{
		std::string Name = "Constraint";
		ConstraintType Type = ConstraintType::Fixed;
		PhysicsBodyRef BodyA;
		PhysicsBodyRef BodyB;
		glm::vec3 LocalAnchorA{ 0.0f };
		glm::vec3 LocalAnchorB{ 0.0f };
		glm::vec3 Axis{ 1.0f, 0.0f, 0.0f };
		float LimitsMin = -180.0f;
		float LimitsMax = 180.0f;
		float ConeAngle = 45.0f;
		float Friction = 0.0f;
		int Priority = 0;
		bool Enabled = true;
	};

	// Entity colliders form a compound Jolt body. Bone colliders follow the
	// animated skeleton as kinematic bodies unless Ragdoll is enabled, in which
	// case they simulate as dynamic bodies and drive the skeleton pose.
	struct RigidBodyComponent
	{
		RigidBodyType Motion = RigidBodyType::Dynamic;
		float Mass = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float GravityScale = 1.0f;
		bool Enabled = true;
		bool Ragdoll = false;
		std::vector<ColliderData> Colliders;
		std::vector<PhysicsConstraint> Constraints;
	};
}
