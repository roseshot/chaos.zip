#include "ui/commands.hpp"
#include "ui/state.hpp"
#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include "ui/dialogs.hpp"
#include "ui/shell_settings.hpp"
#include <windowsx.h>
#include <algorithm>
#include <format>
#include <utility>
#include <cstring>
namespace chaoszip::ui {
std::wstring display_time(uint64_t ticks) {
    FILETIME ft{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        return L"Unavailable";
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.wYear, local.wMonth, local.wDay, local.wHour,
                       local.wMinute, local.wSecond);
}
std::wstring menu_label(const State& s, int id, std::wstring text) {
    auto tab = text.find(L'\t');
    if (tab != text.npos)
        text.resize(tab);
    auto command = std::ranges::find(shortcutCommands, id);
    if (command != shortcutCommands.end()) {
        auto chord = s.settings.values().hotkeys[static_cast<size_t>(command - shortcutCommands.begin())];
        if (chord.key)
            text += L"\t" + hk::label(chord);
    }
    return text;
}
void update_shortcut_labels(State& s, HMENU menu) {
    if (!menu)
        return;
    for (int i = 0; i < GetMenuItemCount(menu); ++i) {
        if (auto sub = GetSubMenu(menu, i)) {
            update_shortcut_labels(s, sub);
            continue;
        }
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STRING;
        if (!GetMenuItemInfoW(menu, i, TRUE, &item) || (item.fType & MFT_SEPARATOR))
            continue;
        std::wstring text(item.cch + 1, L'\0');
        item.dwTypeData = text.data();
        item.cch = static_cast<UINT>(text.size());
        if (!GetMenuItemInfoW(menu, i, TRUE, &item))
            continue;
        text.resize(item.cch);
        text = menu_label(s, static_cast<int>(item.wID), std::move(text));
        MENUITEMINFOW replacement{sizeof(replacement)};
        replacement.fMask = MIIM_STRING;
        replacement.dwTypeData = text.data();
        SetMenuItemInfoW(menu, i, TRUE, &replacement);
    }
}
void command(State& s, int id) {
    if (id == Cancel) {
        s.task.progress().cancel = true;
        return;
    }
    if (id == ExitApp) {
        SendMessageW(s.window.hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (s.busy)
        return;
    if (id == ShellSettings) {
        show_shell_settings(s);
        return;
    }
    if (id == SingleInstance) {
        const bool enabled = s.settings.toggle_single_instance();
        CheckMenuItem(s.window.menu, SingleInstance, MF_BYCOMMAND | (enabled ? MF_CHECKED : MF_UNCHECKED));
        MessageBoxW(s.window.hwnd,
                    L"Single-instance preference saved. Close all chaos.zip windows and restart to apply it.",
                    L"Single instance", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (id == NewTab) {
        new_tab(s);
        return;
    }
    if (id == CloseTab) {
        close_tab(s);
        return;
    }
    if (id == NextTab || id == PreviousTab) {
        if (s.workspace.count() > 1) {
            const auto target = id == NextTab
                                    ? (s.workspace.active_index() + 1) % s.workspace.count()
                                    : (s.workspace.active_index() + s.workspace.count() - 1) % s.workspace.count();
            switch_tab(s, target);
        }
        return;
    }
    if (id == RevealArchive) {
        reveal_archive(s);
        return;
    }
    if (id == HotkeySettings) {
        show_shortcut_dialog(s);
        return;
    }
    if (id == ActivateEntry) {
        open_folder(s, ListView_GetNextItem(s.window.list, -1, LVNI_FOCUSED));
        return;
    }
    if (id == Appearance) {
        show_appearance_dialog(s);
        return;
    }
    if (!s.workspace.active().parents.empty() && (id == Add || id == Remove || id == Rename || id == NewFolder))
        return;
    if (id == WriteBack) {
        if (!s.workspace.active().externalCopy || !s.workspace.active().parents.empty() ||
            s.workspace.active().current != s.workspace.active().externalCopy->archive ||
            s.workspace.active().currentRevision != s.workspace.active().externalCopy->archiveRevision)
            throw std::runtime_error("The original archive has changed or is not open. The external copy is retained.");
        auto copy = *s.workspace.active().externalCopy;
        if (copy.index >= s.workspace.active().entries.size() ||
            s.workspace.active().entries[copy.index].path != copy.entryPath)
            throw std::runtime_error("The original entry is no longer available");
        auto question = std::format(
            L"Replace {} with the contents of {}?\nSave the file in the external application before continuing.",
            copy.entryPath, copy.disk.wstring());
        if (MessageBoxW(s.window.hwnd, question.c_str(), L"Write back external file",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return;
        start(s, L"Updating archive", [&s, copy = std::move(copy)] {
            check_revision(copy.archive, copy.archiveRevision);
            auto password = operation_password(s.window.hwnd);
            const std::array replacements{Replacement{copy.index, copy.disk}};
            chaoszip::edit(copy.archive, {}, s.task.progress(),
                           EditOptions{.format = copy.format, .replacements = replacements, .password = password});
            load_pending(s, copy.archive, ReadOptions{.password = password, .format = copy.format}, ViewPolicy::retain);
        });
        return;
    }
    if (id == OpenEntry || id == OpenNested) {
        auto rows = selected_rows(s);
        if (rows.size() == 1)
            open_entry(s, rows.front(), id == OpenNested);
        return;
    }
    if (id == CloseArchive) {
        if (!s.workspace.active().parents.empty()) {
            open_parent(s);
            return;
        }
        close_tab(s);
        return;
    }
    if (id == Refresh && !s.workspace.active().current.empty()) {
        auto source = s.workspace.active().current;
        auto format = s.workspace.active().currentFormat;
        start(s, L"Refreshing archive", [&s, source, format] {
            load_pending(s, source, ReadOptions{.password = prompt_for(s.window.hwnd), .format = format},
                         ViewPolicy::retain);
        });
        return;
    }
    if (id == SelectAll && !s.workspace.active().current.empty()) {
        ListView_SetItemState(s.window.list, -1, LVIS_SELECTED, LVIS_SELECTED);
        return;
    }
    if (id == EnterFolder && !s.workspace.active().current.empty()) {
        auto rows = selected_rows(s);
        if (rows.size() == 1 && rows.front().directory)
            navigate(s, rows.front().path);
        return;
    }
    if (id == Rename && !s.workspace.active().current.empty()) {
        auto rows = selected_rows(s);
        if (rows.size() != 1) {
            MessageBoxW(s.window.hwnd, L"Select one file or folder to rename.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto leaf = fs::path(rows.front().path).filename().wstring();
        auto name = ask_name(s.window.hwnd, L"Rename", leaf);
        if (!name || *name == leaf)
            return;
        auto row = std::move(rows.front());
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, format, row = std::move(row), name = std::move(*name)] {
            check_revision(source, stamp);
            auto renames = rename_entries(s.workspace.active().entries, row, name);
            auto password = operation_password(s.window.hwnd);
            chaoszip::edit(source, {}, s.task.progress(),
                           EditOptions{.format = format, .rename = renames, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
        });
        return;
    }
    if (id == NewFolder && !s.workspace.active().current.empty()) {
        auto name = ask_name(s.window.hwnd, L"New folder", L"New folder");
        if (!name)
            return;
        auto path = (fs::path(s.workspace.active().directory) / safe_relative(*name)).wstring();
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, format, path = std::move(path)] {
            check_revision(source, stamp);
            const std::array folders{path};
            auto password = operation_password(s.window.hwnd);
            chaoszip::edit(source, {}, s.task.progress(),
                           EditOptions{.format = format, .folders = folders, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
        });
        return;
    }
    if (id == CopyPaths && !s.workspace.active().current.empty()) {
        auto rows = selected_rows(s);
        if (rows.empty())
            return;
        std::wstring text;
        for (const auto& row : rows) {
            if (!text.empty())
                text += L"\r\n";
            text += row.path;
        }
        HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
        if (!data)
            throw std::bad_alloc();
        auto* ptr = GlobalLock(data);
        if (!ptr) {
            GlobalFree(data);
            throw std::runtime_error("Cannot allocate clipboard text");
        }
        memcpy(ptr, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(data);
        if (!OpenClipboard(s.window.hwnd)) {
            GlobalFree(data);
            throw std::runtime_error("Cannot open clipboard");
        }
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, data)) {
            GlobalFree(data);
            CloseClipboard();
            throw std::runtime_error("Cannot write clipboard");
        }
        CloseClipboard();
        return;
    }
    if (id == Properties && !s.workspace.active().current.empty()) {
        auto rows = selected_rows(s);
        auto text =
            std::format(L"Archive: {}\nFormat: {}\nArchive size: {}\nEntries: {}",
                        s.workspace.active().current.wstring(), s.workspace.active().currentFormat,
                        display::size_detail(s.workspace.active().currentRevision.size, s.settings.values().size_units),
                        s.workspace.active().entries.size());
        if (rows.size() == 1) {
            const auto& row = rows.front();
            text += L"\n\nEntry: " + row.path;
            if (row.index) {
                const auto& entry = s.workspace.active().entries[*row.index];
                text += std::format(L"\nSize: {}\nPacked: {}\nEncrypted: {}",
                                    display::size_detail(entry.size, s.settings.values().size_units),
                                    display::size_detail(entry.packed, s.settings.values().size_units),
                                    entry.encrypted ? L"Yes" : L"No");
                if (entry.modified_time)
                    text += L"\nModified (local): " + display_time(*entry.modified_time);
            } else
                text += L"\nFolder (implicit)";
        } else if (!rows.empty())
            text += std::format(L"\n\nSelected rows: {}", rows.size());
        MessageBoxW(s.window.hwnd, text.c_str(), L"Properties", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (id == PreviousPage && s.workspace.active().pageStart >= pageSize) {
        s.workspace.active().pageStart -= pageSize;
        show_page(s);
        return;
    }
    if (id == NextPage && s.workspace.active().pageStart + pageSize < s.workspace.active().rows.size()) {
        s.workspace.active().pageStart += pageSize;
        show_page(s);
        return;
    }
    if (id == Up) {
        if (!s.workspace.active().directory.empty())
            navigate(s, parent_directory(s.workspace.active().directory));
        else
            open_parent(s);
        return;
    }
    if (id == Open) {
        if (auto chosen = choose_archive(s.window.hwnd))
            open_archive(s, std::move(chosen->path), std::move(chosen->format));
    }
    if (id == Create || (id == Add && !s.workspace.active().current.empty())) {
        int choice =
            MessageBoxW(s.window.hwnd, L"Select folders? Choose No to select files.",
                        id == Create ? L"Create archive" : L"Add to archive", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (choice == IDCANCEL)
            return;
        auto files = select_files(s.window.hwnd, true, choice == IDYES);
        if (files.empty())
            return;
        if (id == Create)
            create_from(s, std::move(files));
        else
            add_from(s, std::move(files));
        return;
    }
    if (id == Remove && !s.workspace.active().current.empty()) {
        auto indices = selection(s);
        if (indices.empty()) {
            MessageBoxW(s.window.hwnd, L"Select entries to remove.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto question =
            std::format(L"Remove {} selected archive entries, including selected folders' contents?", indices.size());
        if (MessageBoxW(s.window.hwnd, question.c_str(), L"Remove from archive",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, indices = std::move(indices), format = std::move(format)] {
            check_revision(source, stamp);
            auto password = operation_password(s.window.hwnd);
            chaoszip::edit(source, {}, s.task.progress(),
                           EditOptions{.remove = indices, .format = format, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
        });
    }
    if ((id == Extract || id == ExtractSelected || id == ExtractAll) && !s.workspace.active().current.empty()) {
        auto indices = id == ExtractAll ? std::vector<uint32_t>{} : selection(s);
        if (id == ExtractSelected && indices.empty()) {
            MessageBoxW(s.window.hwnd, L"Select entries to extract.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        if (id == Extract && !indices.empty()) {
            int scope =
                MessageBoxW(s.window.hwnd, L"Extract selected entries? Choose No to extract the entire archive.",
                            L"Extract archive", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (scope == IDCANCEL)
                return;
            if (scope == IDNO)
                indices.clear();
        }
        auto dirs = select_files(s.window.hwnd, false, true);
        if (dirs.empty())
            return;
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto dest = dirs.front();
        auto format = s.workspace.active().currentFormat;
        const TASKDIALOG_BUTTON options[] = {
            {201, L"Replace existing files"}, {202, L"Skip existing files"}, {203, L"Rename extracted files"}};
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = s.window.hwnd;
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"chaos.zip";
        config.pszMainInstruction = L"Choose how to handle existing files";
        config.pButtons = options;
        config.cButtons = 3;
        config.nDefaultButton = 202;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&config, &choice, nullptr, nullptr)) || choice == IDCANCEL)
            return;
        auto conflict = choice == 201 ? Conflict::replace : choice == 203 ? Conflict::rename : Conflict::skip;
        start(s, L"Extracting",
              [&s, source, stamp, dest, conflict, indices = std::move(indices), format = std::move(format)] {
                  check_revision(source, stamp);
                  chaoszip::extract(
                      source, dest, s.task.progress(), conflict,
                      ReadOptions{.password = prompt_for(s.window.hwnd), .indices = indices, .format = format});
              });
    }
    if (id == Test && !s.workspace.active().current.empty()) {
        auto path = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, L"Testing integrity", [&s, path, stamp, format = std::move(format)] {
            check_revision(path, stamp);
            chaoszip::test(path, s.task.progress(),
                           ReadOptions{.password = prompt_for(s.window.hwnd), .format = format});
        });
    }
}
HMENU make_menu() {
    auto root = CreateMenu();
    auto file = CreatePopupMenu();
    auto edit = CreatePopupMenu();
    auto view = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, Open, L"&Open archive...\tCtrl+O");
    AppendMenuW(file, MF_STRING, NewTab, L"New tab");
    AppendMenuW(file, MF_STRING, Create, L"&Create archive...\tCtrl+N");
    AppendMenuW(file, MF_STRING, CloseArchive, L"&Close archive\tCtrl+W");
    AppendMenuW(file, MF_STRING, CloseTab, L"Close tab");
    AppendMenuW(file, MF_STRING, RevealArchive, L"Show archive in Explorer");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, Test, L"&Test archive");
    AppendMenuW(file, MF_STRING, Cancel, L"Cancel operation\tEsc");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ExitApp, L"E&xit");
    AppendMenuW(edit, MF_STRING, ActivateEntry, L"Activate focused entry");
    AppendMenuW(edit, MF_STRING, OpenEntry, L"Open entry in associated app...");
    AppendMenuW(edit, MF_STRING, OpenNested, L"Open entry as archive");
    AppendMenuW(edit, MF_STRING, WriteBack, L"Write back last opened file...");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Add, L"&Add files or folders...");
    AppendMenuW(edit, MF_STRING, NewFolder, L"New &folder...\tCtrl+Shift+N");
    AppendMenuW(edit, MF_STRING, Rename, L"&Rename...\tF2");
    AppendMenuW(edit, MF_STRING, Remove, L"&Remove\tDel");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Extract, L"Extract...");
    AppendMenuW(edit, MF_STRING, ExtractSelected, L"Extract selected...");
    AppendMenuW(edit, MF_STRING, ExtractAll, L"Extract all...");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, SelectAll, L"Select visible page\tCtrl+A");
    AppendMenuW(edit, MF_STRING, CopyPaths, L"Copy archive paths\tCtrl+C");
    AppendMenuW(edit, MF_STRING, Properties, L"Properties\tAlt+Enter");
    AppendMenuW(view, MF_STRING, Refresh, L"&Refresh\tF5");
    AppendMenuW(view, MF_STRING, Up, L"&Up\tBackspace");
    AppendMenuW(view, MF_STRING, PreviousTab, L"Previous tab");
    AppendMenuW(view, MF_STRING, NextTab, L"Next tab");
    AppendMenuW(view, MF_STRING, PreviousPage, L"Previous page");
    AppendMenuW(view, MF_STRING, NextPage, L"Next page");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, Appearance, L"&Appearance...");
    AppendMenuW(view, MF_STRING, HotkeySettings, L"&Keyboard shortcuts...");
    AppendMenuW(view, MF_STRING, SingleInstance, L"Single instance (restart required)");
    AppendMenuW(view, MF_STRING, ShellSettings, L"Windows Shell integration...");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), L"&Edit");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");
    return root;
}
void context_menu(State& s, LPARAM lp) {
    if (s.busy || s.workspace.active().current.empty())
        return;
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (pt.x == -1 && pt.y == -1) {
        RECT item{};
        int focused = ListView_GetNextItem(s.window.list, -1, LVNI_FOCUSED);
        if (focused >= 0 && ListView_GetItemRect(s.window.list, focused, &item, LVIR_BOUNDS)) {
            pt = {item.left, item.bottom};
            ClientToScreen(s.window.list, &pt);
        } else
            GetCursorPos(&pt);
    } else {
        POINT client = pt;
        ScreenToClient(s.window.list, &client);
        LVHITTESTINFO hit{};
        hit.pt = client;
        int item = ListView_HitTest(s.window.list, &hit);
        if (item >= 0 && !(ListView_GetItemState(s.window.list, item, LVIS_SELECTED) & LVIS_SELECTED)) {
            ListView_SetItemState(s.window.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(s.window.list, item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }
    auto rows = selected_rows(s);
    auto menu = CreatePopupMenu();
    if (!menu)
        return;
    auto add = [&](int id, const wchar_t* label, bool enabled = true) {
        auto text = menu_label(s, id, label);
        AppendMenuW(menu, MF_STRING | (enabled ? MF_ENABLED : MF_GRAYED), id, text.c_str());
    };
    add(EnterFolder, L"Open folder", rows.size() == 1 && rows.front().directory);
    add(OpenEntry, L"Open in associated app...", rows.size() == 1 && !rows.front().directory);
    add(OpenNested, L"Open as nested archive", rows.size() == 1 && !rows.front().directory);
    add(ExtractSelected, L"Extract selected...", !rows.empty());
    add(ExtractAll, L"Extract all...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(Add, L"Add files or folders...", s.workspace.active().parents.empty());
    add(NewFolder, L"New folder...", s.workspace.active().parents.empty());
    add(Rename, L"Rename...", s.workspace.active().parents.empty() && rows.size() == 1);
    add(Remove, L"Remove", s.workspace.active().parents.empty() && !rows.empty());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(CopyPaths, L"Copy archive paths", !rows.empty());
    add(Properties, L"Properties");
    add(Refresh, L"Refresh");
    auto id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, s.window.hwnd, nullptr);
    DestroyMenu(menu);
    if (id)
        SendMessageW(s.window.hwnd, WM_COMMAND, id, 0);
}
}
