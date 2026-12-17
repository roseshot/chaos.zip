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
        return i18n::text(i18n::Text::unavailable);
    return i18n::date_time(local);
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
    if (id >= LanguageSystem && id <= LanguageLast) {
        const auto selected = static_cast<i18n::Preference>(id - LanguageSystem);
        if (selected == s.settings.values().language)
            return;
        if (!s.settings.set_language(selected)) {
            i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::language_save_failed), L"chaos.zip", MB_ICONERROR);
            return;
        }
        update_language_check(s.window.menu, selected);
        i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::language_saved), L"chaos.zip", MB_ICONINFORMATION);
        return;
    }
    if (id == ShellSettings) {
        show_shell_settings(s);
        return;
    }
    if (id == SingleInstance) {
        const bool enabled = s.settings.toggle_single_instance();
        CheckMenuItem(s.window.menu, SingleInstance, MF_BYCOMMAND | (enabled ? MF_CHECKED : MF_UNCHECKED));
        i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::single_saved), i18n::text(i18n::Text::single_instance),
                          MB_OK | MB_ICONINFORMATION);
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
            throw i18n::Error(i18n::Text::err_external_revision);
        auto copy = *s.workspace.active().externalCopy;
        if (copy.index >= s.workspace.active().contents.entries().size() ||
            s.workspace.active().contents.entries()[copy.index].path != copy.entryPath)
            throw i18n::Error(i18n::Text::err_entry_missing);
        auto question = i18n::format(i18n::Text::writeback_question, copy.entryPath, copy.disk.wstring());
        if (i18n::message_box(s.window.hwnd, question.c_str(), i18n::text(i18n::Text::writeback_title),
                              MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return;
        start(s, i18n::text(i18n::Text::updating_archive), [&s, copy = std::move(copy)] {
            check_revision(copy.archiveRevision);
            auto password = operation_password(s.window.hwnd);
            const std::array replacements{Replacement{copy.index, copy.disk}};
            chaoszip::edit(copy.archive, {}, s.task.progress(),
                           EditOptions{.format = copy.format,
                                       .replacements = replacements,
                                       .password = password,
                                       .expected_revision = &copy.archiveRevision});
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
        start(s, i18n::text(i18n::Text::refreshing_archive), [&s, source, format] {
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
            i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::select_rename), L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto leaf = fs::path(rows.front().path).filename().wstring();
        auto name = ask_name(s.window.hwnd, i18n::text(i18n::Text::rename), leaf);
        if (!name || *name == leaf)
            return;
        auto row = std::move(rows.front());
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, i18n::text(i18n::Text::updating_archive),
              [&s, source, stamp, format, row = std::move(row), name = std::move(*name)] {
                  check_revision(stamp);
                  auto renames = rename_entries(s.workspace.active().contents, row, name);
                  auto password = operation_password(s.window.hwnd);
                  chaoszip::edit(
                      source, {}, s.task.progress(),
                      EditOptions{
                          .format = format, .rename = renames, .password = password, .expected_revision = &stamp});
                  load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
              });
        return;
    }
    if (id == NewFolder && !s.workspace.active().current.empty()) {
        auto name = ask_name(s.window.hwnd, i18n::text(i18n::Text::new_folder), i18n::text(i18n::Text::new_folder));
        if (!name)
            return;
        auto path = (fs::path(s.workspace.active().directory) / safe_relative(*name)).wstring();
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, i18n::text(i18n::Text::updating_archive), [&s, source, stamp, format, path = std::move(path)] {
            check_revision(stamp);
            const std::array folders{path};
            auto password = operation_password(s.window.hwnd);
            chaoszip::edit(
                source, {}, s.task.progress(),
                EditOptions{.format = format, .folders = folders, .password = password, .expected_revision = &stamp});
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
            throw i18n::Error(i18n::Text::err_clipboard_alloc);
        }
        memcpy(ptr, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(data);
        if (!OpenClipboard(s.window.hwnd)) {
            GlobalFree(data);
            throw i18n::Error(i18n::Text::err_clipboard_open);
        }
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, data)) {
            GlobalFree(data);
            CloseClipboard();
            throw i18n::Error(i18n::Text::err_clipboard_write);
        }
        CloseClipboard();
        return;
    }
    if (id == Properties && !s.workspace.active().current.empty()) {
        auto rows = selected_rows(s);
        auto text = i18n::format(
            i18n::Text::archive_properties, s.workspace.active().current.wstring(), s.workspace.active().currentFormat,
            display::size_detail(s.workspace.active().currentRevision.size(), s.settings.values().size_units),
            s.workspace.active().contents.entries().size());
        if (rows.size() == 1) {
            const auto& row = rows.front();
            text += i18n::text(i18n::Text::entry_prefix) + row.path;
            if (row.index) {
                const auto& entry = s.workspace.active().contents.entries()[*row.index];
                text += i18n::format(i18n::Text::entry_properties,
                                     display::size_detail(entry.size, s.settings.values().size_units),
                                     display::size_detail(entry.packed, s.settings.values().size_units),
                                     entry.encrypted ? i18n::text(i18n::Text::yes) : i18n::text(i18n::Text::no));
                if (entry.modified_time)
                    text += i18n::text(i18n::Text::modified_prefix) + display_time(*entry.modified_time);
            } else
                text += i18n::text(i18n::Text::implicit_folder);
        } else if (!rows.empty())
            text += i18n::format(i18n::Text::selected_rows, rows.size());
        i18n::message_box(s.window.hwnd, text.c_str(), i18n::text(i18n::Text::properties), MB_OK | MB_ICONINFORMATION);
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
        int choice = i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::select_folders),
                                       id == Create ? i18n::text(i18n::Text::create_archive)
                                                    : i18n::text(i18n::Text::add_archive),
                                       MB_YESNOCANCEL | MB_ICONQUESTION);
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
            i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::select_remove), L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto question = i18n::format(i18n::Text::remove_question, indices.size());
        if (i18n::message_box(s.window.hwnd, question.c_str(), i18n::text(i18n::Text::remove_archive),
                              MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        auto source = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, i18n::text(i18n::Text::updating_archive),
              [&s, source, stamp, indices = std::move(indices), format = std::move(format)] {
                  check_revision(stamp);
                  auto password = operation_password(s.window.hwnd);
                  chaoszip::edit(
                      source, {}, s.task.progress(),
                      EditOptions{
                          .remove = indices, .format = format, .password = password, .expected_revision = &stamp});
                  load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
              });
    }
    if ((id == Extract || id == ExtractSelected || id == ExtractAll) && !s.workspace.active().current.empty()) {
        auto indices = id == ExtractAll ? std::vector<uint32_t>{} : selection(s);
        if (id == ExtractSelected && indices.empty()) {
            i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::select_extract), L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        if (id == Extract && !indices.empty()) {
            int scope = i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::extract_question),
                                          i18n::text(i18n::Text::extract_archive), MB_YESNOCANCEL | MB_ICONQUESTION);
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
        const TASKDIALOG_BUTTON options[] = {{201, i18n::text(i18n::Text::replace_files)},
                                             {202, i18n::text(i18n::Text::skip_files)},
                                             {203, i18n::text(i18n::Text::rename_extracted)}};
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = s.window.hwnd;
        config.dwFlags =
            static_cast<TASKDIALOG_FLAGS>(TDF_ALLOW_DIALOG_CANCELLATION | (i18n::rtl() ? TDF_RTL_LAYOUT : 0));
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"chaos.zip";
        config.pszMainInstruction = i18n::text(i18n::Text::conflict_prompt);
        config.pButtons = options;
        config.cButtons = 3;
        config.nDefaultButton = 202;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&config, &choice, nullptr, nullptr)) || choice == IDCANCEL)
            return;
        auto conflict = choice == 201 ? Conflict::replace : choice == 203 ? Conflict::rename : Conflict::skip;
        start(s, i18n::text(i18n::Text::extracting),
              [&s, source, stamp, dest, conflict, indices = std::move(indices), format = std::move(format)] {
                  check_revision(stamp);
                  chaoszip::extract(
                      source, dest, s.task.progress(), conflict,
                      ReadOptions{.password = prompt_for(s.window.hwnd), .indices = indices, .format = format});
              });
    }
    if (id == Test && !s.workspace.active().current.empty()) {
        auto path = s.workspace.active().current;
        auto stamp = s.workspace.active().currentRevision;
        auto format = s.workspace.active().currentFormat;
        start(s, i18n::text(i18n::Text::testing_integrity), [&s, path, stamp, format = std::move(format)] {
            check_revision(stamp);
            chaoszip::test(path, s.task.progress(),
                           ReadOptions{.password = prompt_for(s.window.hwnd), .format = format});
        });
    }
}
void update_language_check(HMENU root, i18n::Preference preference) {
    const auto view = GetSubMenu(root, 2);
    if (view) {
        const auto language = GetSubMenu(view, GetMenuItemCount(view) - 1);
        if (language)
            CheckMenuRadioItem(language, LanguageSystem, LanguageLast, LanguageSystem + static_cast<UINT>(preference),
                               MF_BYCOMMAND);
    }
}
HMENU make_menu() {
    auto root = CreateMenu();
    auto file = CreatePopupMenu();
    auto edit = CreatePopupMenu();
    auto view = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, Open, i18n::text(i18n::Text::menu_open));
    AppendMenuW(file, MF_STRING, NewTab, i18n::text(i18n::Text::new_tab));
    AppendMenuW(file, MF_STRING, Create, i18n::text(i18n::Text::menu_create));
    AppendMenuW(file, MF_STRING, CloseArchive, i18n::text(i18n::Text::menu_close));
    AppendMenuW(file, MF_STRING, CloseTab, i18n::text(i18n::Text::close_tab));
    AppendMenuW(file, MF_STRING, RevealArchive, i18n::text(i18n::Text::reveal_archive));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, Test, i18n::text(i18n::Text::menu_test));
    AppendMenuW(file, MF_STRING, Cancel, i18n::text(i18n::Text::menu_cancel));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ExitApp, i18n::text(i18n::Text::menu_exit));
    AppendMenuW(edit, MF_STRING, ActivateEntry, i18n::text(i18n::Text::activate_entry));
    AppendMenuW(edit, MF_STRING, OpenEntry, i18n::text(i18n::Text::menu_open_entry));
    AppendMenuW(edit, MF_STRING, OpenNested, i18n::text(i18n::Text::menu_open_nested));
    AppendMenuW(edit, MF_STRING, WriteBack, i18n::text(i18n::Text::menu_writeback));
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Add, i18n::text(i18n::Text::menu_add));
    AppendMenuW(edit, MF_STRING, NewFolder, i18n::text(i18n::Text::menu_new_folder));
    AppendMenuW(edit, MF_STRING, Rename, i18n::text(i18n::Text::menu_rename));
    AppendMenuW(edit, MF_STRING, Remove, i18n::text(i18n::Text::menu_remove));
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Extract, i18n::text(i18n::Text::menu_extract));
    AppendMenuW(edit, MF_STRING, ExtractSelected, i18n::text(i18n::Text::menu_extract_selected));
    AppendMenuW(edit, MF_STRING, ExtractAll, i18n::text(i18n::Text::menu_extract_all));
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, SelectAll, i18n::text(i18n::Text::menu_select_page));
    AppendMenuW(edit, MF_STRING, CopyPaths, i18n::text(i18n::Text::menu_copy_paths));
    AppendMenuW(edit, MF_STRING, Properties, i18n::text(i18n::Text::menu_properties));
    AppendMenuW(view, MF_STRING, Refresh, i18n::text(i18n::Text::menu_refresh));
    AppendMenuW(view, MF_STRING, Up, i18n::text(i18n::Text::menu_up));
    AppendMenuW(view, MF_STRING, PreviousTab, i18n::text(i18n::Text::previous_tab));
    AppendMenuW(view, MF_STRING, NextTab, i18n::text(i18n::Text::next_tab));
    AppendMenuW(view, MF_STRING, PreviousPage, i18n::text(i18n::Text::previous_page));
    AppendMenuW(view, MF_STRING, NextPage, i18n::text(i18n::Text::next_page));
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, Appearance, i18n::text(i18n::Text::menu_appearance));
    AppendMenuW(view, MF_STRING, HotkeySettings, i18n::text(i18n::Text::menu_shortcuts));
    AppendMenuW(view, MF_STRING, SingleInstance, i18n::text(i18n::Text::menu_single));
    AppendMenuW(view, MF_STRING, ShellSettings, i18n::text(i18n::Text::menu_shell));
    auto language = CreatePopupMenu();
    AppendMenuW(language, MF_STRING, LanguageSystem, i18n::text(i18n::Text::system_language));
    for (const auto& item : i18n::locales())
        AppendMenuW(language, MF_STRING, LanguageSystem + static_cast<UINT>(item.preference), item.native_name);
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(language), i18n::text(i18n::Text::language));
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(file), i18n::text(i18n::Text::menu_file));
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), i18n::text(i18n::Text::menu_edit));
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(view), i18n::text(i18n::Text::menu_view));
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
            MapWindowPoints(s.window.list, nullptr, &pt, 1);
        } else
            GetCursorPos(&pt);
    } else {
        POINT client = pt;
        MapWindowPoints(nullptr, s.window.list, &client, 1);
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
    add(EnterFolder, i18n::text(i18n::Text::open_folder), rows.size() == 1 && rows.front().directory);
    add(OpenEntry, i18n::text(i18n::Text::context_open_app), rows.size() == 1 && !rows.front().directory);
    add(OpenNested, i18n::text(i18n::Text::open_nested), rows.size() == 1 && !rows.front().directory);
    add(ExtractSelected, i18n::text(i18n::Text::menu_extract_selected), !rows.empty());
    add(ExtractAll, i18n::text(i18n::Text::menu_extract_all));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(Add, i18n::text(i18n::Text::context_add), s.workspace.active().parents.empty());
    add(NewFolder, i18n::text(i18n::Text::context_new_folder), s.workspace.active().parents.empty());
    add(Rename, i18n::text(i18n::Text::context_rename), s.workspace.active().parents.empty() && rows.size() == 1);
    add(Remove, i18n::text(i18n::Text::remove), s.workspace.active().parents.empty() && !rows.empty());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(CopyPaths, i18n::text(i18n::Text::copy_paths), !rows.empty());
    add(Properties, i18n::text(i18n::Text::properties));
    add(Refresh, i18n::text(i18n::Text::refresh));
    auto id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | (i18n::rtl() ? TPM_LAYOUTRTL | TPM_RIGHTALIGN : 0),
                             pt.x, pt.y, 0, s.window.hwnd, nullptr);
    DestroyMenu(menu);
    if (id)
        SendMessageW(s.window.hwnd, WM_COMMAND, id, 0);
}
}
