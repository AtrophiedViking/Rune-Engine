#include "FileDialog.h"

#if defined(PLATFORM_WINDOWS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shobjidl.h>
#endif

namespace Rune
{
	bool FolderDialogPick(std::filesystem::path& outDirectory)
	{
#if defined(PLATFORM_WINDOWS)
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
#else
		(void)outDirectory;
		return false;
#endif
	}
}
