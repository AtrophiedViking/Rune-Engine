project "Client"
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
      "../Core/Platform/Client",
      "../vendor/GameNetworkingSockets/include",
      "../vendor/glm",
      "$(VULKAN_SDK)/Include",
      "../vendor/glfw/include",
      "../Vendor/spdlog/include",
      "../Vendor/imgui",
      "../Vendor/imgui/backends",
      "../Vendor/ImGuizmo",
      "../Vendor/VMA/include",
   }
   
   libdirs
   {
      "$(VULKAN_SDK)/Lib"
   }

   links
   {
    "Core",
    "vulkan-1",
   }
    
   defines
   {
     "FASTGLTF_HEADER_ONLY",
     "GLFW_INCLUDE_NONE"
   }

   targetdir ("../Binaries/" .. OutputDir .. "/%{prj.name}")
   objdir ("../Binaries/Intermediates/" .. OutputDir .. "/%{prj.name}")

   filter "system:windows"
       systemversion "latest"
       defines { "PLATFORM_WINDOWS", "_GLFW_WIN32", "_CRT_SECURE_NO_WARNINGS" }
       buildoptions { "/utf-8" }

      postbuildcommands 
	  {
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\GameNetworkingSockets.dll" "%{cfg.targetdir}" > nul',
	    'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libcrypto-3-x64.dll" "%{cfg.targetdir}" > nul',
		'{MKDIR} "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\DebugVertex.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\DebugFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\ColliderVertex.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\ColliderFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshVertex.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshUnlitFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshLambertFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshBlinnPhongFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshPBRFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshFullBSDFFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\ShadowFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\SkyVertex.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\SkyFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\SsaoFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\GiFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\GiCompositeFragment.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshUnlitFragmentTransparent.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshLambertFragmentTransparent.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshBlinnPhongFragmentTransparent.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshPBRFragmentTransparent.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\MeshFullBSDFFragmentTransparent.spv" "%{cfg.targetdir}\\Shaders"',
	  }

   filter { "system:windows", "configurations:Release or Dist" }
       kind "WindowedApp"

   filter { "system:windows", "configurations:Debug" }
       postbuildcommands
       {
          'if exist "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" copy /Y "..\\vendor\\GameNetworkingSockets\\bin\\%{cfg.system}\\%{cfg.buildcfg}\\libprotobufd.dll" "%{cfg.targetdir}" > nul'
       }

   filter { "system:windows", "configurations:Release or Dist" }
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