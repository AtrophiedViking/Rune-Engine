#pragma once
#include "AssetRegistry.h"
#include "../ECS/Resource/Scene.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Rune
{
	inline constexpr const char* ProjectFileName = "project.rune";

	// Model slot in the project asset table. The saved id is the id the scene
	// file refers to; paths are relative to the project's Assets folder.
	struct ProjectModelEntry
	{
		AssetId Id = INVALID_ASSET_ID;
		std::string Path;
	};

	// Standalone texture file shipped with the project.
	struct ProjectTextureEntry
	{
		AssetId Id = INVALID_ASSET_ID;
		std::string Path;
	};

	// Materials, animations and embedded textures belong to a model. Recording
	// the owner and local index lets a load remap the scene's asset ids onto the
	// ids the current session assigned to the model's assets.
	struct ProjectOwnedAssetEntry
	{
		AssetId Id = INVALID_ASSET_ID;
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t Index = 0;
	};

	struct ProjectFile
	{
		std::string Name;
		std::string Scene = "scene.rune"; // relative to the project folder
		std::uint32_t Width = 1280;
		std::uint32_t Height = 720;
		bool Fullscreen = false;
		std::vector<ProjectModelEntry> Models;             // ascending saved id
		std::vector<ProjectTextureEntry> Textures;         // standalone texture files
		std::vector<ProjectOwnedAssetEntry> Materials;     // material id -> model + index
		std::vector<ProjectOwnedAssetEntry> Animations;    // animation id -> model + index
		std::vector<ProjectOwnedAssetEntry> ModelTextures; // embedded texture id -> model + index
	};

	bool ProjectFileExists(const std::filesystem::path& projectDirectory);
	bool ProjectFileRead(const std::filesystem::path& projectDirectory, ProjectFile& project, std::string& error);
	bool ProjectFileWrite(const std::filesystem::path& projectDirectory, const ProjectFile& project, std::string& error);

	// Saves the scene and every loaded asset into projectDirectory as a
	// self-contained project: project.rune, scene.rune and Assets/<files>.
	// Asset files already present with the same size and timestamp are kept.
	bool ProjectSave(const Scene& scene, const AssetRegistry& assets,
		const std::filesystem::path& projectDirectory, std::string& error, std::string* nameOut = nullptr);

	// Loads a saved project into the current registry and scene. Models and
	// textures load from <projectDirectory>/Assets and the scene's asset
	// references are remapped onto the ids this session assigned.
	bool ProjectLoad(const std::filesystem::path& projectDirectory, ProjectFile& project, Scene& scene,
		AssetRegistry& assets, std::string& error);
}
