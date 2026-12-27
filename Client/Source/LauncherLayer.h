#pragma once
#include "../Platform/Client/Application-Client.h"
#include "Layer.h"
#include "WindowEvents.h"
#include "InputEvents.h"
#include <cstddef>
#include <filesystem>
#include <string>

class LauncherLayer : public Rune::Layer
{
public:
	LauncherLayer();
	~LauncherLayer();

	void OnEvent(Rune::Event& event) override;
	void OnUpdate(float ts) override;
	void OnImGuiRender() override;

private:
	void OpenEditor(const std::filesystem::path& projectDirectory);
	void BrowseFolder(char* buffer, std::size_t size);
	bool OpenExistingProject();
	bool CreateNewProject();
	void SetError(const std::string& error);
	bool OnMouseMoved(Rune::MouseMovedEvent& event);
	bool OnMouseButtonPressed(Rune::MouseButtonPressedEvent& event);
	bool OnKeyPressed(Rune::KeyPressedEvent& event);

	char m_OpenPath[1024]{};
	char m_NewName[128]{};
	char m_NewLocation[1024]{};
	std::string m_Error;
	bool m_HasError = false;
};
