#include "window.h"
#include "log/log.h"
#include "Application-Client.h"
#include "Renderer/VulkanRenderer.h"
#include "Renderer/Core/Swapchain.h"
#include "Renderer/Core/PipelineManager.h"
#include "WindowEvents.h"
#include "InputEvents.h"

// ImGui backends
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

#include <ranges>
namespace Rune
{
	Window::Window(const WindowConfig& config)
		: m_Config(config), m_Gui(std::make_unique<Gui>())
	{
		m_Gui->Init({ .EnableDocking = true });
	}
	Window::~Window()
	{
		Destroy();
	}
	void Window::Create()
	{
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_MAXIMIZED, m_Config.Fullscreen);
		glfwWindowHint(GLFW_RESIZABLE, m_Config.Resizable && !m_Config.Fullscreen );

		m_Handle = glfwCreateWindow(m_Config.Width, m_Config.Height,
			m_Config.Title.c_str(), nullptr, nullptr);

		RUNE_ASSERT(m_Handle, "Failed to create GLFW window!");

		glfwSetWindowUserPointer(m_Handle, this);

		if (!glfwVulkanSupported())
		{
			RUNE_ASSERT(glfwVulkanSupported(), "Vulkan not supported!");
		}
		else
		{
			
			glfwSetWindowCloseCallback(m_Handle, [](GLFWwindow* handle)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					WindowClosedEvent event(&window);
					window.RaiseEvent(event);
				});

