#include "EnvironmentMap.h"
#include "../VulkanRenderer.h"
#include "log/log.h"
#include <stb_image.h>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace Rune
{
	namespace
	{
		constexpr std::uint32_t ProceduralWidth = 512;
		constexpr std::uint32_t ProceduralHeight = 256;
		constexpr std::uint32_t IrradianceSamples = 128;
		constexpr std::uint32_t PrefilteredSamples = 64;
		constexpr std::uint32_t BrdfSamples = 128;
		const float Pi = 3.14159265358979323846f;

		std::uint16_t FloatToHalf(float value)
		{
			std::uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			const std::uint32_t sign = (bits >> 16) & 0x8000u;
			const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
			std::uint32_t mantissa = bits & 0x7FFFFFu;
			if (((bits >> 23) & 0xFFu) == 0xFFu)
				return static_cast<std::uint16_t>(sign | 0x7C00u | (mantissa ? 0x200u : 0u));
			if (exponent >= 31)
				return static_cast<std::uint16_t>(sign | 0x7BFFu);
			if (exponent <= 0)
			{
				if (exponent < -10)
					return static_cast<std::uint16_t>(sign);
				mantissa |= 0x800000u;
				const int shift = 14 - exponent;
				return static_cast<std::uint16_t>(sign | (mantissa >> shift));
			}
			return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13));
		}

		void HalfWrite(std::vector<std::uint8_t>& bytes, float value)
		{
			const std::uint16_t half = FloatToHalf(value);
			bytes.push_back(static_cast<std::uint8_t>(half & 0xFFu));
			bytes.push_back(static_cast<std::uint8_t>(half >> 8));
		}

		float RadicalInverseVdC(std::uint32_t bits)
		{
			bits = (bits << 16u) | (bits >> 16u);
			bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
			bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
			bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
			bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
			return static_cast<float>(bits) * 2.3283064365386963e-10f;
		}

		glm::vec3 CubeDirection(std::uint32_t face, float u, float v)
		{
			switch (face)
			{
			case 0: return glm::vec3(1.0f, -v, -u);
			case 1: return glm::vec3(-1.0f, -v, u);
			case 2: return glm::vec3(u, 1.0f, v);
			case 3: return glm::vec3(u, -1.0f, -v);
			case 4: return glm::vec3(u, -v, 1.0f);
			default: return glm::vec3(-u, -v, -1.0f);
			}
		}

		void BasisFromNormal(const glm::vec3& normal, glm::vec3& tangent, glm::vec3& bitangent)
		{
			const glm::vec3 helper = std::abs(normal.x) > 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
			tangent = glm::normalize(glm::cross(helper, normal));
			bitangent = glm::cross(normal, tangent);
		}

		glm::vec3 SampleEquirect(const std::vector<float>& rgba, std::uint32_t width, std::uint32_t height,
			const glm::vec3& direction)
		{
			const float u = std::atan2(direction.z, direction.x) / (2.0f * Pi) + 0.5f;
			const float v = std::acos(std::clamp(direction.y, -1.0f, 1.0f)) / Pi;
			const float fx = u * static_cast<float>(width) - 0.5f;
			const float fy = v * static_cast<float>(height) - 0.5f;
			const int x0 = static_cast<int>(std::floor(fx));
			const int y0 = static_cast<int>(std::floor(fy));
			const float tx = fx - static_cast<float>(x0);
			const float ty = fy - static_cast<float>(y0);
			auto wrapX = [width](int x) {
				const int w = static_cast<int>(width);
				return ((x % w) + w) % w;
			};
			auto clampY = [height](int y) {
				return std::clamp(y, 0, static_cast<int>(height) - 1);
			};
			auto texel = [&](int x, int y) {
				const std::size_t index = (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4;
				return glm::vec3(rgba[index], rgba[index + 1], rgba[index + 2]);
			};
			const int xa = wrapX(x0);
			const int xb = wrapX(x0 + 1);
			const int ya = clampY(y0);
			const int yb = clampY(y0 + 1);
			const glm::vec3 top = glm::mix(texel(xa, ya), texel(xb, ya), tx);
			const glm::vec3 bottom = glm::mix(texel(xa, yb), texel(xb, yb), tx);
			return glm::mix(top, bottom, ty);
		}

		glm::vec3 ImportanceSampleGGX(const glm::vec2& xi, float roughness, const glm::vec3& normal,
			const glm::vec3& tangent, const glm::vec3& bitangent)
		{
			const float a = roughness * roughness;
			if (a < 0.0001f)
				return normal;
			const float phi = 2.0f * Pi * xi.x;
			const float cosTheta = std::sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
			const float sinTheta = std::sqrt((std::max)(0.0f, 1.0f - cosTheta * cosTheta));
			const glm::vec3 local(sinTheta * std::cos(phi), sinTheta * std::sin(phi), cosTheta);
			return glm::normalize(tangent * local.x + bitangent * local.y + normal * local.z);
		}

		float GeometrySchlickGGX(float NdotV, float roughness)
		{
			const float r = roughness + 1.0f;
			const float k = (r * r) / 8.0f;
			return NdotV / (NdotV * (1.0f - k) + k);
		}

		float GeometrySmith(float NdotV, float NdotL, float roughness)
		{
			return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
		}

		void GenerateProceduralEnvironment(std::vector<float>& rgba, std::uint32_t width, std::uint32_t height)
		{
			rgba.assign(static_cast<std::size_t>(width) * height * 4, 0.0f);
			const glm::vec3 sunDirection = glm::normalize(glm::vec3(0.45f, 0.72f, 0.35f));
			const glm::vec3 zenithColor = glm::vec3(0.20f, 0.36f, 0.72f) * 0.9f;
			const glm::vec3 horizonColor = glm::vec3(0.78f, 0.82f, 0.90f) * 0.85f;
			const glm::vec3 groundColor(0.085f, 0.08f, 0.075f);
			for (std::uint32_t y = 0; y < height; ++y)
			{
				const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
				const float theta = v * Pi;
				for (std::uint32_t x = 0; x < width; ++x)
				{
					const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
					const float phi = (u - 0.5f) * 2.0f * Pi;
					const float sinTheta = std::sin(theta);
					const glm::vec3 direction(sinTheta * std::cos(phi), std::cos(theta), sinTheta * std::sin(phi));
					const float up = direction.y;
					glm::vec3 color;
					if (up >= 0.0f)
						color = glm::mix(horizonColor, zenithColor, std::pow(std::clamp(up, 0.0f, 1.0f), 0.55f));
					else
						color = glm::mix(horizonColor * 0.3f, groundColor, std::pow(std::clamp(-up, 0.0f, 1.0f), 0.4f));
					// A soft fill card opposite the sun keeps shadowed sides readable.
					const glm::vec3 fillDirection = glm::normalize(glm::vec3(-0.6f, 0.25f, -0.5f));
					const float fillCos = (std::max)(glm::dot(direction, fillDirection), 0.0f);
					color += glm::vec3(0.55f, 0.6f, 0.7f) * std::pow(fillCos, 8.0f) * 0.6f;
					const float sunCos = (std::max)(glm::dot(direction, sunDirection), 0.0f);
					color += glm::vec3(1.0f, 0.92f, 0.78f) * (std::pow(sunCos, 600.0f) * 45.0f + std::pow(sunCos, 24.0f) * 0.5f);
					const std::size_t index = (static_cast<std::size_t>(y) * width + x) * 4;
					rgba[index] = color.r;
					rgba[index + 1] = color.g;
					rgba[index + 2] = color.b;
					rgba[index + 3] = 1.0f;
				}
			}
		}

		std::vector<EnvironmentMap::UploadLayer> BuildIrradianceLayers(const std::vector<float>& source,
			std::uint32_t sourceWidth, std::uint32_t sourceHeight, std::uint32_t size)
		{
			std::vector<EnvironmentMap::UploadLayer> layers;
			layers.reserve(6);
			for (std::uint32_t face = 0; face < 6; ++face)
			{
				EnvironmentMap::UploadLayer layer;
				layer.Layer = face;
				layer.Width = size;
				layer.Height = size;
				layer.Bytes.reserve(static_cast<std::size_t>(size) * size * 8);
				for (std::uint32_t y = 0; y < size; ++y)
				{
					for (std::uint32_t x = 0; x < size; ++x)
					{
						const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
						const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
						const glm::vec3 normal = glm::normalize(CubeDirection(face, u, v));
						glm::vec3 tangent;
						glm::vec3 bitangent;
						BasisFromNormal(normal, tangent, bitangent);
						glm::vec3 sum(0.0f);
						for (std::uint32_t i = 0; i < IrradianceSamples; ++i)
						{
							// Cosine-weighted hemisphere sampling; the integral is
							// E = PI * average(L) with pdf = cos(theta) / PI.
							const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(IrradianceSamples));
							const float phi = 2.0f * Pi * RadicalInverseVdC(i);
							const float z = std::sqrt((std::max)(0.0f, 1.0f - r * r));
							const glm::vec3 direction = glm::normalize(
								tangent * (r * std::cos(phi)) + bitangent * (r * std::sin(phi)) + normal * z);
							sum += SampleEquirect(source, sourceWidth, sourceHeight, direction);
						}
						const glm::vec3 irradiance = sum * (Pi / static_cast<float>(IrradianceSamples));
						HalfWrite(layer.Bytes, irradiance.r);
						HalfWrite(layer.Bytes, irradiance.g);
						HalfWrite(layer.Bytes, irradiance.b);
						HalfWrite(layer.Bytes, 1.0f);
					}
				}
				layers.push_back(std::move(layer));
			}
			return layers;
		}

		std::vector<EnvironmentMap::UploadLayer> BuildPrefilteredLayers(const std::vector<float>& source,
			std::uint32_t sourceWidth, std::uint32_t sourceHeight, std::uint32_t baseSize, std::uint32_t mipLevels)
		{
			std::vector<EnvironmentMap::UploadLayer> layers;
			layers.reserve(static_cast<std::size_t>(mipLevels) * 6);
			for (std::uint32_t mip = 0; mip < mipLevels; ++mip)
			{
				const std::uint32_t size = (std::max)(baseSize >> mip, std::uint32_t{ 1 });
				const float roughness = static_cast<float>(mip) / static_cast<float>(mipLevels - 1);
				for (std::uint32_t face = 0; face < 6; ++face)
				{
					EnvironmentMap::UploadLayer layer;
					layer.Mip = mip;
					layer.Layer = face;
					layer.Width = size;
					layer.Height = size;
					layer.Bytes.reserve(static_cast<std::size_t>(size) * size * 8);
					for (std::uint32_t y = 0; y < size; ++y)
					{
						for (std::uint32_t x = 0; x < size; ++x)
						{
							const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
							const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
							const glm::vec3 normal = glm::normalize(CubeDirection(face, u, v));
							glm::vec3 tangent;
							glm::vec3 bitangent;
							BasisFromNormal(normal, tangent, bitangent);
							glm::vec3 sum(0.0f);
							float weightSum = 0.0f;
							for (std::uint32_t i = 0; i < PrefilteredSamples; ++i)
							{
								const glm::vec2 xi(
									(static_cast<float>(i) + 0.5f) / static_cast<float>(PrefilteredSamples),
									RadicalInverseVdC(i));
								const glm::vec3 half = ImportanceSampleGGX(xi, roughness, normal, tangent, bitangent);
								const glm::vec3 light = glm::normalize(2.0f * glm::dot(normal, half) * half - normal);
								const float NdotL = (std::max)(glm::dot(normal, light), 0.0f);
								if (NdotL > 0.0f)
								{
									sum += SampleEquirect(source, sourceWidth, sourceHeight, light) * NdotL;
									weightSum += NdotL;
								}
							}
							const glm::vec3 radiance = weightSum > 0.0f
								? sum / weightSum
								: SampleEquirect(source, sourceWidth, sourceHeight, normal);
							HalfWrite(layer.Bytes, radiance.r);
							HalfWrite(layer.Bytes, radiance.g);
							HalfWrite(layer.Bytes, radiance.b);
							HalfWrite(layer.Bytes, 1.0f);
						}
					}
					layers.push_back(std::move(layer));
				}
			}
			return layers;
		}

		std::vector<EnvironmentMap::UploadLayer> BuildBrdfLutLayers(std::uint32_t size)
		{
			EnvironmentMap::UploadLayer layer;
			layer.Width = size;
			layer.Height = size;
			layer.Bytes.reserve(static_cast<std::size_t>(size) * size * 4);
			for (std::uint32_t y = 0; y < size; ++y)
			{
				for (std::uint32_t x = 0; x < size; ++x)
				{
					const float NdotV = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
					const float roughness = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
					const glm::vec3 V(std::sqrt((std::max)(0.0f, 1.0f - NdotV * NdotV)), 0.0f, NdotV);
					const glm::vec3 N(0.0f, 0.0f, 1.0f);
					const glm::vec3 T(1.0f, 0.0f, 0.0f);
					const glm::vec3 B(0.0f, 1.0f, 0.0f);
					float scale = 0.0f;
					float bias = 0.0f;
					for (std::uint32_t i = 0; i < BrdfSamples; ++i)
					{
						const glm::vec2 xi(
							(static_cast<float>(i) + 0.5f) / static_cast<float>(BrdfSamples),
							RadicalInverseVdC(i));
						const glm::vec3 H = ImportanceSampleGGX(xi, roughness, N, T, B);
						const glm::vec3 L = glm::normalize(2.0f * glm::dot(V, H) * H - V);
						const float NdotL = (std::max)(L.z, 0.0f);
						const float NdotH = (std::max)(H.z, 0.0f);
						const float VdotH = (std::max)(glm::dot(V, H), 0.0f);
						if (NdotL > 0.0f)
						{
							const float G = GeometrySmith(NdotV, NdotL, roughness);
							const float GVis = G * VdotH / (std::max)(NdotH * NdotV, 0.0001f);
							const float Fc = std::pow(1.0f - VdotH, 5.0f);
							scale += (1.0f - Fc) * GVis;
							bias += Fc * GVis;
						}
					}
					HalfWrite(layer.Bytes, scale / static_cast<float>(BrdfSamples));
					HalfWrite(layer.Bytes, bias / static_cast<float>(BrdfSamples));
				}
			}
			std::vector<EnvironmentMap::UploadLayer> layers;
			layers.push_back(std::move(layer));
			return layers;
		}
	}

	EnvironmentMap::EnvironmentMap(Renderer& renderer) : m_Renderer(renderer)
	{
	}

	EnvironmentMap::~EnvironmentMap()
	{
		Destroy();
	}

	bool EnvironmentMap::IsValid() const
	{
		return m_EnvView != VK_NULL_HANDLE && m_EnvSampler != VK_NULL_HANDLE &&
			m_IrradianceView != VK_NULL_HANDLE && m_PrefilteredView != VK_NULL_HANDLE &&
			m_BrdfView != VK_NULL_HANDLE && m_CubeSampler != VK_NULL_HANDLE && m_BrdfSampler != VK_NULL_HANDLE;
	}

	bool EnvironmentMap::LoadSource(std::vector<float>& rgba, std::uint32_t& width, std::uint32_t& height) const
	{
		std::error_code ec;
		const std::filesystem::path folder = std::filesystem::current_path(ec) / "Assets" / "Environment";
		if (!ec && std::filesystem::is_directory(folder, ec))
		{
			std::vector<std::filesystem::path> candidates;
			for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
			{
				const std::string extension = entry.path().extension().string();
				if (entry.is_regular_file(ec) && (extension == ".hdr" || extension == ".HDR"))
					candidates.push_back(entry.path());
			}
			std::sort(candidates.begin(), candidates.end());
			if (!candidates.empty())
			{
				int decodedWidth = 0;
				int decodedHeight = 0;
				int channels = 0;
				float* pixels = stbi_loadf(candidates.front().string().c_str(), &decodedWidth, &decodedHeight, &channels, 3);
				if (pixels && decodedWidth > 0 && decodedHeight > 0)
				{
					width = static_cast<std::uint32_t>(decodedWidth);
					height = static_cast<std::uint32_t>(decodedHeight);
					rgba.assign(static_cast<std::size_t>(width) * height * 4, 1.0f);
					for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i)
					{
						rgba[i * 4] = pixels[i * 3];
						rgba[i * 4 + 1] = pixels[i * 3 + 1];
						rgba[i * 4 + 2] = pixels[i * 3 + 2];
					}
					stbi_image_free(pixels);
					RUNE_INFO("Environment map: loaded HDR '{}' ({}x{})", candidates.front().filename().string(), width, height);
					return true;
				}
				if (pixels)
					stbi_image_free(pixels);
				RUNE_WARN("Environment map: failed to decode '{}', using procedural sky", candidates.front().string());
			}
		}
		width = ProceduralWidth;
		height = ProceduralHeight;
		GenerateProceduralEnvironment(rgba, width, height);
		RUNE_INFO("Environment map: using procedural HDR sky ({}x{})", width, height);
		return true;
	}

	bool EnvironmentMap::CreateImage(std::uint32_t width, std::uint32_t height, std::uint32_t mipLevels,
		std::uint32_t layers, VkFormat format, VkImage& image, VmaAllocation& allocation, VkImageView& view)
	{
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		VkImageCreateInfo imageInfo{};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = format;
		imageInfo.extent = { width, height, 1 };
		imageInfo.mipLevels = mipLevels;
		imageInfo.arrayLayers = layers;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		imageInfo.flags = layers == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		if (vmaCreateImage(m_Renderer.AllocatorGet(), &imageInfo, &allocationInfo, &image, &allocation, nullptr) != VK_SUCCESS)
		{
			RUNE_ERROR("Environment map: failed to create image");
			image = VK_NULL_HANDLE;
			allocation = VK_NULL_HANDLE;
			return false;
		}

		VkImageViewCreateInfo viewInfo{};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = image;
		viewInfo.viewType = layers == 6 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = format;
		viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, layers };
		if (vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS)
		{
			RUNE_ERROR("Environment map: failed to create image view");
			vmaDestroyImage(m_Renderer.AllocatorGet(), image, allocation);
			image = VK_NULL_HANDLE;
			allocation = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool EnvironmentMap::CreateSampler(VkFilter filter, VkSamplerAddressMode addressU, VkSamplerAddressMode addressV,
		float maxLod, VkSampler& sampler)
	{
		VkSamplerCreateInfo samplerInfo{};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = filter;
		samplerInfo.minFilter = filter;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		samplerInfo.addressModeU = addressU;
		samplerInfo.addressModeV = addressV;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.minLod = 0.0f;
		samplerInfo.maxLod = maxLod;
		if (vkCreateSampler(m_Renderer.LogicalDeviceGet(), &samplerInfo, nullptr, &sampler) != VK_SUCCESS)
		{
			RUNE_ERROR("Environment map: failed to create sampler");
			sampler = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	bool EnvironmentMap::UploadImage(VkImage image, std::uint32_t mipLevels, std::uint32_t layers,
		const std::vector<UploadLayer>& uploadLayers)
	{
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		std::vector<VkDeviceSize> offsets(uploadLayers.size(), 0);
		VkDeviceSize totalSize = 0;
		for (std::size_t i = 0; i < uploadLayers.size(); ++i)
		{
			totalSize = (totalSize + 15) & ~static_cast<VkDeviceSize>(15);
			offsets[i] = totalSize;
			totalSize += uploadLayers[i].Bytes.size();
		}
		if (totalSize == 0)
			return false;

		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = totalSize;
		bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VkBuffer stagingBuffer = VK_NULL_HANDLE;
		VmaAllocation stagingAllocation = VK_NULL_HANDLE;
		VmaAllocationInfo mappedInfo{};
		if (vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo, &stagingBuffer, &stagingAllocation, &mappedInfo) != VK_SUCCESS)
			return false;
		auto* mapped = static_cast<std::uint8_t*>(mappedInfo.pMappedData);
		for (std::size_t i = 0; i < uploadLayers.size(); ++i)
		{
			if (!uploadLayers[i].Bytes.empty())
				std::memcpy(mapped + offsets[i], uploadLayers[i].Bytes.data(), uploadLayers[i].Bytes.size());
		}
		(void)vmaFlushAllocation(allocator, stagingAllocation, 0, totalSize);

		VkCommandBufferAllocateInfo allocateInfo{};
		allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocateInfo.commandPool = m_Renderer.CommandPoolGet();
		allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocateInfo.commandBufferCount = 1;
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		CheckVulkan(vkAllocateCommandBuffers(device, &allocateInfo, &commandBuffer), "Allocate environment upload command buffer");
		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		CheckVulkan(vkBeginCommandBuffer(commandBuffer, &beginInfo), "Begin environment upload command buffer");

		auto barrier = [&](VkImageLayout oldLayout, VkImageLayout newLayout,
			VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
			VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
			VkImageMemoryBarrier imageBarrier{};
			imageBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			imageBarrier.srcAccessMask = srcAccess;
			imageBarrier.dstAccessMask = dstAccess;
			imageBarrier.oldLayout = oldLayout;
			imageBarrier.newLayout = newLayout;
			imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			imageBarrier.image = image;
			imageBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, layers };
			vkCmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &imageBarrier);
		};

		barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);

		std::vector<VkBufferImageCopy> copies(uploadLayers.size());
		for (std::size_t i = 0; i < uploadLayers.size(); ++i)
		{
			const UploadLayer& layer = uploadLayers[i];
			copies[i] = {};
			copies[i].bufferOffset = offsets[i];
			copies[i].bufferRowLength = 0;
			copies[i].bufferImageHeight = 0;
			copies[i].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, layer.Mip, layer.Layer, 1 };
			copies[i].imageOffset = { 0, 0, 0 };
			copies[i].imageExtent = { layer.Width, layer.Height, 1 };
		}
		vkCmdCopyBufferToImage(commandBuffer, stagingBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			static_cast<uint32_t>(copies.size()), copies.data());

		barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);

		CheckVulkan(vkEndCommandBuffer(commandBuffer), "End environment upload command buffer");
		VkSubmitInfo submitInfo{};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &commandBuffer;
		CheckVulkan(vkQueueSubmit(m_Renderer.GraphicsQueueGet(), 1, &submitInfo, VK_NULL_HANDLE), "Submit environment upload");
		CheckVulkan(vkQueueWaitIdle(m_Renderer.GraphicsQueueGet()), "Wait for environment upload");
		vkFreeCommandBuffers(device, m_Renderer.CommandPoolGet(), 1, &commandBuffer);
		vmaDestroyBuffer(allocator, stagingBuffer, stagingAllocation);
		return true;
	}

	bool EnvironmentMap::Create()
	{
		if (IsValid())
			return true;
		Destroy();

		std::vector<float> source;
		std::uint32_t sourceWidth = 0;
		std::uint32_t sourceHeight = 0;
		if (!LoadSource(source, sourceWidth, sourceHeight))
			return false;

		const VkFormat floatFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		const VkFormat lutFormat = VK_FORMAT_R16G16_SFLOAT;
		if (!CreateImage(sourceWidth, sourceHeight, 1, 1, floatFormat, m_EnvImage, m_EnvAllocation, m_EnvView) ||
			!CreateImage(IrradianceSize, IrradianceSize, 1, 6, floatFormat, m_IrradianceImage, m_IrradianceAllocation, m_IrradianceView) ||
			!CreateImage(PrefilteredSize, PrefilteredSize, PrefilteredMipLevels, 6, floatFormat, m_PrefilteredImage, m_PrefilteredAllocation, m_PrefilteredView) ||
			!CreateImage(BrdfSize, BrdfSize, 1, 1, lutFormat, m_BrdfImage, m_BrdfAllocation, m_BrdfView))
		{
			Destroy();
			return false;
		}

		if (!CreateSampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0.0f, m_EnvSampler) ||
			!CreateSampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				PrefilteredMaxLodGet(), m_CubeSampler) ||
			!CreateSampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0.0f, m_BrdfSampler))
		{
			Destroy();
			return false;
		}

		std::vector<UploadLayer> envLayers;
		{
			UploadLayer layer;
			layer.Width = sourceWidth;
			layer.Height = sourceHeight;
			layer.Bytes.reserve(static_cast<std::size_t>(sourceWidth) * sourceHeight * 8);
			for (std::size_t i = 0; i < static_cast<std::size_t>(sourceWidth) * sourceHeight; ++i)
			{
				HalfWrite(layer.Bytes, source[i * 4]);
				HalfWrite(layer.Bytes, source[i * 4 + 1]);
				HalfWrite(layer.Bytes, source[i * 4 + 2]);
				HalfWrite(layer.Bytes, 1.0f);
			}
			envLayers.push_back(std::move(layer));
		}

		const bool uploaded = UploadImage(m_EnvImage, 1, 1, envLayers) &&
			UploadImage(m_IrradianceImage, 1, 6, BuildIrradianceLayers(source, sourceWidth, sourceHeight, IrradianceSize)) &&
			UploadImage(m_PrefilteredImage, PrefilteredMipLevels, 6,
				BuildPrefilteredLayers(source, sourceWidth, sourceHeight, PrefilteredSize, PrefilteredMipLevels)) &&
			UploadImage(m_BrdfImage, 1, 1, BuildBrdfLutLayers(BrdfSize));
		if (!uploaded)
		{
			RUNE_ERROR("Environment map: failed to upload IBL textures");
			Destroy();
			return false;
		}

		RUNE_INFO("Environment map ready: irradiance {}px, prefiltered {}px ({} mips), BRDF LUT {}px",
			IrradianceSize, PrefilteredSize, PrefilteredMipLevels, BrdfSize);
		return true;
	}

	void EnvironmentMap::DestroyImage(VkImage& image, VmaAllocation& allocation, VkImageView& view)
	{
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		if (view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(device, view, nullptr);
			view = VK_NULL_HANDLE;
		}
		if (image != VK_NULL_HANDLE)
		{
			vmaDestroyImage(m_Renderer.AllocatorGet(), image, allocation);
			image = VK_NULL_HANDLE;
			allocation = VK_NULL_HANDLE;
		}
	}

	void EnvironmentMap::Destroy()
	{
		const VkDevice device = m_Renderer.LogicalDeviceGet();
		if (device != VK_NULL_HANDLE)
		{
			vkDeviceWaitIdle(device);
			if (m_EnvSampler != VK_NULL_HANDLE)
			{
				vkDestroySampler(device, m_EnvSampler, nullptr);
				m_EnvSampler = VK_NULL_HANDLE;
			}
			if (m_CubeSampler != VK_NULL_HANDLE)
			{
				vkDestroySampler(device, m_CubeSampler, nullptr);
				m_CubeSampler = VK_NULL_HANDLE;
			}
			if (m_BrdfSampler != VK_NULL_HANDLE)
			{
				vkDestroySampler(device, m_BrdfSampler, nullptr);
				m_BrdfSampler = VK_NULL_HANDLE;
			}
		}
		DestroyImage(m_EnvImage, m_EnvAllocation, m_EnvView);
		DestroyImage(m_IrradianceImage, m_IrradianceAllocation, m_IrradianceView);
		DestroyImage(m_PrefilteredImage, m_PrefilteredAllocation, m_PrefilteredView);
		DestroyImage(m_BrdfImage, m_BrdfAllocation, m_BrdfView);
	}
}
