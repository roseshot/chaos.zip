#pragma once
#include "ui/state.hpp"
namespace chaoszip::ui {

void open_archive(State&, fs::path, std::wstring format = {});
void open_entry(State&, const BrowserRow&, bool);
void open_parent(State&);
void create_from(State&, std::vector<fs::path>);
void add_from(State&, std::vector<fs::path>);
void dropped(State&, std::vector<fs::path>);
std::unique_ptr<TemporaryDirectory> temporary_directory();
bool mark_internet_zone(const fs::path&);
}
