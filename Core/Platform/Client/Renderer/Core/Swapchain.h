#pragma once
#include <vulkan/vulkan.h>
#include <memory>
#include <vector>

namespace Rune
{
	class Window;
	class SwapchainResources;
	class Swapchain
	{
	public:
		Swapchain(Window* window);
		~Swapchain();
		void Create(Window* window);
		void Destroy();
		bool Prepare();
		void Recreate();
		void Present();
		void RecreateFramebuffersAfterPipeline(VkRenderPass renderPass);

	public:
		VkSwapchainKHR HandleGet() const { return m_Handle; }
		VkExtent2D ExtentGet() const { return m_Extent; }
		Window* OwnerGet() const { return (Window*)m_Owner; }
		SwapchainResources* ResourcesGet() { return m_Resources.get(); }

	private:
		void CreateSwapchain();
		void DestroySwapchain();

		VkExtent2D m_Extent{};
		Window* m_Owner = nullptr;
		VkSwapchainKHR m_Handle = VK_NULL_HANDLE;
		std::unique_ptr<SwapchainResources> m_Resources = nullptr;

		// One frame in flight per window, independent of the other windows.
		VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
		VkSemaphore m_AcquireSemaphore = VK_NULL_HANDLE;
		VkFence m_FrameFence = VK_NULL_HANDLE;
		std::vector<VkSemaphore> m_PresentSemaphores;
		bool m_Rebuild = false;
	};
}
