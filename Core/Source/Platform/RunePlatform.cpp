#if defined(__linux__) && !defined(_GNU_SOURCE)
	#define _GNU_SOURCE
#endif

#include "Platform/RunePlatform.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <vector>

#if defined(RUNE_PLATFORM_WINDOWS)
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#elif defined(RUNE_PLATFORM_LINUX)
	#include <limits.h>
	#include <unistd.h>
#endif

namespace Rune::Platform
{
	const char* NameGet()
	{
#if defined(RUNE_PLATFORM_WINDOWS)
		return "Windows";
#elif defined(RUNE_PLATFORM_LINUX)
		return "Linux";
#else
		return "Unknown";
#endif
	}

	std::filesystem::path ExecutablePathGet()
	{
#if defined(RUNE_PLATFORM_WINDOWS)
		std::vector<char> buffer(MAX_PATH);
		for (;;)
		{
			const DWORD length = GetModuleFileNameA(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
			if (length == 0)
				return {};
			if (length < buffer.size() - 1)
				return std::filesystem::path(std::string(buffer.data(), length));
			buffer.resize(buffer.size() * 2);
		}
#elif defined(RUNE_PLATFORM_LINUX)
		std::array<char, PATH_MAX> buffer{};
		const ssize_t length = readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
		if (length <= 0)
			return {};
		buffer[static_cast<std::size_t>(length)] = '\0';
		return std::filesystem::path(std::string(buffer.data(), static_cast<std::size_t>(length)));
#else
		return {};
#endif
	}

	std::filesystem::path ExecutableDirectoryGet()
	{
		const std::filesystem::path path = ExecutablePathGet();
		return path.empty() ? std::filesystem::path() : path.parent_path();
	}

	std::filesystem::path UserHomeDirectoryGet()
	{
#if defined(RUNE_PLATFORM_WINDOWS)
		if (const char* profile = std::getenv("USERPROFILE"); profile && *profile)
			return std::filesystem::path(profile);
		const char* drive = std::getenv("HOMEDRIVE");
		const char* homePath = std::getenv("HOMEPATH");
		if (drive && *drive && homePath && *homePath)
			return std::filesystem::path(std::string(drive) + homePath);
		return {};
#elif defined(RUNE_PLATFORM_LINUX)
		if (const char* home = std::getenv("HOME"); home && *home)
			return std::filesystem::path(home);
		return {};
#else
		return {};
#endif
	}

	std::string SharedLibraryFileNameGet(const std::string& baseName)
	{
		std::string name = baseName;
#if defined(RUNE_PLATFORM_WINDOWS)
		if (name.size() < 4 || name.compare(name.size() - 4, 4, ".dll") != 0)
			name += ".dll";
#else
		if (name.rfind("lib", 0) != 0)
			name = "lib" + name;
		if (name.size() < 3 || name.compare(name.size() - 3, 3, ".so") != 0)
			name += ".so";
#endif
		return name;
	}

	const char* SharedLibraryExtensionGet()
	{
#if defined(RUNE_PLATFORM_WINDOWS)
		return ".dll";
#else
		return ".so";
#endif
	}

	bool IsSharedLibraryPath(const std::filesystem::path& path)
	{
		const std::string extension = path.extension().string();
		return extension == SharedLibraryExtensionGet();
	}

	std::filesystem::path RepositoryRootGet()
	{
		auto search = [](std::filesystem::path start) -> std::filesystem::path {
			std::error_code ec;
			for (int level = 0; level < 10 && !start.empty(); ++level)
			{
				if (std::filesystem::is_regular_file(start / "Core" / "Platform" / "Client" / "Scripting" / "GameplayApi.h", ec) ||
					std::filesystem::is_regular_file(start / "Build-Basic-Application.lua", ec))
					return start;
				const std::filesystem::path parent = start.parent_path();
				if (parent == start)
					break;
				start = parent;
			}
			return {};
		};

		if (std::filesystem::path found = search(ExecutableDirectoryGet()); !found.empty())
			return found;
		std::error_code ec;
		if (std::filesystem::path found = search(std::filesystem::current_path(ec)); !found.empty())
			return found;
		return {};
	}
}
