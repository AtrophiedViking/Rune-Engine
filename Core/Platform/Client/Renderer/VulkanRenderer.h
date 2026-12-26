#pragma once
#include "Core/PipelineManager.h"
#include <vk_mem_alloc.h>
#include <format>
#include <memory>
#include <stdexcept>

namespace Rune
{
	inline void CheckVulkan(VkResult result, const char* operation)
	{
		if (result != VK_SUCCESS)
			throw std::runtime_error(std::format("{} failed: VkResult {}", operation, static_cast<int>(result)));
	}

	class Renderer
	{
	public:
		Renderer();
		~Renderer();

		VkInstance InstanceGet() const { return m_Instance; }
		VkPhysicalDevice PhysicalDeviceGet() const { return m_PhysicalDevice; }
		VkDevice LogicalDeviceGet() const { return m_LogicalDevice; }
		VmaAllocator AllocatorGet() const { return m_allocator; }
		VkQueue GraphicsQueueGet() const { return m_GraphicsQueue; }
		uint32_t QueueFamilyIndexGet() const { return m_QueueFamilyIndex; }
		VkCommandPool CommandPoolGet() const { return m_CommandPool; }
		PipelineManager* PipelineManagerGet() { return m_PipelineManager.get(); }

	private:
		void InstanceCreate(const char* name);
		void InstanceDestroy();
		void PhysicalDevicePick();
		void LogicalDeviceCreate();
		void LogicalDeviceDestroy();
		void AllocatorCreate();
		void AllocatorDestroy();
		void QueueCreate();
		void CreateCommandPool();
		void DestroyCommandPool();

		VmaAllocator m_allocator = nullptr;
		VkInstance m_Instance = VK_NULL_HANDLE;
		VkPhysicalDevice m_PhysicalDevice = VK_NULL_HANDLE;
		VkDevice m_LogicalDevice = VK_NULL_HANDLE;
		VkQueue m_GraphicsQueue = VK_NULL_HANDLE;
		uint32_t m_QueueFamilyIndex = UINT32_MAX;
		VkCommandPool m_CommandPool = VK_NULL_HANDLE;
		std::unique_ptr<PipelineManager> m_PipelineManager;
	};
}
