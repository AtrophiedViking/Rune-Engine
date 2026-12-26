#pragma once
#include "ECS/Resource/Scene.h"
#include <cstddef>
#include <string>
#include <vector>

namespace Rune
{
	struct SceneSnapshot
	{
		std::string Data;
		EntityId Selected = InvalidEntityId;
	};

	// Snapshot-based editor history for scene state. Scene.LoadFromString
	// allocates new entity IDs, so snapshots also restore selection through the
	// load remap.
	class EditorHistory
	{
	public:
		static constexpr std::size_t MaxEntries = 128;

		SceneSnapshot Capture(const Scene& scene, EntityId selected) const;
		void Begin(const Scene& scene, EntityId selected);
		void Begin(const SceneSnapshot& snapshot);
		void Commit(const Scene& scene, EntityId selected);
		void Record(const SceneSnapshot& before, const Scene& scene, EntityId selected);
		void Cancel();
		void Clear();

		bool Undo(Scene& scene, EntityId& selected);
		bool Redo(Scene& scene, EntityId& selected);
		bool CanUndo() const { return !m_Undo.empty(); }
		bool CanRedo() const { return !m_Redo.empty(); }
		bool IsEditing() const { return m_HasPending; }

	private:
		struct Change
		{
			SceneSnapshot Before;
			SceneSnapshot After;
		};

		void Push(SceneSnapshot before, SceneSnapshot after);
		static bool Restore(const SceneSnapshot& snapshot, Scene& scene, EntityId& selected);

		SceneSnapshot m_Pending;
		bool m_HasPending = false;
		std::vector<Change> m_Undo;
		std::vector<Change> m_Redo;
	};
}
