#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace Rune
{
	struct DecodedImage
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		std::vector<std::uint8_t> Pixels; // RGBA8
	};

	bool ImageDecodeFromMemory(const std::uint8_t* data, std::size_t size, DecodedImage& out);
	bool ImageDecodeFromFile(const std::filesystem::path& path, DecodedImage& out);
}
