#pragma once
#include "Resources/SwapchainResources.h"
#include <vulkan/vulkan.h>
#include <unordered_map>
#include <string>
#include <memory>
#include <vector>
#include <fstream>
#include <filesystem>

namespace Rune
{
	class Renderer;

	enum class PipelineType
	{
		Debug,
		Mesh,
		Wireframe,
		DepthVisualizer,
		Count
	};

	struct ShaderStage
	{
		VkShaderModule module = VK_NULL_HANDLE;
		VkPipelineShaderStageCreateInfo createInfo{};
		std::vector<uint32_t> spirvCode;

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
		friend class PipelineManager;
		static VkShaderModule CreateShaderModule(Renderer& renderer, const std::vector<uint32_t>& code);
		static std::vector<uint32_t> LoadSPIRV(const std::filesystem::path& path);

		Renderer& m_Renderer;
		const SwapchainResources& m_Resources;
		
		PipelineType m_Type = PipelineType::Debug;
		
		VkPipeline m_Pipeline = VK_NULL_HANDLE;
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		VkRenderPass m_RenderPass = VK_NULL_HANDLE;
		
		std::unique_ptr<ShaderStage> m_VertexShader;
		std::unique_ptr<ShaderStage> m_FragmentShader;

	};

	class PipelineManager
	{
	public:
		PipelineManager(Renderer& renderer);
		~PipelineManager();

		bool CreatePipeline(PipelineType type, const SwapchainResources& resources);
		Pipeline* GetCurrentPipeline() { return m_CurrentPipeline.get(); }
		const Pipeline* GetCurrentPipeline() const { return m_CurrentPipeline.get(); }
		bool SwitchPipeline(PipelineType type, const SwapchainResources& resources);
		void DestroyAllPipelines();
		bool HasPipeline(PipelineType type) const;
		Pipeline* GetPipeline(PipelineType type);
		const Pipeline* GetPipeline(PipelineType type) const;

	private:
		Renderer& m_Renderer;
		std::unordered_map<PipelineType, std::unique_ptr<Pipeline>> m_Pipelines;
		std::unique_ptr<Pipeline> m_CurrentPipeline;
		PipelineType m_CurrentPipelineType = PipelineType::Debug;
	};
}
