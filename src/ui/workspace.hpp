#pragma once
#include "ui/state.hpp"
namespace chaoszip::ui {

inline constexpr size_t pageSize = 100000;
void show_page(State&);
void publish_view(State&);
void rebuild(State&, std::wstring, std::wstring, int, bool);
void navigate(State&, std::wstring);
std::vector<BrowserRow> selected_rows(State&);
std::vector<uint32_t> selection(State&);
void open_folder(State&, int);
std::wstring tab_title(const ArchiveView&);
void sync_tabs(State&);
void switch_tab(State&, size_t);
void append_tab(State&);
void new_tab(State&);
void close_tab(State&);
void reveal_archive(State&);
}
