#include "Gui.h"
#include "../Renderer/VulkanRenderer.h"
#include "Window.h"
#include "../Renderer/Core/Swapchain.h"
#include "../Source/log/log.h"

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
    
    m_DockingEnabled = config.EnableDocking;
    
    // Setup style
    ImGui::StyleColorsDark();
    
    // Configure IO
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Note: Docking is enabled by default in ImGui 1.90+
    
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
    ImGui_ImplGlfw_NewFrame();
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
}

// Note: EndFrame is called from Window after all layers have rendered their widgets
void Gui::EndFrame()
{
    ImGui::Render();
}

void Gui::ShowDemoWindow()
{
    ImGui::ShowDemoWindow();
}

void Gui::RenderToCmdBuffer(VkCommandBuffer cmdBuffer)
{
    // Get rendered draw data from ImGui
    ImDrawData* drawData = const_cast<ImDrawData*>(ImGui::GetDrawData());
    
    if (drawData->CmdListsCount == 0) {
        return; // Nothing to render
    }
    
    // Render ImGui widgets to Vulkan command buffer
    ImGui_ImplVulkan_RenderDrawData(drawData, cmdBuffer);
}

void Gui::BackendInit(GLFWwindow* window)
{
    ImGui_ImplGlfw_InitForVulkan(window, false);
    
    RUNE_DEBUG("ImGui GLFW backend initialized");
}

void Gui::RendererBackendInit(ImGui_ImplVulkan_InitInfo& info)
{
    m_DescriptorPool = info.DescriptorPool;
    // Note: PipelineLayout stored in PipelineInfoMain.PipelineCreateFlags or created during init
    
    if (ImGui_ImplVulkan_Init(&info)) {
        RUNE_DEBUG("ImGui Vulkan backend initialized");
    } else {
        RUNE_ERROR("Failed to initialize ImGui Vulkan backend");
    }
}

void Gui::Shutdown()
{
    if (m_Context) {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        
        ImGui::SetCurrentContext(m_Context);
        ImGui::DestroyContext(m_Context);
        m_Context = nullptr;
    }
    
    RUNE_DEBUG("ImGui context destroyed");
}

} // namespace Rune
