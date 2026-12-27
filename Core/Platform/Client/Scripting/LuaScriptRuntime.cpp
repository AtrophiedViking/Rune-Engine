#include "LuaScriptRuntime.h"
#include "ScriptAsset.h"
#include "../ECS/Components.h"
#include "log/log.h"
#include <sol/sol.hpp>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Rune
{
	namespace
	{
		bool ReadTextFile(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return false;
			std::ostringstream stream;
			stream << file.rdbuf();
			out = stream.str();
			return true;
		}
	}

	struct LuaScriptRuntime::Impl
	{
		struct ScriptDef
		{
			sol::table Definition;
			bool Valid = false;
			std::filesystem::path Path;
			std::filesystem::file_time_type Stamp{};
			std::uintmax_t Size = 0;
			bool HasStamp = false;
			std::size_t SourceHash = 0;
		};

		struct ActiveScript
		{
			EntityId Entity = InvalidEntityId;
			AssetId Script = INVALID_ASSET_ID;
			sol::table Instance;
		};

		sol::state State;
		AssetRegistry* Assets = nullptr;
		Scene* ScenePtr = nullptr;
		bool Initialized = false;
		bool Playing = false;
		float LastDeltaTime = 0.0f;
		double ElapsedTime = 0.0;
		std::unordered_map<AssetId, ScriptDef> Definitions;
		std::vector<ActiveScript> Active;
		std::string LastError;

		Registry* RegistryGet() const
		{
			return ScenePtr ? &ScenePtr->RegistryGet() : nullptr;
		}

		void LogError(const std::string& scriptName, const std::string& message)
		{
			LastError = message;
			RUNE_ERROR("Lua script '{}': {}", scriptName, message);
		}

		// ---- rune library ---------------------------------------------------

		sol::table VectorTableGet(const glm::vec3& value)
		{
			sol::table table = State.create_table();
			table["x"] = value.x;
			table["y"] = value.y;
			table["z"] = value.z;
			return table;
		}

		sol::table TransformGetTable(EntityId entity, int field)
		{
			Registry* registry = RegistryGet();
			const TransformComponent* transform = registry ? registry->TryGet<TransformComponent>(entity) : nullptr;
			if (!transform)
				return VectorTableGet(glm::vec3(0.0f));
			switch (field)
			{
			case 1: return VectorTableGet(transform->Rotation);
			case 2: return VectorTableGet(transform->Scale);
			default: return VectorTableGet(transform->Position);
			}
		}

		bool TransformSetVector(EntityId entity, int field, float x, float y, float z)
		{
			Registry* registry = RegistryGet();
			TransformComponent* transform = registry ? registry->TryGet<TransformComponent>(entity) : nullptr;
			if (!transform)
				return false;
			const glm::vec3 value(x, y, z);
			switch (field)
			{
			case 1: transform->Rotation = value; break;
			case 2: transform->Scale = value; break;
			default: transform->Position = value; break;
			}
			return true;
		}

		void BindRuneLibrary()
		{
			sol::table rune = State["rune"].get_or_create<sol::table>();
			Impl* self = this;
			rune.set_function("log", [self](const std::string& message) { RUNE_INFO("[Lua] {}", message); });
			rune.set_function("warn", [self](const std::string& message) { RUNE_WARN("[Lua] {}", message); });
			rune.set_function("error", [self](const std::string& message) { RUNE_ERROR("[Lua] {}", message); });
			rune.set_function("getPosition", [self](EntityId e) { return self->TransformGetTable(e, 0); });
			rune.set_function("getRotation", [self](EntityId e) { return self->TransformGetTable(e, 1); });
			rune.set_function("getScale", [self](EntityId e) { return self->TransformGetTable(e, 2); });
			rune.set_function("setPosition", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 0, x, y, z); });
			rune.set_function("setRotation", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 1, x, y, z); });
			rune.set_function("setScale", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 2, x, y, z); });
			rune.set_function("findEntity", [self](const std::string& name) -> EntityId {
				return self->ScenePtr ? self->ScenePtr->FindByName(name) : InvalidEntityId;
			});
			rune.set_function("getTime", [self]() { return self->ElapsedTime; });
			rune.set_function("getDeltaTime", [self]() { return self->LastDeltaTime; });
		}

		// ---- Compilation ----------------------------------------------------

		bool Compile(const std::string& source, const std::string& scriptName, sol::table& outTable, std::string& error)
		{
			sol::load_result loaded = State.load(source, "@" + scriptName);
			if (!loaded.valid())
			{
				sol::error parseError = loaded;
				error = parseError.what();
				return false;
			}
			sol::protected_function chunk = loaded;
			sol::environment env(State, sol::create, State.globals());
			env["__scriptName"] = scriptName;
			sol::set_environment(env, chunk);

			sol::protected_function_result result = chunk();
			if (!result.valid())
			{
				sol::error runtimeError = result;
				error = runtimeError.what();
				return false;
			}

			sol::object returned = result;
			if (returned.get_type() == sol::type::table)
			{
				outTable = returned.as<sol::table>();
				return true;
			}

			// Also accept scripts that define lifecycle functions as globals in their chunk.
			sol::table fallback = State.create_table();
			bool any = false;
			for (const char* name : { "onStart", "onUpdate", "onDestroy" })
			{
				sol::object function = env[name];
				if (function.get_type() == sol::type::function)
				{
					fallback[name] = function;
					any = true;
				}
			}
			if (!any)
			{
				error = "script must return a table with onStart/onUpdate/onDestroy functions";
				return false;
			}
			outTable = fallback;
			return true;
		}

		void CallLifecycle(const sol::table& definition, const char* functionName, sol::table& instance,
			const std::string& scriptName, float deltaTime, bool passDeltaTime)
		{
			sol::object functionObject = definition[functionName];
			if (functionObject.get_type() != sol::type::function)
				return;
			sol::protected_function function = functionObject.as<sol::protected_function>();
			sol::protected_function_result result = passDeltaTime
				? function(instance, deltaTime)
				: function(instance);
			if (!result.valid())
			{
				sol::error error = result;
				LogError(scriptName, std::string(functionName) + ": " + error.what());
			}
		}

		// ---- Definitions ----------------------------------------------------

		ScriptDef* DefinitionGet(AssetId id)
		{
			const auto it = Definitions.find(id);
			return it != Definitions.end() ? &it->second : nullptr;
		}

		void DestroyInstancesForScript(AssetId id)
		{
			for (std::size_t i = Active.size(); i-- > 0;)
			{
				if (Active[i].Script != id)
					continue;
				DestroyInstanceAt(i);
			}
		}

		void DestroyInstanceAt(std::size_t index)
		{
			ActiveScript& active = Active[index];
			if (ScriptDef* definition = DefinitionGet(active.Script); definition && definition->Valid)
			{
				const std::string name = ScriptNameGet(active.Script);
				CallLifecycle(definition->Definition, "onDestroy", active.Instance, name, 0.0f, false);
			}
			Active.erase(Active.begin() + static_cast<std::ptrdiff_t>(index));
		}

		void DestroyAllInstances()
		{
			for (std::size_t i = Active.size(); i-- > 0;)
				DestroyInstanceAt(i);
		}

		std::string ScriptNameGet(AssetId id) const
		{
			if (const ScriptAsset* script = Assets ? Assets->ScriptTryGet(id) : nullptr)
				return script->Name;
			return "Script #" + std::to_string(id);
		}

		// Loads or recompiles a script definition when its source or file stamp
		// changed. Successful recompiles restart that script's active instances.
		void EnsureDefinition(AssetId id)
		{
			if (!Assets || !Initialized)
				return;
			const ScriptAsset* script = Assets->ScriptTryGet(id);
			if (!script)
			{
				DestroyInstancesForScript(id);
				Definitions.erase(id);
				return;
			}

			const std::filesystem::path path = script->SourcePath;
			std::filesystem::file_time_type stamp{};
			std::uintmax_t size = 0;
			bool hasStamp = false;
			std::string source;
			if (!path.empty())
			{
				std::error_code ec;
				stamp = std::filesystem::last_write_time(path, ec);
				if (!ec)
				{
					size = std::filesystem::file_size(path, ec);
					if (!ec)
						hasStamp = true;
				}
			}

			// Prefer the file on disk (the hot-reload source of truth); fall back to
			// the in-memory editor source for scripts not yet written.
			if (hasStamp && !ReadTextFile(path, source))
				hasStamp = false;
			if (!hasStamp)
				source = script->Source;

			const std::size_t sourceHash = std::hash<std::string>{}(source);
			ScriptDef* existing = DefinitionGet(id);
			if (existing && existing->HasStamp == hasStamp && existing->Stamp == stamp &&
				existing->Size == size && existing->SourceHash == sourceHash)
				return;

			sol::table definitionTable;
			std::string error;
			const std::string scriptName = script->Name;
			const bool compiled = Compile(source, scriptName, definitionTable, error);
			if (!compiled)
			{
				LogError(scriptName, error);
				if (existing && existing->Valid)
				{
					// Keep the last good version running while the file is broken.
					existing->Path = path;
					existing->Stamp = stamp;
					existing->Size = size;
					existing->HasStamp = hasStamp;
					existing->SourceHash = sourceHash;
					return;
				}
				ScriptDef failed;
				failed.Valid = false;
				failed.Path = path;
				failed.Stamp = stamp;
				failed.Size = size;
				failed.HasStamp = hasStamp;
				failed.SourceHash = sourceHash;
				Definitions[id] = std::move(failed);
				return;
			}

			const bool hadInstances = std::any_of(Active.begin(), Active.end(),
				[&](const ActiveScript& entry) { return entry.Script == id; });
			if (hadInstances)
				DestroyInstancesForScript(id);

			ScriptDef definition;
			definition.Definition = definitionTable;
			definition.Valid = true;
			definition.Path = path;
			definition.Stamp = stamp;
			definition.Size = size;
			definition.HasStamp = hasStamp;
			definition.SourceHash = sourceHash;
			Definitions[id] = std::move(definition);
			LastError.clear();
			RUNE_INFO("Lua script '{}' loaded{}", scriptName, hasStamp ? " from " + path.filename().string() : "");
		}

		void RefreshChangedScripts()
		{
			std::vector<AssetId> ids;
			ids.reserve(Definitions.size());
			for (const auto& entry : Definitions)
				ids.push_back(entry.first);
			for (const AssetId id : ids)
				EnsureDefinition(id);
		}

		// ---- Play session ---------------------------------------------------

		void Reconcile()
		{
			if (!Playing || !ScenePtr || !Assets)
				return;
			Registry& registry = ScenePtr->RegistryGet();

			std::vector<std::pair<EntityId, AssetId>> desired;
			registry.EachEntity([&](EntityId entity) {
				const ScriptComponent* scripts = registry.TryGet<ScriptComponent>(entity);
				if (!scripts)
					return;
				for (const AssetId scriptId : scripts->Scripts)
				{
					if (scriptId != INVALID_ASSET_ID && Assets->ScriptTryGet(scriptId))
						desired.emplace_back(entity, scriptId);
				}
			});

			for (const auto& entry : desired)
				EnsureDefinition(entry.second);

			const auto wanted = [&](EntityId entity, AssetId scriptId) {
				return std::any_of(desired.begin(), desired.end(),
					[&](const std::pair<EntityId, AssetId>& entry) { return entry.first == entity && entry.second == scriptId; });
			};
			for (std::size_t i = Active.size(); i-- > 0;)
			{
				if (!wanted(Active[i].Entity, Active[i].Script))
					DestroyInstanceAt(i);
			}
			for (const auto& entry : desired)
			{
				const bool active = std::any_of(Active.begin(), Active.end(),
					[&](const ActiveScript& instance) { return instance.Entity == entry.first && instance.Script == entry.second; });
				if (active)
					continue;
				ScriptDef* definition = DefinitionGet(entry.second);
				if (!definition || !definition->Valid)
					continue;
				ActiveScript instance;
				instance.Entity = entry.first;
				instance.Script = entry.second;
				instance.Instance = State.create_table();
				instance.Instance["entity"] = entry.first;
				instance.Instance["script"] = ScriptNameGet(entry.second);
				Active.push_back(instance);
				CallLifecycle(definition->Definition, "onStart", Active.back().Instance, ScriptNameGet(entry.second), 0.0f, false);
			}
		}
	};

	LuaScriptRuntime::LuaScriptRuntime()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	LuaScriptRuntime::~LuaScriptRuntime()
	{
		Shutdown();
	}

	void LuaScriptRuntime::Initialize(AssetRegistry* assets)
	{
		m_Impl->Assets = assets;
		if (m_Impl->Initialized)
			return;
		m_Impl->State.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table,
			sol::lib::utf8, sol::lib::coroutine, sol::lib::os);
		m_Impl->BindRuneLibrary();
		m_Impl->Initialized = true;
	}

	void LuaScriptRuntime::Shutdown()
	{
		if (!m_Impl || !m_Impl->Initialized)
			return;
		EndPlay();
		m_Impl->Definitions.clear();
		m_Impl->Initialized = false;
	}

	bool LuaScriptRuntime::IsInitialized() const
	{
		return m_Impl && m_Impl->Initialized;
	}

	void LuaScriptRuntime::BeginPlay(Scene& scene)
	{
		if (!m_Impl || !m_Impl->Initialized)
			return;
		EndPlay();
		m_Impl->ScenePtr = &scene;
		m_Impl->Playing = true;
		m_Impl->LastDeltaTime = 0.0f;
		m_Impl->ElapsedTime = 0.0;
		m_Impl->Definitions.clear();
		m_Impl->Reconcile();
	}

	void LuaScriptRuntime::EndPlay()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyAllInstances();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
	}

	void LuaScriptRuntime::Update(Scene& scene, float deltaTime)
	{
		if (!m_Impl || !m_Impl->Playing)
			return;
		m_Impl->ScenePtr = &scene;
		m_Impl->LastDeltaTime = deltaTime;
		m_Impl->ElapsedTime += deltaTime;
		m_Impl->RefreshChangedScripts();
		m_Impl->Reconcile();

		const std::size_t count = m_Impl->Active.size();
		for (std::size_t i = 0; i < count && i < m_Impl->Active.size(); ++i)
		{
			Impl::ActiveScript& active = m_Impl->Active[i];
			Impl::ScriptDef* definition = m_Impl->DefinitionGet(active.Script);
			if (!definition || !definition->Valid)
				continue;
			m_Impl->CallLifecycle(definition->Definition, "onUpdate", active.Instance,
				m_Impl->ScriptNameGet(active.Script), deltaTime, true);
		}
	}

	bool LuaScriptRuntime::IsPlaying() const
	{
		return m_Impl && m_Impl->Playing;
	}

	void LuaScriptRuntime::ReloadAll()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyAllInstances();
		m_Impl->Definitions.clear();
		if (m_Impl->Playing)
			m_Impl->Reconcile();
	}

	std::string LuaScriptRuntime::LastErrorGet() const
	{
		return m_Impl ? m_Impl->LastError : std::string();
	}
}
