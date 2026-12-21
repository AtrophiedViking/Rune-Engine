#pragma once
#include "Core/PipelineManager.h"
#include <vk_mem_alloc.h>
#include "../Platform/Client/Window.h"

namespace Rune
{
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

	private:
		void InstanceCreate(const char* name);
		void InstanceDestroy();
		void PhysicalDevicePick();
		void LogicalDeviceCreate();
		void LogicalDeviceDestroy();
		void AllocatorCreate();
		void AllocatorDestroy();

	private:
		void QueueCreate();
		
		VmaAllocator m_allocator = nullptr;
		VkInstance m_Instance = nullptr;
		VkPhysicalDevice m_PhysicalDevice = nullptr;
		VkDevice m_LogicalDevice = nullptr;
	VkQueue m_GraphicsQueue = nullptr;
	uint32_t m_QueueFamilyIndex = UINT32_MAX;
	
	// Command buffer pool
	VkCommandPool m_CommandPool = VK_NULL_HANDLE;
	VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
	void CreateCommandPool();
	void DestroyCommandPool();

public:
	VkCommandBuffer BeginCommandBuffer();
	VkResult SubmitCommandBuffer(VkSemaphore imageAvailableSemaphore, VkSemaphore renderFinishedSemaphore);
	std::unique_ptr<PipelineManager> m_PipelineManager = nullptr;
	PipelineManager* PipelineManagerGet() { return m_PipelineManager.get(); }
};
}

