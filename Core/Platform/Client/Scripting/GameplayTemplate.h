#pragma once

// Starter source emitted into a new project's Source/Gameplay.cpp.
// The engine's GameplayApi.h stays in the engine repository and is supplied to
// the compiler as an include directory; no engine files are copied into the
// project. Built modules are written to <project>/Build/.
namespace Rune
{
	inline constexpr const char* GameplayProjectSourceTemplate = R"RUNE_CPP(
// Project-scoped native C++ gameplay module for Rune Engine.
// Attach the behaviors below to entities from the Scene Graph context menu.
// Build from the editor (Script Editor > C++ Gameplay > Build Gameplay); the
// compiled module is written to Build/ and hot-reloaded by the engine.
// GameplayApi.h and engine headers are provided by the engine include paths,
// and the module links the engine shared library (Core.lib/Core.dll or
// libCore.so); no engine files are copied into this project folder.
#include "GameplayApi.h"
#include "Platform/RunePlatform.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace
{
	std::uint64_t g_Tick = 0;

	struct BobState
	{
		float BaseY = 0.0f;
		float Phase = 0.0f;
	};

	std::unordered_map<std::uint64_t, BobState> g_BobStates;

	void ModuleLog(const RuneGameplayHost* Host, int Level, const char* Message)
	{
		if (Host && Host->Log)
			Host->Log(Level, Message);
	}

	void EntityLog(const RuneGameplayHost* Host, const char* Behavior, const char* Event, std::uint64_t Entity)
	{
		char buffer[192];
		std::snprintf(buffer, sizeof(buffer), "%s: %s entity %llu", Behavior, Event,
			static_cast<unsigned long long>(Entity));
		ModuleLog(Host, RUNE_GAMEPLAY_LOG_INFO, buffer);
	}

	// ---- Spin -------------------------------------------------------------
	// Rotates the entity around its vertical (Y) axis at 120 degrees/second.

	void SpinStart(std::uint64_t Entity, const RuneGameplayHost* Host)
	{
		EntityLog(Host, "Spin", "onStart", Entity);
	}

	void SpinUpdate(std::uint64_t Entity, float DeltaTime, const RuneGameplayHost* Host)
	{
		if (!Host || !Host->TransformGet || !Host->TransformSet)
			return;
		float position[3] = {};
		float rotation[3] = {};
		float scale[3] = {};
		if (!Host->TransformGet(Entity, position, rotation, scale))
			return;
		rotation[1] += 120.0f * DeltaTime;
		Host->TransformSet(Entity, position, rotation, scale);
	}

	void SpinDestroy(std::uint64_t Entity, const RuneGameplayHost* Host)
	{
		EntityLog(Host, "Spin", "onDestroy", Entity);
	}

	// ---- Bob --------------------------------------------------------------
	// Gently bobs the entity vertically around its starting height.

	void BobStart(std::uint64_t Entity, const RuneGameplayHost* Host)
	{
		BobState state;
		if (Host && Host->TransformGet)
		{
			float position[3] = {};
			float rotation[3] = {};
			float scale[3] = {};
			if (Host->TransformGet(Entity, position, rotation, scale))
				state.BaseY = position[1];
		}
		state.Phase = static_cast<float>((Entity % 17) * 0.35);
		g_BobStates[Entity] = state;
		EntityLog(Host, "Bob", "onStart", Entity);
	}

	void BobUpdate(std::uint64_t Entity, float DeltaTime, const RuneGameplayHost* Host)
	{
		(void)DeltaTime;
		if (!Host || !Host->TransformGet || !Host->TransformSet)
			return;
		const auto found = g_BobStates.find(Entity);
		if (found == g_BobStates.end())
			return;
		float position[3] = {};
		float rotation[3] = {};
		float scale[3] = {};
		if (!Host->TransformGet(Entity, position, rotation, scale))
			return;
		const double time = Host->TimeGet ? Host->TimeGet() : 0.0;
		position[1] = found->second.BaseY + static_cast<float>(std::sin(time * 2.0 + found->second.Phase)) * 0.15f;
		Host->TransformSet(Entity, position, rotation, scale);
	}

	void BobDestroy(std::uint64_t Entity, const RuneGameplayHost* Host)
	{
		g_BobStates.erase(Entity);
		EntityLog(Host, "Bob", "onDestroy", Entity);
	}

	const RuneGameplayBehavior g_Behaviors[] = {
		{ "Spin", &SpinStart, &SpinUpdate, &SpinDestroy },
		{ "Bob", &BobStart, &BobUpdate, &BobDestroy },
	};

	const RuneGameplayBehavior* BehaviorGet(std::uint32_t index)
	{
		if (index >= static_cast<std::uint32_t>(sizeof(g_Behaviors) / sizeof(g_Behaviors[0])))
			return nullptr;
		return &g_Behaviors[index];
	}

	void ModuleInitialize(const RuneGameplayHost* Host)
	{
		g_BobStates.clear();
		g_Tick = 0;
		const char* platform = Rune::Platform::NameGet();
		char buffer[192];
		std::snprintf(buffer, sizeof(buffer), "Gameplay module initialized (%s, built %s %s, %u behaviors)",
			platform ? platform : "Unknown", __DATE__, __TIME__,
			static_cast<unsigned>(sizeof(g_Behaviors) / sizeof(g_Behaviors[0])));
		ModuleLog(Host, RUNE_GAMEPLAY_LOG_INFO, buffer);
	}

	void ModuleShutdown()
	{
		g_BobStates.clear();
	}

	void ModuleUpdate(float DeltaTime)
	{
		(void)DeltaTime;
		++g_Tick;
	}

	const RuneGameplayModule g_Module = {
		RUNE_GAMEPLAY_ABI_VERSION,
		static_cast<std::uint32_t>(sizeof(g_Behaviors) / sizeof(g_Behaviors[0])),
		&BehaviorGet,
		&ModuleInitialize,
		&ModuleShutdown,
		&ModuleUpdate,
	};
}

extern "C" const RuneGameplayModule* RuneGameplayEntry(std::uint32_t HostAbiVersion, const RuneGameplayHost* Host)
{
	if (HostAbiVersion != RUNE_GAMEPLAY_ABI_VERSION || !Host)
		return nullptr;
	return &g_Module;
}
)RUNE_CPP";
}
