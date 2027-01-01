#include "GameLayer.h"
#include "Application-Client.h"
#include "Event.h"
#include "InputEvents.h"
#include "Renderer/Core/ViewportRenderer.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "Animation/AnimationSampler.h"
#include "Animation/RigRuntime.h"
#include "Character/CharacterRuntime.h"
#include "Input/InputSystem.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "log/log.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace
{
	bool g_GameLayerQaFailed = false;
}

bool GameLayerQaFailed()
{
	return g_GameLayerQaFailed;
}

GameLayer::GameLayer(const std::filesystem::path& projectDirectory,
	const std::string& qaScenario, const std::string& qaReportPath)
	: m_ProjectDirectory(projectDirectory), m_QaScenario(qaScenario), m_QaReportPath(qaReportPath)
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
		{
			animation->Time = 0.0f;
			animation->PhysicsOverrides.clear();
			animation->ActiveEvents.clear();
			animation->PreviousState.clear();
			animation->PreviousTime = 0.0f;
			animation->TransitionElapsed = 0.0f;
			animation->TransitionDuration = 0.0f;
			if (!animation->States.empty())
				animation->CurrentState = animation->States.front().Name;
		}
	});
	if (m_PhysicsWorld)
		m_PhysicsWorld->Rebuild(m_Scene);

	m_LuaRuntime.Initialize(&assets);
	m_LuaRuntime.SetPhysicsWorld(m_PhysicsWorld.get());
	m_GameplayModule.SetPhysicsWorld(m_PhysicsWorld.get());
	m_GameplayModule.Load(Rune::GameplayModule::DefaultDllPathGet(m_ProjectDirectory));
	m_LuaRuntime.BeginPlay(m_Scene);
	m_GameplayModule.BeginPlay(m_Scene);
	Rune::InputSystemGet().Reset();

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
	if (!m_QaScenario.empty() && !m_QaDone)
	{
		RunCharacterQa();
		m_QaDone = true;
		Rune::Application::Get().Stop();
		return;
	}

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	auto& registry = m_Scene.RegistryGet();

	if (auto* window = GetOwner())
		Rune::InputSystemGet().Update(window->GetHandle(), ts);
	// Advance skeletal animations and socket attachments before stepping physics
	// so bone colliders and constraints evaluate the current pose in this frame.
	AnimationComponentAdvance(m_Scene, assets, ts);
	if (m_PhysicsWorld)
		CharacterControllersUpdate(m_Scene, assets, *m_PhysicsWorld, ts);
	RigSocketAttachmentsUpdate(m_Scene, assets);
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

