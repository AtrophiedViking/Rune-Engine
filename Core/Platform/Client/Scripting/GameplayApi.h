#pragma once
#include <stdint.h>

// Pure C ABI shared between the engine host and hot-reloadable gameplay DLLs.
// Keep this header free of engine/C++ types so the DLL can be rebuilt and
// reloaded independently while the editor or player keeps running.

#if defined(_WIN32)
	#define RUNE_GAMEPLAY_EXPORT __declspec(dllexport)
#else
	#define RUNE_GAMEPLAY_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define RUNE_GAMEPLAY_ABI_VERSION 1u
#define RUNE_GAMEPLAY_ENTRY_NAME "RuneGameplayEntry"

enum RuneGameplayLogLevel
{
	RUNE_GAMEPLAY_LOG_INFO = 0,
	RUNE_GAMEPLAY_LOG_WARN = 1,
	RUNE_GAMEPLAY_LOG_ERROR = 2,
};

typedef struct RuneGameplayHost
{
	uint32_t Size;
	void (*Log)(int Level, const char* Message);
	// Transform values use Euler degrees for rotation, matching TransformComponent.
	int (*TransformGet)(uint64_t Entity, float OutPosition[3], float OutRotationDegrees[3], float OutScale[3]);
	int (*TransformSet)(uint64_t Entity, const float InPosition[3], const float InRotationDegrees[3], const float InScale[3]);
	int (*EntityFind)(const char* Name, uint64_t* OutEntity);
	double (*TimeGet)(void);
	// Input actions (see InputSystem): Component is the Axis2D component (0=X,1=Y).
	float (*InputActionGet)(const char* Name, int Component);
	int (*InputActionPressed)(const char* Name);
	int (*InputConsumeTrigger)(const char* Name);
	// Animation controller / rig / socket runtime access.
	int (*AnimationParameterSet)(uint64_t Entity, const char* Name, float Value);
	int (*AnimationStateSet)(uint64_t Entity, const char* State, float Duration);
	int (*AnimationTriggerFire)(uint64_t Entity, const char* Name);
	int (*AnimationEventConsume)(uint64_t Entity, char* OutEvent, int OutSize);
	int (*ControlBoneSetLocal)(uint64_t Entity, int SkeletonSlot, const char* Bone,
		const float Position[3], const float RotationDegrees[3]);
	int (*BoneWorldGet)(uint64_t Entity, int SkeletonSlot, const char* Bone,
		float OutPosition[3], float OutRotationDegrees[3]);
	int (*SocketGet)(uint64_t Entity, int SkeletonSlot, const char* Socket,
		float OutPosition[3], float OutRotationDegrees[3], float OutScale[3]);
	int (*SocketAttach)(uint64_t Entity, uint64_t RigEntity, int SkeletonSlot, const char* Socket,
		const float OffsetPosition[3], const float OffsetRotationDegrees[3]);
	// Physics runtime control and gameplay helpers.
	int (*PhysicsSolverSet)(uint64_t Entity, const char* SolverName, int Enabled, float Strength);
	int (*PhysicsImpulseApply)(uint64_t Entity, int SkeletonSlot, const char* BoneOrNull,
		const float Impulse[3]);
	int (*PhysicsContactCountGet)(void);
	int (*PhysicsContactGet)(int Index, uint64_t* OutEntityA, int* OutSkeletonSlotA, int* OutBoneA,
		uint64_t* OutEntityB, int* OutSkeletonSlotB, int* OutBoneB,
		float OutPoint[3], float OutNormal[3], float* OutImpulse, int* OutSensor);
	int (*CharacterMove)(uint64_t Entity, const float Displacement[3], float DeltaTime);
	int (*PhysicsRaycast)(const float Origin[3], const float Direction[3], float MaxDistance,
		uint64_t IgnoreEntity, float OutPoint[3], float OutNormal[3], float* OutDistance,
		uint64_t* OutEntity, int* OutSkeletonSlot, int* OutBone);
	int (*FootPlacementSolve)(uint64_t Entity, int SkeletonSlot, const char* FootBone,
		const char* ControlBone, float MaxDistance, float GroundOffset);
	// Character controller runtime.
	int (*CharacterInputSet)(uint64_t Entity, float MoveX, float MoveY, int Jump);
	int (*CharacterJump)(uint64_t Entity);
	int (*CharacterTeleport)(uint64_t Entity, float X, float Y, float Z);
	int (*CharacterEventConsume)(uint64_t Entity, char* OutEvent, int OutSize);
	// Input contexts and runtime rebinding.
	int (*InputContextSet)(const char* Name, int Enabled);
	int (*InputContextGet)(const char* Name);
	int (*InputActionEnabledSet)(const char* Name, int Enabled);
	int (*InputActionRebind)(const char* Name, int BindingIndex, int SourceType, int Code, int Component);
	void* UserData;
	// Appended after UserData so existing modules keep compatible offsets.
	int (*CharacterMovementModeSet)(uint64_t Entity, int Mode);
	int (*CharacterDropThrough)(uint64_t Entity);
	int (*CharacterExternalVelocityAdd)(uint64_t Entity, const float Delta[3]);
	int (*CharacterCameraShake)(uint64_t Entity, float Amplitude, float Duration);
	int (*PhysicsSphereCast)(const float Origin[3], float Radius, const float Direction[3],
		float MaxDistance, uint64_t IgnoreEntity, float OutPoint[3], float OutNormal[3],
		float* OutDistance, uint64_t* OutEntity);
	int (*PhysicsCapsuleCast)(const float Origin[3], float Radius, float Height,
		const float Direction[3], float MaxDistance, uint64_t IgnoreEntity, float OutPoint[3],
		float OutNormal[3], float* OutDistance, uint64_t* OutEntity);
	int (*PhysicsOverlapSphere)(const float Origin[3], float Radius, uint64_t IgnoreEntity,
		uint64_t* OutEntities, int MaxEntities);
	int (*AnimationEventConsumeData)(uint64_t Entity, char* OutEvent, int EventSize,
		char* OutPayload, int PayloadSize);
	int (*InputDeviceProfileSet)(const char* Profile);
	int (*InputBindingConflictGet)(const char* ActionName, int BindingIndex);
	int (*CharacterHitReaction)(uint64_t Entity, const float Impulse[3], const char* SolverName);
	int (*CharacterGetUp)(uint64_t Entity, const char* SolverName);
	int (*CharacterFootIkCount)(uint64_t Entity);
	int (*CharacterFootIkConfigGet)(uint64_t Entity, int Index, char* OutName, int NameSize,
		char* OutFootBone, int FootBoneSize, char* OutControlBone, int ControlBoneSize,
		char* OutChainRootBone, int ChainRootBoneSize, float* OutRaycastDistance,
		float* OutGroundOffset, float* OutWeight, int* OutEnabled, int* OutAlignToGround);
	// Index == count appends. Returns stored index, or -1 on failure.
	int (*CharacterFootIkConfigSet)(uint64_t Entity, int Index, const char* Name, const char* FootBone,
		const char* ControlBone, const char* ChainRootBone, float RaycastDistance,
		float GroundOffset, float Weight, int Enabled, int AlignToGround);
	int (*CharacterFootIkStateGet)(uint64_t Entity, int Index, float OutGroundPoint[3],
		float OutGroundNormal[3], int* OutGrounded, int* OutApplied, float* OutWeight);
	int (*AnimationEventEmit)(uint64_t Entity, const char* Name, const char* Payload);
	int (*AnimationEventConsumeRecord)(uint64_t Entity, char* OutEvent, int EventSize,
		char* OutPayload, int PayloadSize, int* OutType, int* OutPriority, int* OutSource);
} RuneGameplayHost;

