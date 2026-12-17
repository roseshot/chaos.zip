#include "ui/dialogs.hpp"
#include "ui/presentation.hpp"
#include "ui/commands.hpp"
#include "dialogs.h"
#include <algorithm>
#include <utility>
#include <format>
namespace chaoszip::ui {
bool apply_appearance(State& s, const ap::Preferences& p) {
    if (!ap::valid(p))
        throw std::invalid_argument("Font sizes must be 6–72 pt; interface scale 50–300%");
    s.config.appearance = p;
    update_fonts(s);
    theme(s);
    layout(s);
    try {
        if (s.configPath.empty())
            return false;
        cfg::save_section(s.configPath, s.config, cfg::Section::appearance);
        return true;
    } catch (...) {
        return false;
    }
}
void set_appearance_fields(HWND dlg, const ap::Preferences& p) {
    for (auto [id, value] : {std::pair{IDC_UI_FONT, p.ui}, std::pair{IDC_LIST_FONT, p.list},
                             std::pair{IDC_MONO_FONT, p.mono}, std::pair{IDC_CJK_FONT, p.cjk}})
        SetDlgItemTextW(dlg, id, value.c_str());
    for (auto [id, value] :
         {std::pair{IDC_UI_PT, p.ui_pt}, std::pair{IDC_LIST_PT, p.list_pt}, std::pair{IDC_MONO_PT, p.mono_pt},
          std::pair{IDC_CJK_PT, p.cjk_pt}, std::pair{IDC_SCALE, p.scale}})
        SetDlgItemInt(dlg, id, value, FALSE);
    SendDlgItemMessageW(dlg, IDC_THEME, CB_SETCURSEL, static_cast<WPARAM>(p.theme), 0);
    SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_SETCURSEL, static_cast<WPARAM>(p.mode), 0);
    CheckDlgButton(dlg, IDC_FOLLOW_TEXT, p.follow_text_scale ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_LIGATURES, p.ligatures ? BST_CHECKED : BST_UNCHECKED);
}
INT_PTR CALLBACK appearance_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        s = reinterpret_cast<State*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        try {
            auto fonts = installed_fonts(*s);
            for (int id : {IDC_UI_FONT, IDC_LIST_FONT, IDC_CJK_FONT, IDC_MONO_FONT}) {
                const auto& names = id == IDC_MONO_FONT ? fonts.mono : fonts.all;
                if (id == IDC_LIST_FONT || id == IDC_CJK_FONT)
                    SendDlgItemMessageW(dlg, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
                for (const auto& font : names)
                    SendDlgItemMessageW(dlg, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(font.c_str()));
            }
            for (auto label : {L"System", L"Light", L"Dark"})
                SendDlgItemMessageW(dlg, IDC_THEME, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            for (auto label : {L"Proportional", L"Tabular numerals", L"Latin + digits monospace"})
                SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            set_appearance_fields(dlg, s->config.appearance);
        } catch (...) {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND && s) {
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_APPEAR_DEFAULTS) {
            set_appearance_fields(dlg, ap::Preferences{});
            return TRUE;
        }
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDC_APPEAR_APPLY) {
            try {
                ap::Preferences p;
                p.ui = read_edit(dlg, IDC_UI_FONT);
                p.list = read_edit(dlg, IDC_LIST_FONT);
                p.mono = read_edit(dlg, IDC_MONO_FONT);
                p.cjk = read_edit(dlg, IDC_CJK_FONT);
                auto number = [&](int id) {
                    BOOL ok{};
                    auto value = GetDlgItemInt(dlg, id, &ok, FALSE);
                    if (!ok)
                        throw std::invalid_argument("Enter a positive integer");
                    return value;
                };
                p.ui_pt = number(IDC_UI_PT);
                p.list_pt = number(IDC_LIST_PT);
                p.mono_pt = number(IDC_MONO_PT);
                p.cjk_pt = number(IDC_CJK_PT);
                p.scale = number(IDC_SCALE);
                p.theme = static_cast<ap::Theme>(SendDlgItemMessageW(dlg, IDC_THEME, CB_GETCURSEL, 0, 0));
                p.mode = static_cast<ap::Mono>(SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_GETCURSEL, 0, 0));
                p.follow_text_scale = IsDlgButtonChecked(dlg, IDC_FOLLOW_TEXT) == BST_CHECKED;
                p.ligatures = IsDlgButtonChecked(dlg, IDC_LIGATURES) == BST_CHECKED;
                if (!apply_appearance(*s, p))
                    MessageBoxW(
                        dlg, L"Appearance applied for this session, but the portable settings file could not be saved.",
                        L"Appearance", MB_ICONWARNING);
                if (LOWORD(wp) == IDOK)
                    EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"Appearance", MB_ICONERROR);
            }
            return TRUE;
        }
    }
    return FALSE;
}
uint8_t held_modifiers() {
    uint8_t value = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        value |= hk::ctrl;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        value |= hk::shift;
    if (GetKeyState(VK_MENU) & 0x8000)
        value |= hk::alt;
    return value;
}
bool win_key_held() {
    return (GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000);
}
struct ShortcutDialog {
    State& state;
    hk::Bindings draft;
    size_t selected{};
    bool recording = false;
};
void show_shortcut(HWND dlg, ShortcutDialog& data) {
    auto chord = data.draft[data.selected];
    SetDlgItemTextW(dlg, IDC_SHORTCUT_CAPTURE, hk::label(chord).c_str());
    SetDlgItemTextW(dlg, IDC_SHORTCUT_SCOPE,
                    hk::commands()[data.selected].list_only
                        ? L"Scope: archive file list"
                        : L"Scope: main window (native text editing takes priority)");
    SetDlgItemTextW(dlg, IDC_SHORTCUT_RECORD, L"Record...");
}
void populate_shortcuts(HWND dlg, ShortcutDialog& data) {
    SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_RESETCONTENT, 0, 0);
    for (const auto& command : hk::commands()) {
        auto label = std::wstring(command.label) + L"  —  " + hk::label(data.draft[action_index(command.action)]);
        SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_SETCURSEL, data.selected, 0);
    show_shortcut(dlg, data);
}
LRESULT CALLBACK shortcut_capture(HWND edit, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    auto& data = *reinterpret_cast<ShortcutDialog*>(ref);
    auto dlg = GetParent(edit);
    if (message == WM_GETDLGCODE && data.recording)
        return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (message == WM_KILLFOCUS && data.recording) {
        data.recording = false;
        show_shortcut(dlg, data);
    }
    if (data.recording && (message == WM_KEYDOWN || message == WM_SYSKEYDOWN))
        try {
            if (wp == VK_CONTROL || wp == VK_SHIFT || wp == VK_MENU || wp == VK_LCONTROL || wp == VK_RCONTROL ||
                wp == VK_LSHIFT || wp == VK_RSHIFT || wp == VK_LMENU || wp == VK_RMENU || wp == VK_LWIN ||
                wp == VK_RWIN)
                return 0;
            if (wp > 0xfe || win_key_held())
                return 0;
            hk::Chord chord{static_cast<uint16_t>(wp), held_modifiers()};
            if (!hk::valid(chord)) {
                SetDlgItemTextW(dlg, IDC_SHORTCUT_SCOPE,
                                L"This key combination belongs to Windows or cannot be bound.");
                return 0;
            }
            data.recording = false;
            if (auto other = hk::lookup(data.draft, chord); other && action_index(*other) != data.selected) {
                auto question = std::format(L"{} is assigned to {}. Reassign it here and clear the previous binding?",
                                            hk::label(chord), hk::commands()[action_index(*other)].label);
                if (MessageBoxW(dlg, question.c_str(), L"Shortcut conflict",
                                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
                    populate_shortcuts(dlg, data);
                    return 0;
                }
                data.draft[action_index(*other)] = {};
            }
            data.draft[data.selected] = chord;
            populate_shortcuts(dlg, data);
            return 0;
        } catch (...) {
            data.recording = false;
            MessageBoxW(dlg, L"Could not record the shortcut.", L"Keyboard shortcuts", MB_ICONERROR);
            return 0;
        }
    if (data.recording && (message == WM_CHAR || message == WM_SYSCHAR))
        return 0;
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(edit, shortcut_capture, id);
    return DefSubclassProc(edit, message, wp, lp);
}
INT_PTR CALLBACK shortcuts_dialog(HWND dlg, UINT message, WPARAM wp, LPARAM lp) {
    auto* data = reinterpret_cast<ShortcutDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (message == WM_INITDIALOG) {
        data = reinterpret_cast<ShortcutDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        if (!SetWindowSubclass(GetDlgItem(dlg, IDC_SHORTCUT_CAPTURE), shortcut_capture, 1,
                               reinterpret_cast<DWORD_PTR>(data))) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        populate_shortcuts(dlg, *data);
        return TRUE;
    }
    if (message == WM_COMMAND && data) {
        const auto id = LOWORD(wp);
        if (id == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_ACTION && HIWORD(wp) == CBN_SELCHANGE) {
            auto index = SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_GETCURSEL, 0, 0);
            if (index >= 0 && static_cast<size_t>(index) < hk::count)
                data->selected = static_cast<size_t>(index);
            data->recording = false;
            show_shortcut(dlg, *data);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_RECORD) {
            data->recording = true;
            SetDlgItemTextW(dlg, IDC_SHORTCUT_CAPTURE, L"Press a key or combination...");
            SetFocus(GetDlgItem(dlg, IDC_SHORTCUT_CAPTURE));
            return TRUE;
        }
        if (id == IDC_SHORTCUT_CLEAR) {
            data->recording = false;
            data->draft[data->selected] = {};
            populate_shortcuts(dlg, *data);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_DEFAULTS) {
            data->recording = false;
            data->draft = hk::defaults();
            populate_shortcuts(dlg, *data);
            return TRUE;
        }
        if (id == IDOK || id == IDC_SHORTCUT_APPLY) {
            try {
                if (!hk::valid(data->draft))
                    throw std::runtime_error("Invalid or duplicate keyboard shortcut");
                auto& s = data->state;
                s.config.hotkeys = data->draft;
                update_shortcut_labels(s, s.menu);
                DrawMenuBar(s.hwnd);
                try {
                    if (s.configPath.empty())
                        throw std::runtime_error("No portable configuration path");
                    cfg::save_section(s.configPath, s.config, cfg::Section::hotkeys);
                } catch (...) {
                    MessageBoxW(
                        dlg, L"Shortcuts applied for this session, but the portable configuration could not be saved.",
                        L"Keyboard shortcuts", MB_ICONWARNING);
                }
                if (id == IDOK)
                    EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"Keyboard shortcuts", MB_ICONERROR);
            }
            return TRUE;
        }
    }
    return FALSE;
}
void show_appearance_dialog(State& s) {
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_APPEARANCE), s.hwnd, appearance_dialog,
                    reinterpret_cast<LPARAM>(&s));
}
void show_shortcut_dialog(State& s) {
    ShortcutDialog data{s, s.config.hotkeys};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SHORTCUTS), s.hwnd, shortcuts_dialog,
                    reinterpret_cast<LPARAM>(&data));
}
bool dispatch_shortcut(State& s, const MSG& message) {
    if (message.message != WM_KEYDOWN && message.message != WM_SYSKEYDOWN)
        return false;
    if (message.wParam > 0xfe || win_key_held())
        return false;
    if (message.hwnd != s.hwnd && !IsChild(s.hwnd, message.hwnd))
        return false;
    hk::Chord chord{static_cast<uint16_t>(message.wParam), held_modifiers()};
    auto action = hk::lookup(s.config.hotkeys, chord);
    if (!action)
        return false;
    auto index = action_index(*action);
    auto id = shortcutCommands[index];
    auto focus = GetFocus();
    if (hk::commands()[index].list_only && focus != s.list)
        return false;
    if (s.busy && id != Cancel && id != ExitApp)
        return false;
    if (id == Cancel && !s.busy)
        return false;
    if (focus == s.search || focus == s.address) {
        if (id != NextTab && id != PreviousTab && hk::native_edit_key(chord))
            return false;
    }
    if (id != Open && id != Create && id != Appearance && id != HotkeySettings && id != ExitApp && id != Cancel &&
        id != NewTab && id != CloseTab && id != NextTab && id != PreviousTab && id != SingleInstance &&
        s.workspace.active().current.empty())
        return false;
    if (!s.workspace.active().parents.empty() &&
        (id == Add || id == Remove || id == Rename || id == NewFolder || id == WriteBack))
        return false;
    if (id == WriteBack && (!s.workspace.active().externalCopy ||
                            s.workspace.active().externalCopy->archive != s.workspace.active().current ||
                            s.workspace.active().externalCopy->archiveRevision != s.workspace.active().currentRevision))
        return false;
    // Consume repeats so one held key cannot reopen modal dialogs or repeat deletion.
    if ((message.lParam & (static_cast<LPARAM>(1) << 30)) == 0)
        SendMessageW(s.hwnd, WM_COMMAND, id, 0);
    return true;
}
}
