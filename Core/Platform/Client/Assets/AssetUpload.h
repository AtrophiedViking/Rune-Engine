#pragma once
#include "AssetTypes.h"
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <cstdint>

namespace Rune
{
	class Renderer;

	// GPU resource helpers shared by the asset registry and hot reload path.
	void MeshBufferUpload(VmaAllocator allocator, const void* data, VkDeviceSize size,
		VkBufferUsageFlags usage, VkBuffer& buffer, VmaAllocation& allocation);
	void MeshBufferDestroy(VmaAllocator allocator, VkBuffer& buffer, VmaAllocation& allocation);

	bool TextureUpload(Renderer& renderer, const std::uint8_t* pixels,
		std::uint32_t width, std::uint32_t height, TextureAsset& out);
	void TextureDestroy(VkDevice device, VmaAllocator allocator, TextureAsset& texture);
}
