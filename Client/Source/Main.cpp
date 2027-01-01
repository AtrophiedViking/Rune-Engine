#include "Application-Client.h"
#include "ClientLayer.h"
#include "GameLayer.h"
#include "LauncherLayer.h"
#include "Assets/ProjectFile.h"
#include "FileSystem.h"
#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

namespace
{
	struct LaunchOptions
	{
		std::filesystem::path ProjectDirectory;
		bool Editor = false;
		std::string OpenRigEntity;
		std::string RigBone;
		std::string AssetPanel;
		std::string AssetLayout;
		int CharacterTab = -1;
		bool PreviewCharacter = false;
		std::string QaScenario;
		std::string QaReportPath;
	};

	std::string LowerCopy(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	int CharacterTabParse(const std::string& value)
	{
		const std::string lower = LowerCopy(value);
		if (lower == "overview") return 0;
		if (lower == "body") return 1;
		if (lower == "move" || lower == "movement") return 2;
		if (lower == "input") return 3;
		if (lower == "anim" || lower == "animation") return 4;
		if (lower == "ik" || lower == "footik") return 5;
		if (lower == "cam" || lower == "camera") return 6;
		if (lower == "debug") return 7;
		try
		{
			const int number = std::stoi(value);
			if (number >= 0 && number <= 7)
				return number;
		}
		catch (...)
		{
		}
		return -1;
	}

	// --project <folder> launches the standalone player; --editor opens the
	// editor directly on that folder (skipping the launcher). --open-asset
	// (alias --open-rig) <name|*> auto-opens the Asset Editor, optionally
	// selecting a character tab and starting Preview Character for
	// deterministic visual/QA runs.
	LaunchOptions ParseLaunchOptions(int argc, char** argv)
	{
		LaunchOptions options;
		for (int i = 1; i < argc; ++i)
		{
			const std::string argument = argv[i] ? argv[i] : "";
			if (argument == "--project" && i + 1 < argc && argv[i + 1])
			{
				options.ProjectDirectory = std::filesystem::path(argv[++i]);
			}
			else if (argument == "--editor" || argument == "-e")
			{
				options.Editor = true;
				if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '-' && options.ProjectDirectory.empty())
					options.ProjectDirectory = std::filesystem::path(argv[++i]);
			}
			else if (argument == "--open-rig" || argument == "--open-asset")
			{
				options.OpenRigEntity = "*";
				if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '-')
					options.OpenRigEntity = argv[++i];
			}
			else if ((argument == "--rig-tab" || argument == "--asset-tab") && i + 1 < argc && argv[i + 1])
			{
				options.CharacterTab = CharacterTabParse(argv[++i]);
				if (options.CharacterTab < 0)
					std::cerr << "Rune Editor: unknown asset tab; use overview, body, move, input, anim, ik, cam or debug.\n";
			}
			else if ((argument == "--rig-bone" || argument == "--asset-bone") && i + 1 < argc && argv[i + 1])
			{
				options.RigBone = argv[++i];
				if (options.OpenRigEntity.empty())
					options.OpenRigEntity = "*";
			}
			else if (argument == "--asset-panel" && i + 1 < argc && argv[i + 1])
			{
				options.AssetPanel = argv[++i];
				if (options.OpenRigEntity.empty())
					options.OpenRigEntity = "*";
			}
			else if (argument == "--asset-layout" && i + 1 < argc && argv[i + 1])
			{
				options.AssetLayout = argv[++i];
				if (options.OpenRigEntity.empty())
					options.OpenRigEntity = "*";
			}
			else if (argument == "--preview-character")
			{
				options.PreviewCharacter = true;
			}
			else if (argument == "--qa-character")
			{
				options.QaScenario = "smoke";
				if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '-')
					options.QaScenario = argv[++i];
			}
			else if (argument == "--qa-report" && i + 1 < argc && argv[i + 1])
			{
				options.QaReportPath = argv[++i];
			}
		}
		if (options.OpenRigEntity.empty() && (options.CharacterTab >= 0 || options.PreviewCharacter))
			options.OpenRigEntity = "*";
		return options;
	}

	std::filesystem::path PlayerProjectDirectoryGet(const LaunchOptions& options)
	{
		if (!options.ProjectDirectory.empty())
			return options.ProjectDirectory;
		const std::filesystem::path executableDirectory(Rune::GetExecutableDirectory());
		if (Rune::ProjectFileExists(executableDirectory))
			return executableDirectory;
		return {};
	}
}

int main(int argc, char** argv) try
{
	const LaunchOptions launch = ParseLaunchOptions(argc, argv);
	if (launch.Editor)
	{
		std::filesystem::path projectDirectory = launch.ProjectDirectory;
		if (projectDirectory.empty())
		{
			const std::filesystem::path executableDirectory(Rune::GetExecutableDirectory());
			if (Rune::ProjectFileExists(executableDirectory))
				projectDirectory = executableDirectory;
		}
		if (projectDirectory.empty())
		{
			std::cerr << "Rune Editor: --editor requires --project <folder> (or a project next to the executable).\n";
			return 1;
		}

		Rune::ProjectFile project;
		std::string error;
		if (!Rune::ProjectFileRead(projectDirectory, project, error))
		{
			std::cerr << "Rune Editor: " << error << '\n';
			return 1;
		}

		Rune::ApplicationConfig config;
		config.Name = "Rune Engine";
		config.windowConfig.Title = "Rune Engine - " +
			(project.Name.empty() ? projectDirectory.filename().string() : project.Name);
		config.windowConfig.Width = 1600;
		config.windowConfig.Height = 900;
		config.windowConfig.Gui.EnableDocking = true;
		config.windowConfig.Gui.LayoutFile = Rune::ProjectLayoutFileGet(projectDirectory).string();

		ClientEditorLaunchOptions editorOptions;
		editorOptions.OpenRigEntity = launch.OpenRigEntity;
		editorOptions.RigBone = launch.RigBone;
		editorOptions.AssetPanel = launch.AssetPanel;
		editorOptions.AssetLayout = launch.AssetLayout;
		editorOptions.CharacterTab = launch.CharacterTab;
		editorOptions.PreviewCharacter = launch.PreviewCharacter;

		Rune::Application app(config);
		auto mainWindow = app.WindowCreate(config.windowConfig);
		mainWindow->PushLayer<ClientLayer>(projectDirectory, editorOptions);
		app.Run();
		return 0;
	}

	const std::filesystem::path projectDirectory = PlayerProjectDirectoryGet(launch);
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

		if (!launch.QaScenario.empty() && config.windowConfig.Width <= 0)
			config.windowConfig.Width = 640;
		if (!launch.QaScenario.empty() && config.windowConfig.Height <= 0)
			config.windowConfig.Height = 360;
		Rune::Application app(config);
		auto mainWindow = app.WindowCreate(config.windowConfig);
		mainWindow->PushLayer<GameLayer>(projectDirectory, launch.QaScenario, launch.QaReportPath);
		app.Run();
		return GameLayerQaFailed() ? 1 : 0;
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
