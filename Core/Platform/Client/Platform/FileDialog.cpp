#if defined(__linux__) && !defined(_GNU_SOURCE)
	#define _GNU_SOURCE
#endif

#include "FileDialog.h"
#include "Platform/RunePlatform.h"
#include <array>
#include <cstdio>
#include <string>
#include <system_error>

#if defined(RUNE_PLATFORM_WINDOWS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shobjidl.h>
#elif defined(RUNE_PLATFORM_LINUX)
#include "log/log.h"
#include <cstdlib>
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace Rune
{
#if defined(RUNE_PLATFORM_LINUX)
	namespace
	{
		enum class PickerResult
		{
			Picked,
			Cancelled,
			Unavailable
		};

		struct GtkApi
		{
			void* Library = nullptr;
			int (*InitCheck)(int*, char***) = nullptr;
			void* (*FileChooserNativeNew)(const char*, void*, int, const char*, const char*) = nullptr;
			void (*NativeDialogSetModal)(void*, int) = nullptr;
			int (*NativeDialogRun)(void*) = nullptr;
			char* (*FileChooserGetFilename)(void*) = nullptr;
			void (*ObjectUnref)(void*) = nullptr;
			void (*Free)(void*) = nullptr;
			bool Available = false;
		};

		GtkApi LoadGtkApi()
		{
			GtkApi api;
			api.Library = dlopen("libgtk-3.so.0", RTLD_NOW | RTLD_LOCAL);
			if (!api.Library)
				api.Library = dlopen("libgtk-3.so", RTLD_NOW | RTLD_LOCAL);
			if (!api.Library)
				return api;

			api.InitCheck = reinterpret_cast<decltype(api.InitCheck)>(dlsym(api.Library, "gtk_init_check"));
			api.FileChooserNativeNew = reinterpret_cast<decltype(api.FileChooserNativeNew)>(
				dlsym(api.Library, "gtk_file_chooser_native_new"));
			api.NativeDialogSetModal = reinterpret_cast<decltype(api.NativeDialogSetModal)>(
				dlsym(api.Library, "gtk_native_dialog_set_modal"));
			api.NativeDialogRun = reinterpret_cast<decltype(api.NativeDialogRun)>(
				dlsym(api.Library, "gtk_native_dialog_run"));
			api.FileChooserGetFilename = reinterpret_cast<decltype(api.FileChooserGetFilename)>(
				dlsym(api.Library, "gtk_file_chooser_get_filename"));
			api.ObjectUnref = reinterpret_cast<decltype(api.ObjectUnref)>(
				dlsym(api.Library, "g_object_unref"));
			api.Free = reinterpret_cast<decltype(api.Free)>(dlsym(api.Library, "g_free"));

			api.Available = api.InitCheck && api.FileChooserNativeNew && api.NativeDialogSetModal &&
				api.NativeDialogRun && api.FileChooserGetFilename && api.ObjectUnref && api.Free;
			if (!api.Available)
			{
				dlclose(api.Library);
				api.Library = nullptr;
			}
			return api;
		}

		const GtkApi& GtkGet()
		{
			static const GtkApi api = LoadGtkApi();
			return api;
		}

		// Native GTK 3 dialog loaded at runtime so the engine does not gain a
		// build-time or startup-time dependency on GTK. GtkFileChooserNative uses
		// the XDG desktop portal when one is available.
		PickerResult GtkFolderPick(std::filesystem::path& outDirectory)
		{
			const GtkApi& api = GtkGet();
			if (!api.Available)
				return PickerResult::Unavailable;

			int argc = 1;
			char program[] = "rune";
			char* argvData[] = { program, nullptr };
			char** argv = argvData;
			if (!api.InitCheck(&argc, &argv))
				return PickerResult::Unavailable;

			constexpr int GtkFileChooserActionSelectFolder = 2;
			constexpr int GtkResponseAccept = -3;
			constexpr int GtkResponseDeleteEvent = -4;
			constexpr int GtkResponseCancel = -6;
			void* dialog = api.FileChooserNativeNew("Select Folder", nullptr,
				GtkFileChooserActionSelectFolder, "Select", "Cancel");
			if (!dialog)
				return PickerResult::Unavailable;

			api.NativeDialogSetModal(dialog, 1);
			const int response = api.NativeDialogRun(dialog);
			char* chosen = response == GtkResponseAccept ? api.FileChooserGetFilename(dialog) : nullptr;
			std::filesystem::path picked;
			if (chosen)
			{
				picked = std::filesystem::path(chosen);
				api.Free(chosen);
			}
			api.ObjectUnref(dialog);

			if (response == GtkResponseCancel || response == GtkResponseDeleteEvent)
				return PickerResult::Cancelled;
			if (response != GtkResponseAccept || picked.empty())
				return PickerResult::Unavailable;

			std::error_code ec;
			if (!std::filesystem::is_directory(picked, ec))
				return PickerResult::Cancelled;
			outDirectory = picked;
			return PickerResult::Picked;
		}

		bool ExecutableInPath(const char* name)
		{
			const char* path = std::getenv("PATH");
			if (!path || !*path)
				return false;

			const std::string paths(path);
			std::size_t start = 0;
			for (;;)
			{
				const std::size_t end = paths.find(':', start);
				std::string directory = paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
				if (directory.empty())
					directory = ".";
				const std::filesystem::path candidate = std::filesystem::path(directory) / name;
				std::error_code ec;
				if (std::filesystem::is_regular_file(candidate, ec) && access(candidate.c_str(), X_OK) == 0)
					return true;
				if (end == std::string::npos)
					break;
				start = end + 1;
			}
			return false;
		}

		bool DialogCommandRun(const std::string& command, std::string& output)
		{
			FILE* pipe = popen(command.c_str(), "r");
			if (!pipe)
				return false;
			output.clear();
			std::array<char, 1024> buffer{};
			while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe))
				output += buffer.data();
			return pclose(pipe) == 0;
		}

		std::string DialogPathClean(std::string value)
		{
			while (!value.empty() && (value.back() == '\n' || value.back() == '\r'))
				value.pop_back();
			return value;
		}

		PickerResult ExternalFolderPick(const char* tool, const char* command, std::filesystem::path& outDirectory)
		{
			if (!ExecutableInPath(tool))
				return PickerResult::Unavailable;

			std::string output;
			if (!DialogCommandRun(command, output))
				return PickerResult::Cancelled;

			const std::string path = DialogPathClean(output);
			if (path.empty())
				return PickerResult::Cancelled;

			std::error_code ec;
			if (!std::filesystem::is_directory(path, ec))
				return PickerResult::Cancelled;

			outDirectory = std::filesystem::path(path);
			return PickerResult::Picked;
		}
	}
