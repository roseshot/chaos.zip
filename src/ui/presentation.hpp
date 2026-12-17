#pragma once
#include "ui/state.hpp"
namespace chaoszip::ui {
struct InstalledFonts {
    std::vector<std::wstring> all, mono;
};

InstalledFonts installed_fonts(State&);
void update_fonts(State&);
void theme(State&);
void layout(State&);
D2D1_COLOR_F colorf(COLORREF);
bool draw_cell(State&, HDC, RECT, std::wstring_view, IDWriteTextFormat*, COLORREF, COLORREF, bool right = false,
               bool fill = true);
std::wstring cell_text(const State&, size_t, int);
bool size_cell(const State&, const NMITEMACTIVATE&);
void toggle_size_units(State&);
void update_size_headers(State&);
void refresh_file_images(State&);
int row_image(State&, size_t);
LRESULT draw_list(State&, NMLVCUSTOMDRAW&);
void paint(State&);
}
