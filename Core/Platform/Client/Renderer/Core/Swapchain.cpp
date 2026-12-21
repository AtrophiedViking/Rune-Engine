#include "Swapchain.h"
#include "Resources/SwapchainResources.h"
#include "../../Application-Client.h"
#include "../VulkanRenderer.h"

namespace Rune
{
	Swapchain::Swapchain(Window* window)
	{
		Create(window);
		RUNE_INFO("Created Swapchain for Window: {}", window->TitleGet());
	}
	Swapchain::~Swapchain()
	{
		Destroy();
	}

	void Swapchain::Create(Window* window)
	{
		m_Owner = window;
		
		VkSurfaceCapabilitiesKHR surfaceCaps{};
		VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(Application::Get().RendererGet().PhysicalDeviceGet(), window->SurfaceGet(), &surfaceCaps);
		RUNE_ASSERT(result == VK_SUCCESS, "Failed to get surface capabilities!");

		VkExtent2D swapchainExtent{ surfaceCaps.currentExtent };
		if (surfaceCaps.currentExtent.width == 0xFFFFFFFF) {
			swapchainExtent = { .width = static_cast<uint32_t>(window->GetFramebufferSize().x), .height = static_cast<uint32_t>(window->GetFramebufferSize().y) };
		}

		const VkFormat imageFormat{ VK_FORMAT_B8G8R8A8_SRGB };
		VkSwapchainCreateInfoKHR swapchainCreateInfo{
			.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
			.surface = window->SurfaceGet(),
			.minImageCount = surfaceCaps.minImageCount,
			.imageFormat = imageFormat,
			.imageColorSpace = VK_COLORSPACE_SRGB_NONLINEAR_KHR,
			.imageExtent{.width = swapchainExtent.width, .height = swapchainExtent.height },
			.imageArrayLayers = 1,
			.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
			.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
			.presentMode = VK_PRESENT_MODE_FIFO_KHR
		};
		result = vkCreateSwapchainKHR(Application::Get().RendererGet().LogicalDeviceGet(), &swapchainCreateInfo, nullptr, &m_Handle);
		RUNE_ASSERT(result == VK_SUCCESS, "Failed to create swapchain!");

		RUNE_DEBUG("Created New Swapchain!");

		m_Resources = std::make_unique<SwapchainResources>(*this);
	}
	void Swapchain::Destroy()
	{
		m_Resources = nullptr;
		vkDestroySwapchainKHR(Application::Get().RendererGet().LogicalDeviceGet(), m_Handle, nullptr);
		RUNE_DEBUG("Destroyed Swapchain!");
	}
	void Swapchain::Recreate()
	{
		RUNE_INFO("Recreating swapchain...");
		
		// Wait for idle to ensure GPU is done with old swapchain
		VkDevice logicalDevice = Application::Get().RendererGet().LogicalDeviceGet();
		vkDeviceWaitIdle(logicalDevice);
		
		// Destroy old resources first
		m_Resources = nullptr;
		vkDestroySwapchainKHR(logicalDevice, m_Handle, nullptr);
		
		// Recreate swapchain with same parameters as Create()
		VkSurfaceCapabilitiesKHR surfaceCaps{};
		VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
			Application::Get().RendererGet().PhysicalDeviceGet(), 
			m_Owner->SurfaceGet(), 
			&surfaceCaps);
		RUNE_ASSERT(result == VK_SUCCESS, "Failed to get surface capabilities!");

		VkExtent2D swapchainExtent{ surfaceCaps.currentExtent };
		if (surfaceCaps.currentExtent.width == 0xFFFFFFFF) {
			swapchainExtent = { 
				.width = static_cast<uint32_t>(m_Owner->GetFramebufferSize().x), 
				.height = static_cast<uint32_t>(m_Owner->GetFramebufferSize().y) 
			};
		}

		const VkFormat imageFormat{ VK_FORMAT_B8G8R8A8_SRGB };
		VkSwapchainCreateInfoKHR swapchainCreateInfo{
			.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
			.surface = m_Owner->SurfaceGet(),
			.minImageCount = surfaceCaps.minImageCount,
			.imageFormat = imageFormat,
			.imageColorSpace = VK_COLORSPACE_SRGB_NONLINEAR_KHR,
			.imageExtent{ .width = swapchainExtent.width, .height = swapchainExtent.height },
			.imageArrayLayers = 1,
			.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
			.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
			.presentMode = VK_PRESENT_MODE_FIFO_KHR,
			.clipped = VK_TRUE
		};

