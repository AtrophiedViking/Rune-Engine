#pragma once
#include "Pipeline.h"
#include "LightingPipeline.h"
#include <memory>
#include <unordered_map>

namespace Rune
{
	class Renderer;
	class SwapchainResources;

	class PipelineManager
	{
	public:
		PipelineManager(Renderer& renderer);
		~PipelineManager();

		bool CreatePipeline(PipelineType type, const SwapchainResources& resources);
		Pipeline* GetCurrentPipeline() { return GetPipeline(m_CurrentPipelineType); }
		const Pipeline* GetCurrentPipeline() const { return GetPipeline(m_CurrentPipelineType); }
		bool SwitchPipeline(PipelineType type, const SwapchainResources& resources);
		void DestroyAllPipelines();
		bool HasPipeline(PipelineType type) const;
		Pipeline* GetPipeline(PipelineType type);
		const Pipeline* GetPipeline(PipelineType type) const;

		bool CreateLightingPipeline(const SwapchainResources& resources);
		LightingPipeline* LightingPipelineGet() { return m_LightingPipeline.get(); }
		const LightingPipeline* LightingPipelineGet() const { return m_LightingPipeline.get(); }

	private:
		Renderer& m_Renderer;
		std::unordered_map<PipelineType, std::unique_ptr<Pipeline>> m_Pipelines;
		std::unique_ptr<LightingPipeline> m_LightingPipeline;
		PipelineType m_CurrentPipelineType = PipelineType::Debug;
	};
}
