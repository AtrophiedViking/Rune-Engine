#pragma once
#include "../Registry.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Rune
{
	class Scene
	{
	public:
		EntityId CreateEntity(const std::string& name, EntityId parent = InvalidEntityId);
		void DestroyEntity(EntityId entity);
		bool CanSetParent(EntityId child, EntityId parent) const;
		bool SetParent(EntityId child, EntityId parent);
		void Clear();
		EntityId FindByName(std::string_view name) const;
		bool SaveToFile(const std::filesystem::path& path) const;
		bool LoadFromFile(const std::filesystem::path& path);
		std::string SaveToString() const;
		// Optional remap translates saved entity IDs to newly allocated IDs.
		bool LoadFromString(std::string_view data, std::unordered_map<EntityId, EntityId>* remap = nullptr);

	public:
		Registry& RegistryGet() { return m_Registry; }
		const Registry& RegistryGet() const { return m_Registry; }
		const std::vector<EntityId>& RootsGet() const { return m_Roots; }

	private:
		void DetachFromParent(EntityId entity);
		bool IsDescendant(EntityId entity, EntityId ancestor) const;

		Registry m_Registry;
		std::vector<EntityId> m_Roots;
	};
}
