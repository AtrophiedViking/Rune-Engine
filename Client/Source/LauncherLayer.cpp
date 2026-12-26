#include "LauncherLayer.h"
#include "Log/log.h"
#include "imgui.h"
#include "ClientLayer.h"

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

}

void LauncherLayer::OnUpdate(float ts)
{
}

void LauncherLayer::OpenClient()
{
	Rune::WindowConfig config;
	config.Title = "Client";
	config.Width = 960;
	config.Height = 600;
	config.Gui.LayoutFile = "imgui.ini";

	auto window = Rune::Application::Get().WindowCreate(config);
	window->PushLayer<ClientLayer>();
}

void LauncherLayer::OnImGuiRender()
{
	const auto* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos({ viewport->WorkPos.x + 20, viewport->WorkPos.y + 20 }, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize({ 260, 100 }, ImGuiCond_FirstUseEver);
	if (ImGui::Begin("Launcher"))
	{
		ImGui::TextUnformatted("Rune Engine");
		if (ImGui::Button("Open Client"))
			OpenClient();
	}
	ImGui::End();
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
	if (event.GetKeyCode() != GLFW_KEY_ESCAPE || event.IsRepeat())
		return false;
	OpenClient();
	Rune::Application::Get().WindowRequestClose(GetOwner());
	return true;
}