void GameLayer::RunCharacterQa()
{
	g_GameLayerQaFailed = false;
	std::ostringstream report;
	int passed = 0;
	int failed = 0;
	auto check = [&](const char* name, bool ok, const std::string& detail = std::string()) {
		if (ok)
			++passed;
		else
			++failed;
		report << (ok ? "PASS " : "FAIL ") << name;
		if (!detail.empty())
			report << " - " << detail;
		report << '\n';
		if (ok)
		{
			RUNE_INFO("Character QA PASS: {}{}{}", name, detail.empty() ? "" : " - ", detail);
		}
		else
		{
			RUNE_ERROR("Character QA FAIL: {}{}{}", name, detail.empty() ? "" : " - ", detail);
		}
	};

	auto& assets = Rune::Application::Get().AssetRegistryGet();
	auto& registry = m_Scene.RegistryGet();
	Rune::EntityId characterEntity = Rune::InvalidEntityId;
	registry.EachEntity([&](Rune::EntityId entity) {
		if (characterEntity == Rune::InvalidEntityId &&
			registry.TryGet<Rune::CharacterControllerComponent>(entity))
			characterEntity = entity;
	});
	if (characterEntity == Rune::InvalidEntityId)
	{
		Rune::EntityId riggedMesh = Rune::InvalidEntityId;
		registry.EachEntity([&](Rune::EntityId entity) {
			if (riggedMesh != Rune::InvalidEntityId)
				return;
			const auto* mesh = registry.TryGet<Rune::MeshComponent>(entity);
			const Rune::ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
			if (model && !model->skeletonIds.empty())
				riggedMesh = entity;
		});
		if (riggedMesh != Rune::InvalidEntityId)
		{
			std::string setupReport;
			Rune::CharacterSetupEntity(m_Scene, assets, riggedMesh, setupReport, Rune::CharacterPreset::ThirdPerson);
			if (m_PhysicsWorld)
				m_PhysicsWorld->Rebuild(m_Scene);
			characterEntity = riggedMesh;
		}
	}
	const auto* initialCharacter = registry.TryGet<Rune::CharacterControllerComponent>(characterEntity);
	check("character-found", initialCharacter != nullptr,
		characterEntity == Rune::InvalidEntityId ? "no character or rigged mesh" : "entity id " +
		std::to_string(characterEntity));
	if (!initialCharacter || !m_PhysicsWorld)
	{
		report << "SUMMARY passed=" << passed << " failed=" << failed << '\n';
		if (!m_QaReportPath.empty())
		{
			std::ofstream out(m_QaReportPath, std::ios::binary);
			out << report.str();
		}
		g_GameLayerQaFailed = failed > 0;
		return;
	}
	auto* character = registry.TryGet<Rune::CharacterControllerComponent>(characterEntity);
	const auto* transform = registry.TryGet<Rune::TransformComponent>(characterEntity);
	character->UseInput = false;
	character->CameraRelative = false;
	character->EnableRootMotion = false;
	character->CollisionMask = 0xFFFFFFFFu;
	character->MovementMode = Rune::CharacterMovementMode::Grounded;
	const float dt = 1.0f / 60.0f;
	const auto step = [&](float x, float y, bool jump) {
		Rune::CharacterInputSet(m_Scene, characterEntity, x, y, jump);
		Rune::CharacterControllerUpdateEntity(m_Scene, assets, *m_PhysicsWorld, characterEntity, dt, nullptr);
	};

	for (int i = 0; i < 90; ++i)
		step(0.0f, 0.0f, false);
	check("grounded", character->Grounded, "grounded=" + std::to_string(character->Grounded));
	const glm::vec3 settled = transform ? transform->Position : glm::vec3(0.0f);

	const float startY = transform ? transform->Position.y : settled.y;
	step(0.0f, 0.0f, true);
	float apexY = startY;
	bool landed = false;
	for (int i = 0; i < 150; ++i)
	{
		step(0.0f, 0.0f, false);
		if (transform)
			apexY = (std::max)(apexY, transform->Position.y);
		if (character->Grounded && i > 5)
		{
			landed = true;
			break;
		}
	}
	const float jumpHeight = apexY - startY;
	check("jump-arc", jumpHeight > 0.35f, "apex=" + std::to_string(jumpHeight) +
		" startY=" + std::to_string(startY));
	check("jump-land", landed && character->Grounded, "grounded=" + std::to_string(character->Grounded));

	for (int i = 0; i < 30; ++i)
		step(0.0f, 0.0f, false);
	const glm::vec3 beforeMove = transform ? transform->Position : glm::vec3(0.0f);
	for (int i = 0; i < 45; ++i)
		step(0.0f, 1.0f, false);
	const glm::vec3 afterMove = transform ? transform->Position : glm::vec3(0.0f);
	const float moveDistance = glm::length(glm::vec2(afterMove.x - beforeMove.x, afterMove.z - beforeMove.z));
	check("move-forward", moveDistance > 0.5f, "distance=" + std::to_string(moveDistance));

	// Movement-mode hooks and drop-through timer.
	Rune::CharacterMovementModeSet(m_Scene, characterEntity, Rune::CharacterMovementMode::Fly);
	for (int i = 0; i < 20; ++i)
		step(0.0f, 1.0f, false);
	const bool flyMoved = transform && transform->Position.y > startY - 0.25f;
	check("fly-mode", flyMoved, "y=" + std::to_string(transform ? transform->Position.y : 0.0f));
	Rune::CharacterMovementModeSet(m_Scene, characterEntity, Rune::CharacterMovementMode::Grounded);
	for (int i = 0; i < 90; ++i)
		step(0.0f, 0.0f, false);
	Rune::CharacterDropThroughRequest(m_Scene, characterEntity);
	step(0.0f, 0.0f, false);
	check("drop-through", character->DropThroughTimer > 0.0f,
		"timer=" + std::to_string(character->DropThroughTimer));
	Rune::CharacterCameraShakeAdd(m_Scene, characterEntity, 0.08f, 0.4f);
	Rune::CharacterFollowCamerasUpdate(m_Scene, *m_PhysicsWorld, dt);
	const auto* follow = Rune::CharacterFollowCameraFind(m_Scene, characterEntity);
	check("camera-shake", follow && follow->ShakeTimeRemaining > 0.0f, "follow=" +
		std::to_string(follow != nullptr));
	if (follow)
	{
		Rune::CharacterFollowCameraFind(m_Scene, characterEntity);
	}

	// Physics queries smoke coverage.
	Rune::PhysicsWorld::RaycastHit hit;
	const glm::vec3 origin = (transform ? transform->Position : glm::vec3(0.0f)) + glm::vec3(0.0f, 3.0f, 0.0f);
	const bool rayHit = m_PhysicsWorld->Raycast(origin, glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, hit,
		characterEntity);
	check("raycast", rayHit, "distance=" + std::to_string(hit.Distance));
	Rune::PhysicsWorld::RaycastHit shapeHit;
	const bool sphereHit = m_PhysicsWorld->SphereCast(origin, 0.15f, glm::vec3(0.0f, -1.0f, 0.0f), 10.0f,
		shapeHit, characterEntity);
	check("sphere-cast", sphereHit == rayHit, "hit=" + std::to_string(sphereHit));
	const bool capsuleHit = m_PhysicsWorld->CapsuleCast(origin, 0.2f, 1.0f, glm::vec3(0.0f, -1.0f, 0.0f),
		10.0f, shapeHit, characterEntity);
	check("capsule-cast", capsuleHit == rayHit, "hit=" + std::to_string(capsuleHit));
	std::vector<Rune::EntityId> overlaps;
	const glm::vec3 probe = hit.Hit ? hit.Point + glm::vec3(0.0f, 0.05f, 0.0f) : origin;
	const bool overlap = m_PhysicsWorld->OverlapSphere(probe, 0.2f, overlaps, characterEntity);
	check("overlap-sphere", rayHit ? overlap : true, "count=" + std::to_string(overlaps.size()));

	// Preset library round trip.
	Rune::CharacterPresetConfig preset;
	const bool captured = Rune::CharacterPresetCapture(m_Scene, characterEntity, preset);
	preset.RunSpeed = 6.25f;
	preset.Name = "QaPreset";
	const std::filesystem::path presetPath =
		std::filesystem::temp_directory_path() / "rune_character_preset_qa.rune";
	const bool saved = Rune::CharacterPresetSaveFile(presetPath.string(), preset);
	Rune::CharacterPresetConfig loaded;
	const bool loadOk = Rune::CharacterPresetLoadFile(presetPath.string(), loaded);
	const bool applied = Rune::CharacterPresetApply(m_Scene, characterEntity, loaded);
	check("preset-roundtrip", captured && saved && loadOk && applied &&
		std::abs(loaded.RunSpeed - 6.25f) < 0.001f && character->RunSpeed == loaded.RunSpeed,
		"runSpeed=" + std::to_string(character->RunSpeed));
	std::error_code ec;
	std::filesystem::remove(presetPath, ec);

	// Arbitrary-count foot IK: add a third entry, solve it, and check its runtime state.
	{
		const int beforeFootCount = Rune::CharacterFootIkCount(m_Scene, characterEntity);
		Rune::CharacterFootIkConfig thirdFoot;
		if (beforeFootCount > 0)
			thirdFoot = *Rune::CharacterFootIkConfigGet(m_Scene, characterEntity, 0);
		thirdFoot.Name = "QA Third Foot";
		thirdFoot.Weight = 0.5f;
		thirdFoot.AlignToGround = false;
		thirdFoot.GroundOffset = 0.03f;
		const int thirdIndex = Rune::CharacterFootIkConfigSet(m_Scene, characterEntity,
			beforeFootCount, thirdFoot);
		for (int i = 0; i < 90; ++i)
			step(0.0f, 0.0f, false);
		Rune::CharacterFootIkState thirdState;
		const bool thirdStateOk = Rune::CharacterFootIkStateGet(m_Scene, characterEntity, thirdIndex, thirdState);
		const bool countOk = thirdIndex == beforeFootCount && beforeFootCount >= 2 &&
			Rune::CharacterFootIkCount(m_Scene, characterEntity) == beforeFootCount + 1 &&
			character->FootIkStates.size() == character->FootIkEntries.size() &&
			character->FootIkStates.size() >= 3;
		const bool solvedOk = thirdStateOk && (!character->Grounded ||
			(thirdState.Grounded && thirdState.Applied && std::abs(thirdState.Weight - 0.5f) < 0.001f));
		check("multi-foot-ik", countOk && solvedOk,
			"entries=" + std::to_string(character->FootIkEntries.size()) +
			" states=" + std::to_string(character->FootIkStates.size()) +
			" grounded=" + std::to_string(thirdStateOk && thirdState.Grounded));
	}

	// Scene persistence round trip for appended character/camera/animation fields.
	character->Shape = Rune::CharacterBodyShape::Box;
	character->BoxHalfExtents = glm::vec3(0.41f, 0.93f, 0.42f);
	character->LadderSpeed = 3.75f;
	character->VariableJumpHeight = false;
	character->ActionSlide = "QA_Slide";
	if (!character->FootIkEntries.empty())
		character->FootIkEntries[0].AlignToGround = false;
	Rune::FollowCameraComponent* followMutable = Rune::CharacterFollowCameraFind(m_Scene, characterEntity);
	if (followMutable)
	{
		followMutable->Mode = Rune::FollowCameraMode::Shoulder;
		followMutable->ShoulderOffset = 1.25f;
		followMutable->BaseFov = 66.0f;
		followMutable->CollisionMask = 0x7FFFFFFFu;
	}
	auto* animationMutable = registry.TryGet<Rune::AnimationComponent>(characterEntity);
	if (animationMutable && !animationMutable->States.empty())
	{
		Rune::AnimationState& qaState = animationMutable->States.front();
		Rune::AnimationBlendNode node;
		node.Name = "QA Node";
		node.Clip = qaState.Clip;
		node.X = 0.25f;
		node.Y = 0.75f;
		qaState.BlendNodes.push_back(node);
		if (qaState.Events.empty())
			qaState.Events.push_back(Rune::AnimationStateEvent{ 0.1f, "QAEvent", "QAPayload" });
		else
			qaState.Events.front().Payload = "QAPayload";
	}
	if (auto* rigid = registry.TryGet<Rune::RigidBodyComponent>(characterEntity))
	{
		rigid->SurfaceName = "QASurface";
		rigid->OneWayPlatform = true;
	}
	const std::string sceneText = m_Scene.SaveToString();
	Rune::Scene copy;
	const bool sceneLoaded = copy.LoadFromString(sceneText);
	const auto* copiedCharacter = copy.RegistryGet().TryGet<Rune::CharacterControllerComponent>(characterEntity);
	const auto* copiedFollow = Rune::CharacterFollowCameraFind(copy, characterEntity);
	const auto* copiedAnimation = copy.RegistryGet().TryGet<Rune::AnimationComponent>(characterEntity);
	bool sceneMatch = sceneLoaded && copiedCharacter &&
		copiedCharacter->Shape == Rune::CharacterBodyShape::Box &&
		std::abs(copiedCharacter->BoxHalfExtents.y - 0.93f) < 0.001f &&
		std::abs(copiedCharacter->LadderSpeed - 3.75f) < 0.001f &&
		!copiedCharacter->VariableJumpHeight &&
		copiedCharacter->ActionSlide == "QA_Slide" &&
		!copiedCharacter->FootIkEntries.empty() &&
		!copiedCharacter->FootIkEntries[0].AlignToGround &&
		copiedCharacter->FootIkEntries.size() == character->FootIkEntries.size() &&
		copiedCharacter->FootIkEntries.size() >= 3 &&
		copiedCharacter->FootIkEntries[2].Name == "QA Third Foot" &&
		std::abs(copiedCharacter->FootIkEntries[2].Weight - 0.5f) < 0.001f;
	if (followMutable)
		sceneMatch = sceneMatch && copiedFollow &&
			copiedFollow->Mode == Rune::FollowCameraMode::Shoulder &&
			std::abs(copiedFollow->ShoulderOffset - 1.25f) < 0.001f &&
			std::abs(copiedFollow->BaseFov - 66.0f) < 0.001f &&
			copiedFollow->CollisionMask == 0x7FFFFFFFu;
	if (animationMutable && !animationMutable->States.empty())
		sceneMatch = sceneMatch && copiedAnimation && !copiedAnimation->States.empty() &&
			!copiedAnimation->States.front().BlendNodes.empty() &&
			copiedAnimation->States.front().BlendNodes.front().Name == "QA Node" &&
			!copiedAnimation->States.front().Events.empty() &&
			copiedAnimation->States.front().Events.front().Payload == "QAPayload";
	if (registry.TryGet<Rune::RigidBodyComponent>(characterEntity))
	{
		const auto* copiedRigid = copy.RegistryGet().TryGet<Rune::RigidBodyComponent>(characterEntity);
		sceneMatch = sceneMatch && copiedRigid && copiedRigid->SurfaceName == "QASurface" &&
			copiedRigid->OneWayPlatform;
	}
	check("scene-roundtrip", sceneMatch, "bytes=" + std::to_string(sceneText.size()));

	// Event graph runtime: priority ordering, typed payloads, conditions,
	// transition/state events, manual emit, validation, trace consumption and
	// scene round trip on an isolated bind-pose state machine.
	{
		Rune::Scene eventScene;
		const Rune::EntityId eventEntity = eventScene.CreateEntity("QA_EventGraph");
		Rune::AnimationComponent& ev =
			eventScene.RegistryGet().Emplace<Rune::AnimationComponent>(eventEntity);
		ev.Playing = true;
		Rune::AnimationParameter go;
		go.Name = "Go";
		go.Type = Rune::AnimationParameterType::Float;
		ev.Parameters.push_back(go);
		Rune::AnimationState idle;
		idle.Name = "Idle";
		idle.BindPose = true;
		ev.States.push_back(idle);
		Rune::AnimationState run;
		run.Name = "Run";
		run.BindPose = true;
		ev.States.push_back(run);
		Rune::AnimationTransition transition;
		transition.FromState = "Idle";
		transition.ToState = "Run";
		transition.Parameter = "Go";
		transition.Compare = Rune::AnimationTransitionCompare::Greater;
		transition.Threshold = 0.5f;
		transition.Duration = 0.1f;
		ev.Transitions.push_back(transition);
		const auto addDefinition = [&](const std::string& name, Rune::AnimationEventPayloadType type,
			const std::string& payload, int priority) {
			Rune::AnimationEventDefinition definition;
			definition.Name = name;
			definition.PayloadType = type;
			definition.DefaultPayload = payload;
			definition.Priority = priority;
			ev.EventDefinitions.push_back(definition);
		};
		addDefinition("High", Rune::AnimationEventPayloadType::Float, "1.0", 10);
		addDefinition("Low", Rune::AnimationEventPayloadType::Float, "2.0", 1);
		addDefinition("EnterRun", Rune::AnimationEventPayloadType::Int, "7", 5);
		addDefinition("Conditional", Rune::AnimationEventPayloadType::Float, "4.5", 4);
		addDefinition("TransitionStartEvt", Rune::AnimationEventPayloadType::Bool, "true", 3);
		addDefinition("TransitionEndEvt", Rune::AnimationEventPayloadType::String, "done", 2);
		addDefinition("ManualEvt", Rune::AnimationEventPayloadType::Vector2, "1,2", 8);
		const auto addBinding = [&](Rune::AnimationEventSourceType source, const std::string& state,
			int transitionIndex, const std::string& eventName, bool useCondition = false,
			const std::string& parameter = "", Rune::AnimationTransitionCompare compare =
				Rune::AnimationTransitionCompare::True, float threshold = 0.0f) {
			Rune::AnimationEventBinding binding;
			binding.Source = source;
			binding.SourceState = state;
			binding.TransitionIndex = transitionIndex;
			binding.Event = eventName;
			binding.UseCondition = useCondition;
			binding.ConditionParameter = parameter;
			binding.ConditionCompare = compare;
			binding.ConditionThreshold = threshold;
			ev.EventBindings.push_back(binding);
		};
		addBinding(Rune::AnimationEventSourceType::GraphEnter, "", -1, "High");
		addBinding(Rune::AnimationEventSourceType::StateEnter, "Idle", -1, "Conditional", true, "Go",
			Rune::AnimationTransitionCompare::Greater, 0.5f);
		addBinding(Rune::AnimationEventSourceType::StateEnter, "Run", -1, "EnterRun");
		addBinding(Rune::AnimationEventSourceType::StateExit, "Idle", -1, "Low");
		addBinding(Rune::AnimationEventSourceType::TransitionStart, "", 0, "TransitionStartEvt");
		addBinding(Rune::AnimationEventSourceType::TransitionEnd, "", 0, "TransitionEndEvt");
		const auto drain = [&](std::vector<Rune::AnimationEventRecord>& out) {
			Rune::AnimationEventRecord record;
			while (Rune::AnimationEventConsumeRecord(ev, record))
				out.push_back(record);
		};

		Rune::AnimationComponentAdvance(eventScene, assets, 0.05f);
		std::vector<Rune::AnimationEventRecord> firstFrame;
		drain(firstFrame);
		bool conditionalSkipped = true;
		for (const Rune::AnimationEventRecord& record : firstFrame)
			conditionalSkipped = conditionalSkipped && record.Name != "Conditional";
		const bool graphEnterOk = firstFrame.size() == 1 && firstFrame[0].Name == "High" &&
			firstFrame[0].Payload == "1.0" &&
			firstFrame[0].PayloadType == Rune::AnimationEventPayloadType::Float &&
			firstFrame[0].Priority == 10 &&
			firstFrame[0].Source == Rune::AnimationEventSourceType::GraphEnter;

		Rune::AnimationParameterSet(ev, "Go", 1.0f);
		Rune::AnimationComponentAdvance(eventScene, assets, 0.05f);
		std::vector<Rune::AnimationEventRecord> transitionFrame;
		drain(transitionFrame);
		const bool priorityOk = transitionFrame.size() == 3 &&
			transitionFrame[0].Name == "EnterRun" &&
			transitionFrame[1].Name == "TransitionStartEvt" &&
			transitionFrame[2].Name == "Low" &&
			transitionFrame[0].Payload == "7" &&
			transitionFrame[0].PayloadType == Rune::AnimationEventPayloadType::Int &&
			transitionFrame[0].Priority == 5 &&
			transitionFrame[1].Payload == "true" &&
			transitionFrame[1].PayloadType == Rune::AnimationEventPayloadType::Bool &&
			transitionFrame[2].Payload == "2.0" &&
			transitionFrame[2].PayloadType == Rune::AnimationEventPayloadType::Float;
		bool traceConsumed = false;
		for (const Rune::AnimationEventRecord& record : ev.EventTrace)
		{
			if (record.Name == "High" && record.Consumed)
				traceConsumed = true;
		}
		check("event-priority", graphEnterOk && conditionalSkipped && priorityOk && traceConsumed,
			"first=" + std::to_string(firstFrame.size()) +
			" transition=" + std::to_string(transitionFrame.size()));

		Rune::AnimationComponentAdvance(eventScene, assets, 0.06f);
		std::vector<Rune::AnimationEventRecord> endFrame;
		drain(endFrame);
		const bool transitionEndOk = endFrame.size() == 1 &&
			endFrame[0].Name == "TransitionEndEvt" &&
			endFrame[0].Payload == "done" &&
			endFrame[0].Source == Rune::AnimationEventSourceType::TransitionEnd;
		check("event-transition", transitionEndOk, "endEvents=" + std::to_string(endFrame.size()));

		const bool emitOk = Rune::AnimationEventEmit(ev, "ManualEvt", "");
		Rune::AnimationEventRecord manualRecord;
		const bool manualOk = emitOk && Rune::AnimationEventConsumeRecord(ev, manualRecord) &&
			manualRecord.Name == "ManualEvt" &&
			manualRecord.Payload == "1,2" &&
			manualRecord.PayloadType == Rune::AnimationEventPayloadType::Vector2 &&
			manualRecord.Priority == 8 &&
			manualRecord.Source == Rune::AnimationEventSourceType::Manual;
		check("event-manual", manualOk, "emitted=" + std::to_string(emitOk));

		std::string payloadIssue;
		const bool typedPayloadOk =
			!Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Float, "abc", &payloadIssue) &&
			Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Float, "1.5") &&
			Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Int, "42") &&
			Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Bool, "true") &&
			!Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Bool, "yes") &&
			Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Vector3, "1, 2, 3") &&
			!Rune::AnimationEventPayloadValidate(Rune::AnimationEventPayloadType::Vector2, "1 2 3");
		std::vector<std::string> issues;
		const bool cleanGraph = Rune::AnimationEventGraphValidate(ev, issues) && issues.empty();
		Rune::AnimationEventBinding orphanBinding;
		orphanBinding.Source = Rune::AnimationEventSourceType::StateEnter;
		orphanBinding.Event = "MissingEvt";
		ev.EventBindings.push_back(orphanBinding);
		const bool orphanDetected = !Rune::AnimationEventGraphValidate(ev, issues) && !issues.empty();
		ev.EventBindings.pop_back();
		check("event-validation", typedPayloadOk && cleanGraph && orphanDetected,
			"clean=" + std::to_string(cleanGraph) + " orphan=" + std::to_string(orphanDetected));

		ev.EventGraphPanX = 42.5f;
		ev.EventGraphPanY = -13.25f;
		ev.EventGraphZoom = 1.4f;
		ev.EventDefinitions[0].GraphX = 260.0f;
		ev.EventDefinitions[0].GraphY = 74.0f;
		ev.States[1].Events.push_back(Rune::AnimationStateEvent{ 0.25f, "High", "9.5",
			Rune::AnimationEventPayloadType::Float, 2, true });
		const std::string eventSceneText = eventScene.SaveToString();
		Rune::Scene eventCopy;
		const bool eventSceneLoaded = eventCopy.LoadFromString(eventSceneText);
		const Rune::AnimationComponent* copiedEventAnimation = nullptr;
		eventCopy.RegistryGet().EachEntity([&](Rune::EntityId copiedEntity) {
			if (const auto* copiedAnim = eventCopy.RegistryGet().TryGet<Rune::AnimationComponent>(copiedEntity))
				copiedEventAnimation = copiedAnim;
		});
		bool eventRoundtrip = eventSceneLoaded && copiedEventAnimation &&
			copiedEventAnimation->EventDefinitions.size() == ev.EventDefinitions.size() &&
			copiedEventAnimation->EventBindings.size() == ev.EventBindings.size() &&
			copiedEventAnimation->EventDefinitions[0].Name == "High" &&
			copiedEventAnimation->EventDefinitions[0].PayloadType == Rune::AnimationEventPayloadType::Float &&
			copiedEventAnimation->EventDefinitions[0].Priority == 10 &&
			std::abs(copiedEventAnimation->EventDefinitions[0].GraphX - 260.0f) < 0.001f &&
			std::abs(copiedEventAnimation->EventDefinitions[0].GraphY - 74.0f) < 0.001f &&
			copiedEventAnimation->EventBindings[1].UseCondition &&
			copiedEventAnimation->EventBindings[1].ConditionParameter == "Go" &&
			copiedEventAnimation->EventBindings[1].ConditionCompare ==
				Rune::AnimationTransitionCompare::Greater &&
			std::abs(copiedEventAnimation->EventBindings[1].ConditionThreshold - 0.5f) < 0.001f &&
			std::abs(copiedEventAnimation->EventGraphPanX - 42.5f) < 0.001f &&
			std::abs(copiedEventAnimation->EventGraphPanY + 13.25f) < 0.001f &&
			std::abs(copiedEventAnimation->EventGraphZoom - 1.4f) < 0.001f &&
			copiedEventAnimation->States.size() == 2 &&
			copiedEventAnimation->States[1].Events.size() == 1 &&
			copiedEventAnimation->States[1].Events[0].PayloadType ==
				Rune::AnimationEventPayloadType::Float &&
			copiedEventAnimation->States[1].Events[0].Priority == 2;
		check("event-roundtrip", eventRoundtrip, "bytes=" + std::to_string(eventSceneText.size()));
	}

	// Humanoid validation, cross-skeleton retargeting, generated asset registration
	// and project manifest persistence for the generated clip.
	{
		const auto* qaMesh = registry.TryGet<Rune::MeshComponent>(characterEntity);
		const Rune::AssetId qaModelId = qaMesh ? qaMesh->Model : Rune::INVALID_ASSET_ID;
		const Rune::ModelAsset* qaModel = qaModelId != Rune::INVALID_ASSET_ID
			? assets.ModelTryGet(qaModelId) : nullptr;
		const Rune::AnimationAsset* qaSourceClip = nullptr;
		if (qaModel)
		{
			for (const Rune::AssetId clipId : qaModel->animationIds)
			{
				const Rune::AnimationAsset* clip = assets.AnimationTryGet(clipId);
				if (clip && !clip->channels.empty())
				{
					qaSourceClip = clip;
					break;
				}
			}
		}
		bool retargetOk = false;
		bool retargetPersist = false;
		std::string retargetDetail = "no model/clip";
		if (qaModel && qaSourceClip && !qaModel->skeletonIds.empty())
		{
			const Rune::SkeletonAsset* baseSkeleton = assets.SkeletonTryGet(qaModel->skeletonIds.front());
			if (baseSkeleton)
			{
				Rune::SkeletonAsset sourceSkeleton = *baseSkeleton;
				std::vector<std::string> sourceIssues;
				if (!Rune::SkeletonHumanoidValidate(sourceSkeleton, sourceIssues))
					Rune::SkeletonHumanoidAutoDetect(sourceSkeleton);
				Rune::SkeletonAsset targetSkeleton = sourceSkeleton;
				// Different proportions and slightly altered bind rotation make the
				// test exercise cross-skeleton bind-delta retargeting.
				for (std::size_t jointIndex = 0; jointIndex < targetSkeleton.joints.size(); ++jointIndex)
				{
					Rune::SkeletonJoint& joint = targetSkeleton.joints[jointIndex];
					joint.localBind[3] = glm::vec4(glm::vec3(joint.localBind[3]) * 1.25f, 1.0f);
					if (joint.parent >= 0 && jointIndex % 3 == 0)
					{
						const glm::quat offset = glm::angleAxis(glm::radians(8.0f), glm::vec3(1.0f, 0.0f, 0.0f));
						joint.localBind = glm::mat4_cast(offset) * joint.localBind;
					}
				}
				targetSkeleton.name = "QA_Target";
				std::vector<std::string> issues;
				const bool sourceProfileValid = Rune::SkeletonHumanoidValidate(sourceSkeleton, issues);
				std::string profileIssueText;
				for (const std::string& issue : issues)
					profileIssueText += (profileIssueText.empty() ? "" : "; ") + issue;
				const bool targetProfileValid = Rune::SkeletonHumanoidValidate(targetSkeleton, issues);
				for (const std::string& issue : issues)
					profileIssueText += (profileIssueText.empty() ? "" : "; ") + issue;
				const bool profilesValid = sourceProfileValid && targetProfileValid;
				Rune::AnimationAsset retargeted;
				Rune::AnimationRetargetOptions retargetOptions;
				retargetOptions.SampleRate = 24.0f;
				retargetOptions.RetargetRootTranslation = true;
				retargetOptions.RootTranslationScale = 0.0f;
				Rune::AnimationRetargetResult retargetResult;
				retargetOk = profilesValid &&
					Rune::AnimationRetargetHumanoid(sourceSkeleton, targetSkeleton, *qaSourceClip,
						retargeted, retargetOptions, &retargetResult) &&
					retargeted.generated && !retargeted.channels.empty() &&
					retargetResult.MappedRoles > 0;
				if (retargetOk)
				{
					const int expectedKeys = retargeted.duration > 0.0001f
						? (std::max)(1, static_cast<int>(std::ceil(
							retargeted.duration * retargetOptions.SampleRate))) + 1 : 1;
					for (const Rune::AnimationChannel& channel : retargeted.channels)
					{
						if (static_cast<int>(channel.keyframes.size()) != expectedKeys ||
							channel.keyframes.empty() ||
							std::abs(channel.keyframes.front().time) > 0.0001f ||
							std::abs(channel.keyframes.back().time - retargeted.duration) > 0.0001f)
						{
							retargetOk = false;
							break;
						}
					}
					std::vector<glm::mat4> targetWorlds;
					if (retargetOk)
					{
						Rune::EvaluateSkeletonJointWorldMatrices(targetSkeleton, &retargeted,
							retargeted.duration * 0.5f, nullptr, targetWorlds);
						retargetOk = targetWorlds.size() == targetSkeleton.joints.size();
						for (const glm::mat4& world : targetWorlds)
						{
							for (int column = 0; column < 4 && retargetOk; ++column)
								for (int line = 0; line < 4; ++line)
									retargetOk = retargetOk && std::isfinite(world[column][line]);
						}
					}
					if (retargetOk)
					{
						const Rune::AssetId added = assets.AnimationAdd(qaModelId, retargeted);
						retargetOk = added != Rune::INVALID_ASSET_ID &&
							assets.AnimationTryGet(added) && assets.AnimationTryGet(added)->generated;
					}
					if (retargetOk)
					{
						Rune::ProjectFile manifest;
						manifest.Name = "QARetarget";
						Rune::ProjectRetargetAnimationEntry entry;
						entry.Id = 77;
						entry.Model = 3;
						entry.Animation = retargeted;
						manifest.RetargetAnimations.push_back(entry);
						const std::filesystem::path tempDir =
							std::filesystem::temp_directory_path() / "rune-retarget-qa";
						std::error_code ec;
						std::filesystem::remove_all(tempDir, ec);
						std::filesystem::create_directories(tempDir, ec);
						std::string manifestError;
						const bool writeOk = ProjectFileWrite(tempDir, manifest, manifestError);
						Rune::ProjectFile loadedManifest;
						const bool readOk = writeOk && ProjectFileRead(tempDir, loadedManifest, manifestError);
						retargetPersist = readOk && loadedManifest.RetargetAnimations.size() == 1 &&
							loadedManifest.RetargetAnimations.front().Animation.name == retargeted.name &&
							loadedManifest.RetargetAnimations.front().Animation.channels.size() ==
								retargeted.channels.size() &&
							!loadedManifest.RetargetAnimations.front().Animation.channels.empty() &&
							loadedManifest.RetargetAnimations.front().Animation.channels.front().keyframes.size() ==
								retargeted.channels.front().keyframes.size() &&
							std::abs(loadedManifest.RetargetAnimations.front().Animation.duration -
								retargeted.duration) < 0.0001f;
						std::filesystem::remove_all(tempDir, ec);
					}
					retargetDetail = "roles=" + std::to_string(retargetResult.MappedRoles) +
						" channels=" + std::to_string(retargeted.channels.size()) +
						" keys=" + std::to_string(retargeted.channels.empty() ? 0 :
							retargeted.channels.front().keyframes.size()) +
						" duration=" + std::to_string(retargeted.duration);
				}
				else
				{
					retargetDetail = "profiles=" + std::to_string(profilesValid ? 1 : 0) +
						" issues=" + profileIssueText +
						" missing=" + retargetResult.MissingRoles;
				}
			}
		}
		check("retarget-humanoid", retargetOk, retargetDetail);
		check("retarget-persist", retargetPersist, retargetOk ? "manifest-roundtrip" : "skipped");
	}

	// Default actions/device-profile surface.
	Rune::InputSystemGet().ActionsEnsureDefaults();
	const bool inputDefaults = Rune::InputSystemGet().ActionFind("Slide") &&
		Rune::InputSystemGet().ActionFind("DropThrough") &&
		Rune::InputSystemGet().ActionFind("Interact") &&
		Rune::InputSystemGet().ActionFind("Aim");
	Rune::InputSystemGet().DeviceProfileSet("QA");
	check("input-defaults", inputDefaults, "profile=QA");

	report << "SUMMARY passed=" << passed << " failed=" << failed << '\n';
	if (!m_QaReportPath.empty())
	{
		std::ofstream out(m_QaReportPath, std::ios::binary);
		out << report.str();
	}
	if (!m_QaReportPath.empty())
		RUNE_INFO("Character QA report written: {}", m_QaReportPath);
	g_GameLayerQaFailed = failed > 0;
}
