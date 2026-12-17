#pragma once
#include "ui/render_resources.hpp"
#include "settings/appearance.hpp"
#include <string_view>
#include <vector>
namespace chaoszip::ui {
namespace ap = chaoszip::appearance;
struct InstalledFonts {
    std::vector<std::wstring> all, mono;
};
InstalledFonts installed_fonts(RenderResources&);
std::wstring resolved_font(RenderResources&, std::wstring_view requested, std::wstring_view fallback,
                           bool mono = false);
D2D1_COLOR_F colorf(COLORREF);
ComPtr<IDWriteTextLayout> make_text(RenderResources&, const ap::Preferences&, std::wstring_view, IDWriteTextFormat*,
                                    float width, float height, bool mixed, bool right = false);
bool draw_cell(RenderResources&, const ap::Preferences&, HDC, RECT, std::wstring_view, IDWriteTextFormat*, COLORREF,
               COLORREF, bool right = false, bool fill = true);
}
