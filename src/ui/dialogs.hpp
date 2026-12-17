#pragma once
#include "ui/state.hpp"
namespace chaoszip::ui {

std::vector<fs::path> select_files(HWND, bool, bool folder = false);
std::wstring read_edit(HWND, int);
std::optional<std::wstring> ask_name(HWND, std::wstring, std::wstring);
std::optional<std::wstring> ask_password(HWND);
PasswordPrompt prompt_for(HWND);
PasswordPrompt operation_password(HWND);
struct CreateDialog {
    std::vector<FormatInfo> formats;
    CreateOptions options;
    std::wstring extension;
    display::UnitSystem size_units = display::UnitSystem::iec;
};
struct OpenSelection {
    fs::path path;
    std::wstring format;
};

std::optional<CreateDialog> ask_create_options(HWND, display::UnitSystem);
fs::path save_file(HWND, const std::wstring&, const std::wstring&);
std::optional<OpenSelection> choose_archive(HWND);
void show_appearance_dialog(State&);
void show_shortcut_dialog(State&);
}
