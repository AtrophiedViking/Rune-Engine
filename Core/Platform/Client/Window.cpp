#include "Window.h"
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
		m_Gui->Init(m_Config.Gui);
	}
	Window::~Window()
	{
		Destroy();
	}
	void Window::Create()
	{
		// ImGui changes global GLFW hints while creating detached viewports.
		glfwDefaultWindowHints();
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_MAXIMIZED, m_Config.Fullscreen);
		glfwWindowHint(GLFW_RESIZABLE, m_Config.Resizable && !m_Config.Fullscreen);

		m_Handle = glfwCreateWindow(m_Config.Width, m_Config.Height,
			m_Config.Title.c_str(), nullptr, nullptr);

		if (!m_Handle)
			throw std::runtime_error("Failed to create GLFW window!");

		glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
		glfwWindowHint(GLFW_MAXIMIZED, GLFW_FALSE);
		glfwSetWindowUserPointer(m_Handle, this);

		if (!glfwVulkanSupported())
		{
			throw std::runtime_error("Vulkan not supported!");
		}
		else
		{
			glfwSetWindowCloseCallback(m_Handle, [](GLFWwindow* handle)
				{
					Window& window = *((Window*)glfwGetWindowUserPointer(handle));

					WindowClosedEvent event(&window);
					window.RaiseEvent(event);
					Application::Get().WindowRequestClose(&window);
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

	void Window::OnUpdate(float timestep)
	{
		if (!m_Gui)
			return;

		// Begin ImGui frame (process inputs, prepare for widgets)
		m_Gui->BeginFrame(m_Handle);

		// Update all layers
		for (const auto& layer : m_LayerStack)
			layer->OnUpdate(timestep);

		// A layer may have opened another window, which can change the current context
		ImGui::SetCurrentContext(m_Gui->ContextGet());

		// Render layer ImGui components
		for (auto& layer : m_LayerStack)
			layer->OnImGuiRender();
	}

	void Window::Update()
	{
		if (!m_Swapchain)
			return;

		if (m_Gui)
		{
			ImGui::SetCurrentContext(m_Gui->ContextGet());
			m_Gui->EndFrame();
		}

		if (m_Swapchain->Prepare())
			m_Swapchain->Present();

		if (m_Gui)
			m_Gui->RenderPlatformWindows();
	}

	void Window::Destroy()
	{
		if (!m_Handle)
			return;

		// Destroy layers first to ensure no layer calls GLFW during shutdown
		m_Swapchain = nullptr;
		if (m_Gui)
			ImGui::SetCurrentContext(m_Gui->ContextGet());
		m_LayerStack.clear();
		m_Gui = nullptr;
		SurfaceDestroy(m_Handle);
		glfwDestroyWindow(m_Handle);
		m_Handle = nullptr;
	}

	void Window::SurfaceCreate(GLFWwindow* handle)
	{
		CheckVulkan(glfwCreateWindowSurface(Application::Get().RendererGet().InstanceGet(), handle, nullptr, &m_Surface), "Failed to create window surface!");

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
		ImGuiContext* previousContext = ImGui::GetCurrentContext();
		bool captured = false;

		if (m_Gui)
		{
			ImGui::SetCurrentContext(m_Gui->ContextGet());
			const ImGuiIO& io = m_Gui->IoGet();
			const EventType type = event.GetEventType();
			if (io.WantCaptureKeyboard && (type == EventType::KeyPressed || type == EventType::KeyReleased))
				captured = true;
			if (io.WantCaptureMouse && (type == EventType::MouseMoved || type == EventType::MouseScrolled ||
				type == EventType::MouseButtonPressed || type == EventType::MouseButtonReleased))
				captured = true;
		}

		if (!captured)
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

		if (m_Gui)
			ImGui::SetCurrentContext(previousContext);
	}

	void Window::OnRender()
	{
		for (const auto& layer : m_LayerStack)
			layer->OnRender();
	}

	void Window::OnRenderScene(VkCommandBuffer commandBuffer)
	{
		for (const auto& layer : m_LayerStack)
			layer->OnRenderCommandBuffer(commandBuffer);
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
		auto& renderer = Application::Get().RendererGet();
		auto* pipelineManager = renderer.PipelineManagerGet();

		if (!pipelineManager) {
			RUNE_ERROR("ImGui: PipelineManager not available");
			return;
		}

		// Create the shared debug and lighting pipelines if they don't exist yet
		if (!pipelineManager->HasPipeline(PipelineType::Debug)) {
			pipelineManager->CreatePipeline(PipelineType::Debug, *m_Swapchain->ResourcesGet());
		}
		if (!pipelineManager->LightingPipelineGet()) {
			pipelineManager->CreateLightingPipeline(*m_Swapchain->ResourcesGet());
		}

		auto* pipeline = pipelineManager->GetPipeline(PipelineType::Debug);
		if (!pipeline || !pipeline->IsValid()) {
			RUNE_ERROR("ImGui: Failed to create debug pipeline");
			return;
		}

		// Recreate framebuffers with the render pass from the pipeline
		m_Swapchain->RecreateFramebuffersAfterPipeline(pipeline->GetRenderPass());

		// Setup ImGui Vulkan backend initialization info
		ImGui_ImplVulkan_InitInfo initInfo{};
		initInfo.ApiVersion = VK_API_VERSION_1_3;
		initInfo.Instance = renderer.InstanceGet();
		initInfo.PhysicalDevice = renderer.PhysicalDeviceGet();
		initInfo.Device = renderer.LogicalDeviceGet();
		initInfo.QueueFamily = renderer.QueueFamilyIndexGet();
		initInfo.Queue = renderer.GraphicsQueueGet();
		initInfo.MinImageCount = 2;
		initInfo.ImageCount = 3;
		initInfo.DescriptorPoolSize = 100;  // Required: internal descriptor pool size
		initInfo.PipelineInfoMain.RenderPass = pipeline->GetRenderPass();
		initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
		initInfo.PipelineInfoForViewports.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
		initInfo.CheckVkResultFn = [](VkResult result) {
			if (result < 0)
				CheckVulkan(result, "ImGui Vulkan backend");
		};

		// Initialize ImGui Vulkan renderer
		m_Gui->RendererBackendInit(initInfo);

		RUNE_DEBUG("ImGui Vulkan backend initialized successfully");
	}
}
