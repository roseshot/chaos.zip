#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include <shlobj.h>
#include <algorithm>
#include <format>
#include <utility>
namespace chaoszip::ui {
void show_page(State& s) {
    s.pageStart = std::min(s.pageStart, s.rows.size());
    size_t count = std::min(pageSize, s.rows.size() - s.pageStart);
    ListView_SetItemCountEx(s.list, static_cast<int>(count), 0);
    ListView_SetItemState(s.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (count)
        ListView_EnsureVisible(s.list, 0, FALSE);
    EnableWindow(s.previous, !s.busy && s.pageStart > 0);
    EnableWindow(s.next, !s.busy && s.pageStart + count < s.rows.size());
    auto text = std::format(L"{}–{} / {} shown  •  {} archive items", count ? s.pageStart + 1 : 0, s.pageStart + count,
                            s.rows.size(), s.entries.size());
    SetWindowTextW(s.status, text.c_str());
    InvalidateRect(s.list, nullptr, TRUE);
}
void publish_view(State& s) {
    s.rows = std::move(s.pendingRows);
    s.directory = std::move(s.viewDirectory);
    s.query = std::move(s.viewQuery);
    s.sortColumn = s.viewSort;
    s.descending = s.viewDescending;
    s.resetting = true;
    SetWindowTextW(s.search, s.query.c_str());
    s.resetting = false;
    s.pageStart = 0;
    auto address = s.directory.empty() ? std::wstring(L"\\") : L"\\" + s.directory;
    SetWindowTextW(s.address, address.c_str());
    EnableWindow(s.up, !s.busy && (!s.directory.empty() || !s.parents.empty()));
    show_page(s);
}
void rebuild(State& s, std::wstring directory, std::wstring query, int column, bool descending) {
    if (s.busy)
        return;
    start(s, L"Building view", [&s, directory = std::move(directory), query = std::move(query), column, descending] {
        auto rows = browse(s.entries, BrowserOptions{.directory = directory,
                                                     .query = query,
                                                     .sort_column = column,
                                                     .descending = descending,
                                                     .progress = &s.progress});
        if (s.progress.cancel)
            throw std::runtime_error("Cancelled");
        s.pendingRows = std::move(rows);
        s.viewDirectory = directory;
        s.viewQuery = query;
        s.viewSort = column;
        s.viewDescending = descending;
        s.pendingView = true;
    });
}
void navigate(State& s, std::wstring path) {
    rebuild(s, std::move(path), {}, s.sortColumn, s.descending);
}
std::vector<BrowserRow> selected_rows(State& s) {
    std::vector<BrowserRow> rows;
    for (int i = -1; (i = ListView_GetNextItem(s.list, i, LVNI_SELECTED)) != -1;) {
        auto index = s.pageStart + static_cast<size_t>(i);
        if (index < s.rows.size())
            rows.push_back(s.rows[index]);
    }
    return rows;
}
std::vector<uint32_t> selection(State& s) {
    return selected_indices(s.entries, selected_rows(s));
}
void open_folder(State& s, int item) {
    if (s.busy || item < 0)
        return;
    const auto index = s.pageStart + static_cast<size_t>(item);
    if (index < s.rows.size()) {
        if (s.rows[index].directory)
            navigate(s, s.rows[index].path);
        else
            try {
                open_entry(s, s.rows[index], false);
            } catch (const std::exception& e) {
                MessageBoxW(s.hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
            }
    }
}
std::wstring tab_title(const ArchiveView& view) {
    if (view.current.empty())
        return L"New tab";
    auto name = view.current.filename().wstring();
    if (!view.parents.empty())
        name = view.parents.front().path.filename().wstring() + L" › " + name;
    return name;
}
void sync_tabs(State& s) {
    if (!s.tabBar)
        return;
    TabCtrl_DeleteAllItems(s.tabBar);
    for (size_t i = 0; i < s.tabs.size(); ++i) {
        auto title = tab_title(i == s.activeTab ? static_cast<const ArchiveView&>(s) : s.tabs[i]);
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = title.data();
        TabCtrl_InsertItem(s.tabBar, static_cast<int>(i), &item);
    }
    TabCtrl_SetCurSel(s.tabBar, static_cast<int>(s.activeTab));
    InvalidateRect(s.tabBar, nullptr, TRUE);
}
void restore_tab_view(State& s) {
    KillTimer(s.hwnd, 2);
    s.resetting = true;
    SetWindowTextW(s.search, s.query.c_str());
    s.resetting = false;
    auto address = s.directory.empty() ? std::wstring(L"\\") : L"\\" + s.directory;
    SetWindowTextW(s.address, address.c_str());
    show_page(s);
    if (s.current.empty())
        SetWindowTextW(s.status, L"Open an archive or create a new one.");
    else {
        try {
            check_revision(s.current, s.currentRevision);
        } catch (...) {
            SetWindowTextW(s.status, L"Archive changed on disk. Refresh before using this tab.");
        }
    }
    sync_tabs(s);
    controls(s);
    InvalidateRect(s.hwnd, nullptr, FALSE);
}
void switch_tab(State& s, size_t index) {
    if (s.busy || index >= s.tabs.size() || index == s.activeTab)
        return;
    s.tabs[s.activeTab] = std::move(static_cast<ArchiveView&>(s));
    s.activeTab = index;
    static_cast<ArchiveView&>(s) = std::move(s.tabs[index]);
    s.tabs[index] = ArchiveView{};
    restore_tab_view(s);
}
void append_tab(State& s) {
    // Allocate the new slot before moving the active view, so allocation failure
    // cannot discard its metadata or temporary files.
    s.tabs.emplace_back();
    s.tabs[s.activeTab] = std::move(static_cast<ArchiveView&>(s));
    static_cast<ArchiveView&>(s) = ArchiveView{};
    s.activeTab = s.tabs.size() - 1;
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
    static_cast<ArchiveView&>(s) = ArchiveView{};
    if (s.tabs.size() > 1) {
        s.tabs.erase(s.tabs.begin() + static_cast<std::ptrdiff_t>(s.activeTab));
        s.activeTab = std::min(s.activeTab, s.tabs.size() - 1);
        static_cast<ArchiveView&>(s) = std::move(s.tabs[s.activeTab]);
        s.tabs[s.activeTab] = ArchiveView{};
    }
    restore_tab_view(s);
}
void reveal_archive(State& s) {
    if (s.current.empty())
        return;
    const auto& path = s.parents.empty() ? s.current : s.parents.front().path;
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
