#pragma once
#include "ui/state.hpp"
#include "ui/text_render.hpp"
namespace chaoszip::ui {
void update_fonts(State&);
void theme(State&);
void layout(State&);
std::wstring cell_text(const State&, size_t, int);
bool size_cell(const State&, const NMITEMACTIVATE&);
void toggle_size_units(State&);
void update_size_headers(State&);
void refresh_file_images(State&);
int row_image(State&, size_t);
LRESULT draw_list(State&, NMLVCUSTOMDRAW&);
void paint(State&);
bool draw_control(State&, const DRAWITEMSTRUCT&);
}
