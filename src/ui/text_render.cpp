#include "ui/text_render.hpp"
#include <algorithm>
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
InstalledFonts installed_fonts(RenderResources& render) {
    InstalledFonts result;
    if (!render.write)
        return result;
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(render.write->GetSystemFontCollection(collection.GetAddressOf(), TRUE)))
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
std::wstring resolved_font(RenderResources& render, std::wstring_view requested, std::wstring_view fallback,
                           bool mono) {
    if (!render.write)
        return std::wstring(fallback);
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(render.write->GetSystemFontCollection(collection.GetAddressOf())))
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
ComPtr<IDWriteTextLayout> make_text(RenderResources& render, const ap::Preferences& prefs, std::wstring_view text,
                                    IDWriteTextFormat* format, float width, float height, bool mixed, bool right) {
    ComPtr<IDWriteTextLayout> layout;
    if (!render.write || !format || !std::in_range<UINT32>(text.size()) || width <= 0 || height <= 0)
        return layout;
    if (FAILED(render.write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, width, height,
                                              layout.GetAddressOf())))
        return {};
    const bool rtl = format->GetReadingDirection() == DWRITE_READING_DIRECTION_RIGHT_TO_LEFT;
    layout->SetTextAlignment(right && !rtl ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(render.write->CreateEllipsisTrimmingSign(format, ellipsis.GetAddressOf()))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trim, ellipsis.Get());
    }
    ComPtr<IDWriteTypography> typography;
    if (SUCCEEDED(render.write->CreateTypography(typography.GetAddressOf()))) {
        if (!prefs.ligatures) {
            for (auto tag :
                 {DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES,
                  DWRITE_FONT_FEATURE_TAG_DISCRETIONARY_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES})
                typography->AddFontFeature({tag, 0});
        }
        if (prefs.mode == ap::Mono::tabular)
            typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        layout->SetTypography(typography.Get(), {0, static_cast<UINT32>(text.size())});
    }
    if (mixed)
        for (auto run : ap::runs(text)) {
            DWRITE_TEXT_RANGE range{run.start, run.length};
            if (prefs.mode == ap::Mono::latin && (run.script == ap::Script::digit || run.script == ap::Script::latin)) {
                layout->SetFontFamilyName(render.monoFamily.c_str(), range);
                layout->SetFontSize(render.font_dip(prefs.mono_pt), range);
            } else if (run.script == ap::Script::cjk) {
                if (!render.cjkFamily.empty())
                    layout->SetFontFamilyName(render.cjkFamily.c_str(), range);
                layout->SetFontSize(render.font_dip(prefs.cjk_pt), range);
            }
        }
    return layout;
}
bool draw_cell(RenderResources& render, const ap::Preferences& prefs, HDC dc, RECT rect, std::wstring_view text,
               IDWriteTextFormat* format, COLORREF fg, COLORREF bg, bool right, bool fill) {
    if (rect.right <= rect.left || rect.bottom <= rect.top || !render.factory || !format)
        return false;
    if (!render.dcTarget) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(render.factory->CreateDCRenderTarget(&props, render.dcTarget.GetAddressOf())))
            return false;
        render.dcTarget->SetDpi(static_cast<float>(render.dpi), static_cast<float>(render.dpi));
    }
    if (FAILED(render.dcTarget->BindDC(dc, &rect)))
        return false;
    auto width = (rect.right - rect.left) * 96.f / render.dpi, height = (rect.bottom - rect.top) * 96.f / render.dpi;
    auto pad = std::min(5.f, width / 4);
    auto layout = make_text(render, prefs, text, format, width - 2 * pad, height, true, right);
    if (!layout)
        return false;
    auto target = render.dcTarget.Get();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(colorf(fg), brush.GetAddressOf())))
        return false;
    target->BeginDraw();
    if (fill)
        target->Clear(colorf(bg));
    target->DrawTextLayout(D2D1::Point2F(pad, 0), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (FAILED(target->EndDraw())) {
        render.dcTarget.Reset();
        return false;
    }
    return true;
}
}
