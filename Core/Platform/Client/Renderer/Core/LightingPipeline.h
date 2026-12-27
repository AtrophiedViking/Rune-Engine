#pragma once
#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include "Assets/AssetTypes.h"
#include <array>
#include <cstdint>
#include <cstddef>

namespace Rune
{
	class Renderer;
	class SwapchainResources;

	enum class LightingMethod : uint32_t
	{
		Unlit = 0,
		Lambert,
		BlinnPhong,
		PBR,
		FullBSDF,
		Count
	};

	const char* LightingMethodName(LightingMethod method);

	static constexpr uint32_t MaxDirectionalLights = 8;

	struct MeshPushConstants
	{
		glm::mat4 Model{ 1.0f };
		glm::mat4 ViewProjection{ 1.0f };
	};
	static_assert(sizeof(MeshPushConstants) == 128, "Mesh push constants must fit the 128-byte Vulkan minimum");

	struct MaterialUniforms
	{
		glm::vec4 BaseColorFactor{ 1.0f };
		glm::vec4 SpecularColorFactor{ 1.0f };   // rgb: KHR_materials_specular color, a: specular factor
		glm::vec4 SheenColorFactor{ 0.0f };      // rgb: sheen color, w: sheen roughness
		glm::vec4 AttenuationColor{ 1.0f };      // rgb: volume attenuation color, w: attenuation distance (0 = none)
		glm::vec4 EmissiveFactor{ 0.0f };        // rgb: emissive factor * emissive strength, w: occlusion strength
		glm::vec4 IridescenceParams{ 0.0f };     // x: factor, y: ior, z: thickness min (nm), w: thickness max (nm)
		glm::vec4 DiffuseTransmissionColor{ 1.0f }; // rgb: diffuse transmission color, w: diffuse transmission factor

		float MetallicFactor = 1.0f;
		float RoughnessFactor = 1.0f;
		float ClearcoatFactor = 0.0f;
		float ClearcoatRoughness = 0.0f;
		float AnisotropyFactor = 0.0f;
		float AnisotropyRotation = 0.0f;
		float TransmissionFactor = 0.0f;
		float IOR = 1.5f;
		float ThicknessFactor = 0.0f;
		float Dispersion = 0.0f;
		float NormalScale = 1.0f;
		float AlphaCutoff = 0.5f;
		int TextureFlags = 0; // bit i: MaterialTextureSlot i has a texture bound
		int AlphaMode = 0;    // MaterialAlphaMode value; matches GLSL constants
		int Unlit = 0;        // KHR_materials_unlit
		int Padding = 0;
		// Per-slot KHR_texture_transform: xy = offset, zw = scale.
		glm::vec4 TextureUv[MaterialTextureCount]{};
		// Per-slot parameters: x = rotation (radians), y = TEXCOORD set (0 or 1).
		glm::vec4 TextureUvParams[MaterialTextureCount]{};
	};
	static_assert(offsetof(MaterialUniforms, SpecularColorFactor) == 16, "Specular color offset must match std140");
	static_assert(offsetof(MaterialUniforms, SheenColorFactor) == 32, "Sheen color offset must match std140");
	static_assert(offsetof(MaterialUniforms, AttenuationColor) == 48, "Attenuation color offset must match std140");
	static_assert(offsetof(MaterialUniforms, EmissiveFactor) == 64, "Emissive factor offset must match std140");
	static_assert(offsetof(MaterialUniforms, IridescenceParams) == 80, "Iridescence offset must match std140");
	static_assert(offsetof(MaterialUniforms, DiffuseTransmissionColor) == 96, "Diffuse transmission offset must match std140");
	static_assert(offsetof(MaterialUniforms, MetallicFactor) == 112, "Metallic factor offset must match std140");
	static_assert(offsetof(MaterialUniforms, TextureFlags) == 160, "Texture flags offset must match std140");
	static_assert(offsetof(MaterialUniforms, AlphaMode) == 164, "Alpha mode offset must match std140");
	static_assert(offsetof(MaterialUniforms, TextureUv) == 176, "Texture UV offset must match std140");
	static_assert(offsetof(MaterialUniforms, TextureUvParams) == 480, "Texture UV params offset must match std140");
	static_assert(sizeof(MaterialUniforms) == 784, "Material uniform buffer layout must match std140");

	struct DirectionalLightUniform
	{
		glm::vec4 DirectionAndIntensity{ 0.0f, -1.0f, 0.0f, 1.0f };
		glm::vec4 Color{ 1.0f };
	};

