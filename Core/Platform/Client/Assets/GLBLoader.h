#pragma once
#include "AssetTypes.h"
#include <filesystem>
#include <cstdint>
#include <string>
#include <vector>

namespace Rune
{
	// CPU-side result of parsing one glTF/GLB file. GPU resources are created by
	// AssetRegistry on the main thread after GLBLoadModel returns.
	struct LoadedModel
	{
		struct Texture
		{
			std::uint32_t width = 0;
			std::uint32_t height = 0;
			std::vector<std::uint8_t> pixels;
		};

		struct Mesh
		{
			std::string name;
			std::vector<Vertex> vertices;
			std::vector<std::uint32_t> indices;
			std::vector<MeshPrimitive> primitives;
			glm::vec3 boundsMin{ 0.0f };
			glm::vec3 boundsMax{ 0.0f };
			bool hasBounds = false;
		};

		struct MeshNode
		{
			std::size_t meshIndex = 0;
			int skinIndex = -1;
			std::string name;
			glm::mat4 localTransform{ 1.0f };
		};

		bool Success = false;
		std::vector<Texture> textures;
		std::vector<MaterialAsset> materials;
		std::vector<SkeletonAsset> skeletons;
		std::vector<AnimationAsset> animations;
		std::vector<Mesh> meshes;
		std::vector<MeshNode> meshNodes;
		glm::vec3 boundsMin{ 0.0f };
		glm::vec3 boundsMax{ 0.0f };
		bool hasBounds = false;
	};

	// Worker-thread safe: no Vulkan calls are made while parsing.
	LoadedModel GLBLoadModel(const std::filesystem::path& fullPath);
}
