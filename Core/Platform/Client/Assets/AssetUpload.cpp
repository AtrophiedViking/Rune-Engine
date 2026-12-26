#include "AssetUpload.h"
#include "Renderer/VulkanRenderer.h"
#include <cstring>
#include <functional>

namespace Rune
{
	namespace
	{
		void SubmitImmediate(Renderer& renderer, const std::function<void(VkCommandBuffer)>& record)
		{
			VkDevice device = renderer.LogicalDeviceGet();
			VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
			VkCommandBufferAllocateInfo allocateInfo{};
			allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			allocateInfo.commandPool = renderer.CommandPoolGet();
			allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			allocateInfo.commandBufferCount = 1;
			CheckVulkan(vkAllocateCommandBuffers(device, &allocateInfo, &commandBuffer),
				"Allocate immediate command buffer");

			VkCommandBufferBeginInfo beginInfo{};
			beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			CheckVulkan(vkBeginCommandBuffer(commandBuffer, &beginInfo), "Begin immediate command buffer");
			record(commandBuffer);
			CheckVulkan(vkEndCommandBuffer(commandBuffer), "End immediate command buffer");

			VkSubmitInfo submitInfo{};
			submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submitInfo.commandBufferCount = 1;
			submitInfo.pCommandBuffers = &commandBuffer;
			CheckVulkan(vkQueueSubmit(renderer.GraphicsQueueGet(), 1, &submitInfo, VK_NULL_HANDLE),
				"Submit immediate command buffer");
			CheckVulkan(vkQueueWaitIdle(renderer.GraphicsQueueGet()), "Wait for immediate command buffer");
			vkFreeCommandBuffers(device, renderer.CommandPoolGet(), 1, &commandBuffer);
		}
	}

	void MeshBufferUpload(VmaAllocator allocator, const void* data, VkDeviceSize size,
		VkBufferUsageFlags usage, VkBuffer& buffer, VmaAllocation& allocation)
	{
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = size;
		bufferInfo.usage = usage;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VmaAllocationInfo mappedInfo{};
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo, &buffer, &allocation, &mappedInfo),
			"vmaCreateBuffer (mesh)");
		std::memcpy(mappedInfo.pMappedData, data, static_cast<std::size_t>(size));
		(void)vmaFlushAllocation(allocator, allocation, 0, size);
	}

	void MeshBufferDestroy(VmaAllocator allocator, VkBuffer& buffer, VmaAllocation& allocation)
	{
		if (buffer != VK_NULL_HANDLE)
			vmaDestroyBuffer(allocator, buffer, allocation);
		buffer = VK_NULL_HANDLE;
		allocation = VK_NULL_HANDLE;
	}

	bool TextureUpload(Renderer& renderer, const std::uint8_t* pixels,
		std::uint32_t width, std::uint32_t height, TextureAsset& out)
	{
		out = {};
		VmaAllocator allocator = renderer.AllocatorGet();
		VkDevice device = renderer.LogicalDeviceGet();
		if (!pixels || width == 0 || height == 0 || allocator == VK_NULL_HANDLE || device == VK_NULL_HANDLE)
			return false;

		const VkDeviceSize imageSize = static_cast<VkDeviceSize>(width) * height * 4;
		VkBuffer stagingBuffer = VK_NULL_HANDLE;
		VmaAllocation stagingAllocation = VK_NULL_HANDLE;
		VkBufferCreateInfo stagingInfo{};
		stagingInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		stagingInfo.size = imageSize;
		stagingInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		stagingInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		VmaAllocationCreateInfo stagingAllocationInfo{};
		stagingAllocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		stagingAllocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo stagingMapped{};
		CheckVulkan(vmaCreateBuffer(allocator, &stagingInfo, &stagingAllocationInfo,
			&stagingBuffer, &stagingAllocation, &stagingMapped), "vmaCreateBuffer (texture staging)");
		std::memcpy(stagingMapped.pMappedData, pixels, static_cast<std::size_t>(imageSize));
		(void)vmaFlushAllocation(allocator, stagingAllocation, 0, imageSize);

		TextureAsset texture;
		texture.format = VK_FORMAT_R8G8B8A8_UNORM;
		texture.width = width;
		texture.height = height;

		VkImageCreateInfo imageInfo{};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = texture.format;
		imageInfo.extent = { width, height, 1 };
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VmaAllocationCreateInfo imageAllocationInfo{};
		imageAllocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		imageAllocationInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
		CheckVulkan(vmaCreateImage(allocator, &imageInfo, &imageAllocationInfo,
			&texture.image, &texture.alloc, nullptr), "vmaCreateImage (texture)");

		VkImageViewCreateInfo viewInfo{};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = texture.image;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = texture.format;
		viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		CheckVulkan(vkCreateImageView(device, &viewInfo, nullptr, &texture.view), "vkCreateImageView (texture)");

		VkSamplerCreateInfo samplerInfo{};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.minLod = 0.0f;
		samplerInfo.maxLod = 0.0f;
		CheckVulkan(vkCreateSampler(device, &samplerInfo, nullptr, &texture.sampler), "vkCreateSampler (texture)");

		SubmitImmediate(renderer, [&](VkCommandBuffer commandBuffer) {
			VkImageMemoryBarrier barrier{};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.srcAccessMask = 0;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = texture.image;
			barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier);

			VkBufferImageCopy region{};
			region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			region.imageOffset = { 0, 0, 0 };
			region.imageExtent = { width, height, 1 };
			vkCmdCopyBufferToImage(commandBuffer, stagingBuffer, texture.image,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier);
		});

		vmaDestroyBuffer(allocator, stagingBuffer, stagingAllocation);
		out = texture;
		return true;
	}

	void TextureDestroy(VkDevice device, VmaAllocator allocator, TextureAsset& texture)
	{
		if (texture.sampler != VK_NULL_HANDLE)
			vkDestroySampler(device, texture.sampler, nullptr);
		if (texture.view != VK_NULL_HANDLE)
			vkDestroyImageView(device, texture.view, nullptr);
		if (texture.image != VK_NULL_HANDLE)
			vmaDestroyImage(allocator, texture.image, texture.alloc);
		texture = {};
	}
}
