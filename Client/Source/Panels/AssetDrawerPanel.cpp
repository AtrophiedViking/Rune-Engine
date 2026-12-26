#include "AssetDrawerPanel.h"
#include "Platform/FileDialog.h"
#include "log/log.h"
#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <system_error>

namespace Rune
{
	namespace
	{
		std::string ToLower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}
	}

	AssetDrawerPanel::AssetDrawerPanel(const AssetRegistry& assets)
	{
		const std::string folder = assets.SourceFolderGet().string();
		std::snprintf(m_FolderBuffer, sizeof(m_FolderBuffer), "%s", folder.c_str());
		m_FolderShown = folder;
	}

	void AssetDrawerPanel::Update(AssetRegistry& assets, float time, const ModelAddCallback& addModel)
	{
		// Opening a project switches the registry's asset folder; reflect it here.
		const std::string folder = assets.SourceFolderGet().string();
		if (folder != m_FolderShown)
		{
			std::snprintf(m_FolderBuffer, sizeof(m_FolderBuffer), "%s", folder.c_str());
			m_FolderShown = folder;
			Scan(assets);
			m_NextScanTime = time + 0.75f;
		}

		for (auto it = m_PendingAdds.begin(); it != m_PendingAdds.end();)
		{
			if (assets.ModelIsReady(it->Model))
			{
				const PendingAdd pending = *it;
				it = m_PendingAdds.erase(it);
				addModel(pending.Model, pending.Name);
			}
			else if (assets.ModelLoadFailed(it->Model))
			{
				RUNE_ERROR("Failed to load '{}' for scene", it->Name);
				it = m_PendingAdds.erase(it);
			}
			else
			{
				++it;
			}
		}

		if (time >= m_NextScanTime)
		{
			Scan(assets);
			m_NextScanTime = time + 0.75f;
		}
	}

	void AssetDrawerPanel::Render(AssetRegistry& assets, float time, bool& visible, const ModelAddCallback& addModel)
	{
		if (!ImGui::Begin("Asset Drawer", &visible, ImGuiWindowFlags_NoFocusOnAppearing))
		{
			ImGui::End();
			return;
		}

		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Source Folder");
		ImGui::SameLine();
		if (ImGui::Button("Browse..."))
		{
			std::filesystem::path picked;
			if (FolderDialogPick(picked))
			{
				const std::string pathString = picked.string();
				std::snprintf(m_FolderBuffer, sizeof(m_FolderBuffer), "%s", pathString.c_str());
				ApplyFolder(assets);
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Apply"))
			ApplyFolder(assets);

		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputText("##AssetSourceFolder", m_FolderBuffer, sizeof(m_FolderBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue))
			ApplyFolder(assets);

		bool hotReload = assets.HotReloadEnabledGet();
		if (ImGui::Checkbox("Hot Reload", &hotReload))
			assets.HotReloadEnabledSet(hotReload);
		ImGui::SameLine();
		if (ImGui::Button("Rescan"))
			Scan(assets);
		ImGui::SameLine();
		ImGui::TextDisabled("%zu files", m_Entries.size());

		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##AssetFilter", "Filter...", m_Filter, sizeof(m_Filter));
		ImGui::Separator();

		const std::string filter = ToLower(m_Filter);
		if (ImGui::BeginTable("##AssetEntries", 3,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
			ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Asset");
			ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 115.0f);
			ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 160.0f);
			ImGui::TableHeadersRow();

			for (const Entry& entry : m_Entries)
			{
				if (!filter.empty() && ToLower(entry.RelativePath).find(filter) == std::string::npos)
					continue;

				const bool isModel = entry.Extension == "glb" || entry.Extension == "gltf";
				const AssetId modelId = isModel ? assets.ModelFindByPath(entry.Path) : INVALID_ASSET_ID;
				const AssetId textureId = isModel ? INVALID_ASSET_ID : assets.TextureFindByPath(entry.Path);

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(entry.RelativePath.c_str());
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s\n%s · %.1f KB", entry.Path.string().c_str(),
						entry.Extension.c_str(), static_cast<double>(entry.Size) / 1024.0);
				}

				ImGui::TableSetColumnIndex(1);
				if (isModel)
				{
					const char* state = "Not loaded";
					if (modelId != INVALID_ASSET_ID)
					{
						if (assets.ModelIsReady(modelId))
							state = "Ready";
						else if (assets.ModelLoadFailed(modelId))
							state = "Failed";
						else
							state = "Loading...";
					}
					ImGui::TextUnformatted(state);
					if (modelId != INVALID_ASSET_ID)
					{
						ImGui::SameLine();
						ImGui::TextDisabled("#%u", modelId);
					}
				}
				else
				{
					ImGui::TextUnformatted(textureId != INVALID_ASSET_ID ? "Ready" : "Not loaded");
					if (textureId != INVALID_ASSET_ID)
					{
						ImGui::SameLine();
						ImGui::TextDisabled("#%u", textureId);
					}
				}

				ImGui::TableSetColumnIndex(2);
				const std::string label = entry.RelativePath;
				if (isModel)
				{
					if (ImGui::SmallButton(("Add##" + label).c_str()))
					{
						AssetId loadId = modelId;
						if (loadId == INVALID_ASSET_ID)
							loadId = assets.ModelLoadAsync(entry.Path);
						if (loadId != INVALID_ASSET_ID)
						{
							if (assets.ModelIsReady(loadId))
								addModel(loadId, entry.Path.stem().string());
							else if (assets.ModelLoadFailed(loadId))
								QueueAdd(assets, loadId, entry.Path);
							else
								m_PendingAdds.push_back(PendingAdd{ loadId, entry.Path.stem().string() });
						}
					}
					ImGui::SameLine();
					if (modelId == INVALID_ASSET_ID)
					{
						if (ImGui::SmallButton(("Load##" + label).c_str()))
							assets.ModelLoadAsync(entry.Path);
					}
					else if (assets.ModelIsReady(modelId) || assets.ModelLoadFailed(modelId))
					{
						if (ImGui::SmallButton(("Reload##" + label).c_str()))
							assets.ModelReload(modelId);
					}
					else
					{
						ImGui::TextDisabled("...");
					}
				}
				else if (textureId == INVALID_ASSET_ID)
				{
					if (ImGui::SmallButton(("Load##" + label).c_str()))
						assets.TextureLoad(entry.Path);
				}
				else
				{
					ImGui::TextDisabled("Watching");
				}
			}
			ImGui::EndTable();
		}

		ImGui::End();
	}

	void AssetDrawerPanel::QueueAdd(AssetRegistry& assets, AssetId modelId, const std::filesystem::path& path)
	{
		if (assets.ModelReload(modelId))
			m_PendingAdds.push_back(PendingAdd{ modelId, path.stem().string() });
	}

	void AssetDrawerPanel::Scan(AssetRegistry& assets)
	{
		m_Entries.clear();
		const std::filesystem::path folder = assets.SourceFolderGet();
		std::error_code ec;
		if (!std::filesystem::is_directory(folder, ec))
			return;

		std::filesystem::recursive_directory_iterator it(
			folder, std::filesystem::directory_options::skip_permission_denied, ec);
		const std::filesystem::recursive_directory_iterator end;
		while (!ec && it != end)
		{
			const std::filesystem::directory_entry entry = *it;
			it.increment(ec);
			if (ec)
			{
				ec.clear();
				continue;
			}
			if (!entry.is_regular_file(ec) || ec)
			{
				ec.clear();
				continue;
			}

			std::string extension = entry.path().extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (extension != ".glb" && extension != ".gltf" && extension != ".png" &&
				extension != ".jpg" && extension != ".jpeg" && extension != ".tga" && extension != ".bmp")
				continue;

			Entry item;
			item.Path = entry.path();
			item.Extension = extension.empty() ? "?" : extension.substr(1);
			std::error_code relativeError;
			item.RelativePath = std::filesystem::relative(item.Path, folder, relativeError).generic_string();
			if (relativeError)
				item.RelativePath = item.Path.filename().string();
			item.Size = entry.file_size(ec);
			if (ec)
			{
				ec.clear();
				item.Size = 0;
			}
			m_Entries.push_back(std::move(item));
		}

		std::sort(m_Entries.begin(), m_Entries.end(),
			[](const Entry& a, const Entry& b) { return a.RelativePath < b.RelativePath; });
	}

	void AssetDrawerPanel::ApplyFolder(AssetRegistry& assets)
	{
		if (!assets.SourceFolderSet(std::filesystem::path(m_FolderBuffer)))
		{
			RUNE_ERROR("Invalid asset source folder: {}", m_FolderBuffer);
			return;
		}
		const std::string normalized = assets.SourceFolderGet().string();
		std::snprintf(m_FolderBuffer, sizeof(m_FolderBuffer), "%s", normalized.c_str());
		m_FolderShown = normalized;
		Scan(assets);
		m_NextScanTime += 0.75f;
	}
}
