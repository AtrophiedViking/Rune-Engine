#include "GameplayModule.h"
#include "../Assets/ProjectFile.h"
#include "../ECS/Components.h"
#include "Platform/RunePlatform.h"
#include "log/log.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <system_error>
#include <thread>

#if defined(_WIN32)
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#else
	#include <dlfcn.h>
#endif

namespace Rune
{
	namespace
	{
		std::string ModuleLoadErrorGet()
		{
#if defined(_WIN32)
			return "Win32 error " + std::to_string(GetLastError());
#else
			const char* error = dlerror();
			return error ? error : "unknown";
#endif
		}
	}

	struct GameplayModule::Impl
	{
		struct LoadedModule
		{
			void* Handle = nullptr;
			const RuneGameplayModule* Api = nullptr;
			std::filesystem::path TempPath;
		};

		struct ActiveBehavior
		{
			EntityId Entity = InvalidEntityId;
			std::string Name;
		};

		std::filesystem::path DllPath;
		std::filesystem::file_time_type Stamp{};
		std::uintmax_t Size = 0;
		bool HasStamp = false;
		std::filesystem::file_time_type PendingStamp{};
		std::uintmax_t PendingSize = 0;
		std::chrono::steady_clock::time_point PendingSince{};
		bool HasPending = false;
		LoadedModule Current;
		RuneGameplayHost Host{};
		std::uint32_t TempCounter = 0;

		Scene* ScenePtr = nullptr;
		bool Playing = false;
		double Time = 0.0;
		std::vector<ActiveBehavior> Active;
		std::string LastError;

		// ---- Host callbacks -------------------------------------------------

		static Impl* ImplGet(const RuneGameplayHost* Host)
		{
			return Host ? static_cast<Impl*>(Host->UserData) : nullptr;
		}

		static void LogCallback(int level, const char* message)
		{
			const char* text = message ? message : "";
			if (level >= RUNE_GAMEPLAY_LOG_ERROR)
			{
				RUNE_ERROR("Gameplay: {}", text);
			}
			else if (level == RUNE_GAMEPLAY_LOG_WARN)
			{
				RUNE_WARN("Gameplay: {}", text);
			}
			else
			{
				RUNE_INFO("Gameplay: {}", text);
			}
		}

		// The C ABI callbacks do not carry UserData for transform calls, so route
		// them through a static host pointer set while a module is loaded.
		static RuneGameplayHost* g_CurrentHost;

