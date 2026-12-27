#include "LauncherLayer.h"
#include "Assets/ProjectFile.h"
#include "Platform/FileDialog.h"
#include "Platform/RunePlatform.h"
#include "ClientLayer.h"
#include "log/log.h"
#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <system_error>

namespace
{
	std::string TrimText(const std::string& value)
	{
		std::size_t begin = 0;
		while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])))
			++begin;
		std::size_t end = value.size();
		while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])))
			--end;
		return value.substr(begin, end - begin);
	}
}

LauncherLayer::LauncherLayer()
{
	RUNE_DEBUG("Created New Launcher-Layer!");

	const std::filesystem::path home = Rune::Platform::UserHomeDirectoryGet();
	const std::filesystem::path defaultLocation = home.empty()
		? Rune::Platform::ExecutableDirectoryGet() / "Projects"
		: home / "RuneProjects";
	std::snprintf(m_NewLocation, sizeof(m_NewLocation), "%s", defaultLocation.string().c_str());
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
	dispatcher.Dispatch<Rune::KeyPressedEvent>([this](Rune::KeyPressedEvent& e) { return OnKeyPressed(e); });
}

void LauncherLayer::OnUpdate(float ts)
{
}

void LauncherLayer::SetError(const std::string& error)
{
	m_Error = error;
	m_HasError = true;
}

void LauncherLayer::BrowseFolder(char* buffer, std::size_t size)
{
	std::filesystem::path picked;
	if (Rune::FolderDialogPick(picked) && !picked.empty())
		std::snprintf(buffer, size, "%s", picked.string().c_str());
}

bool LauncherLayer::OpenExistingProject()
{
	const std::string raw = TrimText(m_OpenPath);
	if (raw.empty())
	{
		SetError("Choose an existing project folder first.");
		return false;
	}

	std::error_code ec;
	std::filesystem::path directory = std::filesystem::absolute(std::filesystem::path(raw), ec);
	if (ec)
	{
		SetError("Invalid project folder '" + raw + "': " + ec.message());
		return false;
	}
	directory = std::filesystem::weakly_canonical(directory, ec);
	if (ec)
		directory = directory.lexically_normal();

	if (!Rune::ProjectFileExists(directory))
	{
		SetError("No " + std::string(Rune::ProjectFileName) + " found in '" + directory.string() + "'.");
		return false;
	}

	Rune::ProjectFile project;
	std::string error;
	if (!Rune::ProjectFileRead(directory, project, error))
	{
		SetError(error);
		return false;
	}
	if (!std::filesystem::is_regular_file(directory / project.Scene, ec) || ec)
	{
		SetError("Project scene not found: " + (directory / project.Scene).string());
		return false;
	}
	if (!Rune::ProjectDirectoriesEnsure(directory, error))
	{
		SetError(error);
		return false;
	}

	m_HasError = false;
	m_Error.clear();
	OpenEditor(directory);
	return true;
}

bool LauncherLayer::CreateNewProject()
{
	const std::string name = TrimText(m_NewName);
	const std::string location = TrimText(m_NewLocation);
	std::filesystem::path created;
	std::string error;
	if (!Rune::ProjectCreate(std::filesystem::path(location), name, created, error))
	{
		SetError(error);
		return false;
	}

	m_HasError = false;
	m_Error.clear();
	std::snprintf(m_OpenPath, sizeof(m_OpenPath), "%s", created.string().c_str());
	OpenEditor(created);
	return true;
}

void LauncherLayer::OpenEditor(const std::filesystem::path& projectDirectory)
{
	Rune::ProjectFile project;
	std::string error;
	std::string title = "Rune Engine";
	if (Rune::ProjectFileRead(projectDirectory, project, error) && !project.Name.empty())
		title = project.Name;

	Rune::WindowConfig config;
	config.Title = "Rune Engine - " + title;
	config.Width = 1600;
	config.Height = 900;
	config.Gui.LayoutFile = Rune::ProjectLayoutFileGet(projectDirectory).string();

	auto window = Rune::Application::Get().WindowCreate(config);
	window->PushLayer<ClientLayer>(projectDirectory);
	// One editor window owns the process-wide asset registry; close the launcher
	// after handing the selected project to the editor.
	if (auto owner = GetOwner())
		Rune::Application::Get().WindowRequestClose(owner);
}

void LauncherLayer::OnImGuiRender()
{
	const auto* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(
		{ viewport->WorkPos.x + (viewport->WorkSize.x - 720.0f) * 0.5f,
		  viewport->WorkPos.y + (viewport->WorkSize.y - 460.0f) * 0.5f },
		ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize({ 720.0f, 460.0f }, ImGuiCond_FirstUseEver);
	if (ImGui::Begin("Rune Engine Launcher"))
	{
		ImGui::TextUnformatted("Rune Engine");
		ImGui::TextDisabled("Projects are self-contained folders with their own scenes, assets and layouts.");
		ImGui::Separator();

		ImGui::TextUnformatted("Open Existing Project");
		ImGui::SetNextItemWidth(-110.0f);
		ImGui::InputTextWithHint("##OpenPath", "Path to project folder (contains project.rune)",
			m_OpenPath, sizeof(m_OpenPath));
		ImGui::SameLine();
		if (ImGui::Button("Browse...##OpenBrowse"))
			BrowseFolder(m_OpenPath, sizeof(m_OpenPath));
		if (ImGui::Button("Open Project"))
			OpenExistingProject();

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		ImGui::TextUnformatted("Create New Project");
		ImGui::InputText("Name", m_NewName, sizeof(m_NewName));
		ImGui::SetNextItemWidth(-110.0f);
		ImGui::InputTextWithHint("##NewLocation", "Location for the new project folder",
			m_NewLocation, sizeof(m_NewLocation));
		ImGui::SameLine();
		if (ImGui::Button("Browse...##LocationBrowse"))
			BrowseFolder(m_NewLocation, sizeof(m_NewLocation));

		const std::string location = TrimText(m_NewLocation);
		const std::string name = TrimText(m_NewName);
		if (!location.empty() && !name.empty())
		{
			const std::filesystem::path folder = std::filesystem::path(location) / name;
			ImGui::TextDisabled("Project folder: %s", folder.string().c_str());
		}
		if (ImGui::Button("Create Project"))
			CreateNewProject();

		if (m_HasError && !m_Error.empty())
		{
			ImGui::Spacing();
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_Error.c_str());
		}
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
	if (auto owner = GetOwner())
		Rune::Application::Get().WindowRequestClose(owner);
	return true;
}
