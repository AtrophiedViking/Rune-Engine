#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include "LightingPipeline.h"
#include "PhysicsDebugSettings.h"
#include "ECS/Entity.h"

namespace Rune
{
	class Renderer;
	class Scene;
	class AssetRegistry;
	class ColliderRenderer;
	class ViewportResources;

	struct ViewportCamera
	{
		glm::mat4 View{ 1.0f };
		glm::mat4 Projection{ 1.0f };      // Vulkan clip space for rendering
		glm::mat4 GizmoProjection{ 1.0f }; // OpenGL clip space for ImGuizmo
		glm::mat4 ViewProjection{ 1.0f };
		glm::vec3 Position{ 0.0f };
	};

	class ViewportRenderer
	{
	public:
		explicit ViewportRenderer(Renderer& renderer);
		~ViewportRenderer();
		ViewportRenderer(const ViewportRenderer&) = delete;
		ViewportRenderer& operator=(const ViewportRenderer&) = delete;

		bool Resize(std::uint32_t width, std::uint32_t height);
		// Pass a valid OnlyEntity to render just that mesh entity (used by the
		// isolated Rig Editor viewport); InvalidEntityId renders the whole scene.
		void Render(VkCommandBuffer commandBuffer, const Scene& scene,
			const AssetRegistry& assets, const ViewportCamera& camera,
			EntityId onlyEntity = InvalidEntityId);
		ViewportCamera SceneCameraGet(const Scene& scene, float aspectRatio) const;

		void LightingMethodSet(LightingMethod method) { m_LightingMethod = method; }
		LightingMethod LightingMethodGet() const { return m_LightingMethod; }
		void PhysicsDebugSettingsSet(const PhysicsDebugSettings& settings) { m_PhysicsDebugSettings = settings; }
		const PhysicsDebugSettings& PhysicsDebugSettingsGet() const { return m_PhysicsDebugSettings; }
		void GlobalIlluminationSet(bool enabled) { m_GlobalIllumination = enabled; }
		bool GlobalIlluminationGet() const { return m_GlobalIllumination; }

		bool IsValid() const { return m_Framebuffer != VK_NULL_HANDLE && m_TransparentFramebuffer != VK_NULL_HANDLE; }
		VkImageView ColorViewGet() const { return m_ColorView; }
		VkExtent2D ExtentGet() const { return m_Extent; }

	private:
		void DestroyResources();
		void TransitionImage(VkImage image, VkImageAspectFlags aspect,
			VkImageLayout oldLayout, VkImageLayout newLayout);

		Renderer& m_Renderer;
		VkExtent2D m_Extent{};
		VkFormat m_ColorFormat = VK_FORMAT_B8G8R8A8_UNORM;
		VkFormat m_DepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
		VkRenderPass m_RenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkRenderPass m_TransparentRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		LightingMethod m_LightingMethod = LightingMethod::PBR;
		PhysicsDebugSettings m_PhysicsDebugSettings;
		std::unique_ptr<ColliderRenderer> m_ColliderRenderer;
		std::unique_ptr<ViewportResources> m_Resources;

		VkImage m_ColorImage = VK_NULL_HANDLE;
		VmaAllocation m_ColorAllocation = VK_NULL_HANDLE;
		VkImageView m_ColorView = VK_NULL_HANDLE;
		VkImage m_DepthImage = VK_NULL_HANDLE;
		VmaAllocation m_DepthAllocation = VK_NULL_HANDLE;
		VkImageView m_DepthView = VK_NULL_HANDLE;
		VkFramebuffer m_Framebuffer = VK_NULL_HANDLE;
		VkFramebuffer m_TransparentFramebuffer = VK_NULL_HANDLE;
		// Copy of the opaque color target sampled by the transparent pass for refraction.
		VkImage m_SceneColorCopyImage = VK_NULL_HANDLE;
		VmaAllocation m_SceneColorCopyAllocation = VK_NULL_HANDLE;
		VkImageView m_SceneColorCopyView = VK_NULL_HANDLE;
		VkSampler m_SceneColorSampler = VK_NULL_HANDLE;
		// Directional shadow map rendered before the opaque pass and sampled by lit shaders.
		static constexpr std::uint32_t ShadowMapExtent = 2048;
		VkRenderPass m_ShadowRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkFormat m_ShadowFormat = VK_FORMAT_D32_SFLOAT;
		VkImage m_ShadowImage = VK_NULL_HANDLE;
		VmaAllocation m_ShadowAllocation = VK_NULL_HANDLE;
		VkImageView m_ShadowView = VK_NULL_HANDLE;
		VkSampler m_ShadowSampler = VK_NULL_HANDLE;
		VkFramebuffer m_ShadowFramebuffer = VK_NULL_HANDLE;
		// Depth prepass + SSAO targets: opaque depth is written first, AO is computed
		// from it, then the color passes load depth and sample the AO target.
		VkRenderPass m_DepthPrepassRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkFramebuffer m_DepthPrepassFramebuffer = VK_NULL_HANDLE;
		VkImageView m_DepthSampleView = VK_NULL_HANDLE;
		VkSampler m_DepthSampleSampler = VK_NULL_HANDLE;
		VkRenderPass m_SsaoRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkFormat m_AoFormat = VK_FORMAT_R8_UNORM;
		VkImage m_AoImage = VK_NULL_HANDLE;
		VmaAllocation m_AoAllocation = VK_NULL_HANDLE;
		VkImageView m_AoView = VK_NULL_HANDLE;
		VkSampler m_AoSampler = VK_NULL_HANDLE;
		VkFramebuffer m_SsaoFramebuffer = VK_NULL_HANDLE;
		// Opaque G-buffer (normal+roughness, albedo+metallic, occlusion+flags) and
		// the screen-space GI pass target that composites additive GI + reflections.
		VkRenderPass m_GiRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkFormat m_GbNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkFormat m_GbAlbedoFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkFormat m_GbOcclusionFormat = VK_FORMAT_R8G8B8A8_UNORM;
		VkImage m_GbNormalImage = VK_NULL_HANDLE;
		VmaAllocation m_GbNormalAllocation = VK_NULL_HANDLE;
		VkImageView m_GbNormalView = VK_NULL_HANDLE;
		VkImage m_GbAlbedoImage = VK_NULL_HANDLE;
		VmaAllocation m_GbAlbedoAllocation = VK_NULL_HANDLE;
		VkImageView m_GbAlbedoView = VK_NULL_HANDLE;
		VkImage m_GbOcclusionImage = VK_NULL_HANDLE;
		VmaAllocation m_GbOcclusionAllocation = VK_NULL_HANDLE;
		VkImageView m_GbOcclusionView = VK_NULL_HANDLE;
		VkSampler m_GiSampler = VK_NULL_HANDLE;
		VkFramebuffer m_GiFramebuffer = VK_NULL_HANDLE;
		// Raw (noisy) GI delta target, blurred by the additive composite pass.
		VkRenderPass m_GiRawRenderPass = VK_NULL_HANDLE; // Owned by the shared lighting pipeline
		VkFormat m_GiRawFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkImage m_GiImage = VK_NULL_HANDLE;
		VmaAllocation m_GiAllocation = VK_NULL_HANDLE;
		VkImageView m_GiView = VK_NULL_HANDLE;
		VkSampler m_GiOutputSampler = VK_NULL_HANDLE;
		VkFramebuffer m_GiRawFramebuffer = VK_NULL_HANDLE;
		bool m_GlobalIllumination = false;
		std::uint64_t m_AssetContentRevision = 0;
	};
}
