#include "ClientLayer.h"
#include "Application-Client.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "log/log.h"
#include "imgui.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

void ClientLayer::RenderInspector()
{
	if (!m_ShowInspector)
	{
		if (m_InspectorEditActive)
		{
			m_History.Commit(m_Scene, m_SelectedEntity);
			m_InspectorEditActive = false;
		}
		return;
	}

	const bool mayEdit = ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left);
	const Rune::SceneSnapshot beforeFrame = mayEdit
		? m_History.Capture(m_Scene, m_SelectedEntity)
		: Rune::SceneSnapshot{};
	const bool open = ImGui::Begin("Inspector", &m_ShowInspector, ImGuiWindowFlags_NoFocusOnAppearing);
	if (open)
	{
		auto& registry = m_Scene.RegistryGet();
		if (!registry.Alive(m_SelectedEntity))
		{
			m_SelectedEntity = Rune::InvalidEntityId;
			ClearPhysicsSelection();
		}
		else
		{
			ValidatePhysicsSelection();
		}

		const bool entitySelected = m_SelectedEntity != Rune::InvalidEntityId;
		if (m_PhysicsSelection == PhysicsSelection::None &&
			ImGui::CollapsingHeader("Entity", ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (!entitySelected)
			{
				ImGui::Text("Entities: %zu", registry.EntityCount());
				if (m_PhysicsWorld)
					ImGui::Text("Jolt Bodies: %zu", m_PhysicsWorld->BodyCountGet());
				ImGui::TextDisabled("No entity selected");
			}
			else
			{
				if (auto* name = registry.TryGet<Rune::NameComponent>(m_SelectedEntity))
				{
					char nameBuffer[256]{};
					std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", name->Name.c_str());
					if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
						name->Name = nameBuffer;
				}
				ImGui::Text("ID: %llu", static_cast<unsigned long long>(m_SelectedEntity));

				if (auto* hierarchy = registry.TryGet<Rune::HierarchyComponent>(m_SelectedEntity))
				{
					ImGui::SeparatorText("Hierarchy");
					if (hierarchy->Parent != Rune::InvalidEntityId)
					{
						const auto* parentName = registry.TryGet<Rune::NameComponent>(hierarchy->Parent);
						ImGui::Text("Parent: %s", parentName ? parentName->Name.c_str() : "Entity");
					}
					else
					{
						ImGui::Text("Parent: None");
					}
					ImGui::Text("Children: %zu", hierarchy->Children.size());
				}

				if (auto* mesh = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity))
				{
					ImGui::SeparatorText("Mesh");
					if (mesh->Model == Rune::INVALID_ASSET_ID)
						ImGui::TextDisabled("No model assigned");
					else
					{
						ImGui::Text("Model ID: %u", mesh->Model);
						const auto& assets = Rune::Application::Get().AssetRegistryGet();
						if (!assets.ModelIsReady(mesh->Model))
							ImGui::TextDisabled("%s", assets.ModelLoadFailed(mesh->Model) ? "Model load failed" : "Loading model asynchronously...");
						if (const auto* modelAsset = assets.ModelTryGet(mesh->Model))
						{
							ImGui::Text("Model: %s", modelAsset->name.c_str());
							ImGui::Text("Meshes: %zu", modelAsset->meshes.size());
							for (std::size_t meshIndex = 0; meshIndex < modelAsset->meshes.size(); ++meshIndex)
							{
								const Rune::ModelMesh& modelMesh = modelAsset->meshes[meshIndex];
								if (const auto* meshAsset = assets.MeshTryGet(modelMesh.Mesh))
									ImGui::TextDisabled("  %zu: %s (mesh #%u, %zu primitives)",
										meshIndex, modelMesh.Name.c_str(), modelMesh.Mesh, meshAsset->primitives.size());
							}

							const Rune::AssetId skeletonId = modelAsset->primarySkeletonId;
							if (skeletonId != Rune::INVALID_ASSET_ID)
							{
								if (const auto* skeleton = assets.SkeletonTryGet(skeletonId))
								{
									ImGui::SeparatorText("Skeleton");
									ImGui::Text("Name: %s", skeleton->name.c_str());
									ImGui::Text("Joints: %zu", skeleton->joints.size());
									const std::size_t previewCount = (std::min)(skeleton->joints.size(), std::size_t{ 8 });
									for (std::size_t jointIndex = 0; jointIndex < previewCount; ++jointIndex)
									{
										const auto& joint = skeleton->joints[jointIndex];
										if (joint.parent >= 0)
											ImGui::TextDisabled("  %s (parent %d)", joint.name.c_str(), joint.parent);
										else
											ImGui::TextDisabled("  %s (root)", joint.name.c_str());
									}
									if (previewCount < skeleton->joints.size())
										ImGui::TextDisabled("  ... %zu more", skeleton->joints.size() - previewCount);
								}
							}
						}
					}
					ImGui::Checkbox("Visible", &mesh->Visible);
				}
			}

			if (const auto* scriptComponent = registry.TryGet<Rune::ScriptComponent>(m_SelectedEntity);
				scriptComponent && !scriptComponent->Empty())
			{
				ImGui::SeparatorText("Scripts");
				const auto& assets = Rune::Application::Get().AssetRegistryGet();
				for (const Rune::AssetId scriptId : scriptComponent->Scripts)
				{
					const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId);
					ImGui::PushID(static_cast<int>(scriptId));
					ImGui::TextUnformatted(script ? script->Name.c_str() : "Missing script");
					if (script)
					{
						ImGui::SameLine();
						ImGui::TextDisabled(script->Kind == Rune::ScriptKind::NodeGraph ? "[Graph]" : "[Lua]");
						ImGui::SameLine();
						if (ImGui::SmallButton("Edit"))
							SelectScript(scriptId);
					}
					ImGui::PopID();
				}
				for (const std::string& behavior : scriptComponent->Behaviors)
				{
					ImGui::PushID(behavior.c_str());
					ImGui::TextUnformatted(behavior.c_str());
					ImGui::SameLine();
					ImGui::TextDisabled("[C++]");
					ImGui::PopID();
				}
			}
		}

		if (!entitySelected)
		{
			ImGui::End();
			TrackEditHistory(beforeFrame, m_InspectorEditActive);
			return;
		}

		if (m_PhysicsSelection != PhysicsSelection::None)
		{
			RenderSelectedPhysicsInspector();
		}
		else
		{
		if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (auto* transform = registry.TryGet<Rune::TransformComponent>(m_SelectedEntity))
			{
				ImGui::DragFloat3("Position", &transform->Position.x, 0.1f);
				ImGui::DragFloat3("Rotation", &transform->Rotation.x, 0.5f);
				ImGui::DragFloat3("Scale", &transform->Scale.x, 0.05f, 0.001f);
			}
		}

		if (auto* camera = registry.TryGet<Rune::CameraComponent>(m_SelectedEntity))
		{
			if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::DragFloat("Field of View", &camera->FieldOfView, 0.5f, 1.0f, 179.0f);
				ImGui::DragFloat("Near Clip", &camera->NearClip, 0.01f, 0.001f, 100.0f);
				ImGui::DragFloat("Far Clip", &camera->FarClip, 1.0f, 1.0f, 100000.0f);
				ImGui::Checkbox("Primary", &camera->Primary);
			}
		}

		if (auto* light = registry.TryGet<Rune::LightComponent>(m_SelectedEntity))
		{
			if (ImGui::CollapsingHeader("Directional Light", ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::DragFloat3("Direction", &light->Direction.x, 0.05f);
				ImGui::ColorEdit3("Color", &light->Color.x);
				ImGui::DragFloat("Intensity", &light->Intensity, 0.05f, 0.0f, 100.0f);
			}
		}

		{
			auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
			const auto& assets = Rune::Application::Get().AssetRegistryGet();
			const Rune::ModelAsset* modelAsset = meshComponent
				? assets.ModelTryGet(meshComponent->Model)
				: nullptr;
			const std::vector<Rune::AssetId> materialIds = modelAsset
				? EntityMaterialIdsGet(m_SelectedEntity)
				: std::vector<Rune::AssetId>{};
			if (meshComponent && modelAsset && !materialIds.empty())
			{
				// Anchor the material selection before the list is drawn so the
				// highlighted row and the inline editor always agree.
				if (m_SelectedMaterialEntity != m_SelectedEntity ||
					std::find(materialIds.begin(), materialIds.end(), m_SelectedMaterial) == materialIds.end())
				{
					m_SelectedMaterialEntity = m_SelectedEntity;
					m_SelectedMaterial = materialIds.front();
				}
			}
			if (meshComponent && modelAsset && !materialIds.empty() &&
				ImGui::CollapsingHeader("Materials", ImGuiTreeNodeFlags_DefaultOpen))
			{
				for (const Rune::AssetId materialId : materialIds)
				{
					const Rune::MaterialAsset* baseMaterial = assets.MaterialTryGet(materialId);
					const auto overrideIt = std::find_if(meshComponent->MaterialOverrides.begin(), meshComponent->MaterialOverrides.end(),
						[materialId](const Rune::MaterialOverride& item) { return item.Material == materialId; });
					const bool hasOverride = overrideIt != meshComponent->MaterialOverrides.end();
					const Rune::MaterialAsset& material = hasOverride
						? overrideIt->Value
						: (baseMaterial ? *baseMaterial : Rune::MaterialAsset{});
					const bool selected = m_SelectedMaterialEntity == m_SelectedEntity && m_SelectedMaterial == materialId;

					ImGui::PushID(static_cast<int>(materialId));
					const ImVec4 swatch(material.baseColorFactor.x, material.baseColorFactor.y, material.baseColorFactor.z, 1.0f);
					ImGui::ColorButton("##MaterialSwatch", swatch,
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(14.0f, 14.0f));
					ImGui::SameLine();
					std::string label = material.name.empty()
						? "Material " + std::to_string(materialId)
						: material.name;
					if (hasOverride)
						label += " *";
					label += "##MaterialSelect";
					if (ImGui::Selectable(label.c_str(), selected))
						SelectMaterial(m_SelectedEntity, materialId);
					ImGui::PopID();
				}

				ImGui::Spacing();
				RenderSelectedMaterialEditor();
			}
		}

		{
			const auto& assets = Rune::Application::Get().AssetRegistryGet();
			const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
			const Rune::ModelAsset* modelAsset = meshComponent
				? assets.ModelTryGet(meshComponent->Model)
				: nullptr;
			const bool hasClips = modelAsset && !modelAsset->animationIds.empty();
			auto* animation = registry.TryGet<Rune::AnimationComponent>(m_SelectedEntity);

			if (!animation && hasClips)
			{
				if (ImGui::Button("Add Animation Component"))
				{
					auto& added = registry.Emplace<Rune::AnimationComponent>(m_SelectedEntity);
					added.Animation = modelAsset->primaryAnimationId;
					animation = &added;
				}
			}

			if (animation && ImGui::CollapsingHeader("Animation", ImGuiTreeNodeFlags_DefaultOpen))
			{
				std::vector<Rune::AssetId> clipIds;
				if (modelAsset)
					clipIds = modelAsset->animationIds;
				if (animation->Animation != Rune::INVALID_ASSET_ID &&
					std::find(clipIds.begin(), clipIds.end(), animation->Animation) == clipIds.end())
					clipIds.push_back(animation->Animation);

				std::string currentLabel = "Auto (Primary)";
				if (animation->Animation != Rune::INVALID_ASSET_ID)
				{
					if (const auto* clip = assets.AnimationTryGet(animation->Animation))
						currentLabel = clip->name;
					else
						currentLabel = "Missing Clip";
				}

				if (ImGui::BeginCombo("Clip", currentLabel.c_str()))
				{
					if (ImGui::Selectable("Auto (Primary)", animation->Animation == Rune::INVALID_ASSET_ID))
						animation->Animation = Rune::INVALID_ASSET_ID;
					for (const Rune::AssetId clipId : clipIds)
					{
						const auto* clip = assets.AnimationTryGet(clipId);
						std::string label = clip ? clip->name : "Clip " + std::to_string(clipId);
						label += "##clip" + std::to_string(clipId);
						if (ImGui::Selectable(label.c_str(), animation->Animation == clipId))
							animation->Animation = clipId;
					}
					ImGui::EndCombo();
				}

				const Rune::AssetId activeClipId = animation->Animation != Rune::INVALID_ASSET_ID
					? animation->Animation
					: (modelAsset ? modelAsset->primaryAnimationId : Rune::INVALID_ASSET_ID);
				const auto* activeClip = assets.AnimationTryGet(activeClipId);
				const float duration = activeClip ? activeClip->duration : 0.0f;
				if (activeClip)
				{
					ImGui::Text("Active: %s", activeClip->name.c_str());
					ImGui::Text("Duration: %.2f s  Channels: %zu", activeClip->duration, activeClip->channels.size());
				}
				else
				{
					ImGui::TextDisabled("No animation clip available");
				}

				ImGui::DragFloat("Time", &animation->Time, 0.01f, 0.0f, (std::max)(duration, 0.01f));
				ImGui::DragFloat("Speed", &animation->Speed, 0.05f, -10.0f, 10.0f);
				ImGui::Checkbox("Loop", &animation->Loop);
				ImGui::Checkbox("Playing", &animation->Playing);
			}
		}

		if (ImGui::CollapsingHeader("Physics", ImGuiTreeNodeFlags_DefaultOpen))
			RenderPhysicsControls();
		}
	}

	ImGui::End();
	TrackEditHistory(beforeFrame, m_InspectorEditActive);
}

