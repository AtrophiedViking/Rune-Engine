-- premake5.lua
workspace "Basic-Application"
   architecture "x64"
   configurations { "Debug", "Release", "Dist" }
   startproject "Client"

   -- Workspace-wide build options for MSVC
   filter "system:windows"
      buildoptions { "/EHsc", "/Zc:preprocessor", "/Zc:__cplusplus" }
      toolset "v145"

   -- Linux toolchain settings (GNU Make / clang or gcc)
   filter "system:linux"
      defines { "PLATFORM_LINUX" }
      buildoptions { "-fPIC", "-pthread" }
      links { "pthread", "dl", "m" }
      location "build/gmake2"

OutputDir = "%{cfg.system}-%{cfg.architecture}/%{cfg.buildcfg}"
NetworkingBinDir = "vendor/GameNetworkingSockets/bin/%{cfg.system}/%{cfg.buildcfg}"
VULKAN_SDK = os.getenv("VULKAN_SDK")

group "App"
   include "Core/Build-Core.lua"
   include "Client/Build-Client.lua"
group ""