		static int HostTransformGet(EntityId entity, float outPosition[3], float outRotation[3], float outScale[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			Registry& registry = impl->ScenePtr->RegistryGet();
			const TransformComponent* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return 0;
			if (outPosition)
			{
				outPosition[0] = transform->Position.x;
				outPosition[1] = transform->Position.y;
				outPosition[2] = transform->Position.z;
			}
			if (outRotation)
			{
				outRotation[0] = transform->Rotation.x;
				outRotation[1] = transform->Rotation.y;
				outRotation[2] = transform->Rotation.z;
			}
			if (outScale)
			{
				outScale[0] = transform->Scale.x;
				outScale[1] = transform->Scale.y;
				outScale[2] = transform->Scale.z;
			}
			return 1;
		}

		static int HostTransformSet(EntityId entity, const float inPosition[3], const float inRotation[3], const float inScale[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			Registry& registry = impl->ScenePtr->RegistryGet();
			TransformComponent* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return 0;
			if (inPosition)
				transform->Position = glm::vec3(inPosition[0], inPosition[1], inPosition[2]);
			if (inRotation)
				transform->Rotation = glm::vec3(inRotation[0], inRotation[1], inRotation[2]);
			if (inScale)
				transform->Scale = glm::vec3(inScale[0], inScale[1], inScale[2]);
			return 1;
		}

		static int HostEntityFind(const char* name, EntityId* outEntity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !name || !outEntity)
				return 0;
			const EntityId entity = impl->ScenePtr->FindByName(name);
			*outEntity = entity;
			return entity != InvalidEntityId ? 1 : 0;
		}

		static double HostTimeGet()
		{
			Impl* impl = ImplGet(g_CurrentHost);
			return impl ? impl->Time : 0.0;
		}

		// ---- Module lifecycle ----------------------------------------------

		void HostFill()
		{
			Host = {};
			Host.Size = sizeof(RuneGameplayHost);
			Host.Log = &LogCallback;
			Host.TransformGet = &HostTransformGet;
			Host.TransformSet = &HostTransformSet;
			Host.EntityFind = &HostEntityFind;
			Host.TimeGet = &HostTimeGet;
			Host.UserData = this;
			g_CurrentHost = &Host;
		}

		const RuneGameplayBehavior* FindBehavior(const std::string& name) const
		{
			if (!Current.Api || !Current.Api->BehaviorGet)
				return nullptr;
			const std::uint32_t count = Current.Api->BehaviorCount;
			for (std::uint32_t i = 0; i < count; ++i)
			{
				const RuneGameplayBehavior* behavior = Current.Api->BehaviorGet(i);
				if (behavior && behavior->Name && name == behavior->Name)
					return behavior;
			}
			return nullptr;
		}

		static void DestroyModule(LoadedModule& module)
		{
			if (module.Api && module.Api->Shutdown)
				module.Api->Shutdown();
			if (module.Handle)
			{
#if defined(_WIN32)
				FreeLibrary(static_cast<HMODULE>(module.Handle));
#else
				dlclose(module.Handle);
#endif
			}
			module.Handle = nullptr;
			module.Api = nullptr;
			if (!module.TempPath.empty())
			{
				std::error_code ec;
				std::filesystem::remove(module.TempPath, ec);
				module.TempPath.clear();
			}
		}

		void DestroyActive()
		{
			for (const ActiveBehavior& active : Active)
			{
				if (const RuneGameplayBehavior* behavior = FindBehavior(active.Name))
				{
					if (behavior->OnDestroy)
						behavior->OnDestroy(active.Entity, &Host);
				}
			}
			Active.clear();
		}

		bool CreateLoaded(const std::filesystem::path& source, LoadedModule& out, std::string& error)
		{
			std::error_code ec;
			if (source.empty() || !std::filesystem::is_regular_file(source, ec))
			{
				error = "Gameplay DLL not found: " + source.string();
				return false;
			}

			const std::filesystem::path tempDir = std::filesystem::temp_directory_path(ec);
			const std::filesystem::path baseDir = ec ? source.parent_path() : tempDir;
			const std::uint64_t processId =
#if defined(_WIN32)
				static_cast<std::uint64_t>(GetCurrentProcessId());
#else
				static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this));
#endif

			// A build tool may still be flushing the gameplay module when the timestamp
			// change is noticed; retry briefly so the copy sees the finished file.
			constexpr int maxAttempts = 30;
			for (int attempt = 0; attempt < maxAttempts; ++attempt)
			{
				++TempCounter;
				const std::string fileName = "rune_gameplay_" + std::to_string(TempCounter) + "_" +
					std::to_string(processId) + Platform::SharedLibraryExtensionGet();
				const std::filesystem::path tempPath = baseDir / fileName;

				ec.clear();
				std::filesystem::copy_file(source, tempPath, std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					error = "Failed to copy Gameplay DLL: " + ec.message();
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}

				void* handle = nullptr;
#if defined(_WIN32)
				handle = static_cast<void*>(LoadLibraryW(tempPath.wstring().c_str()));
				if (!handle)
				{
					error = "LoadLibrary failed for " + tempPath.string() + " (" + ModuleLoadErrorGet() + ")";
					std::filesystem::remove(tempPath, ec);
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}
				const RuneGameplayEntryFn entry = reinterpret_cast<RuneGameplayEntryFn>(
					reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), RUNE_GAMEPLAY_ENTRY_NAME)));
#else
				handle = dlopen(tempPath.c_str(), RTLD_NOW | RTLD_LOCAL);
				if (!handle)
				{
					error = "dlopen failed for " + tempPath.string() + " (" + ModuleLoadErrorGet() + ")";
					std::filesystem::remove(tempPath, ec);
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}
				const RuneGameplayEntryFn entry = reinterpret_cast<RuneGameplayEntryFn>(dlsym(handle, RUNE_GAMEPLAY_ENTRY_NAME));
