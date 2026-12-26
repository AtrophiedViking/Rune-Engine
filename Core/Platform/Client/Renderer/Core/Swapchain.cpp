#include "Swapchain.h"
#include "Resources/SwapchainResources.h"
#include "../../Application-Client.h"
#include "../VulkanRenderer.h"
#include "../../Window.h"
#include <algorithm>

namespace Rune
{
	Swapchain::Swapchain(Window* window)
	{
		Create(window);
	}

	Swapchain::~Swapchain()
	{
		Destroy();
	}

	void Swapchain::Create(Window* window)
	{
		m_Owner = window;

		auto& renderer = Application::Get().RendererGet();
		VkDevice device = renderer.LogicalDeviceGet();

		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = renderer.CommandPoolGet();
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 1;
		CheckVulkan(vkAllocateCommandBuffers(device, &allocInfo, &m_CommandBuffer), "vkAllocateCommandBuffers");

		VkSemaphoreCreateInfo semaphoreInfo{};
		semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		CheckVulkan(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &m_AcquireSemaphore), "vkCreateSemaphore");

		VkFenceCreateInfo fenceInfo{};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
		CheckVulkan(vkCreateFence(device, &fenceInfo, nullptr, &m_FrameFence), "vkCreateFence");

		CreateSwapchain();
		RUNE_INFO("Created Swapchain for Window: {}", window->TitleGet());
	}

	void Swapchain::Destroy()
	{
		if (!m_Owner)
			return;

		auto& renderer = Application::Get().RendererGet();
		VkDevice device = renderer.LogicalDeviceGet();

		vkDeviceWaitIdle(device);
		DestroySwapchain();

		if (m_FrameFence != VK_NULL_HANDLE)
		{
			vkDestroyFence(device, m_FrameFence, nullptr);
			m_FrameFence = VK_NULL_HANDLE;
		}
		if (m_AcquireSemaphore != VK_NULL_HANDLE)
		{
			vkDestroySemaphore(device, m_AcquireSemaphore, nullptr);
			m_AcquireSemaphore = VK_NULL_HANDLE;
		}
		if (m_CommandBuffer != VK_NULL_HANDLE)
		{
			vkFreeCommandBuffers(device, renderer.CommandPoolGet(), 1, &m_CommandBuffer);
			m_CommandBuffer = VK_NULL_HANDLE;
		}

		m_Owner = nullptr;
		RUNE_DEBUG("Destroyed Swapchain!");
	}

	void Swapchain::CreateSwapchain()
	{
		auto& renderer = Application::Get().RendererGet();
		VkPhysicalDevice physicalDevice = renderer.PhysicalDeviceGet();
		VkDevice device = renderer.LogicalDeviceGet();

		VkSurfaceCapabilitiesKHR surfaceCaps{};
		CheckVulkan(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, m_Owner->SurfaceGet(), &surfaceCaps), "Query surface capabilities");

		VkExtent2D swapchainExtent{ surfaceCaps.currentExtent };
		if (surfaceCaps.currentExtent.width == 0xFFFFFFFF) {
			glm::vec2 framebufferSize = m_Owner->GetFramebufferSize();
			swapchainExtent = {
				.width = std::clamp(static_cast<uint32_t>(framebufferSize.x), surfaceCaps.minImageExtent.width, surfaceCaps.maxImageExtent.width),
				.height = std::clamp(static_cast<uint32_t>(framebufferSize.y), surfaceCaps.minImageExtent.height, surfaceCaps.maxImageExtent.height)
			};
		}

		uint32_t minImageCount = (std::max)(2u, surfaceCaps.minImageCount);
		if (surfaceCaps.maxImageCount != 0 && surfaceCaps.maxImageCount < minImageCount)
			throw std::runtime_error("Swapchain cannot provide the two images required by ImGui");

		VkSwapchainCreateInfoKHR swapchainCreateInfo{
			.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
			.surface = m_Owner->SurfaceGet(),
			.minImageCount = minImageCount,
			.imageFormat = SwapchainResources::ColorFormat,
			.imageColorSpace = VK_COLORSPACE_SRGB_NONLINEAR_KHR,
			.imageExtent{ .width = swapchainExtent.width, .height = swapchainExtent.height },
			.imageArrayLayers = 1,
			.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			.preTransform = surfaceCaps.currentTransform,
			.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
			.presentMode = VK_PRESENT_MODE_FIFO_KHR,
			.clipped = VK_TRUE
		};
		CheckVulkan(vkCreateSwapchainKHR(device, &swapchainCreateInfo, nullptr, &m_Handle), "vkCreateSwapchainKHR");

		m_Extent = swapchainExtent;
		m_Resources = std::make_unique<SwapchainResources>(*this);

		m_PresentSemaphores.resize(m_Resources->ImageViewsGet().size());
		VkSemaphoreCreateInfo semaphoreInfo{};
		semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		for (VkSemaphore& semaphore : m_PresentSemaphores)
			CheckVulkan(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore), "vkCreateSemaphore");

		m_Rebuild = false;
		RUNE_DEBUG("Created New Swapchain!");
	}

	void Swapchain::DestroySwapchain()
	{
		auto& renderer = Application::Get().RendererGet();
		VkDevice device = renderer.LogicalDeviceGet();

		for (VkSemaphore semaphore : m_PresentSemaphores)
			vkDestroySemaphore(device, semaphore, nullptr);
		m_PresentSemaphores.clear();

		m_Resources = nullptr;
		if (m_Handle != VK_NULL_HANDLE)
		{
			vkDestroySwapchainKHR(device, m_Handle, nullptr);
			m_Handle = VK_NULL_HANDLE;
		}
	}

	void Swapchain::Recreate()
	{
		if (!m_Owner)
			return;

		RUNE_INFO("Recreating swapchain for Window: {}", m_Owner->TitleGet());

		auto& renderer = Application::Get().RendererGet();
		vkDeviceWaitIdle(renderer.LogicalDeviceGet());

		DestroySwapchain();
		CreateSwapchain();

		auto* pipelineManager = renderer.PipelineManagerGet();
		auto* pipeline = pipelineManager ? pipelineManager->GetPipeline(PipelineType::Debug) : nullptr;
		if (pipeline && pipeline->IsValid())
			m_Resources->RecreateFramebuffers(pipeline->GetRenderPass());

		RUNE_DEBUG("Swapchain recreated successfully!");
	}

	bool Swapchain::Prepare()
	{
		if (!m_Owner || !m_Owner->IsValid())
			return false;

		glm::vec2 framebufferSize = m_Owner->GetFramebufferSize();
		if (framebufferSize.x <= 0 || framebufferSize.y <= 0 || glfwGetWindowAttrib(m_Owner->GetHandle(), GLFW_ICONIFIED))
			return false;

		if (m_Rebuild || m_Handle == VK_NULL_HANDLE || !m_Resources)
		{
			Recreate();
		}
		else if (static_cast<uint32_t>(framebufferSize.x) != m_Extent.width || static_cast<uint32_t>(framebufferSize.y) != m_Extent.height)
		{
			Recreate();
		}

		return m_Handle != VK_NULL_HANDLE && m_Resources && !m_Resources->FramebuffersGet().empty();
	}

	void Swapchain::Present()
	{
		auto& renderer = Application::Get().RendererGet();
		VkDevice device = renderer.LogicalDeviceGet();
		VkQueue queue = renderer.GraphicsQueueGet();

		auto* pipelineManager = renderer.PipelineManagerGet();
		if (!pipelineManager)
		{
			RUNE_ERROR("PipelineManager not initialized!");
			return;
		}

		auto* pipeline = pipelineManager->GetPipeline(PipelineType::Debug);
		if (!pipeline || !pipeline->IsValid())
		{
			RUNE_WARN("Debug pipeline not available");
			return;
		}

		if (!m_Resources || m_Resources->FramebuffersGet().empty())
			return;

		CheckVulkan(vkWaitForFences(device, 1, &m_FrameFence, VK_TRUE, UINT64_MAX), "Wait for frame fence");

		uint32_t imageIndex = 0;
		VkResult result = vkAcquireNextImageKHR(device, m_Handle, UINT64_MAX, m_AcquireSemaphore, VK_NULL_HANDLE, &imageIndex);
		if (result == VK_ERROR_OUT_OF_DATE_KHR)
		{
			m_Rebuild = true;
			return;
		}
		if (result == VK_SUBOPTIMAL_KHR)
			m_Rebuild = true;
		else
			CheckVulkan(result, "vkAcquireNextImageKHR");

		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		CheckVulkan(vkBeginCommandBuffer(m_CommandBuffer, &beginInfo), "vkBeginCommandBuffer");

		// Record layer-owned scene passes (such as offscreen viewport targets) before the UI pass
		Window* ownerWindow = OwnerGet();
		if (ownerWindow)
			ownerWindow->OnRenderScene(m_CommandBuffer);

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

		vkCmdBeginRenderPass(m_CommandBuffer, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindPipeline(m_CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->Get());

		// Set viewport and scissor (required for dynamic state)
		VkViewport viewport{};
		viewport.x = 0.0f;
		viewport.y = 0.0f;
		viewport.width = static_cast<float>(m_Resources->ExtentGet().width);
		viewport.height = static_cast<float>(m_Resources->ExtentGet().height);
		viewport.minDepth = 0.0f;
		viewport.maxDepth = 1.0f;
		vkCmdSetViewport(m_CommandBuffer, 0, 1, &viewport);

		VkRect2D scissor{};
		scissor.offset = { 0, 0 };
		scissor.extent = m_Resources->ExtentGet();
		vkCmdSetScissor(m_CommandBuffer, 0, 1, &scissor);

		vkCmdDraw(m_CommandBuffer, 3, 1, 0, 0); // Draw triangle with 3 vertices

		// Render ImGui widgets on top of scene content
		if (ownerWindow)
		{
			auto& gui = ownerWindow->GuiGet();
			gui.RenderToCmdBuffer(m_CommandBuffer);
		}

		vkCmdEndRenderPass(m_CommandBuffer);
		CheckVulkan(vkEndCommandBuffer(m_CommandBuffer), "vkEndCommandBuffer");

		VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSubmitInfo submitInfo{};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.waitSemaphoreCount = 1;
		submitInfo.pWaitSemaphores = &m_AcquireSemaphore;
		submitInfo.pWaitDstStageMask = &waitStage;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &m_CommandBuffer;
		submitInfo.signalSemaphoreCount = 1;
		submitInfo.pSignalSemaphores = &m_PresentSemaphores[imageIndex];

		CheckVulkan(vkResetFences(device, 1, &m_FrameFence), "vkResetFences");
		CheckVulkan(vkQueueSubmit(queue, 1, &submitInfo, m_FrameFence), "vkQueueSubmit");

		VkPresentInfoKHR presentInfo{};
		presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentInfo.waitSemaphoreCount = 1;
		presentInfo.pWaitSemaphores = &m_PresentSemaphores[imageIndex];
		presentInfo.swapchainCount = 1;
		presentInfo.pSwapchains = &m_Handle;
		presentInfo.pImageIndices = &imageIndex;

		result = vkQueuePresentKHR(queue, &presentInfo);
		if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
			m_Rebuild = true;
		else
			CheckVulkan(result, "vkQueuePresentKHR");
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
