#include "ui/window_controls.hpp"
#include "ui/state.hpp"
#include "ui/presentation.hpp"
#include "ui/workspace.hpp"
#include "ui/jobs.hpp"
#include <shellapi.h>
#include <algorithm>
#include <stdexcept>
namespace chaoszip::ui {
bool WindowControls::complete() const noexcept {
    return hwnd && list && status && previous && next && up && address && search && meter && metrics && tabBar &&
           std::ranges::all_of(buttons, [](HWND child) { return child != nullptr; });
}
void create_controls(State& s) {
    auto hwnd = s.window.hwnd;
    s.render.initialize(GetDpiForWindow(hwnd));
    const bool rtl = i18n::rtl();
    const DWORD mirror = rtl ? WS_EX_LAYOUTRTL | WS_EX_RTLREADING : 0;
    const std::array names{i18n::text(i18n::Text::open),    i18n::text(i18n::Text::create),
                           i18n::text(i18n::Text::add),     i18n::text(i18n::Text::remove),
                           i18n::text(i18n::Text::extract), i18n::text(i18n::Text::test),
                           i18n::text(i18n::Text::cancel)};
    for (int i = 0; i < std::ssize(names); ++i) {
        s.window.buttons[i] =
            CreateWindowW(L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(Open + i)), nullptr, nullptr);
    }
    s.window.tabBar =
        CreateWindowExW(mirror, WC_TABCONTROLW, L"",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | TCS_SINGLELINE | (rtl ? 0 : TCS_OWNERDRAWFIXED), 0, 0, 0,
                        0, hwnd, reinterpret_cast<HMENU>(TabStrip), nullptr, nullptr);
    s.window.up =
        CreateWindowW(L"BUTTON", i18n::text(i18n::Text::up), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0,
                      0, hwnd, reinterpret_cast<HMENU>(Up), nullptr, nullptr);
    s.window.address =
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"\\", WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL, 0, 0, 0,
                        0, hwnd, reinterpret_cast<HMENU>(Address), nullptr, nullptr);
    s.window.search = CreateWindowExW(WS_EX_CLIENTEDGE | (rtl ? WS_EX_RTLREADING : 0), L"EDIT", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (rtl ? ES_RIGHT : 0), 0, 0,
                                      0, 0, hwnd, reinterpret_cast<HMENU>(Search), nullptr, nullptr);
    SendMessageW(s.window.search, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(i18n::text(i18n::Text::search_folder)));
    s.window.list = CreateWindowExW(mirror, WC_LISTVIEWW, L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
                                        LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
                                    0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(Entries), nullptr, nullptr);
    ListView_SetExtendedListViewStyle(s.window.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    const std::array cols{i18n::text(i18n::Text::name), i18n::text(i18n::Text::size), i18n::text(i18n::Text::type),
                          i18n::text(i18n::Text::packed), i18n::text(i18n::Text::encrypted)};
    for (int i = 0; i < std::ssize(cols); ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(cols[i]);
        c.cx = 100;
        ListView_InsertColumn(s.window.list, i, &c);
    }
    s.window.status = CreateWindowW(L"STATIC", s.message.c_str(), WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 0, 0,
                                    hwnd, reinterpret_cast<HMENU>(Status), nullptr, nullptr);
    s.window.meter = CreateWindowExW(mirror, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 0, 0, 0, hwnd,
                                     nullptr, nullptr, nullptr);
    SendMessageW(s.window.meter, PBM_SETRANGE32, 0, 1000);
    s.window.metrics = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 0, 0, hwnd, nullptr,
                                     nullptr, nullptr);
    SendMessageW(s.window.metrics, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    s.window.previous = CreateWindowW(L"BUTTON", i18n::text(i18n::Text::previous), WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                      0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(PreviousPage), nullptr, nullptr);
    s.window.next = CreateWindowW(L"BUTTON", i18n::text(i18n::Text::next), WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0,
                                  0, hwnd, reinterpret_cast<HMENU>(NextPage), nullptr, nullptr);
    EnableWindow(s.window.previous, FALSE);
    EnableWindow(s.window.next, FALSE);
    for (auto c : s.window.buttons)
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    for (auto c : {s.window.up, s.window.address, s.window.search, s.window.previous, s.window.next})
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(s.window.list, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(s.window.status, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    if (!s.window.complete())
        throw std::runtime_error("Cannot create native window controls");
    refresh_file_images(s);
    update_size_headers(s);
    struct MenuGuard {
        HMENU value;
        ~MenuGuard() {
            if (value)
                DestroyMenu(value);
        }
    } menu{make_menu()};
    if (!menu.value)
        throw std::runtime_error("Cannot create main menu");
    if (!s.singleInstance)
        ModifyMenuW(GetSubMenu(menu.value, 0), NewTab, MF_BYCOMMAND | MF_STRING, NewTab,
                    i18n::text(i18n::Text::new_window));
    CheckMenuItem(menu.value, SingleInstance,
                  MF_BYCOMMAND | (s.settings.values().single_instance ? MF_CHECKED : MF_UNCHECKED));
    update_language_check(menu.value, s.settings.values().language);
    update_shortcut_labels(s, menu.value);
    if (!SetMenu(hwnd, menu.value))
        throw std::runtime_error("Cannot attach main menu");
    s.window.menu = menu.value;
    menu.value = nullptr; // Ownership transferred to the parent window.
    DragAcceptFiles(hwnd, TRUE);
    update_fonts(s);
    theme(s);
    sync_tabs(s);
    controls(s);
    layout(s);
}
}
