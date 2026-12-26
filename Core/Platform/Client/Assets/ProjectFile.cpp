#include "ProjectFile.h"
#include "../ECS/Components.h"
#include "log/log.h"
#include <algorithm>
#include <cctype>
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
		}

		if (project.Scene.empty())
			project.Scene = "scene.rune";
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
		for (const ProjectOwnedAssetEntry& entry : project.Materials)
			manifest << "material " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		for (const ProjectOwnedAssetEntry& entry : project.Animations)
			manifest << "animation " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		for (const ProjectOwnedAssetEntry& entry : project.ModelTextures)
			manifest << "modeltexture " << entry.Id << ' ' << entry.Model << ' ' << entry.Index << '\n';
		return WriteTextFile(projectDirectory / ProjectFileName, manifest.str(), error);
	}

	bool ProjectSave(const Scene& scene, const AssetRegistry& assets,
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
		std::error_code ec;
		std::filesystem::create_directories(assetsFolder, ec);
		if (ec)
		{
			error = "Failed to create folder '" + assetsFolder.string() + "': " + ec.message();
			return false;
		}

		ProjectFile manifest;
		manifest.Name = name;
		manifest.Scene = "scene.rune";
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

		if (!WriteTextFile(projectDirectory / "scene.rune", scene.SaveToString(), error))
			return false;
		if (!ProjectFileWrite(projectDirectory, manifest, error))
			return false;

		RUNE_INFO("Saved project '{}' to {} ({} models, {} textures, {} materials, {} animations)",
			name, projectDirectory.string(), manifest.Models.size(), manifest.Textures.size(),
			manifest.Materials.size(), manifest.Animations.size());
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

		std::unordered_map<AssetId, AssetId> modelRemap;
		std::unordered_map<AssetId, AssetId> textureRemap;
		std::unordered_map<AssetId, AssetId> materialRemap;
		std::unordered_map<AssetId, AssetId> animationRemap;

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
		});

		RUNE_INFO("Project '{}' loaded: {} model(s), {} texture(s), scene '{}'",
			project.Name, project.Models.size(), project.Textures.size(), project.Scene);
		return true;
	}
}
