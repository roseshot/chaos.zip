#include "ui/shell_settings.hpp"
#include "ui/state.hpp"
#include "platform/associations.hpp"
#include "dialogs.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace chaoszip::ui {
namespace {
struct Dialog {
    State& state;
    std::vector<std::wstring> available;
    shell::Registration current;
    bool engineAvailable = true;
    bool quickWriters = false;
};
void refresh(HWND hwnd, Dialog& dialog) {
    dialog.current = shell::registered();
    CheckDlgButton(hwnd, IDC_SHELL_COMPRESS, dialog.current.quick_compress ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hwnd, IDC_SHELL_COMPRESS), dialog.quickWriters);
    const auto list = GetDlgItem(hwnd, IDC_SHELL_EXTENSIONS);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    auto extensions = dialog.available;
    extensions.insert(extensions.end(), dialog.current.extensions.begin(), dialog.current.extensions.end());
    extensions = shell::normalize_extensions(extensions);
    // Suggested archive extensions are merely initial UI selections. Every
    // available extension comes from the loaded readable upstream handlers.
    constexpr std::array<std::wstring_view, 15> suggested{L".7z",  L".zip", L".rar", L".tar", L".gz",
                                                          L".bz2", L".xz",  L".zst", L".cab", L".iso",
                                                          L".wim", L".arj", L".lzh", L".001", L".tgz"};
    for (const auto& ext : extensions) {
        auto index = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ext.c_str()));
        if (index == LB_ERR || index == LB_ERRSPACE)
            throw std::runtime_error("Cannot display supported extensions");
        bool selected = dialog.current.executable.empty() && dialog.current.extensions.empty()
                            ? std::ranges::any_of(suggested, [&](std::wstring_view value) { return value == ext; })
                            : std::ranges::binary_search(dialog.current.extensions, ext);
        SendMessageW(list, LB_SETSEL, selected, index);
    }
    std::wstring status = dialog.current.executable.empty()
                              ? L"No shell registration for this user."
                              : L"Registered executable: " + dialog.current.executable.native();
    if (!dialog.engineAvailable)
        status += L"\nEngine unavailable; removal is still possible.";
    SetDlgItemTextW(hwnd, IDC_SHELL_STATUS, status.c_str());
    EnableWindow(GetDlgItem(hwnd, IDC_SHELL_APPLY), dialog.engineAvailable);
    EnableWindow(GetDlgItem(hwnd, IDC_SHELL_REMOVE),
                 !dialog.current.executable.empty() || !dialog.current.extensions.empty());
    EnableWindow(GetDlgItem(hwnd, IDC_SHELL_DEFAULTS), !dialog.current.executable.empty());
}
std::vector<std::wstring> selection(HWND hwnd) {
    auto list = GetDlgItem(hwnd, IDC_SHELL_EXTENSIONS);
    auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
    if (count == LB_ERR)
        throw std::runtime_error("Cannot read extension list");
    std::vector<std::wstring> selected;
    for (LRESULT i = 0; i < count; ++i) {
        if (SendMessageW(list, LB_GETSEL, i, 0) <= 0)
            continue;
        auto size = SendMessageW(list, LB_GETTEXTLEN, i, 0);
        if (size == LB_ERR)
            throw std::runtime_error("Cannot read extension");
        std::wstring value(static_cast<size_t>(size) + 1, L'\0');
        if (SendMessageW(list, LB_GETTEXT, i, reinterpret_cast<LPARAM>(value.data())) == LB_ERR)
            throw std::runtime_error("Cannot read extension");
        value.resize(static_cast<size_t>(size));
        selected.push_back(std::move(value));
    }
    return selected;
}
INT_PTR CALLBACK dialog_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    try {
        if (message == WM_INITDIALOG) {
            dialog = reinterpret_cast<Dialog*>(lp);
            SetWindowLongPtrW(hwnd, DWLP_USER, reinterpret_cast<LONG_PTR>(dialog));
            refresh(hwnd, *dialog);
            return TRUE;
        }
        if (!dialog || message != WM_COMMAND)
            return FALSE;
        switch (LOWORD(wp)) {
        case IDC_SHELL_APPLY: {
            if (!dialog->engineAvailable)
                return TRUE;
            auto selected = selection(hwnd);
            if (selected.empty())
                throw std::invalid_argument("Select at least one extension, or use Remove registration.");
            if (!std::ranges::all_of(
                    selected, [&](const auto& ext) { return std::ranges::binary_search(dialog->available, ext); }))
                throw std::invalid_argument("Deselect extensions not supported by the current engine.");
            auto current = shell::registered();
            if (!current.executable.empty() && current.executable != dialog->state.executable &&
                MessageBoxW(hwnd, L"Replace the existing chaos.zip shell registration with this executable path?",
                            L"Shell integration", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
                return TRUE;
            try {
                shell::register_types(dialog->state.executable, selected, HKEY_CURRENT_USER,
                                      dialog->quickWriters &&
                                          IsDlgButtonChecked(hwnd, IDC_SHELL_COMPRESS) == BST_CHECKED);
            } catch (...) {
                shell::notify_associations();
                throw;
            }
            shell::notify_associations();
            refresh(hwnd, *dialog);
            return TRUE;
        }
        case IDC_SHELL_REMOVE:
            if (MessageBoxW(
                    hwnd,
                    L"Remove this user's chaos.zip registration? If chaos.zip is currently a default app, Windows may ask you to choose another.",
                    L"Shell integration", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                try {
                    shell::unregister_types();
                } catch (...) {
                    shell::notify_associations();
                    throw;
                }
                shell::notify_associations();
                refresh(hwnd, *dialog);
            }
            return TRUE;
        case IDC_SHELL_DEFAULTS:
            if (!shell::open_default_apps(hwnd))
                throw std::runtime_error("Cannot open Windows Default apps");
            return TRUE;
        case IDOK:
        case IDCANCEL:
            EndDialog(hwnd, LOWORD(wp));
            return TRUE;
        }
    } catch (const std::exception& e) {
        MessageBoxW(hwnd, wide(e.what()).c_str(), L"Shell integration", MB_ICONERROR);
        if (message == WM_INITDIALOG)
            EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
}
void show_shell_settings(State& s) {
    Dialog dialog{s};
    try {
        std::vector<std::wstring> extensions;
        bool seven = false, zip = false;
        for (const auto& format : chaoszip::formats()) {
            if (format.readable)
                extensions.insert(extensions.end(), format.extensions.begin(), format.extensions.end());
            if (format.writable) {
                seven = seven || CompareStringOrdinal(format.name.c_str(), -1, L"7z", -1, TRUE) == CSTR_EQUAL;
                zip = zip || CompareStringOrdinal(format.name.c_str(), -1, L"zip", -1, TRUE) == CSTR_EQUAL;
            }
        }
        dialog.quickWriters = seven && zip;
        dialog.available = shell::normalize_extensions(extensions);
    } catch (...) {
        dialog.engineAvailable = false;
    }
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SHELL), s.window.hwnd, dialog_proc,
                    reinterpret_cast<LPARAM>(&dialog));
}
}
