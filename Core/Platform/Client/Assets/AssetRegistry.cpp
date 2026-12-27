#include "AssetRegistry.h"
#include "AssetUpload.h"
#include "GLBLoader.h"
#include "ImageDecode.h"
#include "Application-Client.h"
#include "Renderer/VulkanRenderer.h"
#include "log/log.h"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <future>
#include <memory>
#include <utility>

namespace Rune
{
	namespace
	{
		std::string PathKeyGet(const std::filesystem::path& path)
		{
			std::error_code ec;
			std::filesystem::path normalized = std::filesystem::weakly_canonical(std::filesystem::absolute(path), ec);
			if (ec)
				normalized = std::filesystem::absolute(path).lexically_normal();
			std::string key = normalized.generic_string();
#if defined(PLATFORM_WINDOWS)
			std::transform(key.begin(), key.end(), key.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
			return key;
		}

		void FileStampGet(const std::filesystem::path& path,
			std::filesystem::file_time_type& writeTime, std::uintmax_t& fileSize)
		{
			std::error_code ec;
			writeTime = std::filesystem::last_write_time(path, ec);
			if (ec)
				writeTime = {};
			fileSize = std::filesystem::file_size(path, ec);
			if (ec)
				fileSize = 0;
		}
	}

	struct AssetRegistry::AsyncLoadJob
	{
		AssetId ModelId = INVALID_ASSET_ID;
		bool Reload = false;
		std::future<LoadedModel> Future;
	};

	AssetRegistry::AssetRegistry()
	{
		Renderer& renderer = Application::Get().RendererGet();
		m_Allocator = renderer.AllocatorGet();
		m_Device = renderer.LogicalDeviceGet();

		// Asset roots are supplied by the active project (ProjectLoad calls
		// SourceFolderSet); the registry does not implicitly fall back to files
		// inside the engine repository.
		m_SourceFolder.clear();
		m_ScriptsFolder.clear();

		const std::uint8_t white[4] = { 255, 255, 255, 255 };
		if (!TextureUpload(renderer, white, 1, 1, m_DefaultTexture))
			RUNE_WARN("Failed to create fallback texture");
	}

	AssetRegistry::~AssetRegistry()
	{
		m_AsyncLoads.clear();
		if (m_Allocator == VK_NULL_HANDLE)
			return;

		for (MeshAsset& mesh : m_Meshes)
		{
			MeshBufferDestroy(m_Allocator, mesh.vertexBuffer, mesh.vertexAlloc);
			MeshBufferDestroy(m_Allocator, mesh.indexBuffer, mesh.indexAlloc);
		}
		for (TextureAsset& texture : m_Textures)
			TextureDestroy(m_Device, m_Allocator, texture);
		TextureDestroy(m_Device, m_Allocator, m_DefaultTexture);
	}

	bool AssetRegistry::SourceFolderSet(const std::filesystem::path& folder)
	{
		if (folder.empty())
		{
			RUNE_WARN("AssetRegistry: source folder is empty");
			return false;
		}
		std::error_code ec;
		const std::filesystem::path fullPath = std::filesystem::weakly_canonical(
			std::filesystem::absolute(folder), ec);
		if (ec || !std::filesystem::is_directory(fullPath, ec) || ec)
		{
			RUNE_WARN("AssetRegistry: source folder is not a directory: {}", folder.string());
			return false;
		}
		m_SourceFolder = fullPath;
		m_ScriptsFolder = fullPath / "Scripts";
		RUNE_INFO("Asset source folder set to: {}", m_SourceFolder.string());
		return true;
	}

	void AssetRegistry::ScriptsFolderSet(const std::filesystem::path& folder)
	{
		m_ScriptsFolder = folder;
	}

	void AssetRegistry::ScriptsClear()
	{
		m_Scripts.clear();
	}

	std::filesystem::path AssetRegistry::ResolvePath(const std::filesystem::path& file) const
	{
		const std::filesystem::path base = file.is_absolute() ? file : (m_SourceFolder / file);
		std::error_code ec;
		const std::filesystem::path fullPath = std::filesystem::weakly_canonical(
			std::filesystem::absolute(base), ec);
		return ec ? std::filesystem::absolute(base).lexically_normal() : fullPath;
	}

	AssetId AssetRegistry::ReserveModel(const std::filesystem::path& fullPath, const std::string& cacheKey)
	{
		const AssetId modelId = static_cast<AssetId>(m_ModelRecords.size());
		ModelRecord record;
		record.SourcePath = fullPath;
		record.Model.name = fullPath.stem().string();
		m_ModelRecords.push_back(std::move(record));
		m_ModelCache.emplace(cacheKey, modelId);
		return modelId;
	}

