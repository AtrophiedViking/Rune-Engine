#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <vector>

namespace Rune
{
	class Window;
	class Swapchain;
	class Pipeline; // Forward declare for friend access
	class SwapchainResources
	{
	public:
		static constexpr VkFormat ColorFormat = VK_FORMAT_B8G8R8A8_UNORM;

		SwapchainResources(Swapchain& swapchain);
		~SwapchainResources();

		void ImagesAquire(VkSwapchainKHR swapchain);

		void ImageViewsCreate(VkSwapchainKHR swapchain);
		void ImageViewsDestroy();

		void DepthImageCreate(Window* window);
		void DepthImageDestroy();

		void DepthImageViewCreate();
		void DepthImageViewDestroy();

		void RecreateFramebuffers(VkRenderPass renderPass);
		void FramebuffersDestroy();

		void Recreate(VkSwapchainKHR swapchain);

	public:
		VkFormat ColorFormatGet() const { return ColorFormat; }
		VkFormat DepthFormatGet() const { return m_DepthFormat; }
		VkExtent2D ExtentGet() const { return m_Extent; }
		const std::vector<VkFramebuffer>& FramebuffersGet() const { return m_Framebuffers; }
		std::vector<VkImageView>& ImageViewsGet() { return m_ImageViews; }
		const std::vector<VkImage>& ImagesGet() const { return m_Images; }

	private:
		friend class Swapchain;
		friend class Pipeline; // Allow Pipeline to access private members

		void CreateFramebuffers(const std::vector<VkImageView>& imageViews, VkRenderPass renderPass, VkExtent2D extent);

		std::vector<VkImage> m_Images;
		std::vector<VkImageView> m_ImageViews;
		std::vector<VkFramebuffer> m_Framebuffers;
		VkFormat m_DepthFormat = { VK_FORMAT_UNDEFINED };
		VkImage m_DepthImage = VK_NULL_HANDLE;
		VmaAllocation m_DepthImageAllocation = VK_NULL_HANDLE;
		VkImageView m_DepthImageView = VK_NULL_HANDLE;
		VkExtent2D m_Extent{};
	};
}
