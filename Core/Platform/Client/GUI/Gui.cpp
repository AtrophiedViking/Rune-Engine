#include "Gui.h"
#include "VulkanRenderer.h"
#include "Window.h"
#include "Swapchain.h"
#include "Log/log.h"

namespace Rune {

// Forward declarations from imgui_impl_vulkan.h
static void AddFontToAtlas(ImFontAtlas& atlas, const std::string& path, float size);

Gui::Gui()
{
    
}

Gui::~Gui()
{
    Shutdown();
}

void Gui::Init(const GuiConfig& config)
{
    // Create ImGui context
    m_Context = ImGui::CreateContext();
    
    // Enable docking if requested
    if (config.EnableDocking) {
        m_DockingEnabled = true;
        ImGui::DockSpaceEnableDocking(ImGui::GetIO().MainWindowViewportId);
    }
    
    // Setup style
    ImGui::StyleColorsDark();
    
    // Configure IO
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (m_DockingEnabled) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        if (config.DockingAlwaysTabBar) {
            io.ConfigFlags |= ImGuiConfigFlags_DockingAlwaysTabBar;
        }
    }
    
    // Load custom font or use default
    if (!config.FontPath.empty()) {
        m_DefaultFont = LoadFont(config.FontPath, config.FontSize);
        io.FontDefault = m_DefaultFont;
    }
    
    RUNE_DEBUG("ImGui context created, docking={}, custom_font={}", 
               m_DockingEnabled ? "yes" : "no",
               config.FontPath.empty() ? "no" : "yes");
}

ImFont* Gui::LoadFont(const std::string& path, float size)
{
    ImGuiIO& io = ImGui::GetIO();
    
    // Load font from file
    ImFontConfig fontConfig;
    fontConfig.SizePixels = size;
    
    ImFont* font = io.Fonts->AddFontFromFileTTF(path.c_str(), size, &fontConfig);
    
    if (!font) {
        RUNE_ERROR("Failed to load font: {}", path);
        return nullptr;
    }
    
    RUNE_DEBUG("Loaded font: {} at {}px", path, size);
    return font;
}

void Gui::SetFontAtlas(ImFontAtlas* atlas)
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts = atlas;
}

void Gui::BeginFrame(GLFWwindow* window)
{
    // Update platform inputs
    ImGui_ImplGlfw_NewFrame(window);
    
    // Begin new frame (widgets will be added by layers in OnImGuiRender)
    ImGui::NewFrame();
}

// Note: EndFrame is called from Window after all layers have rendered their widgets
void Gui::EndFrame()
{
    // Build draw data from all ImGui widgets
    ImGui::Render();
    
    TODO("Integrate with Vulkan command buffer submission in Window::Update");
}

void Gui::Render(Swapchain& swapchain, VkCommandBuffer cmdBuffer, 
                 uint32_t imageIndex, VkPipelineLayout pipelineLayout)
{
    // Setup ImGui rendering parameters for Vulkan
    const VkRenderPass renderPass = swapchain.RenderPassGet();
    
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmdBuffer);
}

void Gui::Shutdown()
{
    if (m_Context) {
        ImGui::SetCurrentContext(m_Context);
        ImGui::DestroyContext(m_Context);
        m_Context = nullptr;
    }
    
    RUNE_DEBUG("ImGui context destroyed");
}

} // namespace Rune