	struct SceneUniforms
	{
		glm::vec4 CameraPosition{ 0.0f };
		glm::vec4 AmbientColor{ 0.25f, 0.25f, 0.25f, 1.0f };
		glm::ivec4 LightCount{ 0, 0, 0, 0 };
		DirectionalLightUniform Lights[MaxDirectionalLights]{};
		glm::mat4 ViewProjection{ 1.0f };
		glm::mat4 ShadowViewProjection{ 1.0f };
		// x: shadow map enabled, y: depth bias, z: normal bias, w: shadow map texel size
		glm::vec4 ShadowParams{ 0.0f };
		// x: IBL enabled, y: prefiltered max mip, z: environment intensity
		glm::vec4 EnvironmentParams{ 0.0f };
		glm::mat4 InverseViewProjection{ 1.0f };
		// x: SSAO enabled, y: world radius, z: bias, w: intensity
		glm::vec4 AoParams{ 0.0f };
		// x: GI max ray distance, y: GI intensity
		glm::vec4 GiParams{ 0.0f };
	};
	static_assert(sizeof(SceneUniforms) == 560, "Scene uniform buffer layout must match std140");
	static_assert(offsetof(DirectionalLightUniform, Color) == 16, "Light color offset must match std140");
	static_assert(offsetof(SceneUniforms, Lights) == 48, "Light array offset must match std140");
	static_assert(offsetof(SceneUniforms, ViewProjection) == 304, "View projection offset must match std140");
	static_assert(offsetof(SceneUniforms, ShadowViewProjection) == 368, "Shadow view projection offset must match std140");
	static_assert(offsetof(SceneUniforms, ShadowParams) == 432, "Shadow params offset must match std140");
	static_assert(offsetof(SceneUniforms, EnvironmentParams) == 448, "Environment params offset must match std140");
	static_assert(offsetof(SceneUniforms, InverseViewProjection) == 464, "Inverse view projection offset must match std140");
	static_assert(offsetof(SceneUniforms, AoParams) == 528, "AO params offset must match std140");
	static_assert(offsetof(SceneUniforms, GiParams) == 544, "GI params offset must match std140");

	// Per-frame SSAO inputs: hemisphere radius scales with the opaque scene extent.
	struct AoFrameData
	{
		float Radius = 0.1f;
		float Bias = 0.003f;
		float Intensity = 1.2f;
		bool Enabled = false;
	};

	// Per-frame screen-space GI inputs; ray distance scales with scene extent.
	struct GiFrameData
	{
		float MaxDistance = 6.0f;
		float Intensity = 1.0f;
	};

	// Per-frame shadow-map inputs computed by ViewportRenderer from the primary
	// directional light and the bounds of all shadow-casting meshes.
	struct ShadowFrameData
	{
		glm::mat4 ViewProjection{ 1.0f };
		float DepthBias = 0.0004f;
		float NormalBias = 0.0f;
		float TexelSize = 0.0f;
		bool Enabled = false;
	};

	// Lightweight owner of mesh-lighting graphics pipelines. Every method shares the
	// offscreen render pass and descriptor set layouts, so switching methods only
	// changes the bound graphics pipeline.
	class LightingPipeline
	{
	public:
		LightingPipeline(Renderer& renderer, const SwapchainResources& resources);
		~LightingPipeline();
		LightingPipeline(const LightingPipeline&) = delete;
		LightingPipeline& operator=(const LightingPipeline&) = delete;

		bool Create();
		void Destroy();

		bool IsValid() const { return m_RenderPass != VK_NULL_HANDLE && m_TransparentRenderPass != VK_NULL_HANDLE &&
			m_ShadowRenderPass != VK_NULL_HANDLE && m_DepthPrepassRenderPass != VK_NULL_HANDLE &&
			m_SsaoRenderPass != VK_NULL_HANDLE && m_PipelineLayout != VK_NULL_HANDLE; }
		VkRenderPass RenderPassGet() const { return m_RenderPass; }
		VkRenderPass TransparentRenderPassGet() const { return m_TransparentRenderPass; }
		VkRenderPass ShadowRenderPassGet() const { return m_ShadowRenderPass; }
		VkRenderPass DepthPrepassRenderPassGet() const { return m_DepthPrepassRenderPass; }
		VkRenderPass SsaoRenderPassGet() const { return m_SsaoRenderPass; }
		VkRenderPass GiRenderPassGet() const { return m_GiRenderPass; }
		VkRenderPass GiRawRenderPassGet() const { return m_GiRawRenderPass; }
		VkFormat DepthFormatGet() const { return m_DepthFormat; }
		VkFormat ShadowDepthFormatGet() const { return m_ShadowFormat; }
		VkFormat AoFormatGet() const { return m_AoFormat; }
		VkFormat GiRawFormatGet() const { return m_GiRawFormat; }
		VkFormat GbNormalFormatGet() const { return m_GbNormalFormat; }
		VkFormat GbAlbedoFormatGet() const { return m_GbAlbedoFormat; }
		VkFormat GbOcclusionFormatGet() const { return m_GbOcclusionFormat; }
		VkPipelineLayout LayoutGet() const { return m_PipelineLayout; }
		VkPipelineLayout GiLayoutGet() const { return m_GiPipelineLayout; }
		VkPipelineLayout GiCompositeLayoutGet() const { return m_GiCompositePipelineLayout; }
		VkDescriptorSetLayout GiSetLayoutGet() const { return m_GiSetLayout; }
		VkDescriptorSetLayout GiCompositeSetLayoutGet() const { return m_GiCompositeSetLayout; }
		VkDescriptorSetLayout SceneSetLayoutGet() const { return m_SceneSetLayout; }
		VkDescriptorSetLayout MaterialSetLayoutGet() const { return m_MaterialSetLayout; }
		VkDescriptorSetLayout SkinningSetLayoutGet() const { return m_SkinningSetLayout; }

