#include "ClientLayer.h"
#include "MaterialWidgets.h"
#include "Application-Client.h"
#include "ECS/Components.h"
#include "imgui.h"
#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

std::vector<Rune::AssetId> ClientLayer::EntityMaterialIdsGet(Rune::EntityId entity) const
{
	const auto& registry = m_Scene.RegistryGet();
	const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(entity);
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ModelAsset* modelAsset = meshComponent
		? assets.ModelTryGet(meshComponent->Model)
		: nullptr;
	std::vector<Rune::AssetId> materialIds;
	if (!modelAsset)
		return materialIds;
	for (const Rune::ModelMesh& modelMesh : modelAsset->meshes)
	{
		const Rune::MeshAsset* meshAsset = assets.MeshTryGet(modelMesh.Mesh);
		if (!meshAsset)
			continue;
		for (const Rune::MeshPrimitive& primitive : meshAsset->primitives)
		{
			const Rune::AssetId materialId = primitive.materialId;
			if (materialId == Rune::INVALID_ASSET_ID)
				continue;
			if (std::find(materialIds.begin(), materialIds.end(), materialId) == materialIds.end())
				materialIds.push_back(materialId);
		}
	}
	return materialIds;
}

void ClientLayer::SelectMaterial(Rune::EntityId entity, Rune::AssetId materialId)
{
	m_SelectedMaterialEntity = entity;
	m_SelectedMaterial = materialId;
}

// Material editor section embedded in the Inspector. Only renders the currently
// selected material of the selected entity; material switching happens in the
// compact list rendered above this call.
void ClientLayer::RenderSelectedMaterialEditor()
{
	auto& registry = m_Scene.RegistryGet();
	if (m_SelectedEntity == Rune::InvalidEntityId || !registry.Alive(m_SelectedEntity))
		return;
	auto* meshComponent = registry.TryGet<Rune::MeshComponent>(m_SelectedEntity);
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const std::vector<Rune::AssetId> materialIds = meshComponent
		? EntityMaterialIdsGet(m_SelectedEntity)
		: std::vector<Rune::AssetId>{};
	if (!meshComponent || materialIds.empty())
		return;

	// Keep the edited material inside the selected entity's material set.
	if (m_SelectedMaterialEntity != m_SelectedEntity ||
		std::find(materialIds.begin(), materialIds.end(), m_SelectedMaterial) == materialIds.end())
	{
		m_SelectedMaterialEntity = m_SelectedEntity;
		m_SelectedMaterial = materialIds.front();
	}

	const Rune::AssetId materialId = m_SelectedMaterial;
	const Rune::MaterialAsset* baseMaterial = assets.MaterialTryGet(materialId);
	Rune::MaterialAsset working = baseMaterial ? *baseMaterial : Rune::MaterialAsset{};
	auto overrideIt = std::find_if(meshComponent->MaterialOverrides.begin(), meshComponent->MaterialOverrides.end(),
		[materialId](const Rune::MaterialOverride& item) { return item.Material == materialId; });
	bool hasOverride = overrideIt != meshComponent->MaterialOverrides.end();
	if (hasOverride)
		working = overrideIt->Value;

	ImGui::SeparatorText("Material Editor");
	const std::string materialName = working.name.empty()
		? "Material " + std::to_string(materialId)
		: working.name;
	ImGui::Text("%s", materialName.c_str());
	ImGui::TextDisabled("ID %u  ·  %s", materialId,
		hasOverride ? "Custom override" : "Asset default");
	if (hasOverride && ImGui::IsItemHovered())
		ImGui::SetTooltip("This entity overrides the shared material asset");

	bool changed = false;
	EditorUi::MaterialEditorFields(working, assets, changed);

	if (changed)
	{
		if (hasOverride)
		{
			overrideIt->Value = working;
		}
		else
		{
			meshComponent->MaterialOverrides.push_back(Rune::MaterialOverride{ materialId, working });
			hasOverride = true;
		}
	}

	if (hasOverride)
	{
		ImGui::Separator();
		if (ImGui::Button("Reset to Asset Default"))
		{
			meshComponent->MaterialOverrides.erase(
				std::remove_if(meshComponent->MaterialOverrides.begin(), meshComponent->MaterialOverrides.end(),
					[materialId](const Rune::MaterialOverride& item) { return item.Material == materialId; }),
				meshComponent->MaterialOverrides.end());
			hasOverride = false;
		}
	}
}