		result = vkCreateSwapchainKHR(logicalDevice, &swapchainCreateInfo, nullptr, &m_Handle);
		RUNE_ASSERT(result == VK_SUCCESS, "Failed to recreate swapchain!");

		// Recreate resources for the new swapchain
		m_Resources = std::make_unique<SwapchainResources>(*this);
		
		RUNE_DEBUG("Swapchain recreated successfully!");
	}
	void Swapchain::Present()
{
    uint32_t imageIndex;
    
    VkSemaphore imageAvailableSemaphore{};
    VkSemaphore renderFinishedSemaphore{};
    VkFence renderFinishedFence{};
    
    // Create semaphores for this frame
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    RUNE_ASSERT(vkCreateSemaphore(Application::Get().RendererGet().LogicalDeviceGet(), 
                                  &semaphoreInfo, nullptr, &imageAvailableSemaphore) == VK_SUCCESS,
                "Failed to create image available semaphore!");
    RUNE_ASSERT(vkCreateSemaphore(Application::Get().RendererGet().LogicalDeviceGet(), 
                                  &semaphoreInfo, nullptr, &renderFinishedSemaphore) == VK_SUCCESS,
                "Failed to create render finished semaphore!");
    
    // Create fence to wait on (ensures we don't reuse semaphores while in use)
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // Start signaled so first frame doesn't block
    RUNE_ASSERT(vkCreateFence(Application::Get().RendererGet().LogicalDeviceGet(), 
                              &fenceInfo, nullptr, &renderFinishedFence) == VK_SUCCESS,
                "Failed to create fence!");
    
    // Wait for previous frame's fence (ensures we don't get ahead of GPU)
    vkWaitForFences(Application::Get().RendererGet().LogicalDeviceGet(), 1, &renderFinishedFence, 
                    VK_TRUE, UINT64_MAX);
    vkResetFences(Application::Get().RendererGet().LogicalDeviceGet(), 1, &renderFinishedFence);
    
    // Acquire next image from swapchain
    VkResult result = vkAcquireNextImageKHR(Application::Get().RendererGet().LogicalDeviceGet(), 
                                           m_Handle, UINT64_MAX, imageAvailableSemaphore, 
                                           VK_NULL_HANDLE, &imageIndex);
    
    if (result == VK_SUBOPTIMAL_KHR) {
        // Swapchain needs recreation (window resized)
        Recreate();
        return;
    }
    RUNE_ASSERT(result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR, 
                "Failed to acquire swapchain image!");
    
    // Record and submit command buffer for rendering
    VkCommandBuffer cmdBuffer = Application::Get().RendererGet().BeginCommandBuffer();
	
    // Initialize pipeline manager and create debug pipeline
    auto* pipelineManager = Application::Get().RendererGet().PipelineManagerGet();
    if (!pipelineManager) {
        RUNE_ERROR("PipelineManager not initialized!");
    } else {
        // Create debug pipeline if it doesn't exist
        if (!pipelineManager->HasPipeline(PipelineType::Debug)) {
            pipelineManager->CreatePipeline(PipelineType::Debug, *m_Resources.get());
        }
		
        // Get the debug pipeline and bind/draw
        auto* pipeline = pipelineManager->GetPipeline(PipelineType::Debug);
        if (pipeline && pipeline->IsValid()) {
            // Begin render pass
            VkRenderPassBeginInfo rpBegin{};
            rpBegin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpBegin.renderPass = pipeline->GetRenderPass();
            rpBegin.framebuffer = m_Resources->FramebuffersGet()[imageIndex];
            rpBegin.renderArea.offset = { 0, 0 };
            rpBegin.renderArea.extent = m_Resources->ExtentGet();
			
            VkClearValue clearColor{ .color = { {0.2f, 0.3f, 0.3f, 1.0f} } };
            rpBegin.clearValueCount = 1;
            rpBegin.pClearValues = &clearColor;
			
            vkCmdBeginRenderPass(cmdBuffer, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
			
            vkCmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->Get());
			
            // Set viewport and scissor (required for dynamic state)
            VkViewport viewport{};
            viewport.x = 0.0f;
            viewport.y = 0.0f;
            viewport.width = static_cast<float>(m_Resources->ExtentGet().width);
            viewport.height = static_cast<float>(m_Resources->ExtentGet().height);
            viewport.minDepth = 0.0f;
            viewport.maxDepth = 1.0f;
            vkCmdSetViewport(cmdBuffer, 0, 1, &viewport);
			
            VkRect2D scissor{};
            scissor.offset = { 0, 0 };
            scissor.extent = m_Resources->ExtentGet();
            vkCmdSetScissor(cmdBuffer, 0, 1, &scissor);
			
            vkCmdDraw(cmdBuffer, 3, 1, 0, 0); // Draw triangle with 3 vertices
            
            // Render ImGui widgets on top of scene content
            Window* ownerWindow = OwnerGet();
            if (ownerWindow) {
                auto& gui = ownerWindow->GuiGet();
                gui.RenderToCmdBuffer(cmdBuffer);
            }
            
            vkCmdEndRenderPass(cmdBuffer);
        } else {
            RUNE_WARN("Debug pipeline not available");
        }
    }
	VkResult submitResult = Application::Get().RendererGet().SubmitCommandBuffer(imageAvailableSemaphore, renderFinishedSemaphore);
    RUNE_ASSERT(submitResult == VK_SUCCESS, "Failed to submit command buffer!");
    
    // Transition swapchain image from COLOR_ATTACHMENT_OPTIMAL to PRESENT_SRC_KHR
	VkImageMemoryBarrier layoutTransition{};
	layoutTransition.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	layoutTransition.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	layoutTransition.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	layoutTransition.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	layoutTransition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	layoutTransition.image = m_Resources->ImagesGet()[imageIndex];
	layoutTransition.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	layoutTransition.subresourceRange.baseMipLevel = 0;
	layoutTransition.subresourceRange.levelCount = 1;
	layoutTransition.subresourceRange.baseArrayLayer = 0;
	layoutTransition.subresourceRange.layerCount = 1;
	layoutTransition.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT_KHR;
	layoutTransition.dstAccessMask = VK_ACCESS_2_NONE_KHR;
	
	VkCommandBuffer layoutCmdBuffer = Application::Get().RendererGet().BeginCommandBuffer();
	vkCmdPipelineBarrier(layoutCmdBuffer, 
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR,
		VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT_KHR,
		0, 0, nullptr,
		0, nullptr,
		1, &layoutTransition);
	
	VkSemaphore presentReadySemaphore{};
	semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	RUNE_ASSERT(vkCreateSemaphore(Application::Get().RendererGet().LogicalDeviceGet(), &semaphoreInfo, nullptr, &presentReadySemaphore) == VK_SUCCESS, "Failed to create present ready semaphore!");
	
	VkResult layoutSubmitResult = Application::Get().RendererGet().SubmitCommandBuffer(renderFinishedSemaphore, presentReadySemaphore);
	RUNE_ASSERT(layoutSubmitResult == VK_SUCCESS, "Failed to submit layout transition command buffer!");
	
	VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &presentReadySemaphore;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &m_Handle;
    presentInfo.pImageIndices = &imageIndex;
    
	result = vkQueuePresentKHR(Application::Get().RendererGet().GraphicsQueueGet(), &presentInfo);
	RUNE_ASSERT(result != VK_ERROR_OUT_OF_DATE_KHR, "Swapchain out of date - needs recreation!");

	// Wait for GPU to finish using all resources before destroying them
	VkDevice logicalDevice = Application::Get().RendererGet().LogicalDeviceGet();
	vkDeviceWaitIdle(logicalDevice);
	
    // Cleanup
    vkDestroySemaphore(logicalDevice, presentReadySemaphore, nullptr);
    vkDestroySemaphore(logicalDevice, renderFinishedSemaphore, nullptr);
    vkDestroySemaphore(logicalDevice, imageAvailableSemaphore, nullptr);
    vkDestroyFence(logicalDevice, renderFinishedFence, nullptr);
}

void Swapchain::RecreateFramebuffersAfterPipeline(VkRenderPass renderPass)
{
	if (m_Resources && renderPass != VK_NULL_HANDLE)
	{
		m_Resources->RecreateFramebuffers(renderPass);
		RUNE_DEBUG("Swapchain framebuffers recreated with new render pass");
	}
}

}