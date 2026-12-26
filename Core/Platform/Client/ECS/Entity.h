#pragma once
#include <cstdint>

namespace Rune
{
	using EntityId = std::uint64_t;
	inline constexpr EntityId InvalidEntityId = 0;

	constexpr EntityId MakeEntityId(std::uint32_t index, std::uint32_t generation)
	{
		return (static_cast<EntityId>(generation) << 32) | static_cast<EntityId>(index);
	}

	constexpr std::uint32_t EntityIndex(EntityId id)
	{
		return static_cast<std::uint32_t>(id & 0xFFFFFFFFu);
	}

	constexpr std::uint32_t EntityGeneration(EntityId id)
	{
		return static_cast<std::uint32_t>(id >> 32);
	}

	struct Entity
	{
		EntityId Id = InvalidEntityId;

		bool IsValid() const { return Id != InvalidEntityId; }
		bool operator==(const Entity&) const = default;
	};
}
