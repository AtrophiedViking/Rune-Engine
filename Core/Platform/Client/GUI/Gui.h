#pragma once

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

#include <string>
#include <filesystem>

namespace Rune {

// Editor appearance is split into two independent axes:
// - color palettes (ImGuiCol_* entries only)
// - style presets (padding, spacing, rounding and borders only)
enum class GuiColorPalette
{
    Dark = 0,
    Midnight,
    Modern,
    Light,
    Classic,
    HighContrast,
    Custom,
    Count,
};

enum class GuiStylePreset
{
    Default = 0,
    Rounded,
    Spacious,
    Bordered,
    Count,
};

const char* GuiColorPaletteName(GuiColorPalette palette);
const char* GuiStylePresetName(GuiStylePreset style);
void GuiColorPaletteApply(GuiColorPalette palette);
void GuiStylePresetApply(GuiStylePreset style);
void GuiThemeApply(GuiColorPalette palette, GuiStylePreset style);

class Swapchain;
struct GuiConfig {
    std::string FontPath = "";          // .ttf font file path (empty = use default)
    float FontSize = 16.0f;             // Pixel size for fonts
    bool EnableDocking = true;          // Allow floating/dockable windows
    bool DockingAlwaysTabBar = false;   // Always show tab bar on dock nodes
    std::string LayoutFile = "";        // Optional .ini path for saved layouts
};

class Gui {
public:
    static constexpr ImGuiID MainDockSpaceId = 0x52554E45;

    Gui();
    ~Gui();

    void Init(const GuiConfig& config = {});
    void BackendInit(GLFWwindow* window);
    void RendererBackendInit(ImGui_ImplVulkan_InitInfo& info);

    // Begin/End ImGui frame processing
    void BeginFrame(GLFWwindow* window);
    void EndFrame();  // Calls ImGui::Render()

    // Render ImGui widgets to Vulkan command buffer
    void RenderToCmdBuffer(VkCommandBuffer cmdBuffer);

    // Update and render detached ImGui viewports
    void RenderPlatformWindows();

    // Shutdown and cleanup
    void Shutdown();

    // Context accessors
    ImGuiContext* ContextGet() { return m_Context; }
    ImGuiIO& IoGet() { return ImGui::GetIO(); }
    const std::string& LayoutFileGet() const { return m_LayoutFile; }
    // Switches the ImGui ini/theme files for a newly opened project.
    void LayoutFileSet(const std::string& path);

    // Font management
    ImFont* LoadFont(const std::string& path, float size = 16.0f);
    void SetFontAtlas(ImFontAtlas* atlas);

    // Theme (color palette + style preset) selection. Setters apply
    // immediately and persist the choice next to the layout file.
    GuiColorPalette ColorPaletteGet() const { return m_ColorPalette; }
    GuiStylePreset StylePresetGet() const { return m_StylePreset; }
    void ColorPaletteSet(GuiColorPalette palette);
    void StylePresetSet(GuiStylePreset style);
    // Applies another context's theme without changing or persisting this one.
    void ThemeCopyFrom(const Gui& source);

    // Custom palette: derived from a background and an accent color. Activate
    // seeds the colors from the active preset on first use; Set applies live.
    ImVec4 CustomBackgroundGet() const { return m_CustomBackground; }
    ImVec4 CustomAccentGet() const { return m_CustomAccent; }
    void CustomPaletteActivate();
    void CustomColorsSet(ImVec4 background, ImVec4 accent);
    void CustomColorsReset();

private:
    void ThemeSave();

    // Backend state
    ImGuiContext* m_Context = nullptr;
    bool m_DockingEnabled = false;
    std::string m_LayoutFile;
    GuiColorPalette m_ColorPalette = GuiColorPalette::Dark;
    GuiStylePreset m_StylePreset = GuiStylePreset::Default;
    bool m_CustomHasColors = false;
    ImVec4 m_CustomBackground = ImVec4(0.118f, 0.122f, 0.141f, 1.0f);
    ImVec4 m_CustomAccent = ImVec4(0.431f, 0.659f, 1.0f, 1.0f);
    std::string m_ThemeFile;

    // Vulkan resources (allocated per-context)
    VkDescriptorPool m_DescriptorPool = VK_NULL_HANDLE;
    VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;

    // Font management
    ImFont* m_DefaultFont = nullptr;
};

} // namespace Rune
