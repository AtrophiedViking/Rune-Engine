#include "LightingPipeline.h"
#include "../VulkanRenderer.h"
#include "Resources/SwapchainResources.h"
#include "Assets/AssetTypes.h"
#include "ShaderUtils.h"
#include "log/log.h"
#include <cstddef>

namespace Rune
{
	namespace
	{
		const char* FragmentShaderFor(LightingMethod method)
		{
			switch (method)
			{
			case LightingMethod::Unlit: return "MeshUnlitFragment.spv";
			case LightingMethod::Lambert: return "MeshLambertFragment.spv";
			case LightingMethod::BlinnPhong: return "MeshBlinnPhongFragment.spv";
			case LightingMethod::PBR: return "MeshPBRFragment.spv";
			case LightingMethod::FullBSDF: return "MeshFullBSDFFragment.spv";
			default: return nullptr;
			}
		}

		const char* PassName(LightingPipeline::Pass pass)
		{
			switch (pass)
			{
			case LightingPipeline::Pass::Opaque: return "opaque";
			case LightingPipeline::Pass::Solid: return "solid";
			case LightingPipeline::Pass::Blend: return "blend";
			default: return "unknown";
			}
		}

		const char* CullModeName(LightingPipeline::CullMode cullMode)
		{
			switch (cullMode)
			{
			case LightingPipeline::CullMode::Back: return "back-cull";
			case LightingPipeline::CullMode::Front: return "front-cull";
			case LightingPipeline::CullMode::None: return "double-sided";
			default: return "unknown";
			}
		}

		void VertexInputStateFill(VkVertexInputBindingDescription& binding,
			std::array<VkVertexInputAttributeDescription, 7>& attributes,
			VkPipelineVertexInputStateCreateInfo& state)
		{
			binding.binding = 0;
			binding.stride = sizeof(Vertex);
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			attributes[0] = { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(Vertex, position) };
			attributes[1] = { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(Vertex, normal) };
			attributes[2] = { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(Vertex, tangent) };
			attributes[3] = { .location = 3, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(Vertex, texCoord) };
			attributes[4] = { .location = 4, .binding = 0, .format = VK_FORMAT_R32G32B32A32_UINT, .offset = offsetof(Vertex, joints) };
			attributes[5] = { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(Vertex, weights) };
			attributes[6] = { .location = 6, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(Vertex, texCoord1) };

			state = {};
			state.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			state.vertexBindingDescriptionCount = 1;
			state.pVertexBindingDescriptions = &binding;
			state.vertexAttributeDescriptionCount = 7;
			state.pVertexAttributeDescriptions = attributes.data();
		}
	}

	const char* LightingMethodName(LightingMethod method)
	{
		switch (method)
		{
		case LightingMethod::Unlit: return "Unlit";
		case LightingMethod::Lambert: return "Lambert";
		case LightingMethod::BlinnPhong: return "Blinn-Phong";
		case LightingMethod::PBR: return "PBR";
		case LightingMethod::FullBSDF: return "Full BSDF";
		default: return "Unknown";
		}
	}

	LightingPipeline::LightingPipeline(Renderer& renderer, const SwapchainResources& resources)
		: m_Renderer(renderer), m_ColorFormat(resources.ColorFormatGet()), m_DepthFormat(resources.DepthFormatGet())
	{
	}

	LightingPipeline::~LightingPipeline()
	{
		Destroy();
	}

