#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include <shlobj.h>
#include <algorithm>
#include <format>
#include <utility>
namespace chaoszip::ui {
void show_page(State& s) {
    s.workspace.active().pageStart = std::min(s.workspace.active().pageStart, s.workspace.active().rows.size());
    size_t count = std::min(pageSize, s.workspace.active().rows.size() - s.workspace.active().pageStart);
    ListView_SetItemCountEx(s.window.list, static_cast<int>(count), 0);
    ListView_SetItemState(s.window.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (count)
        ListView_EnsureVisible(s.window.list, 0, FALSE);
    EnableWindow(s.window.previous, !s.busy && s.workspace.active().pageStart > 0);
    EnableWindow(s.window.next, !s.busy && s.workspace.active().pageStart + count < s.workspace.active().rows.size());
    auto text = i18n::format(i18n::Text::page_summary, count ? s.workspace.active().pageStart + 1 : 0,
                             s.workspace.active().pageStart + count, s.workspace.active().rows.size(),
                             s.workspace.active().entries.size());
    SetWindowTextW(s.window.status, text.c_str());
    InvalidateRect(s.window.list, nullptr, TRUE);
}
void publish_view(State& s) {
    s.workspace.active().rows = std::move(s.result.pendingRows);
    s.workspace.active().directory = std::move(s.result.viewDirectory);
    s.workspace.active().query = std::move(s.result.viewQuery);
    s.workspace.active().sortColumn = s.result.viewSort;
    s.workspace.active().descending = s.result.viewDescending;
    s.resetting = true;
    SetWindowTextW(s.window.search, s.workspace.active().query.c_str());
    s.resetting = false;
    s.workspace.active().pageStart = 0;
    auto address =
        s.workspace.active().directory.empty() ? std::wstring(L"\\") : L"\\" + s.workspace.active().directory;
    SetWindowTextW(s.window.address, address.c_str());
    EnableWindow(s.window.up,
                 !s.busy && (!s.workspace.active().directory.empty() || !s.workspace.active().parents.empty()));
    show_page(s);
}
void rebuild(State& s, std::wstring directory, std::wstring query, int column, bool descending) {
    if (s.busy)
        return;
    start(s, i18n::text(i18n::Text::building_view),
          [&s, directory = std::move(directory), query = std::move(query), column, descending] {
              auto rows = browse(s.workspace.active().entries, BrowserOptions{.directory = directory,
                                                                              .query = query,
                                                                              .sort_column = column,
                                                                              .descending = descending,
                                                                              .progress = &s.task.progress()});
              if (s.task.progress().cancel)
                  throw std::runtime_error("Cancelled");
              s.result.pendingRows = std::move(rows);
              s.result.viewDirectory = directory;
              s.result.viewQuery = query;
              s.result.viewSort = column;
              s.result.viewDescending = descending;
              s.result.pendingView = true;
          });
}
void navigate(State& s, std::wstring path) {
    rebuild(s, std::move(path), {}, s.workspace.active().sortColumn, s.workspace.active().descending);
}
std::vector<BrowserRow> selected_rows(State& s) {
    std::vector<BrowserRow> rows;
    for (int i = -1; (i = ListView_GetNextItem(s.window.list, i, LVNI_SELECTED)) != -1;) {
        auto index = s.workspace.active().pageStart + static_cast<size_t>(i);
        if (index < s.workspace.active().rows.size())
            rows.push_back(s.workspace.active().rows[index]);
    }
    return rows;
}
std::vector<uint32_t> selection(State& s) {
    return selected_indices(s.workspace.active().entries, selected_rows(s));
}
void open_folder(State& s, int item) {
    if (s.busy || item < 0)
        return;
    const auto index = s.workspace.active().pageStart + static_cast<size_t>(item);
    if (index < s.workspace.active().rows.size()) {
        if (s.workspace.active().rows[index].directory)
            navigate(s, s.workspace.active().rows[index].path);
        else
            try {
                open_entry(s, s.workspace.active().rows[index], false);
            } catch (const std::exception& e) {
                MessageBoxW(s.window.hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
            }
    }
}
std::wstring tab_title(const ArchiveView& view) {
    if (view.current.empty())
        return i18n::text(i18n::Text::new_tab);
    auto name = view.current.filename().wstring();
    if (!view.parents.empty())
        name = view.parents.front().path.filename().wstring() + L" › " + name;
    return name;
}
void sync_tabs(State& s) {
    if (!s.window.tabBar)
        return;
    TabCtrl_DeleteAllItems(s.window.tabBar);
    for (size_t i = 0; i < s.workspace.count(); ++i) {
        auto title = tab_title(s.workspace.view(i));
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = title.data();
        TabCtrl_InsertItem(s.window.tabBar, static_cast<int>(i), &item);
    }
    TabCtrl_SetCurSel(s.window.tabBar, static_cast<int>(s.workspace.active_index()));
    InvalidateRect(s.window.tabBar, nullptr, TRUE);
}
void restore_tab_view(State& s) {
    KillTimer(s.window.hwnd, 2);
    s.resetting = true;
    SetWindowTextW(s.window.search, s.workspace.active().query.c_str());
    s.resetting = false;
    auto address =
        s.workspace.active().directory.empty() ? std::wstring(L"\\") : L"\\" + s.workspace.active().directory;
    SetWindowTextW(s.window.address, address.c_str());
    show_page(s);
    if (s.workspace.active().current.empty())
        SetWindowTextW(s.window.status, i18n::text(i18n::Text::welcome));
    else {
        try {
            check_revision(s.workspace.active().current, s.workspace.active().currentRevision);
        } catch (...) {
            SetWindowTextW(s.window.status, i18n::text(i18n::Text::archive_changed));
        }
    }
    sync_tabs(s);
    controls(s);
    InvalidateRect(s.window.hwnd, nullptr, FALSE);
}
void switch_tab(State& s, size_t index) {
    if (!s.busy && s.workspace.select(index))
        restore_tab_view(s);
}
void append_tab(State& s) {
    s.workspace.append();
}
void new_tab(State& s) {
    if (s.busy)
        return;
    if (!s.singleInstance) {
        inst::launch(s.executable, {});
        return;
    }
    append_tab(s);
    restore_tab_view(s);
}
void close_tab(State& s) {
    if (s.busy)
        return;
    s.workspace.close_active();
    restore_tab_view(s);
}
void reveal_archive(State& s) {
    if (s.workspace.active().current.empty())
        return;
    const auto& path =
        s.workspace.active().parents.empty() ? s.workspace.active().current : s.workspace.active().parents.front().path;
    PIDLIST_ABSOLUTE item = nullptr;
    auto hr = SHParseDisplayName(fs::absolute(path).c_str(), nullptr, &item, 0, nullptr);
    if (FAILED(hr) || !item)
        throw std::runtime_error("Cannot locate archive in Explorer");
    hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    CoTaskMemFree(item);
    if (FAILED(hr))
        throw std::runtime_error("Cannot reveal archive in Explorer");
}
}
