-- premake5.lua
workspace "Basic-Server"
   architecture "x64"
   configurations { "Debug", "Release", "Dist" }
   startproject "Server"

   -- Workspace-wide build options for MSVC
   filter "system:windows"
   buildoptions { "/EHsc", "/Zc:preprocessor", "/Zc:__cplusplus" }

   filter "system:linux"
      defines { "PLATFORM_LINUX" }
      buildoptions { "-fPIC", "-pthread" }
      links { "pthread", "dl", "m" }
      location "build/gmake2-server"

OutputDir = "%{cfg.system}-%{cfg.architecture}/%{cfg.buildcfg}"
NetworkingBinDir = "vendor/GameNetworkingSockets/bin/%{cfg.system}/%{cfg.buildcfg}"

group "App"
   include "Core/Build-Core-Headless.lua"
   include "Server/Build-Server.lua"
group ""