	bool LightingPipeline::Create()
	{
		if (IsValid())
			return true;

		Destroy();

		if (!CreateRenderPass(m_RenderPass, false, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) ||
			!CreateRenderPass(m_TransparentRenderPass, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ||
			!CreateShadowRenderPass() ||
			!CreateDepthPrepassRenderPass() ||
			!CreateSsaoRenderPass() ||
			!CreateGiRenderPass() ||
			!CreateGiRawRenderPass() ||
			!CreateDescriptorLayouts())
		{
			Destroy();
			return false;
		}

		const std::vector<uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("MeshVertex.spv"));
		if (vertexCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing MeshVertex.spv");
			Destroy();
			return false;
		}

		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		if (vertexModule == VK_NULL_HANDLE)
		{
			Destroy();
			return false;
		}

		CreateDepthOnlyPipelines(vertexModule, m_ShadowRenderPass, m_ShadowPipelines, "shadow");
		CreateDepthOnlyPipelines(vertexModule, m_DepthPrepassRenderPass, m_DepthPrepassPipelines, "depth prepass");
		CreateSkyPipeline();
		CreateSsaoPipeline();
		CreateGiPipeline();
		CreateGiCompositePipeline();

		bool anyCreated = false;
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		for (uint32_t i = 0; i < static_cast<uint32_t>(LightingMethod::Count); ++i)
		{
			const LightingMethod method = static_cast<LightingMethod>(i);
			const char* fragmentFile = FragmentShaderFor(method);
			if (!fragmentFile)
				continue;

			const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet(fragmentFile));
			if (fragmentCode.empty())
			{
				RUNE_ERROR("Lighting pipeline: missing {}", fragmentFile);
				continue;
			}

			const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
			if (fragmentModule == VK_NULL_HANDLE)
				continue;

			// Transparent pipelines use a variant compiled without G-buffer outputs.
			std::string transparentFile(fragmentFile);
			const std::size_t extensionPos = transparentFile.rfind(".spv");
			if (extensionPos != std::string::npos)
				transparentFile.replace(extensionPos, 4, "Transparent.spv");
			VkShaderModule transparentModule = VK_NULL_HANDLE;
			const std::vector<uint32_t> transparentCode = LoadSPIRV(ShaderPathGet(transparentFile.c_str()));
			if (!transparentCode.empty())
				transparentModule = CreateShaderModule(m_Renderer, transparentCode);
			if (transparentModule == VK_NULL_HANDLE)
				RUNE_WARN("Lighting pipeline: missing {}, transparent passes reuse the opaque shader", transparentFile);

			for (uint32_t passIndex = 0; passIndex < 3; ++passIndex)
			{
				for (uint32_t cull = 0; cull < 3; ++cull)
				{
					const Pass pass = static_cast<Pass>(passIndex);
					const CullMode cullMode = static_cast<CullMode>(cull);
					const VkShaderModule passFragment = pass == Pass::Opaque || transparentModule == VK_NULL_HANDLE
						? fragmentModule
						: transparentModule;
					if (CreateGraphicsPipeline(method, pass, cullMode, vertexModule, passFragment))
						anyCreated = true;
					else
						RUNE_ERROR("Lighting pipeline: failed to create {} {} {} pipeline",
							LightingMethodName(method), PassName(pass), CullModeName(cullMode));
				}
			}

			if (transparentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, transparentModule, nullptr);
			vkDestroyShaderModule(device, fragmentModule, nullptr);
		}

		vkDestroyShaderModule(device, vertexModule, nullptr);

		if (!anyCreated)
		{
			Destroy();
			return false;
		}

