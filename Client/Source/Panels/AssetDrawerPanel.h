#pragma once
#include "Assets/AssetRegistry.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Rune
{
	class AssetDrawerPanel
	{
	public:
		using ModelAddCallback = std::function<void(AssetId, const std::string&)>;

		explicit AssetDrawerPanel(const AssetRegistry& assets);

		void Update(AssetRegistry& assets, float time, const ModelAddCallback& addModel);
		void Render(AssetRegistry& assets, float time, bool& visible, const ModelAddCallback& addModel);

	private:
		struct Entry
		{
			std::filesystem::path Path;
			std::string RelativePath;
			std::string Extension;
			std::uintmax_t Size = 0;
		};

		struct PendingAdd
		{
			AssetId Model = INVALID_ASSET_ID;
			std::string Name;
		};

		void Scan(AssetRegistry& assets);
		void ApplyFolder(AssetRegistry& assets);
		void QueueAdd(AssetRegistry& assets, AssetId modelId, const std::filesystem::path& path);

		char m_FolderBuffer[512]{};
		std::string m_FolderShown; // last registry source folder reflected in m_FolderBuffer
		char m_Filter[128]{};
		std::vector<Entry> m_Entries;
		std::vector<PendingAdd> m_PendingAdds;
		float m_NextScanTime = 0.0f;
	};
}