	void AssetRegistry::StartModelLoad(const std::filesystem::path& fullPath, AssetId modelId, bool reload)
	{
		if (modelId >= m_ModelRecords.size())
			return;

		ModelRecord& record = m_ModelRecords[modelId];
		record.SourcePath = fullPath;
		record.State = AssetLoadState::Loading;
		FileStampGet(fullPath, record.LastWriteTime, record.FileSize);

		auto job = std::make_unique<AsyncLoadJob>();
		job->ModelId = modelId;
		job->Reload = reload;
		job->Future = std::async(std::launch::async, [fullPath]() -> LoadedModel {
			try
			{
				return GLBLoadModel(fullPath);
			}
			catch (const std::exception& error)
			{
				RUNE_ERROR("GLBLoad worker failed for '{}': {}", fullPath.string(), error.what());
				return LoadedModel{};
			}
		});
		m_AsyncLoads.push_back(std::move(job));
		RUNE_INFO("{} model asynchronously: {}", reload ? "Reloading" : "Loading", fullPath.filename().string());
	}

	AssetId AssetRegistry::ModelLoad(const std::filesystem::path& file)
	{
		const std::filesystem::path fullPath = ResolvePath(file);
		const std::string cacheKey = PathKeyGet(fullPath);
		if (auto it = m_ModelCache.find(cacheKey); it != m_ModelCache.end())
		{
			const AssetId cached = it->second;
			if (cached < m_ModelRecords.size() && m_ModelRecords[cached].State == AssetLoadState::Failed)
				StartModelLoad(fullPath, cached, true);
			return cached;
		}

		const AssetId modelId = ReserveModel(fullPath, cacheKey);
		FileStampGet(fullPath, m_ModelRecords[modelId].LastWriteTime, m_ModelRecords[modelId].FileSize);
		LoadedModel loaded = GLBLoadModel(fullPath);
		if (!loaded.Success)
		{
			m_ModelRecords[modelId].State = AssetLoadState::Failed;
			return INVALID_ASSET_ID;
		}
		return UploadGLB(std::move(loaded), modelId, false);
	}

	AssetId AssetRegistry::ModelLoadAsync(const std::filesystem::path& file)
	{
		const std::filesystem::path fullPath = ResolvePath(file);
		const std::string cacheKey = PathKeyGet(fullPath);
		if (auto it = m_ModelCache.find(cacheKey); it != m_ModelCache.end())
		{
			const AssetId cached = it->second;
			if (cached < m_ModelRecords.size() && m_ModelRecords[cached].State == AssetLoadState::Failed)
				StartModelLoad(fullPath, cached, true);
			return cached;
		}

		const AssetId modelId = ReserveModel(fullPath, cacheKey);
		StartModelLoad(fullPath, modelId, false);
		return modelId;
	}

	bool AssetRegistry::ModelReload(AssetId id)
	{
		if (id >= m_ModelRecords.size() || m_ModelRecords[id].State == AssetLoadState::Loading)
			return false;
		StartModelLoad(m_ModelRecords[id].SourcePath, id, true);
		return true;
	}

	AssetId AssetRegistry::ModelFindByPath(const std::filesystem::path& file) const
	{
		const std::string cacheKey = PathKeyGet(ResolvePath(file));
		const auto it = m_ModelCache.find(cacheKey);
		return it != m_ModelCache.end() ? it->second : INVALID_ASSET_ID;
	}

	std::filesystem::path AssetRegistry::ModelSourcePathGet(AssetId id) const
	{
		return id < m_ModelRecords.size() ? m_ModelRecords[id].SourcePath : std::filesystem::path{};
	}

	bool AssetRegistry::ModelIsReady(AssetId id) const
	{
		return id < m_ModelRecords.size() && m_ModelRecords[id].State == AssetLoadState::Ready;
	}

	bool AssetRegistry::ModelLoadFailed(AssetId id) const
	{
		return id < m_ModelRecords.size() && m_ModelRecords[id].State == AssetLoadState::Failed;
	}

