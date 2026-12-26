#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace Rune
{
	class Renderer;
	class SwapchainResources;

	enum class PipelineType
	{
		Debug,
		Wireframe,
		DepthVisualizer,
		Count
	};

	struct ShaderStage
	{
		VkShaderModule module = VK_NULL_HANDLE;
		VkPipelineShaderStageCreateInfo createInfo{};
		std::vector<std::uint32_t> spirvCode;

		~ShaderStage();
	};

	class Pipeline
	{
	public:
		Pipeline(Renderer& renderer, const SwapchainResources& resources);
		~Pipeline();

		VkPipeline Get() const { return m_Pipeline; }
		VkPipelineLayout GetLayout() const { return m_PipelineLayout; }
		VkRenderPass GetRenderPass() const { return m_RenderPass; }

		bool IsValid() const { return m_Pipeline != VK_NULL_HANDLE; }

		void Create(PipelineType type);
		void Destroy();

	private:
		Renderer& m_Renderer;
		VkFormat m_ColorFormat = VK_FORMAT_B8G8R8A8_UNORM;
		PipelineType m_Type = PipelineType::Debug;

		VkPipeline m_Pipeline = VK_NULL_HANDLE;
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		VkRenderPass m_RenderPass = VK_NULL_HANDLE;

		std::unique_ptr<ShaderStage> m_VertexShader;
		std::unique_ptr<ShaderStage> m_FragmentShader;
	};
}
