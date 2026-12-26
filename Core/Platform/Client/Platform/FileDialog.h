#pragma once
#include <filesystem>

namespace Rune
{
	// Native folder picker. Writes the chosen directory to outDirectory and returns
	// true, or returns false when cancelled or unsupported on this platform.
	bool FolderDialogPick(std::filesystem::path& outDirectory);
}
