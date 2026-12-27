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
	inline constexpr const char* ProjectDefaultScenePath = "Scenes/scene.rune";
	inline constexpr const char* ProjectLayoutsFolder = "Layouts";
	inline constexpr const char* ProjectSourceFolder = "Source";
	inline constexpr const char* ProjectBuildFolder = "Build";

	// Standard project directory tree created for new projects and before saving:
	//   <project>/project.rune
	//   <project>/Scenes/scene.rune
	//   <project>/Source/Gameplay.cpp
	//   <project>/Assets/Models, Assets/Textures, Assets/Scripts
	//   <project>/Layouts (editor layout/theme files)
	//   <project>/Build (project gameplay module output, created on build)
	bool ProjectDirectoriesEnsure(const std::filesystem::path& projectDirectory, std::string& error);

	// Creates a new self-contained project at locationDirectory/projectName.
	// Fails if the project name is invalid or the target folder already exists
	// and is not empty.
	bool ProjectCreate(const std::filesystem::path& locationDirectory, const std::string& projectName,
		std::filesystem::path& outProjectDirectory, std::string& error);

	// Writes the starter project-scoped gameplay source to Source/Gameplay.cpp.
	// Returns false when the file already exists or cannot be written.
	bool ProjectGameplaySourceCreate(const std::filesystem::path& projectDirectory, std::string& error);

	// Populates a scene with the default starter entities (root, camera, light).
	void ProjectStarterSceneFill(Scene& scene);

	std::filesystem::path ProjectLayoutsDirectoryGet(const std::filesystem::path& projectDirectory);
	std::filesystem::path ProjectLayoutFileGet(const std::filesystem::path& projectDirectory);
	std::filesystem::path ProjectSourceDirectoryGet(const std::filesystem::path& projectDirectory);
	std::filesystem::path ProjectBuildDirectoryGet(const std::filesystem::path& projectDirectory);
	// Built gameplay module path (<project>/Build/Gameplay.dll or libGameplay.so).
	std::filesystem::path ProjectGameplayLibraryPathGet(const std::filesystem::path& projectDirectory);

	// Model slot in the project asset table. The saved id is the id the scene
	// file refers to; paths are relative to the project's Assets folder apart from
	// Scripts which live under Assets/Scripts.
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

	// Script file shipped with the project under Assets/Scripts.
	struct ProjectScriptEntry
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

	// Editor-edited skeleton joint hierarchy persisted with the project. Only
	// modified bones are stored; offsets are saved relative to the edited parent.
	struct ProjectSkeletonBoneEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		std::int32_t ParentIndex = -1;
		glm::mat4 LocalOffset{ 1.0f };
	};

	struct ProjectFile
	{
		std::string Name;
		std::string Scene = ProjectDefaultScenePath; // relative to the project folder
		std::uint32_t Width = 1280;
		std::uint32_t Height = 720;
		bool Fullscreen = false;
		std::vector<ProjectModelEntry> Models;             // ascending saved id
		std::vector<ProjectTextureEntry> Textures;         // standalone texture files
		std::vector<ProjectScriptEntry> Scripts;           // script files under Assets/Scripts
		std::vector<ProjectOwnedAssetEntry> Materials;     // material id -> model + index
		std::vector<ProjectOwnedAssetEntry> Animations;    // animation id -> model + index
		std::vector<ProjectOwnedAssetEntry> ModelTextures; // embedded texture id -> model + index
		std::vector<ProjectSkeletonBoneEntry> SkeletonBones; // editor joint reparent edits
	};

	bool ProjectFileExists(const std::filesystem::path& projectDirectory);
	bool ProjectFileRead(const std::filesystem::path& projectDirectory, ProjectFile& project, std::string& error);
	bool ProjectFileWrite(const std::filesystem::path& projectDirectory, const ProjectFile& project, std::string& error);

	// Saves the scene and every loaded asset into projectDirectory as a
	// self-contained project: project.rune, Scenes/scene.rune and Assets/<files>.
	// Asset files already present with the same size and timestamp are kept.
	bool ProjectSave(const Scene& scene, AssetRegistry& assets,
		const std::filesystem::path& projectDirectory, std::string& error, std::string* nameOut = nullptr);

	// Loads a saved project into the current registry and scene. Models and
	// textures load from <projectDirectory>/Assets and the scene's asset
	// references are remapped onto the ids this session assigned. Project
	// scripts are replaced by the project's own Assets/Scripts set.
	bool ProjectLoad(const std::filesystem::path& projectDirectory, ProjectFile& project, Scene& scene,
		AssetRegistry& assets, std::string& error);
}
