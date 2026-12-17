#include "ui/jobs.hpp"
#include "ui/workspace.hpp"
#include "ui/operations.hpp"
#include <shellapi.h>
#include <algorithm>
#include <format>
#include <utility>
#include <cwchar>
namespace chaoszip::ui {
void controls(State& s) {
    const bool opened = !s.current.empty();
    EnableWindow(s.buttons[Open - Open], !s.busy);
    EnableWindow(s.buttons[Create - Open], !s.busy);
    for (int id : {Extract, Test})
        EnableWindow(s.buttons[id - Open], !s.busy && opened);
    for (int id : {Add, Remove})
        EnableWindow(s.buttons[id - Open], !s.busy && opened && s.parents.empty());
    EnableWindow(s.buttons[Cancel - Open], s.busy);
    EnableWindow(s.search, !s.busy && opened);
    EnableWindow(s.list, !s.busy);
    EnableWindow(s.tabBar, !s.busy);
    EnableWindow(s.up, !s.busy && (!s.directory.empty() || !s.parents.empty()));
    EnableWindow(s.previous, !s.busy && s.pageStart > 0);
    EnableWindow(s.next, !s.busy && s.pageStart + pageSize < s.rows.size());
    if (s.menu) {
        for (int id : {Open, Create, Appearance, HotkeySettings, NewTab, CloseTab, SingleInstance})
            EnableMenuItem(s.menu, id, MF_BYCOMMAND | (!s.busy ? MF_ENABLED : MF_GRAYED));
        for (int id : {Extract, Test, Refresh, CloseArchive, RevealArchive, ExtractSelected, ExtractAll, SelectAll,
                       CopyPaths, Properties, EnterFolder, Up, OpenEntry, OpenNested, ActivateEntry})
            EnableMenuItem(s.menu, id, MF_BYCOMMAND | (!s.busy && opened ? MF_ENABLED : MF_GRAYED));
        for (int id : {Add, Remove, Rename, NewFolder})
            EnableMenuItem(s.menu, id,
                           MF_BYCOMMAND | (!s.busy && opened && s.parents.empty() ? MF_ENABLED : MF_GRAYED));
        for (int id : {NextTab, PreviousTab})
            EnableMenuItem(s.menu, id, MF_BYCOMMAND | (!s.busy && s.tabs.size() > 1 ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.menu, PreviousPage, MF_BYCOMMAND | (!s.busy && s.pageStart > 0 ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.menu, NextPage,
                       MF_BYCOMMAND | (!s.busy && s.pageStart + pageSize < s.rows.size() ? MF_ENABLED : MF_GRAYED));
        const bool writeBack = !s.busy && opened && s.parents.empty() && s.externalCopy &&
                               s.externalCopy->archive == s.current &&
                               s.externalCopy->archiveRevision == s.currentRevision;
        EnableMenuItem(s.menu, WriteBack, MF_BYCOMMAND | (writeBack ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.menu, Cancel, MF_BYCOMMAND | (s.busy ? MF_ENABLED : MF_GRAYED));
        DrawMenuBar(s.hwnd);
    }
}
void load_pending(State& s, const fs::path& path, const ReadOptions& options,
                  const ParentArchive* parent) {
    auto stamp = revision(path);
    auto listing = chaoszip::inspect(path, s.progress, options);
    check_revision(path, stamp);
    const bool keep = (s.message == L"Updating archive" || s.message == L"Refreshing archive") && s.current == path;
    auto directory = parent ? parent->directory : keep ? s.directory : std::wstring{};
    auto query = parent ? parent->query : keep ? s.query : std::wstring{};
    auto rows = browse(listing.entries, BrowserOptions{.directory = directory,
                                                       .query = query,
                                                       .sort_column = s.sortColumn,
                                                       .descending = s.descending,
                                                       .progress = &s.progress});
    if (s.progress.cancel)
        throw std::runtime_error("Cancelled");
    s.pendingRows = std::move(rows);
    s.viewDirectory = std::move(directory);
    s.viewQuery = std::move(query);
    s.viewSort = s.sortColumn;
    s.viewDescending = s.descending;
    s.pendingView = true;
    s.pending = std::move(listing.entries);
    s.pendingFormat = std::move(listing.format);
    s.pendingPath = path;
    s.pendingRevision = stamp;
    s.pendingReady = true;
}
void start(State& s, std::wstring text, Job job) {
    if (s.busy)
        return;
    KillTimer(s.hwnd, 2);
    s.progress.reset();
    s.error.clear();
    s.done = false;
    s.pendingReady = false;
    s.pendingView = false;
    s.pendingTemp.reset();
    s.pendingExternal.clear();
    s.pendingExternalCopy.reset();
    s.transition = State::Transition::none;
    s.busy = true;
    s.message = std::move(text);
    s.sampled = std::chrono::steady_clock::now();
    s.previousRead = s.previousWrite = s.previousDone = 0;
    s.previousPhase = Phase::idle;
    s.previousUnit = ProgressUnit::unknown;
    s.readRate = s.writeRate = s.workRate = 0;
    SendMessageW(s.meter, PBM_SETPOS, 0, 0);
    SetWindowTextW(s.metrics, L"");
    controls(s);
    s.worker = std::jthread([&s, job = std::move(job)]() mutable {
        try {
            job();
        } catch (const std::exception& e) {
            s.error = wide(e.what());
        } catch (...) {
            s.error = L"Unknown error";
        }
        std::lock_guard guard(s.lock);
        s.done = true;
    });
    SetTimer(s.hwnd, 1, 100, nullptr);
}
std::wstring eta_text(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > static_cast<double>(INT64_MAX) / 2)
        return L"";
    auto n = static_cast<uint64_t>(seconds);
    return std::format(L"  ETA ~{}:{:02}:{:02}", n / 3600, (n / 60) % 60, n % 60);
}
void update_progress(State& s) {
    auto phase = s.progress.phase.load();
    auto unit = s.progress.unit.load();
    auto total = s.progress.total.load(), done = s.progress.completed.load();
    auto read = s.progress.read_bytes.load(), written = s.progress.written_bytes.load();
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration<double>(now - s.sampled).count();
    if (elapsed >= 0.5) {
        auto smooth = [](double old, double sample) { return old == 0 ? sample : 0.7 * old + 0.3 * sample; };
        s.readRate = smooth(s.readRate, static_cast<double>(read - s.previousRead) / elapsed);
        s.writeRate = smooth(s.writeRate, static_cast<double>(written - s.previousWrite) / elapsed);
        if (phase == s.previousPhase && unit == s.previousUnit && done >= s.previousDone)
            s.workRate = smooth(s.workRate, static_cast<double>(done - s.previousDone) / elapsed);
        else
            s.workRate = 0;
        s.previousRead = read;
        s.previousWrite = written;
        s.previousDone = done;
        s.previousPhase = phase;
        s.previousUnit = unit;
        s.sampled = now;
    }
    const wchar_t* label = L"Preparing";
    switch (phase) {
    case Phase::scanning:
        label = L"Detecting archive";
        break;
    case Phase::collecting:
        label = L"Collecting files";
        break;
    case Phase::listing:
        label = L"Indexing / sorting";
        break;
    case Phase::coding:
        label = s.message.c_str();
        break;
    case Phase::publishing:
        label = L"Publishing output";
        break;
    default:
        break;
    }
    std::wstring status = s.progress.cancel ? L"Cancelling…" : label;
    double fraction = total ? std::min(1.0, static_cast<double>(done) / static_cast<double>(total)) : 0;
    if (total && unit != ProgressUnit::unknown) {
        status += std::format(L"  {:.1f}%", 100 * fraction);
        if (unit == ProgressUnit::items)
            status += std::format(L"  {}/{} items", done, total);
        if (s.workRate > 0 && done < total && phase == s.previousPhase && unit == s.previousUnit)
            status += eta_text(static_cast<double>(total - done) / s.workRate);
    } else if (unit == ProgressUnit::items)
        status += std::format(L"  {} items", done);
    SendMessageW(s.meter, PBM_SETPOS, static_cast<WPARAM>(1000 * fraction), 0);
    SetWindowTextW(s.status, status.c_str());
    auto free = s.progress.free_space.load();
    auto resources = system_resources();
    auto info = std::format(L"Read {} ({})  •  Write {} ({})", display::size_text(read, s.config.size_units),
                            display::rate_text(s.readRate, s.config.size_units),
                            display::size_text(written, s.config.size_units),
                            display::rate_text(s.writeRate, s.config.size_units));
    if (free != Progress::unknown_space)
        info += L"  •  Free " + display::size_text(free, s.config.size_units);
    if (resources.total_memory)
        info += L"  •  RAM available " + display::size_text(resources.available_memory, s.config.size_units);
    SetWindowTextW(s.metrics, info.c_str());
}
// All open requests are processed by the UI thread, not the WM_COPYDATA
// callback. A busy worker or modal dialog delays the queue without losing paths.
void poll_job(State& state) {
    auto* s = &state;
    auto hwnd = s->hwnd;
        bool done;
        {
            std::lock_guard guard(s->lock);
            done = s->done;
        }
        if (done) {
            KillTimer(hwnd, 1);
            if (s->worker.joinable())
                s->worker.join();
            s->busy = false;
            if (s->closing) {
                DestroyWindow(hwnd);
                return;
            }
            if (s->error.empty()) {
                if (s->pendingReady) {
                    if (s->transition == State::Transition::nested) {
                        s->parents.push_back({s->current, s->currentFormat, s->directory, s->query});
                        s->nestedTemps.push_back(std::move(s->pendingTemp));
                    } else if (s->transition == State::Transition::parent) {
                        s->parents.pop_back();
                        s->nestedTemps.pop_back();
                    } else if (s->transition == State::Transition::normal) {
                        // Open/create publishes a new tab only after the archive
                        // has loaded successfully. Reuse the empty startup tab.
                        if (!s->current.empty())
                            append_tab(*s);
                    }
                    s->current = std::move(s->pendingPath);
                    s->currentRevision = s->pendingRevision;
                    s->currentFormat = std::move(s->pendingFormat);
                    s->entries = std::move(s->pending);
                    sync_tabs(*s);
                }
                if (s->pendingView)
                    publish_view(*s);
                else
                    SetWindowTextW(s->status, L"Completed");
                if (!s->pendingExternal.empty()) {
                    bool marked = mark_internet_zone(s->pendingExternal);
                    if (marked ||
                        MessageBoxW(
                            hwnd,
                            L"The temporary file could not be marked with Windows Internet-zone information. Open anyway?",
                            L"Open archive entry", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                        SHELLEXECUTEINFOW launch{};
                        launch.cbSize = sizeof(launch);
                        launch.hwnd = hwnd;
                        launch.lpVerb = L"open";
                        launch.lpFile = s->pendingExternal.c_str();
                        launch.nShow = SW_SHOWNORMAL;
                        if (ShellExecuteExW(&launch)) {
                            auto message = L"Temporary copy retained at " + s->pendingTemp->path.wstring();
                            s->pendingTemp->path.clear();
                            if (s->pendingExternalCopy)
                                s->externalCopy = std::move(s->pendingExternalCopy);
                            SetWindowTextW(s->status, message.c_str());
                        } else
                            MessageBoxW(hwnd, L"Windows could not open the extracted file.", L"chaos.zip",
                                        MB_ICONERROR);
                    }
                }
                if (auto warnings = s->progress.metadata_warnings.load(); warnings) {
                    auto msg = std::format(L"Completed with {} metadata restoration warnings.", warnings);
                    SetWindowTextW(s->status, msg.c_str());
                }
                s->pendingTemp.reset();
                s->pendingExternal.clear();
                s->pendingExternalCopy.reset();
            } else {
                s->pending.clear();
                s->pendingRows.clear();
                s->pendingTemp.reset();
                s->pendingExternal.clear();
                s->pendingExternalCopy.reset();
                s->resetting = true;
                SetWindowTextW(s->search, s->query.c_str());
                s->resetting = false;
                SetWindowTextW(s->status, s->progress.cancel ? L"Cancelled" : L"Operation failed");
                if (!s->progress.cancel)
                    MessageBoxW(hwnd, s->error.c_str(), L"chaos.zip", MB_ICONERROR);
            }
            SendMessageW(s->meter, PBM_SETPOS, 0, 0);
            SetWindowTextW(s->metrics, L"");
            controls(*s);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else
            update_progress(*s);
}
}
