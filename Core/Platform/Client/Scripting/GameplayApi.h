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
	void* UserData;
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
