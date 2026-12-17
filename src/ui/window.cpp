#include "ui/window.hpp"
#include "ui/presentation.hpp"
#include "ui/dialogs.hpp"
#include "ui/commands.hpp"
#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include "ui/drag_out.hpp"
#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <utility>
namespace chaoszip::ui {
void drain_requests(State& s) {
    if (s.busy || s.closing || !IsWindowEnabled(s.window.hwnd) || s.openRequests.empty())
        return;
    auto request = std::move(s.openRequests.front());
    s.openRequests.pop_front();
    if (request.paths.empty())
        return;
    if (request.paths.size() == 1 && fs::is_regular_file(request.paths.front())) {
        open_archive(s, std::move(request.paths.front()), std::move(request.format));
    } else if (request.format.empty() && std::ranges::all_of(request.paths, [](const auto& path) {
                   std::error_code ec;
                   return fs::is_regular_file(path, ec);
               })) {
        // Multiple archives opened through Explorer/CLI are independent opens.
        for (auto it = request.paths.rbegin(); it != request.paths.rend(); ++it)
            s.openRequests.push_front(inst::Request{{}, {std::move(*it)}});
    } else {
        dropped(s, std::move(request.paths));
    }
}
inst::Request startup_request() {
    int argc{};
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        throw std::runtime_error("Cannot read command line");
    struct Free {
        LPWSTR* argv;
        ~Free() {
            LocalFree(argv);
        }
    } free{argv};
    inst::Request request;
    int first = 1;
    if (argc >= 2 && std::wstring_view(argv[1]) == L"--open-format") {
        if (argc != 4)
            throw std::runtime_error("Invalid archive format argument");
        request.format = argv[2];
        first = 3;
    }
    for (int index = first; index < argc; ++index)
        request.paths.push_back(fs::absolute(argv[index]).lexically_normal());
    return request;
}
LRESULT CALLBACK wnd(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        s = static_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        s->window.hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
    }
    if (!s)
        return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_COPYDATA: {
        if (!s->singleInstance || !s->coordinator || s->closing || !lp)
            return FALSE;
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (data->dwData != inst::copydata_tag || !data->lpData || !data->cbData || data->cbData % sizeof(wchar_t) != 0)
            return FALSE;
        try {
            // Copy data while the synchronous message is live. Treat it solely
            // as untrusted paths; never accept commands, passwords or pointers.
            std::vector<wchar_t> payload(data->cbData / sizeof(wchar_t));
            memcpy(payload.data(), data->lpData, data->cbData);
            auto request = inst::decode(payload);
            if (!request)
                return FALSE;
            if (!request->paths.empty()) {
                if (!SetTimer(hwnd, 3, 150, nullptr))
                    return FALSE;
                s->openRequests.push_back(std::move(*request));
            }
            if (IsIconic(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            return TRUE;
        } catch (...) {
            return FALSE;
        }
    }
    case requestPassword: {
        auto* value = reinterpret_cast<std::optional<std::wstring>*>(lp);
        if (value && !s->task.progress().cancel)
            *value = ask_password(hwnd);
        if (value && !*value)
            s->task.progress().cancel = true;
        return 0;
    }
    case WM_CREATE:
        try {
            create_controls(*s);
            return 0;
        } catch (const std::exception& e) {
            i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
            return -1;
        }
    case WM_SIZE:
        if (s->window.complete())
            layout(*s);
        return 0;
    case WM_DPICHANGED: {
        s->render.change_dpi(HIWORD(wp));
        update_fonts(*s);
        auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout(*s);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* m = reinterpret_cast<MINMAXINFO*>(lp);
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        m->ptMinTrackSize = {std::min<LONG>(s->render.px(620), std::max<LONG>(320, work.right - work.left)),
                             std::min<LONG>(s->render.px(420), std::max<LONG>(240, work.bottom - work.top))};
        return 0;
    }
    case WM_PAINT:
        paint(*s);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case textScaleChanged:
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_FONTCHANGE:
        if (s->window.complete()) {
            update_fonts(*s);
            theme(*s);
            layout(*s);
        }
        return 0;
    case WM_CTLCOLORSTATIC: {
        auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, s->render.fg());
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
    }
    case WM_DRAWITEM:
        if (lp && draw_control(*s, *reinterpret_cast<const DRAWITEMSTRUCT*>(lp)))
            return TRUE;
        break;
    case WM_COMMAND:
        try {
            if (LOWORD(wp) == Search) {
                if (HIWORD(wp) == EN_CHANGE && !s->resetting && !s->busy && s->window.search) {
                    SetTimer(hwnd, 2, 250, nullptr);
                }
                return 0;
            }
            command(*s, LOWORD(wp));
        } catch (const std::exception& e) {
            i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        }
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp) == s->window.list) {
            try {
                context_menu(*s, lp);
            } catch (const std::exception& e) {
                i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
            }
            return 0;
        }
        break;
    case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(wp);
        struct Finish {
            HDROP h;
            ~Finish() {
                DragFinish(h);
            }
        } finish{drop};
        try {
            std::vector<fs::path> paths;
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            paths.reserve(count);
            for (UINT i = 0; i < count; ++i) {
                UINT n = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring path(n + 1, L'\0');
                DragQueryFileW(drop, i, path.data(), n + 1);
                path.resize(n);
                if (!path.empty())
                    paths.emplace_back(std::move(path));
            }
            dropped(*s, std::move(paths));
        } catch (const std::exception& e) {
            i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        }
        return 0;
    }
    case WM_NOTIFY: {
        auto* h = reinterpret_cast<NMHDR*>(lp);
        if (h->idFrom == TabStrip) {
            if (h->code == TCN_SELCHANGING)
                return s->busy ? TRUE : FALSE;
            if (h->code == TCN_SELCHANGE) {
                try {
                    auto index = TabCtrl_GetCurSel(s->window.tabBar);
                    if (index >= 0)
                        switch_tab(*s, static_cast<size_t>(index));
                } catch (const std::exception& e) {
                    sync_tabs(*s);
                    i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
                }
                return 0;
            }
        }
        if (h->idFrom == Entries && h->code == NM_CUSTOMDRAW) {
            try {
                return draw_list(*s, *reinterpret_cast<NMLVCUSTOMDRAW*>(lp));
            } catch (...) {
                return CDRF_DODEFAULT;
            }
        }
        if (h->idFrom == Entries && h->code == LVN_BEGINDRAG && !s->busy) {
            try {
                drag_out(*s, reinterpret_cast<NMLISTVIEW*>(lp)->iItem);
            } catch (const std::exception& e) {
                i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
            }
            return 0;
        }
        if (h->idFrom == Entries && h->code == LVN_COLUMNCLICK && !s->busy) {
            auto column = reinterpret_cast<NMLISTVIEW*>(lp)->iSubItem;
            rebuild(*s, s->workspace.active().directory, read_edit(hwnd, Search), column,
                    s->workspace.active().sortColumn == column ? !s->workspace.active().descending : false);
            return 0;
        }
        if (h->idFrom == Entries && h->code == NM_CLICK && !s->busy) {
            if (size_cell(*s, *reinterpret_cast<NMITEMACTIVATE*>(lp)))
                toggle_size_units(*s);
            return 0;
        }
        if (h->idFrom == Entries && h->code == NM_DBLCLK) {
            const auto& click = *reinterpret_cast<NMITEMACTIVATE*>(lp);
            if (!size_cell(*s, click))
                open_folder(*s, click.iItem);
            return 0;
        }
        if (h->idFrom == Entries && h->code == LVN_GETDISPINFOW) {
            auto* d = reinterpret_cast<NMLVDISPINFOW*>(lp);
            auto i = d->item.iItem;
            if (i >= 0 &&
                s->workspace.active().pageStart + static_cast<size_t>(i) < s->workspace.active().rows.size()) {
                auto index = s->workspace.active().pageStart + static_cast<size_t>(i);
                try {
                    if ((d->item.mask & LVIF_TEXT) && d->item.pszText && d->item.cchTextMax > 0) {
                        auto text = cell_text(*s, index, d->item.iSubItem);
                        lstrcpynW(d->item.pszText, text.c_str(), d->item.cchTextMax);
                    }
                    if (d->item.mask & LVIF_IMAGE)
                        d->item.iImage = row_image(*s, index);
                } catch (...) {
                    if ((d->item.mask & LVIF_TEXT) && d->item.pszText && d->item.cchTextMax > 0)
                        d->item.pszText[0] = L'\0';
                    if (d->item.mask & LVIF_IMAGE)
                        d->item.iImage = I_IMAGENONE;
                }
            }
            return 0;
        }
        break;
    }
    case WM_TIMER: {
        if (wp == 3) {
            try {
                drain_requests(*s);
            } catch (const std::exception& e) {
                i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
            }
            if (s->openRequests.empty())
                KillTimer(hwnd, 3);
            return 0;
        }
        if (wp == 2) {
            KillTimer(hwnd, 2);
            if (!s->busy) {
                try {
                    rebuild(*s, s->workspace.active().directory, read_edit(hwnd, Search),
                            s->workspace.active().sortColumn, s->workspace.active().descending);
                } catch (const std::exception& e) {
                    i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
                }
            }
            return 0;
        }
        if (wp != 1)
            break;
        poll_job(*s);
        return 0;
    }
    case WM_CLOSE:
        if (!s->closing && !s->openRequests.empty() &&
            i18n::message_box(hwnd, i18n::text(i18n::Text::close_pending), L"chaos.zip",
                              MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return 0;
        s->openRequests.clear();
        if (s->busy) {
            s->closing = true;
            s->task.progress().cancel = true;
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_DESTROY:
        s->task.cancel();
        if (s->coordinator)
            s->coordinator->unpublish(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}
