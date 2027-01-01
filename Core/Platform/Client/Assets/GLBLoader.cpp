#include "GLBLoader.h"
#include "ImageDecode.h"
#include "log/log.h"
#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <unordered_map>

namespace Rune
{
	namespace
	{
		using NodeParentMap = std::unordered_map<std::size_t, std::size_t>;

		glm::mat4 NodeLocalMatrix(const fastgltf::Node& node)
		{
			if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform))
			{
				const auto& t = trs->translation;
				const auto& r = trs->rotation;
				const auto& s = trs->scale;
				const glm::quat rotation(r.w(), r.x(), r.y(), r.z());
				return glm::translate(glm::mat4(1.0f), glm::vec3(t.x(), t.y(), t.z()))
					* glm::mat4_cast(rotation)
					* glm::scale(glm::mat4(1.0f), glm::vec3(s.x(), s.y(), s.z()));
			}

			if (const auto* matrix = std::get_if<fastgltf::math::fmat4x4>(&node.transform))
			{
				glm::mat4 result(1.0f);
				for (int c = 0; c < 4; ++c)
					for (int r = 0; r < 4; ++r)
						result[c][r] = matrix->col(static_cast<std::size_t>(c))[static_cast<std::size_t>(r)];
				return result;
			}

			return glm::mat4(1.0f);
		}

		void GeneratePrimitiveTangents(std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices,
			std::uint32_t vertexStart, std::uint32_t vertexCount,
			std::uint32_t firstIndex, std::uint32_t indexCount, const glm::vec3& fallbackNormal)
		{
			if (vertexCount == 0 || indexCount < 3)
				return;

			std::vector<glm::vec3> tangentAccum(vertexCount, glm::vec3(0.0f));
			std::vector<glm::vec3> bitangentAccum(vertexCount, glm::vec3(0.0f));
			const std::uint32_t triangleCount = indexCount / 3u;
			for (std::uint32_t triangle = 0; triangle < triangleCount; ++triangle)
			{
				const std::uint32_t base = firstIndex + triangle * 3u;
				if (base + 2u >= indices.size())
					break;
				const std::uint32_t i0 = indices[base] - vertexStart;
				const std::uint32_t i1 = indices[base + 1u] - vertexStart;
				const std::uint32_t i2 = indices[base + 2u] - vertexStart;
				if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
					continue;

				const Vertex& v0 = vertices[vertexStart + i0];
				const Vertex& v1 = vertices[vertexStart + i1];
				const Vertex& v2 = vertices[vertexStart + i2];
				const glm::vec3 edge1 = v1.position - v0.position;
				const glm::vec3 edge2 = v2.position - v0.position;
				const glm::vec2 delta1 = v1.texCoord - v0.texCoord;
				const glm::vec2 delta2 = v2.texCoord - v0.texCoord;
				const float det = delta1.x * delta2.y - delta2.x * delta1.y;
				if (std::abs(det) < 1e-12f)
					continue;
				const float invDet = 1.0f / det;
				const glm::vec3 tangent = (edge1 * delta2.y - edge2 * delta1.y) * invDet;
				const glm::vec3 bitangent = (edge2 * delta1.x - edge1 * delta2.x) * invDet;
				tangentAccum[i0] += tangent;
				tangentAccum[i1] += tangent;
				tangentAccum[i2] += tangent;
				bitangentAccum[i0] += bitangent;
				bitangentAccum[i1] += bitangent;
				bitangentAccum[i2] += bitangent;
			}

			for (std::uint32_t i = 0; i < vertexCount; ++i)
			{
				Vertex& vertex = vertices[vertexStart + i];
				const float normalLength = glm::dot(vertex.normal, vertex.normal);
				const glm::vec3 normal = normalLength > 1e-12f
					? vertex.normal / std::sqrt(normalLength)
					: fallbackNormal;
				// Gram-Schmidt removes the normal component left by per-triangle accumulation.
				glm::vec3 tangent = tangentAccum[i] - normal * glm::dot(normal, tangentAccum[i]);
				float tangentLength = glm::dot(tangent, tangent);
				if (tangentLength < 1e-12f)
				{
					const glm::vec3 helper = std::abs(normal.y) < 0.99f
						? glm::vec3(0.0f, 1.0f, 0.0f)
						: glm::vec3(1.0f, 0.0f, 0.0f);
					tangent = glm::normalize(glm::cross(helper, normal));
					vertex.tangent = glm::vec4(tangent, 1.0f);
					continue;
				}
				tangent /= std::sqrt(tangentLength);
				const float handedness = glm::dot(glm::cross(normal, tangent), bitangentAccum[i]) < 0.0f ? -1.0f : 1.0f;
				vertex.tangent = glm::vec4(tangent, handedness);
			}
		}

		bool ExtractDataSource(const fastgltf::Asset& asset, const fastgltf::DataSource& source,
			const std::filesystem::path& baseDir, std::vector<std::uint8_t>& out)
		{
			if (const auto* bufferView = std::get_if<fastgltf::sources::BufferView>(&source))
			{
				if (bufferView->bufferViewIndex >= asset.bufferViews.size())
					return false;
				const auto& view = asset.bufferViews[bufferView->bufferViewIndex];
				if (view.bufferIndex >= asset.buffers.size())
					return false;
				std::vector<std::uint8_t> bufferBytes;
				if (!ExtractDataSource(asset, asset.buffers[view.bufferIndex].data, baseDir, bufferBytes))
					return false;
				if (view.byteOffset > bufferBytes.size() || view.byteLength > bufferBytes.size() - view.byteOffset)
					return false;
				const auto begin = bufferBytes.begin() + static_cast<std::ptrdiff_t>(view.byteOffset);
				out.assign(begin, begin + static_cast<std::ptrdiff_t>(view.byteLength));
				return true;
			}
			if (const auto* array = std::get_if<fastgltf::sources::Array>(&source))
			{
				out.resize(array->bytes.size());
				if (!out.empty())
					std::memcpy(out.data(), array->bytes.data(), out.size());
				return true;
			}
			if (const auto* vector = std::get_if<fastgltf::sources::Vector>(&source))
			{
				out.resize(vector->bytes.size());
				if (!out.empty())
					std::memcpy(out.data(), vector->bytes.data(), out.size());
				return true;
			}
			if (const auto* byteView = std::get_if<fastgltf::sources::ByteView>(&source))
			{
				out.resize(byteView->bytes.size());
				if (!out.empty())
					std::memcpy(out.data(), byteView->bytes.data(), out.size());
				return true;
			}
			if (const auto* uri = std::get_if<fastgltf::sources::URI>(&source))
			{
				if (!uri->uri.isLocalPath())
					return false;
				const std::filesystem::path path = (baseDir / uri->uri.fspath()).lexically_normal();
				std::ifstream file(path, std::ios::binary | std::ios::ate);
				if (!file)
					return false;
				const std::streamoff fileSize = file.tellg();
				if (fileSize < 0 || uri->fileByteOffset > static_cast<std::size_t>(fileSize))
					return false;
				file.seekg(static_cast<std::streamoff>(uri->fileByteOffset));
				out.resize(static_cast<std::size_t>(fileSize) - uri->fileByteOffset);
				file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
				return file.good();
			}
			return false;
		}

		NodeParentMap NodeParentsBuild(const fastgltf::Asset& asset)
		{
			NodeParentMap parents;
			for (std::size_t nodeIndex = 0; nodeIndex < asset.nodes.size(); ++nodeIndex)
			{
				for (const std::size_t childIndex : asset.nodes[nodeIndex].children)
					parents[childIndex] = nodeIndex;
			}
			return parents;
		}

		std::vector<AssetId> LoadTextures(const fastgltf::Asset& asset,
			const std::filesystem::path& baseDir, LoadedModel& loaded)
		{
			std::vector<AssetId> localToLoaded(asset.textures.size(), INVALID_ASSET_ID);
			std::vector<AssetId> imageToLoaded(asset.images.size(), INVALID_ASSET_ID);

			for (std::size_t textureIndex = 0; textureIndex < asset.textures.size(); ++textureIndex)
			{
				const auto& gltfTexture = asset.textures[textureIndex];
				if (!gltfTexture.imageIndex.has_value())
					continue;

				const std::size_t imageIndex = gltfTexture.imageIndex.value();
				if (imageIndex >= asset.images.size())
					continue;

				if (imageToLoaded[imageIndex] == INVALID_ASSET_ID)
				{
					std::vector<std::uint8_t> encoded;
					if (ExtractDataSource(asset, asset.images[imageIndex].data, baseDir, encoded))
					{
						DecodedImage decoded;
						if (ImageDecodeFromMemory(encoded.data(), encoded.size(), decoded))
						{
							LoadedModel::Texture texture;
							texture.width = decoded.Width;
							texture.height = decoded.Height;
							texture.pixels = std::move(decoded.Pixels);
							loaded.textures.push_back(std::move(texture));
							imageToLoaded[imageIndex] = static_cast<AssetId>(loaded.textures.size() - 1);
						}
						else
						{
							RUNE_WARN("GLBLoad: failed to decode image {} for texture {}", imageIndex, textureIndex);
						}
					}
					else
					{
						RUNE_WARN("GLBLoad: failed to extract image {} for texture {}", imageIndex, textureIndex);
					}
				}
				localToLoaded[textureIndex] = imageToLoaded[imageIndex];
			}
			return localToLoaded;
		}

		// KHR_materials_pbrSpecularGlossiness appendix conversion: solve metallic from
		// diffuse (d) and specular (s) with d = c * (1 - m), s = 0.04 * (1 - m) + c * m.
		float SpecGlossMetallicSolve(float diffuse, float specular)
		{
			constexpr float DielectricSpecular = 0.04f;
			const float a = DielectricSpecular;
			const float b = diffuse + specular - 2.0f * DielectricSpecular;
			const float c = DielectricSpecular - specular;
			const float discriminant = b * b - 4.0f * a * c;
			if (discriminant < 0.0f)
				return specular > DielectricSpecular ? 1.0f : 0.0f;
			const float metallic = (-b + std::sqrt(discriminant)) / (2.0f * a);
			return std::clamp(metallic, 0.0f, 1.0f);
		}

		std::vector<AssetId> LoadMaterials(const fastgltf::Asset& asset,
			const std::vector<AssetId>& localToLoadedTexture, LoadedModel& loaded)
		{
			std::vector<AssetId> localToLoaded(asset.materials.size(), INVALID_ASSET_ID);
			for (std::size_t materialIndex = 0; materialIndex < asset.materials.size(); ++materialIndex)
			{
				const auto& gltfMaterial = asset.materials[materialIndex];
				MaterialAsset material;
				material.name = gltfMaterial.name;
				material.baseColorFactor = glm::vec4(
					static_cast<float>(gltfMaterial.pbrData.baseColorFactor[0]),
					static_cast<float>(gltfMaterial.pbrData.baseColorFactor[1]),
					static_cast<float>(gltfMaterial.pbrData.baseColorFactor[2]),
					static_cast<float>(gltfMaterial.pbrData.baseColorFactor[3]));
				material.metallicFactor = static_cast<float>(gltfMaterial.pbrData.metallicFactor);
				material.roughnessFactor = static_cast<float>(gltfMaterial.pbrData.roughnessFactor);
				material.alphaCutoff = static_cast<float>(gltfMaterial.alphaCutoff);
				material.doubleSided = gltfMaterial.doubleSided;
				switch (gltfMaterial.alphaMode)
				{
				case fastgltf::AlphaMode::Mask: material.alphaMode = MaterialAlphaMode::Mask; break;
				case fastgltf::AlphaMode::Blend: material.alphaMode = MaterialAlphaMode::Blend; break;
				default: material.alphaMode = MaterialAlphaMode::Opaque; break;
				}

				// Core emissive, occlusion and unlit material features.
				material.emissiveFactor = glm::vec3(
					static_cast<float>(gltfMaterial.emissiveFactor[0]),
					static_cast<float>(gltfMaterial.emissiveFactor[1]),
					static_cast<float>(gltfMaterial.emissiveFactor[2]));
				material.emissiveStrength = (std::max)(static_cast<float>(gltfMaterial.emissiveStrength), 0.0f);
				material.unlit = gltfMaterial.unlit;
				if (gltfMaterial.normalTexture)
					material.normalScale = static_cast<float>(gltfMaterial.normalTexture->scale);
				if (gltfMaterial.occlusionTexture)
					material.occlusionStrength = std::clamp(static_cast<float>(gltfMaterial.occlusionTexture->strength), 0.0f, 1.0f);

				if (gltfMaterial.specular)
				{
					material.specularFactor = std::clamp(static_cast<float>(gltfMaterial.specular->specularFactor), 0.0f, 1.0f);
					const auto& color = gltfMaterial.specular->specularColorFactor;
					material.specularColorFactor = glm::vec3(
						static_cast<float>(color[0]), static_cast<float>(color[1]), static_cast<float>(color[2]));
				}
				if (gltfMaterial.anisotropy)
				{
					material.anisotropyFactor = std::clamp(static_cast<float>(gltfMaterial.anisotropy->anisotropyStrength), 0.0f, 1.0f);
					material.anisotropyRotation = static_cast<float>(gltfMaterial.anisotropy->anisotropyRotation);
				}
				if (gltfMaterial.sheen)
				{
					const auto& color = gltfMaterial.sheen->sheenColorFactor;
					material.sheenColorFactor = glm::vec3(
						static_cast<float>(color[0]), static_cast<float>(color[1]), static_cast<float>(color[2]));
					material.sheenRoughnessFactor = std::clamp(static_cast<float>(gltfMaterial.sheen->sheenRoughnessFactor), 0.0f, 1.0f);
				}
				if (gltfMaterial.clearcoat)
				{
					material.clearcoatFactor = std::clamp(static_cast<float>(gltfMaterial.clearcoat->clearcoatFactor), 0.0f, 1.0f);
					material.clearcoatRoughnessFactor = std::clamp(static_cast<float>(gltfMaterial.clearcoat->clearcoatRoughnessFactor), 0.0f, 1.0f);
				}
				if (gltfMaterial.diffuseTransmission)
				{
					material.subsurfaceFactor = std::clamp(static_cast<float>(gltfMaterial.diffuseTransmission->diffuseTransmissionFactor), 0.0f, 1.0f);
					const auto& color = gltfMaterial.diffuseTransmission->diffuseTransmissionColorFactor;
					material.diffuseTransmissionColorFactor = glm::vec3(
						static_cast<float>(color[0]), static_cast<float>(color[1]), static_cast<float>(color[2]));
				}
				if (gltfMaterial.transmission)
					material.transmissionFactor = std::clamp(static_cast<float>(gltfMaterial.transmission->transmissionFactor), 0.0f, 1.0f);
				material.ior = std::clamp(static_cast<float>(gltfMaterial.ior), 1.0f, 3.0f);
				if (gltfMaterial.volume)
				{
					material.thicknessFactor = (std::max)(static_cast<float>(gltfMaterial.volume->thicknessFactor), 0.0f);
					const auto& attenuation = gltfMaterial.volume->attenuationColor;
					material.attenuationColor = glm::vec3(
						static_cast<float>(attenuation[0]), static_cast<float>(attenuation[1]), static_cast<float>(attenuation[2]));
					const float attenuationDistance = static_cast<float>(gltfMaterial.volume->attenuationDistance);
					material.attenuationDistance = std::isfinite(attenuationDistance) && attenuationDistance > 0.0f
						? attenuationDistance
						: 0.0f;
				}
				if (gltfMaterial.iridescence)
				{
					material.iridescenceFactor = std::clamp(static_cast<float>(gltfMaterial.iridescence->iridescenceFactor), 0.0f, 1.0f);
					material.iridescenceIor = std::clamp(static_cast<float>(gltfMaterial.iridescence->iridescenceIor), 1.0f, 2.333f);
					material.iridescenceThicknessMin = (std::max)(static_cast<float>(gltfMaterial.iridescence->iridescenceThicknessMinimum), 0.0f);
					material.iridescenceThicknessMax = (std::max)(static_cast<float>(gltfMaterial.iridescence->iridescenceThicknessMaximum), 0.0f);
				}
				material.dispersion = (std::max)(static_cast<float>(gltfMaterial.dispersion), 0.0f);

				// Legacy KHR_materials_pbrSpecularGlossiness converts to metallic-roughness
				// factors; specular-glossiness texture maps are not converted.
				const fastgltf::MaterialSpecularGlossiness* legacySpecGloss = gltfMaterial.specularGlossiness.get();
				if (legacySpecGloss)
				{
					const glm::vec3 diffuse(
						static_cast<float>(legacySpecGloss->diffuseFactor[0]),
						static_cast<float>(legacySpecGloss->diffuseFactor[1]),
						static_cast<float>(legacySpecGloss->diffuseFactor[2]));
					const glm::vec3 specular(
						static_cast<float>(legacySpecGloss->specularFactor[0]),
						static_cast<float>(legacySpecGloss->specularFactor[1]),
						static_cast<float>(legacySpecGloss->specularFactor[2]));
					const float metallic = (SpecGlossMetallicSolve(diffuse.r, specular.r) +
						SpecGlossMetallicSolve(diffuse.g, specular.g) +
						SpecGlossMetallicSolve(diffuse.b, specular.b)) / 3.0f;
					const glm::vec3 baseColor = metallic >= 0.999f
						? specular
						: diffuse / (std::max)(1.0f - metallic, 0.0001f);
					material.baseColorFactor = glm::vec4(baseColor, static_cast<float>(legacySpecGloss->diffuseFactor[3]));
					material.metallicFactor = metallic;
					material.roughnessFactor = std::clamp(1.0f - static_cast<float>(legacySpecGloss->glossinessFactor), 0.0f, 1.0f);
					if (legacySpecGloss->specularGlossinessTexture.has_value())
					{
						RUNE_WARN("GLBLoad: material '{}' uses specularGlossinessTexture; only the scalar specular-glossiness factors are converted",
							material.name);
					}
				}

				auto resolveTexture = [&](const auto& textureInfo, MaterialTextureSlot slot) {
					if (!textureInfo.has_value())
						return;
					const std::size_t slotIndex = MaterialTextureIndex(slot);
					const std::size_t textureIndex = textureInfo->textureIndex;
					if (textureIndex < localToLoadedTexture.size())
						material.TextureIds[slotIndex] = localToLoadedTexture[textureIndex];

					MaterialUvTransform uv;
					uv.TexCoord = textureInfo->texCoordIndex >= 1 ? 1 : 0;
					if (textureInfo->transform)
					{
						const fastgltf::TextureTransform& transform = *textureInfo->transform;
						uv.Offset = {
							static_cast<float>(transform.uvOffset[0]),
							static_cast<float>(transform.uvOffset[1]) };
						uv.Scale = {
							static_cast<float>(transform.uvScale[0]),
							static_cast<float>(transform.uvScale[1]) };
						uv.Rotation = static_cast<float>(transform.rotation);
						if (transform.texCoordIndex.has_value())
							uv.TexCoord = transform.texCoordIndex.value() >= 1 ? 1 : 0;
					}
					material.TextureTransforms[slotIndex] = uv;
				};

				resolveTexture(gltfMaterial.pbrData.baseColorTexture, MaterialTextureSlot::BaseColor);
				resolveTexture(gltfMaterial.pbrData.metallicRoughnessTexture, MaterialTextureSlot::MetallicRoughness);
				resolveTexture(gltfMaterial.normalTexture, MaterialTextureSlot::Normal);
				resolveTexture(gltfMaterial.occlusionTexture, MaterialTextureSlot::Occlusion);
				resolveTexture(gltfMaterial.emissiveTexture, MaterialTextureSlot::Emissive);
				if (legacySpecGloss)
					resolveTexture(legacySpecGloss->diffuseTexture, MaterialTextureSlot::BaseColor);
				if (gltfMaterial.specular)
				{
					resolveTexture(gltfMaterial.specular->specularTexture, MaterialTextureSlot::Specular);
					resolveTexture(gltfMaterial.specular->specularColorTexture, MaterialTextureSlot::SpecularColor);
				}
				if (gltfMaterial.clearcoat)
				{
					resolveTexture(gltfMaterial.clearcoat->clearcoatTexture, MaterialTextureSlot::Clearcoat);
					resolveTexture(gltfMaterial.clearcoat->clearcoatRoughnessTexture, MaterialTextureSlot::ClearcoatRoughness);
					resolveTexture(gltfMaterial.clearcoat->clearcoatNormalTexture, MaterialTextureSlot::ClearcoatNormal);
				}
				if (gltfMaterial.sheen)
				{
					resolveTexture(gltfMaterial.sheen->sheenColorTexture, MaterialTextureSlot::SheenColor);
					resolveTexture(gltfMaterial.sheen->sheenRoughnessTexture, MaterialTextureSlot::SheenRoughness);
				}
				if (gltfMaterial.anisotropy)
					resolveTexture(gltfMaterial.anisotropy->anisotropyTexture, MaterialTextureSlot::Anisotropy);
				if (gltfMaterial.transmission)
					resolveTexture(gltfMaterial.transmission->transmissionTexture, MaterialTextureSlot::Transmission);
				if (gltfMaterial.volume)
					resolveTexture(gltfMaterial.volume->thicknessTexture, MaterialTextureSlot::Thickness);
				if (gltfMaterial.diffuseTransmission)
				{
					resolveTexture(gltfMaterial.diffuseTransmission->diffuseTransmissionTexture, MaterialTextureSlot::DiffuseTransmission);
					resolveTexture(gltfMaterial.diffuseTransmission->diffuseTransmissionColorTexture, MaterialTextureSlot::DiffuseTransmissionColor);
				}
				if (gltfMaterial.iridescence)
				{
					resolveTexture(gltfMaterial.iridescence->iridescenceTexture, MaterialTextureSlot::Iridescence);
					resolveTexture(gltfMaterial.iridescence->iridescenceThicknessTexture, MaterialTextureSlot::IridescenceThickness);
				}

				loaded.materials.push_back(std::move(material));
				localToLoaded[materialIndex] = static_cast<AssetId>(loaded.materials.size() - 1);
			}
			return localToLoaded;
		}

		void LoadSkeletons(const fastgltf::Asset& asset, const NodeParentMap& nodeParents, LoadedModel& loaded)
		{
			for (std::size_t skinIndex = 0; skinIndex < asset.skins.size(); ++skinIndex)
			{
				const auto& gltfSkin = asset.skins[skinIndex];
				if (gltfSkin.joints.empty())
					continue;

				SkeletonAsset skeleton;
				skeleton.name = gltfSkin.name.empty() ? "Skeleton" : std::string(gltfSkin.name);
				skeleton.joints.resize(gltfSkin.joints.size());

				std::unordered_map<std::size_t, std::int32_t> jointByNode;
				for (std::size_t jointIndex = 0; jointIndex < gltfSkin.joints.size(); ++jointIndex)
					jointByNode.emplace(gltfSkin.joints[jointIndex], static_cast<std::int32_t>(jointIndex));

				std::vector<glm::mat4> inverseBindMatrices(gltfSkin.joints.size(), glm::mat4(1.0f));
				if (gltfSkin.inverseBindMatrices.has_value() &&
					gltfSkin.inverseBindMatrices.value() < asset.accessors.size())
				{
					const auto& accessor = asset.accessors[gltfSkin.inverseBindMatrices.value()];
					fastgltf::iterateAccessorWithIndex<glm::mat4>(asset, accessor,
						[&](const glm::mat4& matrix, std::size_t index) {
							if (index < inverseBindMatrices.size())
								inverseBindMatrices[index] = matrix;
						});
				}

				for (std::size_t jointIndex = 0; jointIndex < gltfSkin.joints.size(); ++jointIndex)
				{
					const std::size_t nodeIndex = gltfSkin.joints[jointIndex];
					if (nodeIndex >= asset.nodes.size())
						continue;

					const auto& node = asset.nodes[nodeIndex];
					SkeletonJoint& joint = skeleton.joints[jointIndex];
					joint.name = node.name.empty() ? "Joint_" + std::to_string(jointIndex) : std::string(node.name);
					joint.nodeIndex = static_cast<std::uint32_t>(nodeIndex);
					joint.localBind = NodeLocalMatrix(node);
					joint.inverseBind = inverseBindMatrices[jointIndex];

					// Find the nearest joint ancestor. Non-joint nodes between two
					// joints become part of the child's bind transform, while root
					// joints retain non-joint ancestor transforms for model space.
					std::vector<std::size_t> intermediates;
					std::int32_t parentJoint = -1;
					const auto parentIt = nodeParents.find(nodeIndex);
					std::size_t walk = parentIt != nodeParents.end() ? parentIt->second : nodeIndex;
					std::size_t guard = 0;
					while (parentIt != nodeParents.end() && walk != nodeIndex && guard++ < asset.nodes.size())
					{
						if (const auto jointIt = jointByNode.find(walk); jointIt != jointByNode.end())
						{
							parentJoint = jointIt->second;
							break;
						}
						intermediates.push_back(walk);
						const auto nextIt = nodeParents.find(walk);
						if (nextIt == nodeParents.end() || nextIt->second == walk)
							break;
						walk = nextIt->second;
					}

					if (parentJoint >= 0)
					{
						glm::mat4 relative(1.0f);
						for (auto it = intermediates.rbegin(); it != intermediates.rend(); ++it)
							relative *= NodeLocalMatrix(asset.nodes[*it]);
						relative *= NodeLocalMatrix(node);
						joint.localBind = relative;
						joint.parent = parentJoint;
					}
					else
					{
						glm::mat4 ancestor(1.0f);
						for (auto it = intermediates.rbegin(); it != intermediates.rend(); ++it)
							ancestor *= NodeLocalMatrix(asset.nodes[*it]);
						joint.rootBind = ancestor;
						joint.parent = -1;
					}
				}

				const std::size_t jointCount = skeleton.joints.size();
				skeleton.evaluationOrder.reserve(jointCount);
				std::vector<std::uint8_t> emitted(jointCount, 0);
				while (skeleton.evaluationOrder.size() < jointCount)
				{
					bool progressed = false;
					for (std::size_t jointIndex = 0; jointIndex < jointCount; ++jointIndex)
					{
						if (emitted[jointIndex])
							continue;
						const std::int32_t parent = skeleton.joints[jointIndex].parent;
						if (parent >= 0 && static_cast<std::size_t>(parent) < jointCount &&
							!emitted[static_cast<std::size_t>(parent)])
							continue;
						emitted[jointIndex] = 1;
						skeleton.evaluationOrder.push_back(static_cast<std::int32_t>(jointIndex));
						progressed = true;
					}
					if (!progressed)
					{
						for (std::size_t jointIndex = 0; jointIndex < jointCount; ++jointIndex)
						{
							if (!emitted[jointIndex])
							{
								emitted[jointIndex] = 1;
								skeleton.evaluationOrder.push_back(static_cast<std::int32_t>(jointIndex));
							}
						}
					}
				}
				loaded.skeletons.push_back(std::move(skeleton));
			}
		}

		void LoadAnimations(const fastgltf::Asset& asset, LoadedModel& loaded)
		{
			for (std::size_t animationIndex = 0; animationIndex < asset.animations.size(); ++animationIndex)
			{
				const auto& gltfAnimation = asset.animations[animationIndex];
				AnimationAsset animation;
				animation.name = gltfAnimation.name.empty()
					? "Animation_" + std::to_string(animationIndex)
					: std::string(gltfAnimation.name);

				auto readOutputValues = [&](const fastgltf::Accessor& accessor, std::vector<glm::vec4>& values) {
					values.assign(accessor.count, glm::vec4(0.0f));
					if (accessor.type == fastgltf::AccessorType::Vec4)
					{
						fastgltf::iterateAccessorWithIndex<glm::vec4>(asset, accessor,
							[&](const glm::vec4& value, std::size_t index) {
								if (index < values.size())
									values[index] = value;
							});
					}
					else if (accessor.type == fastgltf::AccessorType::Vec3)
					{
						fastgltf::iterateAccessorWithIndex<glm::vec3>(asset, accessor,
							[&](const glm::vec3& value, std::size_t index) {
								if (index < values.size())
									values[index] = glm::vec4(value, 0.0f);
							});
					}
				};

				for (const auto& gltfChannel : gltfAnimation.channels)
				{
					if (!gltfChannel.nodeIndex.has_value())
						continue;
					if (gltfChannel.samplerIndex >= gltfAnimation.samplers.size())
						continue;
					const auto& gltfSampler = gltfAnimation.samplers[gltfChannel.samplerIndex];
					if (gltfSampler.inputAccessor >= asset.accessors.size() ||
						gltfSampler.outputAccessor >= asset.accessors.size())
						continue;

					AnimationChannel channel;
					channel.nodeIndex = static_cast<std::uint32_t>(gltfChannel.nodeIndex.value());
					switch (gltfChannel.path)
					{
					case fastgltf::AnimationPath::Translation: channel.path = AnimationPath::Translation; break;
					case fastgltf::AnimationPath::Rotation: channel.path = AnimationPath::Rotation; break;
					case fastgltf::AnimationPath::Scale: channel.path = AnimationPath::Scale; break;
					default: continue;
					}
					switch (gltfSampler.interpolation)
					{
					case fastgltf::AnimationInterpolation::Step: channel.interpolation = AnimationInterpolation::Step; break;
					case fastgltf::AnimationInterpolation::CubicSpline:
						channel.interpolation = AnimationInterpolation::CubicSpline;
						break;
					default: channel.interpolation = AnimationInterpolation::Linear; break;
					}

					const auto& inputAccessor = asset.accessors[gltfSampler.inputAccessor];
					std::vector<float> times(inputAccessor.count, 0.0f);
					fastgltf::iterateAccessorWithIndex<float>(asset, inputAccessor,
						[&](float time, std::size_t index) {
							if (index < times.size())
								times[index] = time;
						});

					const auto& outputAccessor = asset.accessors[gltfSampler.outputAccessor];
					std::vector<glm::vec4> values;
					readOutputValues(outputAccessor, values);

					const std::size_t keyCount = (std::min)(times.size(),
						channel.interpolation == AnimationInterpolation::CubicSpline
						? values.size() / 3
						: values.size());
					channel.keyframes.resize(keyCount);
					for (std::size_t keyIndex = 0; keyIndex < keyCount; ++keyIndex)
					{
						AnimationKeyframe& keyframe = channel.keyframes[keyIndex];
						keyframe.time = times[keyIndex];
						if (channel.interpolation == AnimationInterpolation::CubicSpline)
						{
							keyframe.inTangent = values[keyIndex * 3];
							keyframe.value = values[keyIndex * 3 + 1];
							keyframe.outTangent = values[keyIndex * 3 + 2];
						}
						else
						{
							keyframe.value = values[keyIndex];
						}
						animation.duration = (std::max)(animation.duration, keyframe.time);
					}
					if (!channel.keyframes.empty())
						animation.channels.push_back(std::move(channel));
				}
				loaded.animations.push_back(std::move(animation));
			}
		}

		void LoadMeshes(const fastgltf::Asset& asset,
			const std::vector<AssetId>& localToLoadedMaterial, LoadedModel& loaded)
		{
			glm::vec3 modelBoundsMin(std::numeric_limits<float>::max());
			glm::vec3 modelBoundsMax(std::numeric_limits<float>::lowest());
			loaded.meshes.resize(asset.meshes.size());

			for (std::size_t meshIndex = 0; meshIndex < asset.meshes.size(); ++meshIndex)
			{
				const auto& gltfMesh = asset.meshes[meshIndex];
				LoadedModel::Mesh& loadedMesh = loaded.meshes[meshIndex];
				loadedMesh.name = gltfMesh.name.empty()
					? "Mesh " + std::to_string(meshIndex)
					: std::string(gltfMesh.name);

				std::vector<Vertex>& localVertices = loadedMesh.vertices;
				std::vector<std::uint32_t>& localIndices = loadedMesh.indices;
				glm::vec3 boundsMin(std::numeric_limits<float>::max());
				glm::vec3 boundsMax(std::numeric_limits<float>::lowest());

				for (const auto& primitive : gltfMesh.primitives)
				{
					if (primitive.type != fastgltf::PrimitiveType::Triangles)
						continue;

					const auto positionAttribute = primitive.findAttribute("POSITION");
					if (positionAttribute == primitive.attributes.end())
						continue;

					MeshPrimitive subPrimitive;
					subPrimitive.firstIndex = static_cast<std::uint32_t>(localIndices.size());
					const std::uint32_t vertexStartOffset = static_cast<std::uint32_t>(localVertices.size());
					if (primitive.materialIndex.has_value() &&
						primitive.materialIndex.value() < localToLoadedMaterial.size())
						subPrimitive.materialId = localToLoadedMaterial[primitive.materialIndex.value()];
					else
						subPrimitive.materialId = INVALID_ASSET_ID;

					const auto& positionAccessor = asset.accessors[positionAttribute->accessorIndex];
					const std::size_t vertexCount = positionAccessor.count;
					const Vertex defaultVertex{
						.position = glm::vec3(0.0f),
						.normal = glm::vec3(0.0f, 0.0f, 1.0f),
						.tangent = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f),
						.texCoord = glm::vec2(0.0f),
						.texCoord1 = glm::vec2(0.0f)
					};
					localVertices.resize(vertexStartOffset + vertexCount, defaultVertex);

					glm::vec3 primitiveBoundsMin(std::numeric_limits<float>::max());
					glm::vec3 primitiveBoundsMax(std::numeric_limits<float>::lowest());
					fastgltf::iterateAccessorWithIndex<glm::vec3>(asset, positionAccessor,
						[&](const glm::vec3& position, std::size_t index) {
							if (index >= vertexCount)
								return;
							localVertices[vertexStartOffset + index].position = position;
							boundsMin = glm::min(boundsMin, position);
							boundsMax = glm::max(boundsMax, position);
							primitiveBoundsMin = glm::min(primitiveBoundsMin, position);
							primitiveBoundsMax = glm::max(primitiveBoundsMax, position);
						});

					if (const auto attribute = primitive.findAttribute("NORMAL"); attribute != primitive.attributes.end())
					{
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::vec3>(asset, accessor,
							[&](const glm::vec3& normal, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].normal = normal;
							});
					}
					bool hasAuthoredTangents = false;
					if (const auto attribute = primitive.findAttribute("TANGENT"); attribute != primitive.attributes.end())
					{
						hasAuthoredTangents = true;
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::vec4>(asset, accessor,
							[&](const glm::vec4& tangent, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].tangent = tangent;
							});
					}
					if (const auto attribute = primitive.findAttribute("TEXCOORD_0"); attribute != primitive.attributes.end())
					{
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::vec2>(asset, accessor,
							[&](const glm::vec2& texCoord, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].texCoord = texCoord;
							});
					}
					if (const auto attribute = primitive.findAttribute("TEXCOORD_1"); attribute != primitive.attributes.end())
					{
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::vec2>(asset, accessor,
							[&](const glm::vec2& texCoord, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].texCoord1 = texCoord;
							});
					}
					if (const auto attribute = primitive.findAttribute("JOINTS_0"); attribute != primitive.attributes.end())
					{
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::uvec4>(asset, accessor,
							[&](const glm::uvec4& joints, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].joints = joints;
							});
					}
					if (const auto attribute = primitive.findAttribute("WEIGHTS_0"); attribute != primitive.attributes.end())
					{
						const auto& accessor = asset.accessors[attribute->accessorIndex];
						fastgltf::iterateAccessorWithIndex<glm::vec4>(asset, accessor,
							[&](const glm::vec4& weights, std::size_t index) {
								if (index < vertexCount)
									localVertices[vertexStartOffset + index].weights = weights;
							});
					}

					if (primitive.indicesAccessor.has_value())
					{
						const auto& indicesAccessor = asset.accessors[primitive.indicesAccessor.value()];
						subPrimitive.indexCount = static_cast<std::uint32_t>(indicesAccessor.count);
						const std::size_t startIndexCount = localIndices.size();
						localIndices.resize(startIndexCount + indicesAccessor.count);
						fastgltf::iterateAccessorWithIndex<std::uint32_t>(asset, indicesAccessor,
							[&](std::uint32_t gltfIndex, std::size_t index) {
								if (index < indicesAccessor.count)
									localIndices[startIndexCount + index] = gltfIndex + vertexStartOffset;
							});
					}
					else
					{
						subPrimitive.indexCount = static_cast<std::uint32_t>(vertexCount);
						for (std::uint32_t i = 0; i < vertexCount; ++i)
							localIndices.push_back(vertexStartOffset + i);
					}
					if (!hasAuthoredTangents)
					{
						GeneratePrimitiveTangents(localVertices, localIndices,
							vertexStartOffset, static_cast<std::uint32_t>(vertexCount),
							subPrimitive.firstIndex, subPrimitive.indexCount, glm::vec3(0.0f, 0.0f, 1.0f));
					}
					if (vertexCount > 0)
					{
						subPrimitive.hasBounds = true;
						subPrimitive.boundsMin = primitiveBoundsMin;
						subPrimitive.boundsMax = primitiveBoundsMax;
					}
					loadedMesh.primitives.push_back(subPrimitive);
				}

				loadedMesh.boundsMin = boundsMin;
				loadedMesh.boundsMax = boundsMax;
				loadedMesh.hasBounds = boundsMin.x <= boundsMax.x;
				if (loadedMesh.hasBounds)
				{
					modelBoundsMin = glm::min(modelBoundsMin, boundsMin);
					modelBoundsMax = glm::max(modelBoundsMax, boundsMax);
				}
			}

			loaded.boundsMin = modelBoundsMin;
			loaded.boundsMax = modelBoundsMax;
			loaded.hasBounds = modelBoundsMin.x <= modelBoundsMax.x;
		}

		void LoadMeshNodes(const fastgltf::Asset& asset, const NodeParentMap& nodeParents, LoadedModel& loaded)
		{
			std::vector<glm::mat4> nodeWorld(asset.nodes.size(), glm::mat4(1.0f));
			std::vector<std::uint8_t> nodeState(asset.nodes.size(), 0);
			std::function<glm::mat4(std::size_t)> resolveNodeWorld = [&](std::size_t nodeIndex) -> glm::mat4 {
				if (nodeIndex >= asset.nodes.size())
					return glm::mat4(1.0f);
				if (nodeState[nodeIndex] == 2)
					return nodeWorld[nodeIndex];
				if (nodeState[nodeIndex] == 1)
					return glm::mat4(1.0f);
				nodeState[nodeIndex] = 1;
				glm::mat4 world = NodeLocalMatrix(asset.nodes[nodeIndex]);
				if (const auto parentIt = nodeParents.find(nodeIndex);
					parentIt != nodeParents.end() && parentIt->second != nodeIndex)
					world = resolveNodeWorld(parentIt->second) * world;
				nodeWorld[nodeIndex] = world;
				nodeState[nodeIndex] = 2;
				return world;
			};

			std::vector<bool> meshReferenced(loaded.meshes.size(), false);
			for (std::size_t nodeIndex = 0; nodeIndex < asset.nodes.size(); ++nodeIndex)
			{
				const auto& node = asset.nodes[nodeIndex];
				if (!node.meshIndex.has_value())
					continue;
				const std::size_t meshIndex = node.meshIndex.value();
				if (meshIndex >= loaded.meshes.size())
					continue;

				LoadedModel::MeshNode instance;
				instance.meshIndex = meshIndex;
				instance.name = !node.name.empty() ? std::string(node.name) : loaded.meshes[meshIndex].name;
				if (node.skinIndex.has_value() && node.skinIndex.value() < loaded.skeletons.size())
					instance.skinIndex = static_cast<int>(node.skinIndex.value());
				// Skinned mesh vertices are already in skin/model space, so the
				// node transform must not be applied a second time.
				instance.localTransform = instance.skinIndex >= 0 ? glm::mat4(1.0f) : resolveNodeWorld(nodeIndex);
				loaded.meshNodes.push_back(std::move(instance));
				meshReferenced[meshIndex] = true;
			}

			for (std::size_t meshIndex = 0; meshIndex < loaded.meshes.size(); ++meshIndex)
			{
				if (meshReferenced[meshIndex] || loaded.meshes[meshIndex].vertices.empty())
					continue;
				LoadedModel::MeshNode instance;
				instance.meshIndex = meshIndex;
				instance.name = loaded.meshes[meshIndex].name;
				loaded.meshNodes.push_back(std::move(instance));
			}
		}
	}

	LoadedModel GLBLoadModel(const std::filesystem::path& fullPath)
	{
		LoadedModel loaded;
		constexpr fastgltf::Extensions kMaterialExtensions =
			fastgltf::Extensions::KHR_materials_specular |
			fastgltf::Extensions::KHR_materials_ior |
			fastgltf::Extensions::KHR_materials_volume |
			fastgltf::Extensions::KHR_materials_transmission |
			fastgltf::Extensions::KHR_materials_clearcoat |
			fastgltf::Extensions::KHR_materials_sheen |
			fastgltf::Extensions::KHR_materials_anisotropy |
			fastgltf::Extensions::KHR_materials_diffuse_transmission |
			fastgltf::Extensions::KHR_materials_iridescence |
			fastgltf::Extensions::KHR_materials_dispersion |
			fastgltf::Extensions::KHR_materials_emissive_strength |
			fastgltf::Extensions::KHR_materials_unlit |
			fastgltf::Extensions::KHR_materials_pbrSpecularGlossiness |
			fastgltf::Extensions::KHR_texture_transform |
			fastgltf::Extensions::KHR_materials_variants |
			fastgltf::Extensions::KHR_lights_punctual;
		fastgltf::Parser parser(kMaterialExtensions);
		auto data = fastgltf::GltfDataBuffer::FromPath(fullPath);
		if (data.error() != fastgltf::Error::None)
		{
			RUNE_WARN("GLBLoad: failed to load file '{}': {} - {}", fullPath.string(),
				static_cast<std::uint64_t>(data.error()), fastgltf::getErrorMessage(data.error()));
			return loaded;
		}

		const auto options = fastgltf::Options::DontRequireValidAssetMember;
		auto asset = parser.loadGltfBinary(data.get(), fullPath.parent_path(), options);
		if (asset.error() != fastgltf::Error::None)
		{
			RUNE_WARN("GLBLoad: failed to parse '{}': ERROR[{}] - {}", fullPath.string(),
				static_cast<std::uint64_t>(asset.error()), fastgltf::getErrorMessage(asset.error()));
			return loaded;
		}
		loaded.Success = true;

		const NodeParentMap nodeParents = NodeParentsBuild(asset.get());
		const std::vector<AssetId> localToLoadedTexture = LoadTextures(asset.get(), fullPath.parent_path(), loaded);
		const std::vector<AssetId> localToLoadedMaterial = LoadMaterials(asset.get(), localToLoadedTexture, loaded);
		LoadSkeletons(asset.get(), nodeParents, loaded);
		LoadAnimations(asset.get(), loaded);
		LoadMeshes(asset.get(), localToLoadedMaterial, loaded);
		LoadMeshNodes(asset.get(), nodeParents, loaded);
		return loaded;
	}
}
