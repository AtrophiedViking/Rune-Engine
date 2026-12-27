#include "ViewportRenderer.h"
#include "ViewportResources.h"
#include "PipelineManager.h"
#include "ColliderRenderer.h"
#include "Resources/SwapchainResources.h"
#include "../VulkanRenderer.h"
#include "Assets/AssetRegistry.h"
#include "Animation/AnimationSampler.h"
#include "ECS/Components.h"
#include "ECS/TransformUtils.h"
#include "ECS/Resource/Scene.h"
#include "log/log.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <limits>

namespace Rune
{
	namespace
	{
		ViewportCamera CameraFrameGet(const Scene& scene, float aspectRatio)
		{
			const Registry& registry = scene.RegistryGet();
			EntityId cameraEntity = InvalidEntityId;
			const CameraComponent* cameraComponent = nullptr;
			registry.EachEntity([&](EntityId entity) {
				const auto* camera = registry.TryGet<CameraComponent>(entity);
				if (!camera)
					return;
				if (!cameraComponent || (!cameraComponent->Primary && camera->Primary))
				{
					cameraComponent = camera;
					cameraEntity = entity;
				}
			});

			float fieldOfView = 60.0f;
			float nearClip = 0.1f;
			float farClip = 1000.0f;
			glm::mat4 cameraWorld(1.0f);
			if (cameraComponent && cameraEntity != InvalidEntityId)
			{
				fieldOfView = cameraComponent->FieldOfView;
				nearClip = cameraComponent->NearClip;
				farClip = cameraComponent->FarClip;
				cameraWorld = EntityWorldTransformGet(scene, cameraEntity);
			}
			else
			{
				cameraWorld = glm::translate(cameraWorld, glm::vec3(0.0f, 2.0f, 5.0f));
				cameraWorld = glm::rotate(cameraWorld, glm::radians(-15.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			}

			const glm::vec3 position = glm::vec3(cameraWorld[3]);
			const glm::vec3 forward = glm::normalize(glm::vec3(cameraWorld * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
			const glm::vec3 up = glm::normalize(glm::vec3(cameraWorld * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)));
			const glm::mat4 view = glm::lookAtRH(position, position + forward, up);
			glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(fieldOfView), aspectRatio, nearClip, farClip);
			projection[1][1] *= -1.0f; // Convert to Vulkan's clip-space Y direction
			const glm::mat4 gizmoProjection = glm::perspectiveRH_NO(glm::radians(fieldOfView), aspectRatio, nearClip, farClip);
			return { view, projection, gizmoProjection, projection * view, position };
		}

		const MaterialAsset& DefaultMaterialGet()
		{
			static const MaterialAsset material;
			return material;
		}

		const MaterialAsset* MaterialOverrideFind(const MeshComponent& mesh, AssetId materialId)
		{
			for (const MaterialOverride& item : mesh.MaterialOverrides)
			{
				if (item.Material == materialId)
					return &item.Value;
			}
			return nullptr;
		}

		enum class DrawClass : std::uint8_t
		{
			Opaque,
			Solid,
			Blend,
		};

		// Alpha-blended materials composite back-to-front without depth writes. Transmissive
		// Disney BSDF materials emit alpha 1, write depth and refract the scene color snapshot,
		// so both kinds are ordered back-to-front together and the snapshot is refreshed after
		// every deeper transparent layer. Transmission is only evaluated by FullBSDF.
		DrawClass DrawClassGet(const MaterialAsset& material, LightingMethod method)
		{
			if (material.alphaMode == MaterialAlphaMode::Blend)
				return DrawClass::Blend;
			if (!material.unlit && method == LightingMethod::FullBSDF && material.transmissionFactor > 0.0f)
				return DrawClass::Solid;
			return DrawClass::Opaque;
		}

		struct MeshDrawItem
		{
			EntityId Entity = InvalidEntityId;
			AssetId MaterialId = INVALID_ASSET_ID;
			const MaterialAsset* MaterialOverride = nullptr;
			const MaterialAsset* Material = nullptr;
			const MeshAsset* Mesh = nullptr;
			VkDescriptorSet SkinSet = VK_NULL_HANDLE;
			glm::mat4 Model{ 1.0f };
			DrawClass Class = DrawClass::Opaque;
			float SortDepth = 0.0f;
			uint32_t FirstIndex = 0;
			uint32_t IndexCount = 0;
			bool HasWorldBounds = false;
			glm::vec3 WorldBoundsMin{ 0.0f };
			glm::vec3 WorldBoundsMax{ 0.0f };
		};

		// Transform an object-space AABB through modelMatrix and return the enclosing world AABB.
		void WorldBoundsTransform(const glm::mat4& model, const glm::vec3& localMin, const glm::vec3& localMax,
			glm::vec3& worldMin, glm::vec3& worldMax)
		{
			worldMin = glm::vec3(std::numeric_limits<float>::max());
			worldMax = glm::vec3(std::numeric_limits<float>::lowest());
			for (int corner = 0; corner < 8; ++corner)
			{
				const glm::vec3 local(
					(corner & 1) ? localMax.x : localMin.x,
					(corner & 2) ? localMax.y : localMin.y,
					(corner & 4) ? localMax.z : localMin.z);
				const glm::vec3 world = glm::vec3(model * glm::vec4(local, 1.0f));
				worldMin = glm::min(worldMin, world);
				worldMax = glm::max(worldMax, world);
			}
		}

		// Fit an orthographic shadow frustum around the caster bounds from the first
		// directional light (the same light index shaders shadow).
		ShadowFrameData ShadowFrameCompute(const Registry& registry, const glm::vec3& boundsMin,
			const glm::vec3& boundsMax, std::uint32_t shadowExtent)
		{
			ShadowFrameData frame{};
			const LightComponent* light = nullptr;
			registry.EachEntity([&](EntityId entity) {
				if (light)
					return;
				if (const auto* component = registry.TryGet<LightComponent>(entity))
					light = component;
			});
			if (!light)
				return frame;

			glm::vec3 direction = light->Direction;
			const float length = glm::length(direction);
			direction = length > 0.000001f ? direction / length : glm::vec3(0.0f, -1.0f, 0.0f);
			const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
			const float radius = glm::length(boundsMax - boundsMin) * 0.5f;
			if (radius <= 0.0001f)
				return frame;

			const glm::vec3 toLight = -direction;
			const glm::vec3 eye = center + toLight * (radius * 1.5f + 0.5f);
			const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::mat4 lightView = glm::lookAtRH(eye, center, up);

			glm::vec3 lightMin(std::numeric_limits<float>::max());
			glm::vec3 lightMax(std::numeric_limits<float>::lowest());
			for (int corner = 0; corner < 8; ++corner)
			{
				const glm::vec3 cornerPoint(
					(corner & 1) ? boundsMax.x : boundsMin.x,
					(corner & 2) ? boundsMax.y : boundsMin.y,
					(corner & 4) ? boundsMax.z : boundsMin.z);
				const glm::vec3 lightSpace = glm::vec3(lightView * glm::vec4(cornerPoint, 1.0f));
				lightMin = glm::min(lightMin, lightSpace);
				lightMax = glm::max(lightMax, lightSpace);
			}

			const float pad = radius * 0.05f + 0.05f;
			const float nearPlane = (std::max)(-lightMax.z - pad, 0.01f);
			const float farPlane = -lightMin.z + pad;
			const glm::mat4 lightProjection = glm::orthoRH_ZO(
				lightMin.x - pad, lightMax.x + pad,
				lightMin.y - pad, lightMax.y + pad,
				nearPlane, farPlane);

			frame.ViewProjection = lightProjection * lightView;
			frame.Enabled = true;
			frame.TexelSize = 1.0f / static_cast<float>(shadowExtent);
			frame.DepthBias = 0.0008f;
			frame.NormalBias = radius * 0.003f + 0.002f;
			return frame;
		}
	}

	ViewportRenderer::ViewportRenderer(Renderer& renderer)
		: m_Renderer(renderer)
		, m_ColliderRenderer(std::make_unique<ColliderRenderer>(renderer))
		, m_Resources(std::make_unique<ViewportResources>(renderer))
	{
	}

	ViewportRenderer::~ViewportRenderer()
	{
		if (m_ColliderRenderer)
			m_ColliderRenderer->Destroy();
		if (m_Resources)
			m_Resources->Destroy();
		DestroyResources();
	}

	ViewportCamera ViewportRenderer::SceneCameraGet(const Scene& scene, float aspectRatio) const
	{
		return CameraFrameGet(scene, aspectRatio);
	}

	bool ViewportRenderer::Resize(std::uint32_t width, std::uint32_t height)
	{
		if (width == 0 || height == 0)
			return false;
		if (m_Extent.width == width && m_Extent.height == height && m_Framebuffer != VK_NULL_HANDLE)
			return false;

		auto* pipelineManager = m_Renderer.PipelineManagerGet();
		auto* lighting = pipelineManager ? pipelineManager->LightingPipelineGet() : nullptr;
		if (!lighting || !lighting->IsValid())
			return false;

		VkDevice device = m_Renderer.LogicalDeviceGet();
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		vkDeviceWaitIdle(device);
		DestroyResources();

		m_RenderPass = lighting->RenderPassGet();
		m_TransparentRenderPass = lighting->TransparentRenderPassGet();
		m_ShadowRenderPass = lighting->ShadowRenderPassGet();
		m_DepthPrepassRenderPass = lighting->DepthPrepassRenderPassGet();
		m_SsaoRenderPass = lighting->SsaoRenderPassGet();
		m_GiRenderPass = lighting->GiRenderPassGet();
		m_GiRawRenderPass = lighting->GiRawRenderPassGet();
		m_DepthFormat = lighting->DepthFormatGet();
		m_ShadowFormat = lighting->ShadowDepthFormatGet();
		m_AoFormat = lighting->AoFormatGet();
		m_GiRawFormat = lighting->GiRawFormatGet();
		m_GbNormalFormat = lighting->GbNormalFormatGet();
		m_GbAlbedoFormat = lighting->GbAlbedoFormatGet();
		m_GbOcclusionFormat = lighting->GbOcclusionFormatGet();
		m_ColorFormat = SwapchainResources::ColorFormat;
		m_Extent = { width, height };

		if (!m_Resources->Ensure(*lighting))
			return false;

		VmaAllocationCreateInfo allocationCreateInfo{};
		allocationCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

		auto createImage = [&](VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
			VkImage& image, VmaAllocation& allocation, VkImageView& view) {
			VkImageCreateInfo imageInfo{};
			imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			imageInfo.imageType = VK_IMAGE_TYPE_2D;
			imageInfo.format = format;
			imageInfo.extent = { width, height, 1 };
			imageInfo.mipLevels = 1;
			imageInfo.arrayLayers = 1;
			imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
			imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			imageInfo.usage = usage;
			imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			CheckVulkan(vmaCreateImage(allocator, &imageInfo, &allocationCreateInfo, &image, &allocation, nullptr),
				"Create viewport image");

			VkImageViewCreateInfo viewInfo{};
			viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			viewInfo.image = image;
			viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			viewInfo.format = format;
			viewInfo.subresourceRange = { aspect, 0, 1, 0, 1 };
			CheckVulkan(vkCreateImageView(device, &viewInfo, nullptr, &view), "Create viewport image view");
		};

		createImage(m_ColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_ColorImage, m_ColorAllocation, m_ColorView);
		createImage(m_ColorFormat, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_SceneColorCopyImage, m_SceneColorCopyAllocation, m_SceneColorCopyView);
		createImage(m_DepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, m_DepthImage, m_DepthAllocation, m_DepthView);
		createImage(m_GbNormalFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_GbNormalImage, m_GbNormalAllocation, m_GbNormalView);
		createImage(m_GbAlbedoFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_GbAlbedoImage, m_GbAlbedoAllocation, m_GbAlbedoView);
		createImage(m_GbOcclusionFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_GbOcclusionImage, m_GbOcclusionAllocation, m_GbOcclusionView);
		createImage(m_GiRawFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, m_GiImage, m_GiAllocation, m_GiView);

		VkSamplerCreateInfo samplerInfo{};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.minLod = 0.0f;
		samplerInfo.maxLod = 0.0f;
		CheckVulkan(vkCreateSampler(device, &samplerInfo, nullptr, &m_SceneColorSampler), "Create viewport scene color sampler");

		VkSamplerCreateInfo giSamplerInfo{};
		giSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		giSamplerInfo.magFilter = VK_FILTER_NEAREST;
		giSamplerInfo.minFilter = VK_FILTER_NEAREST;
		giSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		giSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		giSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		giSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		giSamplerInfo.minLod = 0.0f;
		giSamplerInfo.maxLod = 0.0f;
		CheckVulkan(vkCreateSampler(device, &giSamplerInfo, nullptr, &m_GiSampler), "Create viewport GI sampler");

		VkSamplerCreateInfo giOutputSamplerInfo = samplerInfo;
		CheckVulkan(vkCreateSampler(device, &giOutputSamplerInfo, nullptr, &m_GiOutputSampler),
			"Create viewport GI output sampler");

		auto createFramebufferFor = [&](VkRenderPass renderPass, const VkImageView* framebufferAttachments,
			std::uint32_t attachmentCount, VkFramebuffer& framebuffer) {
			VkFramebufferCreateInfo framebufferInfo{};
			framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			framebufferInfo.renderPass = renderPass;
			framebufferInfo.attachmentCount = attachmentCount;
			framebufferInfo.pAttachments = framebufferAttachments;
			framebufferInfo.width = width;
			framebufferInfo.height = height;
			framebufferInfo.layers = 1;
			CheckVulkan(vkCreateFramebuffer(device, &framebufferInfo, nullptr, &framebuffer), "Create viewport framebuffer");
		};
		const VkImageView opaqueAttachments[] = { m_ColorView, m_GbNormalView, m_GbAlbedoView, m_GbOcclusionView, m_DepthView };
		createFramebufferFor(m_RenderPass, opaqueAttachments, 5, m_Framebuffer);
		const VkImageView transparentAttachments[] = { m_ColorView, m_DepthView };
		createFramebufferFor(m_TransparentRenderPass, transparentAttachments, 2, m_TransparentFramebuffer);
		createFramebufferFor(m_GiRenderPass, &m_ColorView, 1, m_GiFramebuffer);
		createFramebufferFor(m_GiRawRenderPass, &m_GiView, 1, m_GiRawFramebuffer);

		// Directional shadow map (depth-only, sampled by lit shaders).
		{
			VkImageCreateInfo shadowInfo{};
			shadowInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			shadowInfo.imageType = VK_IMAGE_TYPE_2D;
			shadowInfo.format = m_ShadowFormat;
			shadowInfo.extent = { ShadowMapExtent, ShadowMapExtent, 1 };
			shadowInfo.mipLevels = 1;
			shadowInfo.arrayLayers = 1;
			shadowInfo.samples = VK_SAMPLE_COUNT_1_BIT;
			shadowInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			shadowInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
			shadowInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			shadowInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			CheckVulkan(vmaCreateImage(allocator, &shadowInfo, &allocationCreateInfo,
				&m_ShadowImage, &m_ShadowAllocation, nullptr), "Create viewport shadow image");

			VkImageViewCreateInfo shadowViewInfo{};
			shadowViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			shadowViewInfo.image = m_ShadowImage;
			shadowViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			shadowViewInfo.format = m_ShadowFormat;
			shadowViewInfo.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
			CheckVulkan(vkCreateImageView(device, &shadowViewInfo, nullptr, &m_ShadowView),
				"Create viewport shadow image view");

			VkSamplerCreateInfo shadowSamplerInfo{};
			shadowSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			shadowSamplerInfo.magFilter = VK_FILTER_NEAREST;
			shadowSamplerInfo.minFilter = VK_FILTER_NEAREST;
			shadowSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			shadowSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			shadowSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			shadowSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			shadowSamplerInfo.minLod = 0.0f;
			shadowSamplerInfo.maxLod = 0.0f;
			CheckVulkan(vkCreateSampler(device, &shadowSamplerInfo, nullptr, &m_ShadowSampler),
				"Create viewport shadow sampler");

			VkFramebufferCreateInfo shadowFramebufferInfo{};
			shadowFramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			shadowFramebufferInfo.renderPass = m_ShadowRenderPass;
			shadowFramebufferInfo.attachmentCount = 1;
			shadowFramebufferInfo.pAttachments = &m_ShadowView;
			shadowFramebufferInfo.width = ShadowMapExtent;
			shadowFramebufferInfo.height = ShadowMapExtent;
			shadowFramebufferInfo.layers = 1;
			CheckVulkan(vkCreateFramebuffer(device, &shadowFramebufferInfo, nullptr, &m_ShadowFramebuffer),
				"Create viewport shadow framebuffer");
			m_Resources->ShadowMapViewSet(m_ShadowView, m_ShadowSampler);
		}

		// Depth prepass framebuffer (depth attachment only) and a depth-only view for SSAO sampling.
		{
			VkFramebufferCreateInfo prepassFramebufferInfo{};
			prepassFramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			prepassFramebufferInfo.renderPass = m_DepthPrepassRenderPass;
			prepassFramebufferInfo.attachmentCount = 1;
			prepassFramebufferInfo.pAttachments = &m_DepthView;
			prepassFramebufferInfo.width = width;
			prepassFramebufferInfo.height = height;
			prepassFramebufferInfo.layers = 1;
			CheckVulkan(vkCreateFramebuffer(device, &prepassFramebufferInfo, nullptr, &m_DepthPrepassFramebuffer),
				"Create viewport depth prepass framebuffer");

			VkImageViewCreateInfo depthViewInfo{};
			depthViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			depthViewInfo.image = m_DepthImage;
			depthViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			depthViewInfo.format = m_DepthFormat;
			depthViewInfo.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
			CheckVulkan(vkCreateImageView(device, &depthViewInfo, nullptr, &m_DepthSampleView),
				"Create viewport depth sample view");

			VkSamplerCreateInfo depthSamplerInfo{};
			depthSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			depthSamplerInfo.magFilter = VK_FILTER_NEAREST;
			depthSamplerInfo.minFilter = VK_FILTER_NEAREST;
			depthSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			depthSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			depthSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			depthSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			depthSamplerInfo.minLod = 0.0f;
			depthSamplerInfo.maxLod = 0.0f;
			CheckVulkan(vkCreateSampler(device, &depthSamplerInfo, nullptr, &m_DepthSampleSampler),
				"Create viewport depth sample sampler");
			m_Resources->DepthTextureViewSet(m_DepthSampleView, m_DepthSampleSampler);
		}

		// Screen-space ambient occlusion target.
		{
			VkImageCreateInfo aoInfo{};
			aoInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			aoInfo.imageType = VK_IMAGE_TYPE_2D;
			aoInfo.format = m_AoFormat;
			aoInfo.extent = { width, height, 1 };
			aoInfo.mipLevels = 1;
			aoInfo.arrayLayers = 1;
			aoInfo.samples = VK_SAMPLE_COUNT_1_BIT;
			aoInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			aoInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
			aoInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			aoInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			CheckVulkan(vmaCreateImage(allocator, &aoInfo, &allocationCreateInfo,
				&m_AoImage, &m_AoAllocation, nullptr), "Create viewport AO image");

			VkImageViewCreateInfo aoViewInfo{};
			aoViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			aoViewInfo.image = m_AoImage;
			aoViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			aoViewInfo.format = m_AoFormat;
			aoViewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			CheckVulkan(vkCreateImageView(device, &aoViewInfo, nullptr, &m_AoView),
				"Create viewport AO view");

			VkSamplerCreateInfo aoSamplerInfo{};
			aoSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			aoSamplerInfo.magFilter = VK_FILTER_NEAREST;
			aoSamplerInfo.minFilter = VK_FILTER_NEAREST;
			aoSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			aoSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			aoSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			aoSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			aoSamplerInfo.minLod = 0.0f;
			aoSamplerInfo.maxLod = 0.0f;
			CheckVulkan(vkCreateSampler(device, &aoSamplerInfo, nullptr, &m_AoSampler),
				"Create viewport AO sampler");

			VkFramebufferCreateInfo aoFramebufferInfo{};
			aoFramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			aoFramebufferInfo.renderPass = m_SsaoRenderPass;
			aoFramebufferInfo.attachmentCount = 1;
			aoFramebufferInfo.pAttachments = &m_AoView;
			aoFramebufferInfo.width = width;
			aoFramebufferInfo.height = height;
			aoFramebufferInfo.layers = 1;
			CheckVulkan(vkCreateFramebuffer(device, &aoFramebufferInfo, nullptr, &m_SsaoFramebuffer),
				"Create viewport AO framebuffer");
			m_Resources->AoViewSet(m_AoView, m_AoSampler);
		}

		m_Resources->GiTargetsSet(m_GbNormalView, m_GbAlbedoView, m_GbOcclusionView,
			m_DepthSampleView, m_AoView, m_GiSampler);
		m_Resources->GiOutputViewSet(m_GiView, m_GiOutputSampler);
		m_Resources->GiCompositeInputsSet(m_GbNormalView, m_DepthSampleView);

		m_Resources->SceneColorViewSet(m_SceneColorCopyView, m_SceneColorSampler);

		TransitionImage(m_ColorImage, VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		TransitionImage(m_SceneColorCopyImage, VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		TransitionImage(m_DepthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

		RUNE_DEBUG("Viewport render target resized to {}x{}", width, height);
		return true;
	}

	void ViewportRenderer::Render(VkCommandBuffer commandBuffer, const Scene& scene,
		const AssetRegistry& assets, const ViewportCamera& camera)
	{
		if (!IsValid() || commandBuffer == VK_NULL_HANDLE)
			return;

		auto* pipelineManager = m_Renderer.PipelineManagerGet();
		auto* lighting = pipelineManager ? pipelineManager->LightingPipelineGet() : nullptr;
		if (!lighting || !lighting->IsValid())
			return;

		if (m_AssetContentRevision != assets.ContentRevisionGet())
		{
			m_Resources->Destroy();
			m_AssetContentRevision = assets.ContentRevisionGet();
		}
		if (!m_Resources->Ensure(*lighting))
			return;

		const VkDescriptorSet defaultSkinSet = m_Resources->DefaultSkinDescriptorGet();
		if (defaultSkinSet == VK_NULL_HANDLE)
			return;

		const bool collidersReady = m_PhysicsDebugSettings.Enabled && m_ColliderRenderer &&
			m_ColliderRenderer->EnsureCreated(lighting->TransparentRenderPassGet(), m_ColorFormat);
		if (collidersReady)
			m_ColliderRenderer->Prepare(scene, m_PhysicsDebugSettings);

		std::vector<MeshDrawItem> opaqueItems;
		std::vector<MeshDrawItem> transparentItems;
		glm::vec3 casterBoundsMin(std::numeric_limits<float>::max());
		glm::vec3 casterBoundsMax(std::numeric_limits<float>::lowest());
		bool hasCasterBounds = false;
		const Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId entity) {
			const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
			const auto* transform = registry.TryGet<TransformComponent>(entity);
			if (!meshComponent || !transform || !meshComponent->Visible ||
				meshComponent->Model == INVALID_ASSET_ID)
				return;

			const ModelAsset* modelAsset = assets.ModelTryGet(meshComponent->Model);
			if (!modelAsset)
				return;

			const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
			AssetId cachedSkinSkeleton = INVALID_ASSET_ID;
			std::vector<glm::mat4> skinPalette;
			for (const ModelMesh& modelMesh : modelAsset->meshes)
			{
				const MeshAsset* mesh = assets.MeshTryGet(modelMesh.Mesh);
				if (!mesh || mesh->vertexBuffer == VK_NULL_HANDLE || mesh->indexBuffer == VK_NULL_HANDLE ||
					mesh->indexCount == 0)
					continue;

				const glm::mat4 modelMatrix = entityWorld * modelMesh.LocalTransform;
				VkDescriptorSet skinSet = defaultSkinSet;
				const AssetId skeletonId = modelMesh.Skeleton;
				if (skeletonId != INVALID_ASSET_ID)
				{
					if (const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId))
					{
						const AnimationAsset* animation = nullptr;
						const AnimationComponent* animationComponent = registry.TryGet<AnimationComponent>(entity);
						float animationTime = 0.0f;
						if (animationComponent)
						{
							animationTime = animationComponent->Time;
							const AssetId clipId = animationComponent->Animation != INVALID_ASSET_ID
								? animationComponent->Animation
								: modelAsset->primaryAnimationId;
							animation = assets.AnimationTryGet(clipId);
						}
						if (skeletonId != cachedSkinSkeleton)
						{
							EvaluateSkeletonSkinMatrices(
								*skeleton, animation, animationTime,
								animationComponent ? &animationComponent->BoneOverrides : nullptr, skinPalette);
							cachedSkinSkeleton = skeletonId;
						}
						const VkDescriptorSet skinnedSet = m_Resources->SkinDescriptorGet(
							entity, modelMesh.Mesh, skeletonId, skinPalette);
						if (skinnedSet != VK_NULL_HANDLE)
							skinSet = skinnedSet;
					}
				}

				const glm::vec3 meshBoundsCenter = mesh->hasBounds
					? (mesh->boundsMin + mesh->boundsMax) * 0.5f
					: glm::vec3(0.0f);
				glm::vec3 meshWorldMin(0.0f);
				glm::vec3 meshWorldMax(0.0f);
				const bool hasMeshWorldBounds = mesh->hasBounds;
				if (hasMeshWorldBounds)
					WorldBoundsTransform(modelMatrix, mesh->boundsMin, mesh->boundsMax, meshWorldMin, meshWorldMax);

				auto appendPrimitive = [&](uint32_t firstIndex, uint32_t indexCount, AssetId materialId,
					const glm::vec3& localBoundsMin, const glm::vec3& localBoundsMax, bool hasBounds) {
					if (indexCount == 0)
						return;

					const glm::vec3 localCenter = hasBounds
						? (localBoundsMin + localBoundsMax) * 0.5f
						: meshBoundsCenter;
					const glm::vec3 worldCenter = glm::vec3(modelMatrix * glm::vec4(localCenter, 1.0f));
					// View-space depth along the camera forward axis; larger is farther.
					const float sortDepth = -(camera.View * glm::vec4(worldCenter, 1.0f)).z;

					const MaterialAsset* materialOverride = MaterialOverrideFind(*meshComponent, materialId);
					const MaterialAsset* material = materialOverride
						? materialOverride
						: assets.MaterialTryGet(materialId);
					if (!material)
						material = &DefaultMaterialGet();

					const DrawClass drawClass = DrawClassGet(*material, m_LightingMethod);
					MeshDrawItem item;
					item.Entity = entity;
					item.MaterialId = materialId;
					item.MaterialOverride = materialOverride;
					item.Material = material;
					item.Mesh = mesh;
					item.SkinSet = skinSet;
					item.Model = modelMatrix;
					item.SortDepth = sortDepth;
					item.Class = drawClass;
					item.FirstIndex = firstIndex;
					item.IndexCount = indexCount;
					item.HasWorldBounds = hasMeshWorldBounds;
					item.WorldBoundsMin = meshWorldMin;
					item.WorldBoundsMax = meshWorldMax;
					if (drawClass == DrawClass::Opaque)
					{
						opaqueItems.push_back(item);
						if (hasMeshWorldBounds)
						{
							casterBoundsMin = glm::min(casterBoundsMin, meshWorldMin);
							casterBoundsMax = glm::max(casterBoundsMax, meshWorldMax);
							hasCasterBounds = true;
						}
					}
					else
					{
						transparentItems.push_back(item);
						if (drawClass == DrawClass::Solid && hasMeshWorldBounds)
						{
							casterBoundsMin = glm::min(casterBoundsMin, meshWorldMin);
							casterBoundsMax = glm::max(casterBoundsMax, meshWorldMax);
							hasCasterBounds = true;
						}
					}
				};

				if (mesh->primitives.empty())
					appendPrimitive(0, mesh->indexCount, INVALID_ASSET_ID,
						mesh->boundsMin, mesh->boundsMax, mesh->hasBounds);
				else
					for (const MeshPrimitive& primitive : mesh->primitives)
						appendPrimitive(primitive.firstIndex, primitive.indexCount, primitive.materialId,
							primitive.boundsMin, primitive.boundsMax, primitive.hasBounds);
			}
		});

		// Opaque surfaces write depth; front-to-back order maximizes early depth rejection.
		std::stable_sort(opaqueItems.begin(), opaqueItems.end(),
			[](const MeshDrawItem& a, const MeshDrawItem& b) { return a.SortDepth < b.SortDepth; });

		// Every transparent surface composites back-to-front: alpha blends over what is
		// behind them, and transmissive solids refract the snapshot of all deeper layers.
		std::stable_sort(transparentItems.begin(), transparentItems.end(),
			[](const MeshDrawItem& a, const MeshDrawItem& b) { return a.SortDepth > b.SortDepth; });

		const ShadowFrameData shadowFrame = hasCasterBounds && m_ShadowFramebuffer != VK_NULL_HANDLE &&
			m_ShadowRenderPass != VK_NULL_HANDLE
			? ShadowFrameCompute(registry, casterBoundsMin, casterBoundsMax, ShadowMapExtent)
			: ShadowFrameData{};

		AoFrameData aoFrame{};
		if (hasCasterBounds && !opaqueItems.empty() && m_SsaoFramebuffer != VK_NULL_HANDLE &&
			m_SsaoRenderPass != VK_NULL_HANDLE && m_DepthPrepassFramebuffer != VK_NULL_HANDLE &&
			lighting->SsaoPipelineGet() != VK_NULL_HANDLE)
		{
			// Radius scales with the opaque scene extent so crevices on both small
			// props and large characters get comparable occlusion kernels.
			const float sceneExtent = glm::length(casterBoundsMax - casterBoundsMin) * 0.5f;
			aoFrame.Radius = std::clamp(sceneExtent * 0.05f, 0.03f, 0.5f);
			aoFrame.Bias = aoFrame.Radius * 0.04f + 0.001f;
			aoFrame.Intensity = 1.25f;
			aoFrame.Enabled = true;
		}
		GiFrameData giFrame{};
		if (hasCasterBounds)
		{
			const float sceneExtent = glm::length(casterBoundsMax - casterBoundsMin) * 0.5f;
			giFrame.MaxDistance = std::clamp(sceneExtent * 2.0f, 1.5f, 12.0f);
			giFrame.Intensity = 1.0f;
		}
		m_Resources->UpdateSceneUniforms(scene, camera.Position, camera.ViewProjection, shadowFrame, aoFrame, giFrame);

		VkPipeline boundPipeline = VK_NULL_HANDLE;
		VkBuffer boundVertexBuffer = VK_NULL_HANDLE;
		VkBuffer boundIndexBuffer = VK_NULL_HANDLE;
		bool sceneSetBound = false;

		auto resetDrawState = [&]() {
			boundPipeline = VK_NULL_HANDLE;
			boundVertexBuffer = VK_NULL_HANDLE;
			boundIndexBuffer = VK_NULL_HANDLE;
			sceneSetBound = false;
		};

		auto drawItemWithPipeline = [&](const MeshDrawItem& item, VkPipeline pipeline, const glm::mat4& viewProjection) {
			if (pipeline == VK_NULL_HANDLE)
				return;

			if (pipeline != boundPipeline)
			{
				vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
				boundPipeline = pipeline;
			}
			if (!sceneSetBound)
			{
				const VkDescriptorSet sceneSet = m_Resources->SceneDescriptorGet();
				vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
					lighting->LayoutGet(), 0, 1, &sceneSet, 0, nullptr);
				sceneSetBound = true;
			}

			const MeshPushConstants pushConstants{
				.Model = item.Model,
				.ViewProjection = viewProjection
			};
			vkCmdPushConstants(commandBuffer, lighting->LayoutGet(), VK_SHADER_STAGE_VERTEX_BIT,
				0, sizeof(pushConstants), &pushConstants);
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->LayoutGet(), 2, 1, &item.SkinSet, 0, nullptr);

			if (boundVertexBuffer != item.Mesh->vertexBuffer)
			{
				const VkDeviceSize offset = 0;
				vkCmdBindVertexBuffers(commandBuffer, 0, 1, &item.Mesh->vertexBuffer, &offset);
				boundVertexBuffer = item.Mesh->vertexBuffer;
			}
			if (boundIndexBuffer != item.Mesh->indexBuffer)
			{
				vkCmdBindIndexBuffer(commandBuffer, item.Mesh->indexBuffer, 0, VK_INDEX_TYPE_UINT32);
				boundIndexBuffer = item.Mesh->indexBuffer;
			}

			const VkDescriptorSet materialSet = m_Resources->MaterialDescriptorGet(
				item.Entity, item.MaterialId, item.MaterialOverride, assets);
			if (materialSet == VK_NULL_HANDLE)
				return;
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->LayoutGet(), 1, 1, &materialSet, 0, nullptr);
			vkCmdDrawIndexed(commandBuffer, item.IndexCount, 1, item.FirstIndex, 0, 0);
		};

