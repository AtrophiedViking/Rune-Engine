#include "Pipeline.h"
#include "Resources/SwapchainResources.h"
#include "../VulkanRenderer.h"
#include "ShaderUtils.h"
#include "log/log.h"
#include <filesystem>

namespace Rune
{
	ShaderStage::~ShaderStage() = default;

	Pipeline::Pipeline(Renderer& renderer, const SwapchainResources& resources)
		: m_Renderer(renderer), m_ColorFormat(resources.ColorFormatGet())
	{
	}

	Pipeline::~Pipeline()
	{
		Destroy();
	}

	void Pipeline::Create(PipelineType type)
	{
		m_Type = type;
		RUNE_INFO("Creating pipeline type: {}", static_cast<int>(type));

		VkDevice device = m_Renderer.LogicalDeviceGet();
		const std::filesystem::path vertexPath = ShaderPathGet("DebugVertex.spv");
		const std::filesystem::path fragmentPath = ShaderPathGet("DebugFragment.spv");
		RUNE_DEBUG("Loading vertex shader from: {}", vertexPath.string());
		RUNE_DEBUG("Loading fragment shader from: {}", fragmentPath.string());

		m_VertexShader = std::make_unique<ShaderStage>();
		m_FragmentShader = std::make_unique<ShaderStage>();
		m_VertexShader->spirvCode = LoadSPIRV(vertexPath);
		m_FragmentShader->spirvCode = LoadSPIRV(fragmentPath);

		if (m_VertexShader->spirvCode.empty() || m_FragmentShader->spirvCode.empty())
		{
			RUNE_ERROR("Failed to load shader SPIR-V!");
			return;
		}

		m_VertexShader->module = CreateShaderModule(m_Renderer, m_VertexShader->spirvCode);
		m_FragmentShader->module = CreateShaderModule(m_Renderer, m_FragmentShader->spirvCode);
		if (m_VertexShader->module == VK_NULL_HANDLE || m_FragmentShader->module == VK_NULL_HANDLE)
		{
			RUNE_ERROR("Failed to create shader modules!");
			return;
		}

		m_VertexShader->createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		m_VertexShader->createInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
		m_VertexShader->createInfo.module = m_VertexShader->module;
		m_VertexShader->createInfo.pName = "main";

		m_FragmentShader->createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		m_FragmentShader->createInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		m_FragmentShader->createInfo.module = m_FragmentShader->module;
		m_FragmentShader->createInfo.pName = "main";

		VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
		vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

		VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		VkPipelineViewportStateCreateInfo viewportState{};
		viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewportState.viewportCount = 1;
		viewportState.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rasterizer{};
		rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
		rasterizer.lineWidth = 1.0f;
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineColorBlendAttachmentState colorBlendAttachment{};
		colorBlendAttachment.colorWriteMask = 0xF;
		colorBlendAttachment.blendEnable = VK_FALSE;

		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = 1;
		colorBlending.pAttachments = &colorBlendAttachment;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkAttachmentDescription colorAttachment{};
		colorAttachment.format = m_ColorFormat;
		colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

		VkAttachmentReference colorReference{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorReference;

		VkSubpassDependency dependency{};
		dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
		dependency.dstSubpass = 0;
		dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
		dependency.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &colorAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 1;
		renderPassInfo.pDependencies = &dependency;
		if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &m_RenderPass) != VK_SUCCESS)
		{
			RUNE_ERROR("Failed to create render pass!");
			return;
		}

		VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
		pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &m_PipelineLayout) != VK_SUCCESS)
		{
			RUNE_ERROR("Failed to create pipeline layout!");
			return;
		}

		const VkPipelineShaderStageCreateInfo shaderStages[] = { m_VertexShader->createInfo, m_FragmentShader->createInfo };
		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInputInfo;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_PipelineLayout;
		pipelineInfo.renderPass = m_RenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		const VkResult result = vkCreateGraphicsPipelines(
			device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_Pipeline);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Failed to create graphics pipeline: {}", static_cast<int32_t>(result));
			m_Pipeline = VK_NULL_HANDLE;
			return;
		}
		RUNE_INFO("Pipeline type {} created successfully!", static_cast<int>(type));
	}

	void Pipeline::Destroy()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		if (m_Pipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_Pipeline, nullptr);
			m_Pipeline = VK_NULL_HANDLE;
		}
		if (m_PipelineLayout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(device, m_PipelineLayout, nullptr);
			m_PipelineLayout = VK_NULL_HANDLE;
		}
		if (m_RenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_RenderPass, nullptr);
			m_RenderPass = VK_NULL_HANDLE;
		}
		if (m_VertexShader)
		{
			if (m_VertexShader->module != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, m_VertexShader->module, nullptr);
			m_VertexShader.reset();
		}
		if (m_FragmentShader)
		{
			if (m_FragmentShader->module != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, m_FragmentShader->module, nullptr);
			m_FragmentShader.reset();
		}
	}
}
