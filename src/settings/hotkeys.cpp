#include "settings/hotkeys.hpp"
#include <Windows.h>
#include <charconv>
#include <format>
#include <stdexcept>

namespace chaoszip::hotkeys {
namespace {
constexpr std::array<Command, count> catalog{
    {{Action::open, "open", i18n::Text::open_archive, {'O', ctrl}},
     {Action::create, "create", i18n::Text::create_archive, {'N', ctrl}},
     {Action::close, "close", i18n::Text::close_archive, {'W', ctrl}},
     {Action::add, "add", i18n::Text::add_files, {}},
     {Action::remove, "remove", i18n::Text::remove_selected, {VK_DELETE, 0}, true},
     {Action::extract, "extract", i18n::Text::extract, {}},
     {Action::extract_selected, "extract_selected", i18n::Text::extract_selected, {}},
     {Action::extract_all, "extract_all", i18n::Text::extract_all, {}},
     {Action::test, "test", i18n::Text::test_archive, {}},
     {Action::cancel, "cancel", i18n::Text::cancel_operation, {VK_ESCAPE, 0}},
     {Action::rename, "rename", i18n::Text::rename, {VK_F2, 0}},
     {Action::new_folder, "new_folder", i18n::Text::new_folder, {'N', ctrl | shift}},
     {Action::refresh, "refresh", i18n::Text::refresh, {VK_F5, 0}},
     {Action::up, "up", i18n::Text::go_up, {VK_BACK, 0}, true},
     {Action::activate, "activate", i18n::Text::activate_entry, {VK_RETURN, 0}, true},
     {Action::select_all, "select_all", i18n::Text::select_page, {'A', ctrl}, true},
     {Action::copy_paths, "copy_paths", i18n::Text::copy_paths, {'C', ctrl}, true},
     {Action::properties, "properties", i18n::Text::properties, {VK_RETURN, alt}},
     {Action::open_entry, "open_entry", i18n::Text::open_associated, {}},
     {Action::open_nested, "open_nested", i18n::Text::open_nested, {}},
     {Action::previous_page, "previous_page", i18n::Text::previous_page, {}},
     {Action::next_page, "next_page", i18n::Text::next_page, {}},
     {Action::appearance, "appearance", i18n::Text::appearance_settings, {}},
     {Action::preferences, "preferences", i18n::Text::keyboard_shortcuts, {}},
     {Action::exit_app, "exit_app", i18n::Text::exit_application, {}},
     {Action::write_back, "write_back", i18n::Text::writeback, {}},
     {Action::new_tab, "new_tab", i18n::Text::new_tab, {'T', ctrl}},
     {Action::close_tab, "close_tab", i18n::Text::close_tab, {'W', ctrl | shift}},
     {Action::next_tab, "next_tab", i18n::Text::next_tab, {VK_TAB, ctrl}},
     {Action::previous_tab, "previous_tab", i18n::Text::previous_tab, {VK_TAB, ctrl | shift}},
     {Action::reveal_archive, "reveal_archive", i18n::Text::reveal_archive, {}},
     {Action::single_instance, "single_instance", i18n::Text::toggle_single, {}},
     {Action::shell_settings, "shell_settings", i18n::Text::shell_integration, {}}}};
constexpr size_t index(Action action) {
    return static_cast<size_t>(action);
}
bool parse_uint(std::string_view text, unsigned& value) {
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} && end == text.data() + text.size();
}
}
const std::array<Command, count>& commands() noexcept {
    return catalog;
}
Bindings defaults() noexcept {
    Bindings result{};
    for (auto& command : catalog)
        result[index(command.action)] = command.initial;
    return result;
}
bool valid(Chord chord) noexcept {
    if (!chord.key)
        return chord.modifiers == 0;
    if (chord.key > 0xfe || (chord.modifiers & ~(ctrl | shift | alt)))
        return false;
    switch (chord.key) {
    case VK_SHIFT:
    case VK_CONTROL:
    case VK_MENU:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_PACKET:
    case VK_PROCESSKEY:
        return false;
    }
    // The system owns these combinations; do not claim to capture them.
    if ((chord.modifiers & alt) &&
        (chord.key == VK_F4 || chord.key == VK_TAB || chord.key == VK_ESCAPE || chord.key == VK_SPACE))
        return false;
    if ((chord.modifiers & ctrl) && (chord.modifiers & alt) && chord.key == VK_DELETE)
        return false;
    return true;
}
bool valid(const Bindings& bindings) noexcept {
    for (size_t i = 0; i < bindings.size(); ++i) {
        if (!valid(bindings[i]))
            return false;
        if (bindings[i].key)
            for (size_t j = 0; j < i; ++j)
                if (bindings[i] == bindings[j])
                    return false;
    }
    return true;
}
std::optional<Action> lookup(const Bindings& bindings, Chord chord) noexcept {
    if (!chord.key || !valid(chord))
        return {};
    for (size_t i = 0; i < bindings.size(); ++i)
        if (bindings[i] == chord)
            return static_cast<Action>(i);
    return {};
}
std::wstring label(Chord chord) {
    if (!chord.key)
        return i18n::text(i18n::Text::unassigned);
    std::wstring result;
    if (chord.modifiers & ctrl)
        result += L"Ctrl+";
    if (chord.modifiers & shift)
        result += L"Shift+";
    if (chord.modifiers & alt)
        result += L"Alt+";
    if (chord.key >= 'A' && chord.key <= 'Z') {
        result += static_cast<wchar_t>(chord.key);
        return result;
    }
    if (chord.key >= '0' && chord.key <= '9') {
        result += static_cast<wchar_t>(chord.key);
        return result;
    }
    if (chord.key >= VK_F1 && chord.key <= VK_F24) {
        result += std::format(L"F{}", chord.key - VK_F1 + 1);
        return result;
    }
    switch (chord.key) {
    case VK_RETURN:
        return result + i18n::text(i18n::Text::key_enter);
    case VK_BACK:
        return result + i18n::text(i18n::Text::key_backspace);
    case VK_ESCAPE:
        return result + i18n::text(i18n::Text::key_esc);
    case VK_DELETE:
        return result + i18n::text(i18n::Text::key_delete);
    case VK_TAB:
        return result + i18n::text(i18n::Text::key_tab);
    case VK_SPACE:
        return result + i18n::text(i18n::Text::key_space);
    case VK_INSERT:
        return result + i18n::text(i18n::Text::key_insert);
    case VK_PRIOR:
        return result + i18n::text(i18n::Text::key_page_up);
    case VK_NEXT:
        return result + i18n::text(i18n::Text::key_page_down);
    case VK_HOME:
        return result + i18n::text(i18n::Text::key_home);
    case VK_END:
        return result + i18n::text(i18n::Text::key_end);
    case VK_LEFT:
        return result + i18n::text(i18n::Text::key_left);
    case VK_RIGHT:
        return result + i18n::text(i18n::Text::key_right);
    case VK_UP:
        return result + i18n::text(i18n::Text::key_up);
    case VK_DOWN:
        return result + i18n::text(i18n::Text::key_down);
    }
    auto scan = MapVirtualKeyW(chord.key, MAPVK_VK_TO_VSC_EX);
    LONG info = static_cast<LONG>((scan & 0xff) << 16);
    if (scan & 0xff00)
        info |= 1 << 24;
    wchar_t name[128]{};
    if (GetKeyNameTextW(info, name, 128) > 0)
        result += name;
    else
        result += std::format(L"VK 0x{:02X}", chord.key);
    return result;
}
bool native_edit_key(Chord chord) noexcept {
    // Leave typing, IME, editing and cursor navigation to native edit controls.
    if (!(chord.modifiers & (ctrl | alt)))
        return chord.key < VK_F1 || chord.key > VK_F24;
    if (chord.modifiers == (ctrl | alt) || chord.modifiers == (ctrl | alt | shift))
        return true; // AltGr
    if (chord.modifiers & ctrl) {
        switch (chord.key) {
        case 'A':
        case 'C':
        case 'V':
        case 'X':
        case 'Z':
        case 'Y':
        case VK_INSERT:
        case VK_BACK:
        case VK_DELETE:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
            return true;
        }
    }
    return chord.key == VK_BACK || chord.key == VK_TAB;
}
std::string serialize(const Bindings& bindings) {
    if (!valid(bindings))
        throw std::invalid_argument("Invalid or conflicting shortcuts");
    std::string result;
    for (auto& command : catalog) {
        auto chord = bindings[index(command.action)];
        result += std::format("{}={},{}\n", command.id, chord.key, chord.modifiers);
    }
    return result;
}
Bindings parse(std::string_view text) {
    auto result = defaults();
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        auto equal = line.find('='), comma = line.find(',');
        if (equal != line.npos && comma != line.npos && equal < comma) {
            auto id = line.substr(0, equal);
            for (auto& command : catalog)
                if (command.id == id) {
                    unsigned key{}, modifiers{};
                    if (!parse_uint(line.substr(equal + 1, comma - equal - 1), key) ||
                        !parse_uint(line.substr(comma + 1), modifiers) || key > 0xfe || modifiers > 7)
                        return defaults();
                    Chord chord{static_cast<uint16_t>(key), static_cast<uint8_t>(modifiers)};
                    if (!valid(chord))
                        return defaults();
                    result[index(command.action)] = chord;
                    break;
                }
        }
        if (end == text.npos)
            break;
        text.remove_prefix(end + 1);
    }
    return valid(result) ? result : defaults();
}
}
