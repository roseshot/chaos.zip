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
    const bool opened = !s.workspace.active().current.empty();
    EnableWindow(s.window.buttons[Open - Open], !s.busy);
    EnableWindow(s.window.buttons[Create - Open], !s.busy);
    for (int id : {Extract, Test})
        EnableWindow(s.window.buttons[id - Open], !s.busy && opened);
    for (int id : {Add, Remove})
        EnableWindow(s.window.buttons[id - Open], !s.busy && opened && s.workspace.active().parents.empty());
    EnableWindow(s.window.buttons[Cancel - Open], s.busy);
    EnableWindow(s.window.search, !s.busy && opened);
    EnableWindow(s.window.list, !s.busy);
    EnableWindow(s.window.tabBar, !s.busy);
    EnableWindow(s.window.up,
                 !s.busy && (!s.workspace.active().directory.empty() || !s.workspace.active().parents.empty()));
    EnableWindow(s.window.previous, !s.busy && s.workspace.active().pageStart > 0);
    EnableWindow(s.window.next,
                 !s.busy && s.workspace.active().pageStart + pageSize < s.workspace.active().rows.size());
    if (s.window.menu) {
        for (int id : {Open, Create, Appearance, HotkeySettings, NewTab, CloseTab, SingleInstance, ShellSettings})
            EnableMenuItem(s.window.menu, id, MF_BYCOMMAND | (!s.busy ? MF_ENABLED : MF_GRAYED));
        for (int id : {Extract, Test, Refresh, CloseArchive, RevealArchive, ExtractSelected, ExtractAll, SelectAll,
                       CopyPaths, Properties, EnterFolder, Up, OpenEntry, OpenNested, ActivateEntry})
            EnableMenuItem(s.window.menu, id, MF_BYCOMMAND | (!s.busy && opened ? MF_ENABLED : MF_GRAYED));
        for (int id : {Add, Remove, Rename, NewFolder})
            EnableMenuItem(s.window.menu, id,
                           MF_BYCOMMAND |
                               (!s.busy && opened && s.workspace.active().parents.empty() ? MF_ENABLED : MF_GRAYED));
        for (int id : {NextTab, PreviousTab})
            EnableMenuItem(s.window.menu, id,
                           MF_BYCOMMAND | (!s.busy && s.workspace.count() > 1 ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.window.menu, PreviousPage,
                       MF_BYCOMMAND | (!s.busy && s.workspace.active().pageStart > 0 ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.window.menu, NextPage,
                       MF_BYCOMMAND |
                           (!s.busy && s.workspace.active().pageStart + pageSize < s.workspace.active().rows.size()
                                ? MF_ENABLED
                                : MF_GRAYED));
        const bool writeBack =
            !s.busy && opened && s.workspace.active().parents.empty() && s.workspace.active().externalCopy &&
            s.workspace.active().externalCopy->archive == s.workspace.active().current &&
            s.workspace.active().externalCopy->archiveRevision == s.workspace.active().currentRevision;
        EnableMenuItem(s.window.menu, WriteBack, MF_BYCOMMAND | (writeBack ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(s.window.menu, Cancel, MF_BYCOMMAND | (s.busy ? MF_ENABLED : MF_GRAYED));
        DrawMenuBar(s.window.hwnd);
    }
}
void load_pending(State& s, const fs::path& path, const ReadOptions& options, ViewPolicy policy,
                  const ParentArchive* parent) {
    auto listing = chaoszip::inspect(path, s.task.progress(), options);
    check_revision(listing.revision);
    const bool keep = policy == ViewPolicy::retain && s.workspace.active().current == path;
    auto directory = parent ? parent->directory : keep ? s.workspace.active().directory : std::wstring{};
    auto query = parent ? parent->query : keep ? s.workspace.active().query : std::wstring{};
    ArchiveIndex contents(std::move(listing.entries), &s.task.progress());
    auto rows = browse(contents, BrowserOptions{.directory = directory,
                                                       .query = query,
                                                       .sort_column = s.workspace.active().sortColumn,
                                                       .descending = s.workspace.active().descending,
                                                       .progress = &s.task.progress()});
    if (s.task.progress().cancel)
        throw i18n::Error(i18n::Text::cancelled);
    check_revision(listing.revision);
    s.result.pendingRows = std::move(rows);
    s.result.viewDirectory = std::move(directory);
    s.result.viewQuery = std::move(query);
    s.result.viewSort = s.workspace.active().sortColumn;
    s.result.viewDescending = s.workspace.active().descending;
    s.result.pendingView = true;
    s.result.pendingContents = std::move(contents);
    s.result.pendingFormat = std::move(listing.format);
    s.result.pendingPath = path;
    s.result.pendingRevision = std::move(listing.revision);
    s.result.pendingReady = true;
}
void start(State& s, std::wstring text, Job job) {
    if (s.busy)
        return;
    KillTimer(s.window.hwnd, 2);
    s.result = PendingResult{};
    s.telemetry = TransferSample{};
    s.message = std::move(text);
    s.telemetry.sampled = std::chrono::steady_clock::now();
    if (!SetTimer(s.window.hwnd, 1, 100, nullptr))
        throw i18n::Error(i18n::Text::err_schedule);
    try {
        s.task.start(std::move(job));
    } catch (...) {
        KillTimer(s.window.hwnd, 1);
        throw;
    }
    s.busy = true;
    SendMessageW(s.window.meter, PBM_SETPOS, 0, 0);
    SetWindowTextW(s.window.metrics, L"");
    controls(s);
}
std::wstring eta_text(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > static_cast<double>(INT64_MAX) / 2)
        return L"";
    auto n = static_cast<uint64_t>(seconds);
    return i18n::format(i18n::Text::eta, n / 3600, (n / 60) % 60, n % 60);
}
void update_progress(State& s) {
    auto phase = s.task.progress().phase.load();
    auto unit = s.task.progress().unit.load();
    auto total = s.task.progress().total.load(), done = s.task.progress().completed.load();
    auto read = s.task.progress().read_bytes.load(), written = s.task.progress().written_bytes.load();
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration<double>(now - s.telemetry.sampled).count();
    if (elapsed >= 0.5) {
        auto smooth = [](double old, double sample) { return old == 0 ? sample : 0.7 * old + 0.3 * sample; };
        s.telemetry.readRate =
            smooth(s.telemetry.readRate, static_cast<double>(read - s.telemetry.previousRead) / elapsed);
        s.telemetry.writeRate =
            smooth(s.telemetry.writeRate, static_cast<double>(written - s.telemetry.previousWrite) / elapsed);
        if (phase == s.telemetry.previousPhase && unit == s.telemetry.previousUnit && done >= s.telemetry.previousDone)
            s.telemetry.workRate =
                smooth(s.telemetry.workRate, static_cast<double>(done - s.telemetry.previousDone) / elapsed);
        else
            s.telemetry.workRate = 0;
        s.telemetry.previousRead = read;
        s.telemetry.previousWrite = written;
        s.telemetry.previousDone = done;
        s.telemetry.previousPhase = phase;
        s.telemetry.previousUnit = unit;
        s.telemetry.sampled = now;
    }
    const wchar_t* label = i18n::text(i18n::Text::preparing);
    switch (phase) {
    case Phase::scanning:
        label = i18n::text(i18n::Text::detecting);
        break;
    case Phase::collecting:
        label = i18n::text(i18n::Text::collecting);
        break;
    case Phase::listing:
        label = i18n::text(i18n::Text::indexing);
        break;
    case Phase::coding:
        label = s.message.c_str();
        break;
    case Phase::publishing:
        label = i18n::text(i18n::Text::publishing);
        break;
    default:
        break;
    }
    std::wstring status = s.task.progress().cancel ? i18n::text(i18n::Text::cancelling) : label;
    double fraction = total ? std::min(1.0, static_cast<double>(done) / static_cast<double>(total)) : 0;
    if (total && unit != ProgressUnit::unknown) {
        status += std::format(L"  {:.1f}%", 100 * fraction);
        if (unit == ProgressUnit::items)
            status += i18n::format(i18n::Text::items_total, done, total);
        if (s.telemetry.workRate > 0 && done < total && phase == s.telemetry.previousPhase &&
            unit == s.telemetry.previousUnit)
            status += eta_text(static_cast<double>(total - done) / s.telemetry.workRate);
    } else if (unit == ProgressUnit::items)
        status += i18n::format(i18n::Text::items_count, done);
    SendMessageW(s.window.meter, PBM_SETPOS, static_cast<WPARAM>(1000 * fraction), 0);
    SetWindowTextW(s.window.status, status.c_str());
    auto free = s.task.progress().free_space.load();
    auto resources = system_resources();
    auto info = i18n::format(i18n::Text::transfer, display::size_text(read, s.settings.values().size_units),
                             display::rate_text(s.telemetry.readRate, s.settings.values().size_units),
                             display::size_text(written, s.settings.values().size_units),
                             display::rate_text(s.telemetry.writeRate, s.settings.values().size_units));
    if (free != Progress::unknown_space)
        info += i18n::text(i18n::Text::free_prefix) + display::size_text(free, s.settings.values().size_units);
    if (resources.total_memory)
        info += i18n::text(i18n::Text::ram_prefix) +
                display::size_text(resources.available_memory, s.settings.values().size_units);
    SetWindowTextW(s.window.metrics, info.c_str());
}
// All open requests are processed by the UI thread, not the WM_COPYDATA
// callback. A busy worker or modal dialog delays the queue without losing paths.
void poll_job(State& state) {
    auto* s = &state;
    auto hwnd = s->window.hwnd;
    if (!s->busy)
        return;
    if (s->task.ready()) {
        KillTimer(hwnd, 1);
        const auto error = s->task.join();
        if (s->closing) {
            DestroyWindow(hwnd);
            return;
        }
        if (!error) {
            if (s->result.pendingReady) {
                if (s->result.transition == PendingResult::Transition::nested) {
                    s->workspace.active().parents.reserve(s->workspace.active().parents.size() + 1);
                    s->workspace.active().nestedTemps.reserve(s->workspace.active().nestedTemps.size() + 1);
                    s->workspace.active().parents.push_back(
                        {s->workspace.active().current, s->workspace.active().currentFormat,
                         s->workspace.active().directory, s->workspace.active().query});
                    s->workspace.active().nestedTemps.push_back(std::move(s->result.pendingTemp));
                } else if (s->result.transition == PendingResult::Transition::parent) {
                    s->workspace.active().parents.pop_back();
                    s->workspace.active().nestedTemps.pop_back();
                } else if (s->result.transition == PendingResult::Transition::normal) {
                    // Open/create publishes a new tab only after the archive
                    // has loaded successfully. Reuse the empty startup tab.
                    if (!s->workspace.active().current.empty())
                        append_tab(*s);
                }
                s->workspace.active().current = std::move(s->result.pendingPath);
                s->workspace.active().currentRevision = std::move(s->result.pendingRevision);
                s->workspace.active().currentFormat = std::move(s->result.pendingFormat);
                s->workspace.active().contents = std::move(s->result.pendingContents);
            }
            if (s->result.pendingView)
                publish_view(*s);
            else
                SetWindowTextW(s->window.status, s->result.completionMessage.empty()
                                                     ? i18n::text(i18n::Text::completed)
                                                     : s->result.completionMessage.c_str());
            if (s->result.pendingReady)
                sync_tabs(*s);
            if (!s->result.pendingExternal.empty()) {
                bool marked = mark_internet_zone(s->result.pendingExternal);
                if (marked ||
                    i18n::message_box(hwnd, i18n::text(i18n::Text::zone_warning), i18n::text(i18n::Text::open_entry),
                                      MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                    SHELLEXECUTEINFOW launch{};
                    launch.cbSize = sizeof(launch);
                    launch.hwnd = hwnd;
                    launch.lpVerb = L"open";
                    launch.lpFile = s->result.pendingExternal.c_str();
                    launch.nShow = SW_SHOWNORMAL;
                    if (ShellExecuteExW(&launch)) {
                        auto message = i18n::text(i18n::Text::temp_retained) + s->result.pendingTemp->path.wstring();
                        s->result.pendingTemp->path.clear();
                        if (s->result.pendingExternalCopy)
                            s->workspace.active().externalCopy = std::move(s->result.pendingExternalCopy);
                        SetWindowTextW(s->window.status, message.c_str());
                    } else
                        i18n::message_box(hwnd, i18n::text(i18n::Text::external_open_failed), L"chaos.zip",
                                          MB_ICONERROR);
                }
            }
            if (auto warnings = s->task.progress().metadata_warnings.load(); warnings) {
                auto msg = i18n::format(i18n::Text::metadata_warning, warnings);
                SetWindowTextW(s->window.status, msg.c_str());
            }
            s->result.pendingTemp.reset();
            s->result.pendingExternal.clear();
            s->result.pendingExternalCopy.reset();
        } else {
            s->result.pendingContents = ArchiveIndex{};
            s->result.pendingRows.clear();
            s->result.pendingTemp.reset();
            s->result.pendingExternal.clear();
            s->result.pendingExternalCopy.reset();
            s->resetting = true;
            SetWindowTextW(s->window.search, s->workspace.active().query.c_str());
            s->resetting = false;
            SetWindowTextW(s->window.status, s->task.progress().cancel ? i18n::text(i18n::Text::cancelled)
                                                                       : i18n::text(i18n::Text::operation_failed));
            if (!s->task.progress().cancel) {
                try {
                    std::rethrow_exception(error);
                } catch (const std::exception& e) {
                    i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
                } catch (...) {
                    i18n::message_box(hwnd, i18n::text(i18n::Text::unknown_error), L"chaos.zip", MB_ICONERROR);
                }
            }
        }
        s->busy = false;
        if (s->closing) {
            DestroyWindow(hwnd);
            return;
        }
        SendMessageW(s->window.meter, PBM_SETPOS, 0, 0);
        SetWindowTextW(s->window.metrics, L"");
        controls(*s);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (s->task.running())
        update_progress(*s);
}
}
