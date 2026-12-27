#include "Scene.h"
#include "../Components.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace Rune
{
	namespace
	{
		struct LoadedEntity
		{
			EntityId SavedId = InvalidEntityId;
			EntityId SavedParent = InvalidEntityId;
			NameComponent Name;
			TransformComponent Transform;
			bool HasTransform = false;
			std::optional<CameraComponent> Camera;
			std::optional<LightComponent> Light;
			std::optional<MeshComponent> Mesh;
			std::optional<AnimationComponent> Animation;
			std::vector<AssetId> Scripts;
			std::vector<std::string> Behaviors;
			std::optional<RigidBodyComponent> Physics;
		};
	}
	EntityId Scene::CreateEntity(const std::string& name, EntityId parent)
	{
		const EntityId entity = m_Registry.Create();
		m_Registry.Emplace<NameComponent>(entity, NameComponent{ name });
		m_Registry.Emplace<TransformComponent>(entity);
		m_Registry.Emplace<HierarchyComponent>(entity);

		if (parent != InvalidEntityId && m_Registry.Alive(parent))
		{
			if (auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(parent))
			{
				m_Registry.TryGet<HierarchyComponent>(entity)->Parent = parent;
				parentHierarchy->Children.push_back(entity);
				return entity;
			}
		}

		m_Roots.push_back(entity);
		return entity;
	}

	void Scene::DestroyEntity(EntityId entity)
	{
		if (!m_Registry.Alive(entity))
			return;

		if (auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity))
		{
			const std::vector<EntityId> children = hierarchy->Children;
			for (const EntityId child : children)
				DestroyEntity(child);
		}

		DetachFromParent(entity);
		m_Registry.Destroy(entity);
	}

	bool Scene::CanSetParent(EntityId child, EntityId parent) const
	{
		if (child == parent || !m_Registry.Alive(child) || !m_Registry.Has<HierarchyComponent>(child))
			return false;

		const auto* childHierarchy = m_Registry.TryGet<HierarchyComponent>(child);
		if (parent == InvalidEntityId)
			return childHierarchy && childHierarchy->Parent != InvalidEntityId;
		if (!m_Registry.Alive(parent) || !m_Registry.Has<HierarchyComponent>(parent))
			return false;
		if (childHierarchy && childHierarchy->Parent == parent)
			return false;
		return !IsDescendant(parent, child);
	}

	bool Scene::SetParent(EntityId child, EntityId parent)
	{
		if (!CanSetParent(child, parent))
			return false;

		DetachFromParent(child);
		auto* childHierarchy = m_Registry.TryGet<HierarchyComponent>(child);
		if (parent != InvalidEntityId)
		{
			auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(parent);
			childHierarchy->Parent = parent;
			parentHierarchy->Children.push_back(child);
			return true;
		}

		m_Roots.push_back(child);
		return true;
	}

	void Scene::Clear()
	{
		m_Registry.Clear();
		m_Roots.clear();
	}

	EntityId Scene::FindByName(std::string_view name) const
	{
		EntityId result = InvalidEntityId;
		m_Registry.EachEntity([&](EntityId entity) {
			if (result != InvalidEntityId)
				return;
			const auto* nameComponent = m_Registry.TryGet<NameComponent>(entity);
			if (nameComponent && nameComponent->Name == name)
				result = entity;
		});
		return result;
	}

	std::string Scene::SaveToString() const
	{
		std::ostringstream out;
		out << "RuneScene 1\n";
		m_Registry.EachEntity([&](EntityId entity) {
			const auto* name = m_Registry.TryGet<NameComponent>(entity);
			const auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity);
			const EntityId parent = hierarchy ? hierarchy->Parent : InvalidEntityId;
			out << "entity " << entity << ' ' << parent << ' '
				<< std::quoted(name ? name->Name : std::string("Entity")) << '\n';

			if (const auto* transform = m_Registry.TryGet<TransformComponent>(entity))
			{
				out << "transform " << entity;
				out << ' ' << transform->Position.x << ' ' << transform->Position.y << ' ' << transform->Position.z;
				out << ' ' << transform->Rotation.x << ' ' << transform->Rotation.y << ' ' << transform->Rotation.z;
				out << ' ' << transform->Scale.x << ' ' << transform->Scale.y << ' ' << transform->Scale.z << '\n';
			}
			if (const auto* camera = m_Registry.TryGet<CameraComponent>(entity))
				out << "camera " << entity << ' ' << camera->FieldOfView << ' ' << camera->NearClip << ' '
					<< camera->FarClip << ' ' << (camera->Primary ? 1 : 0) << '\n';
			if (const auto* light = m_Registry.TryGet<LightComponent>(entity))
				out << "light " << entity << ' ' << light->Direction.x << ' ' << light->Direction.y << ' '
					<< light->Direction.z << ' ' << light->Color.x << ' ' << light->Color.y << ' ' << light->Color.z
					<< ' ' << light->Intensity << '\n';
			if (const auto* mesh = m_Registry.TryGet<MeshComponent>(entity))
			{
				out << "mesh " << entity << ' ' << mesh->Model << ' ' << (mesh->Visible ? 1 : 0) << '\n';
				for (const MaterialOverride& materialOverride : mesh->MaterialOverrides)
				{
					if (materialOverride.Material == INVALID_ASSET_ID)
						continue;
					const MaterialAsset& value = materialOverride.Value;
					out << "material " << entity << ' ' << materialOverride.Material << ' '
						<< value.baseColorFactor.x << ' ' << value.baseColorFactor.y << ' '
						<< value.baseColorFactor.z << ' ' << value.baseColorFactor.w << ' '
						<< value.metallicFactor << ' ' << value.roughnessFactor << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::BaseColor)] << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::MetallicRoughness)] << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Normal)] << ' '
						<< std::quoted(value.name) << ' '
						<< static_cast<int>(value.alphaMode) << ' ' << value.alphaCutoff << ' '
						<< (value.doubleSided ? 1 : 0) << ' '
						<< value.specularFactor << ' '
						<< value.specularColorFactor.x << ' ' << value.specularColorFactor.y << ' ' << value.specularColorFactor.z << ' '
						<< value.anisotropyFactor << ' ' << value.anisotropyRotation << ' '
						<< value.sheenColorFactor.x << ' ' << value.sheenColorFactor.y << ' ' << value.sheenColorFactor.z << ' '
						<< value.sheenRoughnessFactor << ' '
						<< value.clearcoatFactor << ' ' << value.clearcoatRoughnessFactor << ' '
						<< value.subsurfaceFactor << ' ' << value.transmissionFactor << ' '
						<< value.ior << ' ' << value.thicknessFactor << ' '
						<< value.attenuationColor.x << ' ' << value.attenuationColor.y << ' ' << value.attenuationColor.z << ' '
						<< value.attenuationDistance << ' '
						<< value.emissiveFactor.x << ' ' << value.emissiveFactor.y << ' ' << value.emissiveFactor.z << ' '
						<< value.emissiveStrength << ' ' << value.occlusionStrength << ' ' << value.normalScale << ' '
						<< value.iridescenceFactor << ' ' << value.iridescenceIor << ' '
						<< value.iridescenceThicknessMin << ' ' << value.iridescenceThicknessMax << ' '
						<< value.dispersion << ' ' << (value.unlit ? 1 : 0) << ' '
						<< value.diffuseTransmissionColorFactor.x << ' ' << value.diffuseTransmissionColorFactor.y << ' '
						<< value.diffuseTransmissionColorFactor.z;
					for (std::size_t slot = 3; slot < MaterialTextureCount; ++slot)
						out << ' ' << value.TextureIds[slot];
					for (const MaterialUvTransform& uv : value.TextureTransforms)
						out << ' ' << uv.Offset.x << ' ' << uv.Offset.y << ' ' << uv.Scale.x << ' ' << uv.Scale.y
							<< ' ' << uv.Rotation << ' ' << static_cast<int>(uv.TexCoord);
					out << '\n';
				}
			}
			if (const auto* animation = m_Registry.TryGet<AnimationComponent>(entity))
			{
				out << "animation " << entity << ' ' << animation->Animation << ' '
					<< animation->Time << ' ' << animation->Speed << ' '
					<< (animation->Loop ? 1 : 0) << ' ' << (animation->Playing ? 1 : 0) << '\n';
			}
			if (const auto* scripts = m_Registry.TryGet<ScriptComponent>(entity))
			{
				for (const AssetId scriptId : scripts->Scripts)
				{
					if (scriptId != INVALID_ASSET_ID)
						out << "script " << entity << ' ' << scriptId << '\n';
				}
				for (const std::string& behavior : scripts->Behaviors)
					out << "behavior " << entity << ' ' << std::quoted(behavior) << '\n';
			}
			if (const auto* body = m_Registry.TryGet<RigidBodyComponent>(entity))
			{
				out << "rigidbody " << entity << ' '
					<< static_cast<int>(body->Motion) << ' '
					<< body->Mass << ' ' << body->Friction << ' ' << body->Restitution << ' '
					<< body->GravityScale << ' ' << (body->Enabled ? 1 : 0) << ' '
					<< (body->Ragdoll ? 1 : 0) << '\n';
				for (const ColliderData& collider : body->Colliders)
				{
					out << "collider " << entity << ' ' << std::quoted(collider.Name) << ' '
						<< static_cast<int>(collider.Target) << ' '
						<< collider.SkeletonSlot << ' ' << collider.BoneIndex << ' '
						<< static_cast<int>(collider.Shape) << ' '
						<< collider.ShapeSize.x << ' ' << collider.ShapeSize.y << ' ' << collider.ShapeSize.z << ' '
						<< collider.Radius << ' ' << collider.Height << ' '
						<< collider.LocalPosition.x << ' ' << collider.LocalPosition.y << ' ' << collider.LocalPosition.z << ' '
						<< collider.LocalRotation.x << ' ' << collider.LocalRotation.y << ' ' << collider.LocalRotation.z << ' '
						<< (collider.Enabled ? 1 : 0) << '\n';
				}
				for (const PhysicsConstraint& constraint : body->Constraints)
				{
					out << "constraint " << entity << ' ' << std::quoted(constraint.Name) << ' '
						<< static_cast<int>(constraint.Type) << ' '
						<< constraint.BodyA.Entity << ' ' << constraint.BodyA.Collider << ' '
						<< constraint.BodyB.Entity << ' ' << constraint.BodyB.Collider << ' '
						<< constraint.LocalAnchorA.x << ' ' << constraint.LocalAnchorA.y << ' ' << constraint.LocalAnchorA.z << ' '
						<< constraint.LocalAnchorB.x << ' ' << constraint.LocalAnchorB.y << ' ' << constraint.LocalAnchorB.z << ' '
						<< constraint.Axis.x << ' ' << constraint.Axis.y << ' ' << constraint.Axis.z << ' '
						<< constraint.LimitsMin << ' ' << constraint.LimitsMax << ' '
						<< constraint.ConeAngle << ' ' << constraint.Friction << ' ' << constraint.Priority << ' '
						<< (constraint.Enabled ? 1 : 0) << '\n';
				}
			}
		});
		return out.str();
	}

	bool Scene::SaveToFile(const std::filesystem::path& path) const
	{
		std::ofstream out(path, std::ios::binary);
		if (!out)
			return false;

		const std::string data = SaveToString();
		out.write(data.data(), static_cast<std::streamsize>(data.size()));
		return out.good();
	}

	bool Scene::LoadFromFile(const std::filesystem::path& path)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
			return false;

		std::ostringstream buffer;
		buffer << in.rdbuf();
		if (!in.good() && !in.eof())
			return false;

		return LoadFromString(buffer.str());
	}

	bool Scene::LoadFromString(std::string_view data, std::unordered_map<EntityId, EntityId>* remap)
	{
		std::istringstream in{ std::string(data) };

		std::string line;
		if (!std::getline(in, line))
			return false;

		{
			std::istringstream header(line);
			std::string magic;
			int version = 0;
			if (!(header >> magic >> version) || magic != "RuneScene" || version != 1)
				return false;
		}

		std::vector<LoadedEntity> entities;
		std::unordered_map<EntityId, std::size_t> indexById;

		while (std::getline(in, line))
		{
			if (line.empty())
				continue;

			std::istringstream stream(line);
			std::string token;
			if (!(stream >> token))
				continue;

			if (token == "entity")
			{
				EntityId savedId = InvalidEntityId;
				EntityId savedParent = InvalidEntityId;
				std::string name;
				if (!(stream >> savedId >> savedParent >> std::quoted(name)))
					return false;
				if (indexById.contains(savedId))
					return false;

				LoadedEntity entity;
				entity.SavedId = savedId;
				entity.SavedParent = savedParent;
				entity.Name.Name = name;
				indexById.emplace(savedId, entities.size());
				entities.push_back(std::move(entity));
			}
			else if (token == "transform")
			{
				EntityId savedId = InvalidEntityId;
				TransformComponent transform;
				if (!(stream >> savedId
					>> transform.Position.x >> transform.Position.y >> transform.Position.z
					>> transform.Rotation.x >> transform.Rotation.y >> transform.Rotation.z
					>> transform.Scale.x >> transform.Scale.y >> transform.Scale.z))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Transform = transform;
				entities[it->second].HasTransform = true;
			}
			else if (token == "camera")
			{
				EntityId savedId = InvalidEntityId;
				CameraComponent camera;
				int primary = 0;
				if (!(stream >> savedId >> camera.FieldOfView >> camera.NearClip >> camera.FarClip >> primary))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				camera.Primary = primary != 0;
				entities[it->second].Camera = camera;
			}
			else if (token == "light")
			{
				EntityId savedId = InvalidEntityId;
				LightComponent light;
				if (!(stream >> savedId
					>> light.Direction.x >> light.Direction.y >> light.Direction.z
					>> light.Color.x >> light.Color.y >> light.Color.z
					>> light.Intensity))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Light = light;
			}
			else if (token == "mesh")
			{
				EntityId savedId = InvalidEntityId;
				AssetId meshId = INVALID_ASSET_ID;
				int visible = 1;
				if (!(stream >> savedId >> meshId >> visible))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Mesh = MeshComponent{ meshId, visible != 0 };
			}
			else if (token == "material")
			{
				EntityId savedId = InvalidEntityId;
				MaterialOverride materialOverride;
				MaterialAsset& value = materialOverride.Value;
				if (!(stream >> savedId >> materialOverride.Material
					>> value.baseColorFactor.x >> value.baseColorFactor.y
					>> value.baseColorFactor.z >> value.baseColorFactor.w
					>> value.metallicFactor >> value.roughnessFactor
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::BaseColor)]
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::MetallicRoughness)]
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Normal)]
					>> std::quoted(value.name)))
					return false;
				int alphaMode = 0;
				float alphaCutoff = 0.5f;
				int doubleSided = 0;
				if (stream >> alphaMode >> alphaCutoff >> doubleSided)
				{
					if (alphaMode < 0 || alphaMode > static_cast<int>(MaterialAlphaMode::Blend))
						return false;
					value.alphaMode = static_cast<MaterialAlphaMode>(alphaMode);
					value.alphaCutoff = std::clamp(alphaCutoff, 0.0f, 1.0f);
					value.doubleSided = doubleSided != 0;
				}

				float specularFactor = 1.0f;
				glm::vec3 specularColor{ 1.0f };
				float anisotropyFactor = 0.0f;
				float anisotropyRotation = 0.0f;
				glm::vec3 sheenColor{ 0.0f };
				float sheenRoughness = 0.0f;
				float clearcoat = 0.0f;
				float clearcoatRoughness = 0.0f;
				float subsurface = 0.0f;
				float transmission = 0.0f;
				float ior = 1.5f;
				float thickness = 0.0f;
				glm::vec3 attenuationColor{ 1.0f };
				float attenuationDistance = 0.0f;
				if (stream >> specularFactor
					>> specularColor.x >> specularColor.y >> specularColor.z
					>> anisotropyFactor >> anisotropyRotation
					>> sheenColor.x >> sheenColor.y >> sheenColor.z >> sheenRoughness
					>> clearcoat >> clearcoatRoughness
					>> subsurface >> transmission
					>> ior >> thickness
					>> attenuationColor.x >> attenuationColor.y >> attenuationColor.z
					>> attenuationDistance)
				{
					value.specularFactor = std::clamp(specularFactor, 0.0f, 1.0f);
					value.specularColorFactor = glm::clamp(specularColor, 0.0f, 1.0f);
					value.anisotropyFactor = std::clamp(anisotropyFactor, 0.0f, 1.0f);
					value.anisotropyRotation = anisotropyRotation;
					value.sheenColorFactor = glm::clamp(sheenColor, 0.0f, 1.0f);
					value.sheenRoughnessFactor = std::clamp(sheenRoughness, 0.0f, 1.0f);
					value.clearcoatFactor = std::clamp(clearcoat, 0.0f, 1.0f);
					value.clearcoatRoughnessFactor = std::clamp(clearcoatRoughness, 0.0f, 1.0f);
					value.subsurfaceFactor = std::clamp(subsurface, 0.0f, 1.0f);
					value.transmissionFactor = std::clamp(transmission, 0.0f, 1.0f);
					value.ior = std::clamp(ior, 1.0f, 3.0f);
					value.thicknessFactor = (std::max)(thickness, 0.0f);
					value.attenuationColor = glm::clamp(attenuationColor, 0.0001f, 1.0f);
					value.attenuationDistance = (std::max)(attenuationDistance, 0.0f);
				}

				// Optional extended material tail: emissive, occlusion, iridescence, dispersion,
				// unlit, diffuse transmission, remaining texture slots and KHR_texture_transform.
				stream.clear();
				glm::vec3 emissiveFactor{ 0.0f };
				float emissiveStrength = 1.0f;
				float occlusionStrength = 1.0f;
				float normalScale = 1.0f;
				float iridescenceFactor = 0.0f;
				float iridescenceIor = 1.3f;
				float iridescenceThicknessMin = 100.0f;
				float iridescenceThicknessMax = 400.0f;
				float dispersion = 0.0f;
				int unlit = 0;
				glm::vec3 diffuseTransmissionColor{ 1.0f };
				auto extraTextureIds = value.TextureIds;
				std::array<MaterialUvTransform, MaterialTextureCount> textureTransforms{};
				bool parsedExtended = static_cast<bool>(stream
					>> emissiveFactor.x >> emissiveFactor.y >> emissiveFactor.z
					>> emissiveStrength >> occlusionStrength >> normalScale
					>> iridescenceFactor >> iridescenceIor
					>> iridescenceThicknessMin >> iridescenceThicknessMax
					>> dispersion >> unlit
					>> diffuseTransmissionColor.x >> diffuseTransmissionColor.y >> diffuseTransmissionColor.z);
				if (parsedExtended)
				{
					for (std::size_t slot = 3; slot < MaterialTextureCount && parsedExtended; ++slot)
						parsedExtended = static_cast<bool>(stream >> extraTextureIds[slot]);
					for (std::size_t slot = 0; slot < MaterialTextureCount && parsedExtended; ++slot)
					{
						MaterialUvTransform uv;
						int texCoord = 0;
						parsedExtended = static_cast<bool>(stream
							>> uv.Offset.x >> uv.Offset.y >> uv.Scale.x >> uv.Scale.y >> uv.Rotation >> texCoord);
						uv.TexCoord = texCoord >= 1 ? 1 : 0;
						textureTransforms[slot] = uv;
					}
				}
				if (parsedExtended)
				{
					value.emissiveFactor = emissiveFactor;
					value.emissiveStrength = (std::max)(emissiveStrength, 0.0f);
					value.occlusionStrength = std::clamp(occlusionStrength, 0.0f, 1.0f);
					value.normalScale = normalScale;
					value.iridescenceFactor = std::clamp(iridescenceFactor, 0.0f, 1.0f);
					value.iridescenceIor = std::clamp(iridescenceIor, 1.0f, 2.333f);
					value.iridescenceThicknessMin = (std::max)(iridescenceThicknessMin, 0.0f);
					value.iridescenceThicknessMax = (std::max)(iridescenceThicknessMax, 0.0f);
					value.dispersion = (std::max)(dispersion, 0.0f);
					value.unlit = unlit != 0;
					value.diffuseTransmissionColorFactor = glm::clamp(diffuseTransmissionColor, 0.0f, 1.0f);
					value.TextureIds = extraTextureIds;
					value.TextureTransforms = textureTransforms;
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Mesh)
					return false;
				entities[it->second].Mesh->MaterialOverrides.push_back(std::move(materialOverride));
			}
			else if (token == "animation")
			{
				EntityId savedId = InvalidEntityId;
				AnimationComponent animation;
				int loop = 1;
				int playing = 1;
				if (!(stream >> savedId >> animation.Animation >> animation.Time >> animation.Speed
					>> loop >> playing))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				animation.Loop = loop != 0;
				animation.Playing = playing != 0;
				entities[it->second].Animation = animation;
			}
			else if (token == "script")
			{
				EntityId savedId = InvalidEntityId;
				AssetId scriptId = INVALID_ASSET_ID;
				if (!(stream >> savedId >> scriptId))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Scripts.push_back(scriptId);
			}
			else if (token == "behavior")
			{
				EntityId savedId = InvalidEntityId;
				std::string name;
				if (!(stream >> savedId >> std::quoted(name)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!name.empty())
					entities[it->second].Behaviors.push_back(std::move(name));
			}
			else if (token == "rigidbody")
			{
				EntityId savedId = InvalidEntityId;
				int motion = 0;
				int enabled = 1;
				RigidBodyComponent body;
				if (!(stream >> savedId >> motion >> body.Mass >> body.Friction >> body.Restitution
					>> body.GravityScale >> enabled))
					return false;
				int ragdoll = 0;
				if (stream >> ragdoll)
					body.Ragdoll = ragdoll != 0;
				if (motion < static_cast<int>(RigidBodyType::Static) || motion > static_cast<int>(RigidBodyType::Dynamic))
					return false;
				body.Motion = static_cast<RigidBodyType>(motion);
				body.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Physics = body;
			}
			else if (token == "collider")
			{
				EntityId savedId = InvalidEntityId;
				ColliderData collider;
				int target = 0;
				int shape = 0;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(collider.Name) >> target
					>> collider.SkeletonSlot >> collider.BoneIndex >> shape
					>> collider.ShapeSize.x >> collider.ShapeSize.y >> collider.ShapeSize.z
					>> collider.Radius >> collider.Height
					>> collider.LocalPosition.x >> collider.LocalPosition.y >> collider.LocalPosition.z
					>> collider.LocalRotation.x >> collider.LocalRotation.y >> collider.LocalRotation.z
					>> enabled))
					return false;
				if (target < static_cast<int>(ColliderTarget::Entity) || target > static_cast<int>(ColliderTarget::Bone))
					return false;
				if (shape < static_cast<int>(ColliderType::Box) || shape > static_cast<int>(ColliderType::Capsule))
					return false;
				collider.Target = static_cast<ColliderTarget>(target);
				collider.Shape = static_cast<ColliderType>(shape);
				collider.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				entities[it->second].Physics->Colliders.push_back(std::move(collider));
			}
			else if (token == "constraint")
			{
				EntityId savedId = InvalidEntityId;
				PhysicsConstraint constraint;
				int type = 0;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(constraint.Name) >> type
					>> constraint.BodyA.Entity >> constraint.BodyA.Collider
					>> constraint.BodyB.Entity >> constraint.BodyB.Collider
					>> constraint.LocalAnchorA.x >> constraint.LocalAnchorA.y >> constraint.LocalAnchorA.z
					>> constraint.LocalAnchorB.x >> constraint.LocalAnchorB.y >> constraint.LocalAnchorB.z
					>> constraint.Axis.x >> constraint.Axis.y >> constraint.Axis.z
					>> constraint.LimitsMin >> constraint.LimitsMax))
					return false;
				std::vector<std::string> tail;
				for (std::string tokenValue; stream >> tokenValue;)
					tail.push_back(std::move(tokenValue));
				enabled = 1;
				if (tail.size() == 1)
				{
					enabled = std::stoi(tail[0]);
				}
				else if (tail.size() >= 4)
				{
					constraint.ConeAngle = std::stof(tail[0]);
					constraint.Friction = std::stof(tail[1]);
					constraint.Priority = std::stoi(tail[2]);
					enabled = std::stoi(tail[3]);
				}
				else
				{
					return false;
				}
				if (type < static_cast<int>(ConstraintType::Fixed) || type > static_cast<int>(ConstraintType::SwingTwist))
					return false;
				constraint.Type = static_cast<ConstraintType>(type);
				constraint.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				entities[it->second].Physics->Constraints.push_back(std::move(constraint));
			}
			else if (token == "physics")
			{
				// Legacy single-collider format.
				EntityId savedId = InvalidEntityId;
				int motion = 0;
				int collider = 0;
				ColliderData legacy;
				RigidBodyComponent body;
				int enabled = 1;
				if (!(stream >> savedId >> motion >> collider
					>> legacy.ShapeSize.x >> legacy.ShapeSize.y >> legacy.ShapeSize.z
					>> legacy.Radius >> legacy.Height
					>> body.Mass >> body.Friction >> body.Restitution >> body.GravityScale
					>> enabled))
					return false;
				if (motion < static_cast<int>(RigidBodyType::Static) || motion > static_cast<int>(RigidBodyType::Dynamic))
					return false;
				if (collider < static_cast<int>(ColliderType::Box) || collider > static_cast<int>(ColliderType::Capsule))
					return false;
				body.Motion = static_cast<RigidBodyType>(motion);
				body.Enabled = enabled != 0;
				legacy.Shape = static_cast<ColliderType>(collider);
				body.Colliders.push_back(legacy);
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Physics = body;
			}
			else
			{
				return false;
			}
		}

		if (in.bad())
			return false;

		for (const LoadedEntity& entity : entities)
		{
			if (entity.SavedParent == InvalidEntityId)
				continue;
			if (entity.SavedParent == entity.SavedId || !indexById.contains(entity.SavedParent))
				return false;

			EntityId current = entity.SavedParent;
			std::size_t steps = 0;
			while (current != InvalidEntityId)
			{
				if (current == entity.SavedId || ++steps > entities.size())
					return false;
				auto it = indexById.find(current);
				if (it == indexById.end())
					return false;
				current = entities[it->second].SavedParent;
			}
		}

		Scene loaded;
		std::unordered_map<EntityId, EntityId> idRemap;
		for (const LoadedEntity& entity : entities)
		{
			const EntityId newId = loaded.CreateEntity(entity.Name.Name);
			idRemap.emplace(entity.SavedId, newId);

			auto& registry = loaded.m_Registry;
			if (entity.HasTransform)
			{
				if (auto* transform = registry.TryGet<TransformComponent>(newId))
					*transform = entity.Transform;
			}
			if (entity.Camera)
				registry.Emplace<CameraComponent>(newId, *entity.Camera);
			if (entity.Light)
				registry.Emplace<LightComponent>(newId, *entity.Light);
			if (entity.Mesh)
				registry.Emplace<MeshComponent>(newId, *entity.Mesh);
			if (entity.Animation)
				registry.Emplace<AnimationComponent>(newId, *entity.Animation);
			if (!entity.Scripts.empty() || !entity.Behaviors.empty())
			{
				ScriptComponent component;
				component.Scripts = entity.Scripts;
				component.Behaviors = entity.Behaviors;
				registry.Emplace<ScriptComponent>(newId, std::move(component));
			}
			if (entity.Physics)
				registry.Emplace<RigidBodyComponent>(newId, *entity.Physics);
		}

		for (const LoadedEntity& entity : entities)
		{
			if (!entity.Physics)
				continue;
			auto* physics = loaded.m_Registry.TryGet<RigidBodyComponent>(idRemap.at(entity.SavedId));
			if (!physics)
				continue;
			for (PhysicsConstraint& constraint : physics->Constraints)
			{
				auto remapRef = [&](PhysicsBodyRef& ref) {
					if (ref.Entity == InvalidEntityId)
						return;
					const auto found = idRemap.find(ref.Entity);
					ref.Entity = found != idRemap.end() ? found->second : InvalidEntityId;
				};
				remapRef(constraint.BodyA);
				remapRef(constraint.BodyB);
			}
		}

		for (const LoadedEntity& entity : entities)
		{
			if (entity.SavedParent == InvalidEntityId)
				continue;
			loaded.SetParent(idRemap.at(entity.SavedId), idRemap.at(entity.SavedParent));
		}

		m_Registry = std::move(loaded.m_Registry);
		m_Roots = std::move(loaded.m_Roots);
		if (remap)
			*remap = std::move(idRemap);
		return true;
	}

	void Scene::DetachFromParent(EntityId entity)
	{
		auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity);
		if (!hierarchy)
			return;

		if (hierarchy->Parent != InvalidEntityId)
		{
			if (auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(hierarchy->Parent))
				std::erase(parentHierarchy->Children, entity);
		}
		else
		{
			std::erase(m_Roots, entity);
		}

		hierarchy->Parent = InvalidEntityId;
	}

	bool Scene::IsDescendant(EntityId entity, EntityId ancestor) const
	{
		EntityId current = entity;
		while (current != InvalidEntityId)
		{
			if (current == ancestor)
				return true;
			const auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(current);
			if (!hierarchy)
				break;
			current = hierarchy->Parent;
		}
		return false;
	}
}