		auto drawItem = [&](const MeshDrawItem& item, LightingPipeline::Pass pass, LightingPipeline::CullMode cullMode) {
			drawItemWithPipeline(item, lighting->PipelineGet(m_LightingMethod, pass, cullMode), camera.ViewProjection);
		};

		// 1. Directional shadow map pass (depth only) for opaque and transmissive solids.
		if (shadowFrame.Enabled)
		{
			VkClearValue shadowClear{};
			shadowClear.depthStencil = { 1.0f, 0 };
			VkRenderPassBeginInfo shadowPassInfo{};
			shadowPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			shadowPassInfo.renderPass = m_ShadowRenderPass;
			shadowPassInfo.framebuffer = m_ShadowFramebuffer;
			shadowPassInfo.renderArea = { { 0, 0 }, { ShadowMapExtent, ShadowMapExtent } };
			shadowPassInfo.clearValueCount = 1;
			shadowPassInfo.pClearValues = &shadowClear;
			vkCmdBeginRenderPass(commandBuffer, &shadowPassInfo, VK_SUBPASS_CONTENTS_INLINE);

			VkViewport shadowViewport{};
			shadowViewport.width = static_cast<float>(ShadowMapExtent);
			shadowViewport.height = static_cast<float>(ShadowMapExtent);
			shadowViewport.minDepth = 0.0f;
			shadowViewport.maxDepth = 1.0f;
			vkCmdSetViewport(commandBuffer, 0, 1, &shadowViewport);
			VkRect2D shadowScissor{ { 0, 0 }, { ShadowMapExtent, ShadowMapExtent } };
			vkCmdSetScissor(commandBuffer, 0, 1, &shadowScissor);
			resetDrawState();

			auto drawShadowCaster = [&](const MeshDrawItem& item) {
				const LightingPipeline::CullMode cullMode = item.Material->doubleSided
					? LightingPipeline::CullMode::None
					: LightingPipeline::CullMode::Back;
				drawItemWithPipeline(item, lighting->ShadowPipelineGet(cullMode), shadowFrame.ViewProjection);
			};
			for (const MeshDrawItem& item : opaqueItems)
				drawShadowCaster(item);
			for (const MeshDrawItem& item : transparentItems)
			{
				if (item.Class == DrawClass::Solid)
					drawShadowCaster(item);
			}

			vkCmdEndRenderPass(commandBuffer);
		}

