project "Core"
   kind "SharedLib"
   language "C++"
   cppdialect "C++latest"
   targetdir "Binaries/%{cfg.buildcfg}"
   staticruntime "off"

   files { "Source/**.h", "Source/**.cpp", "Platform/Client/**.h", "Platform/Client/**.cpp", "../Vendor/fastgltf/src/**.cpp", "../Vendor/simdjson/include/**.h", "../Vendor/simdjson/include/**.cpp", "../Vendor/JoltPhysics/Jolt/**.cpp", "../Vendor/glfw/include/**.h", "../Vendor/glfw/src/context.c",
        "../Vendor/glfw/src/init.c", "../Vendor/glfw/src/input.c", "../Vendor/glfw/src/monitor.c", "../Vendor/glfw/src/null_init.c", "../Vendor/glfw/src/null_monitor.c", "../Vendor/glfw/src/null_window.c", "../Vendor/glfw/src/null_joystick.c", 
        "../Vendor/glfw/src/platform.c", "../Vendor/glfw/src/vulkan.c", "../Vendor/glfw/src/window.c",
        "../Vendor/imgui/imgui.cpp", "../Vendor/imgui/imgui_demo.cpp", "../Vendor/imgui/imgui_draw.cpp",
        "../Vendor/imgui/imgui_tables.cpp", "../Vendor/imgui/imgui_widgets.cpp",
        "../Vendor/imgui/backends/imgui_impl_glfw.cpp", "../Vendor/imgui/backends/imgui_impl_vulkan.cpp",
        "../Vendor/ImGuizmo/ImGuizmo.cpp",
        "../Vendor/TextEditor/TextEditor.cpp", "../Vendor/TextEditor/TextEditor.h",
        "../Vendor/lua/*.c", "../Vendor/sol2/include/sol/sol.hpp"}

   includedirs
   {
      "Source",
      "Platform/Client",
	  -- Include
      "../Vendor/GameNetworkingSockets/include",
      "../Vendor",
      "../Vendor/glm",
      "../Vendor/glfw/include",
      "../Vendor/spdlog/include",
      "../Vendor/imgui",
      "../Vendor/imgui/backends",
      "../Vendor/ImGuizmo",
      "../Vendor/TextEditor",
      "../Vendor/VMA/include",
      "../Vendor/fastgltf/include",
      "../Vendor/simdjson/include",
      "../Vendor/JoltPhysics",
      "../Vendor/lua",
      "../Vendor/sol2/include"
   }

   links
   {
   }

   defines
   {
     "FASTGLTF_HEADER_ONLY"
   }

   targetdir ("../Binaries/" .. OutputDir .. "/%{prj.name}")
   objdir ("../Binaries/Intermediates/" .. OutputDir .. "/%{prj.name}")

   filter "system:windows"
       systemversion "latest"
       defines { "PLATFORM_WINDOWS", "_GLFW_WIN32", "_CRT_SECURE_NO_WARNINGS" }
       buildoptions { "/utf-8" }
       includedirs { "$(VULKAN_SDK)/Include" }
       libdirs { "$(VULKAN_SDK)/Lib" }
       links { "vulkan-1" }
       prelinkcommands
       {
          'powershell -NoProfile -ExecutionPolicy Bypass -File "$(SolutionDir)BuildScripts\\Generate-MsvcExports.ps1" -ObjDir "$(IntDir)." -DumpbinDir "$(VCToolsInstallDir)bin\\Hostx64\\x64\\dumpbin.exe" -ItemsLog "$(IntDir)Core.tlog\\Cl.items.tlog" -Output "$(IntDir)Core.exports.def"',
       }
       linkoptions { '/DEF:"$(IntDir)Core.exports.def"' }

      files
      {
         "../Vendor/glfw/src/win32_init.c",
         "../Vendor/glfw/src/win32_joystick.c",
         "../Vendor/glfw/src/win32_module.c",
         "../Vendor/glfw/src/win32_monitor.c",
         "../Vendor/glfw/src/win32_time.c",
         "../Vendor/glfw/src/win32_thread.c",
         "../Vendor/glfw/src/win32_window.c",
         "../Vendor/glfw/src/wgl_context.c",
         "../Vendor/glfw/src/egl_context.c",
         "../Vendor/glfw/src/osmesa_context.c"
      }

      postbuildcommands 
	  {
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" "%{cfg.targetdir}" > nul',
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" "%{cfg.targetdir}" > nul',
	  }

   filter "system:linux"
       defines { "PLATFORM_LINUX", "_GLFW_X11", "_DEFAULT_SOURCE" }
       includedirs { "../Vendor/glfw/src" }
       links { "vulkan" }

      files
      {
         "../Vendor/glfw/src/egl_context.c",
         "../Vendor/glfw/src/osmesa_context.c",
         "../Vendor/glfw/src/x11_init.c",
         "../Vendor/glfw/src/x11_monitor.c",
         "../Vendor/glfw/src/x11_window.c",
         "../Vendor/glfw/src/xkb_unicode.c",
         "../Vendor/glfw/src/glx_context.c",
         "../Vendor/glfw/src/linux_joystick.c",
         "../Vendor/glfw/src/posix_time.c",
         "../Vendor/glfw/src/posix_thread.c",
         "../Vendor/glfw/src/posix_module.c",
         "../Vendor/glfw/src/posix_poll.c"
      }

   filter { "system:windows", "configurations:Debug" }
       postbuildcommands
       {
          'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" "%{cfg.targetdir}" > nul'
       }

   filter { "system:windows", "configurations:Release" }
       postbuildcommands
       {
          'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobuf.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobuf.dll" "%{cfg.targetdir}" > nul'
       }

   filter "configurations:Debug"
       defines { "DEBUG" }
       runtime "Debug"
       symbols "On"

   filter "configurations:Release"
       defines { "RELEASE" }
       runtime "Release"
       optimize "On"
       symbols "On"

   filter "configurations:Dist"
       defines { "DIST" }
       runtime "Release"
       optimize "On"
       symbols "Off"