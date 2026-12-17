#include "ui/drag_out.hpp"
#include "ui/state.hpp"
#include "ui/workspace.hpp"
#include "ui/dialogs.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include "model/export.hpp"
#include "platform/file_drag.hpp"
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>
#include <exception>
#include <memory>
#include <utility>

namespace chaoszip::ui {
namespace {
struct Transfer {
    std::unique_ptr<TemporaryDirectory> temp;
    std::exception_ptr error;
    shell::Paths files;
};
void prepare(State& s, Transfer& transfer, const model::ExportPlan& plan, const fs::path& source, const Revision& stamp,
             const std::wstring& format) {
    if (s.closing || s.task.progress().cancel)
        throw std::runtime_error("Cancelled");
    transfer.temp = temporary_directory();
    ComPtr<IProgressDialog> dialog;
    if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(dialog.GetAddressOf())))) {
        dialog->SetTitle(L"chaos.zip");
        dialog->SetLine(1, i18n::text(i18n::Text::drag_extracting), FALSE, nullptr);
        dialog->StartProgressDialog(s.window.hwnd, nullptr, PROGDLG_NORMAL | PROGDLG_AUTOTIME, nullptr);
    }
    struct StopDialog {
        IProgressDialog* dialog;
        ~StopDialog() {
            if (dialog)
                dialog->StopProgressDialog();
        }
    } stop{dialog.Get()};
    // No task timer is armed: this is the synchronous OLE data rendering
    // path. The UI thread services sent password messages while waiting.
    s.task.start([&] {
        check_revision(source, stamp);
        chaoszip::extract(source, transfer.temp->path, s.task.progress(), Conflict::fail,
                          ReadOptions{.password = prompt_for(s.window.hwnd),
                                      .indices = plan.indices,
                                      .format = format,
                                      .restore_metadata = false});
        check_revision(source, stamp);
        if (s.task.progress().cancel)
            throw std::runtime_error("Cancelled");
        for (const auto& root : plan.roots) {
            auto path = transfer.temp->path / root;
            auto attr = GetFileAttributesW(path.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
                throw std::runtime_error("Selected entry was not extracted");
            transfer.files.push_back(std::move(path));
        }
    });
    while (!s.task.ready()) {
        if (dialog) {
            if (dialog->HasUserCancelled())
                s.task.cancel();
            auto total = s.task.progress().total.load();
            auto done = s.task.progress().completed.load();
            dialog->SetProgress64(total ? std::min(done, total) : 0, total ? total : 1);
        }
        MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
        MSG message{};
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
    if (auto error = s.task.join())
        std::rethrow_exception(error);
    if (s.task.progress().cancel || s.closing)
        throw std::runtime_error("Cancelled");
}
}
void drag_out(State& s, int item) {
    if (s.busy || s.closing || item < 0 || s.workspace.active().current.empty())
        return;
    if (!(GetKeyState(VK_LBUTTON) & 0x8000))
        return;
    const auto index = s.workspace.active().pageStart + static_cast<size_t>(item);
    if (index >= s.workspace.active().rows.size())
        return;
    auto rows = selected_rows(s);
    if (rows.empty() || !(ListView_GetItemState(s.window.list, item, LVIS_SELECTED) & LVIS_SELECTED)) {
        rows.clear();
        rows.push_back(s.workspace.active().rows[index]);
    }
    const auto& view = s.workspace.active();
    const auto plan = model::export_plan(view.entries, rows);
    const auto source = view.current;
    const auto stamp = view.currentRevision;
    const auto format = view.currentFormat;
    auto transfer = std::make_shared<Transfer>();
    ComPtr<IDataObject> data;
    auto active = std::make_shared<bool>(true);
    auto hr = shell::make_file_data(
        [&s, transfer, active, plan, source, stamp, format] {
            if (!*active)
                return shell::Paths{};
            try {
                prepare(s, *transfer, plan, source, stamp, format);
                return transfer->files;
            } catch (...) {
                transfer->error = std::current_exception();
                return shell::Paths{};
            }
        },
        data.GetAddressOf());
    if (FAILED(hr))
        throw std::runtime_error("Cannot create file drag data");
    std::function<bool()> cancelledDrag = [&s] { return s.closing || s.task.progress().cancel; };
    KillTimer(s.window.hwnd, 2);
    s.task.progress().reset();
    s.busy = true;
    SetWindowTextW(s.window.status, i18n::text(i18n::Text::drag_hint));
    DWORD effect{};
    hr = shell::drag_copy(data.Get(), &effect, std::move(cancelledDrag));
    *active = false;
    data.Reset();
    const bool cancelled = s.task.progress().cancel;
    s.busy = false;
    if (s.closing) {
        DestroyWindow(s.window.hwnd);
        return;
    }
    controls(s);
    if (transfer->error && !cancelled) {
        SetWindowTextW(s.window.status, i18n::text(i18n::Text::drag_failed));
        std::rethrow_exception(transfer->error);
    }
    if (FAILED(hr))
        throw std::runtime_error("Windows could not complete the file drag");
    SetWindowTextW(s.window.status, hr == DRAGDROP_S_DROP && effect == DROPEFFECT_COPY
                                        ? i18n::text(i18n::Text::files_copied)
                                        : i18n::text(i18n::Text::drag_cancelled));
}
}