// A native gameplay behavior. Entities attach behaviors by name through
// ScriptComponent::Behaviors; the host calls these callbacks while playing and
// again after a DLL hot reload.
typedef struct RuneGameplayBehavior
{
	const char* Name;
	void (*OnStart)(uint64_t Entity, const RuneGameplayHost* Host);
	void (*OnUpdate)(uint64_t Entity, float DeltaTime, const RuneGameplayHost* Host);
	void (*OnDestroy)(uint64_t Entity, const RuneGameplayHost* Host);
} RuneGameplayBehavior;

typedef struct RuneGameplayModule
{
	uint32_t AbiVersion;
	uint32_t BehaviorCount;
	const RuneGameplayBehavior* (*BehaviorGet)(uint32_t Index);
	void (*Initialize)(const RuneGameplayHost* Host);
	void (*Shutdown)(void);
	// Optional global per-frame tick, called before per-entity behavior updates.
	void (*Update)(float DeltaTime);
} RuneGameplayModule;

typedef const RuneGameplayModule* (*RuneGameplayEntryFn)(uint32_t HostAbiVersion, const RuneGameplayHost* Host);

RUNE_GAMEPLAY_EXPORT const RuneGameplayModule* RuneGameplayEntry(uint32_t HostAbiVersion, const RuneGameplayHost* Host);

#ifdef __cplusplus
}
#endif
