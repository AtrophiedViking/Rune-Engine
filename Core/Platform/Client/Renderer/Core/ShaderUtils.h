#pragma once
#include <vulkan/vulkan.h>
#include <filesystem>
#include <vector>

namespace Rune
{
	class Renderer;

	std::filesystem::path ShaderPathGet(const char* filename);
	std::vector<uint32_t> LoadSPIRV(const std::filesystem::path& path);
	VkShaderModule CreateShaderModule(Renderer& renderer, const std::vector<uint32_t>& code);
}
