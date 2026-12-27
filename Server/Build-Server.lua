project "Server"
   kind "ConsoleApp"
   language "C++"
   cppdialect "C++latest"
   targetdir "Binaries/%{cfg.buildcfg}"
   staticruntime "off"

   files { "Source/**.h", "Source/**.cpp" }

   includedirs
   {
      "Source",
	  -- Include
      "../Core/Source",
      "../Vendor/GameNetworkingSockets/include",
      "../Vendor/glm",
      "../Vendor/glfw/include"
   }

   links
   {
    "Core-Headless"
   }

   defines
   {
    "HEADLESS"
   }

   targetdir ("../Binaries/" .. OutputDir .. "/%{prj.name}")
   objdir ("../Binaries/Intermediates/" .. OutputDir .. "/%{prj.name}")

   filter "system:windows"
       systemversion "latest"
       defines { "PLATFORM_WINDOWS" }
       buildoptions { "/utf-8" }

      postbuildcommands 
	  {
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" "%{cfg.targetdir}" > nul',
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" "%{cfg.targetdir}" > nul',
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" "%{cfg.targetdir}" > nul',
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