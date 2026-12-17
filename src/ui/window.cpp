#include "ui/window.hpp"
#include "ui/presentation.hpp"
#include "ui/dialogs.hpp"
#include "ui/commands.hpp"
#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include "ui/operations.hpp"
#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <utility>
namespace chaoszip::ui {
void drain_requests(State& s) {
    if (s.busy || s.closing || !IsWindowEnabled(s.hwnd) || s.openRequests.empty())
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
        s->hwnd = hwnd;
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
    case WM_CREATE: {
        s->dpi = GetDpiForWindow(hwnd);
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, s->factory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(s->write.GetAddressOf()));
        constexpr std::array names{L"Open", L"Create", L"Add", L"Remove", L"Extract", L"Test", L"Cancel"};
        for (int i = 0; i < std::ssize(names); ++i) {
            s->buttons[i] =
                CreateWindowW(L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(Open + i)), nullptr, nullptr);
        }
        s->tabBar =
            CreateWindowW(WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TCS_SINGLELINE | TCS_OWNERDRAWFIXED,
                          0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(TabStrip), nullptr, nullptr);
        if (!s->tabBar)
            return -1;
        s->up = CreateWindowW(L"BUTTON", L"Up", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                              reinterpret_cast<HMENU>(Up), nullptr, nullptr);
        s->address =
            CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"\\", WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL, 0,
                            0, 0, 0, hwnd, reinterpret_cast<HMENU>(Address), nullptr, nullptr);
        s->search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(Search), nullptr, nullptr);
        SendMessageW(s->search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search this folder"));
        s->list = CreateWindowExW(0, WC_LISTVIEWW, L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS |
                                      LVS_SHAREIMAGELISTS,
                                  0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(Entries), nullptr, nullptr);
        ListView_SetExtendedListViewStyle(s->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        constexpr std::array cols{L"Name", L"Size", L"Type", L"Packed", L"Encrypted"};
        for (int i = 0; i < std::ssize(cols); ++i) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = const_cast<wchar_t*>(cols[i]);
            c.cx = 100;
            ListView_InsertColumn(s->list, i, &c);
        }
        refresh_file_images(*s);
        update_size_headers(*s);
        s->status = CreateWindowW(L"STATIC", s->message.c_str(), WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                                  reinterpret_cast<HMENU>(Status), nullptr, nullptr);
        s->meter = CreateWindowW(PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 0, 0, 0, hwnd, nullptr,
                                 nullptr, nullptr);
        SendMessageW(s->meter, PBM_SETRANGE32, 0, 1000);
        s->metrics = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 0, 0, hwnd, nullptr,
                                   nullptr, nullptr);
        SendMessageW(s->metrics, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        s->previous = CreateWindowW(L"BUTTON", L"Previous", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                                    reinterpret_cast<HMENU>(PreviousPage), nullptr, nullptr);
        s->next = CreateWindowW(L"BUTTON", L"Next", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                                reinterpret_cast<HMENU>(NextPage), nullptr, nullptr);
        EnableWindow(s->previous, FALSE);
        EnableWindow(s->next, FALSE);
        for (auto c : s->buttons)
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        for (auto c : {s->up, s->address, s->search, s->previous, s->next})
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SendMessageW(s->list, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SendMessageW(s->status, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        s->menu = make_menu();
        if (!s->singleInstance)
            ModifyMenuW(GetSubMenu(s->menu, 0), NewTab, MF_BYCOMMAND | MF_STRING, NewTab, L"New window");
        CheckMenuItem(s->menu, SingleInstance, MF_BYCOMMAND | (s->config.single_instance ? MF_CHECKED : MF_UNCHECKED));
        update_shortcut_labels(*s, s->menu);
        SetMenu(hwnd, s->menu);
        DragAcceptFiles(hwnd, TRUE);
        update_fonts(*s);
        theme(*s);
        sync_tabs(*s);
        controls(*s);
        layout(*s);
        return 0;
    }
    case WM_SIZE:
        layout(*s);
        return 0;
    case WM_DPICHANGED: {
        s->dpi = HIWORD(wp);
        s->target.Reset();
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
        m->ptMinTrackSize = {std::min<LONG>(s->px(620), std::max<LONG>(320, work.right - work.left)),
                             std::min<LONG>(s->px(420), std::max<LONG>(240, work.bottom - work.top))};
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
        if (s->list) {
            update_fonts(*s);
            theme(*s);
            layout(*s);
        }
        return 0;
    case WM_CTLCOLORSTATIC: {
        auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, s->fg());
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
    }
    case WM_DRAWITEM: {
        auto* d = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (d->CtlType == ODT_TAB && d->hwndItem == s->tabBar && d->itemID < s->workspace.count()) {
            const bool selected = d->itemID == s->workspace.active_index();
            auto fill = selected ? (s->highContrast ? GetSysColor(COLOR_HIGHLIGHT)
                                    : s->dark       ? RGB(53, 71, 95)
                                                    : RGB(219, 233, 251))
                                 : s->panel();
            auto fg = selected && s->highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : s->fg();
            const auto text = tab_title(s->workspace.view(d->itemID));
            auto brush = CreateSolidBrush(fill);
            FillRect(d->hDC, &d->rcItem, brush);
            DeleteObject(brush);
            auto previous = SelectObject(d->hDC, s->uiFont ? reinterpret_cast<HGDIOBJ>(s->uiFont)
                                                           : GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(d->hDC, TRANSPARENT);
            SetTextColor(d->hDC, fg);
            RECT rect = d->rcItem;
            InflateRect(&rect, -s->px(6), -2);
            DrawTextW(d->hDC, text.c_str(), -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(d->hDC, previous);
            if (d->itemState & ODS_FOCUS)
                DrawFocusRect(d->hDC, &rect);
            return TRUE;
        }
        if (d->CtlType == ODT_STATIC && (d->hwndItem == s->status || d->hwndItem == s->metrics)) {
            auto length = GetWindowTextLengthW(d->hwndItem);
            std::wstring text(length + 1, L'\0');
            GetWindowTextW(d->hwndItem, text.data(), length + 1);
            text.resize(length);
            if (!draw_cell(*s, d->hDC, d->rcItem, text, s->metricText.Get(), s->fg(), s->bg())) {
                auto brush = CreateSolidBrush(s->bg());
                FillRect(d->hDC, &d->rcItem, brush);
                DeleteObject(brush);
                SetTextColor(d->hDC, s->fg());
                SetBkMode(d->hDC, TRANSPARENT);
                auto rect = d->rcItem;
                DrawTextW(d->hDC, text.c_str(), -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
            return TRUE;
        }
        if (d->CtlType != ODT_BUTTON)
            break;
        auto r = d->rcItem;
        bool disabled = (d->itemState & ODS_DISABLED) != 0;
        COLORREF fill = s->highContrast ? GetSysColor(COLOR_BTNFACE)
                        : disabled
                            ? s->panel()
                            : (d->CtlID == Extract ? (s->dark ? RGB(153, 197, 255) : RGB(0, 95, 184))
                                                   : (d->itemState & ODS_SELECTED ? RGB(125, 125, 125) : s->panel()));
        HBRUSH b = CreateSolidBrush(fill);
        HPEN p = CreatePen(PS_SOLID, 1, s->dark ? RGB(85, 85, 85) : RGB(205, 205, 205));
        auto oldb = SelectObject(d->hDC, b), oldp = SelectObject(d->hDC, p);
        RoundRect(d->hDC, r.left, r.top, r.right, r.bottom, s->px(8), s->px(8));
        SelectObject(d->hDC, oldb);
        SelectObject(d->hDC, oldp);
        DeleteObject(b);
        DeleteObject(p);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, s->highContrast ? GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_BTNTEXT)
                             : disabled
                                 ? RGB(125, 125, 125)
                                 : (d->CtlID == Extract ? (s->dark ? RGB(20, 44, 71) : RGB(255, 255, 255)) : s->fg()));
        wchar_t text[64]{};
        GetWindowTextW(d->hwndItem, text, 64);
        auto oldFont =
            SelectObject(d->hDC, s->uiFont ? reinterpret_cast<HGDIOBJ>(s->uiFont) : GetStockObject(DEFAULT_GUI_FONT));
        DrawTextW(d->hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(d->hDC, oldFont);
        if (d->itemState & ODS_FOCUS) {
            InflateRect(&r, -3, -3);
            DrawFocusRect(d->hDC, &r);
        }
        return TRUE;
    }
    case WM_COMMAND:
        try {
            if (LOWORD(wp) == Search) {
                if (HIWORD(wp) == EN_CHANGE && !s->resetting && !s->busy && s->search) {
                    SetTimer(hwnd, 2, 250, nullptr);
                }
                return 0;
            }
            command(*s, LOWORD(wp));
        } catch (const std::exception& e) {
            MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
        }
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp) == s->list) {
            try {
                context_menu(*s, lp);
            } catch (const std::exception& e) {
                MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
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
            MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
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
                    auto index = TabCtrl_GetCurSel(s->tabBar);
                    if (index >= 0)
                        switch_tab(*s, static_cast<size_t>(index));
                } catch (const std::exception& e) {
                    sync_tabs(*s);
                    MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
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
                MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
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
                    MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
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
            MessageBoxW(hwnd, L"Close and discard pending archive open requests?", L"chaos.zip",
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
