#include "ClientLayer.h"
#include "Application-Client.h"
#include "ECS/Components.h"
#include "log/log.h"
#include <algorithm>
#include <string>

void ClientLayer::SelectScript(Rune::AssetId scriptId)
{
	const auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId);
	m_SelectedScript = script ? scriptId : Rune::INVALID_ASSET_ID;
	if (!script)
		return;

	if (script->Kind == Rune::ScriptKind::NodeGraph)
	{
		m_ShowNodeEditor = true;
		m_FocusNodeEditorRequested = true;
		return;
	}
	m_ShowScriptEditor = true;
	m_FocusScriptEditorRequested = true;
	m_ScriptEditorPanel.SelectMode(Rune::ScriptEditorPanel::SourceMode::Lua);
}

void ClientLayer::OpenGameplaySource()
{
	m_ShowScriptEditor = true;
	m_FocusScriptEditorRequested = true;
	m_ScriptEditorPanel.SelectMode(Rune::ScriptEditorPanel::SourceMode::Cpp);
}

void ClientLayer::AttachScriptToEntity(Rune::EntityId entity, Rune::AssetId scriptId)
{
	auto& registry = m_Scene.RegistryGet();
	auto& assets = Rune::Application::Get().AssetRegistryGet();
	const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId);
	if (!registry.Alive(entity) || !script)
		return;

	Rune::ScriptComponent* scripts = registry.TryGet<Rune::ScriptComponent>(entity);
	if (scripts && std::find(scripts->Scripts.begin(), scripts->Scripts.end(), scriptId) != scripts->Scripts.end())
	{
		SelectScript(scriptId);
		return;
	}

	m_History.Begin(m_Scene, m_SelectedEntity);
	if (!scripts)
		scripts = &registry.Emplace<Rune::ScriptComponent>(entity);
	scripts->Scripts.push_back(scriptId);
	m_History.Commit(m_Scene, m_SelectedEntity);
	SelectScript(scriptId);

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	RUNE_INFO("Attached {} script '{}' to entity '{}'",
		script->Kind == Rune::ScriptKind::NodeGraph ? "node graph" : "Lua", script->Name,
		name ? name->Name.c_str() : "Entity");
}

void ClientLayer::DetachScriptFromEntity(Rune::EntityId entity, Rune::AssetId scriptId)
{
	auto& registry = m_Scene.RegistryGet();
	Rune::ScriptComponent* scripts = registry.TryGet<Rune::ScriptComponent>(entity);
	if (!scripts)
		return;

	const auto found = std::find(scripts->Scripts.begin(), scripts->Scripts.end(), scriptId);
	if (found == scripts->Scripts.end())
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	scripts->Scripts.erase(found);
	if (scripts->Empty())
		registry.Remove<Rune::ScriptComponent>(entity);
	m_History.Commit(m_Scene, m_SelectedEntity);

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	RUNE_INFO("Removed Lua script #{} from entity '{}'", scriptId, name ? name->Name.c_str() : "Entity");
}

Rune::AssetId ClientLayer::CreateLuaScriptForEntity(Rune::EntityId entity)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return Rune::INVALID_ASSET_ID;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	std::string baseName = "Script";
	if (const auto* name = registry.TryGet<Rune::NameComponent>(entity))
		baseName = "Script - " + name->Name;
	const Rune::AssetId scriptId = assets.ScriptCreate(baseName);
	if (scriptId == Rune::INVALID_ASSET_ID)
		return Rune::INVALID_ASSET_ID;

	AttachScriptToEntity(entity, scriptId);
	if (const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId))
		RUNE_INFO("Created Lua script '{}' ({})", script->Name, script->SourcePath.string());
	return scriptId;
}

Rune::AssetId ClientLayer::CreateNodeGraphForEntity(Rune::EntityId entity)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity))
		return Rune::INVALID_ASSET_ID;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	std::string baseName = "Graph";
	if (const auto* name = registry.TryGet<Rune::NameComponent>(entity))
		baseName = "Graph - " + name->Name;
	const Rune::AssetId scriptId = assets.ScriptCreate(baseName, Rune::ScriptKind::NodeGraph);
	if (scriptId == Rune::INVALID_ASSET_ID)
		return Rune::INVALID_ASSET_ID;

	AttachScriptToEntity(entity, scriptId);
	if (const Rune::ScriptAsset* script = assets.ScriptTryGet(scriptId))
		RUNE_INFO("Created node graph script '{}' ({})", script->Name, script->SourcePath.string());
	return scriptId;
}

void ClientLayer::AttachBehaviorToEntity(Rune::EntityId entity, const std::string& behavior)
{
	auto& registry = m_Scene.RegistryGet();
	if (!registry.Alive(entity) || !m_GameplayModule.HasBehavior(behavior))
		return;

	Rune::ScriptComponent* scripts = registry.TryGet<Rune::ScriptComponent>(entity);
	if (scripts && std::find(scripts->Behaviors.begin(), scripts->Behaviors.end(), behavior) != scripts->Behaviors.end())
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	if (!scripts)
		scripts = &registry.Emplace<Rune::ScriptComponent>(entity);
	scripts->Behaviors.push_back(behavior);
	m_History.Commit(m_Scene, m_SelectedEntity);

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	RUNE_INFO("Attached native behavior '{}' to entity '{}'", behavior,
		name ? name->Name.c_str() : "Entity");
}

void ClientLayer::DetachBehaviorFromEntity(Rune::EntityId entity, const std::string& behavior)
{
	auto& registry = m_Scene.RegistryGet();
	Rune::ScriptComponent* scripts = registry.TryGet<Rune::ScriptComponent>(entity);
	if (!scripts)
		return;

	const auto found = std::find(scripts->Behaviors.begin(), scripts->Behaviors.end(), behavior);
	if (found == scripts->Behaviors.end())
		return;

	m_History.Begin(m_Scene, m_SelectedEntity);
	scripts->Behaviors.erase(found);
	if (scripts->Empty())
		registry.Remove<Rune::ScriptComponent>(entity);
	m_History.Commit(m_Scene, m_SelectedEntity);

	const auto* name = registry.TryGet<Rune::NameComponent>(entity);
	RUNE_INFO("Removed native behavior '{}' from entity '{}'", behavior, name ? name->Name.c_str() : "Entity");
}
