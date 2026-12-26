#include "ImageDecode.h"
#include "log/log.h"
#include <limits>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace Rune
{
	bool ImageDecodeFromMemory(const std::uint8_t* data, std::size_t size, DecodedImage& out)
	{
		out = {};
		if (!data || size == 0 || size > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
			return false;

		int width = 0;
		int height = 0;
		int channels = 0;
		stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &width, &height, &channels, STBI_rgb_alpha);
		if (!pixels || width <= 0 || height <= 0)
		{
			if (pixels)
				stbi_image_free(pixels);
			return false;
		}

		out.Width = static_cast<std::uint32_t>(width);
		out.Height = static_cast<std::uint32_t>(height);
		out.Pixels.assign(pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
		stbi_image_free(pixels);
		return true;
	}

	bool ImageDecodeFromFile(const std::filesystem::path& path, DecodedImage& out)
	{
		out = {};
		int width = 0;
		int height = 0;
		int channels = 0;
		const std::string native = path.string();
		stbi_uc* pixels = stbi_load(native.c_str(), &width, &height, &channels, STBI_rgb_alpha);
		if (!pixels || width <= 0 || height <= 0)
		{
			if (pixels)
				stbi_image_free(pixels);
			RUNE_WARN("Image decode failed for '{}': {}",
				path.string(), stbi_failure_reason() ? stbi_failure_reason() : "unknown");
			return false;
		}

		out.Width = static_cast<std::uint32_t>(width);
		out.Height = static_cast<std::uint32_t>(height);
		out.Pixels.assign(pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
		stbi_image_free(pixels);
		return true;
	}
}
