#pragma once

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

#include <string>
#include <filesystem>

namespace Rune {

class Swapchain;
struct GuiConfig {
    std::string FontPath = "";          // .ttf font file path (empty = use default)
    float FontSize = 16.0f;             // Pixel size for fonts
    bool EnableDocking = true;          // Allow floating/dockable windows
    bool DockingAlwaysTabBar = false;   // Always show tab bar on dock nodes
};

class Gui {
public:
    Gui();
    ~Gui();

    // Initialize ImGui context and Vulkan backend
    void Init(const GuiConfig& config = {});
    
    // Call once per frame before layer OnRender()
    void BeginFrame(GLFWwindow* window);
    
    // Render all accumulated ImGui draw data to Vulkan
    void Render(Swapchain& swapchain, VkCommandBuffer cmdBuffer, 
                uint32_t imageIndex, VkPipelineLayout pipelineLayout);
    
    // Shutdown and cleanup
    void Shutdown();

    // Context accessors
    ImGuiContext* ContextGet() { return m_Context; }
    ImGuiIO& IoGet() { return ImGui::GetIO(); }
    
    // Font management
    ImFont* LoadFont(const std::string& path, float size = 16.0f);
    void SetFontAtlas(ImFontAtlas* atlas);

private:
    // Backend state
    ImGuiContext* m_Context = nullptr;
    bool m_DockingEnabled = false;
    
    // Vulkan resources (allocated per-context)
    VkDescriptorPool m_DescriptorPool = VK_NULL_HANDLE;
    VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
    
    // Font management
    ImFont* m_DefaultFont = nullptr;
};

} // namespace Rune
