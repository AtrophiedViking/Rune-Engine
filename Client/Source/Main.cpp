#include "Application-Client.h"
#include "GameLayer.h"
#include "LauncherLayer.h"
#include "Assets/ProjectFile.h"
#include "FileSystem.h"
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

namespace
{
	// A shipped project ships project.rune next to the executable and starts straight
	// into the game. --project <folder> launches any project folder the same way.
	std::filesystem::path PlayerProjectDirectoryGet(int argc, char** argv)
	{
		for (int i = 1; i < argc; ++i)
		{
			const std::string argument = argv[i] ? argv[i] : "";
			if (argument == "--project" && i + 1 < argc && argv[i + 1])
				return std::filesystem::path(argv[i + 1]);
		}
		const std::filesystem::path executableDirectory(Rune::GetExecutableDirectory());
		if (Rune::ProjectFileExists(executableDirectory))
			return executableDirectory;
		return {};
	}
}

int main(int argc, char** argv) try
{
	const std::filesystem::path projectDirectory = PlayerProjectDirectoryGet(argc, argv);
	if (!projectDirectory.empty())
	{
		Rune::ProjectFile project;
		std::string error;
		if (!Rune::ProjectFileRead(projectDirectory, project, error))
		{
			std::cerr << "Rune Player: " << error << '\n';
			return 1;
		}

		Rune::ApplicationConfig config;
		config.Name = project.Name.empty() ? "Rune Engine Player" : project.Name;
		config.windowConfig.Title = config.Name;
		config.windowConfig.Width = project.Width;
		config.windowConfig.Height = project.Height;
		config.windowConfig.Fullscreen = project.Fullscreen;
		config.windowConfig.Gui.EnableDocking = false;
		config.windowConfig.Gui.LayoutFile = "";

		Rune::Application app(config);
		auto mainWindow = app.WindowCreate(config.windowConfig);
		mainWindow->PushLayer<GameLayer>(projectDirectory);
		app.Run();
		return 0;
	}

	Rune::ApplicationConfig config;
	config.Name = "Rune Engine";
	config.windowConfig.Title = "Rune Engine Launcher";
	config.windowConfig.Width = 820;
	config.windowConfig.Height = 540;
	config.windowConfig.Gui.LayoutFile = "";

	Rune::Application app(config);
	auto mainWindow = app.WindowCreate(config.windowConfig);
	mainWindow->PushLayer<LauncherLayer>();
	app.Run();
	return 0;
}
catch (const std::exception& error)
{
	std::cerr << "Rune Engine: " << error.what() << '\n';
	return 1;
}

#if defined(PLATFORM_WINDOWS) && (defined(RELEASE) || defined(DIST))
#include <Windows.h>
#include <stdlib.h>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
	return main(__argc, __argv);
}
#endif