		enum class CullMode : std::uint8_t
		{
			Back = 0,
			Front = 1,
			None = 2,
		};

		enum class Pass : std::uint8_t
		{
			Opaque = 0, // opaque render pass, depth test + write, no blending
			Solid = 1,  // transparent render pass, opaque replace with depth test + write (transmissive materials)
			Blend = 2,  // transparent render pass, alpha blending, depth test without write
		};

		// Default opaque, back-face-culled pipeline for a lighting method.
		VkPipeline PipelineGet(LightingMethod method) const;
		// Solid and Blend pipelines render in the post-refraction pass and sample the scene
		// color snapshot. Solid covers transmissive materials (alpha 1, depth test + write);
		// Blend covers alpha-blended materials (alpha blending without depth writes). Both are
		// drawn together back-to-front, refreshing the snapshot between refracting layers.
		VkPipeline PipelineGet(LightingMethod method, Pass pass, CullMode cullMode) const;
		// Depth-only directional shadow casters (alpha-masked fragments are discarded).
		VkPipeline ShadowPipelineGet(CullMode cullMode) const;
		// Depth prepass for the main render target (same casters as the opaque pass).
		VkPipeline DepthPrepassPipelineGet(CullMode cullMode) const;
		// Fullscreen SSAO evaluation from the main depth buffer.
		VkPipeline SsaoPipelineGet() const { return m_SsaoPipeline; }
		// Fullscreen screen-space global illumination + reflections (raw pass, then additive composite).
		VkPipeline GiPipelineGet() const { return m_GiPipeline; }
		VkPipeline GiCompositePipelineGet() const { return m_GiCompositePipeline; }
		// Fullscreen environment background drawn at the start of the opaque pass.
		VkPipeline SkyPipelineGet() const { return m_SkyPipeline; }

	private:
		static constexpr std::size_t VariantCount = static_cast<std::size_t>(LightingMethod::Count) * 3u * 3u;
		static constexpr std::size_t VariantIndex(LightingMethod method, Pass pass, CullMode cullMode)
		{
			return (static_cast<std::size_t>(method) * 3u + static_cast<std::size_t>(pass)) * 3u +
				static_cast<std::size_t>(cullMode);
		}

		bool CreateRenderPass(VkRenderPass& renderPass, bool loadExisting, VkImageLayout colorFinalLayout);
		bool CreateShadowRenderPass();
		bool CreateDepthPrepassRenderPass();
		bool CreateSsaoRenderPass();
		bool CreateGiRenderPass();
		bool CreateGiRawRenderPass();
		bool CreateDescriptorLayouts();
		bool CreateGraphicsPipeline(LightingMethod method, Pass pass, CullMode cullMode,
			VkShaderModule vertexModule, VkShaderModule fragmentModule);
		bool CreateDepthOnlyPipelines(VkShaderModule vertexModule, VkRenderPass renderPass,
			std::array<VkPipeline, 3>& pipelines, const char* label);
		bool CreateSkyPipeline();
		bool CreateSsaoPipeline();
		bool CreateGiPipeline();
		bool CreateGiCompositePipeline();

		Renderer& m_Renderer;
		VkFormat m_ColorFormat = VK_FORMAT_B8G8R8A8_UNORM;
		VkFormat m_DepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
		VkFormat m_ShadowFormat = VK_FORMAT_D32_SFLOAT;
		VkFormat m_AoFormat = VK_FORMAT_R8_UNORM;
		VkFormat m_GiRawFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkFormat m_GbNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkFormat m_GbAlbedoFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		VkFormat m_GbOcclusionFormat = VK_FORMAT_R8G8B8A8_UNORM;

		VkRenderPass m_RenderPass = VK_NULL_HANDLE;
		VkRenderPass m_TransparentRenderPass = VK_NULL_HANDLE;
		VkRenderPass m_ShadowRenderPass = VK_NULL_HANDLE;
		VkRenderPass m_DepthPrepassRenderPass = VK_NULL_HANDLE;
		VkRenderPass m_SsaoRenderPass = VK_NULL_HANDLE;
		VkRenderPass m_GiRenderPass = VK_NULL_HANDLE;
		VkRenderPass m_GiRawRenderPass = VK_NULL_HANDLE;
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_GiPipelineLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_GiCompositePipelineLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SceneSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_MaterialSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SkinningSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_GiSetLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_GiCompositeSetLayout = VK_NULL_HANDLE;
		std::array<VkPipeline, VariantCount> m_Pipelines{};
		std::array<VkPipeline, 3> m_ShadowPipelines{};
		std::array<VkPipeline, 3> m_DepthPrepassPipelines{};
		VkPipeline m_SkyPipeline = VK_NULL_HANDLE;
		VkPipeline m_SsaoPipeline = VK_NULL_HANDLE;
		VkPipeline m_GiPipeline = VK_NULL_HANDLE;
		VkPipeline m_GiCompositePipeline = VK_NULL_HANDLE;
	};
}
