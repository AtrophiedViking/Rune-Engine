#include "FileSystem.h"
#include <windows.h>
#include <filesystem>

namespace Rune {

std::string GetExecutablePath()
{
	char buffer[MAX_PATH];
	GetModuleFileNameA(GetModuleHandle(nullptr), buffer, MAX_PATH);
	return std::string(buffer);
}

std::string GetExecutableDirectory()
{
	std::string path = GetExecutablePath();
	return std::filesystem::path(path).parent_path().string();
}

}
