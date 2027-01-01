#pragma once
#include "../Assets/AssetRegistry.h"
#include "../ECS/Resource/Scene.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace Rune
{
	class PhysicsWorld;

	// Embedded Lua runtime (Lua 5.4 + sol2). Entity scripts are .lua files loaded
	// from AssetRegistry; each file returns a table with optional methods:
	//
	//   local Script = {}
	//   function Script:onStart() ... end          -- self is the per-entity instance
	//   function Script:onUpdate(dt) ... end       -- self.entity is the EntityId
	//   function Script:onDestroy() ... end
	//   return Script
	//
	// The host exposes a `rune` library: rune.log/warn/error, rune.getPosition/
	// setPosition, rune.getRotation/setRotation (Euler degrees), rune.getScale/
	// setScale, rune.findEntity(name), rune.getTime(), rune.getDeltaTime().
	//
	// While playing, changed .lua files on disk are recompiled automatically and
	// the script's entity instances are restarted with the new definition.
	class LuaScriptRuntime
	{
	public:
		LuaScriptRuntime();
		~LuaScriptRuntime();

		LuaScriptRuntime(const LuaScriptRuntime&) = delete;
		LuaScriptRuntime& operator=(const LuaScriptRuntime&) = delete;

		void Initialize(AssetRegistry* assets);
		void Shutdown();
		bool IsInitialized() const;

		void BeginPlay(Scene& scene);
		void EndPlay();
		void Update(Scene& scene, float deltaTime);
		bool IsPlaying() const;
		void SetPhysicsWorld(PhysicsWorld* physics);

		// Drops all compiled definitions and instances; the next Update / BeginPlay
		// reloads them from disk.
		void ReloadAll();

		std::string LastErrorGet() const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
