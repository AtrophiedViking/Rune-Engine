#pragma once
#include <filesystem>
#include <string>

// Shared cross-platform helpers used by both the client and headless builds.
// Keep OS-specific includes inside RunePlatform.cpp so gameplay/editor code can
// include this header on any platform.

#if defined(_WIN32)
	#if !defined(RUNE_PLATFORM_WINDOWS)
		#define RUNE_PLATFORM_WINDOWS 1
	#endif
#elif defined(__linux__)
	#if !defined(RUNE_PLATFORM_LINUX)
		#define RUNE_PLATFORM_LINUX 1
	#endif
#endif

namespace Rune::Platform
{
	// "Windows", "Linux", or "Unknown".
	const char* NameGet();

	// Absolute path of the running executable and the directory containing it.
	std::filesystem::path ExecutablePathGet();
	std::filesystem::path ExecutableDirectoryGet();

	// User home directory (HOME / USERPROFILE), or empty when unknown.
	std::filesystem::path UserHomeDirectoryGet();

	// Shared module naming: "Gameplay" -> "Gameplay.dll" (Windows) or
	// "libGameplay.so" (Linux). When baseName already starts with "lib" it is
	// not prefixed again.
	std::string SharedLibraryFileNameGet(const std::string& baseName);
	const char* SharedLibraryExtensionGet(); // Includes the dot: ".dll", ".so"
	bool IsSharedLibraryPath(const std::filesystem::path& path);

	// Walks up from the executable directory (then the working directory) to
	// find the engine repository root. Empty when not running from a checkout.
	std::filesystem::path RepositoryRootGet();
}
