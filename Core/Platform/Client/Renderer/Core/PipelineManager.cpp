#include "PipelineManager.h"
#include "../VulkanRenderer.h"
#include "log/log.h"
#include "../../../../Source/FileSystem.h"
#include <filesystem>

namespace Rune {

// ShaderStage destructor - cleanup handled by Pipeline::Destroy()
ShaderStage::~ShaderStage() { }

// Pipeline constructor
Pipeline::Pipeline(Renderer& renderer, const SwapchainResources& resources)
	: m_Renderer(renderer), m_Resources(resources)
{
}

// Pipeline destructor
Pipeline::~Pipeline()
{
	Destroy();
}

void Pipeline::Create(PipelineType type)
{
	m_Type = type;
	RUNE_INFO("Creating pipeline type: {}", static_cast<int>(type));

	VkDevice device = m_Renderer.LogicalDeviceGet();

	// Load SPIR-V shader code - use executable directory for robust pathing
	// Executable is at .../Binaries/windows-x86_64/Debug/Client/, shaders are at project root Shaders/
	std::string exeDir = Rune::GetExecutableDirectory();
	std::filesystem::path baseDir = std::filesystem::path(exeDir).parent_path().parent_path().parent_path();
	
	// Try executable dir first (for standalone launches), then fall back to project root
	std::filesystem::path vertexPath = (std::filesystem::path(exeDir) / "Shaders/DebugVertex.spv").lexically_normal();
	if (!std::filesystem::exists(vertexPath)) {
		vertexPath = (baseDir / "Shaders/DebugVertex.spv").lexically_normal();
	}
	std::filesystem::path fragmentPath = (std::filesystem::path(exeDir) / "Shaders/DebugFragment.spv").lexically_normal();
	if (!std::filesystem::exists(fragmentPath)) {
		fragmentPath = (baseDir / "Shaders/DebugFragment.spv").lexically_normal();
	}

	RUNE_DEBUG("Loading vertex shader from: {}", vertexPath.string());
	RUNE_DEBUG("Loading fragment shader from: {}", fragmentPath.string());

	m_VertexShader = std::make_unique<ShaderStage>();
	m_FragmentShader = std::make_unique<ShaderStage>();

	m_VertexShader->spirvCode = Pipeline::LoadSPIRV(vertexPath);
	m_FragmentShader->spirvCode = Pipeline::LoadSPIRV(fragmentPath);

	if (m_VertexShader->spirvCode.empty() || m_FragmentShader->spirvCode.empty())
	{
		RUNE_ERROR("Failed to load shader SPIR-V!");
		return;
	}

	m_VertexShader->module = Pipeline::CreateShaderModule(m_Renderer, m_VertexShader->spirvCode);
	m_FragmentShader->module = Pipeline::CreateShaderModule(m_Renderer, m_FragmentShader->spirvCode);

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

	// Vertex input state (none for debug triangle)
	VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
	vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

	// Input assembly
	VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	// Viewport state
	VkPipelineViewportStateCreateInfo viewportState{};
	viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewportState.viewportCount = 1;
	viewportState.scissorCount = 1;

	// Rasterization
	VkPipelineRasterizationStateCreateInfo rasterizer{};
	rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
	rasterizer.lineWidth = 1.0f;
	rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
	rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;

	// Multisampling
	VkPipelineMultisampleStateCreateInfo multisampling{};
	multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	// Depth-stencil
	VkPipelineDepthStencilStateCreateInfo depthStencil{};
	depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depthStencil.depthTestEnable = VK_TRUE;
	depthStencil.depthWriteEnable = VK_TRUE;
	depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

	// Color blending
	VkPipelineColorBlendAttachmentState colorBlendAttachment{};
	colorBlendAttachment.colorWriteMask = 0xF;
	colorBlendAttachment.blendEnable = VK_FALSE;

	VkPipelineColorBlendStateCreateInfo colorBlending{};
	colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	colorBlending.attachmentCount = 1;
	colorBlending.pAttachments = &colorBlendAttachment;

	// Dynamic state
	std::vector<VkDynamicState> dynamicStates{ VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dynamicState{};
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
	dynamicState.pDynamicStates = dynamicStates.data();

	// Render pass
	VkAttachmentDescription colorAttachment{};
	colorAttachment.format = VK_FORMAT_B8G8R8A8_SRGB;
	colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
	colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	colorAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkAttachmentReference colorAttachmentRef{};
	colorAttachmentRef.attachment = 0;
	colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkSubpassDescription subpass{};
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &colorAttachmentRef;

	VkSubpassDependency dependency{};
	dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
	dependency.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

	VkRenderPassCreateInfo renderPassInfo{};
	renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	renderPassInfo.attachmentCount = 1;
	renderPassInfo.pAttachments = &colorAttachment;
	renderPassInfo.subpassCount = 1;
	renderPassInfo.pSubpasses = &subpass;
	renderPassInfo.dependencyCount = 1;
	renderPassInfo.pDependencies = &dependency;

	VkResult result = vkCreateRenderPass(device, &renderPassInfo, nullptr, &m_RenderPass);
	if (result != VK_SUCCESS)
	{
		RUNE_ERROR("Failed to create render pass!");
		return;
	}

	// Pipeline layout
	VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
	pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;

	result = vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &m_PipelineLayout);
	if (result != VK_SUCCESS)
	{
		RUNE_ERROR("Failed to create pipeline layout!");
		vkDestroyRenderPass(device, m_RenderPass, nullptr);
		return;
	}

	// Create graphics pipeline
	VkPipelineShaderStageCreateInfo shaderStages[] = { m_VertexShader->createInfo, m_FragmentShader->createInfo };

	VkGraphicsPipelineCreateInfo pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	pipelineInfo.stageCount = 2;
	pipelineInfo.pStages = shaderStages;
	pipelineInfo.pVertexInputState = &vertexInputInfo;
	pipelineInfo.pInputAssemblyState = &inputAssembly;
	pipelineInfo.pViewportState = &viewportState;
	pipelineInfo.pRasterizationState = &rasterizer;
	pipelineInfo.pMultisampleState = &multisampling;
	pipelineInfo.pDepthStencilState = &depthStencil;
	pipelineInfo.pColorBlendState = &colorBlending;
	pipelineInfo.pDynamicState = &dynamicState;
	pipelineInfo.layout = m_PipelineLayout;
	pipelineInfo.renderPass = m_RenderPass;
	pipelineInfo.subpass = 0;

	result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_Pipeline);
	if (result != VK_SUCCESS)
	{
		RUNE_ERROR("Failed to create graphics pipeline: {}", static_cast<int32_t>(result));
		return;
	}