#endif
				if (!entry)
				{
					error = "Gameplay DLL is missing entry point '" RUNE_GAMEPLAY_ENTRY_NAME "'";
#if defined(_WIN32)
					FreeLibrary(static_cast<HMODULE>(handle));
#else
					dlclose(handle);
#endif
					std::filesystem::remove(tempPath, ec);
					return false;
				}

				const RuneGameplayModule* api = entry(RUNE_GAMEPLAY_ABI_VERSION, &Host);
				if (!api || api->AbiVersion != RUNE_GAMEPLAY_ABI_VERSION)
				{
					error = "Gameplay DLL has an incompatible ABI version";
#if defined(_WIN32)
					FreeLibrary(static_cast<HMODULE>(handle));
#else
					dlclose(handle);
#endif
					std::filesystem::remove(tempPath, ec);
					return false;
				}

				out.Handle = handle;
				out.Api = api;
				out.TempPath = tempPath;
				return true;
			}
			return false;
		}

		void Reconcile()
		{
			if (!ScenePtr)
				return;
			Registry& registry = ScenePtr->RegistryGet();

			std::vector<ActiveBehavior> desired;
			registry.EachEntity([&](EntityId entity) {
				const ScriptComponent* scripts = registry.TryGet<ScriptComponent>(entity);
				if (!scripts)
					return;
				for (const std::string& name : scripts->Behaviors)
				{
					if (FindBehavior(name))
						desired.push_back(ActiveBehavior{ entity, name });
				}
			});
			const auto contains = [](const std::vector<ActiveBehavior>& list, EntityId entity, const std::string& name) {
				return std::any_of(list.begin(), list.end(), [&](const ActiveBehavior& entry) {
					return entry.Entity == entity && entry.Name == name;
				});
			};
			const auto indexOf = [](const std::vector<ActiveBehavior>& list, EntityId entity, const std::string& name) -> int {
				for (std::size_t i = 0; i < list.size(); ++i)
				{
					if (list[i].Entity == entity && list[i].Name == name)
						return static_cast<int>(i);
				}
				return -1;
			};

			Active.erase(std::remove_if(Active.begin(), Active.end(), [&](const ActiveBehavior& active) {
				if (contains(desired, active.Entity, active.Name))
					return false;
				if (const RuneGameplayBehavior* behavior = FindBehavior(active.Name))
				{
					if (behavior->OnDestroy)
						behavior->OnDestroy(active.Entity, &Host);
				}
				return true;
			}), Active.end());

			for (const ActiveBehavior& wanted : desired)
			{
				if (contains(Active, wanted.Entity, wanted.Name))
					continue;
				Active.push_back(wanted);
				if (const RuneGameplayBehavior* behavior = FindBehavior(wanted.Name))
				{
					if (behavior->OnStart)
						behavior->OnStart(wanted.Entity, &Host);
				}
			}
			(void)indexOf;
		}

		void StampRead()
		{
			std::error_code ec;
			Stamp = std::filesystem::last_write_time(DllPath, ec);
			if (ec)
				Stamp = {};
			Size = std::filesystem::file_size(DllPath, ec);
			if (ec)
				Size = 0;
			HasStamp = !ec;
		}

		bool LoadOrReload(bool initial)
		{
			if (DllPath.empty())
				return false;
			HasPending = false;
			StampRead();
			LoadedModule next;
			std::string error;
			if (!CreateLoaded(DllPath, next, error))
			{
				LastError = error;
				if (initial)
				{
					RUNE_WARN("Gameplay module not loaded: {}", error);
				}
				else
				{
					RUNE_ERROR("Gameplay hot reload failed: {}", error);
				}
				return false;
			}

			// Tear the previous module down after the new one validated, then swap.
			DestroyActive();
			DestroyModule(Current);
			Current = next;
			if (Current.Api->Initialize)
				Current.Api->Initialize(&Host);
			if (Playing)
				Reconcile();
			LastError.clear();

			std::vector<std::string> names;
			if (Current.Api && Current.Api->BehaviorGet)
			{
				for (std::uint32_t i = 0; i < Current.Api->BehaviorCount; ++i)
				{
					const RuneGameplayBehavior* behavior = Current.Api->BehaviorGet(i);
					if (behavior && behavior->Name)
						names.emplace_back(behavior->Name);
				}
			}
			std::string joined;
			for (const std::string& name : names)
			{
				if (!joined.empty())
					joined += ", ";
				joined += name;
			}
			RUNE_INFO("Gameplay module {}: {} ({} behavior(s): {})",
				initial ? "loaded" : "hot reloaded", DllPath.string(), names.size(), joined);
			return true;
		}
	};

	RuneGameplayHost* GameplayModule::Impl::g_CurrentHost = nullptr;

	GameplayModule::GameplayModule()
		: m_Impl(std::make_unique<Impl>())
	{
		m_Impl->HostFill();
	}

	GameplayModule::~GameplayModule()
	{
		Unload();
	}

	bool GameplayModule::Load(const std::filesystem::path& dllPath)
	{
		if (m_Impl->Current.Api)
			Unload();
		m_Impl->DllPath = dllPath;
		m_Impl->LastError.clear();
		return m_Impl->LoadOrReload(true);
	}

	void GameplayModule::Unload()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyActive();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
		Impl::DestroyModule(m_Impl->Current);
	}

	bool GameplayModule::IsLoaded() const
	{
		return m_Impl && m_Impl->Current.Api != nullptr;
	}

	const std::filesystem::path& GameplayModule::DllPathGet() const
	{
		return m_Impl->DllPath;
	}

	std::string GameplayModule::LastErrorGet() const
	{
		return m_Impl ? m_Impl->LastError : std::string();
	}

	bool GameplayModule::PollHotReload()
	{
		if (!m_Impl || m_Impl->DllPath.empty())
			return false;
		Impl& impl = *m_Impl;
		std::error_code ec;
		const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(impl.DllPath, ec);
		if (ec)
		{
			impl.HasPending = false;
			return false;
		}
		const std::uintmax_t size = std::filesystem::file_size(impl.DllPath, ec);
		if (ec)
		{
			impl.HasPending = false;
			return false;
		}
		if (impl.HasStamp && writeTime == impl.Stamp && size == impl.Size)
		{
			impl.HasPending = false;
			return false;
		}

		// Wait until the build tool stops touching the file so we never load a DLL
		// that is still being written (linkers update the file more than once).
		const auto now = std::chrono::steady_clock::now();
		if (!impl.HasPending || impl.PendingStamp != writeTime || impl.PendingSize != size)
		{
			impl.HasPending = true;
			impl.PendingStamp = writeTime;
			impl.PendingSize = size;
			impl.PendingSince = now;
			return false;
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - impl.PendingSince);
		if (elapsed.count() < 150)
			return false;
		impl.HasPending = false;
		return impl.LoadOrReload(!impl.Current.Api);
	}

	bool GameplayModule::HasBehavior(const std::string& name) const
	{
		return m_Impl && m_Impl->FindBehavior(name) != nullptr;
	}

	std::vector<std::string> GameplayModule::BehaviorNamesGet() const
	{
		std::vector<std::string> names;
		if (!m_Impl || !m_Impl->Current.Api || !m_Impl->Current.Api->BehaviorGet)
			return names;
		const std::uint32_t count = m_Impl->Current.Api->BehaviorCount;
		for (std::uint32_t i = 0; i < count; ++i)
		{
			if (const RuneGameplayBehavior* behavior = m_Impl->Current.Api->BehaviorGet(i))
			{
				if (behavior->Name)
					names.emplace_back(behavior->Name);
			}
		}
		return names;
	}

	void GameplayModule::BeginPlay(Scene& scene)
	{
		if (!m_Impl)
			return;
		EndPlay();
		m_Impl->ScenePtr = &scene;
		m_Impl->Playing = true;
		m_Impl->Time = 0.0;
		m_Impl->Reconcile();
	}

	void GameplayModule::EndPlay()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyActive();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
	}

	void GameplayModule::Update(float deltaTime)
	{
		if (!m_Impl)
			return;
		PollHotReload();
		if (!m_Impl->Playing)
			return;
		m_Impl->Time += deltaTime;
		if (m_Impl->Current.Api && m_Impl->Current.Api->Update)
			m_Impl->Current.Api->Update(deltaTime);
		m_Impl->Reconcile();
		if (!m_Impl->ScenePtr)
			return;
		// Copy because callbacks may attach/detach behaviors indirectly.
		const std::vector<Impl::ActiveBehavior> active = m_Impl->Active;
		for (const Impl::ActiveBehavior& entry : active)
		{
			if (const RuneGameplayBehavior* behavior = m_Impl->FindBehavior(entry.Name))
			{
				if (behavior->OnUpdate)
					behavior->OnUpdate(entry.Entity, deltaTime, &m_Impl->Host);
			}
		}
	}

	bool GameplayModule::IsPlaying() const
	{
		return m_Impl && m_Impl->Playing;
	}

	std::filesystem::path GameplayModule::DefaultDllPathGet(const std::filesystem::path& projectDirectory)
	{
		if (!projectDirectory.empty())
			return ProjectGameplayLibraryPathGet(projectDirectory);
		return Platform::ExecutableDirectoryGet() / Platform::SharedLibraryFileNameGet("Gameplay");
	}
}