	void AssetRegistry::Pump()
	{
		for (auto it = m_AsyncLoads.begin(); it != m_AsyncLoads.end();)
		{
			AsyncLoadJob& job = **it;
			if (job.Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
			{
				++it;
				continue;
			}

			LoadedModel loaded;
			try
			{
				loaded = job.Future.get();
			}
			catch (const std::exception& error)
			{
				RUNE_ERROR("Model load {} failed: {}", job.ModelId, error.what());
			}

			if (!loaded.Success)
			{
				if (job.ModelId < m_ModelRecords.size())
					m_ModelRecords[job.ModelId].State = AssetLoadState::Failed;
				RUNE_ERROR("Failed to load model {}", job.ModelId);
			}
			else
			{
				try
				{
					UploadGLB(std::move(loaded), job.ModelId, job.Reload);
					RUNE_INFO("Model {} finished {}", job.ModelId, job.Reload ? "hot reload" : "loading");
				}
				catch (const std::exception& error)
				{
					if (job.ModelId < m_ModelRecords.size())
						m_ModelRecords[job.ModelId].State = AssetLoadState::Failed;
					RUNE_ERROR("Failed to upload model {}: {}", job.ModelId, error.what());
				}
			}
			it = m_AsyncLoads.erase(it);
		}

		CheckHotReload();
	}

	void AssetRegistry::CheckHotReload()
	{
		if (!m_HotReloadEnabled)
			return;

		for (std::size_t i = 0; i < m_ModelRecords.size(); ++i)
		{
			ModelRecord& record = m_ModelRecords[i];
			if (record.State == AssetLoadState::Loading)
				continue;

			std::error_code ec;
			const auto writeTime = std::filesystem::last_write_time(record.SourcePath, ec);
			if (ec)
				continue;
			const auto fileSize = std::filesystem::file_size(record.SourcePath, ec);
			if (ec)
				continue;

			if (writeTime != record.LastWriteTime || fileSize != record.FileSize)
			{
				RUNE_INFO("Hot reload detected: {}", record.SourcePath.filename().string());
				StartModelLoad(record.SourcePath, static_cast<AssetId>(i), true);
			}
		}

		Renderer& renderer = Application::Get().RendererGet();
		for (auto& [textureId, record] : m_TextureRecords)
		{
			if (textureId >= m_Textures.size())
				continue;

			std::error_code ec;
			const auto writeTime = std::filesystem::last_write_time(record.SourcePath, ec);
			if (ec)
				continue;
			const auto fileSize = std::filesystem::file_size(record.SourcePath, ec);
			if (ec)
				continue;
			if (writeTime == record.LastWriteTime && fileSize == record.FileSize)
				continue;

			DecodedImage decoded;
			if (!ImageDecodeFromFile(record.SourcePath, decoded))
			{
				RUNE_WARN("Hot reload texture {} failed to decode '{}'", textureId, record.SourcePath.string());
				continue;
			}

			TextureAsset texture;
			if (!TextureUpload(renderer, decoded.Pixels.data(), decoded.Width, decoded.Height, texture))
				continue;

			if (m_Device != VK_NULL_HANDLE)
				vkDeviceWaitIdle(m_Device);
			TextureDestroy(m_Device, m_Allocator, m_Textures[textureId]);
			m_Textures[textureId] = texture;
			record.LastWriteTime = writeTime;
			record.FileSize = fileSize;
			++m_ContentRevision;
			RUNE_INFO("Hot reloaded texture {}", textureId);
		}
	}

	AssetId AssetRegistry::UploadGLB(LoadedModel&& loaded, AssetId modelId, bool reload)
	{
		ModelRecord* record = modelId < m_ModelRecords.size() ? &m_ModelRecords[modelId] : nullptr;
		if (reload && m_Device != VK_NULL_HANDLE)
			vkDeviceWaitIdle(m_Device);

		const std::vector<AssetId> oldMeshIds = (reload && record) ? record->MeshIds : std::vector<AssetId>{};
		const std::vector<AssetId> oldTextureIds = (reload && record) ? record->TextureIds : std::vector<AssetId>{};
		const std::vector<AssetId> oldMaterialIds = (reload && record) ? record->MaterialIds : std::vector<AssetId>{};
		const std::vector<AssetId> oldSkeletonIds = (reload && record) ? record->SkeletonIds : std::vector<AssetId>{};
		const std::vector<AssetId> oldAnimationIds = (reload && record) ? record->AnimationIds : std::vector<AssetId>{};

		Renderer& renderer = Application::Get().RendererGet();
		std::vector<AssetId> textureIds(loaded.textures.size(), INVALID_ASSET_ID);
		for (std::size_t i = 0; i < loaded.textures.size(); ++i)
		{
			LoadedModel::Texture& source = loaded.textures[i];
			TextureAsset texture;
			const bool created = TextureUpload(renderer, source.pixels.data(), source.width, source.height, texture);
			AssetId textureId = INVALID_ASSET_ID;
			const bool reuseSlot = reload && i < oldTextureIds.size() && oldTextureIds[i] < m_Textures.size();
			if (reuseSlot)
			{
				textureId = oldTextureIds[i];
				TextureDestroy(m_Device, m_Allocator, m_Textures[textureId]);
			}
			else if (created)
			{
				textureId = static_cast<AssetId>(m_Textures.size());
				m_Textures.emplace_back();
			}

			if (created)
			{
				m_Textures[textureId] = texture;
				textureIds[i] = textureId;
				RUNE_DEBUG("Loaded texture {} ({}x{})", textureId, texture.width, texture.height);
			}
			else
			{
				RUNE_WARN("Failed to upload texture {} ({}x{})", i, source.width, source.height);
			}
		}
		if (reload)
		{
			for (std::size_t i = loaded.textures.size(); i < oldTextureIds.size(); ++i)
			{
				if (oldTextureIds[i] < m_Textures.size())
					TextureDestroy(m_Device, m_Allocator, m_Textures[oldTextureIds[i]]);
			}
		}

		std::vector<AssetId> materialIds(loaded.materials.size(), INVALID_ASSET_ID);
		auto mapTexture = [&](AssetId localTextureId) -> AssetId {
			return localTextureId < textureIds.size() ? textureIds[localTextureId] : INVALID_ASSET_ID;
		};
		for (std::size_t i = 0; i < loaded.materials.size(); ++i)
		{
			MaterialAsset material = loaded.materials[i];
			for (AssetId& textureId : material.TextureIds)
				textureId = mapTexture(textureId);

			AssetId materialId = INVALID_ASSET_ID;
			if (reload && i < oldMaterialIds.size() && oldMaterialIds[i] < m_Materials.size())
			{
				materialId = oldMaterialIds[i];
				m_Materials[materialId] = material;
			}
			else
			{
				materialId = static_cast<AssetId>(m_Materials.size());
				m_Materials.push_back(material);
			}
			materialIds[i] = materialId;
			RUNE_DEBUG("Loaded material {}: '{}' baseColorTexture {}, metallicRoughnessTexture {}, normalTexture {}, "
				"emissiveTexture {}, occlusionTexture {}, textureSlots {}",
				materialId, material.name,
				material.TextureIds[MaterialTextureIndex(MaterialTextureSlot::BaseColor)],
				material.TextureIds[MaterialTextureIndex(MaterialTextureSlot::MetallicRoughness)],
				material.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Normal)],
				material.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Emissive)],
				material.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Occlusion)],
				static_cast<int>(std::count_if(material.TextureIds.begin(), material.TextureIds.end(),
					[](AssetId id) { return id != INVALID_ASSET_ID; })));
		}
		if (reload)
		{
			for (std::size_t i = loaded.materials.size(); i < oldMaterialIds.size(); ++i)
			{
				if (oldMaterialIds[i] < m_Materials.size())
					m_Materials[oldMaterialIds[i]] = {};
			}
		}

		std::vector<AssetId> skeletonIds;
		skeletonIds.reserve(loaded.skeletons.size());
		for (std::size_t i = 0; i < loaded.skeletons.size(); ++i)
		{
			SkeletonAsset& skeleton = loaded.skeletons[i];
			AssetId skeletonId = INVALID_ASSET_ID;
			if (reload && i < oldSkeletonIds.size() && oldSkeletonIds[i] < m_Skeletons.size())
			{
				skeletonId = oldSkeletonIds[i];
				m_Skeletons[skeletonId] = std::move(skeleton);
			}
			else
			{
				skeletonId = static_cast<AssetId>(m_Skeletons.size());
				m_Skeletons.push_back(std::move(skeleton));
			}
			skeletonIds.push_back(skeletonId);
			RUNE_DEBUG("Loaded skeleton {}: '{}' with {} joints",
				skeletonId, m_Skeletons[skeletonId].name, m_Skeletons[skeletonId].joints.size());
		}
		if (reload)
		{
			for (std::size_t i = loaded.skeletons.size(); i < oldSkeletonIds.size(); ++i)
			{
				if (oldSkeletonIds[i] < m_Skeletons.size())
					m_Skeletons[oldSkeletonIds[i]] = {};
			}
		}

		std::vector<AssetId> animationIds;
		animationIds.reserve(loaded.animations.size());
		for (std::size_t i = 0; i < loaded.animations.size(); ++i)
		{
			AnimationAsset& animation = loaded.animations[i];
			AssetId animationId = INVALID_ASSET_ID;
			if (reload && i < oldAnimationIds.size() && oldAnimationIds[i] < m_Animations.size())
			{
				animationId = oldAnimationIds[i];
				m_Animations[animationId] = std::move(animation);
			}
			else
			{
				animationId = static_cast<AssetId>(m_Animations.size());
				m_Animations.push_back(std::move(animation));
			}
			animationIds.push_back(animationId);
			RUNE_DEBUG("Loaded animation {}: '{}' with {} channels ({:.2f}s)",
				animationId, m_Animations[animationId].name, m_Animations[animationId].channels.size(),
				m_Animations[animationId].duration);
		}
		if (reload)
		{
			for (std::size_t i = loaded.animations.size(); i < oldAnimationIds.size(); ++i)
			{
				if (oldAnimationIds[i] < m_Animations.size())
					m_Animations[oldAnimationIds[i]] = {};
			}
		}

		for (const AssetId oldMeshId : oldMeshIds)
		{
			if (oldMeshId < m_Meshes.size())
			{
				MeshAsset& old = m_Meshes[oldMeshId];
				MeshBufferDestroy(m_Allocator, old.vertexBuffer, old.vertexAlloc);
				MeshBufferDestroy(m_Allocator, old.indexBuffer, old.indexAlloc);
				old = {};
			}
		}

		std::vector<AssetId> meshIds;
		meshIds.reserve(loaded.meshes.size());
		for (std::size_t meshIndex = 0; meshIndex < loaded.meshes.size(); ++meshIndex)
		{
			LoadedModel::Mesh& sourceMesh = loaded.meshes[meshIndex];
			AssetId meshAssetId = INVALID_ASSET_ID;
			if (reload && meshIndex < oldMeshIds.size() && oldMeshIds[meshIndex] < m_Meshes.size())
			{
				meshAssetId = oldMeshIds[meshIndex];
			}
			else
			{
				meshAssetId = static_cast<AssetId>(m_Meshes.size());
				m_Meshes.emplace_back();
			}

			MeshAsset mesh;
			mesh.name = sourceMesh.name;
			mesh.vertexCount = static_cast<std::uint32_t>(sourceMesh.vertices.size());
			mesh.indexCount = static_cast<std::uint32_t>(sourceMesh.indices.size());
			if (!sourceMesh.vertices.empty() && !sourceMesh.indices.empty())
			{
				MeshBufferUpload(m_Allocator, sourceMesh.vertices.data(), sourceMesh.vertices.size() * sizeof(Vertex),
					VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, mesh.vertexBuffer, mesh.vertexAlloc);
				MeshBufferUpload(m_Allocator, sourceMesh.indices.data(), sourceMesh.indices.size() * sizeof(std::uint32_t),
					VK_BUFFER_USAGE_INDEX_BUFFER_BIT, mesh.indexBuffer, mesh.indexAlloc);
			}

			for (MeshPrimitive& primitive : sourceMesh.primitives)
			{
				primitive.materialId = primitive.materialId < materialIds.size()
					? materialIds[primitive.materialId]
					: INVALID_ASSET_ID;
			}
			mesh.primitives = std::move(sourceMesh.primitives);
			mesh.skeletonIds = skeletonIds;
			mesh.primarySkeletonId = mesh.skeletonIds.empty() ? INVALID_ASSET_ID : mesh.skeletonIds.front();
			mesh.animationIds = animationIds;
			mesh.primaryAnimationId = mesh.animationIds.empty() ? INVALID_ASSET_ID : mesh.animationIds.front();
			mesh.boundsMin = sourceMesh.boundsMin;
			mesh.boundsMax = sourceMesh.boundsMax;
			mesh.hasBounds = sourceMesh.hasBounds;

			if (sourceMesh.hasBounds)
			{
				RUNE_DEBUG("Loaded mesh {} ('{}'): {} vertices, {} indices, bounds min ({:.2f}, {:.2f}, {:.2f}) max ({:.2f}, {:.2f}, {:.2f})",
					meshAssetId, mesh.name, mesh.vertexCount, mesh.indexCount,
					mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z,
					mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z);
			}

			m_Meshes[meshAssetId] = std::move(mesh);
			meshIds.push_back(meshAssetId);
		}

		ModelAsset model;
		model.name = record ? record->SourcePath.stem().string() : "Model";
		model.materialIds = materialIds;
		model.skeletonIds = skeletonIds;
		model.animationIds = animationIds;
		model.primarySkeletonId = skeletonIds.empty() ? INVALID_ASSET_ID : skeletonIds.front();
		model.primaryAnimationId = animationIds.empty() ? INVALID_ASSET_ID : animationIds.front();
		model.boundsMin = loaded.boundsMin;
		model.boundsMax = loaded.boundsMax;
		model.hasBounds = loaded.hasBounds;

		for (const LoadedModel::MeshNode& node : loaded.meshNodes)
		{
			if (node.meshIndex >= meshIds.size())
				continue;
			ModelMesh modelMesh;
			modelMesh.Mesh = meshIds[node.meshIndex];
			modelMesh.Name = node.name.empty() ? m_Meshes[modelMesh.Mesh].name : node.name;
			modelMesh.LocalTransform = node.localTransform;
			if (node.skinIndex >= 0 && static_cast<std::size_t>(node.skinIndex) < skeletonIds.size())
				modelMesh.Skeleton = skeletonIds[static_cast<std::size_t>(node.skinIndex)];
			model.meshes.push_back(std::move(modelMesh));
		}
		for (std::size_t meshIndex = 0; meshIndex < meshIds.size(); ++meshIndex)
		{
			const bool referenced = std::any_of(model.meshes.begin(), model.meshes.end(),
				[meshId = meshIds[meshIndex]](const ModelMesh& item) { return item.Mesh == meshId; });
			if (referenced)
				continue;
			ModelMesh modelMesh;
			modelMesh.Mesh = meshIds[meshIndex];
			modelMesh.Name = m_Meshes[modelMesh.Mesh].name;
			model.meshes.push_back(std::move(modelMesh));
		}

		if (record)
		{
			record->MeshIds = std::move(meshIds);
			record->Model = std::move(model);
			record->TextureIds = std::move(textureIds);
			record->MaterialIds = std::move(materialIds);
			record->SkeletonIds = std::move(skeletonIds);
			record->AnimationIds = std::move(animationIds);
			record->State = AssetLoadState::Ready;
		}
		++m_ContentRevision;
		RUNE_DEBUG("Created model {} with {} mesh(es), {} material(s), {} skeleton(s), {} animation(s)",
			modelId, record ? record->Model.meshes.size() : std::size_t{ 0 },
			record ? record->Model.materialIds.size() : std::size_t{ 0 },
			record ? record->Model.skeletonIds.size() : std::size_t{ 0 },
			record ? record->Model.animationIds.size() : std::size_t{ 0 });
		return modelId;
	}

	AssetId AssetRegistry::TextureLoad(const std::filesystem::path& file)
	{
		const std::filesystem::path fullPath = ResolvePath(file);
		const std::string cacheKey = PathKeyGet(fullPath);
		if (auto it = m_TextureCache.find(cacheKey); it != m_TextureCache.end())
			return it->second;

		DecodedImage decoded;
		if (!ImageDecodeFromFile(fullPath, decoded))
		{
			RUNE_WARN("TextureLoad: failed to load '{}'", fullPath.string());
			return INVALID_ASSET_ID;
		}

		TextureAsset texture;
		Renderer& renderer = Application::Get().RendererGet();
		if (!TextureUpload(renderer, decoded.Pixels.data(), decoded.Width, decoded.Height, texture))
			return INVALID_ASSET_ID;

		const AssetId textureId = static_cast<AssetId>(m_Textures.size());
		m_Textures.push_back(texture);
		m_TextureCache.emplace(cacheKey, textureId);
		TextureRecord record;
		record.SourcePath = fullPath;
		FileStampGet(fullPath, record.LastWriteTime, record.FileSize);
		m_TextureRecords.emplace(textureId, std::move(record));
		return textureId;
	}

	AssetId AssetRegistry::TextureFindByPath(const std::filesystem::path& file) const
	{
		const std::string cacheKey = PathKeyGet(ResolvePath(file));
		const auto it = m_TextureCache.find(cacheKey);
		return it != m_TextureCache.end() ? it->second : INVALID_ASSET_ID;
	}

	std::filesystem::path AssetRegistry::TextureSourcePathGet(AssetId id) const
	{
		const auto it = m_TextureRecords.find(id);
		return it != m_TextureRecords.end() ? it->second.SourcePath : std::filesystem::path{};
	}

	const ModelAsset& AssetRegistry::ModelGet(AssetId h) const
	{
		return m_ModelRecords.at(h).Model;
	}

	const ModelAsset* AssetRegistry::ModelTryGet(AssetId h) const
	{
		return h < m_ModelRecords.size() ? &m_ModelRecords[h].Model : nullptr;
	}

	std::vector<AssetId> AssetRegistry::ModelTextureIdsGet(AssetId id) const
	{
		if (id >= m_ModelRecords.size())
			return {};
		return m_ModelRecords[id].TextureIds;
	}

	std::vector<std::pair<AssetId, std::string>> AssetRegistry::ModelEntriesGet() const
	{
		std::vector<std::pair<AssetId, std::string>> entries;
		for (AssetId id = 0; id < m_ModelRecords.size(); ++id)
		{
			const ModelRecord& record = m_ModelRecords[id];
			if (record.State != AssetLoadState::Ready)
				continue;
			std::string label = record.SourcePath.empty()
				? record.Model.name
				: record.SourcePath.filename().string();
			if (label.empty())
				label = record.Model.name.empty() ? "Model #" + std::to_string(id) : record.Model.name;
			entries.emplace_back(id, std::move(label));
		}
		return entries;
	}

	const MeshAsset& AssetRegistry::MeshGet(AssetId h) const
	{
		return m_Meshes[h];
	}

	const MeshAsset* AssetRegistry::MeshTryGet(AssetId h) const
	{
		return h < m_Meshes.size() ? &m_Meshes[h] : nullptr;
	}

	const TextureAsset& AssetRegistry::TextureGet(AssetId h) const
	{
		return m_Textures[h];
	}

	const TextureAsset* AssetRegistry::TextureTryGet(AssetId h) const
	{
		return h < m_Textures.size() ? &m_Textures[h] : nullptr;
	}

	std::vector<std::pair<AssetId, std::string>> AssetRegistry::TextureEntriesGet() const
	{
		std::vector<std::pair<AssetId, std::string>> entries;
		entries.reserve(m_Textures.size());
		for (AssetId id = 0; id < m_Textures.size(); ++id)
		{
			const TextureAsset& texture = m_Textures[id];
			if (texture.view == VK_NULL_HANDLE)
				continue;
			std::string label;
			const auto record = m_TextureRecords.find(id);
			if (record != m_TextureRecords.end())
				label = record->second.SourcePath.filename().string();
			else
				label = "Embedded #" + std::to_string(id);
			label += " (" + std::to_string(texture.width) + "x" + std::to_string(texture.height) + ")";
			entries.emplace_back(id, std::move(label));
		}
		return entries;
	}

	const MaterialAsset* AssetRegistry::MaterialTryGet(AssetId h) const
	{
		return h < m_Materials.size() ? &m_Materials[h] : nullptr;
	}

	const SkeletonAsset* AssetRegistry::SkeletonTryGet(AssetId h) const
	{
		return h < m_Skeletons.size() ? &m_Skeletons[h] : nullptr;
	}

	const SkeletonAsset& AssetRegistry::SkeletonGet(AssetId h) const
	{
		return m_Skeletons[h];
	}

	bool AssetRegistry::SkeletonBoneReparent(AssetId h, int boneIndex, int newParentIndex, const glm::mat4& newLocalOffset)
	{
		if (h >= m_Skeletons.size())
			return false;
		SkeletonAsset& skeleton = m_Skeletons[h];
		const int jointCount = static_cast<int>(skeleton.joints.size());
		if (boneIndex < 0 || boneIndex >= jointCount)
			return false;
		if (newParentIndex < -1 || newParentIndex >= jointCount || newParentIndex == boneIndex)
			return false;
		if (skeleton.joints[static_cast<std::size_t>(boneIndex)].parent == newParentIndex)
		{
			skeleton.joints[static_cast<std::size_t>(boneIndex)].localOffset = newLocalOffset;
			skeleton.joints[static_cast<std::size_t>(boneIndex)].reparented = true;
			return true;
		}

		// Refuse to parent a bone under itself or one of its descendants.
		int ancestor = newParentIndex;
		int guard = 0;
		while (ancestor >= 0 && ancestor < jointCount && guard++ <= jointCount)
		{
			if (ancestor == boneIndex)
				return false;
			ancestor = skeleton.joints[static_cast<std::size_t>(ancestor)].parent;
		}

		skeleton.joints[static_cast<std::size_t>(boneIndex)].parent = newParentIndex;
		skeleton.joints[static_cast<std::size_t>(boneIndex)].localOffset = newLocalOffset;
		skeleton.joints[static_cast<std::size_t>(boneIndex)].reparented = true;

		// Rebuild parent-before-child evaluation order; a reparent can move a bone
		// to a later part of the skeleton.
		skeleton.evaluationOrder.clear();
		skeleton.evaluationOrder.reserve(static_cast<std::size_t>(jointCount));
		std::vector<std::uint8_t> emitted(static_cast<std::size_t>(jointCount), 0);
		while (skeleton.evaluationOrder.size() < static_cast<std::size_t>(jointCount))
		{
			bool progressed = false;
			for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
			{
				if (emitted[static_cast<std::size_t>(jointIndex)])
					continue;
				const int parent = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
				if (parent >= 0 && parent < jointCount &&
					!emitted[static_cast<std::size_t>(parent)])
				{
					continue;
				}
				emitted[static_cast<std::size_t>(jointIndex)] = 1;
				skeleton.evaluationOrder.push_back(static_cast<std::int32_t>(jointIndex));
				progressed = true;
			}
			if (!progressed)
			{
				for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
				{
					if (!emitted[static_cast<std::size_t>(jointIndex)])
					{
						emitted[static_cast<std::size_t>(jointIndex)] = 1;
						skeleton.evaluationOrder.push_back(static_cast<std::int32_t>(jointIndex));
					}
				}
			}
		}
		return true;
	}

	const AnimationAsset* AssetRegistry::AnimationTryGet(AssetId h) const
	{
		return h < m_Animations.size() ? &m_Animations[h] : nullptr;
	}

	const AnimationAsset& AssetRegistry::AnimationGet(AssetId h) const
	{
		return m_Animations[h];
	}

	std::string AssetRegistry::ScriptUniqueNameGet(const std::string& base) const
	{
		std::string name = base.empty() ? "Script" : base;
		const auto nameTaken = [&](const std::string& candidate) {
			return std::any_of(m_Scripts.begin(), m_Scripts.end(),
				[&](const ScriptAsset& script) { return script.Alive && script.Name == candidate; });
		};
		if (!nameTaken(name))
			return name;
		for (int suffix = 2; suffix < 10000; ++suffix)
		{
			std::string candidate = name + " " + std::to_string(suffix);
			if (!nameTaken(candidate))
				return candidate;
		}
		return name;
	}

	AssetId AssetRegistry::ScriptCreate(const std::string& name, ScriptKind kind)
	{
		ScriptAsset script;
		script.Id = static_cast<AssetId>(m_Scripts.size());
		script.Name = ScriptUniqueNameGet(name);
		script.Kind = kind;
		if (kind == ScriptKind::NodeGraph)
			ScriptNodeGraphSourceSync(script);
		else
			script.Source = ScriptDefaultSourceGet(script.Name);
		const std::string stem = ScriptStemGet(script.Name);
		if (!m_ScriptsFolder.empty())
		{
			std::error_code ec;
			script.SourcePath = m_ScriptsFolder / (stem + ".lua");
			for (int suffix = 2; std::filesystem::exists(script.SourcePath, ec); ++suffix)
				script.SourcePath = m_ScriptsFolder / (stem + "_" + std::to_string(suffix) + ".lua");

			std::string error;
			if (!ScriptFileWrite(script.SourcePath, script, error))
			{
				RUNE_WARN("Script '{}' created in memory only: {}", script.Name, error);
				script.Dirty = true;
			}
		}
		else
		{
			script.Dirty = true;
		}
		m_Scripts.push_back(std::move(script));
		return m_Scripts.back().Id;
	}

	bool AssetRegistry::ScriptDelete(AssetId id)
	{
		ScriptAsset* script = ScriptTryGetMutable(id);
		if (!script)
			return false;
		script->Alive = false;
		script->Name.clear();
		script->Source.clear();
		script->Nodes.clear();
		script->Links.clear();
		script->SourcePath.clear();
		script->Dirty = false;
		return true;
	}

	ScriptAsset* AssetRegistry::ScriptTryGetMutable(AssetId id)
	{
		return id < m_Scripts.size() && m_Scripts[id].Alive ? &m_Scripts[id] : nullptr;
	}

	const ScriptAsset* AssetRegistry::ScriptTryGet(AssetId id) const
	{
		return id < m_Scripts.size() && m_Scripts[id].Alive ? &m_Scripts[id] : nullptr;
	}

	AssetId AssetRegistry::ScriptLoadFromFile(const std::filesystem::path& file)
	{
		ScriptAsset script;
		std::string error;
		if (!ScriptFileRead(file, script, error))
		{
			RUNE_WARN("Script load failed: {}", error);
			return INVALID_ASSET_ID;
		}
		// Re-opening a project reloads its script files; reuse the existing script
		// id for the same source path and refresh its contents instead of adding
		// duplicate entries to the script selector.
		const std::string fileKey = PathKeyGet(file);
		for (ScriptAsset& existing : m_Scripts)
		{
			if (!existing.Alive || existing.SourcePath.empty() || PathKeyGet(existing.SourcePath) != fileKey)
				continue;
			const AssetId id = existing.Id;
			script.Id = id;
			script.Alive = true;
			existing = std::move(script);
			return id;
		}
		script.Id = static_cast<AssetId>(m_Scripts.size());
		script.Alive = true;
		const AssetId id = script.Id;
		m_Scripts.push_back(std::move(script));
		return id;
	}

	bool AssetRegistry::ScriptSave(AssetId id, std::string& error)
	{
		ScriptAsset* script = ScriptTryGetMutable(id);
		if (!script)
		{
			error = "Unknown script id #" + std::to_string(id);
			return false;
		}
		if (script->SourcePath.empty())
		{
			const std::string stem = ScriptStemGet(script->Name);
			std::error_code ec;
			std::filesystem::path path = m_ScriptsFolder / (stem + ".lua");
			for (int suffix = 2; std::filesystem::exists(path, ec); ++suffix)
				path = m_ScriptsFolder / (stem + "_" + std::to_string(suffix) + ".lua");
			script->SourcePath = path;
		}
		if (!ScriptFileWrite(script->SourcePath, *script, error))
			return false;
		script->Dirty = false;
		return true;
	}

	bool AssetRegistry::ScriptSaveToFile(AssetId id, const std::filesystem::path& file, std::string& error)
	{
		ScriptAsset* script = ScriptTryGetMutable(id);
		if (!script)
		{
			error = "Unknown script id #" + std::to_string(id);
			return false;
		}
		if (!ScriptFileWrite(file, *script, error))
			return false;
		script->SourcePath = file;
		script->Dirty = false;
		return true;
	}
}
