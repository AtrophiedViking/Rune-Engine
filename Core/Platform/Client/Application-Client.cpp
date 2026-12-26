#include "Application-Client.h"
#include "Renderer/VulkanRenderer.h"
#include "log/log.h"
#include <GLFW/glfw3.h>
#include <iostream>
#include <glm/glm.hpp>
#include <assert.h>
#include <ranges>

namespace Rune
{
	static Application* s_Application = nullptr;
	static int s_GLFWRefCount = 0;


	static void GLFWErrorCallback(int error, const char* description)
	{
		RUNE_ERROR("[GLFW Error Code: {}]: {}", error, description);
	}

	Application::Application(const ApplicationConfig& config)
		: m_Config(config)
	{
		s_Application = this;

		m_Logger = std::make_unique<Rune::Logger>("Rune");

		if (s_GLFWRefCount++ == 0)
		{
			glfwSetErrorCallback(GLFWErrorCallback);
			if (!glfwInit() || !glfwVulkanSupported())
				throw std::runtime_error("GLFW could not initialize Vulkan");
			
			RUNE_DEBUG("GLFW initialized!");
		}

		if (m_Config.windowConfig.Title.empty())
			m_Config.windowConfig.Title = m_Config.Name;

		m_Config.windowConfig.EventCallback = [this](Event& event) { RaiseEvent(event); };
		
		m_Renderer = std::make_unique<Renderer>();

		m_AssetRegistry = std::make_unique<AssetRegistry>();

		// Log some basic info about the app and system
		VkPhysicalDeviceProperties2 deviceProperties{ .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		vkGetPhysicalDeviceProperties2(m_Renderer->PhysicalDeviceGet(), &deviceProperties);

		RUNE_INFO("{} Initialized!\n\t\t      GLFW {}\n\t\t      Vulkan {}.{}\n\t\t      {}",
			m_Config.Name,
			glfwGetVersionString(),
			VK_VERSION_MAJOR(VK_API_VERSION_1_3),
			VK_VERSION_MINOR(VK_API_VERSION_1_3),
			deviceProperties.properties.deviceName);
	}
	Application::~Application()
	{
		
		// Make sure the window is destroyed while GLFW is still initialized
		for (auto& wptr : m_Windows)
		{
			if (wptr)
				wptr->Destroy();
		}
		m_Windows.clear();

		// Mesh buffers belong to the asset manager and must be freed before the renderer allocator
		if (m_AssetRegistry)
			m_AssetRegistry.reset();

		if (m_Renderer)
			m_Renderer.reset();

		if (--s_GLFWRefCount == 0)
		{
			glfwTerminate();
			RUNE_DEBUG("GLFW Terminated!");
		}

		RUNE_INFO("{} Terminated!", m_Config.Name);

		if (m_Logger)
			m_Logger.reset();

		s_Application = nullptr;

	}

	std::shared_ptr<Window> Application::WindowCreate(const WindowConfig& config)
	{
		WindowConfig cfg = config;
		if (cfg.Title.empty())
			cfg.Title = m_Config.Name;
		cfg.EventCallback = [this](Event& event) { RaiseEvent(event); };
		auto window = std::make_shared<Window>(cfg);
		window->Create();
		m_Windows.push_back(window);
		return window;
	}

	void Application::Run()
	{
		m_Running = true;

		float lastTime = TimeGet();

		// Main Application loop
		while (m_Running)
		{
			glfwPollEvents();

			// Process deferred window destruction here (safe point, outside callbacks)
			for (Rune::Window* w : m_WindowCloseQueue)
			{
				if (!w) continue;

				// find the shared_ptr owning this Window*
				auto it = std::find_if(m_Windows.begin(), m_Windows.end(),
					[w](const std::shared_ptr<Window>& sp) { return sp.get() == w; });

				if (it != m_Windows.end())
				{
					// destroy the GLFW handle and remove from our list
					(*it)->Destroy();
					m_Windows.erase(it);
				}
			}
			m_WindowCloseQueue.clear();

			// If no windows remain, stop the app
			if (m_Windows.empty())
			{
				RUNE_DEBUG("No windows left - stopping");
				Stop();
				break;
			}

			float currentTime = TimeGet();
			float timestep = glm::clamp(currentTime - lastTime, 0.001f, 0.1f);
			lastTime = currentTime;

			// Finish async GPU uploads on the main thread before rendering.
			if (m_AssetRegistry)
				m_AssetRegistry->Pump();

			// A layer may open another window and reallocate m_Windows mid-frame.
			const size_t count = m_Windows.size();
			bool allMinimized = true;
			for (size_t i = 0; i < count; ++i)
			{
				Window& win = *m_Windows[i];
				if (!win.IsValid())
					continue;
				win.OnUpdate(timestep);
				win.OnRender();
				win.Update();
				allMinimized &= glfwGetWindowAttrib(win.GetHandle(), GLFW_ICONIFIED) != 0;
			}
			if (allMinimized)
				glfwWaitEventsTimeout(0.05);
		}
		vkDeviceWaitIdle(m_Renderer->LogicalDeviceGet());
	}
	void Application::Stop()
	{
		m_Running = false;
	}
	
	void Application::RaiseEvent(Event& event)
	{
	}
	void Application::WindowRequestClose(Window* window)
	{
		if (!window)
			return;
		if (std::find(m_WindowCloseQueue.begin(), m_WindowCloseQueue.end(), window) == m_WindowCloseQueue.end())
			m_WindowCloseQueue.push_back(window);
	}

	Application& Application::Get()
	{
		assert(s_Application);
		return *s_Application;
	}
	float Application::TimeGet()
	{
		return (float)glfwGetTime();
	}
}