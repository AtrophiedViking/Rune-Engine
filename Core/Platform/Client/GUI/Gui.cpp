#include "Gui.h"
#include "../Renderer/VulkanRenderer.h"
#include "Window.h"
#include "../Renderer/Core/Swapchain.h"
#include "../Source/log/log.h"
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace Rune {

namespace {

ImVec4 ThemeHex(uint32_t rgb, float alpha = 1.0f)
{
    return ImVec4(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        alpha);
}

// Resets every style metric we manage to stock ImGui values. Color entries are
// intentionally left untouched so palettes and style presets stay independent.
void ApplyDefaultMetrics(ImGuiStyle& style)
{
    style.Alpha = 1.0f;
    style.DisabledAlpha = 0.6f;
    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.WindowRounding = 0.0f;
    style.WindowBorderSize = 1.0f;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.ChildRounding = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupRounding = 0.0f;
    style.PopupBorderSize = 1.0f;
    style.FramePadding = ImVec2(4.0f, 3.0f);
    style.FrameRounding = 0.0f;
    style.FrameBorderSize = 0.0f;
    style.ItemSpacing = ImVec2(8.0f, 4.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    style.CellPadding = ImVec2(4.0f, 2.0f);
    style.IndentSpacing = 18.0f;
    style.ColumnsMinSpacing = 6.0f;
    style.ScrollbarSize = 14.0f;
    style.ScrollbarRounding = 0.0f;
    style.GrabMinSize = 10.0f;
    style.GrabRounding = 0.0f;
    style.TabRounding = 0.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 1.0f;
    style.TabBarOverlineSize = 2.0f;
    style.TreeLinesSize = 1.0f;
    style.TreeLinesRounding = 0.0f;
    style.MenuItemRounding = 0.0f;
    style.SelectableRounding = 0.0f;
    style.SeparatorTextBorderSize = 1.0f;
    style.SeparatorTextPadding = ImVec2(20.0f, 3.0f);
}

ImVec4 MixColor(const ImVec4& a, const ImVec4& b, float t)
{
    return ImVec4(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
        a.w + (b.w - a.w) * t);
}

float ColorLuminance(const ImVec4& color)
{
    return 0.2126f * color.x + 0.7152f * color.y + 0.0722f * color.z;
}

int HexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool ParseHexColor(const std::string& text, ImVec4& out)
{
    std::string value = text;
    if (!value.empty() && value.front() == '#')
        value.erase(value.begin());
    if (value.size() != 6)
        return false;
    uint32_t rgb = 0;
    for (const char c : value)
    {
        const int digit = HexDigit(c);
        if (digit < 0)
            return false;
        rgb = (rgb << 4) | static_cast<uint32_t>(digit);
    }
    out = ThemeHex(rgb);
    return true;
}

std::string HexColorString(const ImVec4& color)
{
    auto channel = [](float value) -> uint32_t {
        if (value <= 0.0f) return 0;
        if (value >= 1.0f) return 255;
        return static_cast<uint32_t>(value * 255.0f + 0.5f);
    };
    const uint32_t rgb = (channel(color.x) << 16) | (channel(color.y) << 8) | channel(color.z);
    char buffer[8]{};
    std::snprintf(buffer, sizeof(buffer), "%06X", rgb);
    return buffer;
}

struct PaletteSeedColors
{
    uint32_t Background;
    uint32_t Accent;
};

PaletteSeedColors PaletteSeedGet(GuiColorPalette palette)
{
    switch (palette)
    {
    case GuiColorPalette::Midnight: return { 0x0E1420, 0x4FD1C5 };
    case GuiColorPalette::Modern: return { 0x1E1F24, 0x6EA8FF };
    case GuiColorPalette::Light: return { 0xF2F3F5, 0x2F6FEB };
    case GuiColorPalette::Classic: return { 0x1F1F24, 0x8C8CE6 };
    case GuiColorPalette::HighContrast: return { 0x000000, 0xFFD400 };
    case GuiColorPalette::Dark:
    default: return { 0x191919, 0x4296FA };
    }
}

// Builds a coherent palette from a background and an accent color. Dark
// backgrounds get lighter surfaces; light backgrounds get darker/bright ones,
// while text automatically picks the contrasting color.
void ApplyCustomPalette(ImVec4 background, ImVec4 accent)
{
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    auto set = [&style](ImGuiCol color, ImVec4 value) { style.Colors[color] = value; };
    auto alpha = [](const ImVec4& c, float a) { return ImVec4(c.x, c.y, c.z, a); };

    background.w = 1.0f;
    const ImVec4 accentColor(accent.x, accent.y, accent.z, 1.0f);
    const ImVec4 white(1.0f, 1.0f, 1.0f, 1.0f);
    const ImVec4 black(0.0f, 0.0f, 0.0f, 1.0f);
    auto lighten = [&](const ImVec4& c, float amount) { return MixColor(c, white, amount); };
    auto darken = [&](const ImVec4& c, float amount) { return MixColor(c, black, amount); };

    const bool dark = ColorLuminance(background) < 0.5f;
    if (dark)
    {
        const ImVec4 bg = background;
        const ImVec4 text(0.92f, 0.93f, 0.95f, 1.0f);

        set(ImGuiCol_Text, text);
        set(ImGuiCol_TextDisabled, MixColor(text, bg, 0.55f));
        set(ImGuiCol_WindowBg, alpha(bg, 0.98f));
        set(ImGuiCol_ChildBg, alpha(lighten(bg, 0.03f), 0.96f));
        set(ImGuiCol_PopupBg, alpha(lighten(bg, 0.05f), 0.98f));
        set(ImGuiCol_Border, lighten(bg, 0.16f));
        set(ImGuiCol_BorderShadow, alpha(black, 0.0f));
        set(ImGuiCol_FrameBg, lighten(bg, 0.08f));
        set(ImGuiCol_FrameBgHovered, lighten(bg, 0.13f));
        set(ImGuiCol_FrameBgActive, MixColor(lighten(bg, 0.15f), accentColor, 0.35f));
        set(ImGuiCol_TitleBg, alpha(darken(bg, 0.05f), 0.98f));
        set(ImGuiCol_TitleBgActive, MixColor(bg, accentColor, 0.25f));
        set(ImGuiCol_TitleBgCollapsed, alpha(bg, 0.85f));
        set(ImGuiCol_MenuBarBg, darken(bg, 0.06f));
        set(ImGuiCol_ScrollbarBg, alpha(darken(bg, 0.04f), 0.6f));
        set(ImGuiCol_ScrollbarGrab, lighten(bg, 0.15f));
        set(ImGuiCol_ScrollbarGrabHovered, MixColor(lighten(bg, 0.2f), accentColor, 0.4f));
        set(ImGuiCol_ScrollbarGrabActive, accentColor);
        set(ImGuiCol_CheckMark, accentColor);
        set(ImGuiCol_CheckboxSelectedBg, MixColor(bg, accentColor, 0.35f));
        set(ImGuiCol_SliderGrab, accentColor);
        set(ImGuiCol_SliderGrabActive, lighten(accentColor, 0.25f));
        set(ImGuiCol_Button, lighten(bg, 0.10f));
        set(ImGuiCol_ButtonHovered, MixColor(lighten(bg, 0.12f), accentColor, 0.35f));
        set(ImGuiCol_ButtonActive, MixColor(bg, accentColor, 0.55f));
        set(ImGuiCol_Header, MixColor(bg, accentColor, 0.45f));
        set(ImGuiCol_HeaderHovered, MixColor(bg, accentColor, 0.55f));
        set(ImGuiCol_HeaderActive, MixColor(bg, accentColor, 0.65f));
        set(ImGuiCol_Separator, lighten(bg, 0.12f));
        set(ImGuiCol_SeparatorHovered, MixColor(lighten(bg, 0.12f), accentColor, 0.5f));
        set(ImGuiCol_SeparatorActive, accentColor);
        set(ImGuiCol_ResizeGrip, alpha(lighten(bg, 0.15f), 0.4f));
        set(ImGuiCol_ResizeGripHovered, alpha(accentColor, 0.55f));
        set(ImGuiCol_ResizeGripActive, alpha(accentColor, 0.85f));
        set(ImGuiCol_InputTextCursor, accentColor);
        set(ImGuiCol_TabHovered, MixColor(bg, accentColor, 0.35f));
        set(ImGuiCol_Tab, darken(bg, 0.04f));
        set(ImGuiCol_TabSelected, MixColor(bg, accentColor, 0.45f));
        set(ImGuiCol_TabSelectedOverline, accentColor);
        set(ImGuiCol_TabDimmed, darken(bg, 0.04f));
        set(ImGuiCol_TabDimmedSelected, MixColor(bg, accentColor, 0.28f));
        set(ImGuiCol_TabDimmedSelectedOverline, MixColor(accentColor, bg, 0.4f));
        set(ImGuiCol_DockingPreview, alpha(accentColor, 0.5f));
        set(ImGuiCol_DockingEmptyBg, darken(bg, 0.07f));
        set(ImGuiCol_PlotLines, accentColor);
        set(ImGuiCol_PlotLinesHovered, lighten(accentColor, 0.25f));
        set(ImGuiCol_PlotHistogram, MixColor(accentColor, white, 0.2f));
        set(ImGuiCol_PlotHistogramHovered, MixColor(accentColor, white, 0.35f));
        set(ImGuiCol_TableHeaderBg, lighten(bg, 0.04f));
        set(ImGuiCol_TableBorderStrong, lighten(bg, 0.2f));
        set(ImGuiCol_TableBorderLight, lighten(bg, 0.1f));
        set(ImGuiCol_TableRowBg, alpha(black, 0.0f));
        set(ImGuiCol_TableRowBgAlt, alpha(white, 0.03f));
        set(ImGuiCol_TextLink, accentColor);
        set(ImGuiCol_TextSelectedBg, alpha(accentColor, 0.35f));
        set(ImGuiCol_TreeLines, lighten(bg, 0.14f));
        set(ImGuiCol_DragDropTarget, accentColor);
        set(ImGuiCol_DragDropTargetBg, alpha(black, 0.0f));
        set(ImGuiCol_UnsavedMarker, MixColor(accentColor, white, 0.25f));
        set(ImGuiCol_NavCursor, alpha(accentColor, 0.65f));
        set(ImGuiCol_NavWindowingHighlight, alpha(white, 0.7f));
        set(ImGuiCol_NavWindowingDimBg, alpha(black, 0.2f));
        set(ImGuiCol_ModalWindowDimBg, alpha(black, 0.35f));
    }
    else
    {
        const ImVec4 bg = background;
        const ImVec4 text(0.11f, 0.12f, 0.15f, 1.0f);

        set(ImGuiCol_Text, text);
        set(ImGuiCol_TextDisabled, MixColor(text, bg, 0.55f));
        set(ImGuiCol_WindowBg, bg);
        set(ImGuiCol_ChildBg, lighten(bg, 0.5f));
        set(ImGuiCol_PopupBg, alpha(lighten(bg, 0.85f), 0.98f));
        set(ImGuiCol_Border, darken(bg, 0.18f));
        set(ImGuiCol_BorderShadow, alpha(black, 0.0f));
        set(ImGuiCol_FrameBg, darken(bg, 0.06f));
        set(ImGuiCol_FrameBgHovered, darken(bg, 0.1f));
        set(ImGuiCol_FrameBgActive, MixColor(darken(bg, 0.12f), accentColor, 0.25f));
        set(ImGuiCol_TitleBg, darken(bg, 0.05f));
        set(ImGuiCol_TitleBgActive, MixColor(bg, accentColor, 0.22f));
        set(ImGuiCol_TitleBgCollapsed, alpha(darken(bg, 0.02f), 0.85f));
        set(ImGuiCol_MenuBarBg, darken(bg, 0.03f));
        set(ImGuiCol_ScrollbarBg, alpha(darken(bg, 0.03f), 0.7f));
        set(ImGuiCol_ScrollbarGrab, darken(bg, 0.2f));
        set(ImGuiCol_ScrollbarGrabHovered, darken(bg, 0.3f));
        set(ImGuiCol_ScrollbarGrabActive, accentColor);
        set(ImGuiCol_CheckMark, accentColor);
        set(ImGuiCol_CheckboxSelectedBg, MixColor(bg, accentColor, 0.25f));
        set(ImGuiCol_SliderGrab, accentColor);
        set(ImGuiCol_SliderGrabActive, darken(accentColor, 0.15f));
        set(ImGuiCol_Button, MixColor(bg, accentColor, 0.22f));
        set(ImGuiCol_ButtonHovered, MixColor(bg, accentColor, 0.32f));
        set(ImGuiCol_ButtonActive, MixColor(bg, accentColor, 0.45f));
        set(ImGuiCol_Header, MixColor(bg, accentColor, 0.25f));
        set(ImGuiCol_HeaderHovered, MixColor(bg, accentColor, 0.35f));
        set(ImGuiCol_HeaderActive, MixColor(bg, accentColor, 0.45f));
        set(ImGuiCol_Separator, darken(bg, 0.12f));
        set(ImGuiCol_SeparatorHovered, MixColor(darken(bg, 0.12f), accentColor, 0.5f));
        set(ImGuiCol_SeparatorActive, accentColor);
        set(ImGuiCol_ResizeGrip, alpha(darken(bg, 0.2f), 0.5f));
        set(ImGuiCol_ResizeGripHovered, alpha(accentColor, 0.5f));
        set(ImGuiCol_ResizeGripActive, alpha(accentColor, 0.8f));
        set(ImGuiCol_InputTextCursor, darken(accentColor, 0.1f));
        set(ImGuiCol_TabHovered, MixColor(bg, accentColor, 0.22f));
        set(ImGuiCol_Tab, darken(bg, 0.06f));
        set(ImGuiCol_TabSelected, MixColor(bg, accentColor, 0.25f));
        set(ImGuiCol_TabSelectedOverline, accentColor);
        set(ImGuiCol_TabDimmed, darken(bg, 0.06f));
        set(ImGuiCol_TabDimmedSelected, MixColor(darken(bg, 0.03f), accentColor, 0.18f));
        set(ImGuiCol_TabDimmedSelectedOverline, MixColor(accentColor, bg, 0.45f));
        set(ImGuiCol_DockingPreview, alpha(accentColor, 0.4f));
        set(ImGuiCol_DockingEmptyBg, darken(bg, 0.05f));
        set(ImGuiCol_PlotLines, darken(accentColor, 0.05f));
        set(ImGuiCol_PlotLinesHovered, darken(accentColor, 0.15f));
        set(ImGuiCol_PlotHistogram, darken(accentColor, 0.08f));
        set(ImGuiCol_PlotHistogramHovered, darken(accentColor, 0.2f));
        set(ImGuiCol_TableHeaderBg, darken(bg, 0.05f));
        set(ImGuiCol_TableBorderStrong, darken(bg, 0.18f));
        set(ImGuiCol_TableBorderLight, darken(bg, 0.1f));
        set(ImGuiCol_TableRowBg, alpha(black, 0.0f));
        set(ImGuiCol_TableRowBgAlt, alpha(black, 0.03f));
        set(ImGuiCol_TextLink, darken(accentColor, 0.05f));
        set(ImGuiCol_TextSelectedBg, alpha(accentColor, 0.25f));
        set(ImGuiCol_TreeLines, darken(bg, 0.2f));
        set(ImGuiCol_DragDropTarget, accentColor);
        set(ImGuiCol_DragDropTargetBg, alpha(black, 0.0f));
        set(ImGuiCol_UnsavedMarker, darken(accentColor, 0.1f));
        set(ImGuiCol_NavCursor, alpha(accentColor, 0.65f));
        set(ImGuiCol_NavWindowingHighlight, alpha(black, 0.6f));
        set(ImGuiCol_NavWindowingDimBg, alpha(black, 0.15f));
        set(ImGuiCol_ModalWindowDimBg, alpha(black, 0.25f));
    }
}

} // namespace

const char* GuiColorPaletteName(GuiColorPalette palette)
{
    switch (palette)
    {
    case GuiColorPalette::Dark: return "Dark";
    case GuiColorPalette::Midnight: return "Midnight";
    case GuiColorPalette::Modern: return "Modern";
    case GuiColorPalette::Light: return "Light";
    case GuiColorPalette::Classic: return "Classic";
    case GuiColorPalette::HighContrast: return "High Contrast";
    case GuiColorPalette::Custom: return "Custom";
    default: return "Dark";
    }
}

const char* GuiStylePresetName(GuiStylePreset preset)
{
    switch (preset)
    {
    case GuiStylePreset::Default: return "Default";
    case GuiStylePreset::Rounded: return "Rounded";
    case GuiStylePreset::Spacious: return "Spacious";
    case GuiStylePreset::Bordered: return "Bordered";
    default: return "Default";
    }
}

void GuiColorPaletteApply(GuiColorPalette palette)
{
    ImGuiStyle& style = ImGui::GetStyle();
    auto set = [&style](ImGuiCol color, ImVec4 value) { style.Colors[color] = value; };

    switch (palette)
    {
    case GuiColorPalette::Dark:
    {
        // Stock ImGui dark palette.
        ImGui::StyleColorsDark();
        break;
    }
    case GuiColorPalette::Midnight:
    {
        // Deep navy surfaces with teal accents.
        ImGui::StyleColorsDark();
        set(ImGuiCol_Text, ThemeHex(0xE2ECF8));
        set(ImGuiCol_TextDisabled, ThemeHex(0x6C7A8E));
        set(ImGuiCol_WindowBg, ThemeHex(0x0E1420, 0.98f));
        set(ImGuiCol_ChildBg, ThemeHex(0x111926, 0.94f));
        set(ImGuiCol_PopupBg, ThemeHex(0x121B2A, 0.98f));
        set(ImGuiCol_Border, ThemeHex(0x25334A));
        set(ImGuiCol_BorderShadow, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_FrameBg, ThemeHex(0x182338));
        set(ImGuiCol_FrameBgHovered, ThemeHex(0x20304C));
        set(ImGuiCol_FrameBgActive, ThemeHex(0x2A4468));
        set(ImGuiCol_TitleBg, ThemeHex(0x0D1420));
        set(ImGuiCol_TitleBgActive, ThemeHex(0x18283E));
        set(ImGuiCol_TitleBgCollapsed, ThemeHex(0x0E1420, 0.8f));
        set(ImGuiCol_MenuBarBg, ThemeHex(0x0C111B));
        set(ImGuiCol_ScrollbarBg, ThemeHex(0x0A0F18, 0.6f));
        set(ImGuiCol_ScrollbarGrab, ThemeHex(0x2A3A55));
        set(ImGuiCol_ScrollbarGrabHovered, ThemeHex(0x3A5278));
        set(ImGuiCol_ScrollbarGrabActive, ThemeHex(0x4A6A9A));
        set(ImGuiCol_CheckMark, ThemeHex(0x4FD1C5));
        set(ImGuiCol_CheckboxSelectedBg, ThemeHex(0x1B3A45));
        set(ImGuiCol_SliderGrab, ThemeHex(0x4FD1C5));
        set(ImGuiCol_SliderGrabActive, ThemeHex(0x7EE8DD));
        set(ImGuiCol_Button, ThemeHex(0x1B2A42));
        set(ImGuiCol_ButtonHovered, ThemeHex(0x25405F));
        set(ImGuiCol_ButtonActive, ThemeHex(0x2F5680));
        set(ImGuiCol_Header, ThemeHex(0x1D4E5E));
        set(ImGuiCol_HeaderHovered, ThemeHex(0x276577));
        set(ImGuiCol_HeaderActive, ThemeHex(0x2E7C90));
        set(ImGuiCol_Separator, ThemeHex(0x22304A));
        set(ImGuiCol_SeparatorHovered, ThemeHex(0x3D6B8A));
        set(ImGuiCol_SeparatorActive, ThemeHex(0x4FD1C5));
        set(ImGuiCol_ResizeGrip, ThemeHex(0x2A3A55, 0.4f));
        set(ImGuiCol_ResizeGripHovered, ThemeHex(0x4FD1C5, 0.55f));
        set(ImGuiCol_ResizeGripActive, ThemeHex(0x4FD1C5, 0.85f));
        set(ImGuiCol_InputTextCursor, ThemeHex(0x4FD1C5));
        set(ImGuiCol_TabHovered, ThemeHex(0x1F3B52));
        set(ImGuiCol_Tab, ThemeHex(0x121B2A));
        set(ImGuiCol_TabSelected, ThemeHex(0x1D4E5E));
        set(ImGuiCol_TabSelectedOverline, ThemeHex(0x4FD1C5));
        set(ImGuiCol_TabDimmed, ThemeHex(0x0F1724));
        set(ImGuiCol_TabDimmedSelected, ThemeHex(0x182C3A));
        set(ImGuiCol_TabDimmedSelectedOverline, ThemeHex(0x2A6D7A));
        set(ImGuiCol_DockingPreview, ThemeHex(0x4FD1C5, 0.5f));
        set(ImGuiCol_DockingEmptyBg, ThemeHex(0x080C14));
        set(ImGuiCol_PlotLines, ThemeHex(0x4FD1C5));
        set(ImGuiCol_PlotLinesHovered, ThemeHex(0x7EE8DD));
        set(ImGuiCol_PlotHistogram, ThemeHex(0xF6AD55));
        set(ImGuiCol_PlotHistogramHovered, ThemeHex(0xFBD38D));
        set(ImGuiCol_TableHeaderBg, ThemeHex(0x152235));
        set(ImGuiCol_TableBorderStrong, ThemeHex(0x2E405C));
        set(ImGuiCol_TableBorderLight, ThemeHex(0x222F45));
        set(ImGuiCol_TableRowBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_TableRowBgAlt, ThemeHex(0xFFFFFF, 0.03f));
        set(ImGuiCol_TextLink, ThemeHex(0x4FD1C5));
        set(ImGuiCol_TextSelectedBg, ThemeHex(0x4FD1C5, 0.35f));
        set(ImGuiCol_TreeLines, ThemeHex(0x2A3A55));
        set(ImGuiCol_DragDropTarget, ThemeHex(0x4FD1C5));
        set(ImGuiCol_DragDropTargetBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_UnsavedMarker, ThemeHex(0xF6AD55));
        set(ImGuiCol_NavCursor, ThemeHex(0x4FD1C5, 0.65f));
        set(ImGuiCol_NavWindowingHighlight, ThemeHex(0xFFFFFF, 0.7f));
        set(ImGuiCol_NavWindowingDimBg, ThemeHex(0x000000, 0.2f));
        set(ImGuiCol_ModalWindowDimBg, ThemeHex(0x000000, 0.35f));
        break;
    }
    case GuiColorPalette::Modern:
    {
        // Neutral graphite surfaces with a blue accent.
        ImGui::StyleColorsDark();
        set(ImGuiCol_Text, ThemeHex(0xE6E8EE));
        set(ImGuiCol_TextDisabled, ThemeHex(0x7E8290));
        set(ImGuiCol_WindowBg, ThemeHex(0x1E1F24, 0.98f));
        set(ImGuiCol_ChildBg, ThemeHex(0x191A1F, 0.96f));
        set(ImGuiCol_PopupBg, ThemeHex(0x25262D, 0.98f));
        set(ImGuiCol_Border, ThemeHex(0x353740));
        set(ImGuiCol_BorderShadow, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_FrameBg, ThemeHex(0x2A2C34));
        set(ImGuiCol_FrameBgHovered, ThemeHex(0x333642));
        set(ImGuiCol_FrameBgActive, ThemeHex(0x3B4A66));
        set(ImGuiCol_TitleBg, ThemeHex(0x1B1C21));
        set(ImGuiCol_TitleBgActive, ThemeHex(0x263249));
        set(ImGuiCol_TitleBgCollapsed, ThemeHex(0x1E1F24, 0.85f));
        set(ImGuiCol_MenuBarBg, ThemeHex(0x18191E));
        set(ImGuiCol_ScrollbarBg, ThemeHex(0x18191E, 0.6f));
        set(ImGuiCol_ScrollbarGrab, ThemeHex(0x3A3D48));
        set(ImGuiCol_ScrollbarGrabHovered, ThemeHex(0x4A4F5E));
        set(ImGuiCol_ScrollbarGrabActive, ThemeHex(0x6EA8FF));
        set(ImGuiCol_CheckMark, ThemeHex(0x6EA8FF));
        set(ImGuiCol_CheckboxSelectedBg, ThemeHex(0x26374F));
        set(ImGuiCol_SliderGrab, ThemeHex(0x6EA8FF));
        set(ImGuiCol_SliderGrabActive, ThemeHex(0x9CC4FF));
        set(ImGuiCol_Button, ThemeHex(0x2D3442));
        set(ImGuiCol_ButtonHovered, ThemeHex(0x394658));
        set(ImGuiCol_ButtonActive, ThemeHex(0x445A78));
        set(ImGuiCol_Header, ThemeHex(0x2C3C58));
        set(ImGuiCol_HeaderHovered, ThemeHex(0x355078));
        set(ImGuiCol_HeaderActive, ThemeHex(0x3F6496));
        set(ImGuiCol_Separator, ThemeHex(0x30323A));
        set(ImGuiCol_SeparatorHovered, ThemeHex(0x4A6FA8));
        set(ImGuiCol_SeparatorActive, ThemeHex(0x6EA8FF));
        set(ImGuiCol_ResizeGrip, ThemeHex(0x3A3D48, 0.4f));
        set(ImGuiCol_ResizeGripHovered, ThemeHex(0x6EA8FF, 0.5f));
        set(ImGuiCol_ResizeGripActive, ThemeHex(0x6EA8FF, 0.8f));
        set(ImGuiCol_InputTextCursor, ThemeHex(0x6EA8FF));
        set(ImGuiCol_TabHovered, ThemeHex(0x2C3C58));
        set(ImGuiCol_Tab, ThemeHex(0x18191E));
        set(ImGuiCol_TabSelected, ThemeHex(0x2A3A55));
        set(ImGuiCol_TabSelectedOverline, ThemeHex(0x6EA8FF));
        set(ImGuiCol_TabDimmed, ThemeHex(0x15161A));
        set(ImGuiCol_TabDimmedSelected, ThemeHex(0x1F2A3D));
        set(ImGuiCol_TabDimmedSelectedOverline, ThemeHex(0x3E5B88));
        set(ImGuiCol_DockingPreview, ThemeHex(0x6EA8FF, 0.5f));
        set(ImGuiCol_DockingEmptyBg, ThemeHex(0x141519));
        set(ImGuiCol_PlotLines, ThemeHex(0x6EA8FF));
        set(ImGuiCol_PlotLinesHovered, ThemeHex(0x9CC4FF));
        set(ImGuiCol_PlotHistogram, ThemeHex(0xF6AD55));
        set(ImGuiCol_PlotHistogramHovered, ThemeHex(0xFBD38D));
        set(ImGuiCol_TableHeaderBg, ThemeHex(0x22242B));
        set(ImGuiCol_TableBorderStrong, ThemeHex(0x3A3D48));
        set(ImGuiCol_TableBorderLight, ThemeHex(0x2D2F37));
        set(ImGuiCol_TableRowBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_TableRowBgAlt, ThemeHex(0xFFFFFF, 0.025f));
        set(ImGuiCol_TextLink, ThemeHex(0x6EA8FF));
        set(ImGuiCol_TextSelectedBg, ThemeHex(0x6EA8FF, 0.35f));
        set(ImGuiCol_TreeLines, ThemeHex(0x3A3D48));
        set(ImGuiCol_DragDropTarget, ThemeHex(0x6EA8FF));
        set(ImGuiCol_DragDropTargetBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_UnsavedMarker, ThemeHex(0xF6AD55));
        set(ImGuiCol_NavCursor, ThemeHex(0x6EA8FF, 0.65f));
        set(ImGuiCol_NavWindowingHighlight, ThemeHex(0xFFFFFF, 0.7f));
        set(ImGuiCol_NavWindowingDimBg, ThemeHex(0x000000, 0.2f));
        set(ImGuiCol_ModalWindowDimBg, ThemeHex(0x000000, 0.35f));
        break;
    }
    case GuiColorPalette::Light:
    {
        // Clean light surfaces with dark text and a blue accent.
        ImGui::StyleColorsLight();
        set(ImGuiCol_Text, ThemeHex(0x1C1F26));
        set(ImGuiCol_TextDisabled, ThemeHex(0x7A808C));
        set(ImGuiCol_WindowBg, ThemeHex(0xF2F3F5));
        set(ImGuiCol_ChildBg, ThemeHex(0xFAFAFC));
        set(ImGuiCol_PopupBg, ThemeHex(0xFFFFFF, 0.98f));
        set(ImGuiCol_Border, ThemeHex(0xC6CAD2));
        set(ImGuiCol_BorderShadow, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_FrameBg, ThemeHex(0xE6E9EF));
        set(ImGuiCol_FrameBgHovered, ThemeHex(0xDBE2EC));
        set(ImGuiCol_FrameBgActive, ThemeHex(0xCBD9EE));
        set(ImGuiCol_TitleBg, ThemeHex(0xE4E7EC));
        set(ImGuiCol_TitleBgActive, ThemeHex(0xD3E1F8));
        set(ImGuiCol_TitleBgCollapsed, ThemeHex(0xE9EBEF, 0.85f));
        set(ImGuiCol_MenuBarBg, ThemeHex(0xECEFF3));
        set(ImGuiCol_ScrollbarBg, ThemeHex(0xE6E9EF, 0.7f));
        set(ImGuiCol_ScrollbarGrab, ThemeHex(0xB8C0CC));
        set(ImGuiCol_ScrollbarGrabHovered, ThemeHex(0x9AA5B5));
        set(ImGuiCol_ScrollbarGrabActive, ThemeHex(0x2F6FEB));
        set(ImGuiCol_CheckMark, ThemeHex(0x2F6FEB));
        set(ImGuiCol_CheckboxSelectedBg, ThemeHex(0xC7DAF8));
        set(ImGuiCol_SliderGrab, ThemeHex(0x2F6FEB));
        set(ImGuiCol_SliderGrabActive, ThemeHex(0x1E5AD0));
        set(ImGuiCol_Button, ThemeHex(0xD8E5F7));
        set(ImGuiCol_ButtonHovered, ThemeHex(0xC4D8F4));
        set(ImGuiCol_ButtonActive, ThemeHex(0xAFCBF1));
        set(ImGuiCol_Header, ThemeHex(0xCFE0F8));
        set(ImGuiCol_HeaderHovered, ThemeHex(0xBFD6F6));
        set(ImGuiCol_HeaderActive, ThemeHex(0x9FC2F0));
        set(ImGuiCol_Separator, ThemeHex(0xC6CAD2));
        set(ImGuiCol_SeparatorHovered, ThemeHex(0x7FA8EE));
        set(ImGuiCol_SeparatorActive, ThemeHex(0x2F6FEB));
        set(ImGuiCol_ResizeGrip, ThemeHex(0xB8C0CC, 0.5f));
        set(ImGuiCol_ResizeGripHovered, ThemeHex(0x2F6FEB, 0.5f));
        set(ImGuiCol_ResizeGripActive, ThemeHex(0x2F6FEB, 0.8f));
        set(ImGuiCol_InputTextCursor, ThemeHex(0x2F6FEB));
        set(ImGuiCol_TabHovered, ThemeHex(0xCFE0F8));
        set(ImGuiCol_Tab, ThemeHex(0xE6E9EF));
        set(ImGuiCol_TabSelected, ThemeHex(0xCFE0F8));
        set(ImGuiCol_TabSelectedOverline, ThemeHex(0x2F6FEB));
        set(ImGuiCol_TabDimmed, ThemeHex(0xE6E9EF));
        set(ImGuiCol_TabDimmedSelected, ThemeHex(0xD8E0EC));
        set(ImGuiCol_TabDimmedSelectedOverline, ThemeHex(0x9DB4D8));
        set(ImGuiCol_DockingPreview, ThemeHex(0x2F6FEB, 0.4f));
        set(ImGuiCol_DockingEmptyBg, ThemeHex(0xE8EAEE));
        set(ImGuiCol_PlotLines, ThemeHex(0x2F6FEB));
        set(ImGuiCol_PlotLinesHovered, ThemeHex(0x1E5AD0));
        set(ImGuiCol_PlotHistogram, ThemeHex(0xD9822B));
        set(ImGuiCol_PlotHistogramHovered, ThemeHex(0xC26A14));
        set(ImGuiCol_TableHeaderBg, ThemeHex(0xE4E7EC));
        set(ImGuiCol_TableBorderStrong, ThemeHex(0xC6CAD2));
        set(ImGuiCol_TableBorderLight, ThemeHex(0xDCDFE5));
        set(ImGuiCol_TableRowBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_TableRowBgAlt, ThemeHex(0x000000, 0.03f));
        set(ImGuiCol_TextLink, ThemeHex(0x2F6FEB));
        set(ImGuiCol_TextSelectedBg, ThemeHex(0x2F6FEB, 0.25f));
        set(ImGuiCol_TreeLines, ThemeHex(0xC6CAD2));
        set(ImGuiCol_DragDropTarget, ThemeHex(0x2F6FEB));
        set(ImGuiCol_DragDropTargetBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_UnsavedMarker, ThemeHex(0xD9822B));
        set(ImGuiCol_NavCursor, ThemeHex(0x2F6FEB, 0.65f));
        set(ImGuiCol_NavWindowingHighlight, ThemeHex(0x000000, 0.6f));
        set(ImGuiCol_NavWindowingDimBg, ThemeHex(0x000000, 0.15f));
        set(ImGuiCol_ModalWindowDimBg, ThemeHex(0x000000, 0.25f));
        break;
    }
    case GuiColorPalette::Classic:
    {
        // Stock ImGui classic palette.
        ImGui::StyleColorsClassic();
        break;
    }
    case GuiColorPalette::HighContrast:
    {
        // Black surfaces, white borders and amber accents.
        ImGui::StyleColorsDark();
        set(ImGuiCol_Text, ThemeHex(0xFFFFFF));
        set(ImGuiCol_TextDisabled, ThemeHex(0xA8A8A8));
        set(ImGuiCol_WindowBg, ThemeHex(0x000000, 0.98f));
        set(ImGuiCol_ChildBg, ThemeHex(0x050505, 0.98f));
        set(ImGuiCol_PopupBg, ThemeHex(0x000000, 0.99f));
        set(ImGuiCol_Border, ThemeHex(0xFFFFFF));
        set(ImGuiCol_BorderShadow, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_FrameBg, ThemeHex(0x101010));
        set(ImGuiCol_FrameBgHovered, ThemeHex(0x202020));
        set(ImGuiCol_FrameBgActive, ThemeHex(0x303030));
        set(ImGuiCol_TitleBg, ThemeHex(0x000000));
        set(ImGuiCol_TitleBgActive, ThemeHex(0x1A1A00));
        set(ImGuiCol_TitleBgCollapsed, ThemeHex(0x000000));
        set(ImGuiCol_MenuBarBg, ThemeHex(0x000000));
        set(ImGuiCol_ScrollbarBg, ThemeHex(0x000000));
        set(ImGuiCol_ScrollbarGrab, ThemeHex(0xFFFFFF, 0.6f));
        set(ImGuiCol_ScrollbarGrabHovered, ThemeHex(0xFFD400));
        set(ImGuiCol_ScrollbarGrabActive, ThemeHex(0xFFE44D));
        set(ImGuiCol_CheckMark, ThemeHex(0xFFD400));
        set(ImGuiCol_CheckboxSelectedBg, ThemeHex(0x3A3300));
        set(ImGuiCol_SliderGrab, ThemeHex(0xFFD400));
        set(ImGuiCol_SliderGrabActive, ThemeHex(0xFFE44D));
        set(ImGuiCol_Button, ThemeHex(0x1E1E1E));
        set(ImGuiCol_ButtonHovered, ThemeHex(0x3D3400));
        set(ImGuiCol_ButtonActive, ThemeHex(0x5A4C00));
        set(ImGuiCol_Header, ThemeHex(0x3D3400));
        set(ImGuiCol_HeaderHovered, ThemeHex(0x5A4C00));
        set(ImGuiCol_HeaderActive, ThemeHex(0x7A6800));
        set(ImGuiCol_Separator, ThemeHex(0xFFFFFF, 0.5f));
        set(ImGuiCol_SeparatorHovered, ThemeHex(0xFFD400));
        set(ImGuiCol_SeparatorActive, ThemeHex(0xFFE44D));
        set(ImGuiCol_ResizeGrip, ThemeHex(0xFFFFFF, 0.4f));
        set(ImGuiCol_ResizeGripHovered, ThemeHex(0xFFD400, 0.7f));
        set(ImGuiCol_ResizeGripActive, ThemeHex(0xFFD400));
        set(ImGuiCol_InputTextCursor, ThemeHex(0xFFD400));
        set(ImGuiCol_TabHovered, ThemeHex(0x3D3400));
        set(ImGuiCol_Tab, ThemeHex(0x000000));
        set(ImGuiCol_TabSelected, ThemeHex(0x5A4C00));
        set(ImGuiCol_TabSelectedOverline, ThemeHex(0xFFD400));
        set(ImGuiCol_TabDimmed, ThemeHex(0x000000));
        set(ImGuiCol_TabDimmedSelected, ThemeHex(0x2A2400));
        set(ImGuiCol_TabDimmedSelectedOverline, ThemeHex(0x807000));
        set(ImGuiCol_DockingPreview, ThemeHex(0xFFD400, 0.6f));
        set(ImGuiCol_DockingEmptyBg, ThemeHex(0x000000));
        set(ImGuiCol_PlotLines, ThemeHex(0xFFD400));
        set(ImGuiCol_PlotLinesHovered, ThemeHex(0xFFE44D));
        set(ImGuiCol_PlotHistogram, ThemeHex(0xFFD400));
        set(ImGuiCol_PlotHistogramHovered, ThemeHex(0xFFE44D));
        set(ImGuiCol_TableHeaderBg, ThemeHex(0x1E1E1E));
        set(ImGuiCol_TableBorderStrong, ThemeHex(0xFFFFFF));
        set(ImGuiCol_TableBorderLight, ThemeHex(0x666666));
        set(ImGuiCol_TableRowBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_TableRowBgAlt, ThemeHex(0xFFFFFF, 0.06f));
        set(ImGuiCol_TextLink, ThemeHex(0xFFD400));
        set(ImGuiCol_TextSelectedBg, ThemeHex(0x8A7700));
        set(ImGuiCol_TreeLines, ThemeHex(0x808080));
        set(ImGuiCol_DragDropTarget, ThemeHex(0xFFD400));
        set(ImGuiCol_DragDropTargetBg, ThemeHex(0x000000, 0.0f));
        set(ImGuiCol_UnsavedMarker, ThemeHex(0xFFD400));
        set(ImGuiCol_NavCursor, ThemeHex(0xFFD400));
        set(ImGuiCol_NavWindowingHighlight, ThemeHex(0xFFFFFF, 0.7f));
        set(ImGuiCol_NavWindowingDimBg, ThemeHex(0x000000, 0.2f));
        set(ImGuiCol_ModalWindowDimBg, ThemeHex(0x000000, 0.35f));
        break;
    }
    default:
        ImGui::StyleColorsDark();
        break;
    }
}

void GuiStylePresetApply(GuiStylePreset preset)
{
    ImGuiStyle& style = ImGui::GetStyle();
    ApplyDefaultMetrics(style);

    switch (preset)
    {
    case GuiStylePreset::Default:
        break;
    case GuiStylePreset::Rounded:
    {
        style.WindowRounding = 5.0f;
        style.ChildRounding = 5.0f;
        style.PopupRounding = 5.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.TabRounding = 4.0f;
        style.ScrollbarRounding = 5.0f;
        style.MenuItemRounding = 4.0f;
        style.TreeLinesRounding = 3.0f;
        style.FramePadding = ImVec2(7.0f, 4.0f);
        style.ItemSpacing = ImVec2(8.0f, 5.0f);
        style.FrameBorderSize = 1.0f;
        break;
    }
    case GuiStylePreset::Spacious:
    {
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(8.0f, 6.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 5.0f);
        style.CellPadding = ImVec2(5.0f, 3.0f);
        style.IndentSpacing = 20.0f;
        style.ScrollbarSize = 15.0f;
        style.GrabMinSize = 11.0f;
        style.WindowRounding = 6.0f;
        style.ChildRounding = 6.0f;
        style.PopupRounding = 6.0f;
        style.FrameRounding = 5.0f;
        style.GrabRounding = 5.0f;
        style.TabRounding = 5.0f;
        style.ScrollbarRounding = 6.0f;
        style.MenuItemRounding = 5.0f;
        style.TreeLinesRounding = 4.0f;
        style.FrameBorderSize = 1.0f;
        style.SeparatorTextPadding = ImVec2(20.0f, 5.0f);
        break;
    }
    case GuiStylePreset::Bordered:
    {
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(10.0f, 7.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 5.0f);
        style.CellPadding = ImVec2(5.0f, 3.0f);
        style.WindowBorderSize = 2.0f;
        style.PopupBorderSize = 2.0f;
        style.FrameBorderSize = 1.0f;
        style.TabBarOverlineSize = 3.0f;
        break;
    }
    default:
        break;
    }
}

void GuiThemeApply(GuiColorPalette palette, GuiStylePreset preset)
{
    GuiColorPaletteApply(palette);
    GuiStylePresetApply(preset);
}

Gui::Gui()
{
}

Gui::~Gui()
{
    Shutdown();
}

void Gui::Init(const GuiConfig& config)
{
    // Creating a window from a layer must not change that layer's ImGui context
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    IMGUI_CHECKVERSION();

    // Create ImGui context
    m_Context = ImGui::CreateContext();
    ImGui::SetCurrentContext(m_Context);

    m_DockingEnabled = config.EnableDocking;
    m_LayoutFile = config.LayoutFile;
    m_ThemeFile = m_LayoutFile.empty()
        ? std::string("imgui.theme")
        : (std::filesystem::path(m_LayoutFile).parent_path() / "imgui.theme").string();

    // Load the persisted color palette, custom colors and style preset
    // (defaults: Dark + Default).
    m_ColorPalette = GuiColorPalette::Dark;
    m_StylePreset = GuiStylePreset::Default;
    m_CustomHasColors = false;
    {
        std::ifstream in(m_ThemeFile);
        std::string line;
        while (std::getline(in, line))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
                line.pop_back();
            const std::size_t split = line.find('=');
            const std::string key = split == std::string::npos ? std::string() : line.substr(0, split);
            const std::string value = split == std::string::npos ? line : line.substr(split + 1);
            if (key.empty() || key == "Colors")
            {
                // Bare lines (legacy single-value theme files) set the palette.
                for (uint32_t i = 0; i < static_cast<uint32_t>(GuiColorPalette::Count); ++i)
                {
                    const auto candidate = static_cast<GuiColorPalette>(i);
                    if (value == GuiColorPaletteName(candidate))
                        m_ColorPalette = candidate;
                }
            }
            else if (key == "Style")
            {
                for (uint32_t i = 0; i < static_cast<uint32_t>(GuiStylePreset::Count); ++i)
                {
                    const auto candidate = static_cast<GuiStylePreset>(i);
                    if (value == GuiStylePresetName(candidate))
                        m_StylePreset = candidate;
                }
            }
            else if (key == "CustomBackground")
            {
                if (ParseHexColor(value, m_CustomBackground))
                    m_CustomHasColors = true;
            }
            else if (key == "CustomAccent")
            {
                if (ParseHexColor(value, m_CustomAccent))
                    m_CustomHasColors = true;
            }
        }
    }
    if (m_ColorPalette == GuiColorPalette::Custom)
        ApplyCustomPalette(m_CustomBackground, m_CustomAccent);
    else
        GuiColorPaletteApply(m_ColorPalette);
    GuiStylePresetApply(m_StylePreset);

    // Configure IO
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = m_LayoutFile.empty() ? nullptr : m_LayoutFile.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_ViewportsEnable;
    if (m_DockingEnabled)
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigDockingAlwaysTabBar = config.DockingAlwaysTabBar;
    io.ConfigNavCaptureKeyboard = false;

    // Load custom font or use default
    if (!config.FontPath.empty()) {
        m_DefaultFont = LoadFont(config.FontPath, config.FontSize);
        io.FontDefault = m_DefaultFont;
    }

    ImGui::SetCurrentContext(previousContext);
    RUNE_DEBUG("ImGui context created, colors={}, style={}, docking={}, custom_font={}",
               GuiColorPaletteName(m_ColorPalette),
               GuiStylePresetName(m_StylePreset),
               m_DockingEnabled ? "yes" : "no",
               config.FontPath.empty() ? "no" : "yes");
}

void Gui::LayoutFileSet(const std::string& path)
{
    m_LayoutFile = path;
    m_ThemeFile = m_LayoutFile.empty()
        ? std::string("imgui.theme")
        : (std::filesystem::path(m_LayoutFile).parent_path() / "imgui.theme").string();
    if (m_Context)
    {
        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(m_Context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = m_LayoutFile.empty() ? nullptr : m_LayoutFile.c_str();
        ImGui::SetCurrentContext(previousContext);
    }
}

void Gui::ColorPaletteSet(GuiColorPalette palette)
{
    if (static_cast<uint32_t>(palette) >= static_cast<uint32_t>(GuiColorPalette::Count))
        palette = GuiColorPalette::Dark;

    m_ColorPalette = palette;
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    if (m_ColorPalette == GuiColorPalette::Custom)
        ApplyCustomPalette(m_CustomBackground, m_CustomAccent);
    else
        GuiColorPaletteApply(m_ColorPalette);
    ImGui::SetCurrentContext(previousContext);
    ThemeSave();
    RUNE_DEBUG("Applied GUI color palette: {}", GuiColorPaletteName(m_ColorPalette));
}

void Gui::StylePresetSet(GuiStylePreset style)
{
    if (static_cast<uint32_t>(style) >= static_cast<uint32_t>(GuiStylePreset::Count))
        style = GuiStylePreset::Default;

    m_StylePreset = style;
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    GuiStylePresetApply(m_StylePreset);
    ImGui::SetCurrentContext(previousContext);
    ThemeSave();
    RUNE_DEBUG("Applied GUI style preset: {}", GuiStylePresetName(m_StylePreset));
}

void Gui::CustomPaletteActivate()
{
    if (!m_CustomHasColors)
    {
        const PaletteSeedColors seed = PaletteSeedGet(m_ColorPalette);
        m_CustomBackground = ThemeHex(seed.Background);
        m_CustomAccent = ThemeHex(seed.Accent);
        m_CustomHasColors = true;
    }
    CustomColorsSet(m_CustomBackground, m_CustomAccent);
}

void Gui::CustomColorsSet(ImVec4 background, ImVec4 accent)
{
    auto clampChannel = [](float value) { return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); };
    m_CustomBackground = ImVec4(clampChannel(background.x), clampChannel(background.y), clampChannel(background.z), 1.0f);
    m_CustomAccent = ImVec4(clampChannel(accent.x), clampChannel(accent.y), clampChannel(accent.z), 1.0f);
    m_CustomHasColors = true;
    m_ColorPalette = GuiColorPalette::Custom;

    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    ApplyCustomPalette(m_CustomBackground, m_CustomAccent);
    ImGui::SetCurrentContext(previousContext);
    ThemeSave();
    RUNE_DEBUG("Applied custom GUI colors: background={}, accent={}",
        HexColorString(m_CustomBackground), HexColorString(m_CustomAccent));
}

void Gui::CustomColorsReset()
{
    CustomColorsSet(ImVec4(0.118f, 0.122f, 0.141f, 1.0f), ImVec4(0.431f, 0.659f, 1.0f, 1.0f));
}

void Gui::ThemeCopyFrom(const Gui& source)
{
    m_ColorPalette = source.m_ColorPalette;
    m_StylePreset = source.m_StylePreset;
    m_CustomBackground = source.m_CustomBackground;
    m_CustomAccent = source.m_CustomAccent;
    m_CustomHasColors = source.m_CustomHasColors;

    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    if (m_ColorPalette == GuiColorPalette::Custom)
        ApplyCustomPalette(m_CustomBackground, m_CustomAccent);
    else
        GuiColorPaletteApply(m_ColorPalette);
    GuiStylePresetApply(m_StylePreset);
    ImGui::SetCurrentContext(previousContext);
}

void Gui::ThemeSave()
{
    if (m_ThemeFile.empty())
        return;

    std::ofstream out(m_ThemeFile, std::ios::trunc);
    if (!out)
    {
        RUNE_WARN("Failed to persist GUI theme to {}", m_ThemeFile);
        return;
    }
    out << "Colors=" << GuiColorPaletteName(m_ColorPalette) << '\n';
    out << "Style=" << GuiStylePresetName(m_StylePreset) << '\n';
    if (m_CustomHasColors)
    {
        out << "CustomBackground=" << HexColorString(m_CustomBackground) << '\n';
        out << "CustomAccent=" << HexColorString(m_CustomAccent) << '\n';
    }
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
    ImGui::SetCurrentContext(m_Context);
    ImGui_ImplGlfw_NewFrame();
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
}

// Note: EndFrame is called from Window after all layers have rendered their widgets
void Gui::EndFrame()
{
    ImGui::SetCurrentContext(m_Context);
    ImGui::Render();
}

void Gui::RenderToCmdBuffer(VkCommandBuffer cmdBuffer)
{
    ImGui::SetCurrentContext(m_Context);

    // Get rendered draw data from ImGui
    ImDrawData* drawData = ImGui::GetDrawData();
    if (!drawData || drawData->CmdLists.Size == 0) {
        return; // Nothing to render
    }

    // Render ImGui widgets to Vulkan command buffer
    ImGui_ImplVulkan_RenderDrawData(drawData, cmdBuffer);
}

void Gui::RenderPlatformWindows()
{
    ImGui::SetCurrentContext(m_Context);
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
}

void Gui::BackendInit(GLFWwindow* window)
{
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    if (ImGui_ImplGlfw_InitForVulkan(window, true)) {
        RUNE_DEBUG("ImGui GLFW backend initialized");
    } else {
        RUNE_ERROR("Failed to initialize ImGui GLFW backend");
    }
    ImGui::SetCurrentContext(previousContext);
}

void Gui::RendererBackendInit(ImGui_ImplVulkan_InitInfo& info)
{
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(m_Context);
    m_DescriptorPool = info.DescriptorPool;

    if (ImGui_ImplVulkan_Init(&info)) {
        RUNE_DEBUG("ImGui Vulkan backend initialized");
    } else {
        RUNE_ERROR("Failed to initialize ImGui Vulkan backend");
    }
    ImGui::SetCurrentContext(previousContext);
}

void Gui::Shutdown()
{
    if (!m_Context) {
        return;
    }

    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGuiContext* contextToDestroy = m_Context;
    ImGui::SetCurrentContext(contextToDestroy);

    ImGuiIO& io = ImGui::GetIO();
    if (io.BackendRendererUserData)
        ImGui_ImplVulkan_Shutdown();
    if (io.BackendPlatformUserData)
        ImGui_ImplGlfw_Shutdown();

    ImGui::DestroyContext(contextToDestroy);
    m_Context = nullptr;

    ImGui::SetCurrentContext(previousContext == contextToDestroy ? nullptr : previousContext);

    RUNE_DEBUG("ImGui context destroyed");
}

} // namespace Rune
