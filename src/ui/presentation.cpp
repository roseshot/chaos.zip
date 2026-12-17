#include "ui/presentation.hpp"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <format>
#include <utility>
namespace chaoszip::ui {
std::wstring family_name(IDWriteFontFamily& family) {
    ComPtr<IDWriteLocalizedStrings> names;
    if (FAILED(family.GetFamilyNames(names.GetAddressOf())) || !names)
        return {};
    UINT32 index = 0;
    BOOL found = FALSE;
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH))
        names->FindLocaleName(locale, &index, &found);
    if (!found)
        names->FindLocaleName(L"en-us", &index, &found);
    if (!found)
        index = 0;
    UINT32 length{};
    if (FAILED(names->GetStringLength(index, &length)))
        return {};
    std::wstring name(length + 1, L'\0');
    if (FAILED(names->GetString(index, name.data(), length + 1)))
        return {};
    name.resize(length);
    return name;
}
InstalledFonts installed_fonts(State& s) {
    InstalledFonts result;
    if (!s.write)
        return result;
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(s.write->GetSystemFontCollection(collection.GetAddressOf(), TRUE)))
        return result;
    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
        ComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(i, family.GetAddressOf())))
            continue;
        auto name = family_name(*family.Get());
        if (name.empty())
            continue;
        result.all.push_back(name);
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFont1> newer;
        if (SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                   DWRITE_FONT_STYLE_NORMAL, font.GetAddressOf())) &&
            SUCCEEDED(font.As(&newer)) && newer->IsMonospacedFont())
            result.mono.push_back(std::move(name));
    }
    std::ranges::sort(result.all);
    std::ranges::sort(result.mono);
    return result;
}
std::wstring resolved_font(State& s, std::wstring_view requested, std::wstring_view fallback, bool mono = false) {
    if (!s.write)
        return std::wstring(fallback);
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(s.write->GetSystemFontCollection(collection.GetAddressOf())))
        return std::wstring(fallback);
    auto exists = [&](std::wstring_view name) {
        if (name.empty())
            return false;
        UINT32 index{};
        BOOL found = FALSE;
        auto str = std::wstring(name);
        if (FAILED(collection->FindFamilyName(str.c_str(), &index, &found)) || !found)
            return false;
        if (!mono)
            return true;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFont1> newer;
        return SUCCEEDED(collection->GetFontFamily(index, family.GetAddressOf())) &&
               SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                      DWRITE_FONT_STYLE_NORMAL, font.GetAddressOf())) &&
               SUCCEEDED(font.As(&newer)) && newer->IsMonospacedFont();
    };
    if (exists(requested))
        return std::wstring(requested);
    if (exists(fallback))
        return std::wstring(fallback);
    if (mono && exists(L"Consolas"))
        return L"Consolas";
    return mono ? L"Consolas" : L"Segoe UI";
}
D2D1_COLOR_F colorf(COLORREF color) {
    return D2D1::ColorF(GetRValue(color) / 255.f, GetGValue(color) / 255.f, GetBValue(color) / 255.f);
}
void update_fonts(State& s) {
    if (!s.list)
        return;
    s.textScale = 1.0;
    if (s.config.appearance.follow_text_scale)
        try {
            s.textScale = winrt::Windows::UI::ViewManagement::UISettings().TextScaleFactor();
        } catch (...) {
        }
    if (!std::isfinite(s.textScale) || s.textScale <= 0)
        s.textScale = 1;
    s.layoutScale = s.config.appearance.scale / 100.0 * std::max(1.0, s.textScale * s.config.appearance.ui_pt / 10.0);
    s.uiFamily = resolved_font(s, s.config.appearance.ui, L"Segoe UI");
    s.listFamily = resolved_font(s, s.config.appearance.list, s.uiFamily);
    s.monoFamily = resolved_font(s, s.config.appearance.mono, L"Cascadia Mono", true);
    s.cjkFamily = s.config.appearance.cjk.empty() ? L"" : resolved_font(s, s.config.appearance.cjk, s.listFamily);
    auto make = [&](const std::wstring& name, unsigned pt) {
        return CreateFontW(-std::max(1, static_cast<int>(std::lround(s.font_dip(pt) * s.dpi / 96.0))), 0, 0, 0,
                           FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, name.c_str());
    };
    auto ui = make(s.uiFamily, s.config.appearance.ui_pt),
         list = make(s.listFamily,
                     std::max({s.config.appearance.list_pt, s.config.appearance.mono_pt, s.config.appearance.cjk_pt})),
         mono = make(s.monoFamily, s.config.appearance.mono_pt);
    auto set = [&](HWND wnd, HFONT font) {
        SendMessageW(
            wnd, WM_SETFONT,
            reinterpret_cast<WPARAM>(font ? reinterpret_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    };
    for (auto control : s.buttons)
        set(control, ui);
    for (auto control : {s.up, s.search, s.previous, s.next, s.status, s.tabBar})
        set(control, ui);
    set(s.address, s.config.appearance.mode == ap::Mono::latin ? mono : ui);
    set(s.metrics, mono);
    set(s.list, list);
    if (auto header = ListView_GetHeader(s.list))
        set(header, ui);
    if (s.uiFont)
        DeleteObject(s.uiFont);
    if (s.listFont)
        DeleteObject(s.listFont);
    if (s.monoFont)
        DeleteObject(s.monoFont);
    s.uiFont = ui;
    s.listFont = list;
    s.monoFont = mono;
    if (s.write) {
        auto format = [&](ComPtr<IDWriteTextFormat>& target, const std::wstring& family, float size,
                          DWRITE_FONT_WEIGHT weight) {
            target.Reset();
            s.write->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, size, L"", target.GetAddressOf());
            if (target) {
                target->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                target->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        };
        format(s.title, s.uiFamily, s.font_dip(s.config.appearance.ui_pt) * 1.9f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        format(s.subtitle, s.uiFamily, s.font_dip(s.config.appearance.ui_pt), DWRITE_FONT_WEIGHT_NORMAL);
        format(s.listText, s.listFamily, s.font_dip(s.config.appearance.list_pt), DWRITE_FONT_WEIGHT_NORMAL);
        format(s.metricText, s.uiFamily, s.font_dip(s.config.appearance.ui_pt), DWRITE_FONT_WEIGHT_NORMAL);
    }
    s.dcTarget.Reset();
    InvalidateRect(s.list, nullptr, TRUE);
}
void theme(State& s) {
    HIGHCONTRASTW hc{sizeof(hc)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    try {
        auto color = winrt::Windows::UI::ViewManagement::UISettings().GetColorValue(
            winrt::Windows::UI::ViewManagement::UIColorType::Background);
        s.dark = color.R + color.G + color.B < 384;
    } catch (...) {
        s.dark = false;
    }
    s.highContrast = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    if (s.config.appearance.theme != ap::Theme::system)
        s.dark = s.config.appearance.theme == ap::Theme::dark;
    if (s.highContrast)
        s.dark = GetRValue(GetSysColor(COLOR_WINDOW)) < 128;
    BOOL dark = s.dark;
    DwmSetWindowAttribute(s.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(s.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DWM_SYSTEMBACKDROP_TYPE mica = s.highContrast ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    DwmSetWindowAttribute(s.hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &mica, sizeof(mica));
    ListView_SetBkColor(s.list, s.panel());
    ListView_SetTextBkColor(s.list, s.panel());
    ListView_SetTextColor(s.list, s.fg());
    InvalidateRect(s.hwnd, nullptr, TRUE);
    InvalidateRect(s.list, nullptr, TRUE);
    InvalidateRect(s.tabBar, nullptr, TRUE);
}
void layout(State& s) {
    RECT r{};
    GetClientRect(s.hwnd, &r);
    int w = r.right, h = r.bottom, margin = s.px(20);
    int usable = std::max(1, w - 2 * margin), gap = std::max(1, s.px(8));
    int columns = std::clamp((usable + gap) / std::max(1, s.px(82) + gap), 1, 7);
    int buttonWidth = std::max(1, (usable - (columns - 1) * gap) / columns);
    for (int i = 0; i < 7; ++i)
        MoveWindow(s.buttons[i], margin + (i % columns) * (buttonWidth + gap), s.px(86) + (i / columns) * s.px(42),
                   buttonWidth, s.px(34), TRUE);
    int navY = s.px(90) + ((6 / columns) + 1) * s.px(42);
    TabCtrl_SetItemSize(s.tabBar, s.px(168), s.px(27));
    MoveWindow(s.tabBar, margin, navY, usable, s.px(32), TRUE);
    navY += s.px(38);
    int searchWidth = std::max(1, std::min(s.px(220), usable / 3)), upWidth = std::min(s.px(60), usable / 4);
    MoveWindow(s.up, margin, navY, upWidth, s.px(30), TRUE);
    MoveWindow(s.address, margin + upWidth + gap, navY, std::max(1, usable - upWidth - searchWidth - 2 * gap), s.px(30),
               TRUE);
    MoveWindow(s.search, w - margin - searchWidth, navY, searchWidth, s.px(30), TRUE);
    int top = navY + s.px(42);
    int metricHeight = std::max(
        s.px(24),
        static_cast<int>(std::ceil(
            s.font_dip(std::max({s.config.appearance.ui_pt, s.config.appearance.mono_pt, s.config.appearance.cjk_pt})) *
            s.dpi / 96.0 * 1.45)));
    int statusHeight = std::max(s.px(26), metricHeight);
    int statusY = std::max(0, h - statusHeight - s.px(9));
    int metricY = std::max(0, statusY - metricHeight - s.px(3));
    int meterY = std::max(0, metricY - s.px(9));
    MoveWindow(s.list, margin, top, usable, std::max(1, meterY - top - s.px(7)), TRUE);
    MoveWindow(s.meter, margin, meterY, usable, s.px(5), TRUE);
    MoveWindow(s.metrics, margin, metricY, usable, metricHeight, TRUE);
    MoveWindow(s.status, margin, statusY, std::max(1, w - 2 * margin - s.px(144)), statusHeight, TRUE);
    MoveWindow(s.previous, w - margin - s.px(140), statusY, s.px(66), statusHeight, TRUE);
    MoveWindow(s.next, w - margin - s.px(70), statusY, s.px(66), statusHeight, TRUE);
    ListView_SetColumnWidth(s.list, 0, std::max(s.px(150), w - 2 * margin - s.px(420)));
    ListView_SetColumnWidth(s.list, 1, s.px(125));
    ListView_SetColumnWidth(s.list, 2, s.px(75));
    ListView_SetColumnWidth(s.list, 3, s.px(125));
    ListView_SetColumnWidth(s.list, 4, s.px(90));
    if (s.target)
        s.target->Resize(D2D1::SizeU(std::max(1, w), std::max(1, h)));
    InvalidateRect(s.hwnd, nullptr, FALSE);
}
ComPtr<IDWriteTextLayout> make_text(State& s, std::wstring_view text, IDWriteTextFormat* format, float width,
                                    float height, bool mixed, bool right = false) {
    ComPtr<IDWriteTextLayout> layout;
    if (!s.write || !format || !std::in_range<UINT32>(text.size()) || width <= 0 || height <= 0)
        return layout;
    if (FAILED(s.write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, width, height,
                                         layout.GetAddressOf())))
        return {};
    layout->SetTextAlignment(right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(s.write->CreateEllipsisTrimmingSign(format, ellipsis.GetAddressOf()))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trim, ellipsis.Get());
    }
    ComPtr<IDWriteTypography> typography;
    if (SUCCEEDED(s.write->CreateTypography(typography.GetAddressOf()))) {
        if (!s.config.appearance.ligatures) {
            for (auto tag :
                 {DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES,
                  DWRITE_FONT_FEATURE_TAG_DISCRETIONARY_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES})
                typography->AddFontFeature({tag, 0});
        }
        if (s.config.appearance.mode == ap::Mono::tabular)
            typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        layout->SetTypography(typography.Get(), {0, static_cast<UINT32>(text.size())});
    }
    if (mixed)
        for (auto run : ap::runs(text)) {
            DWRITE_TEXT_RANGE range{run.start, run.length};
            if (s.config.appearance.mode == ap::Mono::latin &&
                (run.script == ap::Script::digit || run.script == ap::Script::latin)) {
                layout->SetFontFamilyName(s.monoFamily.c_str(), range);
                layout->SetFontSize(s.font_dip(s.config.appearance.mono_pt), range);
            } else if (run.script == ap::Script::cjk) {
                if (!s.cjkFamily.empty())
                    layout->SetFontFamilyName(s.cjkFamily.c_str(), range);
                layout->SetFontSize(s.font_dip(s.config.appearance.cjk_pt), range);
            }
        }
    return layout;
}
bool draw_cell(State& s, HDC dc, RECT rect, std::wstring_view text, IDWriteTextFormat* format, COLORREF fg, COLORREF bg,
               bool right, bool fill) {
    if (rect.right <= rect.left || rect.bottom <= rect.top || !s.factory || !format)
        return false;
    if (!s.dcTarget) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(s.factory->CreateDCRenderTarget(&props, s.dcTarget.GetAddressOf())))
            return false;
        s.dcTarget->SetDpi(static_cast<float>(s.dpi), static_cast<float>(s.dpi));
    }
    if (FAILED(s.dcTarget->BindDC(dc, &rect)))
        return false;
    auto width = (rect.right - rect.left) * 96.f / s.dpi, height = (rect.bottom - rect.top) * 96.f / s.dpi;
    auto pad = std::min(5.f, width / 4);
    auto layout = make_text(s, text, format, width - 2 * pad, height, true, right);
    if (!layout)
        return false;
    auto target = s.dcTarget.Get();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(colorf(fg), brush.GetAddressOf())))
        return false;
    target->BeginDraw();
    if (fill)
        target->Clear(colorf(bg));
    target->DrawTextLayout(D2D1::Point2F(pad, 0), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (FAILED(target->EndDraw())) {
        s.dcTarget.Reset();
        return false;
    }
    return true;
}
void paint(State& s) {
    PAINTSTRUCT ps{};
    BeginPaint(s.hwnd, &ps);
    RECT r{};
    GetClientRect(s.hwnd, &r);
    if (!s.target && s.factory) {
        s.factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(s.hwnd, D2D1::SizeU(std::max(1L, r.right), std::max(1L, r.bottom))),
            s.target.GetAddressOf());
        if (s.target)
            s.target->SetDpi(static_cast<float>(s.dpi), static_cast<float>(s.dpi));
    }
    if (s.target) {
        auto t = s.target.Get();
        t->BeginDraw();
        t->Clear(colorf(s.bg()));
        ComPtr<ID2D1SolidColorBrush> brush;
        t->CreateSolidColorBrush(colorf(s.fg()), brush.GetAddressOf());
        if (brush && s.title && s.subtitle) {
            const auto width = t->GetSize().width;
            t->DrawText(L"chaos.zip", 9, s.title.Get(), D2D1::RectF(s.dip(20), s.dip(12), width - s.dip(20), s.dip(48)),
                        brush.Get());
            brush->SetColor(s.highContrast ? colorf(s.fg()) : s.dark ? D2D1::ColorF(0xB5B5B5) : D2D1::ColorF(0x555555));
            auto line = s.workspace.active().current.empty() ? std::wstring(L"Native archive manager")
                                                             : s.workspace.active().current.wstring();
            if (!s.workspace.active().parents.empty())
                line = std::format(L"{}  >  {}  (nested, read-only)",
                                   s.workspace.active().parents.front().path.filename().wstring(),
                                   s.workspace.active().current.filename().wstring());
            if (auto layout = make_text(s, line, s.subtitle.Get(), width - 2 * s.dip(20), s.dip(28), true))
                t->DrawTextLayout(D2D1::Point2F(s.dip(20), s.dip(50)), layout.Get(), brush.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (t->EndDraw() == D2DERR_RECREATE_TARGET)
            s.target.Reset();
    } else
        FillRect(ps.hdc, &ps.rcPaint, GetSysColorBrush(COLOR_WINDOW));
    EndPaint(s.hwnd, &ps);
}
}
