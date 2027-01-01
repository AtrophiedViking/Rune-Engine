#pragma once
#include "AssetRegistry.h"
#include "../ECS/Resource/Scene.h"
#include "../Input/InputSystem.h"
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

	// Editor-edited name or control flag on an imported (non-created) joint.
	struct ProjectSkeletonJointEditEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		bool Control = false;
		std::string Name;
	};

	// Editor-created control bone appended to a skeleton. LocalBind is the
	// effective local bind transform relative to ParentIndex.
	struct ProjectSkeletonControlBoneEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		std::int32_t ParentIndex = -1;
		std::string Name;
		glm::mat4 LocalBind{ 1.0f };
	};

	// Editor-created deform bone appended to a skeleton.
	struct ProjectSkeletonAddedBoneEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		std::int32_t ParentIndex = -1;
		std::string Name;
		glm::mat4 LocalBind{ 1.0f };
	};

	struct ProjectSkeletonIkSolverEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::string Name;
		SkeletonIkType Type = SkeletonIkType::Ccd;
		std::int32_t EndBone = -1;
		std::int32_t TargetBone = -1;
		std::int32_t ChainRootBone = -1;
		std::int32_t ChainLength = 2;
		std::int32_t Iterations = 16;
		std::int32_t PoleBone = -1;
		glm::vec3 PoleVector{ 0.0f };
		float Weight = 1.0f;
		float MaxAngleDegrees = 180.0f;
		bool Stretch = false;
		bool Enabled = true;
		std::string SwitchAction;
	};

	struct ProjectSkeletonBindEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		glm::mat4 LocalBind{ 1.0f };
	};

	struct ProjectSkeletonRigConstraintEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::string Name;
		SkeletonRigConstraintType Type = SkeletonRigConstraintType::CopyTransform;
		std::int32_t TargetBone = -1;
		std::int32_t SourceBone = -1;
		bool CopyPosition = true;
		bool CopyRotation = true;
		bool CopyScale = true;
		float Weight = 1.0f;
		bool Enabled = true;
		glm::mat4 Offset{ 1.0f };
	};

	struct ProjectSkeletonSocketEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::string Name;
		std::int32_t BoneIndex = -1;
		glm::mat4 LocalTransform{ 1.0f };
	};

	struct ProjectSkeletonBindingEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		std::string Action;
		SkeletonControlChannel Channel = SkeletonControlChannel::PositionX;
		float Scale = 1.0f;
		bool Enabled = true;
		SkeletonControlBindingTarget Target = SkeletonControlBindingTarget::BoneChannel;
		std::string TargetName;
	};

	struct ProjectSkeletonControlStyleEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		std::int32_t BoneIndex = -1;
		SkeletonControlShape Shape = SkeletonControlShape::Circle;
		glm::vec3 Color{ 0.2f, 0.9f, 1.0f };
		float Size = 0.08f;
	};

	struct ProjectSkeletonHumanoidEntry
	{
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		SkeletonHumanoidProfile Profile;
	};

	struct ProjectRetargetAnimationEntry
	{
		AssetId Id = INVALID_ASSET_ID;
		AssetId Model = INVALID_ASSET_ID;
		std::uint32_t SkeletonIndex = 0;
		AnimationAsset Animation;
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
		std::vector<ProjectSkeletonJointEditEntry> SkeletonJointEdits; // renamed / control-toggled imported joints
		std::vector<ProjectSkeletonControlBoneEntry> SkeletonControlBones; // editor-created control joints
		std::vector<ProjectSkeletonAddedBoneEntry> SkeletonAddedBones; // editor-created deform joints
		std::vector<ProjectSkeletonIkSolverEntry> SkeletonIkSolvers; // editor-authored IK solvers
		std::vector<ProjectSkeletonBindEntry> SkeletonBinds; // imported control bind overrides
		std::vector<ProjectSkeletonRigConstraintEntry> SkeletonRigConstraints;
		std::vector<ProjectSkeletonSocketEntry> SkeletonSockets;
		std::vector<ProjectSkeletonBindingEntry> SkeletonBindings;
		std::vector<ProjectSkeletonControlStyleEntry> SkeletonControlStyles;
		std::vector<ProjectSkeletonHumanoidEntry> SkeletonHumanoids;
		std::vector<ProjectRetargetAnimationEntry> RetargetAnimations; // editor-generated clips
		std::vector<InputAction> InputActions;
		std::vector<InputContext> InputContexts;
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
