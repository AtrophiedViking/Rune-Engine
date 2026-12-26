#pragma once
#include "PhysicsDebugSettings.h"
#include <glm/glm.hpp>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <cstdint>
#include <vector>

namespace Rune
{
	class Renderer;
	class Scene;

	// Draws debug wireframes for colliders and constraints into the shared
	// viewport render pass. Vertices are generated per frame from the ECS so
	// edits, animation and simulation transforms are reflected immediately.
	class ColliderRenderer
	{
	public:
		explicit ColliderRenderer(Renderer& renderer);
		~ColliderRenderer();
		ColliderRenderer(const ColliderRenderer&) = delete;
		ColliderRenderer& operator=(const ColliderRenderer&) = delete;

		bool EnsureCreated(VkRenderPass renderPass, VkFormat colorFormat);
		void Prepare(const Scene& scene, const PhysicsDebugSettings& settings);
		bool Render(VkCommandBuffer commandBuffer, const glm::mat4& viewProjection) const;
		void Destroy();

	private:
		struct LineVertex
		{
			glm::vec3 Position{ 0.0f };
			glm::vec4 Color{ 1.0f };
		};

		bool EnsureBuffer(std::size_t vertexCount);
		void BuildGeometry(const Scene& scene, const PhysicsDebugSettings& settings);

		Renderer& m_Renderer;
		VkRenderPass m_RenderPass = VK_NULL_HANDLE;
		VkFormat m_ColorFormat = VK_FORMAT_UNDEFINED;
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		VkPipeline m_Pipeline = VK_NULL_HANDLE;

		VkBuffer m_VertexBuffer = VK_NULL_HANDLE;
		VmaAllocation m_VertexAllocation = VK_NULL_HANDLE;
		void* m_VertexMapped = nullptr;
		std::uint32_t m_VertexCapacity = 0;
		std::uint32_t m_UploadedVertexCount = 0;
		std::vector<LineVertex> m_Vertices;
	};
}
