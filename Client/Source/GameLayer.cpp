#include "GameLayer.h"
#include "Application-Client.h"
#include "Event.h"
#include "InputEvents.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "log/log.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>

GameLayer::GameLayer(const std::filesystem::path& projectDirectory)
	: m_ProjectDirectory(projectDirectory)
{
	RUNE_DEBUG("Created Game-Layer for '{}'", projectDirectory.string());
	m_ViewportRenderer = std::make_unique<Rune::ViewportRenderer>(Rune::Application::Get().RendererGet());
	m_PhysicsWorld = std::make_unique<Rune::PhysicsWorld>();
	if (!m_PhysicsWorld->Initialize())
	{
		RUNE_ERROR("Failed to initialize Jolt Physics");
		m_PhysicsWorld.reset();
	}

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	// Shipped projects load assets once at startup; file watching is an editor feature.
	assets.HotReloadEnabledSet(false);
	std::string error;
	if (!Rune::ProjectLoad(m_ProjectDirectory, m_Project, m_Scene, assets, error))
	{
		m_LoadError = error.empty() ? "Failed to load project." : error;
		RUNE_ERROR("Project load failed: {}", m_LoadError);
		return;
	}

	// Clips start from the beginning and loop/play as authored in the scene.
	m_Scene.RegistryGet().EachEntity([&](Rune::EntityId entity) {
		auto* animation = m_Scene.RegistryGet().TryGet<Rune::AnimationComponent>(entity);
		if (animation && animation->Playing)
			animation->Time = 0.0f;
	});
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);

	m_LuaRuntime.Initialize(&assets);
	m_GameplayModule.Load(Rune::GameplayModule::DefaultDllPathGet(m_ProjectDirectory));
	m_LuaRuntime.BeginPlay(m_Scene);
	m_GameplayModule.BeginPlay(m_Scene);

	m_Loaded = true;
	RUNE_INFO("Game started: project '{}'", m_Project.Name);
}

GameLayer::~GameLayer()
{
	if (m_ViewportTexture != VK_NULL_HANDLE)
	{
		ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
		m_ViewportTexture = VK_NULL_HANDLE;
	}
	m_LuaRuntime.EndPlay();
	m_GameplayModule.EndPlay();
	m_GameplayModule.Unload();
	m_LuaRuntime.Shutdown();
	m_PhysicsWorld.reset();
	m_ViewportRenderer.reset();
	RUNE_DEBUG("Destroyed Game-Layer!");
}

void GameLayer::OnEvent(Rune::Event& event)
{
	Rune::EventDispatcher dispatcher(event);
	dispatcher.Dispatch<Rune::KeyPressedEvent>([this](Rune::KeyPressedEvent& e) {
		if (e.GetKeyCode() == GLFW_KEY_ESCAPE && !e.IsRepeat())
		{
			Rune::Application::Get().WindowRequestClose(GetOwner());
			return true;
		}
		return false;
	});
}

void GameLayer::OnUpdate(float ts)
{
	m_Time += ts;
	if (!m_Loaded)
		return;

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	auto& registry = m_Scene.RegistryGet();

	// Advance skeletal animations before stepping physics so bone colliders and
	// constraints evaluate the current pose in the same frame.
	registry.EachEntity([&](Rune::EntityId entity) {
		auto* animation = registry.TryGet<Rune::AnimationComponent>(entity);
		if (!animation || !animation->Playing)
			return;
		const auto* meshComponent = registry.TryGet<Rune::MeshComponent>(entity);
		if (!meshComponent)
			return;
		const Rune::ModelAsset* modelAsset = assets.ModelTryGet(meshComponent->Model);
		if (!modelAsset)
			return;

		const Rune::AssetId clipId = animation->Animation != Rune::INVALID_ASSET_ID
			? animation->Animation
			: modelAsset->primaryAnimationId;
		const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
		if (!clip || clip->duration <= 0.0f)
			return;

		animation->Time += ts * animation->Speed;
		if (animation->Loop)
		{
			animation->Time = std::fmod(animation->Time, clip->duration);
			if (animation->Time < 0.0f)
				animation->Time += clip->duration;
		}
		else
		{
			animation->Time = std::clamp(animation->Time, 0.0f, clip->duration);
		}
	});

	m_LuaRuntime.Update(m_Scene, ts);
	m_GameplayModule.Update(ts);

	if (m_PhysicsWorld)
		m_PhysicsWorld->Step(m_Scene, ts);
}

void GameLayer::OnRenderCommandBuffer(VkCommandBuffer commandBuffer)
{
	if (!m_Loaded || !m_ViewportRenderer || !m_ViewportRenderer->IsValid())
		return;

	const VkExtent2D extent = m_ViewportRenderer->ExtentGet();
	const float aspectRatio = extent.height > 0
		? static_cast<float>(extent.width) / static_cast<float>(extent.height)
		: 16.0f / 9.0f;
	m_ViewportRenderer->Render(commandBuffer, m_Scene,
		Rune::Application::Get().AssetRegistryGet(), m_ViewportRenderer->SceneCameraGet(m_Scene, aspectRatio));
}

void GameLayer::OnImGuiRender()
{
	if (!m_Loaded)
	{
		RenderLoadError();
		return;
	}
	RenderGameView();
}

void GameLayer::RenderGameView()
{
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->WorkPos);
	ImGui::SetNextWindowSize(viewport->WorkSize);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground;
	if (ImGui::Begin("##GameView", nullptr, flags))
	{
		const ImVec2 available = ImGui::GetContentRegionAvail();
		const ImVec2 displayScale = ImGui::GetIO().DisplayFramebufferScale;
		const uint32_t width = static_cast<uint32_t>((std::max)(0.0f, available.x * displayScale.x));
		const uint32_t height = static_cast<uint32_t>((std::max)(0.0f, available.y * displayScale.y));

		const bool resized = m_ViewportRenderer ? m_ViewportRenderer->Resize(width, height) : false;
		if (resized || m_ViewportTexture == VK_NULL_HANDLE)
		{
			if (m_ViewportTexture != VK_NULL_HANDLE)
			{
				ImGui_ImplVulkan_RemoveTexture(m_ViewportTexture);
				m_ViewportTexture = VK_NULL_HANDLE;
			}
			if (m_ViewportRenderer && m_ViewportRenderer->IsValid())
				m_ViewportTexture = ImGui_ImplVulkan_AddTexture(m_ViewportRenderer->ColorViewGet(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}

		if (m_ViewportTexture != VK_NULL_HANDLE && width > 0 && height > 0)
			ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_ViewportTexture)), available);
	}
	ImGui::End();
	ImGui::PopStyleVar(2);
}

void GameLayer::RenderLoadError()
{
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Always);
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
	if (ImGui::Begin("##GameLoadError", nullptr, flags))
	{
		ImGui::TextUnformatted("Failed to load project");
		ImGui::Separator();
		ImGui::TextWrapped("%s", m_LoadError.c_str());
		ImGui::Spacing();
		ImGui::TextDisabled("Press Escape to exit.");
	}
	ImGui::End();
}