	RUNE_INFO("Debug pipeline created successfully!");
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

	if (m_VertexShader && m_VertexShader->module != VK_NULL_HANDLE)
	{
		vkDestroyShaderModule(device, m_VertexShader->module, nullptr);
	}
	if (m_FragmentShader && m_FragmentShader->module != VK_NULL_HANDLE)
	{
		vkDestroyShaderModule(device, m_FragmentShader->module, nullptr);
	}

	m_VertexShader.reset();
	m_FragmentShader.reset();
}

// PipelineManager constructor
PipelineManager::PipelineManager(Renderer& renderer)
	: m_Renderer(renderer)
{
}

// PipelineManager destructor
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

	m_Pipelines[type] = std::make_unique<Pipeline>(m_Renderer, resources);
	m_Pipelines[type]->Create(type);
	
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

	m_CurrentPipeline = std::move(m_Pipelines[type]);
	m_CurrentPipelineType = type;
	return true;
}

void PipelineManager::DestroyAllPipelines()
{
	m_Pipelines.clear();
	m_CurrentPipeline.reset();
	m_CurrentPipelineType = PipelineType::Debug;
}

bool PipelineManager::HasPipeline(PipelineType type) const
{
	return m_Pipelines.find(type) != m_Pipelines.end();
}

Pipeline* PipelineManager::GetPipeline(PipelineType type)
{
	auto it = m_Pipelines.find(type);
	return (it != m_Pipelines.end()) ? it->second.get() : nullptr;
}

const Pipeline* PipelineManager::GetPipeline(PipelineType type) const
{
	auto it = m_Pipelines.find(type);
	return (it != m_Pipelines.end()) ? it->second.get() : nullptr;
}

VkShaderModule Pipeline::CreateShaderModule(Renderer& renderer, const std::vector<uint32_t>& code)
{
	VkShaderModuleCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	createInfo.codeSize = code.size() * sizeof(uint32_t);
	createInfo.pCode = code.data();

	VkShaderModule module;
	VkResult result = vkCreateShaderModule(renderer.LogicalDeviceGet(), &createInfo, nullptr, &module);
	if (result != VK_SUCCESS)
	{
		RUNE_ERROR("Failed to create shader module!");
		return VK_NULL_HANDLE;
	}

	return module;
}

std::vector<uint32_t> Pipeline::LoadSPIRV(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::ate | std::ios::binary);
	if (!file.is_open())
	{
		RUNE_ERROR("Failed to open SPIR-V file: {}", path.string());
		return {};
	}

	size_t fileSize = static_cast<size_t>(file.tellg());
	std::vector<uint32_t> buffer(fileSize / sizeof(uint32_t));

	file.seekg(0);
	file.read(reinterpret_cast<char*>(buffer.data()), fileSize);
	file.close();

	return buffer;
}

} // namespace Rune
