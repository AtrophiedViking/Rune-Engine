#include "GameplayBuild.h"
#include "../Assets/ProjectFile.h"
#include "Platform/RunePlatform.h"
#include "log/log.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#endif

namespace Rune
{
	namespace
	{
		std::string TrimSpaces(std::string value)
		{
			while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '\r' || value.front() == '\n'))
				value.erase(value.begin());
			while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r' || value.back() == '\n'))
				value.pop_back();
			return value;
		}

		std::string ExtensionLower(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			if (!extension.empty() && extension.front() == '.')
				extension.erase(extension.begin());
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return extension;
		}

		bool IsEditorSourceFile(const std::filesystem::path& path)
		{
			const std::string extension = ExtensionLower(path);
			return extension == "cpp" || extension == "h" || extension == "hpp" || extension == "cc" || extension == "cxx" || extension == "inl";
		}

		bool IsCompileSourceFile(const std::filesystem::path& path)
		{
			const std::string extension = ExtensionLower(path);
			return extension == "cpp" || extension == "cc" || extension == "cxx";
		}

		bool ReadAllText(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return false;
			std::ostringstream stream;
			stream << file.rdbuf();
			out = stream.str();
			return true;
		}

		std::string TailGet(std::string text, std::size_t maxLength)
		{
			if (text.size() > maxLength)
				text.erase(0, text.size() - maxLength);
			return text;
		}

		std::string BuildConfigurationGetInternal()
		{
#if defined(DEBUG)
			return "Debug";
#elif defined(DIST)
			return "Dist";
#elif defined(RELEASE)
			return "Release";
#else
			return "Debug";
#endif
		}

		std::filesystem::path VulkanSdkRootGet()
		{
			const char* sdk = std::getenv("VULKAN_SDK");
			if (!sdk || !*sdk)
				return {};
			std::error_code ec;
			const std::filesystem::path root(sdk);
			return std::filesystem::is_directory(root, ec) ? root : std::filesystem::path();
		}

		std::filesystem::path VulkanIncludeDirectoryGet()
		{
			const std::filesystem::path root = VulkanSdkRootGet();
			if (root.empty())
				return {};
			std::error_code ec;
			for (const char* child : { "Include", "include" })
			{
				const std::filesystem::path directory = root / child;
				if (std::filesystem::is_directory(directory, ec) && !ec)
					return directory;
			}
			return {};
		}

		std::filesystem::path VulkanLibraryDirectoryGet()
		{
			const std::filesystem::path root = VulkanSdkRootGet();
			if (root.empty())
				return {};
			std::error_code ec;
			for (const char* child : { "Lib", "lib" })
			{
				const std::filesystem::path directory = root / child;
				if (std::filesystem::is_directory(directory, ec) && !ec)
					return directory;
			}
			return {};
		}

		std::vector<std::filesystem::path> SourceFilesCollect(const std::filesystem::path& projectDirectory, bool compileOnly)
		{
			std::vector<std::filesystem::path> files;
			const std::filesystem::path directory = ProjectSourceDirectoryGet(projectDirectory);
			if (directory.empty())
				return files;
			std::error_code ec;
			for (std::filesystem::recursive_directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
			{
				if (!it->is_regular_file(ec))
					continue;
				if (compileOnly ? IsCompileSourceFile(it->path()) : IsEditorSourceFile(it->path()))
					files.push_back(it->path());
			}
			std::sort(files.begin(), files.end(), [&](const std::filesystem::path& left, const std::filesystem::path& right) {
				std::error_code relativeError;
				const std::string a = std::filesystem::relative(left, directory, relativeError).generic_string();
				const std::string b = std::filesystem::relative(right, directory, relativeError).generic_string();
				return a < b;
			});
			return files;
		}

#if defined(RUNE_PLATFORM_WINDOWS)
		std::filesystem::path VcvarsPathGet()
		{
			std::error_code ec;
			const auto checkInstall = [&](const std::filesystem::path& install) -> std::filesystem::path {
				if (install.empty())
					return {};
				const std::filesystem::path candidate = install / "VC" / "Auxiliary" / "Build" / "vcvars64.bat";
				ec.clear();
				return std::filesystem::is_regular_file(candidate, ec) ? candidate : std::filesystem::path();
			};

			const char* programFilesX86 = std::getenv("ProgramFiles(x86)");
			if (programFilesX86 && *programFilesX86)
			{
				const std::filesystem::path vswhere = std::filesystem::path(programFilesX86) /
					"Microsoft Visual Studio" / "Installer" / "vswhere.exe";
				if (std::filesystem::is_regular_file(vswhere, ec))
				{
					const std::string command = "\"" + vswhere.string() +
						"\" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>nul";
					if (FILE* pipe = _popen(command.c_str(), "r"))
					{
						char buffer[1024] = {};
						std::string output;
						while (std::fgets(buffer, sizeof(buffer), pipe))
							output += buffer;
						_pclose(pipe);
						std::istringstream lines(output);
						std::string line;
						while (std::getline(lines, line))
						{
							line = TrimSpaces(line);
							if (!line.empty())
							{
								if (const std::filesystem::path found = checkInstall(std::filesystem::path(line)); !found.empty())
									return found;
							}
						}
					}
				}
			}

			for (const char* envName : { "ProgramFiles", "ProgramFiles(x86)" })
			{
				const char* base = std::getenv(envName);
				if (!base || !*base)
					continue;
				const std::filesystem::path root = std::filesystem::path(base) / "Microsoft Visual Studio";
				for (const char* year : { "18", "17", "2022", "2019" })
				{
					for (const char* edition : { "Community", "Professional", "Enterprise", "BuildTools", "Preview" })
					{
						if (const std::filesystem::path found = checkInstall(root / year / edition); !found.empty())
							return found;
					}
				}
			}
			return {};
		}

		std::string BatchQuoted(const std::filesystem::path& path)
		{
			return "\"" + path.string() + "\"";
		}
#else
		std::string ShellQuoted(const std::filesystem::path& path)
		{
			const std::string text = path.generic_string();
			std::string quoted = "'";
			for (const char c : text)
			{
				if (c == '\'')
					quoted += "'\\''";
				else
					quoted += c;
			}
			quoted += "'";
			return quoted;
		}
#endif
	}

	struct GameplayBuild::Impl
	{
		std::future<int> Future;
		bool Running = false;
		std::filesystem::path BatchFile;
		std::filesystem::path LogFile;
		std::string LastError;
	};

	GameplayBuild::GameplayBuild()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	GameplayBuild::~GameplayBuild()
	{
		if (m_Impl && m_Impl->Future.valid())
			m_Impl->Future.wait();
	}

	std::filesystem::path GameplayBuild::EngineRootGet()
	{
		return Platform::RepositoryRootGet();
	}

	std::filesystem::path GameplayBuild::EngineApiDirectoryGet()
	{
		const std::filesystem::path root = EngineRootGet();
		if (root.empty())
			return {};
		std::error_code ec;
		const std::filesystem::path apiDir = root / "Core" / "Platform" / "Client" / "Scripting";
		return std::filesystem::is_regular_file(apiDir / "GameplayApi.h", ec)
			? apiDir
			: std::filesystem::path();
	}

	std::filesystem::path GameplayBuild::EngineLibraryDirectoryGet()
	{
		const std::filesystem::path root = EngineRootGet();
		if (root.empty())
			return {};
#if defined(RUNE_PLATFORM_WINDOWS)
		const char* platformDirectory = "windows-x86_64";
#elif defined(RUNE_PLATFORM_LINUX)
		const char* platformDirectory = "linux-x86_64";
#else
		return {};
#endif
		return root / "Binaries" / platformDirectory / BuildConfigurationGetInternal() / "Core";
	}

	std::filesystem::path GameplayBuild::EngineLibraryPathGet()
	{
		const std::filesystem::path directory = EngineLibraryDirectoryGet();
		if (directory.empty())
			return {};
#if defined(RUNE_PLATFORM_WINDOWS)
		return directory / "Core.lib";
#elif defined(RUNE_PLATFORM_LINUX)
		return directory / "libCore.so";
#else
		return {};
#endif
	}

	std::vector<std::filesystem::path> GameplayBuild::EngineIncludeDirectoriesGet()
	{
		const std::filesystem::path root = EngineRootGet();
		if (root.empty())
			return {};
		std::vector<std::filesystem::path> includes;
		const std::filesystem::path candidates[] =
		{
			root / "Core" / "Source",
			root / "Core" / "Platform" / "Client",
			root / "Core" / "Platform" / "Client" / "Scripting",
			root / "Vendor" / "GameNetworkingSockets" / "include",
			root / "Vendor",
			root / "Vendor" / "glm",
			root / "Vendor" / "glfw" / "include",
			root / "Vendor" / "spdlog" / "include",
			root / "Vendor" / "imgui",
			root / "Vendor" / "imgui" / "backends",
			root / "Vendor" / "ImGuizmo",
			root / "Vendor" / "TextEditor",
			root / "Vendor" / "VMA" / "include",
			root / "Vendor" / "fastgltf" / "include",
			root / "Vendor" / "simdjson" / "include",
			root / "Vendor" / "JoltPhysics",
			root / "Vendor" / "lua",
			root / "Vendor" / "sol2" / "include",
		};
		std::error_code ec;
		for (const std::filesystem::path& candidate : candidates)
		{
			if (std::filesystem::is_directory(candidate, ec) && !ec)
				includes.push_back(candidate);
		}
		if (const std::filesystem::path vulkanInclude = VulkanIncludeDirectoryGet(); !vulkanInclude.empty())
			includes.push_back(vulkanInclude);
		return includes;
	}

	std::filesystem::path GameplayBuild::SourceDirectoryGet(const std::filesystem::path& projectDirectory)
	{
		if (projectDirectory.empty())
			return {};
		return ProjectSourceDirectoryGet(projectDirectory);
	}

	std::filesystem::path GameplayBuild::ModulePathGet(const std::filesystem::path& projectDirectory)
	{
		if (projectDirectory.empty())
			return {};
		return ProjectGameplayLibraryPathGet(projectDirectory);
	}

	std::vector<std::filesystem::path> GameplayBuild::SourceFilesGet(const std::filesystem::path& projectDirectory)
	{
		return SourceFilesCollect(projectDirectory, false);
	}

	std::string GameplayBuild::BuildConfigurationGet()
	{
		return BuildConfigurationGetInternal();
	}

	bool GameplayBuild::Start(const std::filesystem::path& projectDirectory, std::string& error)
	{
		if (!m_Impl)
			return false;
		if (m_Impl->Running)
		{
			error = "A Gameplay build is already running.";
			return false;
		}
		if (projectDirectory.empty())
		{
			error = "No project is open.";
			return false;
		}

		std::error_code ec;
		const std::filesystem::path canonical = std::filesystem::weakly_canonical(projectDirectory, ec);
		const std::filesystem::path project = ec ? projectDirectory.lexically_normal() : canonical;
		const std::filesystem::path sourceDir = ProjectSourceDirectoryGet(project);
		const std::vector<std::filesystem::path> sources = SourceFilesCollect(project, true);
		if (sources.empty())
		{
			error = "No C++ gameplay sources in '" + sourceDir.string() + "'. Create Source/Gameplay.cpp first.";
			return false;
		}

		const std::filesystem::path apiDir = EngineApiDirectoryGet();
		if (apiDir.empty())
		{
			error = "Engine gameplay API headers not found (Core/Platform/Client/Scripting/GameplayApi.h).";
			return false;
		}
		const std::filesystem::path engineLibDir = EngineLibraryDirectoryGet();
		const std::filesystem::path engineLibPath = EngineLibraryPathGet();
		if (engineLibDir.empty() || engineLibPath.empty())
		{
			error = "Engine library location could not be resolved.";
			return false;
		}
		if (!std::filesystem::is_regular_file(engineLibPath, ec))
		{
			error = "Engine shared library is not built: '" + engineLibPath.string() + "'. Build the engine (Core) first.";
			return false;
		}
		const std::vector<std::filesystem::path> engineIncludes = EngineIncludeDirectoriesGet();
		if (engineIncludes.empty())
		{
			error = "Engine include directories were not found under '" + EngineRootGet().string() + "'.";
			return false;
		}

		const std::filesystem::path buildDir = ProjectBuildDirectoryGet(project);
		const std::filesystem::path modulePath = ProjectGameplayLibraryPathGet(project);
		std::filesystem::create_directories(buildDir, ec);
		if (ec)
		{
			error = "Failed to create project build folder '" + buildDir.string() + "': " + ec.message();
			return false;
		}

		const std::filesystem::path tempDir = std::filesystem::temp_directory_path(ec);
		const std::filesystem::path baseDir = ec ? buildDir : tempDir;
		const std::string stem = "rune_gameplay_build_" + std::to_string(
#if defined(RUNE_PLATFORM_WINDOWS)
			static_cast<unsigned long>(GetCurrentProcessId())
#else
			static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(this))
#endif
		);
		m_Impl->LogFile = baseDir / (stem + ".log");
		const std::string configuration = BuildConfigurationGetInternal();
		std::string command;

