#include "ui/presentation.hpp"
#include "ui/workspace.hpp"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <format>
#include <utility>
namespace chaoszip::ui {
void update_fonts(State& s) {
    if (!s.window.list)
        return;
    s.render.textScale = 1.0;
    if (s.settings.values().appearance.follow_text_scale)
        try {
            s.render.textScale = winrt::Windows::UI::ViewManagement::UISettings().TextScaleFactor();
        } catch (...) {
        }
    if (!std::isfinite(s.render.textScale) || s.render.textScale <= 0)
        s.render.textScale = 1;
    s.render.fontScale = s.render.textScale * s.settings.values().appearance.scale / 100.0;
    s.render.layoutScale = s.settings.values().appearance.scale / 100.0 *
                           std::max(1.0, s.render.textScale * s.settings.values().appearance.ui_pt / 10.0);
    s.render.uiFamily = resolved_font(s.render, s.settings.values().appearance.ui, L"Segoe UI");
    s.render.listFamily = resolved_font(s.render, s.settings.values().appearance.list, s.render.uiFamily);
    s.render.monoFamily = resolved_font(s.render, s.settings.values().appearance.mono, L"Cascadia Mono", true);
    s.render.cjkFamily = s.settings.values().appearance.cjk.empty()
                             ? L""
                             : resolved_font(s.render, s.settings.values().appearance.cjk, s.render.listFamily);
    auto make = [&](const std::wstring& name, unsigned pt) {
        return CreateFontW(-std::max(1, static_cast<int>(std::lround(s.render.font_dip(pt) * s.render.dpi / 96.0))), 0,
                           0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, name.c_str());
    };
    auto ui = make(s.render.uiFamily, s.settings.values().appearance.ui_pt),
         list = make(s.render.listFamily,
                     std::max({s.settings.values().appearance.list_pt, s.settings.values().appearance.mono_pt,
                               s.settings.values().appearance.cjk_pt})),
         mono = make(s.render.monoFamily, s.settings.values().appearance.mono_pt);
    auto set = [&](HWND wnd, HFONT font) {
        SendMessageW(
            wnd, WM_SETFONT,
            reinterpret_cast<WPARAM>(font ? reinterpret_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    };
    for (auto control : s.window.buttons)
        set(control, ui);
    for (auto control :
         {s.window.up, s.window.search, s.window.previous, s.window.next, s.window.status, s.window.tabBar})
        set(control, ui);
    set(s.window.address, s.settings.values().appearance.mode == ap::Mono::latin ? mono : ui);
    set(s.window.metrics, mono);
    set(s.window.list, list);
    if (auto header = ListView_GetHeader(s.window.list))
        set(header, ui);
    s.render.uiFont.reset(ui);
    s.render.listFont.reset(list);
    s.render.monoFont.reset(mono);
    if (s.render.write) {
        auto format = [&](ComPtr<IDWriteTextFormat>& target, const std::wstring& family, float size,
                          DWRITE_FONT_WEIGHT weight) {
            target.Reset();
            s.render.write->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, size, i18n::locale_name(i18n::current()),
                                             target.GetAddressOf());
            if (target) {
                target->SetReadingDirection(i18n::rtl() ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT
                                                        : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
                target->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                target->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        };
        format(s.render.title, s.render.uiFamily, s.render.font_dip(s.settings.values().appearance.ui_pt) * 1.9f,
               DWRITE_FONT_WEIGHT_SEMI_BOLD);
        format(s.render.subtitle, s.render.uiFamily, s.render.font_dip(s.settings.values().appearance.ui_pt),
               DWRITE_FONT_WEIGHT_NORMAL);
        format(s.render.listText, s.render.listFamily, s.render.font_dip(s.settings.values().appearance.list_pt),
               DWRITE_FONT_WEIGHT_NORMAL);
        format(s.render.metricText, s.render.uiFamily, s.render.font_dip(s.settings.values().appearance.ui_pt),
               DWRITE_FONT_WEIGHT_NORMAL);
    }
    s.render.dcTarget.Reset();
    InvalidateRect(s.window.list, nullptr, TRUE);
}
void theme(State& s) {
    HIGHCONTRASTW hc{sizeof(hc)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    try {
        auto color = winrt::Windows::UI::ViewManagement::UISettings().GetColorValue(
            winrt::Windows::UI::ViewManagement::UIColorType::Background);
        s.render.dark = color.R + color.G + color.B < 384;
    } catch (...) {
        s.render.dark = false;
    }
    s.render.highContrast = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    if (s.settings.values().appearance.theme != ap::Theme::system)
        s.render.dark = s.settings.values().appearance.theme == ap::Theme::dark;
    if (s.render.highContrast)
        s.render.dark = GetRValue(GetSysColor(COLOR_WINDOW)) < 128;
    BOOL dark = s.render.dark;
    DwmSetWindowAttribute(s.window.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(s.window.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DWM_SYSTEMBACKDROP_TYPE mica = s.render.highContrast ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    DwmSetWindowAttribute(s.window.hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &mica, sizeof(mica));
    ListView_SetBkColor(s.window.list, s.render.panel());
    ListView_SetTextBkColor(s.window.list, s.render.panel());
    ListView_SetTextColor(s.window.list, s.render.fg());
    InvalidateRect(s.window.hwnd, nullptr, TRUE);
    InvalidateRect(s.window.list, nullptr, TRUE);
    InvalidateRect(s.window.tabBar, nullptr, TRUE);
}
void layout(State& s) {
    RECT r{};
    GetClientRect(s.window.hwnd, &r);
    int w = r.right, h = r.bottom, margin = s.render.px(20);
    int usable = std::max(1, w - 2 * margin), gap = std::max(1, s.render.px(8));
    int minimumButton = s.render.px(82);
    int pageWidth = s.render.px(66);
    int upMinimum = s.render.px(60);
    if (HDC dc = GetDC(s.window.hwnd)) {
        auto previousFont = s.render.uiFont.get() ? SelectObject(dc, s.render.uiFont.get()) : nullptr;
        const auto measured = [&](HWND control) {
            const int length = GetWindowTextLengthW(control);
            std::wstring caption(static_cast<size_t>(length) + 1, L'\0');
            GetWindowTextW(control, caption.data(), length + 1);
            SIZE size{};
            GetTextExtentPoint32W(dc, caption.data(), length, &size);
            return static_cast<int>(size.cx) + s.render.px(20);
        };
        for (auto button : s.window.buttons)
            minimumButton = std::max(minimumButton, measured(button));
        pageWidth = std::max({pageWidth, measured(s.window.previous), measured(s.window.next)});
        upMinimum = std::max(upMinimum, measured(s.window.up));
        if (previousFont)
            SelectObject(dc, previousFont);
        ReleaseDC(s.window.hwnd, dc);
    }
    int columns = std::clamp((usable + gap) / std::max(1, minimumButton + gap), 1, 7);
    int buttonWidth = std::max(1, (usable - (columns - 1) * gap) / columns);
    for (int i = 0; i < 7; ++i)
        MoveWindow(s.window.buttons[i], margin + (i % columns) * (buttonWidth + gap),
                   s.render.px(86) + (i / columns) * s.render.px(42), buttonWidth, s.render.px(34), TRUE);
    int navY = s.render.px(90) + ((6 / columns) + 1) * s.render.px(42);
    TabCtrl_SetItemSize(s.window.tabBar, s.render.px(168), s.render.px(27));
    MoveWindow(s.window.tabBar, margin, navY, usable, s.render.px(32), TRUE);
    navY += s.render.px(38);
    int searchWidth = std::max(1, std::min(s.render.px(220), usable / 3)),
        upWidth = std::min(upMinimum, usable / 4);
    MoveWindow(s.window.up, margin, navY, upWidth, s.render.px(30), TRUE);
    MoveWindow(s.window.address, margin + upWidth + gap, navY, std::max(1, usable - upWidth - searchWidth - 2 * gap),
               s.render.px(30), TRUE);
    MoveWindow(s.window.search, w - margin - searchWidth, navY, searchWidth, s.render.px(30), TRUE);
    int top = navY + s.render.px(42);
    int metricHeight =
        std::max(s.render.px(24),
                 static_cast<int>(std::ceil(s.render.font_dip(std::max({s.settings.values().appearance.ui_pt,
                                                                        s.settings.values().appearance.mono_pt,
                                                                        s.settings.values().appearance.cjk_pt})) *
                                            s.render.dpi / 96.0 * 1.45)));
    int statusHeight = std::max(s.render.px(26), metricHeight);
    int statusY = std::max(0, h - statusHeight - s.render.px(9));
    int metricY = std::max(0, statusY - metricHeight - s.render.px(3));
    int meterY = std::max(0, metricY - s.render.px(9));
    MoveWindow(s.window.list, margin, top, usable, std::max(1, meterY - top - s.render.px(7)), TRUE);
    MoveWindow(s.window.meter, margin, meterY, usable, s.render.px(5), TRUE);
    MoveWindow(s.window.metrics, margin, metricY, usable, metricHeight, TRUE);
    pageWidth = std::min(pageWidth, std::max(1, usable / 3));
    MoveWindow(s.window.status, margin, statusY, std::max(1, usable - 2 * pageWidth - 2 * gap), statusHeight, TRUE);
    MoveWindow(s.window.previous, w - margin - 2 * pageWidth - gap, statusY, pageWidth, statusHeight, TRUE);
    MoveWindow(s.window.next, w - margin - pageWidth, statusY, pageWidth, statusHeight, TRUE);
    ListView_SetColumnWidth(s.window.list, 0, std::max(s.render.px(150), w - 2 * margin - s.render.px(420)));
    ListView_SetColumnWidth(s.window.list, 1, s.render.px(125));
    ListView_SetColumnWidth(s.window.list, 2, s.render.px(75));
    ListView_SetColumnWidth(s.window.list, 3, s.render.px(125));
    ListView_SetColumnWidth(s.window.list, 4, s.render.px(90));
    if (s.render.target)
        s.render.target->Resize(D2D1::SizeU(std::max(1, w), std::max(1, h)));
    InvalidateRect(s.window.hwnd, nullptr, FALSE);
}
void paint(State& s) {
    PAINTSTRUCT ps{};
    BeginPaint(s.window.hwnd, &ps);
    RECT r{};
    GetClientRect(s.window.hwnd, &r);
    if (!s.render.target && s.render.factory) {
        s.render.factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(s.window.hwnd, D2D1::SizeU(std::max(1L, r.right), std::max(1L, r.bottom))),
            s.render.target.GetAddressOf());
        if (s.render.target)
            s.render.target->SetDpi(static_cast<float>(s.render.dpi), static_cast<float>(s.render.dpi));
    }
    if (s.render.target) {
        auto t = s.render.target.Get();
        t->BeginDraw();
        t->Clear(colorf(s.render.bg()));
        ComPtr<ID2D1SolidColorBrush> brush;
        t->CreateSolidColorBrush(colorf(s.render.fg()), brush.GetAddressOf());
        if (brush && s.render.title && s.render.subtitle) {
            const auto width = t->GetSize().width;
            t->DrawText(L"chaos.zip", 9, s.render.title.Get(),
                        D2D1::RectF(s.render.dip(20), s.render.dip(12), width - s.render.dip(20), s.render.dip(48)),
                        brush.Get());
            brush->SetColor(s.render.highContrast ? colorf(s.render.fg())
                            : s.render.dark       ? D2D1::ColorF(0xB5B5B5)
                                                  : D2D1::ColorF(0x555555));
            auto line = s.workspace.active().current.empty() ? std::wstring(i18n::text(i18n::Text::subtitle))
                                                             : s.workspace.active().current.wstring();
            if (!s.workspace.active().parents.empty())
                line = i18n::format(i18n::Text::nested_summary,
                                    s.workspace.active().parents.front().path.filename().wstring(),
                                    s.workspace.active().current.filename().wstring());
            if (auto layout = make_text(s.render, s.settings.values().appearance, line, s.render.subtitle.Get(),
                                        width - 2 * s.render.dip(20), s.render.dip(28), true))
                t->DrawTextLayout(D2D1::Point2F(s.render.dip(20), s.render.dip(50)), layout.Get(), brush.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (t->EndDraw() == D2DERR_RECREATE_TARGET)
            s.render.target.Reset();
    } else
        FillRect(ps.hdc, &ps.rcPaint, GetSysColorBrush(COLOR_WINDOW));
    EndPaint(s.window.hwnd, &ps);
}
bool draw_control(State& s, const DRAWITEMSTRUCT& item) {
    const auto* d = &item;
    if (d->CtlType == ODT_TAB && d->hwndItem == s.window.tabBar && d->itemID < s.workspace.count()) {
        const bool selected = d->itemID == s.workspace.active_index();
        auto fill = selected ? (s.render.highContrast ? GetSysColor(COLOR_HIGHLIGHT)
                                : s.render.dark       ? RGB(53, 71, 95)
                                                      : RGB(219, 233, 251))
                             : s.render.panel();
        auto fg = selected && s.render.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : s.render.fg();
        const auto text = tab_title(s.workspace.view(d->itemID));
        auto brush = CreateSolidBrush(fill);
        FillRect(d->hDC, &d->rcItem, brush);
        DeleteObject(brush);
        auto previous = SelectObject(d->hDC, s.render.uiFont.get() ? reinterpret_cast<HGDIOBJ>(s.render.uiFont.get())
                                                                   : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, fg);
        RECT rect = d->rcItem;
        InflateRect(&rect, -s.render.px(6), -2);
        DrawTextW(d->hDC, text.c_str(), -1, &rect,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | (i18n::rtl() ? DT_RTLREADING | DT_RIGHT : 0) |
                      DT_NOPREFIX);
        SelectObject(d->hDC, previous);
        if (d->itemState & ODS_FOCUS)
            DrawFocusRect(d->hDC, &rect);
        return true;
    }
    if (d->CtlType == ODT_STATIC && (d->hwndItem == s.window.status || d->hwndItem == s.window.metrics)) {
        auto length = GetWindowTextLengthW(d->hwndItem);
        std::wstring text(length + 1, L'\0');
        GetWindowTextW(d->hwndItem, text.data(), length + 1);
        text.resize(length);
        if (!draw_cell(s.render, s.settings.values().appearance, d->hDC, d->rcItem, text, s.render.metricText.Get(),
                       s.render.fg(), s.render.bg())) {
            auto brush = CreateSolidBrush(s.render.bg());
            FillRect(d->hDC, &d->rcItem, brush);
            DeleteObject(brush);
            SetTextColor(d->hDC, s.render.fg());
            SetBkMode(d->hDC, TRANSPARENT);
            auto rect = d->rcItem;
            DrawTextW(d->hDC, text.c_str(), -1, &rect,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | (i18n::rtl() ? DT_RTLREADING | DT_RIGHT : 0));
        }
        return true;
    }
    if (d->CtlType != ODT_BUTTON)
        return false;
    auto r = d->rcItem;
    bool disabled = (d->itemState & ODS_DISABLED) != 0;
    COLORREF fill = s.render.highContrast ? GetSysColor(COLOR_BTNFACE)
                    : disabled
                        ? s.render.panel()
                        : (d->CtlID == Extract ? (s.render.dark ? RGB(153, 197, 255) : RGB(0, 95, 184))
                                               : (d->itemState & ODS_SELECTED ? RGB(125, 125, 125) : s.render.panel()));
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, s.render.dark ? RGB(85, 85, 85) : RGB(205, 205, 205));
    auto oldb = SelectObject(d->hDC, b), oldp = SelectObject(d->hDC, p);
    RoundRect(d->hDC, r.left, r.top, r.right, r.bottom, s.render.px(8), s.render.px(8));
    SelectObject(d->hDC, oldb);
    SelectObject(d->hDC, oldp);
    DeleteObject(b);
    DeleteObject(p);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, s.render.highContrast ? GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_BTNTEXT)
                         : disabled ? RGB(125, 125, 125)
                                    : (d->CtlID == Extract ? (s.render.dark ? RGB(20, 44, 71) : RGB(255, 255, 255))
                                                           : s.render.fg()));
    wchar_t text[64]{};
    GetWindowTextW(d->hwndItem, text, 64);
    auto oldFont = SelectObject(d->hDC, s.render.uiFont.get() ? reinterpret_cast<HGDIOBJ>(s.render.uiFont.get())
                                                              : GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(d->hDC, text, -1, &r,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | (i18n::rtl() ? DT_RTLREADING : 0));
    SelectObject(d->hDC, oldFont);
    if (d->itemState & ODS_FOCUS) {
        InflateRect(&r, -3, -3);
        DrawFocusRect(d->hDC, &r);
    }
    return true;
}

}
