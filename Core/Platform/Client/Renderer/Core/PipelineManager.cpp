#include "PipelineManager.h"
#include "../VulkanRenderer.h"
#include "log/log.h"

namespace Rune
{
	PipelineManager::PipelineManager(Renderer& renderer)
		: m_Renderer(renderer)
	{
	}

	PipelineManager::~PipelineManager()
	{
		DestroyAllPipelines();
	}

	bool PipelineManager::CreatePipeline(PipelineType type, const SwapchainResources& resources)
	{
		if (HasPipeline(type))
		{
			RUNE_WARN("Pipeline type {} already exists", static_cast<int>(type));
			return true;
		}

		auto pipeline = std::make_unique<Pipeline>(m_Renderer, resources);
		pipeline->Create(type);
		if (!pipeline->IsValid())
		{
			RUNE_ERROR("Failed to create pipeline type: {}", static_cast<int>(type));
			return false;
		}

		m_Pipelines[type] = std::move(pipeline);
		RUNE_INFO("Created pipeline type: {}", static_cast<int>(type));
		return true;
	}

	bool PipelineManager::SwitchPipeline(PipelineType type, const SwapchainResources& resources)
	{
		if (!HasPipeline(type))
		{
			RUNE_WARN("Pipeline type {} not found, creating it first", static_cast<int>(type));
			if (!CreatePipeline(type, resources))
				return false;
		}

		m_CurrentPipelineType = type;
		return true;
	}

	void PipelineManager::DestroyAllPipelines()
	{
		m_Pipelines.clear();
		m_LightingPipeline.reset();
		m_CurrentPipelineType = PipelineType::Debug;
	}

	bool PipelineManager::HasPipeline(PipelineType type) const
	{
		return m_Pipelines.find(type) != m_Pipelines.end();
	}

	Pipeline* PipelineManager::GetPipeline(PipelineType type)
	{
		const auto it = m_Pipelines.find(type);
		return it != m_Pipelines.end() ? it->second.get() : nullptr;
	}

	const Pipeline* PipelineManager::GetPipeline(PipelineType type) const
	{
		const auto it = m_Pipelines.find(type);
		return it != m_Pipelines.end() ? it->second.get() : nullptr;
	}

	bool PipelineManager::CreateLightingPipeline(const SwapchainResources& resources)
	{
		if (m_LightingPipeline)
			return true;

		auto lightingPipeline = std::make_unique<LightingPipeline>(m_Renderer, resources);
		if (!lightingPipeline->Create())
		{
			RUNE_ERROR("Failed to create lighting pipeline");
			return false;
		}

		m_LightingPipeline = std::move(lightingPipeline);
		return true;
	}
}
