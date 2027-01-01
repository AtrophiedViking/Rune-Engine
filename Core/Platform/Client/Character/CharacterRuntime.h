#pragma once
#include "ECS/Entity.h"
#include "ECS/Components.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace Rune
{
	class Scene;
	class AssetRegistry;
	class PhysicsWorld;
	struct SkeletonAsset;
	struct FollowCameraComponent;
	enum class CharacterMovementMode : std::uint8_t;
	enum class CharacterBodyShape : std::uint8_t;

	// Advances every enabled CharacterControllerComponent in the scene using
	// input actions (or script-provided external input), Jolt CharacterVirtual,
	// animation parameters, root motion and foot IK. cameraYawOverrideRadians
	// replaces the follow-camera yaw as the movement/facing basis (used by the
	// Rig Editor preview viewport). updateFollowCameras is false for previews so
	// scene cameras are never mutated by the Rig Editor's own camera.
	void CharacterControllersUpdate(Scene& scene, const AssetRegistry& assets,
		PhysicsWorld& physics, float deltaTime, bool updateFollowCameras = true,
		const float* cameraYawOverrideRadians = nullptr);
	bool CharacterControllerUpdateEntity(Scene& scene, const AssetRegistry& assets,
		PhysicsWorld& physics, EntityId entity, float deltaTime,
		const float* cameraYawOverrideRadians = nullptr);
	void CharacterFollowCamerasUpdate(Scene& scene, PhysicsWorld& physics, float deltaTime);

	// The follow camera targeting a character is the single source of camera
	// configuration. Ensure creates a dedicated primary camera when none is
	// already linked instead of repurposing an unrelated scene camera.
	FollowCameraComponent* CharacterFollowCameraFind(Scene& scene, EntityId character);
	const FollowCameraComponent* CharacterFollowCameraFind(const Scene& scene, EntityId character);
	FollowCameraComponent* CharacterFollowCameraEnsure(Scene& scene, EntityId character);
	// Fills in detected model heading offsets and migrates legacy follow camera
	// yaw for saved scenes that predate heading detection.
	void CharacterControllersNormalize(Scene& scene, const AssetRegistry& assets);

	// Script/runtime control helpers.
	bool CharacterInputSet(Scene& scene, EntityId entity, float moveX, float moveY, bool jump);
	bool CharacterJumpRequest(Scene& scene, EntityId entity);
	bool CharacterTeleport(Scene& scene, PhysicsWorld& physics, EntityId entity,
		const glm::vec3& worldPosition);
	bool CharacterEventConsume(Scene& scene, EntityId entity, std::string& outEvent);
	void CharacterEventsPush(Scene& scene, EntityId entity, const std::string& eventName);
	bool CharacterMovementModeSet(Scene& scene, EntityId entity, CharacterMovementMode mode);
	bool CharacterDropThroughRequest(Scene& scene, EntityId entity);
	bool CharacterExternalVelocityAdd(Scene& scene, EntityId entity, const glm::vec3& velocityDelta);
	void CharacterCameraShakeAdd(Scene& scene, EntityId character, float amplitude, float duration);
	bool CharacterHitReactionApply(Scene& scene, PhysicsWorld& physics, EntityId entity,
		const glm::vec3& impulseWorld, const std::string& solverName = std::string());
	bool CharacterGetUp(Scene& scene, EntityId entity, const std::string& solverName = std::string());

	// Portable character-preset library value.
	struct CharacterPresetConfig
	{
		std::string Name = "Custom";
		CharacterBodyShape Shape = CharacterBodyShape::Capsule;
		glm::vec3 BoxHalfExtents{ 0.35f, 0.9f, 0.35f };
		float Radius = 0.35f;
		float Height = 1.8f;
		float CenterOffset = 0.0f;
		float Mass = 70.0f;
		float GravityScale = 1.0f;
		float MaxSlopeDegrees = 50.0f;
		float StepHeight = 0.4f;
		float SnapToGround = 0.35f;
		float WalkSpeed = 2.2f;
		float RunSpeed = 5.0f;
		float SprintSpeed = 7.0f;
		float CrouchSpeed = 2.0f;
		float CrouchHeight = 1.1f;
		float LadderSpeed = 2.5f;
		float SwimSpeed = 3.0f;
		float FlySpeed = 6.0f;
		float SlideDeceleration = 6.0f;
		float JumpVelocity = 5.5f;
		int MaxJumpCount = 1;
		float RotationSpeed = 540.0f;
		bool VariableJumpHeight = true;
		float JumpReleaseGravityMultiplier = 2.5f;
		float InteractionDistance = 2.5f;
	};
	// Arbitrary-count foot IK entries (humanoid 2, quadruped/multi-leg 3+).
	int CharacterFootIkCount(const Scene& scene, EntityId entity);
	const CharacterFootIkConfig* CharacterFootIkConfigGet(const Scene& scene, EntityId entity, int index);
	// index == count appends a new entry; returns the stored index (or -1 on failure).
	int CharacterFootIkConfigSet(Scene& scene, EntityId entity, int index, const CharacterFootIkConfig& config);
	bool CharacterFootIkRemove(Scene& scene, EntityId entity, int index);
	bool CharacterFootIkStateGet(const Scene& scene, EntityId entity, int index, CharacterFootIkState& out);

	bool CharacterPresetCapture(const Scene& scene, EntityId entity, CharacterPresetConfig& out);
	bool CharacterPresetApply(Scene& scene, EntityId entity, const CharacterPresetConfig& preset);
	bool CharacterPresetSaveFile(const std::string& path, const CharacterPresetConfig& preset);
	bool CharacterPresetLoadFile(const std::string& path, CharacterPresetConfig& out);

	// Skeleton humanoid role detection from bone names (Mixamo, glTF and common
	// conventions). Fills role indices and marks profile.assigned.
	void SkeletonHumanoidAutoDetect(SkeletonAsset& skeleton);
	// Validates assigned humanoid roles: unassigned required roles, out-of-range
	// indices and duplicate bone assignments are reported in outIssues.
	bool SkeletonHumanoidValidate(const SkeletonAsset& skeleton, std::vector<std::string>& outIssues);

	enum class CharacterPreset
	{
		ThirdPerson,
		TopDown,
		SideScroller,
	};

	// One-click character setup: humanoid profile, controller + fitted capsule,
	// foot IK control bones/solvers, default input actions, heuristic animation
	// state machine from clip names, and a follow camera. Preset adjusts camera
	// and movement basis defaults.
	bool CharacterSetupEntity(Scene& scene, AssetRegistry& assets, EntityId entity,
		std::string& outReport, CharacterPreset preset = CharacterPreset::ThirdPerson);
	void CharacterAnimationPresetApply(Scene& scene, const AssetRegistry& assets,
		EntityId entity, int skeletonSlot);
}
