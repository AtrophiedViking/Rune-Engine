#include "ProjectFile.h"
#include "../ECS/Components.h"
#include "../Scripting/GameplayTemplate.h"
#include "Platform/RunePlatform.h"
#include "log/log.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>

namespace Rune
{
	namespace
	{
		std::string LowerString(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		std::string PathKeyGet(const std::filesystem::path& path)
		{
			std::error_code ec;
			std::filesystem::path normalized = std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec), ec);
			if (ec)
				normalized = std::filesystem::absolute(path).lexically_normal();
			std::string key = normalized.generic_string();
#if defined(PLATFORM_WINDOWS)
			key = LowerString(key);
#endif
			return key;
		}

		std::string ExtensionLower(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			if (!extension.empty() && extension.front() == '.')
				extension.erase(extension.begin());
			return LowerString(std::move(extension));
		}

		std::string ScriptFileStemGet(const std::string& name)
		{
			std::string stem;
			for (const char c : name)
			{
				const unsigned char uc = static_cast<unsigned char>(c);
				if (std::isalnum(uc) || c == '-' || c == '_')
					stem.push_back(c);
				else if (c == ' ' || c == '.')
					stem.push_back('_');
			}
			if (stem.empty())
				stem = "script";
			return stem;
		}

		bool IsTextureExtension(const std::string& extension)
		{
			return extension == "png" || extension == "jpg" || extension == "jpeg" ||
				extension == "tga" || extension == "bmp";
		}

		bool IsGltfSidecarExtension(const std::string& extension)
		{
			return extension == "bin" || IsTextureExtension(extension);
		}

