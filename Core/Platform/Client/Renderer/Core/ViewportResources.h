#pragma once
#include "Assets/AssetTypes.h"
#include "ECS/Entity.h"
#include "LightingPipeline.h"
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Rune
{
	class Renderer;
	class AssetRegistry;
	class Scene;
	class EnvironmentMap;

	// Owns viewport descriptor pools, scene uniforms, environment lighting, and
	// per-material/per-skin GPU resources. ViewportRenderer only handles render
	// targets and draw order.
	class ViewportResources
	{
	public:
		explicit ViewportResources(Renderer& renderer);
		~ViewportResources();

		bool Ensure(const LightingPipeline& lighting);
		void UpdateSceneUniforms(const Scene& scene, const glm::vec3& cameraPosition,
			const glm::mat4& viewProjection, const ShadowFrameData& shadow, const AoFrameData& ao, const GiFrameData& gi);
		void Destroy();

		VkDescriptorSet SceneDescriptorGet() const { return m_SceneDescriptorSet; }
		void SceneColorViewSet(VkImageView view, VkSampler sampler);
		void ShadowMapViewSet(VkImageView view, VkSampler sampler);
		void AoViewSet(VkImageView view, VkSampler sampler);
		void DepthTextureViewSet(VkImageView view, VkSampler sampler);
		// Clears cached render-target views before the viewport renderer destroys
		// them on resize, so interim descriptor updates never reference dead views.
		void ViewTargetsReset();
		VkDescriptorSet DefaultSkinDescriptorGet();
		VkDescriptorSet GiDescriptorGet() const { return m_GiDescriptorSet; }
		VkDescriptorSet GiCompositeDescriptorGet() const { return m_GiCompositeDescriptorSet; }
		void GiTargetsSet(VkImageView normalRough, VkImageView albedoMetal, VkImageView occlusion,
			VkImageView depthView, VkImageView aoView, VkSampler sampler);
		void GiOutputViewSet(VkImageView view, VkSampler sampler);
		void GiCompositeInputsSet(VkImageView normalRough, VkImageView depthView);
		VkDescriptorSet SkinDescriptorGet(EntityId entity, AssetId mesh, AssetId skeleton,
			const std::vector<glm::mat4>& matrices);
		VkDescriptorSet MaterialDescriptorGet(EntityId entity, AssetId materialId,
			const MaterialAsset* materialOverride, const AssetRegistry& assets);

	private:
		struct MaterialCacheKey
		{
			EntityId Entity = InvalidEntityId;
			AssetId Material = INVALID_ASSET_ID;
			bool operator==(const MaterialCacheKey&) const = default;
		};

		struct MaterialCacheKeyHash
		{
			std::size_t operator()(const MaterialCacheKey& key) const noexcept
			{
				const std::size_t h1 = std::hash<EntityId>{}(key.Entity);
				const std::size_t h2 = std::hash<AssetId>{}(key.Material);
				return h1 ^ (h2 + 0x9e3779b9u + (h1 << 6) + (h1 >> 2));
			}
		};

		struct MaterialResource
		{
			VkDescriptorSet DescriptorSet = VK_NULL_HANDLE;
			VkBuffer UniformBuffer = VK_NULL_HANDLE;
			VmaAllocation UniformAllocation = VK_NULL_HANDLE;
			void* UniformMapped = nullptr;
			MaterialUniforms Uniforms{};
			std::array<AssetId, MaterialTextureCount> TextureIds = InvalidMaterialTextureIds();
		};

		struct SkinCacheKey
		{
			EntityId Entity = InvalidEntityId;
			AssetId Mesh = INVALID_ASSET_ID;
			AssetId Skeleton = INVALID_ASSET_ID;
			bool operator==(const SkinCacheKey&) const = default;
		};

		struct SkinCacheKeyHash
		{
			std::size_t operator()(const SkinCacheKey& key) const noexcept
			{
				std::size_t h = std::hash<EntityId>{}(key.Entity);
				h ^= std::hash<AssetId>{}(key.Mesh) + 0x9e3779b9u + (h << 6) + (h >> 2);
				h ^= std::hash<AssetId>{}(key.Skeleton) + 0x9e3779b9u + (h << 6) + (h >> 2);
				return h;
			}
		};

		struct SkinResource
		{
			VkDescriptorSet DescriptorSet = VK_NULL_HANDLE;
			VkBuffer Buffer = VK_NULL_HANDLE;
			VmaAllocation Allocation = VK_NULL_HANDLE;
			void* Mapped = nullptr;
			std::uint32_t Capacity = 0;
		};

		bool EnsureDefaultSkinResource();
		SkinResource& SkinResourceGet(const SkinCacheKey& key, std::uint32_t jointCount);
		void UploadSkinMatrices(SkinResource& resource, const std::vector<glm::mat4>& matrices);
		void MaterialResourceUpdate(MaterialResource& resource, const MaterialAsset& material,
			const AssetRegistry& assets, bool rewriteAll);
		void SceneColorDescriptorUpdate();
		void SceneEnvironmentBindingsUpdate();
		void GiDescriptorUpdate();
		void GiCompositeDescriptorUpdate();
		void DestroyMaterialResources();
		void DestroySkinResources();

		Renderer& m_Renderer;
		VkDescriptorPool m_DescriptorPool = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SceneSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_MaterialSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SkinningSetLayout = VK_NULL_HANDLE;
		VkBuffer m_SceneUniformBuffer = VK_NULL_HANDLE;
		VmaAllocation m_SceneUniformAllocation = VK_NULL_HANDLE;
		void* m_SceneUniformMapped = nullptr;
		VkDescriptorSet m_SceneDescriptorSet = VK_NULL_HANDLE;
		VkImageView m_SceneColorView = VK_NULL_HANDLE;
		VkSampler m_SceneColorSampler = VK_NULL_HANDLE;
		VkImageView m_ShadowView = VK_NULL_HANDLE;
		VkSampler m_ShadowSampler = VK_NULL_HANDLE;
		VkImageView m_AoView = VK_NULL_HANDLE;
		VkSampler m_AoSampler = VK_NULL_HANDLE;
		VkImageView m_DepthSampleView = VK_NULL_HANDLE;
		VkSampler m_DepthSampleSampler = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_GiSetLayout = VK_NULL_HANDLE;
		VkDescriptorSet m_GiDescriptorSet = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_GiCompositeSetLayout = VK_NULL_HANDLE;
		VkDescriptorSet m_GiCompositeDescriptorSet = VK_NULL_HANDLE;
		VkImageView m_GiOutputView = VK_NULL_HANDLE;
		VkSampler m_GiOutputSampler = VK_NULL_HANDLE;
		VkImageView m_GiCompositeNormalView = VK_NULL_HANDLE;
		VkImageView m_GiCompositeDepthView = VK_NULL_HANDLE;
		VkImageView m_GbNormalView = VK_NULL_HANDLE;
		VkImageView m_GbAlbedoView = VK_NULL_HANDLE;
		VkImageView m_GbOcclusionView = VK_NULL_HANDLE;
		VkSampler m_GiSampler = VK_NULL_HANDLE;
		std::unique_ptr<EnvironmentMap> m_Environment;
		VkBuffer m_DefaultSkinBuffer = VK_NULL_HANDLE;
		VmaAllocation m_DefaultSkinAllocation = VK_NULL_HANDLE;
		VkDescriptorSet m_DefaultSkinSet = VK_NULL_HANDLE;
		std::unordered_map<MaterialCacheKey, MaterialResource, MaterialCacheKeyHash> m_MaterialResources;
		std::unordered_map<SkinCacheKey, SkinResource, SkinCacheKeyHash> m_SkinResources;
	};
}
