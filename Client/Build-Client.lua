project "Client"
   kind "ConsoleApp"
   language "C++"
   cppdialect "C++latest"
   targetdir "Binaries/%{cfg.buildcfg}"
   staticruntime "off"

   files { "Source/**.h", "Source/**.cpp", "../Vendor/fastgltf/src/**.cpp", "../Vendor/simdjson/include/**.h", "../Vendor/simdjson/include/**.cpp"}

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
      "../Vendor/VMA/include",
      "../Vendor/fastgltf/include",
      "../Vendor/simdjson/include"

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
	    '{COPY} "../%{NetworkingBinDir}/GameNetworkingSockets.dll" "%{cfg.targetdir}"',
	    '{COPY} "../%{NetworkingBinDir}/libcrypto-3-x64.dll" "%{cfg.targetdir}"',
		'{COPY} "..\\Shaders\\DebugVertex.spv" "%{cfg.targetdir}\\Shaders"',
		'{COPY} "..\\Shaders\\DebugFragment.spv" "%{cfg.targetdir}\\Shaders"',
	  }

   filter { "system:windows", "configurations:Debug" }
       postbuildcommands
       {
          '{COPY} "../%{NetworkingBinDir}/libprotobufd.dll" "%{cfg.targetdir}"'
       }

   filter { "system:windows", "configurations:Release or Dist" }
       postbuildcommands
       {
          '{COPY} "../%{NetworkingBinDir}/libprotobuf.dll" "%{cfg.targetdir}"'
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