		RUNE_INFO("Lighting pipeline created with {} methods", static_cast<int>(LightingMethod::Count));
		return true;
	}

	void LightingPipeline::Destroy()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		for (VkPipeline& pipeline : m_Pipelines)
		{
			if (pipeline != VK_NULL_HANDLE)
			{
				vkDestroyPipeline(device, pipeline, nullptr);
				pipeline = VK_NULL_HANDLE;
			}
		}
		if (m_PipelineLayout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(device, m_PipelineLayout, nullptr);
			m_PipelineLayout = VK_NULL_HANDLE;
		}
		if (m_GiPipelineLayout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(device, m_GiPipelineLayout, nullptr);
			m_GiPipelineLayout = VK_NULL_HANDLE;
		}
		if (m_GiCompositePipelineLayout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(device, m_GiCompositePipelineLayout, nullptr);
			m_GiCompositePipelineLayout = VK_NULL_HANDLE;
		}
		if (m_SceneSetLayout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(device, m_SceneSetLayout, nullptr);
			m_SceneSetLayout = VK_NULL_HANDLE;
		}
		if (m_MaterialSetLayout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(device, m_MaterialSetLayout, nullptr);
			m_MaterialSetLayout = VK_NULL_HANDLE;
		}
		if (m_SkinningSetLayout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(device, m_SkinningSetLayout, nullptr);
			m_SkinningSetLayout = VK_NULL_HANDLE;
		}
		if (m_GiSetLayout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(device, m_GiSetLayout, nullptr);
			m_GiSetLayout = VK_NULL_HANDLE;
		}
		if (m_GiCompositeSetLayout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(device, m_GiCompositeSetLayout, nullptr);
			m_GiCompositeSetLayout = VK_NULL_HANDLE;
		}
		if (m_RenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_RenderPass, nullptr);
			m_RenderPass = VK_NULL_HANDLE;
		}
		if (m_TransparentRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_TransparentRenderPass, nullptr);
			m_TransparentRenderPass = VK_NULL_HANDLE;
		}
		if (m_ShadowRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_ShadowRenderPass, nullptr);
			m_ShadowRenderPass = VK_NULL_HANDLE;
		}
		if (m_DepthPrepassRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_DepthPrepassRenderPass, nullptr);
			m_DepthPrepassRenderPass = VK_NULL_HANDLE;
		}
		if (m_SsaoRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_SsaoRenderPass, nullptr);
			m_SsaoRenderPass = VK_NULL_HANDLE;
		}
		if (m_GiRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_GiRenderPass, nullptr);
			m_GiRenderPass = VK_NULL_HANDLE;
		}
		if (m_GiRawRenderPass != VK_NULL_HANDLE)
		{
			vkDestroyRenderPass(device, m_GiRawRenderPass, nullptr);
			m_GiRawRenderPass = VK_NULL_HANDLE;
		}
		for (VkPipeline& pipeline : m_ShadowPipelines)
		{
			if (pipeline != VK_NULL_HANDLE)
			{
				vkDestroyPipeline(device, pipeline, nullptr);
				pipeline = VK_NULL_HANDLE;
			}
		}
		for (VkPipeline& pipeline : m_DepthPrepassPipelines)
		{
			if (pipeline != VK_NULL_HANDLE)
			{
				vkDestroyPipeline(device, pipeline, nullptr);
				pipeline = VK_NULL_HANDLE;
			}
		}
		if (m_SkyPipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_SkyPipeline, nullptr);
			m_SkyPipeline = VK_NULL_HANDLE;
		}
		if (m_SsaoPipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_SsaoPipeline, nullptr);
			m_SsaoPipeline = VK_NULL_HANDLE;
		}
		if (m_GiPipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_GiPipeline, nullptr);
			m_GiPipeline = VK_NULL_HANDLE;
		}
		if (m_GiCompositePipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_GiCompositePipeline, nullptr);
			m_GiCompositePipeline = VK_NULL_HANDLE;
		}
	}

	VkPipeline LightingPipeline::PipelineGet(LightingMethod method) const
	{
		return PipelineGet(method, Pass::Opaque, CullMode::Back);
	}

	VkPipeline LightingPipeline::PipelineGet(LightingMethod method, Pass pass, CullMode cullMode) const
	{
		if (static_cast<uint32_t>(method) >= static_cast<uint32_t>(LightingMethod::Count) ||
			static_cast<uint8_t>(pass) > static_cast<uint8_t>(Pass::Blend) ||
			static_cast<uint8_t>(cullMode) > static_cast<uint8_t>(CullMode::None))
			return VK_NULL_HANDLE;

		const std::size_t index = VariantIndex(method, pass, cullMode);
		return index < m_Pipelines.size() ? m_Pipelines[index] : VK_NULL_HANDLE;
	}

	VkPipeline LightingPipeline::ShadowPipelineGet(CullMode cullMode) const
	{
		const std::size_t index = static_cast<std::size_t>(cullMode);
		return index < m_ShadowPipelines.size() ? m_ShadowPipelines[index] : VK_NULL_HANDLE;
	}

	VkPipeline LightingPipeline::DepthPrepassPipelineGet(CullMode cullMode) const
	{
		const std::size_t index = static_cast<std::size_t>(cullMode);
		return index < m_DepthPrepassPipelines.size() ? m_DepthPrepassPipelines[index] : VK_NULL_HANDLE;
	}

	bool LightingPipeline::CreateRenderPass(VkRenderPass& renderPass, bool loadExisting, VkImageLayout colorFinalLayout)
	{
		// The opaque pass writes the shaded color plus a compact G-buffer used by the
		// screen-space GI pass (normal+roughness, albedo+metallic, occlusion+flags).
		// The transparent pass renders directly onto the color attachment only.
		const uint32_t colorAttachmentCount = loadExisting ? 1u : 4u;
		const uint32_t depthAttachmentIndex = colorAttachmentCount;
		VkAttachmentDescription attachments[5]{};
		attachments[0].format = m_ColorFormat;
		attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[0].loadOp = loadExisting ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
		attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		attachments[0].finalLayout = colorFinalLayout;
		if (!loadExisting)
		{
			const VkFormat gbufferFormats[3] = { m_GbNormalFormat, m_GbAlbedoFormat, m_GbOcclusionFormat };
			for (uint32_t i = 0; i < 3; ++i)
			{
				attachments[1 + i].format = gbufferFormats[i];
				attachments[1 + i].samples = VK_SAMPLE_COUNT_1_BIT;
				attachments[1 + i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				attachments[1 + i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				attachments[1 + i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				attachments[1 + i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				attachments[1 + i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				attachments[1 + i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			}
		}

		VkAttachmentDescription& depthAttachment = attachments[depthAttachmentIndex];
		depthAttachment.format = m_DepthFormat;
		depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		// Depth is cleared by the depth prepass each frame; color passes load it.
		depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		depthAttachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorReferences[4]{};
		for (uint32_t i = 0; i < colorAttachmentCount; ++i)
			colorReferences[i] = { i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depthReference{ depthAttachmentIndex, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = colorAttachmentCount;
		subpass.pColorAttachments = colorReferences;
		subpass.pDepthStencilAttachment = &depthReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
		dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
		uint32_t dependencyCount = 1;
		if (!loadExisting)
		{
			// G-buffer contents are sampled by the screen-space GI pass after this pass.
			dependencies[1].srcSubpass = 0;
			dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
			dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			dependencyCount = 2;
		}

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = depthAttachmentIndex + 1;
		renderPassInfo.pAttachments = attachments;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = dependencyCount;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &renderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			renderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateDescriptorLayouts()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();

		VkDescriptorSetLayoutBinding sceneBindings[9]{};
		for (uint32_t binding = 0; binding < 9; ++binding)
		{
			sceneBindings[binding].binding = binding;
			sceneBindings[binding].descriptorType = binding == 0
				? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
				: VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			sceneBindings[binding].descriptorCount = 1;
			sceneBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		}

		VkDescriptorSetLayoutCreateInfo sceneLayoutInfo{};
		sceneLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		sceneLayoutInfo.bindingCount = 9;
		sceneLayoutInfo.pBindings = sceneBindings;
		VkResult result = vkCreateDescriptorSetLayout(device, &sceneLayoutInfo, nullptr, &m_SceneSetLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: scene descriptor layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		VkDescriptorSetLayoutBinding materialBindings[MaterialBindingCount]{};
		for (uint32_t binding = 0; binding < MaterialBindingCount; ++binding)
		{
			materialBindings[binding].binding = binding;
			materialBindings[binding].descriptorCount = 1;
			materialBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
			materialBindings[binding].descriptorType = binding == 3
				? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
				: VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		}

		VkDescriptorSetLayoutCreateInfo materialLayoutInfo{};
		materialLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		materialLayoutInfo.bindingCount = MaterialBindingCount;
		materialLayoutInfo.pBindings = materialBindings;
		result = vkCreateDescriptorSetLayout(device, &materialLayoutInfo, nullptr, &m_MaterialSetLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: material descriptor layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		VkDescriptorSetLayoutBinding skinningBinding{};
		skinningBinding.binding = 0;
		skinningBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		skinningBinding.descriptorCount = 1;
		skinningBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

		VkDescriptorSetLayoutCreateInfo skinningLayoutInfo{};
		skinningLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		skinningLayoutInfo.bindingCount = 1;
		skinningLayoutInfo.pBindings = &skinningBinding;
		result = vkCreateDescriptorSetLayout(device, &skinningLayoutInfo, nullptr, &m_SkinningSetLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: skinning descriptor layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		// Screen-space GI inputs: G-buffer normal/roughness, albedo/metallic,
		// occlusion/flags, main depth and SSAO.
		VkDescriptorSetLayoutBinding giBindings[5]{};
		for (uint32_t binding = 0; binding < 5; ++binding)
		{
			giBindings[binding].binding = binding;
			giBindings[binding].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			giBindings[binding].descriptorCount = 1;
			giBindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		}
		VkDescriptorSetLayoutCreateInfo giLayoutInfo{};
		giLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		giLayoutInfo.bindingCount = 5;
		giLayoutInfo.pBindings = giBindings;
		result = vkCreateDescriptorSetLayout(device, &giLayoutInfo, nullptr, &m_GiSetLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI descriptor layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		VkDescriptorSetLayoutBinding compositeBindings[3]{};
		for (uint32_t i = 0; i < 3; ++i)
		{
			compositeBindings[i].binding = i;
			compositeBindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			compositeBindings[i].descriptorCount = 1;
			compositeBindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		}
		VkDescriptorSetLayoutCreateInfo compositeLayoutInfo{};
		compositeLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		compositeLayoutInfo.bindingCount = 3;
		compositeLayoutInfo.pBindings = compositeBindings;
		result = vkCreateDescriptorSetLayout(device, &compositeLayoutInfo, nullptr, &m_GiCompositeSetLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI composite descriptor layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		const VkDescriptorSetLayout setLayouts[3] = { m_SceneSetLayout, m_MaterialSetLayout, m_SkinningSetLayout };
		VkPushConstantRange pushConstantRange{};
		pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
		pushConstantRange.offset = 0;
		pushConstantRange.size = sizeof(MeshPushConstants);

		VkPipelineLayoutCreateInfo layoutInfo{};
		layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		layoutInfo.setLayoutCount = 3;
		layoutInfo.pSetLayouts = setLayouts;
		layoutInfo.pushConstantRangeCount = 1;
		layoutInfo.pPushConstantRanges = &pushConstantRange;
		result = vkCreatePipelineLayout(device, &layoutInfo, nullptr, &m_PipelineLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: pipeline layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		const VkDescriptorSetLayout giSetLayouts[2] = { m_SceneSetLayout, m_GiSetLayout };
		VkPipelineLayoutCreateInfo giPipelineLayoutInfo{};
		giPipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		giPipelineLayoutInfo.setLayoutCount = 2;
		giPipelineLayoutInfo.pSetLayouts = giSetLayouts;
		result = vkCreatePipelineLayout(device, &giPipelineLayoutInfo, nullptr, &m_GiPipelineLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI pipeline layout failed: {}", static_cast<int32_t>(result));
			return false;
		}

		VkPipelineLayoutCreateInfo compositePipelineLayoutInfo{};
		compositePipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		compositePipelineLayoutInfo.setLayoutCount = 1;
		compositePipelineLayoutInfo.pSetLayouts = &m_GiCompositeSetLayout;
		result = vkCreatePipelineLayout(device, &compositePipelineLayoutInfo, nullptr, &m_GiCompositePipelineLayout);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI composite pipeline layout failed: {}", static_cast<int32_t>(result));
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateGraphicsPipeline(LightingMethod method, Pass pass, CullMode cullMode,
		VkShaderModule vertexModule, VkShaderModule fragmentModule)
	{
		const bool blend = pass == Pass::Blend;
		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkVertexInputBindingDescription vertexBinding{};
		std::array<VkVertexInputAttributeDescription, 7> vertexAttributes{};
		VkPipelineVertexInputStateCreateInfo vertexInput{};
		VertexInputStateFill(vertexBinding, vertexAttributes, vertexInput);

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
		switch (cullMode)
		{
		case CullMode::Front: rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT; break;
		case CullMode::None: rasterizer.cullMode = VK_CULL_MODE_NONE; break;
		default: rasterizer.cullMode = VK_CULL_MODE_BACK_BIT; break;
		}
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_TRUE;
		depthStencil.depthWriteEnable = blend ? VK_FALSE : VK_TRUE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		depthStencil.stencilTestEnable = VK_FALSE;

		// Opaque pipelines write shaded color + 3 G-buffer targets; transparent
		// pipelines write the color attachment only.
		const uint32_t colorAttachmentCount = pass == Pass::Opaque ? 4u : 1u;
		VkPipelineColorBlendAttachmentState colorBlendAttachments[4]{};
		for (uint32_t i = 0; i < colorAttachmentCount; ++i)
		{
			colorBlendAttachments[i].colorWriteMask = 0xF;
			colorBlendAttachments[i].blendEnable = blend ? VK_TRUE : VK_FALSE;
			colorBlendAttachments[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			colorBlendAttachments[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			colorBlendAttachments[i].colorBlendOp = VK_BLEND_OP_ADD;
			colorBlendAttachments[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			colorBlendAttachments[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			colorBlendAttachments[i].alphaBlendOp = VK_BLEND_OP_ADD;
		}
		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = colorAttachmentCount;
		colorBlending.pAttachments = colorBlendAttachments;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_PipelineLayout;
		pipelineInfo.renderPass = pass == Pass::Opaque ? m_RenderPass : m_TransparentRenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(m_Renderer.LogicalDeviceGet(), VK_NULL_HANDLE, 1,
			&pipelineInfo, nullptr, &pipeline);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: {} {} vkCreateGraphicsPipelines failed: {}",
				LightingMethodName(method), PassName(pass), static_cast<int32_t>(result));
			return false;
		}

		m_Pipelines[VariantIndex(method, pass, cullMode)] = pipeline;
		return true;
	}

	bool LightingPipeline::CreateShadowRenderPass()
	{
		VkAttachmentDescription depthAttachment{};
		depthAttachment.format = m_ShadowFormat;
		depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		depthAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkAttachmentReference depthReference{ 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 0;
		subpass.pDepthStencilAttachment = &depthReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
		dependencies[1].srcSubpass = 0;
		dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &depthAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 2;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &m_ShadowRenderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: shadow vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			m_ShadowRenderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateDepthOnlyPipelines(VkShaderModule vertexModule, VkRenderPass renderPass,
		std::array<VkPipeline, 3>& pipelines, const char* label)
	{
		const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("ShadowFragment.spv"));
		if (fragmentCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing ShadowFragment.spv");
			return false;
		}
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (fragmentModule == VK_NULL_HANDLE)
			return false;

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkVertexInputBindingDescription vertexBinding{};
		std::array<VkVertexInputAttributeDescription, 7> vertexAttributes{};
		VkPipelineVertexInputStateCreateInfo vertexInput{};
		VertexInputStateFill(vertexBinding, vertexAttributes, vertexInput);

		VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		VkPipelineViewportStateCreateInfo viewportState{};
		viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewportState.viewportCount = 1;
		viewportState.scissorCount = 1;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_TRUE;
		depthStencil.depthWriteEnable = VK_TRUE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		depthStencil.stencilTestEnable = VK_FALSE;

		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = 0;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		bool anyCreated = false;
		for (uint32_t cull = 0; cull < 3; ++cull)
		{
			const CullMode cullMode = static_cast<CullMode>(cull);

			VkPipelineRasterizationStateCreateInfo rasterizer{};
			rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
			rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
			switch (cullMode)
			{
			case CullMode::Front: rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT; break;
			case CullMode::None: rasterizer.cullMode = VK_CULL_MODE_NONE; break;
			default: rasterizer.cullMode = VK_CULL_MODE_BACK_BIT; break;
			}
			rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
			rasterizer.lineWidth = 1.0f;

			VkGraphicsPipelineCreateInfo pipelineInfo{};
			pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
			pipelineInfo.stageCount = 2;
			pipelineInfo.pStages = shaderStages;
			pipelineInfo.pVertexInputState = &vertexInput;
			pipelineInfo.pInputAssemblyState = &inputAssembly;
			pipelineInfo.pViewportState = &viewportState;
			pipelineInfo.pRasterizationState = &rasterizer;
			pipelineInfo.pMultisampleState = &multisampling;
			pipelineInfo.pDepthStencilState = &depthStencil;
			pipelineInfo.pColorBlendState = &colorBlending;
			pipelineInfo.pDynamicState = &dynamicState;
			pipelineInfo.layout = m_PipelineLayout;
			pipelineInfo.renderPass = renderPass;
			pipelineInfo.subpass = 0;
			pipelineInfo.basePipelineIndex = -1;

			VkPipeline pipeline = VK_NULL_HANDLE;
			const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
			if (result != VK_SUCCESS)
			{
				RUNE_ERROR("Lighting pipeline: {} {} vkCreateGraphicsPipelines failed: {}",
					label, CullModeName(cullMode), static_cast<int32_t>(result));
				continue;
			}
			pipelines[cull] = pipeline;
			anyCreated = true;
		}

		vkDestroyShaderModule(device, fragmentModule, nullptr);
		return anyCreated;
	}

	bool LightingPipeline::CreateSkyPipeline()
	{
		const std::vector<uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("SkyVertex.spv"));
		const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("SkyFragment.spv"));
		if (vertexCode.empty() || fragmentCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing SkyVertex.spv or SkyFragment.spv");
			return false;
		}
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (vertexModule == VK_NULL_HANDLE || fragmentModule == VK_NULL_HANDLE)
		{
			if (vertexModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, vertexModule, nullptr);
			if (fragmentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, fragmentModule, nullptr);
			return false;
		}

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_FALSE;
		depthStencil.depthWriteEnable = VK_FALSE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthStencil.stencilTestEnable = VK_FALSE;

		VkPipelineColorBlendAttachmentState colorBlendAttachments[4]{};
		for (VkPipelineColorBlendAttachmentState& attachment : colorBlendAttachments)
		{
			attachment.colorWriteMask = 0xF;
			attachment.blendEnable = VK_FALSE;
		}
		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = 4;
		colorBlending.pAttachments = colorBlendAttachments;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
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
		pipelineInfo.basePipelineIndex = -1;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
		vkDestroyShaderModule(device, vertexModule, nullptr);
		vkDestroyShaderModule(device, fragmentModule, nullptr);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: sky vkCreateGraphicsPipelines failed: {}", static_cast<int32_t>(result));
			return false;
		}
		m_SkyPipeline = pipeline;
		return true;
	}

	bool LightingPipeline::CreateDepthPrepassRenderPass()
	{
		VkAttachmentDescription depthAttachment{};
		depthAttachment.format = m_DepthFormat;
		depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

		VkAttachmentReference depthReference{ 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 0;
		subpass.pDepthStencilAttachment = &depthReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependencies[1].srcSubpass = 0;
		dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &depthAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 2;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &m_DepthPrepassRenderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: depth prepass vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			m_DepthPrepassRenderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateSsaoRenderPass()
	{
		VkAttachmentDescription colorAttachment{};
		colorAttachment.format = m_AoFormat;
		colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkAttachmentReference colorReference{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].srcSubpass = 0;
		dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &colorAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 2;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &m_SsaoRenderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: SSAO vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			m_SsaoRenderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateSsaoPipeline()
	{
		const std::vector<uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("SkyVertex.spv"));
		const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("SsaoFragment.spv"));
		if (vertexCode.empty() || fragmentCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing SkyVertex.spv or SsaoFragment.spv");
			return false;
		}
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (vertexModule == VK_NULL_HANDLE || fragmentModule == VK_NULL_HANDLE)
		{
			if (vertexModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, vertexModule, nullptr);
			if (fragmentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, fragmentModule, nullptr);
			return false;
		}

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_FALSE;
		depthStencil.depthWriteEnable = VK_FALSE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthStencil.stencilTestEnable = VK_FALSE;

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

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_PipelineLayout;
		pipelineInfo.renderPass = m_SsaoRenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
		vkDestroyShaderModule(device, vertexModule, nullptr);
		vkDestroyShaderModule(device, fragmentModule, nullptr);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: SSAO vkCreateGraphicsPipelines failed: {}", static_cast<int32_t>(result));
			return false;
		}
		m_SsaoPipeline = pipeline;
		return true;
	}

	bool LightingPipeline::CreateGiRenderPass()
	{
		VkAttachmentDescription colorAttachment{};
		colorAttachment.format = m_ColorFormat;
		colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		colorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colorAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorReference{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].srcSubpass = 0;
		dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[1].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &colorAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 2;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &m_GiRenderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			m_GiRenderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateGiPipeline()
	{
		const std::vector<uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("SkyVertex.spv"));
		const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("GiFragment.spv"));
		if (vertexCode.empty() || fragmentCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing SkyVertex.spv or GiFragment.spv");
			return false;
		}
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (vertexModule == VK_NULL_HANDLE || fragmentModule == VK_NULL_HANDLE)
		{
			if (vertexModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, vertexModule, nullptr);
			if (fragmentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, fragmentModule, nullptr);
			return false;
		}

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_FALSE;
		depthStencil.depthWriteEnable = VK_FALSE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthStencil.stencilTestEnable = VK_FALSE;

		// Raw pass: writes the unblended GI delta into a half-float target that the
		// composite pass blurs before adding it onto the color target.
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

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_GiPipelineLayout;
		pipelineInfo.renderPass = m_GiRawRenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
		vkDestroyShaderModule(device, vertexModule, nullptr);
		vkDestroyShaderModule(device, fragmentModule, nullptr);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI vkCreateGraphicsPipelines failed: {}", static_cast<int32_t>(result));
			return false;
		}
		m_GiPipeline = pipeline;
		return true;
	}

	bool LightingPipeline::CreateGiRawRenderPass()
	{
		VkAttachmentDescription colorAttachment{};
		colorAttachment.format = m_GiRawFormat;
		colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkAttachmentReference colorReference{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorReference;

		VkSubpassDependency dependencies[2]{};
		dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[0].dstSubpass = 0;
		dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[0].srcAccessMask = 0;
		dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].srcSubpass = 0;
		dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		renderPassInfo.attachmentCount = 1;
		renderPassInfo.pAttachments = &colorAttachment;
		renderPassInfo.subpassCount = 1;
		renderPassInfo.pSubpasses = &subpass;
		renderPassInfo.dependencyCount = 2;
		renderPassInfo.pDependencies = dependencies;

		const VkResult result = vkCreateRenderPass(m_Renderer.LogicalDeviceGet(), &renderPassInfo, nullptr, &m_GiRawRenderPass);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI raw vkCreateRenderPass failed: {}", static_cast<int32_t>(result));
			m_GiRawRenderPass = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool LightingPipeline::CreateGiCompositePipeline()
	{
		const std::vector<uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("SkyVertex.spv"));
		const std::vector<uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("GiCompositeFragment.spv"));
		if (vertexCode.empty() || fragmentCode.empty())
		{
			RUNE_ERROR("Lighting pipeline: missing SkyVertex.spv or GiCompositeFragment.spv");
			return false;
		}
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (vertexModule == VK_NULL_HANDLE || fragmentModule == VK_NULL_HANDLE)
		{
			if (vertexModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, vertexModule, nullptr);
			if (fragmentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, fragmentModule, nullptr);
			return false;
		}

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_FALSE;
		depthStencil.depthWriteEnable = VK_FALSE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthStencil.stencilTestEnable = VK_FALSE;

		// Additive delta on top of the forward-shaded opaque color.
		VkPipelineColorBlendAttachmentState colorBlendAttachment{};
		colorBlendAttachment.colorWriteMask = 0xF;
		colorBlendAttachment.blendEnable = VK_TRUE;
		colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
		colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
		colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
		colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = 1;
		colorBlending.pAttachments = &colorBlendAttachment;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_GiCompositePipelineLayout;
		pipelineInfo.renderPass = m_GiRenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
		vkDestroyShaderModule(device, vertexModule, nullptr);
		vkDestroyShaderModule(device, fragmentModule, nullptr);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Lighting pipeline: GI composite vkCreateGraphicsPipelines failed: {}", static_cast<int32_t>(result));
			return false;
		}
		m_GiCompositePipeline = pipeline;
		return true;
	}
}
