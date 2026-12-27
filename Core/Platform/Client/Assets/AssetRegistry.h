#pragma once
#include "AssetTypes.h"
#include "../Scripting/ScriptAsset.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Rune
{
	struct LoadedModel;

	class AssetRegistry
	{
	public:
		AssetRegistry();
		~AssetRegistry();

		// Model loading is path-cached and reference-shared: requests for the same
		// file resolve to one stable AssetId and one worker load.
		AssetId ModelLoad(const std::filesystem::path& file);
		AssetId ModelLoadAsync(const std::filesystem::path& file);
		bool ModelReload(AssetId id);
		bool ModelIsReady(AssetId id) const;
		bool ModelLoadFailed(AssetId id) const;
		AssetId ModelFindByPath(const std::filesystem::path& file) const;
		// Total reserved model slots (including loading/failed ones); ids are 0..count-1.
		std::size_t ModelCountGet() const { return m_ModelRecords.size(); }
		// Embedded textures owned by a model, in upload order.
		std::vector<AssetId> ModelTextureIdsGet(AssetId id) const;
		// Source file on disk for a reserved model, or empty when unknown.
		std::filesystem::path ModelSourcePathGet(AssetId id) const;

		// Complete worker parses and upload GPU resources on the main thread.
		void Pump();
		bool AsyncLoadsPending() const { return !m_AsyncLoads.empty(); }

		// Source root used to resolve relative asset paths and browse assets.
		bool SourceFolderSet(const std::filesystem::path& folder);
		const std::filesystem::path& SourceFolderGet() const { return m_SourceFolder; }
		std::filesystem::path ResolvePath(const std::filesystem::path& file) const;

		bool HotReloadEnabledGet() const { return m_HotReloadEnabled; }
		void HotReloadEnabledSet(bool enabled) { m_HotReloadEnabled = enabled; }
		std::uint64_t ContentRevisionGet() const { return m_ContentRevision; }

		AssetId TextureLoad(const std::filesystem::path& file);
		AssetId TextureFindByPath(const std::filesystem::path& file) const;
		// Source file on disk for a standalone texture, or empty for embedded textures.
		std::filesystem::path TextureSourcePathGet(AssetId id) const;

		const ModelAsset& ModelGet(AssetId h) const;
		const ModelAsset* ModelTryGet(AssetId h) const;
		// Ready models in stable AssetId order: (id, human-readable label).
		std::vector<std::pair<AssetId, std::string>> ModelEntriesGet() const;
		const MeshAsset& MeshGet(AssetId h) const;
		const MeshAsset* MeshTryGet(AssetId h) const;
		const TextureAsset& TextureGet(AssetId h) const;
		const TextureAsset* TextureTryGet(AssetId h) const;
		// Loaded textures in stable AssetId order: (id, human-readable label).
		std::vector<std::pair<AssetId, std::string>> TextureEntriesGet() const;
		const TextureAsset& DefaultTextureGet() const { return m_DefaultTexture; }
		const MaterialAsset* MaterialTryGet(AssetId h) const;
		const SkeletonAsset* SkeletonTryGet(AssetId h) const;
		const SkeletonAsset& SkeletonGet(AssetId h) const;
		// Reparents a joint inside a skeleton asset and rebuilds evaluation order.
		bool SkeletonBoneReparent(AssetId h, int boneIndex, int newParentIndex, const glm::mat4& newLocalOffset);
		const AnimationAsset* AnimationTryGet(AssetId h) const;
		const AnimationAsset& AnimationGet(AssetId h) const;

		// Lua scripts and node graph scripts (compiled to Lua on save) are
		// authored under Assets/Scripts and attached through ScriptComponent.
		// Both run through LuaScriptRuntime. Creating or editing a script does
		// not invalidate GPU asset resources.
		AssetId ScriptCreate(const std::string& name, ScriptKind kind = ScriptKind::Lua);
		bool ScriptDelete(AssetId id);
		ScriptAsset* ScriptTryGetMutable(AssetId id);
		const ScriptAsset* ScriptTryGet(AssetId id) const;
		const std::vector<ScriptAsset>& ScriptsGet() const { return m_Scripts; }
		// Removes all loaded project scripts (used when switching projects).
		void ScriptsClear();
		AssetId ScriptLoadFromFile(const std::filesystem::path& file);
		// Writes script.Source to its SourcePath (assigned when created/loaded).
		bool ScriptSave(AssetId id, std::string& error);
		bool ScriptSaveToFile(AssetId id, const std::filesystem::path& file, std::string& error);
		std::string ScriptUniqueNameGet(const std::string& base) const;
		void ScriptsFolderSet(const std::filesystem::path& folder);
		const std::filesystem::path& ScriptsFolderGet() const { return m_ScriptsFolder; }

	private:
		enum class AssetLoadState : std::uint8_t
		{
			Loading,
			Ready,
			Failed,
		};

		struct ModelRecord
		{
			std::filesystem::path SourcePath;
			AssetLoadState State = AssetLoadState::Loading;
			std::filesystem::file_time_type LastWriteTime{};
			std::uintmax_t FileSize = 0;
			ModelAsset Model;
			std::vector<AssetId> MeshIds;
			std::vector<AssetId> TextureIds;
			std::vector<AssetId> MaterialIds;
			std::vector<AssetId> SkeletonIds;
			std::vector<AssetId> AnimationIds;
		};

		struct TextureRecord
		{
			std::filesystem::path SourcePath;
			std::filesystem::file_time_type LastWriteTime{};
			std::uintmax_t FileSize = 0;
		};

		struct AsyncLoadJob;

		AssetId ReserveModel(const std::filesystem::path& fullPath, const std::string& cacheKey);
		void StartModelLoad(const std::filesystem::path& fullPath, AssetId modelId, bool reload);
		void CheckHotReload();
		AssetId UploadGLB(LoadedModel&& loaded, AssetId modelId, bool reload);

	private:
		VmaAllocator m_Allocator = VK_NULL_HANDLE;
		VkDevice m_Device = VK_NULL_HANDLE;
		TextureAsset m_DefaultTexture;
		std::vector<MeshAsset> m_Meshes;
		std::vector<ModelRecord> m_ModelRecords;
		std::unordered_map<std::string, AssetId> m_ModelCache;
		std::unordered_map<std::string, AssetId> m_TextureCache;
		std::vector<TextureAsset> m_Textures;
		std::unordered_map<AssetId, TextureRecord> m_TextureRecords;
		std::vector<MaterialAsset> m_Materials;
		std::vector<SkeletonAsset> m_Skeletons;
		std::vector<AnimationAsset> m_Animations;
		std::vector<ScriptAsset> m_Scripts;
		std::vector<std::unique_ptr<AsyncLoadJob>> m_AsyncLoads;
		std::filesystem::path m_SourceFolder;
		std::filesystem::path m_ScriptsFolder;
		bool m_HotReloadEnabled = true;
		std::uint64_t m_ContentRevision = 0;
	};
}
