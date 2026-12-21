#include "LauncherLayer.h"
#include "Log/log.h"
#include "imgui.h"
#include "ClientLayer.h"
#include "Assets/AssetManager.h"
LauncherLayer::LauncherLayer()
{
	RUNE_DEBUG("Created New Launcher-Layer!");
	
}

LauncherLayer::~LauncherLayer()
{
	RUNE_DEBUG("Destroyed Launcher-Layer!");
}

void LauncherLayer::OnEvent(Rune::Event& event)
{
	Rune::EventDispatcher dispatcher(event);
	dispatcher.Dispatch<Rune::MouseMovedEvent>([this](Rune::MouseMovedEvent& e) { return OnMouseMoved(e); });
	dispatcher.Dispatch<Rune::MouseButtonPressedEvent>([this](Rune::MouseButtonPressedEvent& e) { return OnMouseButtonPressed(e); });
	dispatcher.Dispatch<Rune::KeyPressedEvent>([this](Rune::KeyPressedEvent& e) {return OnKeyPressed(e); });
	dispatcher.Dispatch<Rune::WindowClosedEvent>([this](Rune::WindowClosedEvent& e) { return OnWindowClosed(e); });
}

void LauncherLayer::OnUpdate(float ts)
{
}

void LauncherLayer::OnImGuiRender()
{
    // Test ImGui widget - a simple button in the launcher window
    static bool testOpen = false;
    
    if (ImGui::Button("Test ImGui Button")) {
        testOpen = !testOpen;
        RUNE_DEBUG("ImGui button clicked! testOpen={}", testOpen);
    }
    
    // Show a status message
    ImGui::Text("ImGui is working!");
    ImGui::Text("Application running...");
    ImGui::Separator();
    
    // Optional: collapsible test panel
    if (ImGui::CollapsingHeader("Test Panel")) {
        ImGui::Text("This confirms ImGui rendering pipeline is active.");
        ImGui::SliderFloat("Test Float", &testOpen, 0.0f, 1.0f);
    }
}


bool LauncherLayer::OnMouseMoved(Rune::MouseMovedEvent& event)
{
	return false;
}

bool LauncherLayer::OnMouseButtonPressed(Rune::MouseButtonPressedEvent& event)
{
	return false;
}

bool LauncherLayer::OnKeyPressed(Rune::KeyPressedEvent& event)
{
	if (event.GetKeyCode() == GLFW_KEY_ESCAPE)
	{
		auto window = Rune::Application::Get().WindowCreate({ "Client", 400, 600, false, false });

		window->PushLayer<ClientLayer>();

		if (auto owner = GetOwner())
		{
			// Request deferred close for only this window
			Rune::Application::Get().WindowRequestClose(owner);
			return true; // handled
		}
		//TransitionTo<MenuLayer>();
		return true; // handled
	}
	return false;
}

bool LauncherLayer::OnWindowClosed(Rune::WindowClosedEvent& event)
	{
		if (event.WindowGet())
		{
			auto primary = Rune::Application::Get().WindowGet();

			if (primary && event.WindowGet() == primary.get())
			{
				Rune::Application::Get().WindowRequestClose(event.WindowGet());
				// Only stop if no other windows exist
				if (Rune::Application::Get().WindowCount() <= 1)
					Rune::Application::Get().Stop();
			}
			else
			{
			Rune::Application::Get().WindowRequestClose(event.WindowGet());
		}
	}
	else
	{
		Rune::Application::Get().Stop();
	}
	return false;
}

