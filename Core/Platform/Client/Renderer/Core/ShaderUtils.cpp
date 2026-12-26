#include "ShaderUtils.h"
#include "../VulkanRenderer.h"
#include "log/log.h"
#include "../../../../Source/FileSystem.h"
#include <fstream>

namespace Rune
{
	std::filesystem::path ShaderPathGet(const char* filename)
	{
		const std::filesystem::path exeDir = GetExecutableDirectory();
		std::filesystem::path path = (exeDir / "Shaders" / filename).lexically_normal();
		if (std::filesystem::exists(path))
			return path;

		// Fallback for builds whose post-build shader copy has not run yet.
		const std::filesystem::path baseDir = exeDir.parent_path().parent_path().parent_path().parent_path();
		return (baseDir / "Shaders" / filename).lexically_normal();
	}

	std::vector<uint32_t> LoadSPIRV(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::ate | std::ios::binary);
		if (!file.is_open())
		{
			RUNE_ERROR("Failed to open SPIR-V file: {}", path.string());
			return {};
		}

		const size_t fileSize = static_cast<size_t>(file.tellg());
		std::vector<uint32_t> buffer(fileSize / sizeof(uint32_t));
		file.seekg(0);
		file.read(reinterpret_cast<char*>(buffer.data()), fileSize);
		return buffer;
	}

	VkShaderModule CreateShaderModule(Renderer& renderer, const std::vector<uint32_t>& code)
	{
		VkShaderModuleCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		createInfo.codeSize = code.size() * sizeof(uint32_t);
		createInfo.pCode = code.data();

		VkShaderModule module = VK_NULL_HANDLE;
		const VkResult result = vkCreateShaderModule(renderer.LogicalDeviceGet(), &createInfo, nullptr, &module);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Failed to create shader module: {}", static_cast<int32_t>(result));
			return VK_NULL_HANDLE;
		}
		return module;
	}
}
