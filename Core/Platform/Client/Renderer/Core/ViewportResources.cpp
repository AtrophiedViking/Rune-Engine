#include "ViewportResources.h"
#include "EnvironmentMap.h"
#include "../VulkanRenderer.h"
#include "Assets/AssetRegistry.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "log/log.h"
#include <algorithm>
#include <cstring>

namespace Rune
{
	ViewportResources::ViewportResources(Renderer& renderer) : m_Renderer(renderer)
	{
	}

	ViewportResources::~ViewportResources()
	{
		Destroy();
		if (m_Environment)
		{
			m_Environment->Destroy();
			m_Environment.reset();
		}
	}

	bool ViewportResources::Ensure(const LightingPipeline& lighting)
	{
		if (!lighting.IsValid() ||
			lighting.SceneSetLayoutGet() == VK_NULL_HANDLE ||
			lighting.MaterialSetLayoutGet() == VK_NULL_HANDLE ||
			lighting.SkinningSetLayoutGet() == VK_NULL_HANDLE ||
			lighting.GiSetLayoutGet() == VK_NULL_HANDLE ||
			lighting.GiCompositeSetLayoutGet() == VK_NULL_HANDLE)
			return false;

		m_SceneSetLayout = lighting.SceneSetLayoutGet();
		m_MaterialSetLayout = lighting.MaterialSetLayoutGet();
		m_SkinningSetLayout = lighting.SkinningSetLayoutGet();
		m_GiSetLayout = lighting.GiSetLayoutGet();
		m_GiCompositeSetLayout = lighting.GiCompositeSetLayoutGet();
		if (m_DescriptorPool != VK_NULL_HANDLE)
			return true;

		VkDescriptorPoolSize poolSizes[3]{};
		poolSizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		poolSizes[0].descriptorCount = 16384; // 19 texture slots per material set
		poolSizes[1].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		poolSizes[1].descriptorCount = 1024;
		poolSizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		poolSizes[2].descriptorCount = 1024;

		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.maxSets = 512;
		poolInfo.poolSizeCount = 3;
		poolInfo.pPoolSizes = poolSizes;
		CheckVulkan(vkCreateDescriptorPool(m_Renderer.LogicalDeviceGet(), &poolInfo, nullptr, &m_DescriptorPool),
			"vkCreateDescriptorPool (lighting)");

		VmaAllocator allocator = m_Renderer.AllocatorGet();
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = sizeof(SceneUniforms);
		bufferInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mappedInfo{};
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
			&m_SceneUniformBuffer, &m_SceneUniformAllocation, &mappedInfo), "vmaCreateBuffer (scene uniform)");
		m_SceneUniformMapped = mappedInfo.pMappedData;

		const VkDevice device = m_Renderer.LogicalDeviceGet();
		VkDescriptorSetAllocateInfo setInfo{};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		setInfo.descriptorPool = m_DescriptorPool;
		setInfo.descriptorSetCount = 1;
		setInfo.pSetLayouts = &m_SceneSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &setInfo, &m_SceneDescriptorSet),
			"vkAllocateDescriptorSets (scene)");

		VkDescriptorBufferInfo bufferBinding{ m_SceneUniformBuffer, 0, sizeof(SceneUniforms) };
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_SceneDescriptorSet;
		write.dstBinding = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		write.pBufferInfo = &bufferBinding;
		vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

		// IBL environment textures are baked once and persist across descriptor
		// pool re-creation, so asset hot reloads do not re-bake them.
		if (!m_Environment)
		{
			m_Environment = std::make_unique<EnvironmentMap>(m_Renderer);
			if (!m_Environment->Create())
				RUNE_WARN("ViewportResources: environment map unavailable, using ambient lighting fallback");
		}

		VkDescriptorSetAllocateInfo giSetInfo{};
		giSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		giSetInfo.descriptorPool = m_DescriptorPool;
		giSetInfo.descriptorSetCount = 1;
		giSetInfo.pSetLayouts = &m_GiSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &giSetInfo, &m_GiDescriptorSet),
			"vkAllocateDescriptorSets (GI)");

		VkDescriptorSetAllocateInfo compositeSetInfo{};
		compositeSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		compositeSetInfo.descriptorPool = m_DescriptorPool;
		compositeSetInfo.descriptorSetCount = 1;
		compositeSetInfo.pSetLayouts = &m_GiCompositeSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &compositeSetInfo, &m_GiCompositeDescriptorSet),
			"vkAllocateDescriptorSets (GI composite)");

		SceneColorDescriptorUpdate();
		SceneEnvironmentBindingsUpdate();
		GiDescriptorUpdate();
		GiCompositeDescriptorUpdate();
		return true;
	}

	void ViewportResources::GiOutputViewSet(VkImageView view, VkSampler sampler)
	{
		m_GiOutputView = view;
		m_GiOutputSampler = sampler;
		GiCompositeDescriptorUpdate();
	}

	void ViewportResources::GiCompositeInputsSet(VkImageView normalRough, VkImageView depthView)
	{
		m_GiCompositeNormalView = normalRough;
		m_GiCompositeDepthView = depthView;
		GiCompositeDescriptorUpdate();
	}

	void ViewportResources::GiTargetsSet(VkImageView normalRough, VkImageView albedoMetal, VkImageView occlusion,
		VkImageView depthView, VkImageView aoView, VkSampler sampler)
	{
		m_GbNormalView = normalRough;
		m_GbAlbedoView = albedoMetal;
		m_GbOcclusionView = occlusion;
		m_DepthSampleView = depthView;
		m_AoView = aoView;
		m_GiSampler = sampler;
		SceneEnvironmentBindingsUpdate();
		GiDescriptorUpdate();
	}

	void ViewportResources::SceneColorViewSet(VkImageView view, VkSampler sampler)
	{
		m_SceneColorView = view;
		m_SceneColorSampler = sampler;
		SceneColorDescriptorUpdate();
	}

	void ViewportResources::ShadowMapViewSet(VkImageView view, VkSampler sampler)
	{
		m_ShadowView = view;
		m_ShadowSampler = sampler;
		SceneEnvironmentBindingsUpdate();
	}

	void ViewportResources::AoViewSet(VkImageView view, VkSampler sampler)
	{
		m_AoView = view;
		m_AoSampler = sampler;
		SceneEnvironmentBindingsUpdate();
	}

	void ViewportResources::DepthTextureViewSet(VkImageView view, VkSampler sampler)
	{
		m_DepthSampleView = view;
		m_DepthSampleSampler = sampler;
		SceneEnvironmentBindingsUpdate();
	}

	void ViewportResources::ViewTargetsReset()
	{
		m_SceneColorView = VK_NULL_HANDLE;
		m_SceneColorSampler = VK_NULL_HANDLE;
		m_ShadowView = VK_NULL_HANDLE;
		m_ShadowSampler = VK_NULL_HANDLE;
		m_AoView = VK_NULL_HANDLE;
		m_AoSampler = VK_NULL_HANDLE;
		m_DepthSampleView = VK_NULL_HANDLE;
		m_DepthSampleSampler = VK_NULL_HANDLE;
		m_GbNormalView = VK_NULL_HANDLE;
		m_GbAlbedoView = VK_NULL_HANDLE;
		m_GbOcclusionView = VK_NULL_HANDLE;
		m_GiOutputView = VK_NULL_HANDLE;
		m_GiOutputSampler = VK_NULL_HANDLE;
		m_GiCompositeNormalView = VK_NULL_HANDLE;
		m_GiCompositeDepthView = VK_NULL_HANDLE;
		m_GiSampler = VK_NULL_HANDLE;
	}

	void ViewportResources::GiCompositeDescriptorUpdate()
	{
		if (m_GiCompositeDescriptorSet == VK_NULL_HANDLE || !m_Environment || !m_Environment->IsValid())
			return;

		VkDescriptorImageInfo imageInfos[3]{};
		// Binding 0: raw GI output (or environment placeholder when not resolvable).
		imageInfos[0].sampler = m_GiOutputView != VK_NULL_HANDLE ? m_GiOutputSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[0].imageView = m_GiOutputView != VK_NULL_HANDLE ? m_GiOutputView : m_Environment->EnvironmentViewGet();
		imageInfos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		// Binding 1: G-buffer normal/roughness guide.
		imageInfos[1].sampler = m_GiCompositeNormalView != VK_NULL_HANDLE ? m_GiSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[1].imageView = m_GiCompositeNormalView != VK_NULL_HANDLE ? m_GiCompositeNormalView : m_Environment->EnvironmentViewGet();
		imageInfos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		// Binding 2: opaque depth guide (read-only depth layout while GI runs).
		imageInfos[2].sampler = m_GiCompositeDepthView != VK_NULL_HANDLE ? m_GiSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[2].imageView = m_GiCompositeDepthView != VK_NULL_HANDLE ? m_GiCompositeDepthView : m_Environment->EnvironmentViewGet();
		imageInfos[2].imageLayout = m_GiCompositeDepthView != VK_NULL_HANDLE
			? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
			: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkWriteDescriptorSet writes[3]{};
		for (uint32_t i = 0; i < 3; ++i)
		{
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = m_GiCompositeDescriptorSet;
			writes[i].dstBinding = i;
			writes[i].dstArrayElement = 0;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[i].pImageInfo = &imageInfos[i];
		}
		vkUpdateDescriptorSets(m_Renderer.LogicalDeviceGet(), 3, writes, 0, nullptr);
	}

	void ViewportResources::GiDescriptorUpdate()
	{
		if (m_GiDescriptorSet == VK_NULL_HANDLE || !m_Environment || !m_Environment->IsValid())
			return;

		// bindings: 0 G-buffer normal/roughness, 1 albedo/metallic, 2 occlusion/flags,
		// 3 main depth, 4 SSAO. Placeholder environment views keep the set valid
		// while the viewport targets are being recreated.
		VkDescriptorImageInfo imageInfos[5]{};
		VkWriteDescriptorSet writes[5]{};
		const VkImageView views[5] = {
			m_GbNormalView != VK_NULL_HANDLE ? m_GbNormalView : m_Environment->EnvironmentViewGet(),
			m_GbAlbedoView != VK_NULL_HANDLE ? m_GbAlbedoView : m_Environment->EnvironmentViewGet(),
			m_GbOcclusionView != VK_NULL_HANDLE ? m_GbOcclusionView : m_Environment->EnvironmentViewGet(),
			m_DepthSampleView != VK_NULL_HANDLE ? m_DepthSampleView : m_Environment->EnvironmentViewGet(),
			m_AoView != VK_NULL_HANDLE ? m_AoView : m_Environment->EnvironmentViewGet()
		};
		const VkSampler samplers[5] = {
			m_GiSampler != VK_NULL_HANDLE ? m_GiSampler : m_Environment->EnvironmentSamplerGet(),
			m_GiSampler != VK_NULL_HANDLE ? m_GiSampler : m_Environment->EnvironmentSamplerGet(),
			m_GiSampler != VK_NULL_HANDLE ? m_GiSampler : m_Environment->EnvironmentSamplerGet(),
			m_DepthSampleView != VK_NULL_HANDLE ? m_DepthSampleSampler : m_Environment->EnvironmentSamplerGet(),
			m_AoView != VK_NULL_HANDLE ? m_AoSampler : m_Environment->EnvironmentSamplerGet()
		};
		for (uint32_t i = 0; i < 5; ++i)
		{
			imageInfos[i].sampler = samplers[i];
			imageInfos[i].imageView = views[i];
			imageInfos[i].imageLayout = (i == 3 && m_DepthSampleView != VK_NULL_HANDLE)
				? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
				: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = m_GiDescriptorSet;
			writes[i].dstBinding = i;
			writes[i].dstArrayElement = 0;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[i].pImageInfo = &imageInfos[i];
		}
		vkUpdateDescriptorSets(m_Renderer.LogicalDeviceGet(), 5, writes, 0, nullptr);
	}

	void ViewportResources::SceneColorDescriptorUpdate()
	{
		if (m_SceneDescriptorSet == VK_NULL_HANDLE || m_SceneColorView == VK_NULL_HANDLE ||
			m_SceneColorSampler == VK_NULL_HANDLE)
			return;

		VkDescriptorImageInfo imageInfo{};
		imageInfo.sampler = m_SceneColorSampler;
		imageInfo.imageView = m_SceneColorView;
		imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_SceneDescriptorSet;
		write.dstBinding = 1;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.pImageInfo = &imageInfo;
		vkUpdateDescriptorSets(m_Renderer.LogicalDeviceGet(), 1, &write, 0, nullptr);
	}

	void ViewportResources::SceneEnvironmentBindingsUpdate()
	{
		if (m_SceneDescriptorSet == VK_NULL_HANDLE || !m_Environment || !m_Environment->IsValid())
			return;

		// Binding 2: shadow map; bindings 7/8: SSAO and opaque depth. Until the
		// viewport renderer creates those targets, bind the environment texture so
		// every descriptor stays valid.
		VkDescriptorImageInfo imageInfos[7]{};
		VkWriteDescriptorSet writes[7]{};

		imageInfos[0].sampler = m_ShadowView != VK_NULL_HANDLE ? m_ShadowSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[0].imageView = m_ShadowView != VK_NULL_HANDLE ? m_ShadowView : m_Environment->EnvironmentViewGet();
		imageInfos[1].sampler = m_Environment->CubeSamplerGet();
		imageInfos[1].imageView = m_Environment->IrradianceViewGet();
		imageInfos[2].sampler = m_Environment->CubeSamplerGet();
		imageInfos[2].imageView = m_Environment->PrefilteredViewGet();
		imageInfos[3].sampler = m_Environment->BrdfSamplerGet();
		imageInfos[3].imageView = m_Environment->BrdfViewGet();
		imageInfos[4].sampler = m_Environment->EnvironmentSamplerGet();
		imageInfos[4].imageView = m_Environment->EnvironmentViewGet();
		imageInfos[5].sampler = m_AoView != VK_NULL_HANDLE ? m_AoSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[5].imageView = m_AoView != VK_NULL_HANDLE ? m_AoView : m_Environment->EnvironmentViewGet();
		imageInfos[6].sampler = m_DepthSampleView != VK_NULL_HANDLE ? m_DepthSampleSampler : m_Environment->EnvironmentSamplerGet();
		imageInfos[6].imageView = m_DepthSampleView != VK_NULL_HANDLE ? m_DepthSampleView : m_Environment->EnvironmentViewGet();

		for (uint32_t i = 0; i < 7; ++i)
		{
			imageInfos[i].imageLayout = (i == 6 && m_DepthSampleView != VK_NULL_HANDLE)
				? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
				: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = m_SceneDescriptorSet;
			writes[i].dstBinding = i + 2;
			writes[i].dstArrayElement = 0;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[i].pImageInfo = &imageInfos[i];
		}
		vkUpdateDescriptorSets(m_Renderer.LogicalDeviceGet(), 7, writes, 0, nullptr);
	}

	void ViewportResources::UpdateSceneUniforms(const Scene& scene, const glm::vec3& cameraPosition,
		const glm::mat4& viewProjection, const ShadowFrameData& shadow, const AoFrameData& ao, const GiFrameData& gi)
	{
		if (!m_SceneUniformMapped)
			return;

		const Registry& registry = scene.RegistryGet();
		SceneUniforms sceneUniforms{};
		sceneUniforms.CameraPosition = glm::vec4(cameraPosition, 1.0f);
		sceneUniforms.AmbientColor = glm::vec4(0.25f, 0.25f, 0.25f, 1.0f);
		sceneUniforms.ViewProjection = viewProjection;
		sceneUniforms.ShadowViewProjection = shadow.ViewProjection;
		sceneUniforms.ShadowParams = glm::vec4(
			shadow.Enabled ? 1.0f : 0.0f, shadow.DepthBias, shadow.NormalBias, shadow.TexelSize);
		sceneUniforms.InverseViewProjection = glm::inverse(viewProjection);
		sceneUniforms.AoParams = glm::vec4(
			ao.Enabled ? 1.0f : 0.0f, ao.Radius, ao.Bias, ao.Intensity);
		sceneUniforms.GiParams = glm::vec4(gi.MaxDistance, gi.Intensity, 0.0f, 0.0f);
		if (m_Environment && m_Environment->IsValid())
		{
			sceneUniforms.EnvironmentParams = glm::vec4(
				1.0f, m_Environment->PrefilteredMaxLodGet(), m_Environment->IntensityGet(), 0.0f);
		}
		int lightCount = 0;
		registry.EachEntity([&](EntityId entity) {
			const auto* light = registry.TryGet<LightComponent>(entity);
			if (!light || lightCount >= static_cast<int>(MaxDirectionalLights))
				return;

			glm::vec3 direction = light->Direction;
			const float length = glm::length(direction);
			direction = length > 0.000001f ? direction / length : glm::vec3(0.0f, -1.0f, 0.0f);
			sceneUniforms.Lights[lightCount].DirectionAndIntensity = glm::vec4(direction, light->Intensity);
			sceneUniforms.Lights[lightCount].Color = glm::vec4(light->Color, 1.0f);
			++lightCount;
		});
		sceneUniforms.LightCount.x = lightCount;
		std::memcpy(m_SceneUniformMapped, &sceneUniforms, sizeof(sceneUniforms));
		(void)vmaFlushAllocation(m_Renderer.AllocatorGet(), m_SceneUniformAllocation, 0, sizeof(sceneUniforms));
	}

	VkDescriptorSet ViewportResources::DefaultSkinDescriptorGet()
	{
		if (!EnsureDefaultSkinResource())
			return VK_NULL_HANDLE;
		return m_DefaultSkinSet;
	}

	VkDescriptorSet ViewportResources::SkinDescriptorGet(EntityId entity, AssetId mesh, AssetId skeleton,
		const std::vector<glm::mat4>& matrices)
	{
		if (matrices.empty())
			return VK_NULL_HANDLE;
		SkinResource& resource = SkinResourceGet(SkinCacheKey{ entity, mesh, skeleton },
			static_cast<std::uint32_t>(matrices.size()));
		if (resource.DescriptorSet == VK_NULL_HANDLE)
			return VK_NULL_HANDLE;
		UploadSkinMatrices(resource, matrices);
		return resource.DescriptorSet;
	}

	bool ViewportResources::EnsureDefaultSkinResource()
	{
		if (m_DefaultSkinSet != VK_NULL_HANDLE)
			return true;
		if (m_DescriptorPool == VK_NULL_HANDLE)
			return false;

		VmaAllocator allocator = m_Renderer.AllocatorGet();
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = sizeof(glm::mat4);
		bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mappedInfo{};
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
			&m_DefaultSkinBuffer, &m_DefaultSkinAllocation, &mappedInfo),
			"vmaCreateBuffer (default skin palette)");
		const glm::mat4 identity(1.0f);
		std::memcpy(mappedInfo.pMappedData, &identity, sizeof(identity));
		(void)vmaFlushAllocation(allocator, m_DefaultSkinAllocation, 0, sizeof(identity));

		const VkDevice device = m_Renderer.LogicalDeviceGet();
		VkDescriptorSetAllocateInfo setInfo{};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		setInfo.descriptorPool = m_DescriptorPool;
		setInfo.descriptorSetCount = 1;
		setInfo.pSetLayouts = &m_SkinningSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &setInfo, &m_DefaultSkinSet),
			"vkAllocateDescriptorSets (default skin)");

		VkDescriptorBufferInfo bufferBinding{ m_DefaultSkinBuffer, 0, sizeof(glm::mat4) };
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_DefaultSkinSet;
		write.dstBinding = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		write.pBufferInfo = &bufferBinding;
		vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
		return true;
	}

	ViewportResources::SkinResource& ViewportResources::SkinResourceGet(
		const SkinCacheKey& key, std::uint32_t jointCount)
	{
		SkinResource& resource = m_SkinResources[key];
		if (resource.DescriptorSet != VK_NULL_HANDLE && resource.Capacity >= jointCount)
			return resource;
		if (m_DescriptorPool == VK_NULL_HANDLE)
			return resource;

		VmaAllocator allocator = m_Renderer.AllocatorGet();
		if (resource.Buffer != VK_NULL_HANDLE)
		{
			vkDeviceWaitIdle(m_Renderer.LogicalDeviceGet());
			vmaDestroyBuffer(allocator, resource.Buffer, resource.Allocation);
			resource = {};
		}

		resource.Capacity = (std::max)(jointCount, std::uint32_t{ 256 });
		const VkDeviceSize bufferSize = static_cast<VkDeviceSize>(resource.Capacity) * sizeof(glm::mat4);
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = bufferSize;
		bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mappedInfo{};
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
			&resource.Buffer, &resource.Allocation, &mappedInfo), "vmaCreateBuffer (skin palette)");
		resource.Mapped = mappedInfo.pMappedData;

		const VkDevice device = m_Renderer.LogicalDeviceGet();
		VkDescriptorSetAllocateInfo setInfo{};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		setInfo.descriptorPool = m_DescriptorPool;
		setInfo.descriptorSetCount = 1;
		setInfo.pSetLayouts = &m_SkinningSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &setInfo, &resource.DescriptorSet),
			"vkAllocateDescriptorSets (skin palette)");

		VkDescriptorBufferInfo bufferBinding{ resource.Buffer, 0, bufferSize };
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = resource.DescriptorSet;
		write.dstBinding = 0;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		write.pBufferInfo = &bufferBinding;
		vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
		return resource;
	}

	void ViewportResources::UploadSkinMatrices(SkinResource& resource,
		const std::vector<glm::mat4>& matrices)
	{
		if (!resource.Mapped || matrices.size() > resource.Capacity)
			return;
		const std::size_t bytes = matrices.size() * sizeof(glm::mat4);
		std::memcpy(resource.Mapped, matrices.data(), bytes);
		(void)vmaFlushAllocation(m_Renderer.AllocatorGet(), resource.Allocation, 0, bytes);
	}

	VkDescriptorSet ViewportResources::MaterialDescriptorGet(EntityId entity, AssetId materialId,
		const MaterialAsset* materialOverride, const AssetRegistry& assets)
	{
		MaterialAsset fallbackMaterial;
		const MaterialAsset* materialAsset = materialOverride ? materialOverride : assets.MaterialTryGet(materialId);
		if (!materialAsset)
			materialAsset = &fallbackMaterial;

		// Non-overridden materials stay shared by material ID; overrides own a per-entity set.
		const MaterialCacheKey cacheKey{ materialOverride ? entity : InvalidEntityId, materialId };
		if (auto it = m_MaterialResources.find(cacheKey); it != m_MaterialResources.end())
		{
			MaterialResourceUpdate(it->second, *materialAsset, assets, false);
			return it->second.DescriptorSet;
		}
		if (m_DescriptorPool == VK_NULL_HANDLE)
			return VK_NULL_HANDLE;

		VmaAllocator allocator = m_Renderer.AllocatorGet();
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = sizeof(MaterialUniforms);
		bufferInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
			VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mappedInfo{};
		VkBuffer uniformBuffer = VK_NULL_HANDLE;
		VmaAllocation uniformAllocation = VK_NULL_HANDLE;
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
			&uniformBuffer, &uniformAllocation, &mappedInfo), "vmaCreateBuffer (material uniform)");

		const VkDevice device = m_Renderer.LogicalDeviceGet();
		VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
		VkDescriptorSetAllocateInfo setInfo{};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		setInfo.descriptorPool = m_DescriptorPool;
		setInfo.descriptorSetCount = 1;
		setInfo.pSetLayouts = &m_MaterialSetLayout;
		CheckVulkan(vkAllocateDescriptorSets(device, &setInfo, &descriptorSet),
			"vkAllocateDescriptorSets (material)");

		MaterialResource resource{};
		resource.DescriptorSet = descriptorSet;
		resource.UniformBuffer = uniformBuffer;
		resource.UniformAllocation = uniformAllocation;
		resource.UniformMapped = mappedInfo.pMappedData;
		auto [stored, inserted] = m_MaterialResources.emplace(cacheKey, resource);
		(void)inserted;
		MaterialResourceUpdate(stored->second, *materialAsset, assets, true);
		return descriptorSet;
	}

	void ViewportResources::MaterialResourceUpdate(MaterialResource& resource, const MaterialAsset& material,
		const AssetRegistry& assets, bool rewriteAll)
	{
		auto resolveTexture = [&](AssetId textureId) -> AssetId {
			if (textureId == INVALID_ASSET_ID)
				return INVALID_ASSET_ID;
			const TextureAsset* texture = assets.TextureTryGet(textureId);
			if (!texture || texture->view == VK_NULL_HANDLE || texture->sampler == VK_NULL_HANDLE)
				return INVALID_ASSET_ID;
			return textureId;
		};

		std::array<AssetId, MaterialTextureCount> textureIds{};
		for (std::size_t slot = 0; slot < MaterialTextureCount; ++slot)
			textureIds[slot] = resolveTexture(material.TextureIds[slot]);

		MaterialUniforms uniforms{};
		uniforms.BaseColorFactor = material.baseColorFactor;
		uniforms.SpecularColorFactor = glm::vec4(material.specularColorFactor, material.specularFactor);
		uniforms.SheenColorFactor = glm::vec4(material.sheenColorFactor, material.sheenRoughnessFactor);
		uniforms.AttenuationColor = glm::vec4(material.attenuationColor, material.attenuationDistance);
		uniforms.EmissiveFactor = glm::vec4(material.emissiveFactor * material.emissiveStrength, material.occlusionStrength);
		uniforms.IridescenceParams = glm::vec4(material.iridescenceFactor, material.iridescenceIor,
			material.iridescenceThicknessMin, material.iridescenceThicknessMax);
		uniforms.DiffuseTransmissionColor = glm::vec4(material.diffuseTransmissionColorFactor, material.subsurfaceFactor);
		uniforms.MetallicFactor = material.metallicFactor;
		uniforms.RoughnessFactor = material.roughnessFactor;
		uniforms.ClearcoatFactor = material.clearcoatFactor;
		uniforms.ClearcoatRoughness = material.clearcoatRoughnessFactor;
		uniforms.AnisotropyFactor = material.anisotropyFactor;
		uniforms.AnisotropyRotation = material.anisotropyRotation;
		uniforms.TransmissionFactor = material.transmissionFactor;
		uniforms.IOR = material.ior;
		uniforms.ThicknessFactor = material.thicknessFactor;
		uniforms.Dispersion = material.dispersion;
		uniforms.NormalScale = material.normalScale;
		uniforms.AlphaCutoff = material.alphaCutoff;
		uniforms.AlphaMode = static_cast<int>(material.alphaMode);
		uniforms.Unlit = material.unlit ? 1 : 0;
		uniforms.TextureFlags = 0;
		for (std::size_t slot = 0; slot < MaterialTextureCount; ++slot)
		{
			if (textureIds[slot] != INVALID_ASSET_ID)
				uniforms.TextureFlags |= 1 << slot;
			const MaterialUvTransform& uv = material.TextureTransforms[slot];
			uniforms.TextureUv[slot] = glm::vec4(uv.Offset, uv.Scale);
			uniforms.TextureUvParams[slot] = glm::vec4(uv.Rotation, static_cast<float>(uv.TexCoord), 0.0f, 0.0f);
		}

		const bool uniformsChanged = rewriteAll ||
			std::memcmp(&resource.Uniforms, &uniforms, sizeof(uniforms)) != 0;
		if (uniformsChanged && resource.UniformMapped)
		{
			std::memcpy(resource.UniformMapped, &uniforms, sizeof(uniforms));
			(void)vmaFlushAllocation(m_Renderer.AllocatorGet(), resource.UniformAllocation, 0, sizeof(uniforms));
			resource.Uniforms = uniforms;
		}

		const bool texturesChanged = resource.TextureIds != textureIds;
		if (!rewriteAll && !texturesChanged)
			return;

		const TextureAsset& defaultTexture = assets.DefaultTextureGet();
		VkDescriptorImageInfo imageInfos[MaterialTextureCount]{};
		VkWriteDescriptorSet writes[MaterialBindingCount]{};
		uint32_t writeCount = 0;
		for (std::size_t slot = 0; slot < MaterialTextureCount; ++slot)
		{
			const TextureAsset* texture = textureIds[slot] != INVALID_ASSET_ID
				? assets.TextureTryGet(textureIds[slot])
				: &defaultTexture;
			if (!texture)
				texture = &defaultTexture;
			imageInfos[slot].sampler = texture->sampler;
			imageInfos[slot].imageView = texture->view;
			imageInfos[slot].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			VkWriteDescriptorSet& write = writes[writeCount++];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = resource.DescriptorSet;
			write.dstBinding = MaterialTextureBindingGet(static_cast<MaterialTextureSlot>(slot));
			write.dstArrayElement = 0;
			write.descriptorCount = 1;
			write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			write.pImageInfo = &imageInfos[slot];
		}

		VkDescriptorBufferInfo bufferInfo{ resource.UniformBuffer, 0, sizeof(MaterialUniforms) };
		if (rewriteAll)
		{
			VkWriteDescriptorSet& write = writes[writeCount++];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = resource.DescriptorSet;
			write.dstBinding = 3;
			write.dstArrayElement = 0;
			write.descriptorCount = 1;
			write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			write.pBufferInfo = &bufferInfo;
		}

		vkUpdateDescriptorSets(m_Renderer.LogicalDeviceGet(), writeCount, writes, 0, nullptr);
		resource.TextureIds = textureIds;
	}

	void ViewportResources::Destroy()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		if (device != VK_NULL_HANDLE)
			vkDeviceWaitIdle(device);

		DestroyMaterialResources();
		DestroySkinResources();
		if (m_SceneUniformBuffer != VK_NULL_HANDLE)
		{
			vmaDestroyBuffer(allocator, m_SceneUniformBuffer, m_SceneUniformAllocation);
			m_SceneUniformBuffer = VK_NULL_HANDLE;
			m_SceneUniformAllocation = VK_NULL_HANDLE;
			m_SceneUniformMapped = nullptr;
		}
		if (m_DescriptorPool != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorPool(device, m_DescriptorPool, nullptr);
			m_DescriptorPool = VK_NULL_HANDLE;
		}
		m_SceneDescriptorSet = VK_NULL_HANDLE;
		m_GiDescriptorSet = VK_NULL_HANDLE;
		m_GiCompositeDescriptorSet = VK_NULL_HANDLE;
		m_SceneSetLayout = VK_NULL_HANDLE;
		m_MaterialSetLayout = VK_NULL_HANDLE;
		m_SkinningSetLayout = VK_NULL_HANDLE;
		m_GiSetLayout = VK_NULL_HANDLE;
		m_GiCompositeSetLayout = VK_NULL_HANDLE;
	}

	void ViewportResources::DestroyMaterialResources()
	{
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		for (auto& entry : m_MaterialResources)
		{
			MaterialResource& resource = entry.second;
			if (resource.UniformBuffer != VK_NULL_HANDLE)
				vmaDestroyBuffer(allocator, resource.UniformBuffer, resource.UniformAllocation);
		}
		m_MaterialResources.clear();
	}

	void ViewportResources::DestroySkinResources()
	{
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		for (auto& [key, resource] : m_SkinResources)
		{
			if (resource.Buffer != VK_NULL_HANDLE)
				vmaDestroyBuffer(allocator, resource.Buffer, resource.Allocation);
		}
		m_SkinResources.clear();
		if (m_DefaultSkinBuffer != VK_NULL_HANDLE)
		{
			vmaDestroyBuffer(allocator, m_DefaultSkinBuffer, m_DefaultSkinAllocation);
			m_DefaultSkinBuffer = VK_NULL_HANDLE;
			m_DefaultSkinAllocation = VK_NULL_HANDLE;
		}
		m_DefaultSkinSet = VK_NULL_HANDLE;
	}
}