		// 2. Depth prepass: clears depth and fills it with opaque geometry for SSAO.
		{
			VkClearValue depthClear{};
			depthClear.depthStencil = { 1.0f, 0 };
			VkRenderPassBeginInfo prepassInfo{};
			prepassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			prepassInfo.renderPass = m_DepthPrepassRenderPass;
			prepassInfo.framebuffer = m_DepthPrepassFramebuffer;
			prepassInfo.renderArea = { { 0, 0 }, m_Extent };
			prepassInfo.clearValueCount = 1;
			prepassInfo.pClearValues = &depthClear;
			vkCmdBeginRenderPass(commandBuffer, &prepassInfo, VK_SUBPASS_CONTENTS_INLINE);

			VkViewport prepassViewport{};
			prepassViewport.width = static_cast<float>(m_Extent.width);
			prepassViewport.height = static_cast<float>(m_Extent.height);
			prepassViewport.minDepth = 0.0f;
			prepassViewport.maxDepth = 1.0f;
			vkCmdSetViewport(commandBuffer, 0, 1, &prepassViewport);
			VkRect2D prepassScissor{ { 0, 0 }, m_Extent };
			vkCmdSetScissor(commandBuffer, 0, 1, &prepassScissor);
			resetDrawState();

			for (const MeshDrawItem& item : opaqueItems)
			{
				const LightingPipeline::CullMode cullMode = item.Material->doubleSided
					? LightingPipeline::CullMode::None
					: LightingPipeline::CullMode::Back;
				drawItemWithPipeline(item, lighting->DepthPrepassPipelineGet(cullMode), camera.ViewProjection);
			}
			vkCmdEndRenderPass(commandBuffer);
		}

