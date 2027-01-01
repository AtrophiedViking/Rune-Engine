#pragma once
#include "GameplayApi.h"
#include "../ECS/Resource/Scene.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Rune
{
	class PhysicsWorld;

	// Loads a project's native C++ gameplay module (<project>/Build/Gameplay.dll
	// or libGameplay.so) through the pure C ABI in GameplayApi.h and hot-reloads
	// it when the file on disk changes: the new binary is copied to a temporary
	// file, loaded alongside the old module and swapped in after its entry point
	// validates, so the compiler can overwrite the module while it is in use.
	//
	// Entities attach native behaviors by name through ScriptComponent::Behaviors.
	// While playing, each attached behavior receives OnStart, OnUpdate and
	// OnDestroy; a hot reload tears the old module down and starts the new
	// behaviors again on the same entities.
	class GameplayModule
	{
	public:
		GameplayModule();
		~GameplayModule();

		GameplayModule(const GameplayModule&) = delete;
		GameplayModule& operator=(const GameplayModule&) = delete;

		bool Load(const std::filesystem::path& dllPath);
		void Unload();
		// True while a module is loaded.
		bool IsLoaded() const;
		const std::filesystem::path& DllPathGet() const;
		std::string LastErrorGet() const;

		// Polls the DLL file timestamp and reloads it when a new build is on disk.
		// Returns true when a reload happened.
		bool PollHotReload();

		bool HasBehavior(const std::string& name) const;
		std::vector<std::string> BehaviorNamesGet() const;

		// Play session lifecycle. Entities whose ScriptComponent lists a loaded
		// behavior receive lifecycle callbacks until EndPlay.
		void BeginPlay(Scene& scene);
		void EndPlay();
		void Update(float deltaTime);
		bool IsPlaying() const;
		void SetPhysicsWorld(PhysicsWorld* physics);

		// Default location the editor/player looks for the project's gameplay
		// module: <project>/Build/Gameplay.dll (Windows) or libGameplay.so (Linux).
		static std::filesystem::path DefaultDllPathGet(const std::filesystem::path& projectDirectory = {});

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
