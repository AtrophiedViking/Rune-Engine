#pragma once
#include "Layer.h"
#include "Assets/ProjectFile.h"
#include "ECS/Resource/Scene.h"
#include "Scripting/GameplayModule.h"
#include "Scripting/LuaScriptRuntime.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vulkan/vulkan.h>

namespace Rune
{
	class ViewportRenderer;
	class PhysicsWorld;
}

// Standalone player layer used by shipped projects: loads project.rune from the
// project folder and renders its main scene full-window with the scene camera,
// skeletal animation and physics running. Press Escape or close the window to quit.
bool GameLayerQaFailed();

class GameLayer : public Rune::Layer
{
public:
	explicit GameLayer(const std::filesystem::path& projectDirectory,
		const std::string& qaScenario = std::string(),
		const std::string& qaReportPath = std::string());
	~GameLayer() override;

	void OnUpdate(float ts) override;
	void OnRenderCommandBuffer(VkCommandBuffer commandBuffer) override;
	void OnImGuiRender() override;
	void OnEvent(Rune::Event& event) override;

private:
	void RenderGameView();
	void RenderLoadError();
	void RunCharacterQa();

	std::filesystem::path m_ProjectDirectory;
	Rune::ProjectFile m_Project;
	Rune::Scene m_Scene;
	std::unique_ptr<Rune::ViewportRenderer> m_ViewportRenderer;
	std::unique_ptr<Rune::PhysicsWorld> m_PhysicsWorld;
	Rune::LuaScriptRuntime m_LuaRuntime;
	Rune::GameplayModule m_GameplayModule;
	VkDescriptorSet m_ViewportTexture = VK_NULL_HANDLE;
	std::string m_LoadError;
	bool m_Loaded = false;
	bool m_QaDone = false;
	float m_Time = 0.0f;
	std::string m_QaScenario;
	std::string m_QaReportPath;
};
