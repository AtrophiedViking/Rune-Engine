#include "EditorHistory.h"
#include <unordered_map>
#include <utility>

namespace Rune
{
	SceneSnapshot EditorHistory::Capture(const Scene& scene, EntityId selected) const
	{
		return SceneSnapshot{ scene.SaveToString(), selected };
	}

	void EditorHistory::Begin(const Scene& scene, EntityId selected)
	{
		if (!m_HasPending)
			Begin(Capture(scene, selected));
	}

	void EditorHistory::Begin(const SceneSnapshot& snapshot)
	{
		if (m_HasPending)
			return;
		m_Pending = snapshot;
		m_HasPending = true;
	}

	void EditorHistory::Commit(const Scene& scene, EntityId selected)
	{
		if (!m_HasPending)
			return;

		SceneSnapshot before = std::move(m_Pending);
		m_Pending = {};
		m_HasPending = false;

		SceneSnapshot after = Capture(scene, selected);
		if (before.Data != after.Data)
			Push(std::move(before), std::move(after));
	}

	void EditorHistory::Record(const SceneSnapshot& before, const Scene& scene, EntityId selected)
	{
		if (m_HasPending)
			return;

		SceneSnapshot after = Capture(scene, selected);
		if (before.Data != after.Data)
			Push(before, std::move(after));
	}

	void EditorHistory::Cancel()
	{
		m_Pending = {};
		m_HasPending = false;
	}

	void EditorHistory::Clear()
	{
		Cancel();
		m_Undo.clear();
		m_Redo.clear();
	}

	bool EditorHistory::Undo(Scene& scene, EntityId& selected)
	{
		if (m_Undo.empty())
			return false;

		Change change = std::move(m_Undo.back());
		m_Undo.pop_back();
		if (!Restore(change.Before, scene, selected))
			return false;

		m_Redo.push_back(std::move(change));
		return true;
	}

	bool EditorHistory::Redo(Scene& scene, EntityId& selected)
	{
		if (m_Redo.empty())
			return false;

		Change change = std::move(m_Redo.back());
		m_Redo.pop_back();
		if (!Restore(change.After, scene, selected))
			return false;

		m_Undo.push_back(std::move(change));
		return true;
	}

	void EditorHistory::Push(SceneSnapshot before, SceneSnapshot after)
	{
		Change change;
		change.Before = std::move(before);
		change.After = std::move(after);
		m_Undo.push_back(std::move(change));
		if (m_Undo.size() > MaxEntries)
			m_Undo.erase(m_Undo.begin());
		m_Redo.clear();
	}

	bool EditorHistory::Restore(const SceneSnapshot& snapshot, Scene& scene, EntityId& selected)
	{
		std::unordered_map<EntityId, EntityId> remap;
		if (!scene.LoadFromString(snapshot.Data, &remap))
			return false;

		const auto it = remap.find(snapshot.Selected);
		selected = it != remap.end() ? it->second : InvalidEntityId;
		return true;
	}
}
