#include "SwapchainResources.h"
#include "../../../Application-Client.h"
#include "../../VulkanRenderer.h"
#include "../Swapchain.h"

namespace Rune
{
	SwapchainResources::SwapchainResources(Swapchain& swapchain)
	{
		ImagesAquire(swapchain.HandleGet());
		ImageViewsCreate(swapchain.HandleGet());

		// Set extent from swapchain - framebuffers will be created after the render pass exists
		m_Extent = swapchain.ExtentGet();

		DepthImageCreate(swapchain.OwnerGet());
		DepthImageViewCreate();
	}
	SwapchainResources::~SwapchainResources()
	{
		DepthImageViewDestroy();
		DepthImageDestroy();
		FramebuffersDestroy();
		ImageViewsDestroy();
	}
	void SwapchainResources::ImagesAquire(VkSwapchainKHR swapchain)
	{
		uint32_t imageCount{ 0 };
		CheckVulkan(vkGetSwapchainImagesKHR(Application::Get().RendererGet().LogicalDeviceGet(), swapchain, &imageCount, nullptr),
			"Failed to get swapchain image count!");
		m_Images.resize(imageCount);
		CheckVulkan(vkGetSwapchainImagesKHR(Application::Get().RendererGet().LogicalDeviceGet(), swapchain, &imageCount, m_Images.data()),
			"Failed to get swapchain images!");

		RUNE_DEBUG("Acquired {} swapchain images!", imageCount);
	}

	void SwapchainResources::ImageViewsCreate(VkSwapchainKHR swapchain)
	{
		m_ImageViews.resize(m_Images.size());
		for (size_t i = 0; i < m_Images.size(); i++)
		{
			VkImageViewCreateInfo createInfo{
				.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				.image = m_Images[i],
				.viewType = VK_IMAGE_VIEW_TYPE_2D,
				.format = ColorFormat,
				.components{.r = VK_COMPONENT_SWIZZLE_IDENTITY, .g = VK_COMPONENT_SWIZZLE_IDENTITY, .b = VK_COMPONENT_SWIZZLE_IDENTITY, .a = VK_COMPONENT_SWIZZLE_IDENTITY },
				.subresourceRange{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1 }
			};
			CheckVulkan(vkCreateImageView(Application::Get().RendererGet().LogicalDeviceGet(), &createInfo, nullptr, &m_ImageViews[i]), "Failed to create image view for swapchain image!");
		}
		RUNE_DEBUG("Created {} swapchain image views!", m_ImageViews.size());
	}
	void SwapchainResources::ImageViewsDestroy()
	{
		for (VkImageView imageView : m_ImageViews)
			vkDestroyImageView(Application::Get().RendererGet().LogicalDeviceGet(), imageView, nullptr);
		m_ImageViews.clear();
		RUNE_DEBUG("Destroyed swapchain image views!");
	}

	void SwapchainResources::DepthImageCreate(Window* window)
	{
		std::vector<VkFormat> depthFormatList = { VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT };
		for (VkFormat& format : depthFormatList) {
			VkFormatProperties2 formatProperties{ .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2 };
			vkGetPhysicalDeviceFormatProperties2(Application::Get().RendererGet().PhysicalDeviceGet(), format, &formatProperties);
			if (formatProperties.formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
				m_DepthFormat = format;
				break;
			}
		}

		VkImageCreateInfo depthImageCreateInfo
		{
			.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
			.imageType = VK_IMAGE_TYPE_2D,
			.format = m_DepthFormat,
			.extent{.width = static_cast<uint32_t>(window->GetFramebufferSize().x), .height = static_cast<uint32_t>(window->GetFramebufferSize().y), .depth = 1 },
			.mipLevels = 1,
			.arrayLayers = 1,
			.samples = VK_SAMPLE_COUNT_1_BIT,
			.tiling = VK_IMAGE_TILING_OPTIMAL,
			.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
			.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		};

		VmaAllocationCreateInfo depthImageAllocCreateInfo
		{
			.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
			.usage = VMA_MEMORY_USAGE_AUTO
		};
		CheckVulkan(vmaCreateImage(Application::Get().RendererGet().AllocatorGet(), &depthImageCreateInfo, &depthImageAllocCreateInfo, &m_DepthImage, &m_DepthImageAllocation, nullptr), "Failed to create depth image!");
	}
	void SwapchainResources::DepthImageDestroy()
	{
		if (m_DepthImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(Application::Get().RendererGet().AllocatorGet(), m_DepthImage, m_DepthImageAllocation);
			m_DepthImage = VK_NULL_HANDLE;
			m_DepthImageAllocation = VK_NULL_HANDLE;
		}
	}

	void SwapchainResources::DepthImageViewCreate()
	{
		VkImageViewCreateInfo depthViewCreateInfo{
			.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
			.image = m_DepthImage,
			.viewType = VK_IMAGE_VIEW_TYPE_2D,
			.format = m_DepthFormat,
			.subresourceRange{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1 }
		};
		CheckVulkan(vkCreateImageView(Application::Get().RendererGet().LogicalDeviceGet(), &depthViewCreateInfo, nullptr, &m_DepthImageView), "Failed to create depth image view!");
	}
	void SwapchainResources::DepthImageViewDestroy()
	{
		if (m_DepthImageView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(Application::Get().RendererGet().LogicalDeviceGet(), m_DepthImageView, nullptr);
			m_DepthImageView = VK_NULL_HANDLE;
		}
	}

	void SwapchainResources::Recreate(VkSwapchainKHR swapchain)
	{
	}

	void SwapchainResources::CreateFramebuffers(const std::vector<VkImageView>& imageViews, VkRenderPass renderPass, VkExtent2D extent)
	{
		m_Extent = extent;
		m_Framebuffers.resize(imageViews.size());

		for (size_t i = 0; i < imageViews.size(); i++)
		{
			VkFramebufferCreateInfo framebufferCreateInfo
			{
				.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
				.renderPass = renderPass,
				.attachmentCount = 1,
				.pAttachments = &imageViews[i],
				.width = extent.width,
				.height = extent.height,
				.layers = 1
			};

			CheckVulkan(vkCreateFramebuffer(Application::Get().RendererGet().LogicalDeviceGet(), &framebufferCreateInfo, nullptr, &m_Framebuffers[i]), "Failed to create framebuffer!");
		}

		RUNE_DEBUG("Created {} framebuffers!", m_Framebuffers.size());
	}

	void SwapchainResources::RecreateFramebuffers(VkRenderPass renderPass)
	{
		if (renderPass == VK_NULL_HANDLE)
		{
			RUNE_ERROR("Cannot create framebuffers without a render pass!");
			return;
		}

		// Wait for GPU to finish using old framebuffers
		VkDevice logicalDevice = Application::Get().RendererGet().LogicalDeviceGet();
		vkDeviceWaitIdle(logicalDevice);

		FramebuffersDestroy();
		CreateFramebuffers(m_ImageViews, renderPass, m_Extent);

		RUNE_DEBUG("Recreated {} framebuffers with new render pass!", m_Framebuffers.size());
	}

	void SwapchainResources::FramebuffersDestroy()
	{
		for (VkFramebuffer framebuffer : m_Framebuffers)
			vkDestroyFramebuffer(Application::Get().RendererGet().LogicalDeviceGet(), framebuffer, nullptr);

		RUNE_DEBUG("Destroyed {} framebuffers!", m_Framebuffers.size());
		m_Framebuffers.clear();
	}
}
