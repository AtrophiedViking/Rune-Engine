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

	// Third-person follow camera. This component is the single owner of camera
	// framing and look input; CharacterControllerComponent only consumes Yaw
	// for camera-relative movement and optional camera-facing rotation.
	// Look input rotates Yaw/Pitch; the camera entity is moved every update.
	enum class FollowCameraMode : std::uint8_t
	{
		Follow,
		Shoulder,
		Aim,
		LockOn,
	};

	struct FollowCameraComponent
	{
		EntityId Target = InvalidEntityId;
		std::string ActionLook = "Look";
		std::string ActionAim = "Aim";
		FollowCameraMode Mode = FollowCameraMode::Follow;
		EntityId LockTarget = InvalidEntityId;
		float Distance = 4.5f;
		float PivotHeight = 1.4f;
		float HeightOffset = 0.0f;
		float ShoulderOffset = 0.65f;
		float AimDistanceScale = 0.68f;
		float BaseFov = 60.0f;
		float AimFov = 48.0f;
		float Fov = 60.0f;
		float Sensitivity = 120.0f;
		float MinPitch = -35.0f;
		float MaxPitch = 70.0f;
		float CollisionRadius = 0.2f;
		float Lag = 12.0f;
		std::uint32_t CollisionLayer = 0;
		std::uint32_t CollisionMask = 0xFFFFFFFFu;
		bool Collision = true;
		bool Enabled = true;
		glm::vec3 Offset{ 0.0f };
		float ShakeAmplitude = 0.0f;
		float ShakeFrequency = 24.0f;
		float ShakeTimeRemaining = 0.0f;
		float ShakeDuration = 0.0f;
		float ShakeElapsed = 0.0f;
		// Runtime-only orientation state.
		float Yaw = 0.0f;
		float Pitch = 12.0f;
		float CurrentDistance = -1.0f;
		float AimBlend = 0.0f;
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

	enum class AnimationParameterType
	{
		Bool,
		Float,
		Trigger,
	};

	struct AnimationParameter
	{
		std::string Name = "Parameter";
		AnimationParameterType Type = AnimationParameterType::Float;
		float Value = 0.0f;
		float DefaultValue = 0.0f;
	};

	enum class AnimationEventPayloadType : std::uint8_t
	{
		String,
		Float,
		Int,
		Bool,
		Vector2,
		Vector3,
	};

	enum class AnimationEventSourceType : std::uint8_t
	{
		StateTime,
		StateEnter,
		StateExit,
		TransitionStart,
		TransitionEnd,
		GraphEnter,
		GraphExit,
		Manual,
	};

	struct AnimationStateEvent
	{
		float Time = 0.0f;
		std::string Name;
		std::string Payload;
		AnimationEventPayloadType PayloadType = AnimationEventPayloadType::String;
		int Priority = 0;
		bool Enabled = true;
	};

	struct AnimationEventDefinition
	{
		std::string Name = "Event";
		AnimationEventPayloadType PayloadType = AnimationEventPayloadType::String;
		std::string DefaultPayload;
		std::string Description;
		int Priority = 0;
		bool Enabled = true;
		// Saved editor layout position on the Event Graph canvas.
		float GraphX = 0.0f;
		float GraphY = 0.0f;
	};

	// Dispatched event record. Active records are sorted by Priority (high first),
	// then Sequence (stable emission order). EventTrace keeps recent records.
	struct AnimationEventRecord
	{
		std::string Name;
		std::string Payload;
		AnimationEventPayloadType PayloadType = AnimationEventPayloadType::String;
		int Priority = 0;
		int Sequence = 0;
		AnimationEventSourceType Source = AnimationEventSourceType::StateTime;
		std::string SourceLabel;
		bool Consumed = false;
	};

	struct AnimationBlendNode
	{
		std::string Name = "Clip";
		AssetId Clip = INVALID_ASSET_ID;
		float X = 0.0f;
		float Y = 0.0f;
		float GraphX = 40.0f;
		float GraphY = 40.0f;
	};

	enum class AnimationTransitionCompare
	{
		Greater,
		Less,
		True,
		False,
		Trigger,
	};

	struct AnimationEventBinding
	{
		AnimationEventSourceType Source = AnimationEventSourceType::StateEnter;
		bool Enabled = true;
		std::string SourceState; // empty = any state for state enter/exit sources
		int TransitionIndex = -1; // -1 = any transition for transition sources
		std::string Event; // AnimationEventDefinition name
		float Time = 0.0f; // StateTime bindings only (seconds)
		bool UseCondition = false;
		std::string ConditionParameter;
		AnimationTransitionCompare ConditionCompare = AnimationTransitionCompare::True;
		float ConditionThreshold = 0.0f;
		bool UsePayloadOverride = false;
		std::string PayloadOverride;
	};

	enum class AnimationTransitionInterrupt
	{
		None,
		Source,
		Destination,
		Both,
	};

	enum class AnimationTransitionEasing
	{
		Linear,
		SmoothStep,
	};

	enum class AnimationRootMotionMode
	{
		None,
		Horizontal,
		Vertical,
		Full,
		RotationOnly,
	};

	struct AnimationTransitionCondition
	{
		std::string Parameter;
		AnimationTransitionCompare Compare = AnimationTransitionCompare::True;
		float Threshold = 0.0f;
	};

	struct AnimationState
	{
		std::string Name = "State";
		AssetId Clip = INVALID_ASSET_ID; // INVALID uses the model primary clip; bind pose when BindPose is set.
		AssetId SecondClip = INVALID_ASSET_ID; // Optional 1D blend clip (x=1 / 2D x+ y-).
		AssetId ThirdClip = INVALID_ASSET_ID; // Optional 2D blend clip (x- y+).
		AssetId FourthClip = INVALID_ASSET_ID; // Optional 2D blend clip (x+ y+).
		std::string BlendParameter;
		std::string BlendParameterY; // Non-empty enables 2D blend space.
		bool Loop = true;
		float Speed = 1.0f;
		std::string SpeedParameter; // Optional multiplier added from a float parameter.
		bool RootMotion = false;
		AnimationRootMotionMode RootMotionMode = AnimationRootMotionMode::Horizontal;
		bool RootMotionLockRotation = false;
		bool BindPose = false;
		std::vector<AnimationStateEvent> Events;
		// Optional arbitrary blend nodes; when non-empty this state blends all
		// nodes by inverse-distance weight in BlendParameter/BlendParameterY.
		std::vector<AnimationBlendNode> BlendNodes;
		// Visual state-graph position, editor metadata.
		float GraphX = 0.0f;
		float GraphY = 0.0f;
	};

	struct AnimationTransition
	{
		std::string FromState; // Empty = any state.
		std::string ToState;
		std::string Parameter;
		AnimationTransitionCompare Compare = AnimationTransitionCompare::True;
		float Threshold = 0.0f;
		float Duration = 0.2f;
		// Additional conditions. When non-empty these replace the legacy
		// Parameter/Compare/Threshold single condition.
		std::vector<AnimationTransitionCondition> Conditions;
		bool AllConditions = true;
		float ExitTime = -1.0f; // Normalized state time [0,1]; < 0 disables.
		float Offset = 0.0f; // Destination start time (normalized if <1, else seconds).
		AnimationTransitionInterrupt Interrupt = AnimationTransitionInterrupt::None;
		AnimationTransitionEasing Easing = AnimationTransitionEasing::Linear;
	};

	struct AnimationLayer
	{
		std::string Name = "Layer";
		AssetId Clip = INVALID_ASSET_ID;
		std::string BlendParameter;
		float Weight = 0.5f;
		bool Additive = true;
		bool Enabled = true;
		// Optional bone mask: root=-1 applies to the whole skeleton. Depth=-1
		// includes every descendant; 0 includes only the root bone.
		int MaskRootBone = -1;
		int MaskDepth = -1;
		// Optional painted per-bone mask (0/1). When non-empty it overrides
		// MaskRootBone/MaskDepth. BoneMask.size() matches the skeleton joints.
		std::vector<std::uint8_t> BoneMask;
	};

	struct AnimationComponent
	{
		AssetId Animation = INVALID_ASSET_ID; // INVALID falls back to the mesh's primary clip.
		float Time = 0.0f;
		float Speed = 1.0f;
		bool Loop = true;
		bool Playing = false;
		// BoneOverrides are author/script control overrides; PhysicsOverrides are
		// written by physical animation solvers each step.
		std::vector<BoneTransformOverride> BoneOverrides;
		std::vector<BoneTransformOverride> PhysicsOverrides;

		// Optional list-based state machine. When States is non-empty it drives
		// clip selection; otherwise the direct Animation/Time fields are used.
		std::vector<AnimationState> States;
		std::vector<AnimationTransition> Transitions;
		std::vector<AnimationParameter> Parameters;
		std::vector<AnimationLayer> Layers;
		// Event graph: graph-level typed event definitions and source->event edges.
		std::vector<AnimationEventDefinition> EventDefinitions;
		std::vector<AnimationEventBinding> EventBindings;
		float EventGraphPanX = 0.0f;
		float EventGraphPanY = 0.0f;
		float EventGraphZoom = 1.0f;
		std::string CurrentState;
		// Runtime-only crossfade and event state.
		std::string PreviousState;
		float PreviousTime = 0.0f;
		float TransitionElapsed = 0.0f;
		float TransitionDuration = 0.0f;
		AnimationTransitionEasing TransitionEasing = AnimationTransitionEasing::Linear;
		std::string PendingState;
		std::vector<std::string> ActiveEvents;
		std::vector<std::string> ActiveEventPayloads;
		std::vector<AnimationEventRecord> ActiveEventRecords;
		std::vector<AnimationEventRecord> EventTrace; // last 32 dispatched records
		int EventSequence = 0; // runtime-only monotonic dispatch sequence
		std::string EventLastState; // runtime-only: last state for enter/exit bindings
		bool EventGraphEntered = false;
		bool TransitionStartDispatched = false;
		int ActiveTransitionIndex = -1; // runtime-only: transition owning the crossfade
		std::vector<float> IkWeights;
		std::vector<std::uint8_t> IkEnabled;
		// Root motion produced this frame, consumed by the character controller.
		// CharacterRuntime clears it after applying it through collision.
		glm::vec3 PendingRootMotion{ 0.0f };
		float PendingRootYawDegrees = 0.0f;
		bool HasPendingRootMotion = false;
	};

	// A component exists for editing/overrides, but the loaded skeleton stays in
	// its bind/T pose until playback is enabled or the user scrubs Time.
	inline bool AnimationPoseActive(const AnimationComponent* animation)
	{
		return animation && (animation->Playing || animation->Time != 0.0f ||
			!animation->BoneOverrides.empty() || !animation->PhysicsOverrides.empty());
	}

	// Attached entity that follows a named socket on another entity's skeleton.
	struct SocketAttachmentComponent
	{
		EntityId Target = InvalidEntityId;
		int SkeletonSlot = 0;
		std::string Socket;
		glm::vec3 OffsetPosition{ 0.0f };
		glm::vec3 OffsetRotation{ 0.0f };
		glm::vec3 OffsetScale{ 1.0f };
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
		ConvexHull,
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
		bool IsSensor = false;
		std::uint32_t CollisionLayer = 0; // 0..31
		std::uint32_t CollisionMask = 0xFFFFFFFFu;
		// Convex hull source points in collider-local space, generated by fitting
		// the collider to a model or bone. Jolt builds the actual hull from these.
		std::vector<glm::vec3> HullPoints;
	};

	enum class PhysicsSolverType
	{
		Ragdoll,
		PhysicalAnimation,
	};

	struct PhysicsBoneOverride
	{
		int SkeletonSlot = 0;
		int BoneIndex = -1;
		float MassScale = 1.0f;
		float GravityScale = 1.0f;
		float LinearDamping = -1.0f;
		float AngularDamping = -1.0f;
		float DriveStrengthScale = 1.0f;
		bool CollisionEnabled = true;
		std::uint32_t CollisionLayer = 0xFFFFFFFFu; // 0xFFFFFFFF = use entity layer.
		std::uint32_t CollisionMask = 0xFFFFFFFFu;
	};

	// Per-entity physical animation solver. Ragdoll simulates the selected bone
	// branch freely; PhysicalAnimation drives those bones toward the animated/IK
	// target with spring-damper forces so active/partial rigs can blend with
	// animation. Bones outside the solver remain kinematic. Per-bone overrides
	// tune mass, gravity, damping, drive strength and collision per joint.
	struct PhysicsSolver
	{
		std::string Name = "Ragdoll Solver";
		PhysicsSolverType Type = PhysicsSolverType::Ragdoll;
		int SkeletonSlot = 0;
		int RootBone = -1; // -1 covers the whole skeleton in SkeletonSlot.
		int Depth = -1; // -1 covers all descendants; 0 covers root only.
		bool IncludeControlBones = true;
		bool Enabled = true;
		float GravityScale = 1.0f;
		float LinearDamping = 0.05f;
		float AngularDamping = 0.1f;
		float DriveStrength = 20.0f;
		float DriveDamping = 2.0f;
		float MaxDriveForce = 0.0f; // 0 = unlimited.
		std::vector<PhysicsBoneOverride> BoneOverrides;
	};

	enum class ConstraintType
	{
		Fixed,
		Point,
		Hinge,
		Slider,
		SwingTwist,
	};

	enum class PhysicsBodyKind
	{
		Entity,
		Bone,
	};

	struct PhysicsBodyRef
	{
		EntityId Entity = InvalidEntityId;
		PhysicsBodyKind Kind = PhysicsBodyKind::Entity;
		int SkeletonSlot = -1;
		int BoneIndex = -1;

		bool IsBone() const { return Kind == PhysicsBodyKind::Bone && BoneIndex >= 0; }
		bool IsValid() const { return Entity != InvalidEntityId; }
		bool operator==(const PhysicsBodyRef& other) const = default;

		static PhysicsBodyRef EntityTarget(EntityId entity)
		{
			return PhysicsBodyRef{ entity, PhysicsBodyKind::Entity, -1, -1 };
		}

		static PhysicsBodyRef BoneTarget(EntityId entity, int skeletonSlot, int boneIndex)
		{
			return PhysicsBodyRef{ entity, PhysicsBodyKind::Bone, skeletonSlot, boneIndex };
		}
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
		bool CollideConnected = false;
		bool MotorEnabled = false;
		float MotorFrequency = 4.0f;
		float MotorDamping = 1.0f;
		float MotorTarget = 0.0f; // hinge/twist degrees, slider meters
		float MotorMaxForce = 100.0f;
	};

	// Entity colliders form a compound Jolt body. Bone colliders follow the
	// animated skeleton as kinematic bodies unless a PhysicsSolver drives their
	// bone subtree dynamically and writes the result back into the skeleton pose.
	struct RigidBodyComponent
	{
		RigidBodyType Motion = RigidBodyType::Dynamic;
		float Mass = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float GravityScale = 1.0f;
		bool Enabled = true;
		bool OneWayPlatform = false;
		std::string SurfaceName = "Default";
		std::uint32_t CollisionLayer = 0; // 0..31
		std::uint32_t CollisionMask = 0xFFFFFFFFu;
		std::vector<PhysicsSolver> Solvers;
		std::vector<ColliderData> Colliders;
		std::vector<PhysicsConstraint> Constraints;
	};

	struct CharacterFootIkConfig
	{
		std::string Name = "Foot";
		bool Enabled = true;
		std::string FootBone;
		std::string ControlBone;
		std::string ChainRootBone;
		float RaycastDistance = 1.5f;
		float GroundOffset = 0.0f;
		float Weight = 1.0f;
		bool AlignToGround = true;
	};

	// Runtime-only per-entry result of the latest foot placement solve.
	struct CharacterFootIkState
	{
		bool Grounded = false;
		bool Applied = false;
		float Weight = 0.0f;
		glm::vec3 GroundPoint{ 0.0f };
		glm::vec3 GroundNormal{ 0.0f, 1.0f, 0.0f };
	};

	enum class CharacterFacingMode : std::uint8_t
	{
		None,
		Movement,
		Camera,
	};

	enum class CharacterBodyShape : std::uint8_t
	{
		Capsule,
		Sphere,
		Box,
	};

	enum class CharacterMovementMode : std::uint8_t
	{
		Grounded,
		Ladder,
		Swim,
		Fly,
		Slide,
	};

	// Persistent third-person character controller. Body shape/offset is
	// expressed in entity-local space with the origin at the feet. The runtime
	// owns velocity, grounded state and input-driven movement through Jolt
	// CharacterVirtual; scripts only need this component to control a character.
	struct CharacterControllerComponent
	{
		bool Enabled = true;
		CharacterBodyShape Shape = CharacterBodyShape::Capsule;
		glm::vec3 BoxHalfExtents{ 0.35f, 0.9f, 0.35f };
		CharacterMovementMode MovementMode = CharacterMovementMode::Grounded;
		float Radius = 0.35f;
		float Height = 1.8f;
		float CenterOffset = 0.0f;
		float Mass = 70.0f;
		float GravityScale = 1.0f;
		float MaxSlopeDegrees = 50.0f;
		float StepHeight = 0.4f;
		float SnapToGround = 0.35f;
		float SkinWidth = 0.02f;
		std::uint32_t CollisionLayer = 1;
		std::uint32_t CollisionMask = 0xFFFFFFFFu;
		float WalkSpeed = 2.2f;
		float RunSpeed = 5.0f;
		float SprintSpeed = 7.0f;
		float CrouchSpeed = 2.0f;
		float LadderSpeed = 2.5f;
		float SwimSpeed = 3.0f;
		float FlySpeed = 6.0f;
		float SlideSpeed = 9.0f;
		float SlideDeceleration = 6.0f;
		float CrouchHeight = 1.1f;
		float Acceleration = 20.0f;
		float Deceleration = 25.0f;
		float AirControl = 0.35f;
		float RotationSpeed = 540.0f;
		CharacterFacingMode FacingMode = CharacterFacingMode::Movement;
		float JumpVelocity = 5.5f;
		int MaxJumpCount = 1;
		float CoyoteTime = 0.12f;
		float JumpBuffer = 0.15f;
		bool VariableJumpHeight = true;
		float JumpReleaseGravityMultiplier = 2.5f;
		float InteractionDistance = 2.5f;
		float PushStrength = 100.0f;
		bool EnableRootMotion = false;
		float RootMotionScale = 1.0f;
		bool UseInput = true;
		bool CameraRelative = true;
		// Input actions consumed when UseInput is enabled.
		std::string ActionMove = "Move";
		std::string ActionJump = "Jump";
		std::string ActionSprint = "Sprint";
		std::string ActionCrouch = "Crouch";
		std::string ActionSlide = "Slide";
		std::string ActionDropThrough = "DropThrough";
		std::string ActionInteract = "Interact";
		// Animation parameters driven automatically every update.
		bool DriveAnimationParameters = true;
		std::string ParamSpeed = "Speed";
		std::string ParamGrounded = "Grounded";
		std::string ParamVerticalVelocity = "VerticalVelocity";
		std::string ParamJump = "Jump";
		std::string ParamCrouch = "Crouch";
		std::string ParamMoveX = "MoveX";
		std::string ParamMoveY = "MoveY";
		// Persistent foot IK setup. A control bone targeted by a Two Bone/CCD
		// IK solver is repositioned to the ground hit each update.
		bool FootIkEnabled = true;
		// Arbitrary number of foot/end-effector IK targets (humanoid 2, quadruped 4+).
		std::vector<CharacterFootIkConfig> FootIkEntries;
		std::vector<CharacterFootIkState> FootIkStates; // runtime-only
		// Rig association. Camera configuration and follow behavior live on the
		// linked FollowCameraComponent entity.
		int SkeletonSlot = 0;
		// Models whose local forward is not -Z (typically glTF +Z facing) store
		// the heading offset detected from the humanoid bind pose.
		float ModelForwardYawOffsetDegrees = 0.0f;
		bool ModelForwardOffsetAssigned = false;
		// Runtime state (not persisted).
		glm::vec3 Velocity{ 0.0f };
		glm::vec3 GroundNormal{ 0.0f, 1.0f, 0.0f };
		glm::vec3 GroundVelocity{ 0.0f };
		glm::vec3 GroundAngularVelocity{ 0.0f };
		float GroundVelocityY = 0.0f;
		float GroundFriction = 0.5f;
		glm::vec3 SlideDirection{ 0.0f };
		float SlideSpeedCurrent = 0.0f;
		glm::vec3 ExternalVelocity{ 0.0f };
		EntityId GroundEntity = InvalidEntityId;
		EntityId LastInteractEntity = InvalidEntityId;
		std::string GroundSurface = "Default";
		bool Grounded = false;
		bool WasGrounded = false;
		bool OnSteepSlope = false;
		bool WallHit = false;
		bool Crouching = false;
		bool CrouchBlocked = false;
		bool WasCrouchingBlocked = false;
		bool Jumping = false;
		bool Sliding = false;
		bool DropThroughRequested = false;
		float DropThroughTimer = 0.0f;
		int JumpCount = 0;
		float CoyoteTimer = 0.0f;
		float JumpBufferTimer = 0.0f;
		float ExternalInputX = 0.0f;
		float ExternalInputY = 0.0f;
		bool ExternalJumpRequested = false;
		std::vector<std::string> Events;
	};
}