#if defined(RUNE_PLATFORM_WINDOWS)
		const std::filesystem::path vcvars = VcvarsPathGet();
		if (vcvars.empty())
		{
			error = "Visual Studio C++ tools were not found (install MSVC or run from a Visual Studio developer prompt).";
			return false;
		}
		const std::filesystem::path objDir = buildDir / "obj";
		std::filesystem::create_directories(objDir, ec);
		if (ec)
		{
			error = "Failed to create project build folder '" + objDir.string() + "': " + ec.message();
			return false;
		}
		m_Impl->BatchFile = baseDir / (stem + ".bat");

		std::string configDefine = "DEBUG";
		std::string runtimeFlag = "/MDd";
		std::string optimizeFlag = "/Od";
		std::string debugFlag = "/Z7";
		if (configuration == "Release")
		{
			configDefine = "RELEASE";
			runtimeFlag = "/MD";
			optimizeFlag = "/O2";
			debugFlag = "";
		}
		else if (configuration == "Dist")
		{
			configDefine = "DIST";
			runtimeFlag = "/MD";
			optimizeFlag = "/O2";
			debugFlag = "";
		}

		std::ostringstream batch;
		batch << "@echo off\r\n"
			<< "setlocal\r\n"
			<< "call " << BatchQuoted(vcvars) << " >nul 2>&1\r\n"
			<< "if errorlevel 1 (\r\n"
			<< "  echo Failed to initialize the Visual Studio C++ environment. > " << BatchQuoted(m_Impl->LogFile) << "\r\n"
			<< "  exit /b 1\r\n"
			<< ")\r\n"
			<< "cd /d " << BatchQuoted(objDir) << "\r\n"
			<< "cl /nologo /LD /std:c++latest /EHsc /utf-8 /Zc:preprocessor /Zc:__cplusplus /DPLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /D"
			<< configDefine << " " << runtimeFlag << " " << optimizeFlag;
		if (!debugFlag.empty())
			batch << " " << debugFlag;
		batch << " /I" << BatchQuoted(apiDir);
		for (const std::filesystem::path& include : engineIncludes)
			batch << " /I" << BatchQuoted(include);
		batch << " /Fe" << BatchQuoted(modulePath);
		for (const std::filesystem::path& source : sources)
			batch << " " << BatchQuoted(source);
		batch << " /link /LIBPATH:" << BatchQuoted(engineLibDir) << " Core.lib";
		if (const std::filesystem::path vulkanLibDir = VulkanLibraryDirectoryGet(); !vulkanLibDir.empty())
			batch << " /LIBPATH:" << BatchQuoted(vulkanLibDir) << " vulkan-1.lib";
		batch << " /IMPLIB:" << BatchQuoted(buildDir / "Gameplay.lib")
			<< " > " << BatchQuoted(m_Impl->LogFile) << " 2>&1\r\n"
			<< "exit /b %errorlevel%\r\n";
		{
			std::ofstream file(m_Impl->BatchFile, std::ios::binary | std::ios::trunc);
			if (!file)
			{
				error = "Failed to write build script: " + m_Impl->BatchFile.string();
				return false;
			}
			file << batch.str();
		}
		command = "cmd /c \"\"" + m_Impl->BatchFile.string() + "\"\"";