		// External .gltf files reference buffers and textures next to the .gltf itself.
		std::vector<std::filesystem::path> SidecarFilesGet(const std::filesystem::path& source)
		{
			std::vector<std::filesystem::path> sidecars;
			if (ExtensionLower(source) != "gltf")
				return sidecars;

			std::error_code ec;
			const std::filesystem::path sourceKey = PathKeyGet(source);
			const std::filesystem::path directory = source.parent_path();
			std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, ec);
			const std::filesystem::directory_iterator end;
			while (!ec && it != end)
			{
				const std::filesystem::directory_entry entry = *it;
				it.increment(ec);
				if (ec)
				{
					ec.clear();
					continue;
				}
				std::error_code fileError;
				if (!entry.is_regular_file(fileError) || fileError)
					continue;
				const std::filesystem::path candidate = entry.path();
				if (PathKeyGet(candidate) == sourceKey)
					continue;
				if (IsGltfSidecarExtension(ExtensionLower(candidate)))
					sidecars.push_back(candidate);
			}
			std::sort(sidecars.begin(), sidecars.end());
			return sidecars;
		}

		std::string RelativeAssetPathGet(const AssetRegistry& assets, const std::filesystem::path& source)
		{
			std::error_code ec;
			const std::filesystem::path relative = std::filesystem::relative(source, assets.SourceFolderGet(), ec);
			if (!ec && !relative.empty())
			{
				const std::string generic = relative.generic_string();
				if (generic.rfind("..", 0) != 0)
					return generic;
			}
			return source.filename().generic_string();
		}

		bool WriteTextFile(const std::filesystem::path& destination, const std::string& content, std::string& error)
		{
			std::error_code ec;
			std::filesystem::create_directories(destination.parent_path(), ec);
			if (ec)
			{
				error = "Failed to create folder '" + destination.parent_path().string() + "': " + ec.message();
				return false;
			}
			std::ofstream out(destination, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				error = "Failed to write '" + destination.string() + "'";
				return false;
			}
			out << content;
			if (!out.good())
			{
				error = "Failed to write '" + destination.string() + "'";
				return false;
			}
			return true;
		}

		// Copies an asset into the project unless an identical copy is already there.
		bool CopyAssetIfChanged(const std::filesystem::path& source, const std::filesystem::path& destination, std::string& error)
		{
			std::error_code ec;
			if (!std::filesystem::is_regular_file(source, ec) || ec)
			{
				error = "Missing asset file: " + source.string();
				return false;
			}
			if (PathKeyGet(source) == PathKeyGet(destination))
				return true;

			std::filesystem::create_directories(destination.parent_path(), ec);
			if (ec)
			{
				error = "Failed to create folder '" + destination.parent_path().string() + "': " + ec.message();
				return false;
			}

			bool needsCopy = !std::filesystem::exists(destination, ec) || ec;
			if (!needsCopy)
			{
				std::error_code sourceError;
				std::error_code destinationError;
				const auto sourceSize = std::filesystem::file_size(source, sourceError);
				const auto destinationSize = std::filesystem::file_size(destination, destinationError);
				if (sourceError || destinationError || sourceSize != destinationSize)
				{
					needsCopy = true;
				}
				else
				{
					const auto sourceTime = std::filesystem::last_write_time(source, sourceError);
					const auto destinationTime = std::filesystem::last_write_time(destination, destinationError);
					needsCopy = sourceError || destinationError || sourceTime > destinationTime;
				}
			}
			if (!needsCopy)
				return true;

			std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing, ec);
			if (ec)
			{
				error = "Failed to copy '" + source.string() + "' to '" + destination.string() + "': " + ec.message();
				return false;
			}
			return true;
		}

		bool ReadOwnedEntry(std::istringstream& row, ProjectOwnedAssetEntry& entry)
		{
			return static_cast<bool>(row >> entry.Id >> entry.Model >> entry.Index) && entry.Id != INVALID_ASSET_ID &&
				entry.Model != INVALID_ASSET_ID;
		}

		template <typename T>
		T ModelLookupGet(const std::unordered_map<AssetId, T>& map, AssetId oldId)
		{
			const auto it = map.find(oldId);
			return it != map.end() ? it->second : INVALID_ASSET_ID;
		}

		std::string TrimProjectString(const std::string& value)
		{
			std::size_t begin = 0;
			while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])))
				++begin;
			std::size_t end = value.size();
			while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])))
				--end;
			return value.substr(begin, end - begin);
		}

		bool ProjectNameValid(const std::string& name)
		{
			if (name.empty() || name == "." || name == "..")
				return false;
			if (name.back() == '.' || name.back() == ' ')
				return false;
			static constexpr const char* forbidden = "<>:\"/\\|?*";
			for (const unsigned char c : name)
			{
				if (c < 32 || std::strchr(forbidden, static_cast<int>(c)) != nullptr)
					return false;
			}
			// Windows device names are not valid folder names on any platform when
			// projects are copied between machines.
			std::string stem = name;
			const std::size_t dot = stem.find('.');
			if (dot != std::string::npos)
				stem.erase(dot);
			stem = LowerString(std::move(stem));
			static constexpr const char* reserved[] =
			{
				"con", "prn", "aux", "nul",
				"com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
				"lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
			};
			for (const char* device : reserved)
			{
				if (stem == device)
					return false;
			}
			return true;
		}

		// Restores editor bone reparents after a project's models are loaded. Edits
		// are applied parent-before-child so intermediate hierarchies stay acyclic.
		bool RestoreSkeletonBoneEdits(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			if (project.SkeletonBones.empty())
				return true;

			for (const auto& [savedModelId, loadedModelId] : modelRemap)
			{
				const ModelAsset* model = assets.ModelTryGet(loadedModelId);
				if (!model)
					continue;

				for (std::uint32_t skeletonIndex = 0; skeletonIndex < model->skeletonIds.size(); ++skeletonIndex)
				{
					std::vector<const ProjectSkeletonBoneEntry*> edits;
					for (const ProjectSkeletonBoneEntry& entry : project.SkeletonBones)
					{
						if (entry.Model == savedModelId && entry.SkeletonIndex == skeletonIndex)
							edits.push_back(&entry);
					}
					if (edits.empty())
						continue;

					const AssetId skeletonId = model->skeletonIds[skeletonIndex];
					const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
					if (!skeleton)
					{
						error = "Project '" + project.Name + "': skeleton #" +
							std::to_string(skeletonIndex) + " is missing";
						return false;
					}

					const int jointCount = static_cast<int>(skeleton->joints.size());
					std::unordered_map<int, const ProjectSkeletonBoneEntry*> byBone;
					for (const ProjectSkeletonBoneEntry* entry : edits)
					{
						if (entry->BoneIndex < 0 || entry->BoneIndex >= jointCount ||
							entry->ParentIndex < -1 || entry->ParentIndex >= jointCount ||
							entry->ParentIndex == entry->BoneIndex)
						{
							error = "Project '" + project.Name + "': invalid skeleton bone edit for bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
						if (!byBone.emplace(entry->BoneIndex, entry).second)
						{
							error = "Project '" + project.Name + "': duplicate skeleton bone edit for bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
					}

					std::vector<const ProjectSkeletonBoneEntry*> ordered;
					ordered.reserve(byBone.size());
					std::set<int> restored;
					while (ordered.size() < byBone.size())
					{
						bool progressed = false;
						for (const auto& [boneIndex, entry] : byBone)
						{
							if (restored.contains(boneIndex))
								continue;
							if (entry->ParentIndex >= 0 && byBone.contains(entry->ParentIndex) &&
								!restored.contains(entry->ParentIndex))
							{
								continue;
							}
							restored.insert(boneIndex);
							ordered.push_back(entry);
							progressed = true;
						}
						if (!progressed)
						{
							error = "Project '" + project.Name + "': skeleton bone edits contain a parent cycle";
							return false;
						}
					}

					for (const ProjectSkeletonBoneEntry* entry : ordered)
					{
						if (!assets.SkeletonBoneReparent(skeletonId, entry->BoneIndex, entry->ParentIndex,
							entry->LocalOffset))
						{
							error = "Project '" + project.Name + "': failed to restore skeleton bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
					}
				}
			}
			return true;
		}
	}

	bool ProjectDirectoriesEnsure(const std::filesystem::path& projectDirectory, std::string& error)
	{
		if (projectDirectory.empty())
		{
			error = "Project folder is empty.";
			return false;
		}
		const std::filesystem::path directories[] =
		{
			projectDirectory / "Assets" / "Models",
			projectDirectory / "Assets" / "Textures",
			projectDirectory / "Assets" / "Scripts",
			projectDirectory / "Scenes",
			projectDirectory / ProjectSourceFolder,
			projectDirectory / ProjectLayoutsFolder,
		};
		std::error_code ec;
		for (const std::filesystem::path& directory : directories)
		{
			std::filesystem::create_directories(directory, ec);
			if (ec)
			{
				error = "Failed to create project folder '" + directory.string() + "': " + ec.message();
				return false;
			}
		}
		return true;
	}

	std::filesystem::path ProjectLayoutsDirectoryGet(const std::filesystem::path& projectDirectory)
	{
		return projectDirectory / ProjectLayoutsFolder;
	}

	std::filesystem::path ProjectLayoutFileGet(const std::filesystem::path& projectDirectory)
	{
		return ProjectLayoutsDirectoryGet(projectDirectory) / "imgui.ini";
	}

	std::filesystem::path ProjectSourceDirectoryGet(const std::filesystem::path& projectDirectory)
	{
		return projectDirectory / ProjectSourceFolder;
	}

	std::filesystem::path ProjectBuildDirectoryGet(const std::filesystem::path& projectDirectory)
	{
		return projectDirectory / ProjectBuildFolder;
	}

	std::filesystem::path ProjectGameplayLibraryPathGet(const std::filesystem::path& projectDirectory)
	{
		return ProjectBuildDirectoryGet(projectDirectory) / Platform::SharedLibraryFileNameGet("Gameplay");
	}

	bool ProjectGameplaySourceCreate(const std::filesystem::path& projectDirectory, std::string& error)
	{
		if (projectDirectory.empty())
		{
			error = "Project folder is empty.";
			return false;
		}
		const std::filesystem::path sourcePath = ProjectSourceDirectoryGet(projectDirectory) / "Gameplay.cpp";
		std::error_code ec;
		if (std::filesystem::exists(sourcePath, ec))
		{
			error = "Gameplay source already exists: " + sourcePath.string();
			return false;
		}
		if (!WriteTextFile(sourcePath, GameplayProjectSourceTemplate, error))
			return false;
		RUNE_INFO("Created project gameplay source: {}", sourcePath.string());
		return true;
	}

	void ProjectStarterSceneFill(Scene& scene)
	{
		const EntityId root = scene.CreateEntity("Scene");
		Registry& registry = scene.RegistryGet();

		const EntityId camera = scene.CreateEntity("Camera", root);
		if (auto* transform = registry.TryGet<TransformComponent>(camera))
		{
			transform->Position = { 0.0f, 0.65f, 1.6f };
			transform->Rotation = { -8.0f, 0.0f, 0.0f };
		}
		registry.Emplace<CameraComponent>(camera);

		const EntityId light = scene.CreateEntity("Directional Light", root);
		if (auto* transform = registry.TryGet<TransformComponent>(light))
			transform->Rotation = { -45.0f, -30.0f, 0.0f };
		registry.Emplace<LightComponent>(light);
	}

	bool ProjectCreate(const std::filesystem::path& locationDirectory, const std::string& projectName,
		std::filesystem::path& outProjectDirectory, std::string& error)
	{
		outProjectDirectory.clear();
		error.clear();

		const std::string name = TrimProjectString(projectName);
		if (name.empty())
		{
			error = "Project name is required.";
			return false;
		}
		if (!ProjectNameValid(name))
		{
			error = "Project name contains characters that are not allowed in a folder name.";
			return false;
		}
		if (locationDirectory.empty())
		{
			error = "Choose a location for the project.";
			return false;
		}

		std::error_code ec;
		const std::filesystem::path location = std::filesystem::absolute(locationDirectory, ec);
		if (ec)
		{
			error = "Invalid project location '" + locationDirectory.string() + "': " + ec.message();
			return false;
		}

		const std::filesystem::path projectDirectory = (location / name).lexically_normal();
		const bool exists = std::filesystem::exists(projectDirectory, ec);
		if (ec)
		{
			error = "Cannot inspect project folder '" + projectDirectory.string() + "': " + ec.message();
			return false;
		}
		if (exists)
		{
			if (!std::filesystem::is_directory(projectDirectory, ec) || ec)
			{
				error = "A file already exists at '" + projectDirectory.string() + "'.";
				return false;
			}
			if (!std::filesystem::is_empty(projectDirectory, ec) || ec)
			{
				error = ec
					? "Cannot inspect project folder '" + projectDirectory.string() + "': " + ec.message()
					: "Folder already exists and is not empty: " + projectDirectory.string();
				return false;
			}
		}

		if (!ProjectDirectoriesEnsure(projectDirectory, error))
			return false;

		Scene starter;
		ProjectStarterSceneFill(starter);
		if (!WriteTextFile(projectDirectory / ProjectDefaultScenePath, starter.SaveToString(), error))
			return false;
		if (!ProjectGameplaySourceCreate(projectDirectory, error))
			return false;

		ProjectFile manifest;
		manifest.Name = name;
		manifest.Scene = ProjectDefaultScenePath;
		if (!ProjectFileWrite(projectDirectory, manifest, error))
			return false;

		std::error_code canonicalError;
		const std::filesystem::path canonical = std::filesystem::weakly_canonical(projectDirectory, canonicalError);
		outProjectDirectory = canonicalError ? projectDirectory : canonical;
		RUNE_INFO("Created project '{}' at {}", name, outProjectDirectory.string());
		return true;
	}

	bool ProjectFileExists(const std::filesystem::path& projectDirectory)
	{
		std::error_code ec;
		return std::filesystem::is_regular_file(projectDirectory / ProjectFileName, ec) && !ec;
	}

	bool ProjectFileRead(const std::filesystem::path& projectDirectory, ProjectFile& project, std::string& error)
	{
		project = {};
		const std::filesystem::path path = projectDirectory / ProjectFileName;
		std::ifstream in(path, std::ios::binary);
		if (!in)
		{
			error = "Failed to open '" + path.string() + "'";
			return false;
		}

		std::string line;
		if (!std::getline(in, line))
		{
			error = "Project file '" + path.string() + "' is empty";
			return false;
		}
		{
			std::istringstream header(line);
			std::string magic;
			int version = 0;
			if (!(header >> magic >> version) || magic != "RuneProject" || version != 1)
			{
				error = "Unsupported project file format in '" + path.string() + "'";
				return false;
			}
		}

		while (std::getline(in, line))
		{
			std::istringstream row(line);
			std::string key;
			if (!(row >> key))
				continue;
			if (key == "name")
			{
				row >> std::quoted(project.Name);
			}
			else if (key == "scene")
			{
				row >> std::quoted(project.Scene);
			}
			else if (key == "window")
			{
				std::uint32_t width = project.Width;
				std::uint32_t height = project.Height;
				int fullscreen = project.Fullscreen ? 1 : 0;
				if (row >> width >> height)
				{
					project.Width = width > 0 ? width : project.Width;
					project.Height = height > 0 ? height : project.Height;
				}
				if (row >> fullscreen)
					project.Fullscreen = fullscreen != 0;
			}
			else if (key == "model")
			{
				ProjectModelEntry entry;
				if (row >> entry.Id >> std::quoted(entry.Path) && entry.Id != INVALID_ASSET_ID && !entry.Path.empty())
					project.Models.push_back(std::move(entry));
			}
			else if (key == "texture")
			{
				ProjectTextureEntry entry;
				if (row >> entry.Id >> std::quoted(entry.Path) && entry.Id != INVALID_ASSET_ID && !entry.Path.empty())
					project.Textures.push_back(std::move(entry));
			}
			else if (key == "script")
			{
				ProjectScriptEntry entry;
				if (row >> entry.Id >> std::quoted(entry.Path) && entry.Id != INVALID_ASSET_ID && !entry.Path.empty())
					project.Scripts.push_back(std::move(entry));
			}
			else if (key == "material")
			{
				ProjectOwnedAssetEntry entry;
				if (ReadOwnedEntry(row, entry))
					project.Materials.push_back(entry);
			}
			else if (key == "animation")
			{
				ProjectOwnedAssetEntry entry;
				if (ReadOwnedEntry(row, entry))
					project.Animations.push_back(entry);
			}
			else if (key == "modeltexture")
			{
				ProjectOwnedAssetEntry entry;
				if (ReadOwnedEntry(row, entry))
					project.ModelTextures.push_back(entry);
			}
			else if (key == "skeletonbone")
			{
				ProjectSkeletonBoneEntry entry;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex >>
					entry.BoneIndex >> entry.ParentIndex);
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.LocalOffset[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID && entry.BoneIndex >= 0)
					project.SkeletonBones.push_back(entry);
			}
		}

		if (project.Scene.empty())
			project.Scene = ProjectDefaultScenePath;
		return true;
	}

	bool ProjectFileWrite(const std::filesystem::path& projectDirectory, const ProjectFile& project, std::string& error)
	{
		std::ostringstream manifest;
		manifest << "RuneProject 1\n";
		manifest << "name " << std::quoted(project.Name) << '\n';
		manifest << "scene " << std::quoted(project.Scene) << '\n';
		manifest << "window " << project.Width << ' ' << project.Height << ' ' << (project.Fullscreen ? 1 : 0) << '\n';
		for (const ProjectModelEntry& entry : project.Models)
			manifest << "model " << entry.Id << ' ' << std::quoted(entry.Path) << '\n';
		for (const ProjectTextureEntry& entry : project.Textures)
			manifest << "texture " << entry.Id << ' ' << std::quoted(entry.Path) << '\n';
		for (const ProjectScriptEntry& entry : project.Scripts)
			manifest << "script " << entry.Id << ' ' << std::quoted(entry.Path) << '\n';
		for (const ProjectOwnedAssetEntry& entry : project.Materials)
			manifest << "material " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		for (const ProjectOwnedAssetEntry& entry : project.Animations)
			manifest << "animation " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		for (const ProjectOwnedAssetEntry& entry : project.ModelTextures)
			manifest << "modeltexture " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		if (!project.SkeletonBones.empty())
		{
			manifest << std::setprecision(9);
			for (const ProjectSkeletonBoneEntry& entry : project.SkeletonBones)
			{
				manifest << "skeletonbone " << entry.Model << ' ' << entry.SkeletonIndex << ' '
					<< entry.BoneIndex << ' ' << entry.ParentIndex;
				for (int column = 0; column < 4; ++column)
				{
					for (int line = 0; line < 4; ++line)
						manifest << ' ' << entry.LocalOffset[column][line];
				}
				manifest << '\n';
			}
		}
		return WriteTextFile(projectDirectory / ProjectFileName, manifest.str(), error);
	}

	bool ProjectSave(const Scene& scene, AssetRegistry& assets,
		const std::filesystem::path& projectDirectory, std::string& error, std::string* nameOut)
	{
		if (projectDirectory.empty())
		{
			error = "Choose a project folder.";
			return false;
		}

		const std::filesystem::path normalized = projectDirectory.lexically_normal();
		std::string name = normalized.filename().string();
		if (name.empty() || name == ".")
			name = normalized.parent_path().filename().string();
		if (name.empty())
			name = "Project";
		if (nameOut)
			*nameOut = name;

		const std::filesystem::path assetsFolder = projectDirectory / "Assets";
		if (!ProjectDirectoriesEnsure(projectDirectory, error))
			return false;

		ProjectFile manifest;
		manifest.Name = name;
		manifest.Scene = ProjectDefaultScenePath;
		std::set<std::string> usedPaths;

		// Copies one source file into Assets under a unique relative path and
		// returns that path (relative to Assets).
		const auto shipAsset = [&](const std::filesystem::path& source, std::string& relativeOut) -> bool {
			const std::filesystem::path baseRelative = std::filesystem::path(RelativeAssetPathGet(assets, source));
			std::filesystem::path relative = baseRelative;
			for (int suffix = 2; !usedPaths.insert(LowerString(relative.generic_string())).second; ++suffix)
			{
				relative = baseRelative.parent_path() /
					(baseRelative.stem().string() + "_" + std::to_string(suffix) + baseRelative.extension().string());
			}

			const std::filesystem::path destination = assetsFolder / relative;
			if (!CopyAssetIfChanged(source, destination, error))
				return false;
			for (const std::filesystem::path& sidecar : SidecarFilesGet(source))
			{
				const std::filesystem::path sidecarDestination = destination.parent_path() / sidecar.filename();
				if (!CopyAssetIfChanged(sidecar, sidecarDestination, error))
					return false;
			}
			relativeOut = relative.generic_string();
			return true;
		};

		// Only assets the scene actually references are saved; other models the
		// session loaded stay out of the project.
		const std::size_t modelCount = assets.ModelCountGet();
		const auto findOwnedModel = [&](std::vector<AssetId> ModelAsset::* list, AssetId assetId) -> AssetId {
			for (AssetId id = 0; id < modelCount; ++id)
			{
				const ModelAsset* model = assets.ModelTryGet(id);
				if (!model)
					continue;
				const std::vector<AssetId>& ids = model->*list;
				if (std::find(ids.begin(), ids.end(), assetId) != ids.end())
					return id;
			}
			return INVALID_ASSET_ID;
		};

		std::set<AssetId> referencedModels;
		std::set<AssetId> referencedTextures;
		const Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId entity) {
			if (const auto* mesh = registry.TryGet<MeshComponent>(entity))
			{
				if (mesh->Model != INVALID_ASSET_ID)
					referencedModels.insert(mesh->Model);
				for (const MaterialOverride& materialOverride : mesh->MaterialOverrides)
				{
					if (materialOverride.Material == INVALID_ASSET_ID)
						continue;
					const AssetId owner = findOwnedModel(&ModelAsset::materialIds, materialOverride.Material);
					if (owner != INVALID_ASSET_ID)
						referencedModels.insert(owner);
					else
						RUNE_WARN("Save: material override #{} is not owned by a loaded model and will be dropped on load",
							materialOverride.Material);
					for (const AssetId textureId : materialOverride.Value.TextureIds)
					{
						if (textureId != INVALID_ASSET_ID && !assets.TextureSourcePathGet(textureId).empty())
							referencedTextures.insert(textureId);
					}
				}
			}
			if (const auto* animation = registry.TryGet<AnimationComponent>(entity);
				animation && animation->Animation != INVALID_ASSET_ID)
			{
				const AssetId owner = findOwnedModel(&ModelAsset::animationIds, animation->Animation);
				if (owner != INVALID_ASSET_ID)
					referencedModels.insert(owner);
			}
		});

		for (const AssetId id : referencedModels)
		{
			const std::filesystem::path source = assets.ModelSourcePathGet(id);
			if (!assets.ModelIsReady(id))
			{
				error = source.empty()
					? "Scene references model #" + std::to_string(id) + " which is not loaded; cannot save."
					: "Model #" + std::to_string(id) + " ('" + source.filename().string() +
						"') is not ready to save. Wait for loading to finish and try again.";
				return false;
			}

			ProjectModelEntry entry;
			entry.Id = id;
			if (!shipAsset(source, entry.Path))
				return false;
			manifest.Models.push_back(std::move(entry));

			const ModelAsset* model = assets.ModelTryGet(id);
			if (model)
			{
				for (std::uint32_t skeletonIndex = 0; skeletonIndex < model->skeletonIds.size(); ++skeletonIndex)
				{
					const SkeletonAsset* skeleton = assets.SkeletonTryGet(model->skeletonIds[skeletonIndex]);
					if (!skeleton)
						continue;
					for (std::size_t boneIndex = 0; boneIndex < skeleton->joints.size(); ++boneIndex)
					{
						const SkeletonJoint& joint = skeleton->joints[boneIndex];
						if (!joint.reparented)
							continue;
						ProjectSkeletonBoneEntry entry;
						entry.Model = id;
						entry.SkeletonIndex = skeletonIndex;
						entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
						entry.ParentIndex = joint.parent;
						entry.LocalOffset = joint.localOffset;
						manifest.SkeletonBones.push_back(entry);
					}
				}
				for (std::uint32_t i = 0; i < model->materialIds.size(); ++i)
					manifest.Materials.push_back(ProjectOwnedAssetEntry{ model->materialIds[i], id, i });
				for (std::uint32_t i = 0; i < model->animationIds.size(); ++i)
					manifest.Animations.push_back(ProjectOwnedAssetEntry{ model->animationIds[i], id, i });
			}
			const std::vector<AssetId> textureIds = assets.ModelTextureIdsGet(id);
			for (std::uint32_t i = 0; i < textureIds.size(); ++i)
				manifest.ModelTextures.push_back(ProjectOwnedAssetEntry{ textureIds[i], id, i });
		}

		for (const AssetId id : referencedTextures)
		{
			const std::filesystem::path source = assets.TextureSourcePathGet(id);
			if (source.empty())
				continue; // embedded in a model, already copied with it
			ProjectTextureEntry entry;
			entry.Id = id;
			if (!shipAsset(source, entry.Path))
				return false;
			manifest.Textures.push_back(std::move(entry));
		}

		// Lua scripts are shipped as plain .lua files under Assets/Scripts; the
		// manifest maps session script ids to those relative paths. Every loaded
		// script ships so unattached editor scripts are kept too.
		for (const ScriptAsset& script : assets.ScriptsGet())
		{
			if (!script.Alive)
				continue;
			const std::string stem = ScriptFileStemGet(script.Name);
			std::filesystem::path relative = std::filesystem::path("Scripts") / (stem + ".lua");
			for (int suffix = 2; !usedPaths.insert(LowerString(relative.generic_string())).second; ++suffix)
				relative = std::filesystem::path("Scripts") / (stem + "_" + std::to_string(suffix) + ".lua");
			std::string writeError;
			if (!assets.ScriptSaveToFile(script.Id, assetsFolder / relative, writeError))
			{
				error = "Failed to save script '" + script.Name + "': " + writeError;
				return false;
			}
			manifest.Scripts.push_back(ProjectScriptEntry{ script.Id, relative.generic_string() });
		}

		if (!WriteTextFile(projectDirectory / ProjectDefaultScenePath, scene.SaveToString(), error))
			return false;
		if (!ProjectFileWrite(projectDirectory, manifest, error))
			return false;

		RUNE_INFO("Saved project '{}' to {} ({} models, {} textures, {} scripts, {} materials, {} animations)",
			name, projectDirectory.string(), manifest.Models.size(), manifest.Textures.size(),
			manifest.Scripts.size(), manifest.Materials.size(), manifest.Animations.size());
		return true;
	}

	bool ProjectLoad(const std::filesystem::path& projectDirectory, ProjectFile& project, Scene& scene,
		AssetRegistry& assets, std::string& error)
	{
		if (!ProjectFileRead(projectDirectory, project, error))
			return false;

		const std::filesystem::path assetsFolder = projectDirectory / "Assets";
		if (!std::filesystem::is_directory(assetsFolder) || !assets.SourceFolderSet(assetsFolder))
		{
			error = "Project assets folder is missing: " + assetsFolder.string();
			return false;
		}
		// Scripts belong to the project; drop any scripts loaded from a previous
		// project before importing this project's Assets/Scripts set.
		assets.ScriptsClear();

		std::unordered_map<AssetId, AssetId> modelRemap;
		std::unordered_map<AssetId, AssetId> textureRemap;
		std::unordered_map<AssetId, AssetId> materialRemap;
		std::unordered_map<AssetId, AssetId> animationRemap;
		std::unordered_map<AssetId, AssetId> scriptRemap;

		for (const ProjectModelEntry& entry : project.Models)
		{
			const AssetId loaded = assets.ModelLoad(entry.Path);
			if (loaded == INVALID_ASSET_ID)
			{
				error = "Failed to load model '" + entry.Path + "'";
				return false;
			}
			modelRemap[entry.Id] = loaded;
		}
		if (!RestoreSkeletonBoneEdits(assets, project, modelRemap, error))
			return false;
		for (const ProjectTextureEntry& entry : project.Textures)
		{
			const AssetId loaded = assets.TextureLoad(entry.Path);
			if (loaded == INVALID_ASSET_ID)
			{
				error = "Failed to load texture '" + entry.Path + "'";
				return false;
			}
			textureRemap[entry.Id] = loaded;
		}
		for (const ProjectOwnedAssetEntry& entry : project.ModelTextures)
		{
			const AssetId newModel = ModelLookupGet(modelRemap, entry.Model);
			if (newModel == INVALID_ASSET_ID)
				continue;
			const std::vector<AssetId> textureIds = assets.ModelTextureIdsGet(newModel);
			if (entry.Index < textureIds.size())
				textureRemap[entry.Id] = textureIds[entry.Index];
		}
		for (const ProjectOwnedAssetEntry& entry : project.Materials)
		{
			const AssetId newModel = ModelLookupGet(modelRemap, entry.Model);
			const ModelAsset* model = newModel != INVALID_ASSET_ID ? assets.ModelTryGet(newModel) : nullptr;
			if (model && entry.Index < model->materialIds.size())
				materialRemap[entry.Id] = model->materialIds[entry.Index];
		}
		for (const ProjectOwnedAssetEntry& entry : project.Animations)
		{
			const AssetId newModel = ModelLookupGet(modelRemap, entry.Model);
			const ModelAsset* model = newModel != INVALID_ASSET_ID ? assets.ModelTryGet(newModel) : nullptr;
			if (model && entry.Index < model->animationIds.size())
				animationRemap[entry.Id] = model->animationIds[entry.Index];
		}
		for (const ProjectScriptEntry& entry : project.Scripts)
		{
			const std::filesystem::path scriptPath = assetsFolder / entry.Path;
			const AssetId loaded = assets.ScriptLoadFromFile(scriptPath);
			if (loaded == INVALID_ASSET_ID)
			{
				error = "Failed to load script '" + scriptPath.string() + "'";
				return false;
			}
			scriptRemap[entry.Id] = loaded;
		}

		const std::filesystem::path scenePath = projectDirectory / project.Scene;
		if (!scene.LoadFromFile(scenePath))
		{
			error = "Failed to load scene '" + scenePath.string() + "'";
			return false;
		}

		// Scene files store session-local asset ids; translate them onto the ids
		// this session assigned when it loaded the project's models.
		Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId entity) {
			if (auto* mesh = registry.TryGet<MeshComponent>(entity))
			{
				if (mesh->Model != INVALID_ASSET_ID)
				{
					const AssetId oldModel = mesh->Model;
					mesh->Model = ModelLookupGet(modelRemap, oldModel);
					if (mesh->Model == INVALID_ASSET_ID)
						RUNE_WARN("Project '{}': scene references unknown model #{}, mesh hidden", project.Name, oldModel);
				}
				for (auto it = mesh->MaterialOverrides.begin(); it != mesh->MaterialOverrides.end();)
				{
					if (it->Material == INVALID_ASSET_ID)
					{
						++it;
						continue;
					}
					const AssetId oldMaterial = it->Material;
					const AssetId newMaterial = ModelLookupGet(materialRemap, oldMaterial);
					if (newMaterial == INVALID_ASSET_ID)
					{
						RUNE_WARN("Project '{}': dropping material override for unknown material #{}", project.Name, oldMaterial);
						it = mesh->MaterialOverrides.erase(it);
						continue;
					}
					it->Material = newMaterial;
					for (AssetId& textureId : it->Value.TextureIds)
					{
						if (textureId == INVALID_ASSET_ID)
							continue;
						textureId = ModelLookupGet(textureRemap, textureId);
					}
					++it;
				}
			}
			if (auto* animation = registry.TryGet<AnimationComponent>(entity))
			{
				if (animation->Animation != INVALID_ASSET_ID)
				{
					const AssetId oldAnimation = animation->Animation;
					animation->Animation = ModelLookupGet(animationRemap, oldAnimation);
					if (animation->Animation == INVALID_ASSET_ID)
						RUNE_WARN("Project '{}': animation #{} not found, using the mesh's primary clip", project.Name, oldAnimation);
				}
			}
			if (auto* scripts = registry.TryGet<ScriptComponent>(entity))
			{
				for (auto it = scripts->Scripts.begin(); it != scripts->Scripts.end();)
				{
					if (*it == INVALID_ASSET_ID)
					{
						++it;
						continue;
					}
					const auto found = scriptRemap.find(*it);
					if (found == scriptRemap.end())
					{
						RUNE_WARN("Project '{}': dropping script #{} not in manifest", project.Name, *it);
						it = scripts->Scripts.erase(it);
					}
					else
					{
						*it = found->second;
						++it;
					}
				}
			}
		});

		RUNE_INFO("Project '{}' loaded: {} model(s), {} texture(s), {} script(s), scene '{}'",
			project.Name, project.Models.size(), project.Textures.size(), project.Scripts.size(), project.Scene);
		return true;
	}
}
