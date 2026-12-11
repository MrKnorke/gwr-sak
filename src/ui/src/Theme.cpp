#include <gwr/ui/Theme.h>

#include <Windows.h>
#include <ShlObj.h>

#include <filesystem>
#include <string>

namespace gwr::ui {

namespace {
Fonts g_fonts;

std::string FontPath(const wchar_t* file)
{
    PWSTR dir = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Fonts, 0, nullptr, &dir))) {
        path = std::filesystem::path(dir) / file;
        CoTaskMemFree(dir);
    }
    std::error_code ec;
    return std::filesystem::exists(path, ec) ? path.string() : std::string{};
}
}

ImVec4 ToVec4(ImU32 c)
{
    return ImGui::ColorConvertU32ToFloat4(c);
}

ImU32 WithAlpha(ImU32 c, float alpha)
{
    const auto a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
    return (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

Fonts LoadFonts(ImGuiIO& io)
{
    Fonts fonts;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.PixelSnapH = false;
    if (const auto regular = FontPath(L"segoeui.ttf"); !regular.empty()) {
        fonts.regular = io.Fonts->AddFontFromFileTTF(regular.c_str(), kFontSize, &cfg);
        // Arrows, check marks and other symbols used in labels.
        if (const auto symbols = FontPath(L"seguisym.ttf"); !symbols.empty()) {
            ImFontConfig merge = cfg;
            merge.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(symbols.c_str(), kFontSize, &merge);
        }
    }
    if (const auto bold = FontPath(L"seguisb.ttf"); !bold.empty()) {
        fonts.bold = io.Fonts->AddFontFromFileTTF(bold.c_str(), kFontSize, &cfg);
    }
    if (!fonts.regular) fonts.regular = io.Fonts->AddFontDefault();
    if (!fonts.bold) fonts.bold = fonts.regular;
    io.FontDefault = fonts.regular;
    g_fonts = fonts;
    return fonts;
}

const Fonts& GetFonts()
{
    return g_fonts;
}

void SetFonts(const Fonts& fonts)
{
    g_fonts = fonts;
}

void ApplyStyle(float scale, float background_alpha)
{
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);

    style.WindowPadding = ImVec2(14, 12);
    style.FramePadding = ImVec2(10, 6);
    style.CellPadding = ImVec2(8, 5);
    style.ItemSpacing = ImVec2(10, 8);
    style.ItemInnerSpacing = ImVec2(8, 6);
    style.ScrollbarSize = 10;
    style.GrabMinSize = 10;
    style.WindowBorderSize = 1;
    style.ChildBorderSize = 1;
    style.PopupBorderSize = 1;
    style.FrameBorderSize = 0;
    style.WindowRounding = 10;
    style.ChildRounding = 8;
    style.FrameRounding = 6;
    style.PopupRounding = 8;
    style.ScrollbarRounding = 8;
    style.GrabRounding = 6;
    style.TabRounding = 6;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.SeparatorTextBorderSize = 1;

    auto& c = style.Colors;
    auto bg = ToVec4(color::Background);
    bg.w = background_alpha;
    auto surface = ToVec4(color::Surface);
    surface.w = background_alpha < 1.0f ? background_alpha : 1.0f;

    c[ImGuiCol_Text] = ToVec4(color::Text);
    c[ImGuiCol_TextDisabled] = ToVec4(color::TextMuted);
    c[ImGuiCol_WindowBg] = bg;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ToVec4(color::Surface);
    c[ImGuiCol_Border] = ToVec4(color::Hairline);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = ToVec4(color::SurfaceRaised);
    c[ImGuiCol_FrameBgHovered] = ToVec4(color::SurfaceHover);
    c[ImGuiCol_FrameBgActive] = ToVec4(color::SurfaceHover);
    c[ImGuiCol_TitleBg] = surface;
    c[ImGuiCol_TitleBgActive] = surface;
    c[ImGuiCol_TitleBgCollapsed] = surface;
    c[ImGuiCol_MenuBarBg] = surface;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ToVec4(color::Hairline);
    c[ImGuiCol_ScrollbarGrabHovered] = ToVec4(color::TextMuted);
    c[ImGuiCol_ScrollbarGrabActive] = ToVec4(color::TextSecondary);
    c[ImGuiCol_CheckMark] = ToVec4(color::Accent);
    c[ImGuiCol_SliderGrab] = ToVec4(color::Accent);
    c[ImGuiCol_SliderGrabActive] = ToVec4(color::AccentHover);
    c[ImGuiCol_Button] = ToVec4(color::SurfaceRaised);
    c[ImGuiCol_ButtonHovered] = ToVec4(color::SurfaceHover);
    c[ImGuiCol_ButtonActive] = ToVec4(color::Hairline);
    c[ImGuiCol_Header] = ToVec4(color::AccentSoft);
    c[ImGuiCol_HeaderHovered] = ToVec4(WithAlpha(color::Accent, 0.28f));
    c[ImGuiCol_HeaderActive] = ToVec4(WithAlpha(color::Accent, 0.36f));
    c[ImGuiCol_Separator] = ToVec4(color::Hairline);
    c[ImGuiCol_SeparatorHovered] = ToVec4(color::Accent);
    c[ImGuiCol_SeparatorActive] = ToVec4(color::AccentHover);
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = ToVec4(WithAlpha(color::Accent, 0.6f));
    c[ImGuiCol_ResizeGripActive] = ToVec4(color::Accent);
    c[ImGuiCol_Tab] = ToVec4(color::Surface);
    c[ImGuiCol_TabHovered] = ToVec4(color::SurfaceHover);
    c[ImGuiCol_TabSelected] = ToVec4(color::SurfaceRaised);
    c[ImGuiCol_TabSelectedOverline] = ToVec4(color::Accent);
    c[ImGuiCol_TextSelectedBg] = ToVec4(WithAlpha(color::Accent, 0.35f));
    c[ImGuiCol_NavCursor] = ToVec4(color::Accent);
    // Text caret in every InputText: explicit opaque color and 2px thickness, the default 1px
    // line vanished in the in-game DX9 overlay.
    c[ImGuiCol_InputTextCursor] = ToVec4(color::Text);
    style.InputTextCursorSize = 2.0f;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);

    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

}