#else
		m_Impl->BatchFile = baseDir / (stem + ".sh");
		const std::filesystem::path tempModule = buildDir / ("libGameplay.tmp" + modulePath.extension().string());
		std::string configDefine = "DEBUG";
		std::string flags = "-O0 -g";
		if (configuration == "Release")
		{
			configDefine = "RELEASE";
			flags = "-O2 -DNDEBUG";
		}
		else if (configuration == "Dist")
		{
			configDefine = "DIST";
			flags = "-O2 -DNDEBUG";
		}

		std::ostringstream script;
		script << "#!/bin/sh\n"
			<< "set -e\n"
			<< "{\n"
			<< "compiler=$(command -v clang++ 2>/dev/null || command -v g++ 2>/dev/null || true)\n"
			<< "if [ -z \"$compiler\" ]; then echo \"No C++ compiler found (install clang++ or g++).\"; exit 127; fi\n"
			<< "mkdir -p " << ShellQuoted(buildDir) << "\n"
			<< "\"$compiler\" -std=c++20 -shared -fPIC -DPLATFORM_LINUX -D" << configDefine << " " << flags;
		for (const std::filesystem::path& include : engineIncludes)
			script << " -I" << ShellQuoted(include);
		script << " -o " << ShellQuoted(tempModule);
		for (const std::filesystem::path& source : sources)
			script << " " << ShellQuoted(source);
		script << " -L" << ShellQuoted(engineLibDir)
			<< " -Wl,-rpath," << ShellQuoted(engineLibDir)
			<< " -lCore -lvulkan -lpthread -ldl -lm\n"
			<< "mv -f " << ShellQuoted(tempModule) << " " << ShellQuoted(modulePath) << "\n"
			<< "} > " << ShellQuoted(m_Impl->LogFile) << " 2>&1\n"
			<< "exit $?\n";
		{
			std::ofstream file(m_Impl->BatchFile, std::ios::binary | std::ios::trunc);
			if (!file)
			{
				error = "Failed to write build script: " + m_Impl->BatchFile.string();
				return false;
			}
			file << script.str();
		}
		command = "sh \"" + m_Impl->BatchFile.string() + "\"";
