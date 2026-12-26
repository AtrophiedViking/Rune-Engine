#include "Registry.h"

namespace Rune
{
	EntityId Registry::Create()
	{
		if (!m_FreeList.empty())
		{
			const std::uint32_t index = m_FreeList.back();
			m_FreeList.pop_back();
			EntitySlot& slot = m_Slots[index];
			slot.Alive = true;
			return MakeEntityId(index, slot.Generation);
		}

		const std::uint32_t index = static_cast<std::uint32_t>(m_Slots.size());
		m_Slots.push_back(EntitySlot{ 1, true });
		return MakeEntityId(index, 1);
	}

	void Registry::Destroy(EntityId id)
	{
		if (!Alive(id))
			return;

		const std::uint32_t index = EntityIndex(id);
		for (auto& [type, pool] : m_Pools)
			pool->Remove(index);

		EntitySlot& slot = m_Slots[index];
		slot.Alive = false;
		++slot.Generation;
		if (slot.Generation == 0)
			slot.Generation = 1;

		m_FreeList.push_back(index);
	}

	bool Registry::Alive(EntityId id) const
	{
		const std::uint32_t index = EntityIndex(id);
		if (index >= m_Slots.size())
			return false;

		const EntitySlot& slot = m_Slots[index];
		return slot.Alive && slot.Generation == EntityGeneration(id);
	}

	void Registry::Clear()
	{
		m_Pools.clear();
		m_Slots.clear();
		m_FreeList.clear();
	}

	std::size_t Registry::EntityCount() const
	{
		return m_Slots.size() - m_FreeList.size();
	}
}
