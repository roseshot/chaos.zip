#pragma once
#include "settings/hotkeys.hpp"
#include <Windows.h>
#include <array>
#include <string>
namespace chaoszip::ui {
namespace hk = chaoszip::hotkeys;
enum {
    Open = 100,
    Create,
    Add,
    Remove,
    Extract,
    Test,
    Cancel,
    Entries,
    Status,
    PreviousPage,
    NextPage,
    Up,
    Address,
    Search,
    Refresh,
    CloseArchive,
    Rename,
    NewFolder,
    ExtractSelected,
    ExtractAll,
    SelectAll,
    CopyPaths,
    Properties,
    EnterFolder,
    ExitApp,
    OpenEntry,
    OpenNested,
    Appearance,
    HotkeySettings,
    ActivateEntry,
    WriteBack,
    TabStrip,
    NewTab,
    CloseTab,
    NextTab,
    PreviousTab,
    RevealArchive,
    SingleInstance,
    ShellSettings,
    LanguageSystem,
    LanguageLast = LanguageSystem + static_cast<int>(i18n::Preference::count) - 1
};
inline constexpr std::array<int, hk::count> shortcutCommands{
    Open,         Create,     CloseArchive, Add,        Remove,       Extract,     ExtractSelected, ExtractAll,
    Test,         Cancel,     Rename,       NewFolder,  Refresh,      Up,          ActivateEntry,   SelectAll,
    CopyPaths,    Properties, OpenEntry,    OpenNested, PreviousPage, NextPage,    Appearance,      HotkeySettings,
    ExitApp,      WriteBack,  NewTab,       CloseTab,   NextTab,      PreviousTab, RevealArchive,   SingleInstance,
    ShellSettings};
inline constexpr size_t action_index(hk::Action action) {
    return static_cast<size_t>(action);
}
struct State;
bool dispatch_shortcut(State&, const MSG&);
void command(State&, int);
HMENU make_menu();
void update_language_check(HMENU, i18n::Preference);
void context_menu(State&, LPARAM);
std::wstring menu_label(const State&, int, std::wstring);
void update_shortcut_labels(State&, HMENU);
}
