#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <cstdint>
#include <vector>

namespace Rune
{
	class Renderer;

	// Image-based lighting environment. An equirectangular HDR sky is baked into
	// split-sum IBL inputs: a diffuse irradiance cube, a GGX-prefiltered radiance
	// cube (one mip per roughness step) and the BRDF integration LUT. The bake runs
	// once on the CPU at creation; the GPU samples the resulting textures.
	class EnvironmentMap
	{
	public:
		explicit EnvironmentMap(Renderer& renderer);
		~EnvironmentMap();
		EnvironmentMap(const EnvironmentMap&) = delete;
		EnvironmentMap& operator=(const EnvironmentMap&) = delete;

		bool Create();
		void Destroy();
		bool IsValid() const;

		VkImageView EnvironmentViewGet() const { return m_EnvView; }
		VkSampler EnvironmentSamplerGet() const { return m_EnvSampler; }
		VkImageView IrradianceViewGet() const { return m_IrradianceView; }
		VkImageView PrefilteredViewGet() const { return m_PrefilteredView; }
		VkImageView BrdfViewGet() const { return m_BrdfView; }
		VkSampler CubeSamplerGet() const { return m_CubeSampler; }
		VkSampler BrdfSamplerGet() const { return m_BrdfSampler; }
		float PrefilteredMaxLodGet() const { return static_cast<float>(PrefilteredMipLevels - 1); }
		float IntensityGet() const { return m_Intensity; }

		struct UploadLayer
		{
			std::uint32_t Mip = 0;
			std::uint32_t Layer = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::vector<std::uint8_t> Bytes;
		};

	private:
		bool LoadSource(std::vector<float>& rgba, std::uint32_t& width, std::uint32_t& height) const;
		bool CreateImage(std::uint32_t width, std::uint32_t height, std::uint32_t mipLevels, std::uint32_t layers,
			VkFormat format, VkImage& image, VmaAllocation& allocation, VkImageView& view);
		bool CreateSampler(VkFilter filter, VkSamplerAddressMode addressU, VkSamplerAddressMode addressV,
			float maxLod, VkSampler& sampler);
		bool UploadImage(VkImage image, std::uint32_t mipLevels, std::uint32_t layers,
			const std::vector<UploadLayer>& uploadLayers);
		void DestroyImage(VkImage& image, VmaAllocation& allocation, VkImageView& view);

		Renderer& m_Renderer;
		float m_Intensity = 1.0f;
		VkImage m_EnvImage = VK_NULL_HANDLE;
		VmaAllocation m_EnvAllocation = VK_NULL_HANDLE;
		VkImageView m_EnvView = VK_NULL_HANDLE;
		VkSampler m_EnvSampler = VK_NULL_HANDLE;
		VkImage m_IrradianceImage = VK_NULL_HANDLE;
		VmaAllocation m_IrradianceAllocation = VK_NULL_HANDLE;
		VkImageView m_IrradianceView = VK_NULL_HANDLE;
		VkImage m_PrefilteredImage = VK_NULL_HANDLE;
		VmaAllocation m_PrefilteredAllocation = VK_NULL_HANDLE;
		VkImageView m_PrefilteredView = VK_NULL_HANDLE;
		VkImage m_BrdfImage = VK_NULL_HANDLE;
		VmaAllocation m_BrdfAllocation = VK_NULL_HANDLE;
		VkImageView m_BrdfView = VK_NULL_HANDLE;
		VkSampler m_CubeSampler = VK_NULL_HANDLE;
		VkSampler m_BrdfSampler = VK_NULL_HANDLE;

		static constexpr std::uint32_t IrradianceSize = 32;
		static constexpr std::uint32_t PrefilteredSize = 64;
		static constexpr std::uint32_t PrefilteredMipLevels = 5;
		static constexpr std::uint32_t BrdfSize = 64;
	};
}
