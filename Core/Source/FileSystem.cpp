#include "FileSystem.h"
#include "Platform/RunePlatform.h"
#include <filesystem>

namespace Rune {

std::string GetExecutablePath()
{
	return Platform::ExecutablePathGet().string();
}

std::string GetExecutableDirectory()
{
	return Platform::ExecutableDirectoryGet().string();
}

}
