#include "ProjectFile.h"
#include "../ECS/Components.h"
#include "../Character/CharacterRuntime.h"
#include "../Physics/PhysicsColliderUtils.h"
#include "../Scripting/GameplayTemplate.h"
#include "Platform/RunePlatform.h"
#include "log/log.h"
#include <algorithm>
#include <cctype>
#include <cmath>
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

		bool RestoreSkeletonJointEdits(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			if (project.SkeletonJointEdits.empty())
				return true;
			for (const auto& [savedModelId, loadedModelId] : modelRemap)
			{
				const ModelAsset* model = assets.ModelTryGet(loadedModelId);
				if (!model)
					continue;
				for (std::uint32_t skeletonIndex = 0; skeletonIndex < model->skeletonIds.size(); ++skeletonIndex)
				{
					std::vector<const ProjectSkeletonJointEditEntry*> edits;
					for (const ProjectSkeletonJointEditEntry& entry : project.SkeletonJointEdits)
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
					for (const ProjectSkeletonJointEditEntry* entry : edits)
					{
						if (entry->BoneIndex < 0 || entry->BoneIndex >= jointCount ||
							skeleton->joints[static_cast<std::size_t>(entry->BoneIndex)].added)
						{
							error = "Project '" + project.Name + "': invalid skeleton joint edit for bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
						if (!entry->Name.empty() &&
							!assets.SkeletonBoneRename(skeletonId, entry->BoneIndex, entry->Name))
						{
							error = "Project '" + project.Name + "': failed to restore bone name for bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
						if (!assets.SkeletonBoneControlSet(skeletonId, entry->BoneIndex, entry->Control))
						{
							error = "Project '" + project.Name + "': failed to restore bone control flag for bone " +
								std::to_string(entry->BoneIndex);
							return false;
						}
					}
				}
			}
			return true;
		}

		bool RestoreSkeletonControlBones(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			if (project.SkeletonControlBones.empty() && project.SkeletonAddedBones.empty())
				return true;
			struct CreatedJoint
			{
				std::int32_t BoneIndex = -1;
				std::int32_t ParentIndex = -1;
				std::string Name;
				glm::mat4 LocalBind{ 1.0f };
				bool Control = false;
			};
			for (const auto& [savedModelId, loadedModelId] : modelRemap)
			{
				const ModelAsset* model = assets.ModelTryGet(loadedModelId);
				if (!model)
					continue;
				for (std::uint32_t skeletonIndex = 0; skeletonIndex < model->skeletonIds.size(); ++skeletonIndex)
				{
					std::vector<CreatedJoint> entries;
					for (const ProjectSkeletonControlBoneEntry& entry : project.SkeletonControlBones)
					{
						if (entry.Model == savedModelId && entry.SkeletonIndex == skeletonIndex)
							entries.push_back(CreatedJoint{ entry.BoneIndex, entry.ParentIndex, entry.Name, entry.LocalBind, true });
					}
					for (const ProjectSkeletonAddedBoneEntry& entry : project.SkeletonAddedBones)
					{
						if (entry.Model == savedModelId && entry.SkeletonIndex == skeletonIndex)
							entries.push_back(CreatedJoint{ entry.BoneIndex, entry.ParentIndex, entry.Name, entry.LocalBind, false });
					}
					if (entries.empty())
						continue;
					std::sort(entries.begin(), entries.end(),
						[](const CreatedJoint& a, const CreatedJoint& b) { return a.BoneIndex < b.BoneIndex; });
					const AssetId skeletonId = model->skeletonIds[skeletonIndex];
					const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
					if (!skeleton)
					{
						error = "Project '" + project.Name + "': skeleton #" +
							std::to_string(skeletonIndex) + " is missing";
						return false;
					}
					for (const CreatedJoint& entry : entries)
					{
						if (entry.BoneIndex != static_cast<std::int32_t>(skeleton->joints.size()))
						{
							error = "Project '" + project.Name + "': invalid created bone index " +
								std::to_string(entry.BoneIndex);
							return false;
						}
						const int added = entry.Control
							? assets.SkeletonControlBoneAdd(skeletonId, entry.Name, -1, glm::mat4(1.0f))
							: assets.SkeletonBoneAdd(skeletonId, entry.Name, -1, glm::mat4(1.0f));
						if (added < 0)
						{
							error = "Project '" + project.Name + "': failed to restore created bone " +
								std::to_string(entry.BoneIndex);
							return false;
						}
					}
					for (const CreatedJoint& entry : entries)
					{
						if (!assets.SkeletonBoneUpdate(skeletonId, entry.BoneIndex, entry.Name,
							entry.ParentIndex, entry.LocalBind))
						{
							error = "Project '" + project.Name + "': failed to restore created bone hierarchy for " +
								std::to_string(entry.BoneIndex);
							return false;
						}
					}
				}
			}
			return true;
		}

		bool RestoreSkeletonIkSolvers(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			if (project.SkeletonIkSolvers.empty())
				return true;
			for (const auto& [savedModelId, loadedModelId] : modelRemap)
			{
				const ModelAsset* model = assets.ModelTryGet(loadedModelId);
				if (!model)
					continue;
				for (std::uint32_t skeletonIndex = 0; skeletonIndex < model->skeletonIds.size(); ++skeletonIndex)
				{
					const AssetId skeletonId = model->skeletonIds[skeletonIndex];
					for (const ProjectSkeletonIkSolverEntry& entry : project.SkeletonIkSolvers)
					{
						if (entry.Model != savedModelId || entry.SkeletonIndex != skeletonIndex)
							continue;
						SkeletonIkSolver solver;
						solver.name = entry.Name;
						solver.type = entry.Type;
						solver.endBone = entry.EndBone;
						solver.targetBone = entry.TargetBone;
						solver.chainRootBone = entry.ChainRootBone;
						solver.chainLength = entry.ChainLength;
						solver.iterations = entry.Iterations;
						solver.poleBone = entry.PoleBone;
						solver.poleVector = entry.PoleVector;
						solver.weight = entry.Weight;
						solver.maxAngleDegrees = entry.MaxAngleDegrees;
						solver.stretch = entry.Stretch;
						solver.enabled = entry.Enabled;
						solver.switchAction = entry.SwitchAction;
						if (assets.SkeletonIkSolverAdd(skeletonId, solver) < 0)
						{
							error = "Project '" + project.Name + "': failed to restore IK solver '" + entry.Name + "'";
							return false;
						}
					}
				}
			}
			return true;
		}

		bool RestoreSkeletonBinds(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			for (const ProjectSkeletonBindEntry& entry : project.SkeletonBinds)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				const AssetId skeletonId = model->skeletonIds[entry.SkeletonIndex];
				if (!assets.SkeletonBoneBindSet(skeletonId, entry.BoneIndex, entry.LocalBind))
				{
					error = "Project '" + project.Name + "': failed to restore control bind transform for bone " +
						std::to_string(entry.BoneIndex);
					return false;
				}
			}
			return true;
		}

		bool RestoreSkeletonRigData(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			for (const ProjectSkeletonRigConstraintEntry& entry : project.SkeletonRigConstraints)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				SkeletonRigConstraint constraint;
				constraint.name = entry.Name;
				constraint.type = entry.Type;
				constraint.targetBone = entry.TargetBone;
				constraint.sourceBone = entry.SourceBone;
				constraint.copyPosition = entry.CopyPosition;
				constraint.copyRotation = entry.CopyRotation;
				constraint.copyScale = entry.CopyScale;
				constraint.weight = entry.Weight;
				constraint.offset = entry.Offset;
				constraint.enabled = entry.Enabled;
				if (assets.SkeletonRigConstraintAdd(model->skeletonIds[entry.SkeletonIndex], constraint) < 0)
				{
					error = "Project '" + project.Name + "': failed to restore rig constraint '" + entry.Name + "'";
					return false;
				}
			}
			for (const ProjectSkeletonSocketEntry& entry : project.SkeletonSockets)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				SkeletonSocket socket;
				socket.name = entry.Name;
				socket.boneIndex = entry.BoneIndex;
				socket.localTransform = entry.LocalTransform;
				if (assets.SkeletonSocketAdd(model->skeletonIds[entry.SkeletonIndex], socket) < 0)
				{
					error = "Project '" + project.Name + "': failed to restore socket '" + entry.Name + "'";
					return false;
				}
			}
			// Group control bindings by model/skeleton/bone.
			for (const ProjectSkeletonBindingEntry& entry : project.SkeletonBindings)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				const AssetId skeletonId = model->skeletonIds[entry.SkeletonIndex];
				const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
				if (!skeleton || entry.BoneIndex < 0 || entry.BoneIndex >= static_cast<int>(skeleton->joints.size()))
					continue;
				std::vector<SkeletonControlBinding> bindings =
					skeleton->joints[static_cast<std::size_t>(entry.BoneIndex)].controlBindings;
				SkeletonControlBinding binding;
				binding.inputAction = entry.Action;
				binding.channel = entry.Channel;
				binding.scale = entry.Scale;
				binding.enabled = entry.Enabled;
				binding.target = entry.Target;
				binding.targetName = entry.TargetName;
				bindings.push_back(std::move(binding));
				assets.SkeletonBoneControlBindingsSet(skeletonId, entry.BoneIndex, bindings);
			}
			return true;
		}

		bool RestoreSkeletonCharacterRig(AssetRegistry& assets, const ProjectFile& project,
			const std::unordered_map<AssetId, AssetId>& modelRemap, std::string& error)
		{
			(void)error;
			// Control shapes/colors and humanoid profiles are stored as whole
			// skeleton snapshots so editor-created controls keep their styling.
			for (const ProjectSkeletonControlStyleEntry& entry : project.SkeletonControlStyles)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				const AssetId skeletonId = model->skeletonIds[entry.SkeletonIndex];
				const SkeletonAsset* source = assets.SkeletonTryGet(skeletonId);
				if (!source || entry.BoneIndex < 0 || entry.BoneIndex >= static_cast<int>(source->joints.size()))
					continue;
				SkeletonAsset copy = *source;
				SkeletonJoint& joint = copy.joints[static_cast<std::size_t>(entry.BoneIndex)];
				joint.controlShape = entry.Shape;
				joint.controlColor = entry.Color;
				joint.controlSize = entry.Size;
				assets.SkeletonSet(skeletonId, copy);
			}
			for (const ProjectSkeletonHumanoidEntry& entry : project.SkeletonHumanoids)
			{
				const AssetId loadedModelId = ModelLookupGet(modelRemap, entry.Model);
				const ModelAsset* model = loadedModelId != INVALID_ASSET_ID ? assets.ModelTryGet(loadedModelId) : nullptr;
				if (!model || entry.SkeletonIndex >= model->skeletonIds.size())
					continue;
				const AssetId skeletonId = model->skeletonIds[entry.SkeletonIndex];
				const SkeletonAsset* source = assets.SkeletonTryGet(skeletonId);
				if (!source)
					continue;
				SkeletonAsset copy = *source;
				copy.humanoid = entry.Profile;
				copy.humanoid.assigned = true;
				assets.SkeletonSet(skeletonId, copy);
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
			else if (key == "skeletonjoint")
			{
				ProjectSkeletonJointEditEntry entry;
				int control = entry.Control ? 1 : 0;
				if (row >> entry.Model >> entry.SkeletonIndex >> entry.BoneIndex >>
					control >> std::quoted(entry.Name))
				{
					entry.Control = control != 0;
					if (entry.Model != INVALID_ASSET_ID && entry.BoneIndex >= 0)
						project.SkeletonJointEdits.push_back(std::move(entry));
				}
			}
			else if (key == "skeletoncontrol")
			{
				ProjectSkeletonControlBoneEntry entry;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex >>
					entry.BoneIndex >> entry.ParentIndex >> std::quoted(entry.Name));
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.LocalBind[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID && entry.BoneIndex >= 0)
					project.SkeletonControlBones.push_back(std::move(entry));
			}
			else if (key == "skeletonboneadd")
			{
				ProjectSkeletonAddedBoneEntry entry;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex >>
					entry.BoneIndex >> entry.ParentIndex >> std::quoted(entry.Name));
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.LocalBind[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID && entry.BoneIndex >= 0)
					project.SkeletonAddedBones.push_back(std::move(entry));
			}
			else if (key == "skeletonik")
			{
				ProjectSkeletonIkSolverEntry entry;
				int enabled = entry.Enabled ? 1 : 0;
				if (row >> entry.Model >> entry.SkeletonIndex >> entry.EndBone >> entry.TargetBone >>
					entry.ChainLength >> entry.Iterations >> enabled >> std::quoted(entry.Name))
				{
					entry.Enabled = enabled != 0;
					int type = static_cast<int>(entry.Type);
					int stretch = entry.Stretch ? 1 : 0;
					if (row >> type >> entry.ChainRootBone >> entry.PoleBone
						>> entry.PoleVector.x >> entry.PoleVector.y >> entry.PoleVector.z
						>> entry.Weight >> entry.MaxAngleDegrees >> stretch)
					{
						entry.Type = static_cast<SkeletonIkType>(glm::clamp(type, 0, 3));
						entry.Stretch = stretch != 0;
						std::string switchAction;
						if (row >> std::quoted(switchAction))
							entry.SwitchAction = switchAction;
					}
					if (entry.Model != INVALID_ASSET_ID)
						project.SkeletonIkSolvers.push_back(std::move(entry));
				}
			}
			else if (key == "skeletonbind")
			{
				ProjectSkeletonBindEntry entry;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex >> entry.BoneIndex);
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.LocalBind[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID)
					project.SkeletonBinds.push_back(entry);
			}
			else if (key == "skeletonrigconstraint")
			{
				ProjectSkeletonRigConstraintEntry entry;
				int type = 0;
				int copyPosition = 1;
				int copyRotation = 1;
				int copyScale = 1;
				int enabled = 1;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex >> std::quoted(entry.Name)
					>> type >> entry.TargetBone >> entry.SourceBone >> copyPosition >> copyRotation >> copyScale
					>> entry.Weight >> enabled);
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.Offset[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID)
				{
					entry.Type = static_cast<SkeletonRigConstraintType>(glm::clamp(type, 0, 2));
					entry.CopyPosition = copyPosition != 0;
					entry.CopyRotation = copyRotation != 0;
					entry.CopyScale = copyScale != 0;
					entry.Enabled = enabled != 0;
					project.SkeletonRigConstraints.push_back(std::move(entry));
				}
			}
			else if (key == "skeletonsocket")
			{
				ProjectSkeletonSocketEntry entry;
				bool valid = static_cast<bool>(row >> entry.Model >> entry.SkeletonIndex
					>> std::quoted(entry.Name) >> entry.BoneIndex);
				for (int column = 0; column < 4 && valid; ++column)
				{
					for (int line = 0; line < 4; ++line)
					{
						if (!(row >> entry.LocalTransform[column][line]))
						{
							valid = false;
							break;
						}
					}
				}
				if (valid && entry.Model != INVALID_ASSET_ID)
					project.SkeletonSockets.push_back(std::move(entry));
			}
			else if (key == "skeletonbinding")
			{
				ProjectSkeletonBindingEntry entry;
				int channel = 0;
				int enabled = 1;
				if (row >> entry.Model >> entry.SkeletonIndex >> entry.BoneIndex
					>> std::quoted(entry.Action) >> channel >> entry.Scale >> enabled)
				{
					entry.Channel = static_cast<SkeletonControlChannel>(glm::clamp(channel, 0, 6));
					entry.Enabled = enabled != 0;
					int target = 0;
					if (row >> target >> std::quoted(entry.TargetName))
						entry.Target = static_cast<SkeletonControlBindingTarget>(glm::clamp(target, 0, 2));
					if (entry.Model != INVALID_ASSET_ID)
						project.SkeletonBindings.push_back(std::move(entry));
				}
			}
			else if (key == "skeletonstyle")
			{
				ProjectSkeletonControlStyleEntry entry;
				int shape = 0;
				if (row >> entry.Model >> entry.SkeletonIndex >> entry.BoneIndex >> shape
					>> entry.Color.x >> entry.Color.y >> entry.Color.z >> entry.Size)
				{
					entry.Shape = static_cast<SkeletonControlShape>(glm::clamp(shape, 0, 4));
					project.SkeletonControlStyles.push_back(std::move(entry));
				}
			}
			else if (key == "skeletonhumanoid")
			{
				ProjectSkeletonHumanoidEntry entry;
				SkeletonHumanoidProfile& p = entry.Profile;
				if (row >> entry.Model >> entry.SkeletonIndex
					>> p.hips >> p.spine >> p.chest >> p.neck >> p.head
					>> p.leftShoulder >> p.leftUpperArm >> p.leftLowerArm >> p.leftHand
					>> p.rightShoulder >> p.rightUpperArm >> p.rightLowerArm >> p.rightHand
					>> p.leftUpperLeg >> p.leftLowerLeg >> p.leftFoot
					>> p.rightUpperLeg >> p.rightLowerLeg >> p.rightFoot)
				{
					p.assigned = true;
					project.SkeletonHumanoids.push_back(entry);
				}
			}
			else if (key == "retargetanim")
			{
				ProjectRetargetAnimationEntry entry;
				std::size_t channelCount = 0;
				if (row >> entry.Id >> entry.Model >> entry.SkeletonIndex
					>> entry.Animation.duration >> std::quoted(entry.Animation.name) >> channelCount &&
					entry.Id != INVALID_ASSET_ID && entry.Model != INVALID_ASSET_ID)
				{
					channelCount = (std::min)(channelCount, static_cast<std::size_t>(4096));
					entry.Animation.channels.resize(channelCount);
					entry.Animation.generated = true;
					project.RetargetAnimations.push_back(std::move(entry));
				}
			}
			else if (key == "retargetchannel")
			{
				AssetId id = INVALID_ASSET_ID;
				std::size_t channelIndex = 0;
				std::uint32_t nodeIndex = 0;
				int path = 0;
				int interpolation = 0;
				std::size_t keyCount = 0;
				if (row >> id >> channelIndex >> nodeIndex >> path >> interpolation >> keyCount)
				{
					for (ProjectRetargetAnimationEntry& entry : project.RetargetAnimations)
					{
						if (entry.Id != id || channelIndex >= entry.Animation.channels.size())
							continue;
						AnimationChannel& channel = entry.Animation.channels[channelIndex];
						channel.nodeIndex = nodeIndex;
						channel.path = static_cast<AnimationPath>(glm::clamp(path, 0, 2));
						channel.interpolation = static_cast<AnimationInterpolation>(glm::clamp(interpolation, 0, 2));
						channel.keyframes.resize((std::min)(keyCount, static_cast<std::size_t>(200000)));
						break;
					}
				}
			}
			else if (key == "retargetkey")
			{
				AssetId id = INVALID_ASSET_ID;
				std::size_t channelIndex = 0;
				std::size_t keyIndex = 0;
				float time = 0.0f;
				glm::vec4 value(0.0f);
				if (row >> id >> channelIndex >> keyIndex >> time
					>> value.x >> value.y >> value.z >> value.w)
				{
					for (ProjectRetargetAnimationEntry& entry : project.RetargetAnimations)
					{
						if (entry.Id != id || channelIndex >= entry.Animation.channels.size())
							continue;
						AnimationChannel& channel = entry.Animation.channels[channelIndex];
						if (keyIndex < channel.keyframes.size())
						{
							channel.keyframes[keyIndex].time = time;
							channel.keyframes[keyIndex].value = value;
						}
						break;
					}
				}
			}
			else if (key == "inputcontext")
			{
				InputContext context;
				int enabled = 1;
				if (row >> std::quoted(context.Name) >> enabled)
				{
					context.Enabled = enabled != 0;
					project.InputContexts.push_back(std::move(context));
				}
			}
			else if (key == "inputaction")
			{
				InputAction action;
				int type = 0;
				if (row >> type >> std::quoted(action.Name))
				{
					action.Type = static_cast<InputActionType>(glm::clamp(type, 0, 3));
					int enabled = 1;
					int composite = 0;
					int keys[4]{ 87, 83, 65, 68 };
					std::string context;
					if (row >> std::quoted(context) >> enabled >> action.DeadZone >> composite
						>> keys[0] >> keys[1] >> keys[2] >> keys[3])
					{
						action.Context = context;
						action.Enabled = enabled != 0;
						action.DeadZone = glm::clamp(action.DeadZone, 0.0f, 0.95f);
						action.Composite = static_cast<InputCompositeType>(glm::clamp(composite, 0, 1));
						for (int i = 0; i < 4; ++i)
							action.CompositeKeys[static_cast<std::size_t>(i)] = keys[i];
						float responseExponent = 1.0f;
						int behavior = 0;
						float holdThreshold = 0.35f;
						float repeatInterval = 0.12f;
						std::string deviceProfile = "Default";
						std::string chord;
						if (row >> responseExponent >> behavior >> holdThreshold >> repeatInterval
							>> std::quoted(deviceProfile) >> std::quoted(chord))
						{
							action.ResponseExponent = (std::max)(0.1f, responseExponent);
							action.Behavior = static_cast<InputActionBehavior>(glm::clamp(behavior, 0, 3));
							action.HoldThreshold = (std::max)(0.0f, holdThreshold);
							action.RepeatInterval = (std::max)(0.01f, repeatInterval);
							action.DeviceProfile = deviceProfile;
							action.RequiredHeldAction = chord;
						}
					}
					project.InputActions.push_back(std::move(action));
				}
			}
			else if (key == "inputbinding")
			{
				std::string actionName;
				InputBinding binding;
				int type = 0;
				int invert = 0;
				if (row >> std::quoted(actionName) >> type >> binding.Code >> binding.Component
					>> binding.Scale >> invert)
				{
					binding.Type = static_cast<InputSourceType>(glm::clamp(type, 0, 4));
					binding.Invert = invert != 0;
					int modifier = 0;
					if (row >> modifier)
						binding.Modifier = static_cast<InputModifier>(glm::clamp(modifier, 0, 3));
					for (InputAction& action : project.InputActions)
					{
						if (action.Name == actionName)
						{
							action.Bindings.push_back(binding);
							break;
						}
					}
				}
			}
		}

		if (project.Scene.empty())
			project.Scene = ProjectDefaultScenePath;
		// Older generated Move bindings stored GLFW's left-stick Y unchanged,
		// which moved the character backwards. Migrate only that exact legacy
		// default; custom scales/inversions are left untouched.
		for (InputAction& action : project.InputActions)
		{
			if (action.Name != "Move")
				continue;
			for (InputBinding& binding : action.Bindings)
			{
				if (binding.Type == InputSourceType::GamepadAxis && binding.Code == 1 &&
					binding.Component == 1 && binding.Modifier == InputModifier::None &&
					!binding.Invert && std::abs(binding.Scale - 1.0f) < 0.0001f)
				{
					binding.Scale = -1.0f;
				}
			}
		}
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
		if (!project.SkeletonBones.empty() || !project.SkeletonJointEdits.empty() ||
			!project.SkeletonControlBones.empty() || !project.SkeletonAddedBones.empty() ||
			!project.SkeletonIkSolvers.empty() || !project.SkeletonBinds.empty() ||
			!project.SkeletonRigConstraints.empty() || !project.SkeletonSockets.empty() ||
			!project.SkeletonBindings.empty())
		{
			manifest << std::setprecision(9);
		}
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
		for (const ProjectSkeletonJointEditEntry& entry : project.SkeletonJointEdits)
		{
			manifest << "skeletonjoint " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.BoneIndex << ' ' << (entry.Control ? 1 : 0) << ' '
				<< std::quoted(entry.Name) << '\n';
		}
		for (const ProjectSkeletonControlBoneEntry& entry : project.SkeletonControlBones)
		{
			manifest << "skeletoncontrol " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.BoneIndex << ' ' << entry.ParentIndex << ' ' << std::quoted(entry.Name);
			for (int column = 0; column < 4; ++column)
			{
				for (int line = 0; line < 4; ++line)
					manifest << ' ' << entry.LocalBind[column][line];
			}
			manifest << '\n';
		}
		for (const ProjectSkeletonAddedBoneEntry& entry : project.SkeletonAddedBones)
		{
			manifest << "skeletonboneadd " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.BoneIndex << ' ' << entry.ParentIndex << ' ' << std::quoted(entry.Name);
			for (int column = 0; column < 4; ++column)
			{
				for (int line = 0; line < 4; ++line)
					manifest << ' ' << entry.LocalBind[column][line];
			}
			manifest << '\n';
		}
		for (const ProjectSkeletonIkSolverEntry& entry : project.SkeletonIkSolvers)
		{
			manifest << "skeletonik " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.EndBone << ' ' << entry.TargetBone << ' ' << entry.ChainLength << ' '
				<< entry.Iterations << ' ' << (entry.Enabled ? 1 : 0) << ' ' << std::quoted(entry.Name) << ' '
				<< static_cast<int>(entry.Type) << ' ' << entry.ChainRootBone << ' ' << entry.PoleBone << ' '
				<< entry.PoleVector.x << ' ' << entry.PoleVector.y << ' ' << entry.PoleVector.z << ' '
					<< entry.Weight << ' ' << entry.MaxAngleDegrees << ' ' << (entry.Stretch ? 1 : 0) << ' '
					<< std::quoted(entry.SwitchAction) << '\n';
		}
		for (const ProjectSkeletonBindEntry& entry : project.SkeletonBinds)
		{
			manifest << "skeletonbind " << entry.Model << ' ' << entry.SkeletonIndex << ' ' << entry.BoneIndex;
			for (int column = 0; column < 4; ++column)
				for (int line = 0; line < 4; ++line)
					manifest << ' ' << entry.LocalBind[column][line];
			manifest << '\n';
		}
		for (const ProjectSkeletonRigConstraintEntry& entry : project.SkeletonRigConstraints)
		{
			manifest << "skeletonrigconstraint " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< std::quoted(entry.Name) << ' ' << static_cast<int>(entry.Type) << ' '
				<< entry.TargetBone << ' ' << entry.SourceBone << ' '
				<< (entry.CopyPosition ? 1 : 0) << ' ' << (entry.CopyRotation ? 1 : 0) << ' '
				<< (entry.CopyScale ? 1 : 0) << ' ' << entry.Weight << ' ' << (entry.Enabled ? 1 : 0);
			for (int column = 0; column < 4; ++column)
				for (int line = 0; line < 4; ++line)
					manifest << ' ' << entry.Offset[column][line];
			manifest << '\n';
		}
		for (const ProjectSkeletonSocketEntry& entry : project.SkeletonSockets)
		{
			manifest << "skeletonsocket " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< std::quoted(entry.Name) << ' ' << entry.BoneIndex;
			for (int column = 0; column < 4; ++column)
				for (int line = 0; line < 4; ++line)
					manifest << ' ' << entry.LocalTransform[column][line];
			manifest << '\n';
		}
		for (const ProjectSkeletonBindingEntry& entry : project.SkeletonBindings)
		{
			manifest << "skeletonbinding " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.BoneIndex << ' ' << std::quoted(entry.Action) << ' '
				<< static_cast<int>(entry.Channel) << ' ' << entry.Scale << ' '
				<< (entry.Enabled ? 1 : 0) << ' '
				<< static_cast<int>(entry.Target) << ' ' << std::quoted(entry.TargetName) << '\n';
		}
		for (const ProjectSkeletonControlStyleEntry& entry : project.SkeletonControlStyles)
		{
			manifest << "skeletonstyle " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< entry.BoneIndex << ' ' << static_cast<int>(entry.Shape) << ' '
				<< entry.Color.x << ' ' << entry.Color.y << ' ' << entry.Color.z << ' '
				<< entry.Size << '\n';
		}
		for (const ProjectSkeletonHumanoidEntry& entry : project.SkeletonHumanoids)
		{
			const SkeletonHumanoidProfile& p = entry.Profile;
			manifest << "skeletonhumanoid " << entry.Model << ' ' << entry.SkeletonIndex << ' '
				<< p.hips << ' ' << p.spine << ' ' << p.chest << ' ' << p.neck << ' ' << p.head << ' '
				<< p.leftShoulder << ' ' << p.leftUpperArm << ' ' << p.leftLowerArm << ' ' << p.leftHand << ' '
				<< p.rightShoulder << ' ' << p.rightUpperArm << ' ' << p.rightLowerArm << ' ' << p.rightHand << ' '
				<< p.leftUpperLeg << ' ' << p.leftLowerLeg << ' ' << p.leftFoot << ' '
				<< p.rightUpperLeg << ' ' << p.rightLowerLeg << ' ' << p.rightFoot << '\n';
		}
		if (!project.RetargetAnimations.empty())
		{
			manifest << std::setprecision(9);
			for (const ProjectRetargetAnimationEntry& entry : project.RetargetAnimations)
			{
				const AnimationAsset& animation = entry.Animation;
				manifest << "retargetanim " << entry.Id << ' ' << entry.Model << ' ' << entry.SkeletonIndex
					<< ' ' << animation.duration << ' ' << std::quoted(animation.name) << ' '
					<< animation.channels.size() << '\n';
				for (std::size_t channelIndex = 0; channelIndex < animation.channels.size(); ++channelIndex)
				{
					const AnimationChannel& channel = animation.channels[channelIndex];
					manifest << "retargetchannel " << entry.Id << ' ' << channelIndex << ' '
						<< channel.nodeIndex << ' ' << static_cast<int>(channel.path) << ' '
						<< static_cast<int>(channel.interpolation) << ' '
						<< channel.keyframes.size() << '\n';
					for (const AnimationKeyframe& key : channel.keyframes)
					{
						manifest << "retargetkey " << entry.Id << ' ' << channelIndex << ' '
							<< key.time << ' ' << key.value.x << ' ' << key.value.y << ' '
							<< key.value.z << ' ' << key.value.w << '\n';
					}
				}
			}
		}
		for (const InputContext& context : project.InputContexts)
		{
			manifest << "inputcontext " << std::quoted(context.Name) << ' '
				<< (context.Enabled ? 1 : 0) << '\n';
		}
		for (const InputAction& action : project.InputActions)
		{
			manifest << "inputaction " << static_cast<int>(action.Type) << ' '
				<< std::quoted(action.Name) << ' '
				<< std::quoted(action.Context) << ' ' << (action.Enabled ? 1 : 0) << ' '
				<< action.DeadZone << ' ' << static_cast<int>(action.Composite) << ' '
				<< action.CompositeKeys[0] << ' ' << action.CompositeKeys[1] << ' '
				<< action.CompositeKeys[2] << ' ' << action.CompositeKeys[3] << ' '
				<< action.ResponseExponent << ' ' << static_cast<int>(action.Behavior) << ' '
				<< action.HoldThreshold << ' ' << action.RepeatInterval << ' '
				<< std::quoted(action.DeviceProfile) << ' '
				<< std::quoted(action.RequiredHeldAction) << '\n';
		}
		for (const InputAction& action : project.InputActions)
		{
			for (const InputBinding& binding : action.Bindings)
			{
				manifest << "inputbinding " << std::quoted(action.Name) << ' '
					<< static_cast<int>(binding.Type) << ' ' << binding.Code << ' '
					<< binding.Component << ' ' << binding.Scale << ' '
					<< (binding.Invert ? 1 : 0) << ' '
					<< static_cast<int>(binding.Modifier) << '\n';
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
			if (const auto* animation = registry.TryGet<AnimationComponent>(entity))
			{
				std::vector<AssetId> referencedClips;
				if (animation->Animation != INVALID_ASSET_ID)
					referencedClips.push_back(animation->Animation);
				for (const AnimationState& state : animation->States)
				{
					if (state.Clip != INVALID_ASSET_ID)
						referencedClips.push_back(state.Clip);
					if (state.SecondClip != INVALID_ASSET_ID)
						referencedClips.push_back(state.SecondClip);
					if (state.ThirdClip != INVALID_ASSET_ID)
						referencedClips.push_back(state.ThirdClip);
					if (state.FourthClip != INVALID_ASSET_ID)
						referencedClips.push_back(state.FourthClip);
				}
				for (const AnimationLayer& layer : animation->Layers)
				{
					if (layer.Clip != INVALID_ASSET_ID)
						referencedClips.push_back(layer.Clip);
				}
				for (const AssetId clipId : referencedClips)
				{
					const AssetId owner = findOwnedModel(&ModelAsset::animationIds, clipId);
					if (owner != INVALID_ASSET_ID)
						referencedModels.insert(owner);
				}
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
						if (joint.added)
						{
							if (joint.control)
							{
								ProjectSkeletonControlBoneEntry entry;
								entry.Model = id;
								entry.SkeletonIndex = skeletonIndex;
								entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
								entry.ParentIndex = joint.parent;
								entry.Name = joint.name;
								entry.LocalBind = joint.localOffset * joint.localBind;
								manifest.SkeletonControlBones.push_back(std::move(entry));
							}
							else
							{
								ProjectSkeletonAddedBoneEntry entry;
								entry.Model = id;
								entry.SkeletonIndex = skeletonIndex;
								entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
								entry.ParentIndex = joint.parent;
								entry.Name = joint.name;
								entry.LocalBind = joint.localOffset * joint.localBind;
								manifest.SkeletonAddedBones.push_back(std::move(entry));
							}
							continue;
						}
						if (joint.reparented)
						{
							ProjectSkeletonBoneEntry entry;
							entry.Model = id;
							entry.SkeletonIndex = skeletonIndex;
							entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
							entry.ParentIndex = joint.parent;
							entry.LocalOffset = joint.localOffset;
							manifest.SkeletonBones.push_back(entry);
						}
						if (joint.renamed || joint.control)
						{
							ProjectSkeletonJointEditEntry entry;
							entry.Model = id;
							entry.SkeletonIndex = skeletonIndex;
							entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
							entry.Control = joint.control;
							entry.Name = joint.name;
							manifest.SkeletonJointEdits.push_back(std::move(entry));
						}
						if (joint.bindEdited && !joint.added)
						{
							ProjectSkeletonBindEntry bind;
							bind.Model = id;
							bind.SkeletonIndex = skeletonIndex;
							bind.BoneIndex = static_cast<std::int32_t>(boneIndex);
							bind.LocalBind = joint.localBind;
							manifest.SkeletonBinds.push_back(bind);
						}
						for (const SkeletonControlBinding& binding : joint.controlBindings)
						{
							ProjectSkeletonBindingEntry entry;
							entry.Model = id;
							entry.SkeletonIndex = skeletonIndex;
							entry.BoneIndex = static_cast<std::int32_t>(boneIndex);
							entry.Action = binding.inputAction;
							entry.Channel = binding.channel;
							entry.Scale = binding.scale;
							entry.Enabled = binding.enabled;
							entry.Target = binding.target;
							entry.TargetName = binding.targetName;
							manifest.SkeletonBindings.push_back(std::move(entry));
						}
						if (joint.control &&
							(joint.controlShape != SkeletonControlShape::Circle ||
								joint.controlColor != glm::vec3(0.2f, 0.9f, 1.0f) ||
								joint.controlSize != 0.08f))
						{
							ProjectSkeletonControlStyleEntry style;
							style.Model = id;
							style.SkeletonIndex = skeletonIndex;
							style.BoneIndex = static_cast<std::int32_t>(boneIndex);
							style.Shape = joint.controlShape;
							style.Color = joint.controlColor;
							style.Size = joint.controlSize;
							manifest.SkeletonControlStyles.push_back(std::move(style));
						}
					}
					if (skeleton->humanoid.assigned)
					{
						ProjectSkeletonHumanoidEntry humanoid;
						humanoid.Model = id;
						humanoid.SkeletonIndex = skeletonIndex;
						humanoid.Profile = skeleton->humanoid;
						manifest.SkeletonHumanoids.push_back(std::move(humanoid));
					}
					for (const SkeletonIkSolver& solver : skeleton->ikSolvers)
					{
						ProjectSkeletonIkSolverEntry entry;
						entry.Model = id;
						entry.SkeletonIndex = skeletonIndex;
						entry.Name = solver.name;
						entry.Type = solver.type;
						entry.EndBone = solver.endBone;
						entry.TargetBone = solver.targetBone;
						entry.ChainRootBone = solver.chainRootBone;
						entry.ChainLength = solver.chainLength;
						entry.Iterations = solver.iterations;
						entry.PoleBone = solver.poleBone;
						entry.PoleVector = solver.poleVector;
						entry.Weight = solver.weight;
						entry.MaxAngleDegrees = solver.maxAngleDegrees;
						entry.Stretch = solver.stretch;
						entry.Enabled = solver.enabled;
						entry.SwitchAction = solver.switchAction;
						manifest.SkeletonIkSolvers.push_back(std::move(entry));
					}
					for (const SkeletonRigConstraint& constraint : skeleton->rigConstraints)
					{
						ProjectSkeletonRigConstraintEntry entry;
						entry.Model = id;
						entry.SkeletonIndex = skeletonIndex;
						entry.Name = constraint.name;
						entry.Type = constraint.type;
						entry.TargetBone = constraint.targetBone;
						entry.SourceBone = constraint.sourceBone;
						entry.CopyPosition = constraint.copyPosition;
						entry.CopyRotation = constraint.copyRotation;
						entry.CopyScale = constraint.copyScale;
						entry.Weight = constraint.weight;
						entry.Enabled = constraint.enabled;
						entry.Offset = constraint.offset;
						manifest.SkeletonRigConstraints.push_back(std::move(entry));
					}
					for (const SkeletonSocket& socket : skeleton->sockets)
					{
						ProjectSkeletonSocketEntry entry;
						entry.Model = id;
						entry.SkeletonIndex = skeletonIndex;
						entry.Name = socket.name;
						entry.BoneIndex = socket.boneIndex;
						entry.LocalTransform = socket.localTransform;
						manifest.SkeletonSockets.push_back(std::move(entry));
					}
				}
				for (std::uint32_t i = 0; i < model->materialIds.size(); ++i)
					manifest.Materials.push_back(ProjectOwnedAssetEntry{ model->materialIds[i], id, i });
				for (std::uint32_t i = 0; i < model->animationIds.size(); ++i)
				{
					const AssetId animationId = model->animationIds[i];
					manifest.Animations.push_back(ProjectOwnedAssetEntry{ animationId, id, i });
					const AnimationAsset* animation = assets.AnimationTryGet(animationId);
					if (animation && animation->generated)
					{
						ProjectRetargetAnimationEntry entry;
						entry.Id = animationId;
						entry.Model = id;
						entry.SkeletonIndex = 0;
						entry.Animation = *animation;
						manifest.RetargetAnimations.push_back(std::move(entry));
					}
				}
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

		manifest.InputActions = InputSystemGet().ActionsGet();
		manifest.InputContexts = InputSystemGet().ContextsGet();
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

		InputSystemGet().ActionsSet(project.InputActions);
		if (!project.InputContexts.empty())
			InputSystemGet().ContextsSet(project.InputContexts);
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
		if (!RestoreSkeletonControlBones(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonJointEdits(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonBinds(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonBoneEdits(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonIkSolvers(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonRigData(assets, project, modelRemap, error))
			return false;
		if (!RestoreSkeletonCharacterRig(assets, project, modelRemap, error))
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
		// Generated animations (humanoid retarget results) are appended to the
		// target model before the owned-animation id table is remapped.
		for (const ProjectRetargetAnimationEntry& entry : project.RetargetAnimations)
		{
			const AssetId newModel = ModelLookupGet(modelRemap, entry.Model);
			if (newModel == INVALID_ASSET_ID)
				continue;
			const AssetId added = assets.AnimationAdd(newModel, entry.Animation);
			if (added != INVALID_ASSET_ID)
				animationRemap[entry.Id] = added;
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
				const auto remapClip = [&](AssetId& clip) {
					if (clip == INVALID_ASSET_ID)
						return;
					const AssetId old = clip;
					clip = ModelLookupGet(animationRemap, old);
					if (clip == INVALID_ASSET_ID)
						RUNE_WARN("Project '{}': animation #{} not found, using the mesh's primary clip", project.Name, old);
				};
				remapClip(animation->Animation);
				for (AnimationState& state : animation->States)
				{
					remapClip(state.Clip);
					const bool hasSecond = state.SecondClip != INVALID_ASSET_ID;
					remapClip(state.SecondClip);
					if (hasSecond && state.SecondClip == INVALID_ASSET_ID)
						state.SecondClip = INVALID_ASSET_ID;
				}
				for (AnimationLayer& layer : animation->Layers)
					remapClip(layer.Clip);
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

		// Convex hull geometry is derived from skinned mesh vertices. Refresh it
		// after remapping so imported inverse-bind changes and older saved hulls
		// stay aligned with the skeleton in animation.
		registry.EachEntity([&](EntityId entity) {
			auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body)
				return;
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			if (!mesh || mesh->Model == INVALID_ASSET_ID)
				return;
			for (ColliderData& collider : body->Colliders)
			{
				if (collider.Enabled && collider.Shape == ColliderType::ConvexHull)
					PhysicsColliderHullFit(scene, assets, entity, collider);
			}
		});

		CharacterControllersNormalize(scene, assets);

		RUNE_INFO("Project '{}' loaded: {} model(s), {} texture(s), {} script(s), scene '{}'",
			project.Name, project.Models.size(), project.Textures.size(), project.Scripts.size(), project.Scene);
		return true;
	}
}