#endif

		RUNE_INFO("Building project gameplay module '{}' ({} configuration)...", modulePath.string(), configuration);
		m_Impl->Running = true;
		m_Impl->LastError.clear();
		m_Impl->Future = std::async(std::launch::async, [command]() { return std::system(command.c_str()); });
		return true;
	}

	bool GameplayBuild::IsRunning() const
	{
		return m_Impl && m_Impl->Running;
	}

	bool GameplayBuild::Poll(bool& success, std::string& log, std::string& error)
	{
		if (!m_Impl || !m_Impl->Running || !m_Impl->Future.valid())
			return false;
		if (m_Impl->Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return false;

		const int exitCode = m_Impl->Future.get();
		m_Impl->Running = false;
		success = exitCode == 0;
		error.clear();
		log.clear();
		std::string text;
		if (!m_Impl->LogFile.empty() && ReadAllText(m_Impl->LogFile, text))
			log = TailGet(std::move(text), 6000u);
		if (!success)
		{
			error = "Gameplay build failed (exit code " + std::to_string(exitCode) + ").";
			RUNE_ERROR("{}", error);
			if (!log.empty())
				RUNE_ERROR("{}", log);
		}
		else
		{
			RUNE_INFO("Gameplay build succeeded; waiting for module hot reload");
		}

		std::error_code ec;
		std::filesystem::remove(m_Impl->BatchFile, ec);
		return true;
	}
}