			glfwSetWindowSizeCallback(m_Handle, [](GLFWwindow* handle, int width, int height)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					WindowResizeEvent event(&window, (uint32_t)width, (uint32_t)height);
					window.RaiseEvent(event);
				});

			glfwSetKeyCallback(m_Handle, [](GLFWwindow* handle, int key, int scancode, int action, int mods)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					switch (action)
					{
					case GLFW_PRESS:
					case GLFW_REPEAT:
					{
						KeyPressedEvent event(key, action == GLFW_REPEAT);
						window.RaiseEvent(event);
						break;
					}
					case GLFW_RELEASE:
					{
						KeyReleasedEvent event(key);
						window.RaiseEvent(event);
						break;
					}
					}
				});

			glfwSetMouseButtonCallback(m_Handle, [](GLFWwindow* handle, int button, int action, int mods)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					switch (action)
					{
					case GLFW_PRESS:
					{
						MouseButtonPressedEvent event(button);
						window.RaiseEvent(event);
						break;
					}
					case GLFW_RELEASE:
					{
						MouseButtonReleasedEvent event(button);
						window.RaiseEvent(event);
						break;
					}
					}
				});

			glfwSetScrollCallback(m_Handle, [](GLFWwindow* handle, double xOffset, double yOffset)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					MouseScrolledEvent event(xOffset, yOffset);
					window.RaiseEvent(event);
				});

			glfwSetCursorPosCallback(m_Handle, [](GLFWwindow* handle, double x, double y)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					MouseMovedEvent event(x, y);
					window.RaiseEvent(event);
				});
		}
		
		RUNE_DEBUG("Created New Window: \"{}\" ({}x{})", m_Config.Title, m_Config.Width, m_Config.Height);

		SurfaceCreate(m_Handle);
		m_Swapchain = std::make_unique<Swapchain>(this);
		
		// Initialize ImGui Vulkan backend after swapchain created
		InitImGuiVulkanBackend();
	}

	void Window::Update()
	{
		if (!m_Swapchain)
			return;

		// Create debug pipeline if not exists (for initial triangle rendering)
		static bool s_PipelineCreated = false;
		if (!s_PipelineCreated) {
			auto& renderer = Rune::Application::Get().RendererGet();
			auto* pipelineManager = renderer.PipelineManagerGet();
			if (pipelineManager && !pipelineManager->HasPipeline(PipelineType::Debug)) {
				pipelineManager->CreatePipeline(PipelineType::Debug, *m_Swapchain->ResourcesGet());
				
				// After pipeline is created, recreate framebuffers with the actual render pass
				auto* pipeline = pipelineManager->GetPipeline(PipelineType::Debug);
				if (pipeline && pipeline->IsValid()) {
					m_Swapchain->RecreateFramebuffersAfterPipeline(pipeline->GetRenderPass());
				}
				
				s_PipelineCreated = true;
				RUNE_DEBUG("Debug pipeline created and framebuffers recreated");
			}
		}

    // Begin ImGui frame for this render pass
        m_Gui->BeginFrame(m_Handle);
        
        // Call layers' OnImGuiRender to build UI widgets
        for (auto& layer : m_LayerStack) {
            layer->OnImGuiRender();
        }
        
        // End ImGui frame (calls ImGui::Render())
        m_Gui->EndFrame();

        // Present the swapchain with rendering
        if (m_Swapchain)
            m_Swapchain->Present();
    }
	void Window::Destroy()
	{
		if (!m_Handle)
			return;

		// Destroy layers first to ensure no layer calls GLFW during shutdown
		m_LayerStack.clear();

		// Then destroy the window handle
		m_Swapchain = nullptr;
		SurfaceDestroy(m_Handle);
		glfwDestroyWindow(m_Handle);
		m_Handle = nullptr;
	}

	void Window::SurfaceCreate(GLFWwindow* m_Handle)
	{
		RUNE_ASSERT (glfwCreateWindowSurface(Application::Get().RendererGet().InstanceGet(), m_Handle, nullptr, &m_Surface) == VK_SUCCESS, "Failed to create window surface!");
		
		if (m_Surface != VK_NULL_HANDLE)
			RUNE_DEBUG("Created New SurfaceKHR!");
	
	}
	void Window::SurfaceDestroy(GLFWwindow* window)
	{
		if (m_Surface != VK_NULL_HANDLE)
		{
			vkDestroySurfaceKHR(Application::Get().RendererGet().InstanceGet(), m_Surface, nullptr);
			m_Surface = VK_NULL_HANDLE;
			RUNE_DEBUG("Destroyed SurfaceKHR!");
		}
	}

	void Window::RaiseEvent(Event& event)
	{
		if (m_Config.EventCallback)
			m_Config.EventCallback(event);
		for (auto& layer : std::views::reverse(m_LayerStack))
		{
			layer->OnEvent(event);
			if (event.Handled)
				break;
		}
	}

	void Window::OnUpdate(float timestep)
	{
		// Begin ImGui frame (process inputs, prepare for widgets)
		m_Gui->BeginFrame(m_Handle);
		
		// Update all layers
		for (const auto& layer : m_LayerStack)
			layer->OnUpdate(timestep);
		
		// Render layer ImGui components
		for (auto& layer : m_LayerStack)
			layer->OnImGuiRender();
	}
	void Window::OnRender()
	{
		for (const auto& layer : m_LayerStack)
			layer->OnRender();
	}
	bool Window::ShouldClose() const
	{
		if (!m_Handle) return true;
		return glfwWindowShouldClose(m_Handle);
	}

	glm::vec2 Window::GetFramebufferSize() const
	{
		if (!m_Handle)
			return { 0.0f, 0.0f };
		int width, height;
		glfwGetFramebufferSize(m_Handle, &width, &height);
		return { static_cast<float>(width), static_cast<float>(height) };
	}
	glm::vec2 Window::GetMousePos() const
	{
		if (!m_Handle)
			return { 0.0f, 0.0f };
		double x, y;
		glfwGetCursorPos(m_Handle, &x, &y);
		return { static_cast<float>(x), static_cast<float>(y) };
	}
	
    Window& Window::Get()
    {
        auto ptr = Application::Get().WindowGet();
        RUNE_ASSERT(ptr, "Window::Get() called but Application has no window");
        return *ptr;
    }

    void Window::InitImGuiVulkanBackend()
    {
        if (!m_Handle || !m_Swapchain)
            return;

        // Initialize GLFW backend first
        m_Gui->BackendInit(m_Handle);

        // Get renderer and pipeline manager for Vulkan handles
        auto& renderer = Rune::Application::Get().RendererGet();
        auto* pipelineManager = renderer.PipelineManagerGet();
        
        if (!pipelineManager) {
            RUNE_ERROR("ImGui: PipelineManager not available");
            return;
        }

        // Create debug pipeline for ImGui to use
        pipelineManager->CreatePipeline(PipelineType::Debug, *m_Swapchain->ResourcesGet());
        
        auto* pipeline = pipelineManager->GetPipeline(PipelineType::Debug);
        if (!pipeline || !pipeline->IsValid()) {
            RUNE_ERROR("ImGui: Failed to create debug pipeline");
            return;
        }

        // Recreate framebuffers with the render pass from the pipeline
        m_Swapchain->RecreateFramebuffersAfterPipeline(pipeline->GetRenderPass());

        // Get queue family index
        uint32_t queueFamilyIndex = renderer.QueueFamilyIndexGet();

        // Setup ImGui Vulkan backend initialization info
        ImGui_ImplVulkan_InitInfo initInfo{};
        initInfo.ApiVersion = VK_API_VERSION_1_3;
        initInfo.Instance = renderer.InstanceGet();
        initInfo.PhysicalDevice = renderer.PhysicalDeviceGet();
        initInfo.Device = renderer.LogicalDeviceGet();
        initInfo.QueueFamily = queueFamilyIndex;
        initInfo.Queue = renderer.GraphicsQueueGet();
        initInfo.MinImageCount = 2;
        initInfo.ImageCount = 3;
        initInfo.DescriptorPoolSize = 100;  // Required: internal descriptor pool size
        
        // Note: RenderPass and subpass info would go in PipelineInfoMain for newer ImGui
        // For now, let the backend create a default pipeline

        // Initialize ImGui Vulkan renderer
        m_Gui->RendererBackendInit(initInfo);

        RUNE_DEBUG("ImGui Vulkan backend initialized successfully");
    }
}
