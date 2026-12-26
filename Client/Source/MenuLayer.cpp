#include "../Platform/Client/Application-Client.h"
#include "../Platform/Client/Window.h"
#include "MenuLayer.h"
#include "log/log.h"

MenuLayer::MenuLayer()
{
	RUNE_DEBUG("Created New Menu-Layer!");
}

MenuLayer::~MenuLayer()
{
	RUNE_DEBUG("Destroyed Menu-Layer!");
}

void MenuLayer::OnEvent(Rune::Event& event)
{
	Rune::EventDispatcher dispatcher(event);

	dispatcher.Dispatch<Rune::MouseMovedEvent>([this](Rune::MouseMovedEvent& e) { return OnMouseMoved(e); });
	dispatcher.Dispatch<Rune::KeyPressedEvent>([this](Rune::KeyPressedEvent& e) {return OnKeyPressed(e); });

}

void MenuLayer::OnUpdate(float ts)
{
}

void MenuLayer::OnRender()
{

}

void MenuLayer::OnImGuiRender()
{
	ImGui::SetNextWindowSize({ 220, 120 }, ImGuiCond_FirstUseEver);
	if (ImGui::Begin("Menu"))
	{
		if (ImGui::Button("Resume"))
		{
			if (auto owner = GetOwner())
				Rune::Application::Get().WindowRequestClose(owner);
		}
		if (ImGui::Button("Exit"))
			Rune::Application::Get().Stop();
	}
	ImGui::End();
}

bool MenuLayer::OnMouseMoved(Rune::MouseMovedEvent& event)
{
	return false;
}

bool MenuLayer::OnKeyPressed(Rune::KeyPressedEvent& event)
{
	if (event.GetKeyCode() == GLFW_KEY_ESCAPE)
	{
		if (auto owner = GetOwner())
		{
			// Request deferred close for only this window
			Rune::Application::Get().WindowRequestClose(owner);
			return true; // handled
		}
		return true; // handled
	}
	return false;
}