namespace EditorUi
{
	void MaterialEditorFields(Rune::MaterialAsset& working, const Rune::AssetRegistry& assets, bool& changed)
	{
	ImGui::PushItemWidth(100.0f);

	ImGui::SeparatorText("Surface");
	if (ImGui::ColorEdit4("Base Color", &working.baseColorFactor.x,
		ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
		changed = true;
	if (ImGui::SliderFloat("Metallic", &working.metallicFactor, 0.0f, 1.0f))
		changed = true;
	if (ImGui::SliderFloat("Roughness", &working.roughnessFactor, 0.0f, 1.0f))
		changed = true;
	const char* alphaModeNames[] = { "Opaque", "Mask", "Blend" };
	int alphaMode = static_cast<int>(working.alphaMode);
	if (ImGui::Combo("Alpha Mode", &alphaMode, alphaModeNames, 3))
	{
		working.alphaMode = static_cast<Rune::MaterialAlphaMode>(alphaMode);
		changed = true;
	}
	if (working.alphaMode == Rune::MaterialAlphaMode::Mask &&
		ImGui::SliderFloat("Alpha Cutoff", &working.alphaCutoff, 0.0f, 1.0f))
		changed = true;
	if (working.alphaMode != Rune::MaterialAlphaMode::Opaque &&
		ImGui::SliderFloat("Opacity", &working.baseColorFactor.w, 0.0f, 1.0f))
		changed = true;
	if (ImGui::Checkbox("Double Sided", &working.doubleSided))
		changed = true;
	if (ImGui::Checkbox("Unlit", &working.unlit))
		changed = true;
	if (ImGui::SliderFloat("Normal Scale", &working.normalScale, 0.0f, 5.0f))
		changed = true;
	if (ImGui::SliderFloat("Occlusion", &working.occlusionStrength, 0.0f, 1.0f))
		changed = true;

	ImGui::SeparatorText("Emission");
	if (ImGui::ColorEdit3("Emissive", &working.emissiveFactor.x, ImGuiColorEditFlags_NoInputs))
		changed = true;
	const bool emissiveActive = working.emissiveFactor.x > 0.0f ||
		working.emissiveFactor.y > 0.0f || working.emissiveFactor.z > 0.0f;
	if (emissiveActive && ImGui::DragFloat("Strength", &working.emissiveStrength, 0.05f, 0.0f, 100.0f))
		changed = true;

	const auto anyNonZero = [](const glm::vec3& value) {
		return value.x != 0.0f || value.y != 0.0f || value.z != 0.0f;
	};
	// "###Section<title>" keeps the header ID fixed when the visible "(on)" suffix
	// appears or disappears (## would fold the visible text into the ID). The
	// "Section" prefix keeps header IDs distinct from sliders inside the
	// section (e.g. the "Clearcoat" slider).
	auto sectionLabel = [](const char* title, bool active) {
		return std::string(title) + (active ? " (on)" : "") + "###Section" + title;
	};

	const bool specularActive = working.specularFactor != 1.0f ||
		working.specularColorFactor != glm::vec3(1.0f) || working.anisotropyFactor > 0.0f ||
		anyNonZero(working.sheenColorFactor) || working.sheenRoughnessFactor > 0.0f;
	if (ImGui::CollapsingHeader(sectionLabel("Specular & Sheen", specularActive).c_str()))
	{
		if (ImGui::SliderFloat("Specular", &working.specularFactor, 0.0f, 1.0f))
			changed = true;
		if (ImGui::ColorEdit3("Spec Color", &working.specularColorFactor.x, ImGuiColorEditFlags_NoInputs))
			changed = true;
		if (ImGui::SliderFloat("Anisotropic", &working.anisotropyFactor, 0.0f, 1.0f))
			changed = true;
		if (working.anisotropyFactor > 0.0f &&
			ImGui::DragFloat("Aniso Rotation", &working.anisotropyRotation, 0.05f, -3.14159f, 3.14159f))
			changed = true;
		if (ImGui::ColorEdit3("Sheen Color", &working.sheenColorFactor.x, ImGuiColorEditFlags_NoInputs))
			changed = true;
		if (ImGui::SliderFloat("Sheen Rough", &working.sheenRoughnessFactor, 0.0f, 1.0f))
			changed = true;
	}

	if (ImGui::CollapsingHeader(sectionLabel("Clearcoat", working.clearcoatFactor > 0.0f).c_str()))
	{
		if (ImGui::SliderFloat("Clearcoat", &working.clearcoatFactor, 0.0f, 1.0f))
			changed = true;
		if (working.clearcoatFactor > 0.0f &&
			ImGui::SliderFloat("Clearcoat Rough", &working.clearcoatRoughnessFactor, 0.0f, 1.0f))
			changed = true;
	}

	const bool transmissionActive = working.subsurfaceFactor > 0.0f || working.transmissionFactor > 0.0f;
	if (ImGui::CollapsingHeader(sectionLabel("Transmission", transmissionActive).c_str()))
	{
		if (ImGui::SliderFloat("Subsurface", &working.subsurfaceFactor, 0.0f, 1.0f))
			changed = true;
		if (ImGui::SliderFloat("Transmission", &working.transmissionFactor, 0.0f, 1.0f))
			changed = true;
		if (working.transmissionFactor > 0.0f)
		{
			if (ImGui::DragFloat("IOR", &working.ior, 0.01f, 1.0f, 3.0f))
				changed = true;
			if (ImGui::DragFloat("Thickness", &working.thicknessFactor, 0.01f, 0.0f, 10.0f))
				changed = true;
			if (ImGui::ColorEdit3("Atten Color", &working.attenuationColor.x, ImGuiColorEditFlags_NoInputs))
				changed = true;
			if (ImGui::DragFloat("Atten Dist", &working.attenuationDistance, 0.05f, 0.0f, 100.0f))
				changed = true;
			if (ImGui::DragFloat("Dispersion", &working.dispersion, 0.01f, 0.0f, 5.0f))
				changed = true;
		}
		if (ImGui::ColorEdit3("Diffuse Trans Color", &working.diffuseTransmissionColorFactor.x, ImGuiColorEditFlags_NoInputs))
			changed = true;
	}

	if (ImGui::CollapsingHeader(sectionLabel("Iridescence", working.iridescenceFactor > 0.0f).c_str()))
	{
		if (ImGui::SliderFloat("Iridescence", &working.iridescenceFactor, 0.0f, 1.0f))
			changed = true;
		if (working.iridescenceFactor > 0.0f)
		{
			if (ImGui::DragFloat("Iridescence IOR", &working.iridescenceIor, 0.01f, 1.0f, 2.333f))
				changed = true;
			if (ImGui::DragFloat("Min nm", &working.iridescenceThicknessMin, 1.0f, 0.0f, 2000.0f))
				changed = true;
			if (ImGui::DragFloat("Max nm", &working.iridescenceThicknessMax, 1.0f, 0.0f, 2000.0f))
				changed = true;
		}
	}

	const auto textureEntries = assets.TextureEntriesGet();
	// Texture slots reuse visible labels ("Base Color", "Clearcoat", ...) that
	// also name other widgets in this section; suffix the ID with the slot so
	// each combo has its own ID without changing the displayed label.
	auto textureCombo = [&](const char* label, Rune::MaterialTextureSlot slot, Rune::AssetId& textureId) {
		std::string current = "Default";
		for (const auto& [id, name] : textureEntries)
		{
			if (id == textureId)
			{
				current = name;
				break;
			}
		}
		if (textureId != Rune::INVALID_ASSET_ID && current == "Default")
			current = "Texture #" + std::to_string(textureId);
		const std::string comboLabel = std::string(label) + "##MaterialTexture" +
			std::to_string(static_cast<int>(slot));
		if (ImGui::BeginCombo(comboLabel.c_str(), current.c_str()))
		{
			if (ImGui::Selectable("Default", textureId == Rune::INVALID_ASSET_ID))
			{
				textureId = Rune::INVALID_ASSET_ID;
				changed = true;
			}
			for (const auto& [id, name] : textureEntries)
			{
				const std::string itemLabel = name + "##tex" + std::to_string(id);
				if (ImGui::Selectable(itemLabel.c_str(), textureId == id))
				{
					textureId = id;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
	};

	if (ImGui::CollapsingHeader("Textures", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const std::pair<const char*, Rune::MaterialTextureSlot> coreTextureSlots[] = {
			{ "Base Color", Rune::MaterialTextureSlot::BaseColor },
			{ "Metal/Rough", Rune::MaterialTextureSlot::MetallicRoughness },
			{ "Normal", Rune::MaterialTextureSlot::Normal },
			{ "Emissive", Rune::MaterialTextureSlot::Emissive },
			{ "Occlusion", Rune::MaterialTextureSlot::Occlusion },
		};
		for (const auto& [label, slot] : coreTextureSlots)
			textureCombo(label, slot, working.TextureIds[Rune::MaterialTextureIndex(slot)]);

		if (ImGui::CollapsingHeader("Advanced Textures"))
		{
			const std::pair<const char*, Rune::MaterialTextureSlot> advancedTextureSlots[] = {
				{ "Specular Factor", Rune::MaterialTextureSlot::Specular },
				{ "Specular Color", Rune::MaterialTextureSlot::SpecularColor },
				{ "Clearcoat", Rune::MaterialTextureSlot::Clearcoat },
				{ "Clearcoat Rough", Rune::MaterialTextureSlot::ClearcoatRoughness },
				{ "Clearcoat Normal", Rune::MaterialTextureSlot::ClearcoatNormal },
				{ "Sheen Color", Rune::MaterialTextureSlot::SheenColor },
				{ "Sheen Rough", Rune::MaterialTextureSlot::SheenRoughness },
				{ "Anisotropy", Rune::MaterialTextureSlot::Anisotropy },
				{ "Transmission", Rune::MaterialTextureSlot::Transmission },
				{ "Thickness", Rune::MaterialTextureSlot::Thickness },
				{ "Diffuse Trans", Rune::MaterialTextureSlot::DiffuseTransmission },
				{ "Diffuse Trans Color", Rune::MaterialTextureSlot::DiffuseTransmissionColor },
				{ "Iridescence", Rune::MaterialTextureSlot::Iridescence },
				{ "Iridescence Thick", Rune::MaterialTextureSlot::IridescenceThickness },
			};
			for (const auto& [label, slot] : advancedTextureSlots)
				textureCombo(label, slot, working.TextureIds[Rune::MaterialTextureIndex(slot)]);
		}
	}

	ImGui::PopItemWidth();
	}
}
