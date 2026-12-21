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

    void Init(const GuiConfig& config = {});
    
    // Initialize GLFW backend (call after window created)
    void BackendInit(GLFWwindow* window);
    
    // Initialize Vulkan renderer backend (requires pipeline manager access)
    void RendererBackendInit(ImGui_ImplVulkan_InitInfo& info);
    
    // Call once per frame before layer OnUpdate()
    void BeginFrame(GLFWwindow* window);
    
    // Call once per frame after all layers have rendered ImGui widgets
    // Note: Currently stub - full Vulkan integration requires PipelineManager access
    void EndFrame();
    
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
