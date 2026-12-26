#pragma once
#include "Entity.h"
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Rune
{
	namespace Detail
	{
		class ComponentPoolBase
		{
		public:
			virtual ~ComponentPoolBase() = default;
			virtual void Remove(std::uint32_t entityIndex) = 0;
		};

		template<typename T>
		class ComponentPool final : public ComponentPoolBase
		{
		public:
			template<typename... Args>
			T& Emplace(std::uint32_t entityIndex, Args&&... args)
			{
				if (T* existing = TryGet(entityIndex))
				{
					*existing = T(std::forward<Args>(args)...);
					return *existing;
				}

				const std::size_t denseIndex = m_Components.size();
				m_Components.emplace_back(std::forward<Args>(args)...);
				m_Entities.push_back(entityIndex);
				m_Sparse.emplace(entityIndex, denseIndex);
				return m_Components.back();
			}

			T* TryGet(std::uint32_t entityIndex)
			{
				auto it = m_Sparse.find(entityIndex);
				return it == m_Sparse.end() ? nullptr : &m_Components[it->second];
			}

			const T* TryGet(std::uint32_t entityIndex) const
			{
				auto it = m_Sparse.find(entityIndex);
				return it == m_Sparse.end() ? nullptr : &m_Components[it->second];
			}

			void Remove(std::uint32_t entityIndex) override
			{
				auto it = m_Sparse.find(entityIndex);
				if (it == m_Sparse.end())
					return;

				const std::size_t denseIndex = it->second;
				const std::size_t lastIndex = m_Components.size() - 1;
				if (denseIndex != lastIndex)
				{
					const std::uint32_t movedEntity = m_Entities[lastIndex];
					m_Components[denseIndex] = std::move(m_Components[lastIndex]);
					m_Entities[denseIndex] = movedEntity;
					m_Sparse[movedEntity] = denseIndex;
				}

				m_Components.pop_back();
				m_Entities.pop_back();
				m_Sparse.erase(it);
			}

		private:
			std::vector<T> m_Components;
			std::vector<std::uint32_t> m_Entities;
			std::unordered_map<std::uint32_t, std::size_t> m_Sparse;
		};
	}

	class Registry
	{
	public:
		EntityId Create();
		void Destroy(EntityId id);
		bool Alive(EntityId id) const;
		void Clear();
		std::size_t EntityCount() const;

	public:
		template<typename T, typename... Args>
		T& Emplace(EntityId id, Args&&... args);

		template<typename T>
		T* TryGet(EntityId id);

		template<typename T>
		const T* TryGet(EntityId id) const;

		template<typename T>
		bool Has(EntityId id) const;

		template<typename T>
		void Remove(EntityId id);

		template<typename... Ts, typename Fn>
			requires std::invocable<Fn, EntityId, Ts&...>
		void Each(Fn&& fn);

		template<typename Fn>
			requires std::invocable<Fn, EntityId>
		void EachEntity(Fn&& fn) const;

		template<typename Fn>
			requires std::invocable<Fn, EntityId>
		void EachEntity(Fn&& fn);

	private:
		struct EntitySlot
		{
			std::uint32_t Generation = 1;
			bool Alive = false;
		};

		template<typename T>
		Detail::ComponentPool<T>& PoolGet();

		template<typename T>
		Detail::ComponentPool<T>* PoolFind();

		template<typename T>
		const Detail::ComponentPool<T>* PoolFind() const;

		std::vector<EntitySlot> m_Slots;
		std::vector<std::uint32_t> m_FreeList;
		std::unordered_map<std::type_index, std::unique_ptr<Detail::ComponentPoolBase>> m_Pools;
	};

	template<typename T>
	Detail::ComponentPool<T>& Registry::PoolGet()
	{
		const std::type_index key(typeid(T));
		auto it = m_Pools.find(key);
		if (it == m_Pools.end())
		{
			auto pool = std::make_unique<Detail::ComponentPool<T>>();
			auto* raw = pool.get();
			m_Pools.emplace(key, std::move(pool));
			return *raw;
		}
		return *static_cast<Detail::ComponentPool<T>*>(it->second.get());
	}

	template<typename T>
	Detail::ComponentPool<T>* Registry::PoolFind()
	{
		auto it = m_Pools.find(std::type_index(typeid(T)));
		return it == m_Pools.end() ? nullptr : static_cast<Detail::ComponentPool<T>*>(it->second.get());
	}

	template<typename T>
	const Detail::ComponentPool<T>* Registry::PoolFind() const
	{
		auto it = m_Pools.find(std::type_index(typeid(T)));
		return it == m_Pools.end() ? nullptr : static_cast<const Detail::ComponentPool<T>*>(it->second.get());
	}

	template<typename T, typename... Args>
	T& Registry::Emplace(EntityId id, Args&&... args)
	{
		assert(Alive(id) && "Cannot emplace a component on a dead entity");
		return PoolGet<T>().Emplace(EntityIndex(id), std::forward<Args>(args)...);
	}

	template<typename T>
	T* Registry::TryGet(EntityId id)
	{
		if (!Alive(id))
			return nullptr;
		auto* pool = PoolFind<T>();
		return pool ? pool->TryGet(EntityIndex(id)) : nullptr;
	}

	template<typename T>
	const T* Registry::TryGet(EntityId id) const
	{
		if (!Alive(id))
			return nullptr;
		const auto* pool = PoolFind<T>();
		return pool ? pool->TryGet(EntityIndex(id)) : nullptr;
	}

	template<typename T>
	bool Registry::Has(EntityId id) const
	{
		return TryGet<T>(id) != nullptr;
	}

	template<typename T>
	void Registry::Remove(EntityId id)
	{
		if (!Alive(id))
			return;
		if (auto* pool = PoolFind<T>())
			pool->Remove(EntityIndex(id));
	}

	template<typename... Ts, typename Fn>
		requires std::invocable<Fn, EntityId, Ts&...>
	void Registry::Each(Fn&& fn)
	{
		for (std::uint32_t index = 0; index < m_Slots.size(); ++index)
		{
			const EntitySlot& slot = m_Slots[index];
			if (!slot.Alive)
				continue;

			const EntityId id = MakeEntityId(index, slot.Generation);
			if ((Has<Ts>(id) && ...))
				std::invoke(fn, id, *TryGet<Ts>(id)...);
		}
	}

	template<typename Fn>
		requires std::invocable<Fn, EntityId>
	void Registry::EachEntity(Fn&& fn) const
	{
		for (std::uint32_t index = 0; index < m_Slots.size(); ++index)
		{
			const EntitySlot& slot = m_Slots[index];
			if (slot.Alive)
				std::invoke(fn, MakeEntityId(index, slot.Generation));
		}
	}

	template<typename Fn>
		requires std::invocable<Fn, EntityId>
	void Registry::EachEntity(Fn&& fn)
	{
		static_cast<const Registry&>(*this).EachEntity(std::forward<Fn>(fn));
	}
}