		// 3. Screen-space ambient occlusion from the opaque depth buffer.
		if (aoFrame.Enabled)
		{
			VkClearValue aoClear{};
			aoClear.color = { { 1.0f, 1.0f, 1.0f, 1.0f } };
			VkRenderPassBeginInfo aoPassInfo{};
			aoPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			aoPassInfo.renderPass = m_SsaoRenderPass;
			aoPassInfo.framebuffer = m_SsaoFramebuffer;
			aoPassInfo.renderArea = { { 0, 0 }, m_Extent };
			aoPassInfo.clearValueCount = 1;
			aoPassInfo.pClearValues = &aoClear;
			vkCmdBeginRenderPass(commandBuffer, &aoPassInfo, VK_SUBPASS_CONTENTS_INLINE);

			VkViewport aoViewport{};
			aoViewport.width = static_cast<float>(m_Extent.width);
			aoViewport.height = static_cast<float>(m_Extent.height);
			aoViewport.minDepth = 0.0f;
			aoViewport.maxDepth = 1.0f;
			vkCmdSetViewport(commandBuffer, 0, 1, &aoViewport);
			VkRect2D aoScissor{ { 0, 0 }, m_Extent };
			vkCmdSetScissor(commandBuffer, 0, 1, &aoScissor);

			vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, lighting->SsaoPipelineGet());
			const VkDescriptorSet sceneSet = m_Resources->SceneDescriptorGet();
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->LayoutGet(), 0, 1, &sceneSet, 0, nullptr);
			vkCmdDraw(commandBuffer, 3, 1, 0, 0);
			vkCmdEndRenderPass(commandBuffer);
		}

		// Depth returns from sampled read-only to a depth attachment for the color passes.
		VkImageMemoryBarrier depthBarrier{};
		depthBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		depthBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		depthBarrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		depthBarrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		depthBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		depthBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		depthBarrier.image = m_DepthImage;
		depthBarrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			0, 0, nullptr, 0, nullptr, 1, &depthBarrier);
		resetDrawState();

		// 4. Opaque pass: environment sky background, then opaque meshes.
		VkImageMemoryBarrier colorBarrier{};
		colorBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		colorBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		colorBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		colorBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		colorBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colorBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		colorBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		colorBarrier.image = m_ColorImage;
		colorBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			0, 0, nullptr, 0, nullptr, 1, &colorBarrier);

		VkClearValue clearValues[5]{};
		clearValues[0].color = { { 0.07f, 0.08f, 0.10f, 1.0f } };
		clearValues[4].depthStencil = { 1.0f, 0 };

		VkRenderPassBeginInfo renderPassInfo{};
		renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		renderPassInfo.renderPass = m_RenderPass;
		renderPassInfo.framebuffer = m_Framebuffer;
		renderPassInfo.renderArea = { { 0, 0 }, m_Extent };
		renderPassInfo.clearValueCount = 5;
		renderPassInfo.pClearValues = clearValues;

		vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

		VkViewport viewport{};
		viewport.width = static_cast<float>(m_Extent.width);
		viewport.height = static_cast<float>(m_Extent.height);
		viewport.minDepth = 0.0f;
		viewport.maxDepth = 1.0f;
		vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
		VkRect2D scissor{ { 0, 0 }, m_Extent };
		vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
		resetDrawState();

		if (const VkPipeline skyPipeline = lighting->SkyPipelineGet(); skyPipeline != VK_NULL_HANDLE)
		{
			vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, skyPipeline);
			boundPipeline = skyPipeline;
			const VkDescriptorSet sceneSet = m_Resources->SceneDescriptorGet();
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->LayoutGet(), 0, 1, &sceneSet, 0, nullptr);
			sceneSetBound = true;
			vkCmdDraw(commandBuffer, 3, 1, 0, 0);
		}

		for (const MeshDrawItem& item : opaqueItems)
		{
			const LightingPipeline::CullMode cullMode = item.Material->doubleSided
				? LightingPipeline::CullMode::None
				: LightingPipeline::CullMode::Back;
			drawItem(item, LightingPipeline::Pass::Opaque, cullMode);
		}

		vkCmdEndRenderPass(commandBuffer);

		// Snapshot the opaque color target so transmissive BSDFs can refract the scene behind them.
		VkImageMemoryBarrier copyBarrier{};
		copyBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		copyBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		copyBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		copyBarrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		copyBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		copyBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copyBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copyBarrier.image = m_ColorImage;
		copyBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &copyBarrier);

		VkImageMemoryBarrier copyDstBarrier{};
		copyDstBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		copyDstBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		copyDstBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		copyDstBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		copyDstBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		copyDstBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copyDstBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copyDstBarrier.image = m_SceneColorCopyImage;
		copyDstBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &copyDstBarrier);

		VkImageCopy copyRegion{};
		copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.srcOffset = { 0, 0, 0 };
		copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.dstOffset = { 0, 0, 0 };
		copyRegion.extent = { m_Extent.width, m_Extent.height, 1 };
		vkCmdCopyImage(commandBuffer,
			m_ColorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			m_SceneColorCopyImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);

		VkImageMemoryBarrier copySampleBarrier{};
		copySampleBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		copySampleBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		copySampleBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		copySampleBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		copySampleBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		copySampleBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copySampleBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		copySampleBarrier.image = m_SceneColorCopyImage;
		copySampleBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &copySampleBarrier);

		VkImageMemoryBarrier colorToAttachmentBarrier{};
		colorToAttachmentBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		colorToAttachmentBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		colorToAttachmentBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		colorToAttachmentBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		colorToAttachmentBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colorToAttachmentBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		colorToAttachmentBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		colorToAttachmentBarrier.image = m_ColorImage;
		colorToAttachmentBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			0, 0, nullptr, 0, nullptr, 1, &colorToAttachmentBarrier);

		// 5. Screen-space GI + reflections: additive delta traced against the opaque
		// color snapshot, depth and G-buffer, composited before transparent objects.
		const bool giReady = m_GlobalIllumination && m_GiFramebuffer != VK_NULL_HANDLE &&
			m_GiRawFramebuffer != VK_NULL_HANDLE && m_GiRenderPass != VK_NULL_HANDLE &&
			m_GiRawRenderPass != VK_NULL_HANDLE && lighting->GiPipelineGet() != VK_NULL_HANDLE &&
			lighting->GiCompositePipelineGet() != VK_NULL_HANDLE && m_Resources->GiDescriptorGet() != VK_NULL_HANDLE &&
			m_Resources->GiCompositeDescriptorGet() != VK_NULL_HANDLE && m_LightingMethod != LightingMethod::Unlit;
		if (giReady)
		{
			// Depth moves temporarily to the sampled read-only layout used by the GI descriptor.
			VkImageMemoryBarrier depthReadBarrier{};
			depthReadBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			depthReadBarrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			depthReadBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			depthReadBarrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			depthReadBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			depthReadBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			depthReadBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			depthReadBarrier.image = m_DepthImage;
			depthReadBarrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &depthReadBarrier);

			// Raw GI delta into the half-float target (full-screen overwrite).
			VkClearValue giClear{};
			giClear.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
			VkRenderPassBeginInfo giRawPassInfo{};
			giRawPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			giRawPassInfo.renderPass = m_GiRawRenderPass;
			giRawPassInfo.framebuffer = m_GiRawFramebuffer;
			giRawPassInfo.renderArea = { { 0, 0 }, m_Extent };
			giRawPassInfo.clearValueCount = 1;
			giRawPassInfo.pClearValues = &giClear;
			vkCmdBeginRenderPass(commandBuffer, &giRawPassInfo, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
			vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

			vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, lighting->GiPipelineGet());
			const VkDescriptorSet sceneSet = m_Resources->SceneDescriptorGet();
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->GiLayoutGet(), 0, 1, &sceneSet, 0, nullptr);
			const VkDescriptorSet giSet = m_Resources->GiDescriptorGet();
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->GiLayoutGet(), 1, 1, &giSet, 0, nullptr);
			vkCmdDraw(commandBuffer, 3, 1, 0, 0);
			vkCmdEndRenderPass(commandBuffer);

			// Blurred additive composite onto the opaque color target.
			VkRenderPassBeginInfo giPassInfo{};
			giPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			giPassInfo.renderPass = m_GiRenderPass;
			giPassInfo.framebuffer = m_GiFramebuffer;
			giPassInfo.renderArea = { { 0, 0 }, m_Extent };
			giPassInfo.clearValueCount = 0;
			vkCmdBeginRenderPass(commandBuffer, &giPassInfo, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
			vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

			vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, lighting->GiCompositePipelineGet());
			const VkDescriptorSet compositeSet = m_Resources->GiCompositeDescriptorGet();
			vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				lighting->GiCompositeLayoutGet(), 0, 1, &compositeSet, 0, nullptr);
			vkCmdDraw(commandBuffer, 3, 1, 0, 0);
			vkCmdEndRenderPass(commandBuffer);

			VkImageMemoryBarrier depthBackBarrier = depthReadBarrier;
			depthBackBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			depthBackBarrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			depthBackBarrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			depthBackBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				0, 0, nullptr, 0, nullptr, 1, &depthBackBarrier);
		}

		// Transparent pass: every alpha-blended and transmissive surface composites
		// back-to-front. Transmissive solids write depth and refract the scene color
		// snapshot, so the snapshot is refreshed between transparent layers; the pass
		// ends in SHADER_READ_ONLY_OPTIMAL and loads its attachments, letting it be
		// closed and reopened around each copy.
		bool snapshotDirty = giReady; // GI composite rewrote color after the pre-GI snapshot.
		auto beginTransparentPass = [&]() {
			VkRenderPassBeginInfo transparentPassInfo{};
			transparentPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			transparentPassInfo.renderPass = m_TransparentRenderPass;
			transparentPassInfo.framebuffer = m_TransparentFramebuffer;
			transparentPassInfo.renderArea = { { 0, 0 }, m_Extent };
			transparentPassInfo.clearValueCount = 0;
			vkCmdBeginRenderPass(commandBuffer, &transparentPassInfo, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
			vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
			resetDrawState();
		};
		auto endTransparentPass = [&]() {
			vkCmdEndRenderPass(commandBuffer);
		};
		auto refreshSnapshot = [&]() {
			if (!snapshotDirty)
				return;
			endTransparentPass();

			VkImageMemoryBarrier colorSrcBarrier{};
			colorSrcBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			colorSrcBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			colorSrcBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			colorSrcBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			colorSrcBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			colorSrcBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			colorSrcBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			colorSrcBarrier.image = m_ColorImage;
			colorSrcBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &colorSrcBarrier);

			VkImageMemoryBarrier snapshotDstBarrier{};
			snapshotDstBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			snapshotDstBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			snapshotDstBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			snapshotDstBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			snapshotDstBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			snapshotDstBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			snapshotDstBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			snapshotDstBarrier.image = m_SceneColorCopyImage;
			snapshotDstBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &snapshotDstBarrier);

			VkImageCopy copyRegion{};
			copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			copyRegion.srcOffset = { 0, 0, 0 };
			copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			copyRegion.dstOffset = { 0, 0, 0 };
			copyRegion.extent = { m_Extent.width, m_Extent.height, 1 };
			vkCmdCopyImage(commandBuffer,
				m_ColorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				m_SceneColorCopyImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);

			VkImageMemoryBarrier snapshotSampleBarrier{};
			snapshotSampleBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			snapshotSampleBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			snapshotSampleBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			snapshotSampleBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			snapshotSampleBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			snapshotSampleBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			snapshotSampleBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			snapshotSampleBarrier.image = m_SceneColorCopyImage;
			snapshotSampleBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &snapshotSampleBarrier);

			VkImageMemoryBarrier colorAttachmentBarrier{};
			colorAttachmentBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			colorAttachmentBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			colorAttachmentBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			colorAttachmentBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			colorAttachmentBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			colorAttachmentBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			colorAttachmentBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			colorAttachmentBarrier.image = m_ColorImage;
			colorAttachmentBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdPipelineBarrier(commandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				0, 0, nullptr, 0, nullptr, 1, &colorAttachmentBarrier);

			snapshotDirty = false;
			beginTransparentPass();
		};

		// Only transmissive FullBSDF materials sample the scene color snapshot. Blends skip
		// the copy until a deeper layer actually needs to refract them.
		auto itemRefractsScene = [&](const MeshDrawItem& item) {
			return m_LightingMethod == LightingMethod::FullBSDF && !item.Material->unlit &&
				item.Material->transmissionFactor > 0.0f;
		};

		beginTransparentPass();

		for (const MeshDrawItem& item : transparentItems)
		{
			if (itemRefractsScene(item))
				refreshSnapshot();

			if (item.Class == DrawClass::Solid)
			{
				if (item.Material->doubleSided)
				{
					// Back faces first, then refresh the snapshot so front faces refract them.
					drawItem(item, LightingPipeline::Pass::Solid, LightingPipeline::CullMode::Front);
					snapshotDirty = true;
					refreshSnapshot();
					drawItem(item, LightingPipeline::Pass::Solid, LightingPipeline::CullMode::Back);
				}
				else
				{
					drawItem(item, LightingPipeline::Pass::Solid, LightingPipeline::CullMode::Back);
				}
			}
			else if (item.Material->doubleSided)
			{
				// Back faces first, then camera-facing surfaces, so a single double-sided
				// transparent mesh composites in the right order without depth writes.
				drawItem(item, LightingPipeline::Pass::Blend, LightingPipeline::CullMode::Front);
				drawItem(item, LightingPipeline::Pass::Blend, LightingPipeline::CullMode::Back);
			}
			else
			{
				drawItem(item, LightingPipeline::Pass::Blend, LightingPipeline::CullMode::Back);
			}
			snapshotDirty = true;
		}

		if (collidersReady)
			m_ColliderRenderer->Render(commandBuffer, camera.ViewProjection);

		endTransparentPass();

		VkImageMemoryBarrier sampleBarrier{};
		sampleBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		sampleBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		sampleBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		sampleBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		sampleBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		sampleBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		sampleBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		sampleBarrier.image = m_ColorImage;
		sampleBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &sampleBarrier);
	}

	void ViewportRenderer::DestroyResources()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		if (device != VK_NULL_HANDLE)
			vkDeviceWaitIdle(device);
		if (m_Resources)
			m_Resources->ViewTargetsReset();

		if (m_ShadowFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_ShadowFramebuffer, nullptr);
			m_ShadowFramebuffer = VK_NULL_HANDLE;
		}
		if (m_ShadowSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_ShadowSampler, nullptr);
			m_ShadowSampler = VK_NULL_HANDLE;
		}
		if (m_ShadowView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_ShadowView, nullptr);
			m_ShadowView = VK_NULL_HANDLE;
		}
		if (m_ShadowImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_ShadowImage, m_ShadowAllocation);
			m_ShadowImage = VK_NULL_HANDLE;
			m_ShadowAllocation = VK_NULL_HANDLE;
		}
		m_ShadowRenderPass = VK_NULL_HANDLE;
		if (m_DepthPrepassFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_DepthPrepassFramebuffer, nullptr);
			m_DepthPrepassFramebuffer = VK_NULL_HANDLE;
		}
		if (m_SsaoFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_SsaoFramebuffer, nullptr);
			m_SsaoFramebuffer = VK_NULL_HANDLE;
		}
		if (m_DepthSampleSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_DepthSampleSampler, nullptr);
			m_DepthSampleSampler = VK_NULL_HANDLE;
		}
		if (m_DepthSampleView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_DepthSampleView, nullptr);
			m_DepthSampleView = VK_NULL_HANDLE;
		}
		if (m_AoSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_AoSampler, nullptr);
			m_AoSampler = VK_NULL_HANDLE;
		}
		if (m_AoView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_AoView, nullptr);
			m_AoView = VK_NULL_HANDLE;
		}
		if (m_AoImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_AoImage, m_AoAllocation);
			m_AoImage = VK_NULL_HANDLE;
			m_AoAllocation = VK_NULL_HANDLE;
		}
		m_DepthPrepassRenderPass = VK_NULL_HANDLE;
		m_SsaoRenderPass = VK_NULL_HANDLE;
		m_GiRenderPass = VK_NULL_HANDLE;
		m_GiRawRenderPass = VK_NULL_HANDLE;
		if (m_GiRawFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_GiRawFramebuffer, nullptr);
			m_GiRawFramebuffer = VK_NULL_HANDLE;
		}
		if (m_GiOutputSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_GiOutputSampler, nullptr);
			m_GiOutputSampler = VK_NULL_HANDLE;
		}
		if (m_GiView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_GiView, nullptr);
			m_GiView = VK_NULL_HANDLE;
		}
		if (m_GiImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_GiImage, m_GiAllocation);
			m_GiImage = VK_NULL_HANDLE;
			m_GiAllocation = VK_NULL_HANDLE;
		}
		if (m_GiFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_GiFramebuffer, nullptr);
			m_GiFramebuffer = VK_NULL_HANDLE;
		}
		if (m_GiSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_GiSampler, nullptr);
			m_GiSampler = VK_NULL_HANDLE;
		}
		if (m_GbNormalView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_GbNormalView, nullptr);
			m_GbNormalView = VK_NULL_HANDLE;
		}
		if (m_GbAlbedoView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_GbAlbedoView, nullptr);
			m_GbAlbedoView = VK_NULL_HANDLE;
		}
		if (m_GbOcclusionView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_GbOcclusionView, nullptr);
			m_GbOcclusionView = VK_NULL_HANDLE;
		}
		if (m_GbNormalImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_GbNormalImage, m_GbNormalAllocation);
			m_GbNormalImage = VK_NULL_HANDLE;
			m_GbNormalAllocation = VK_NULL_HANDLE;
		}
		if (m_GbAlbedoImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_GbAlbedoImage, m_GbAlbedoAllocation);
			m_GbAlbedoImage = VK_NULL_HANDLE;
			m_GbAlbedoAllocation = VK_NULL_HANDLE;
		}
		if (m_GbOcclusionImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_GbOcclusionImage, m_GbOcclusionAllocation);
			m_GbOcclusionImage = VK_NULL_HANDLE;
			m_GbOcclusionAllocation = VK_NULL_HANDLE;
		}
		if (m_Framebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_Framebuffer, nullptr);
			m_Framebuffer = VK_NULL_HANDLE;
		}
		if (m_TransparentFramebuffer != VK_NULL_HANDLE)
		{
			vkDestroyFramebuffer(device, m_TransparentFramebuffer, nullptr);
			m_TransparentFramebuffer = VK_NULL_HANDLE;
		}
		if (m_SceneColorSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(device, m_SceneColorSampler, nullptr);
			m_SceneColorSampler = VK_NULL_HANDLE;
		}
		if (m_SceneColorCopyView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_SceneColorCopyView, nullptr);
			m_SceneColorCopyView = VK_NULL_HANDLE;
		}
		if (m_SceneColorCopyImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_SceneColorCopyImage, m_SceneColorCopyAllocation);
			m_SceneColorCopyImage = VK_NULL_HANDLE;
			m_SceneColorCopyAllocation = VK_NULL_HANDLE;
		}
		if (m_ColorView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_ColorView, nullptr);
			m_ColorView = VK_NULL_HANDLE;
		}
		if (m_DepthView != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, m_DepthView, nullptr);
			m_DepthView = VK_NULL_HANDLE;
		}
		if (m_ColorImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_ColorImage, m_ColorAllocation);
			m_ColorImage = VK_NULL_HANDLE;
			m_ColorAllocation = VK_NULL_HANDLE;
		}
		if (m_DepthImage != VK_NULL_HANDLE)
		{
			vmaDestroyImage(allocator, m_DepthImage, m_DepthAllocation);
			m_DepthImage = VK_NULL_HANDLE;
			m_DepthAllocation = VK_NULL_HANDLE;
		}
		m_Extent = {};
	}

	void ViewportRenderer::TransitionImage(VkImage image, VkImageAspectFlags aspect,
		VkImageLayout oldLayout, VkImageLayout newLayout)
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		VkCommandPool pool = m_Renderer.CommandPoolGet();
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		VkCommandBufferAllocateInfo allocateInfo{};
		allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocateInfo.commandPool = pool;
		allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocateInfo.commandBufferCount = 1;
		CheckVulkan(vkAllocateCommandBuffers(device, &allocateInfo, &commandBuffer),
			"Allocate viewport transition command buffer");

		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		CheckVulkan(vkBeginCommandBuffer(commandBuffer, &beginInfo), "Begin viewport transition command buffer");

		VkImageMemoryBarrier barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		barrier.oldLayout = oldLayout;
		barrier.newLayout = newLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange = { aspect, 0, 1, 0, 1 };
		vkCmdPipelineBarrier(commandBuffer,
			VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			0, 0, nullptr, 0, nullptr, 1, &barrier);

		CheckVulkan(vkEndCommandBuffer(commandBuffer), "End viewport transition command buffer");
		VkSubmitInfo submitInfo{};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &commandBuffer;
		CheckVulkan(vkQueueSubmit(m_Renderer.GraphicsQueueGet(), 1, &submitInfo, VK_NULL_HANDLE),
			"Submit viewport transition command buffer");
		CheckVulkan(vkQueueWaitIdle(m_Renderer.GraphicsQueueGet()), "Wait for viewport transition");
		vkFreeCommandBuffers(device, pool, 1, &commandBuffer);
	}
}
