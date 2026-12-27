#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Rune
{
	// Discovers project-scoped C++ gameplay sources (<project>/Source) and builds
	// them into <project>/Build/Gameplay.dll (or libGameplay.so), linking the
	// compiled shared engine library (Core.lib/Core.dll or libCore.so) and
	// supplying the engine's public include directories. Engine headers and
	// binaries stay in the engine repository; no engine files are copied into the
	// project. The editor's Script Editor edits the project sources directly and
	// GameplayModule hot reloads the rebuilt module.
	class GameplayBuild
	{
	public:
		GameplayBuild();
		~GameplayBuild();

		GameplayBuild(const GameplayBuild&) = delete;
		GameplayBuild& operator=(const GameplayBuild&) = delete;

		// Engine repository root containing Core/Platform/Client/Scripting/GameplayApi.h.
		static std::filesystem::path EngineRootGet();
		static std::filesystem::path EngineApiDirectoryGet();
		// Directory containing the compiled engine shared library: <root>/Binaries/<platform>/<Config>/Core.
		static std::filesystem::path EngineLibraryDirectoryGet();
		// Engine library used when linking project modules: Core.lib (Windows import
		// library) or libCore.so (Linux shared library).
		static std::filesystem::path EngineLibraryPathGet();
		// Public engine include directories (engine headers, vendor headers, Vulkan).
		static std::vector<std::filesystem::path> EngineIncludeDirectoriesGet();
		static std::filesystem::path SourceDirectoryGet(const std::filesystem::path& projectDirectory);
		static std::filesystem::path ModulePathGet(const std::filesystem::path& projectDirectory);
		static std::vector<std::filesystem::path> SourceFilesGet(const std::filesystem::path& projectDirectory);
		static std::string BuildConfigurationGet();

		// Starts an asynchronous build of the project's Source files into its
		// Build folder. Returns false and fills error when a build is already
		// running, sources are missing, or the engine headers/toolchain cannot be found.
		bool Start(const std::filesystem::path& projectDirectory, std::string& error);
		bool IsRunning() const;
		// Call every frame. Returns true on the frame a build finishes, filling
		// success and the captured build log/error text.
		bool Poll(bool& success, std::string& log, std::string& error);

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