#endif

	bool FolderDialogPick(std::filesystem::path& outDirectory)
	{
#if defined(RUNE_PLATFORM_WINDOWS)
		const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const bool shouldUninitialize = SUCCEEDED(init);
		IFileOpenDialog* dialog = nullptr;
		bool picked = false;
		if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(&dialog))) && dialog)
		{
			DWORD options = 0;
			if (SUCCEEDED(dialog->GetOptions(&options)))
			{
				dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
			}
			if (SUCCEEDED(dialog->Show(nullptr)))
			{
				IShellItem* item = nullptr;
				if (SUCCEEDED(dialog->GetResult(&item)) && item)
				{
					PWSTR path = nullptr;
					if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
					{
						outDirectory = std::filesystem::path(path);
						CoTaskMemFree(path);
						picked = true;
					}
					item->Release();
				}
			}
			dialog->Release();
		}
		if (shouldUninitialize)
			CoUninitialize();
		return picked;
#elif defined(RUNE_PLATFORM_LINUX)
		// 1. GTK 3 native chooser (portal-backed when available), loaded at runtime.
		// 2. Desktop helper tools as a fallback when GTK 3 is not installed.
		if (const PickerResult result = GtkFolderPick(outDirectory); result != PickerResult::Unavailable)
			return result == PickerResult::Picked;

		struct ExternalTool
		{
			const char* Name;
			const char* Command;
		};
		constexpr ExternalTool tools[] =
		{
			{ "zenity", "zenity --file-selection --directory --title=\"Select Folder\" 2>/dev/null" },
			{ "kdialog", "kdialog --getexistingdirectory \"$HOME\" --title \"Select Folder\" 2>/dev/null" },
			{ "yad", "yad --file --directory --title=\"Select Folder\" 2>/dev/null" },
		};
		for (const ExternalTool& tool : tools)
		{
			const PickerResult result = ExternalFolderPick(tool.Name, tool.Command, outDirectory);
			if (result == PickerResult::Picked)
				return true;
			if (result == PickerResult::Cancelled)
				return false;
		}

		RUNE_WARN("No Linux folder picker backend available (install GTK 3, zenity, kdialog, or yad).");
		return false;
#else
		(void)outDirectory;
		return false;
#endif
	}
}
