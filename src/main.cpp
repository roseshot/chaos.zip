#include "archive.hpp"
#include "browser.hpp"
#include "config.hpp"
#include "security.hpp"
#include "size_text.hpp"
#include "instance.hpp"
#include "dialogs.h"
#include <Windows.h>
#include <windowsx.h>
#include <cstring>
#include <CommCtrl.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite_1.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winternl.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <thread>
#include <mutex>
#include <stdexcept>
#include <format>
#include <array>
#include <utility>
#include <chrono>
#include <limits>
#include <cmath>
#include <cwchar>
#include <deque>
#include <unordered_map>

using Microsoft::WRL::ComPtr;
using namespace chaoszip;
namespace ap = chaoszip::appearance;
namespace hk = chaoszip::hotkeys;
namespace cfg = chaoszip::config;
namespace inst = chaoszip::instance;
namespace {
enum {
    Open = 100,
    Create,
    Add,
    Remove,
    Extract,
    Test,
    Cancel,
    Entries,
    Status,
    PreviousPage,
    NextPage,
    Up,
    Address,
    Search,
    Refresh,
    CloseArchive,
    Rename,
    NewFolder,
    ExtractSelected,
    ExtractAll,
    SelectAll,
    CopyPaths,
    Properties,
    EnterFolder,
    ExitApp,
    OpenEntry,
    OpenNested,
    Appearance,
    HotkeySettings,
    ActivateEntry,
    WriteBack,
    TabStrip,
    NewTab,
    CloseTab,
    NextTab,
    PreviousTab,
    RevealArchive,
    SingleInstance
};
constexpr std::array<int, hk::count> shortcutCommands{
    Open,      Create,     CloseArchive, Add,        Remove,       Extract,     ExtractSelected, ExtractAll,
    Test,      Cancel,     Rename,       NewFolder,  Refresh,      Up,          ActivateEntry,   SelectAll,
    CopyPaths, Properties, OpenEntry,    OpenNested, PreviousPage, NextPage,    Appearance,      HotkeySettings,
    ExitApp,   WriteBack,  NewTab,       CloseTab,   NextTab,      PreviousTab, RevealArchive,   SingleInstance};
constexpr size_t action_index(hk::Action action) {
    return static_cast<size_t>(action);
}
struct Revision {
    uintmax_t size{};
    fs::file_time_type modified{};
    auto operator==(const Revision&) const -> bool = default;
};
Revision revision(const fs::path& path) {
    return {fs::file_size(path), fs::last_write_time(path)};
}
void check_revision(const fs::path& path, const Revision& expected) {
    if (revision(path) != expected)
        throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
}
struct ParentArchive {
    fs::path path;
    std::wstring format, directory, query;
};
struct ExternalCopy {
    fs::path archive, disk;
    Revision archiveRevision;
    uint32_t index{};
    std::wstring entryPath, format;
};
struct TemporaryDirectory {
    fs::path path;
    explicit TemporaryDirectory(fs::path value) : path(std::move(value)) {}
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    ~TemporaryDirectory() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};
// One independently owned view, including its nested archive lifetimes.
struct ArchiveView {
    fs::path current;
    std::vector<ParentArchive> parents;
    std::vector<std::unique_ptr<TemporaryDirectory>> nestedTemps;
    std::optional<ExternalCopy> externalCopy;
    std::vector<Entry> entries;
    std::vector<BrowserRow> rows;
    std::wstring directory, query, currentFormat;
    Revision currentRevision{};
    int sortColumn = 0;
    bool descending = false;
    size_t pageStart = 0;
};
struct State : ArchiveView {
    HWND hwnd{}, list{}, status{}, previous{}, next{}, up{}, address{}, search{}, meter{}, metrics{}, tabBar{};
    // The active view lives in the base object. Only inactive slots hold their data.
    std::vector<ArchiveView> tabs = std::vector<ArchiveView>(1);
    size_t activeTab = 0;
    HMENU menu{};
    std::array<HWND, 7> buttons{};
    UINT dpi = 96;
    bool dark = false, busy = false, done = false, closing = false, highContrast = false;
    cfg::Settings config;
    fs::path configPath, executable;
    bool configLoadFailed = false, singleInstance = false;
    std::unique_ptr<inst::Coordinator> coordinator;
    std::deque<inst::Request> openRequests;
    double textScale = 1.0, layoutScale = 1.0;
    std::wstring uiFamily, listFamily, monoFamily, cjkFamily;
    HFONT uiFont{}, listFont{}, monoFont{};
    HIMAGELIST shellImages{}; // Borrowed from the Shell; never destroy.
    int folderImage = -1, genericImage = -1;
    std::unordered_map<std::wstring, int> fileImages;
    ~State() {
        if (uiFont)
            DeleteObject(uiFont);
        if (listFont)
            DeleteObject(listFont);
        if (monoFont)
            DeleteObject(monoFont);
    }
    fs::path pendingPath;
    std::unique_ptr<TemporaryDirectory> pendingTemp;
    fs::path pendingExternal;
    std::optional<ExternalCopy> pendingExternalCopy;
    enum class Transition { none, normal, nested, parent } transition = Transition::none;
    std::vector<Entry> pending;
    std::vector<BrowserRow> pendingRows;
    bool pendingView = false;
    std::wstring viewDirectory, viewQuery;
    int viewSort = 0;
    bool viewDescending = false;
    std::chrono::steady_clock::time_point sampled{};
    uint64_t previousRead{}, previousWrite{}, previousDone{};
    Phase previousPhase = Phase::idle;
    ProgressUnit previousUnit = ProgressUnit::unknown;
    double readRate{}, writeRate{}, workRate{};
    bool resetting = false, pendingReady = false;
    Revision pendingRevision{};
    std::wstring pendingFormat;
    std::wstring message = L"Open an archive or create a new one.";
    std::wstring error;
    Progress progress;
    std::jthread worker;
    std::mutex lock;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> title, subtitle, listText, metricText;
    ComPtr<ID2D1DCRenderTarget> dcTarget;
    int px(int n) const {
        return static_cast<int>(std::lround(n * layoutScale * dpi / 96.0));
    }
    float dip(double n) const {
        return static_cast<float>(n * layoutScale);
    }
    float font_dip(unsigned pt) const {
        return static_cast<float>(pt * (96.0 / 72.0) * textScale * config.appearance.scale / 100.0);
    }
    COLORREF fg() const {
        return highContrast ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(238, 238, 238) : RGB(28, 28, 28);
    }
    COLORREF bg() const {
        return highContrast ? GetSysColor(COLOR_WINDOW) : dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
    }
    COLORREF panel() const {
        return highContrast ? GetSysColor(COLOR_WINDOW) : dark ? RGB(40, 40, 40) : RGB(255, 255, 255);
    }
};
std::wstring wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0)
        return L"Operation failed";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    w.pop_back();
    return w;
}
bool supported() {
    using Fn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    RTL_OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    return fn && fn(&v) == 0 && v.dwMajorVersion >= 10 && v.dwBuildNumber >= 26200;
}
struct InstalledFonts {
    std::vector<std::wstring> all, mono;
};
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
               bool right = false, bool fill = true) {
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
std::wstring cell_text(const State& s, size_t index, int column) {
    if (index >= s.rows.size())
        return {};
    const auto& row = s.rows[index];
    const Entry* e = row.index ? &s.entries[*row.index] : nullptr;
    switch (column) {
    case 0:
        return row.name;
    case 1:
        return e && !row.directory ? display::size_text(e->size, s.config.size_units) : L"";
    case 2:
        return row.directory ? L"Folder" : L"File";
    case 3:
        return e && !row.directory ? display::size_text(e->packed, s.config.size_units) : L"";
    case 4:
        return e && e->encrypted ? L"Yes" : L"";
    default:
        return {};
    }
}
bool size_cell(const State& s, const NMITEMACTIVATE& click) {
    if (click.iItem < 0 || (click.iSubItem != 1 && click.iSubItem != 3))
        return false;
    const auto index = s.pageStart + static_cast<size_t>(click.iItem);
    return index < s.rows.size() && !s.rows[index].directory && s.rows[index].index.has_value();
}
void update_size_headers(State& s) {
    const bool decimal = s.config.size_units == display::UnitSystem::si;
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT;
    column.pszText = const_cast<wchar_t*>(decimal ? L"Size (SI)" : L"Size (IEC)");
    ListView_SetColumn(s.list, 1, &column);
    column.pszText = const_cast<wchar_t*>(decimal ? L"Packed (SI)" : L"Packed (IEC)");
    ListView_SetColumn(s.list, 3, &column);
}
void toggle_size_units(State& s) {
    s.config.size_units =
        s.config.size_units == display::UnitSystem::iec ? display::UnitSystem::si : display::UnitSystem::iec;
    update_size_headers(s);
    InvalidateRect(s.list, nullptr, TRUE);
    try {
        if (s.configPath.empty())
            throw std::runtime_error("No portable configuration path");
        cfg::save_section(s.configPath, s.config, cfg::Section::size_units);
    } catch (...) {
        SetWindowTextW(s.status, L"Size units changed for this session; could not save configuration.");
    }
}
// Query only synthetic names and attributes, never archive-controlled paths
// or extracted files. The system owns the shared image list.
int shell_image(State& s, const wchar_t* name, DWORD attributes) {
    SHFILEINFOW info{};
    auto images = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(
        name, attributes, &info, sizeof(info), SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON));
    if (!images)
        return -1;
    if (!s.shellImages) {
        s.shellImages = images;
        ListView_SetImageList(s.list, images, LVSIL_SMALL);
    }
    return images == s.shellImages ? info.iIcon : -1;
}
void refresh_file_images(State& s) {
    s.fileImages.clear();
    s.genericImage = shell_image(s, L"file", FILE_ATTRIBUTE_NORMAL);
    s.folderImage = shell_image(s, L"folder", FILE_ATTRIBUTE_DIRECTORY);
}
int row_image(State& s, size_t index) {
    if (index >= s.rows.size())
        return -1;
    const auto& row = s.rows[index];
    if (row.directory)
        return s.folderImage;
    auto name = std::wstring_view(row.name);
    auto slash = name.find_last_of(L"\\/");
    if (slash != name.npos)
        name.remove_prefix(slash + 1);
    auto dot = name.find_last_of(L'.');
    if (dot == name.npos || dot == 0 || dot + 1 == name.size())
        return s.genericImage;
    auto extension = name.substr(dot);
    // SHGetFileInfo's path argument is MAX_PATH-limited. Reject characters
    // that could turn the synthetic name into a path or alternate stream.
    if (extension.size() >= MAX_PATH - 5 || extension.find_first_of(L"\\/:*?\"<>|") != extension.npos ||
        std::ranges::any_of(extension, [](wchar_t c) { return c < 32; }))
        return s.genericImage;
    std::wstring key(extension);
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    if (auto found = s.fileImages.find(key); found != s.fileImages.end())
        return found->second;
    auto synthetic = L"file" + key;
    auto image = shell_image(s, synthetic.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (image < 0)
        image = s.genericImage;
    s.fileImages.emplace(std::move(key), image);
    return image;
}
void draw_file_image(State& s, HDC dc, RECT rect, int image, COLORREF background) {
    auto brush = CreateSolidBrush(background);
    if (brush) {
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
    if (!s.shellImages || image < 0)
        return;
    int size = std::min(
        {s.px(18), static_cast<int>(rect.bottom - rect.top) - 2, static_cast<int>(rect.right - rect.left) - 2});
    if (size <= 0)
        return;
    auto icon = ImageList_GetIcon(s.shellImages, image, ILD_TRANSPARENT);
    if (!icon)
        return;
    DrawIconEx(dc, rect.left + (rect.right - rect.left - size) / 2, rect.top + (rect.bottom - rect.top - size) / 2,
               icon, size, size, 0, nullptr, DI_NORMAL);
    DestroyIcon(icon);
}
LRESULT draw_list(State& s, NMLVCUSTOMDRAW& draw) {
    switch (draw.nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
        return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
        auto index = static_cast<int>(draw.nmcd.dwItemSpec);
        if (index < 0)
            return CDRF_DODEFAULT;
        RECT rect{};
        if (!ListView_GetSubItemRect(s.list, index, draw.iSubItem, LVIR_BOUNDS, &rect))
            return CDRF_DODEFAULT;
        if (draw.iSubItem == 0) {
            RECT column{};
            auto header = ListView_GetHeader(s.list);
            if (header && Header_GetItemRect(header, 0, &column)) {
                MapWindowPoints(header, s.list, reinterpret_cast<POINT*>(&column), 2);
                rect.left = column.left;
                rect.right = column.right;
            }
        }
        const auto selected = (ListView_GetItemState(s.list, index, LVIS_SELECTED) & LVIS_SELECTED) != 0;
        auto fg = selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : s.fg(),
             bg = selected ? GetSysColor(COLOR_HIGHLIGHT) : s.panel();
        auto rowIndex = s.pageStart + static_cast<size_t>(index);
        auto text = cell_text(s, rowIndex, draw.iSubItem);
        auto textRect = rect;
        int image = draw.iSubItem == 0 ? row_image(s, rowIndex) : -1;
        if (image >= 0 && s.shellImages)
            textRect.left = std::min(textRect.right, textRect.left + s.px(26));
        if (draw_cell(s, draw.nmcd.hdc, textRect, text, s.listText.Get(), fg, bg,
                      draw.iSubItem == 1 || draw.iSubItem == 3)) {
            if (image >= 0 && s.shellImages) {
                auto iconRect = rect;
                iconRect.right = textRect.left;
                draw_file_image(s, draw.nmcd.hdc, iconRect, image, bg);
            }
            if (draw.iSubItem == 0 && (draw.nmcd.uItemState & CDIS_FOCUS) && GetFocus() == s.list)
                DrawFocusRect(draw.nmcd.hdc, &rect);
            return CDRF_SKIPDEFAULT;
        }
        draw.clrText = fg;
        draw.clrTextBk = bg;
        return CDRF_DODEFAULT;
    }
    default:
        return CDRF_DODEFAULT;
    }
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
            auto line = s.current.empty() ? std::wstring(L"Native archive manager") : s.current.wstring();
            if (!s.parents.empty())
                line = std::format(L"{}  >  {}  (nested, read-only)", s.parents.front().path.filename().wstring(),
                                   s.current.filename().wstring());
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
std::vector<fs::path> select_files(HWND hwnd, bool multi, bool folder = false) {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.GetAddressOf()))))
        return {};
    FILEOPENDIALOGOPTIONS o{};
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST) |
                  (multi ? FOS_ALLOWMULTISELECT : 0));
    if (FAILED(d->Show(hwnd)))
        return {};
    ComPtr<IShellItemArray> a;
    if (FAILED(d->GetResults(a.GetAddressOf())))
        return {};
    DWORD n{};
    a->GetCount(&n);
    std::vector<fs::path> paths;
    for (DWORD i = 0; i < n; ++i) {
        ComPtr<IShellItem> item;
        if (FAILED(a->GetItemAt(i, item.GetAddressOf())))
            continue;
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            paths.emplace_back(p);
            CoTaskMemFree(p);
        }
    }
    return paths;
}
constexpr UINT requestPassword = WM_APP + 1;
constexpr UINT textScaleChanged = WM_APP + 2;
std::wstring read_edit(HWND dlg, int id) {
    HWND edit = GetDlgItem(dlg, id);
    int count = GetWindowTextLengthW(edit);
    std::wstring value(static_cast<size_t>(count) + 1, L'\0');
    GetWindowTextW(edit, value.data(), count + 1);
    value.resize(count);
    return value;
}
struct NameDialog {
    std::wstring title, value;
};
INT_PTR CALLBACK name_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* state = reinterpret_cast<NameDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, state->title.c_str());
        SetDlgItemTextW(dlg, IDC_ENTRY_NAME, state->value.c_str());
        SendDlgItemMessageW(dlg, IDC_ENTRY_NAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(dlg, IDC_ENTRY_NAME));
        return FALSE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wp) == IDOK) {
            auto* state = reinterpret_cast<NameDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
            try {
                auto name = read_edit(dlg, IDC_ENTRY_NAME);
                auto part = safe_relative(name);
                if (part.has_parent_path())
                    throw std::invalid_argument("Enter a single name, not a path");
                state->value = std::move(name);
                EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"chaos.zip", MB_ICONINFORMATION);
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<std::wstring> ask_name(HWND owner, std::wstring title, std::wstring value) {
    NameDialog state{std::move(title), std::move(value)};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_ENTRY_NAME), owner, name_dialog,
                        reinterpret_cast<LPARAM>(&state)) != IDOK)
        return std::nullopt;
    return std::move(state.value);
}
INT_PTR CALLBACK password_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wp) == IDOK) {
            auto* value = reinterpret_cast<std::optional<std::wstring>*>(GetWindowLongPtrW(dlg, DWLP_USER));
            try {
                *value = read_edit(dlg, IDC_PASSWORD);
            } catch (...) {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<std::wstring> ask_password(HWND owner) {
    std::optional<std::wstring> value;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PASSWORD), owner, password_dialog,
                        reinterpret_cast<LPARAM>(&value)) != IDOK)
        return std::nullopt;
    return value;
}
PasswordPrompt prompt_for(HWND owner) {
    return [owner] {
        std::optional<std::wstring> value;
        SendMessageW(owner, requestPassword, 0, reinterpret_cast<LPARAM>(&value));
        return value;
    };
}
// Share one in-memory credential between the edit and subsequent listing.
PasswordPrompt operation_password(HWND owner) {
    struct Cache {
        std::optional<std::wstring> value;
        bool requested = false;
        ~Cache() {
            if (value && !value->empty())
                SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
        }
    };
    auto cache = std::make_shared<Cache>();
    return [owner, cache] {
        if (!cache->requested) {
            cache->requested = true;
            cache->value = prompt_for(owner)();
        }
        return cache->value;
    };
}
struct CreateDialog {
    std::vector<FormatInfo> formats;
    CreateOptions options;
    std::wstring extension;
    display::UnitSystem size_units = display::UnitSystem::iec;
};
const FormatInfo* selected_format(HWND dlg, const CreateDialog& state) {
    auto index = SendDlgItemMessageW(dlg, IDC_FORMAT, CB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= state.formats.size())
        return nullptr;
    return &state.formats[static_cast<size_t>(index)];
}
void format_controls(HWND dlg, const CreateDialog& state) {
    const auto* format = selected_format(dlg, state);
    if (!format)
        return;
    EnableWindow(GetDlgItem(dlg, IDC_LEVEL), format->compression_level);
    EnableWindow(GetDlgItem(dlg, IDC_METHOD), format->method_options);
    EnableWindow(GetDlgItem(dlg, IDC_SOLID), format->solid_options);
    if (!format->method_options)
        SetDlgItemTextW(dlg, IDC_METHOD, L"");
    SendDlgItemMessageW(dlg, IDC_SOLID, CB_SETCURSEL, 0, 0);
    EnableWindow(GetDlgItem(dlg, IDC_PASSWORD), format->password);
    EnableWindow(GetDlgItem(dlg, IDC_HEADERS), format->header_encryption);
    EnableWindow(GetDlgItem(dlg, IDC_THREADS), format->thread_options);
    EnableWindow(GetDlgItem(dlg, IDC_ADAPTIVE), format->memory_options);
    EnableWindow(GetDlgItem(dlg, IDC_MEMORY),
                 format->memory_options && IsDlgButtonChecked(dlg, IDC_ADAPTIVE) != BST_CHECKED);
    if (!format->memory_options)
        CheckDlgButton(dlg, IDC_ADAPTIVE, BST_UNCHECKED);
    if (!format->header_encryption)
        CheckDlgButton(dlg, IDC_HEADERS, BST_UNCHECKED);
    if (!format->password)
        SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
    SendDlgItemMessageW(dlg, IDC_LEVEL, CB_SETCURSEL, 0, 0);
}
std::optional<uint64_t> optional_number(HWND dlg, int id) {
    auto value = read_edit(dlg, id);
    if (value.empty())
        return std::nullopt;
    if (!std::ranges::all_of(value, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        throw std::invalid_argument("Enter a positive integer or leave blank for engine default");
    size_t end = 0;
    auto number = std::stoull(value, &end);
    if (!number || end != value.size())
        throw std::invalid_argument("Enter a positive integer or leave blank");
    return number;
}
std::optional<uint64_t> volume_size(HWND dlg) {
    auto text = read_edit(dlg, IDC_VOLUME);
    if (text.empty())
        return std::nullopt;
    const auto end = text.find_first_not_of(L"0123456789");
    if (end == 0)
        throw std::invalid_argument("Enter a positive volume size, e.g. 64MiB");
    auto number = std::stoull(text.substr(0, end));
    auto suffix = end == std::wstring::npos ? std::wstring{} : text.substr(end);
    std::ranges::transform(suffix, suffix.begin(), [](wchar_t c) {
        return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    });
    uint64_t multiplier = 1;
    if (suffix == L"kib")
        multiplier = 1ull << 10;
    else if (suffix == L"mib")
        multiplier = 1ull << 20;
    else if (suffix == L"gib")
        multiplier = 1ull << 30;
    else if (suffix == L"tib")
        multiplier = 1ull << 40;
    else if (!suffix.empty() && suffix != L"b")
        throw std::invalid_argument("Use bytes, KiB, MiB, GiB or TiB");
    if (!number || number > UINT64_MAX / multiplier)
        throw std::out_of_range("Volume size must be positive and fit 64 bits");
    return number * multiplier;
}
INT_PTR CALLBACK create_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<CreateDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        state = reinterpret_cast<CreateDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        size_t preferred = 0;
        for (size_t i = 0; i < state->formats.size(); ++i) {
            const auto& format = state->formats[i];
            if (format.name == L"7z")
                preferred = i;
            auto label = format.name;
            if (!format.extensions.empty())
                label += L" (*." + format.extensions.front() + L")";
            SendDlgItemMessageW(dlg, IDC_FORMAT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendDlgItemMessageW(dlg, IDC_FORMAT, CB_SETCURSEL, preferred, 0);
        SendDlgItemMessageW(dlg, IDC_LEVEL, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Engine default"));
        for (unsigned i = 0; i <= 9; ++i) {
            auto label = std::to_wstring(i);
            SendDlgItemMessageW(dlg, IDC_LEVEL, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        for (auto label : {L"Engine default", L"Non-solid", L"Solid"})
            SendDlgItemMessageW(dlg, IDC_SOLID, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dlg, IDC_SOLID, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(dlg, IDC_METHOD, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(L"Default or e.g. LZMA2:d=16m"));
        SendDlgItemMessageW(dlg, IDC_VOLUME, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Blank or e.g. 64MiB"));
        const auto resources = system_resources();
        auto hint = std::format(L"System: {} available RAM / {} logical processors",
                                display::size_text(resources.available_memory, state->size_units),
                                resources.logical_processors);
        SetDlgItemTextW(dlg, IDC_RESOURCES, hint.c_str());
        format_controls(dlg, *state);
        return TRUE;
    }
    if (msg == WM_COMMAND && state) {
        if (LOWORD(wp) == IDC_FORMAT && HIWORD(wp) == CBN_SELCHANGE) {
            format_controls(dlg, *state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_ADAPTIVE) {
            auto* format = selected_format(dlg, *state);
            EnableWindow(GetDlgItem(dlg, IDC_MEMORY),
                         format && format->memory_options && IsDlgButtonChecked(dlg, IDC_ADAPTIVE) != BST_CHECKED);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK) {
            try {
                const auto* format = selected_format(dlg, *state);
                if (!format)
                    return TRUE;
                auto& opts = state->options;
                opts.format = format->name;
                state->extension = format->extensions.empty() ? std::wstring{} : format->extensions.front();
                auto level = SendDlgItemMessageW(dlg, IDC_LEVEL, CB_GETCURSEL, 0, 0);
                opts.level = format->compression_level && level > 0 ? std::optional{static_cast<unsigned>(level - 1)}
                                                                    : std::nullopt;
                auto password = format->password ? read_edit(dlg, IDC_PASSWORD) : std::wstring{};
                opts.volume_bytes = volume_size(dlg);
                opts.method = format->method_options ? read_edit(dlg, IDC_METHOD) : std::wstring{};
                auto solid = SendDlgItemMessageW(dlg, IDC_SOLID, CB_GETCURSEL, 0, 0);
                opts.solid = format->solid_options && solid > 0 ? std::optional<bool>{solid == 2} : std::nullopt;
                opts.resources = {};
                if (format->thread_options) {
                    auto n = optional_number(dlg, IDC_THREADS);
                    if (n && !std::in_range<unsigned>(*n))
                        throw std::out_of_range("Thread count exceeds engine integer range");
                    if (n)
                        opts.resources.threads = static_cast<unsigned>(*n);
                }
                if (format->memory_options) {
                    opts.resources.adaptive_memory = IsDlgButtonChecked(dlg, IDC_ADAPTIVE) == BST_CHECKED;
                    if (!opts.resources.adaptive_memory) {
                        auto mib = optional_number(dlg, IDC_MEMORY);
                        if (mib && *mib > (UINT64_MAX >> 20))
                            throw std::out_of_range("Memory budget exceeds 64-bit range");
                        if (mib)
                            opts.resources.memory_bytes = *mib << 20;
                    }
                }
                opts.encrypt_headers = format->header_encryption && IsDlgButtonChecked(dlg, IDC_HEADERS) == BST_CHECKED;
                if (opts.encrypt_headers && password.empty()) {
                    MessageBoxW(dlg, L"Enter a password to encrypt file names.", L"chaos.zip", MB_ICONINFORMATION);
                    return TRUE;
                }
                if (!password.empty())
                    opts.password = std::move(password);
                else
                    opts.password.reset();
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"chaos.zip", MB_ICONINFORMATION);
                return TRUE;
            }
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<CreateDialog> ask_create_options(HWND owner, display::UnitSystem sizeUnits) {
    CreateDialog state;
    state.size_units = sizeUnits;
    state.formats = chaoszip::formats();
    std::erase_if(state.formats, [](const FormatInfo& format) { return !format.writable; });
    if (state.formats.empty())
        throw std::runtime_error("No writable formats in the loaded 7-Zip engine");
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CREATE_OPTIONS), owner, create_dialog,
                        reinterpret_cast<LPARAM>(&state)) != IDOK)
        return std::nullopt;
    return state;
}
fs::path save_file(HWND hwnd, const std::wstring& format, const std::wstring& extension) {
    ComPtr<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.GetAddressOf()))))
        return {};
    const auto label = format + L" archive";
    const auto pattern = extension.empty() ? std::wstring(L"*.*") : L"*." + extension;
    const auto filename = extension.empty() ? std::wstring(L"archive") : L"archive." + extension;
    COMDLG_FILTERSPEC filter{label.c_str(), pattern.c_str()};
    d->SetFileTypes(1, &filter);
    if (!extension.empty())
        d->SetDefaultExtension(extension.c_str());
    d->SetFileName(filename.c_str());
    if (FAILED(d->Show(hwnd)))
        return {};
    ComPtr<IShellItem> item;
    if (FAILED(d->GetResult(item.GetAddressOf())))
        return {};
    PWSTR p = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
        return {};
    fs::path result(p);
    CoTaskMemFree(p);
    return result;
}
// ListView uses signed indices. Page the display, not the archive engine.
constexpr size_t pageSize = 100000;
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
using Job = std::move_only_function<void()>;
void start(State&, std::wstring, Job);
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
void open_entry(State&, const BrowserRow&, bool nested);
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
void load_pending(State& s, const fs::path& path, const ReadOptions& options = {},
                  const ParentArchive* parent = nullptr) {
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
struct OpenSelection {
    fs::path path;
    std::wstring format;
};
std::optional<OpenSelection> choose_archive(HWND hwnd) {
    auto available = chaoszip::formats();
    std::erase_if(available, [](const FormatInfo& f) { return !f.readable; });
    std::vector<std::wstring> labels{L"All files (automatic detection)"}, patterns{L"*.*"};
    for (const auto& format : available) {
        labels.push_back(format.name);
        std::wstring pattern;
        for (const auto& ext : format.extensions) {
            if (!pattern.empty())
                pattern += L';';
            pattern += L"*." + ext;
        }
        patterns.push_back(pattern.empty() ? L"*.*" : std::move(pattern));
    }
    std::vector<COMDLG_FILTERSPEC> filters;
    for (size_t i = 0; i < labels.size(); ++i)
        filters.push_back({labels[i].c_str(), patterns[i].c_str()});
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(
            CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf()))))
        return std::nullopt;
    FILEOPENDIALOGOPTIONS flags{};
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
    dialog->SetFileTypeIndex(1);
    if (FAILED(dialog->Show(hwnd)))
        return std::nullopt;
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.GetAddressOf())))
        return std::nullopt;
    PWSTR raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)))
        return std::nullopt;
    struct Free {
        PWSTR p;
        ~Free() {
            CoTaskMemFree(p);
        }
    } free{raw};
    UINT index = 1;
    dialog->GetFileTypeIndex(&index);
    std::wstring format;
    if (index >= 2 && index - 2 < available.size())
        format = available[index - 2].name;
    return OpenSelection{fs::path(raw), std::move(format)};
}
void open_archive(State& s, fs::path path, std::wstring format = {}) {
    if (!s.singleInstance && !s.current.empty()) {
        inst::launch(s.executable, inst::Request{std::move(format), {fs::absolute(path)}});
        return;
    }
    start(s, L"Reading archive", [&s, path = std::move(path), format = std::move(format)] {
        load_pending(s, path, ReadOptions{.password = prompt_for(s.hwnd), .format = format});
        s.transition = State::Transition::normal;
    });
}
std::unique_ptr<TemporaryDirectory> temporary_directory() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("Cannot generate temporary directory name");
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, 40))
        throw std::runtime_error("Cannot name temporary directory");
    auto path = fs::temp_directory_path() / (std::wstring(L"chaoszip-") + name);
    auto result = std::make_unique<TemporaryDirectory>(fs::path{});
    if (!CreateDirectoryW(path.c_str(), nullptr))
        throw std::runtime_error("Cannot create temporary directory");
    result->path = std::move(path);
    return result;
}
bool mark_internet_zone(const fs::path& path) {
    // Conservative provenance for files extracted from an arbitrary archive.
    // Never disable the shell's own attachment/security checks.
    auto stream = path.wstring() + L":Zone.Identifier";
    HANDLE file = CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    constexpr char zone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written{};
    bool ok = WriteFile(file, zone, sizeof(zone) - 1, &written, nullptr) && written == sizeof(zone) - 1;
    CloseHandle(file);
    return ok;
}
void open_entry(State& s, const BrowserRow& row, bool nested) {
    if (s.busy || row.directory || !row.index || *row.index >= s.entries.size())
        return;
    if (!nested &&
        MessageBoxW(
            s.hwnd,
            L"Open a temporary copy using the Windows associated application? Files from an untrusted archive may be unsafe. Changes are saved to the archive only by an explicit Write back command.",
            L"Open archive entry", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    auto relative = safe_relative(s.entries[*row.index].path);
    auto source = s.current;
    auto stamp = s.currentRevision;
    auto format = s.currentFormat;
    auto index = *row.index;
    start(s, nested ? L"Opening nested archive" : L"Preparing file",
          [&s, source, stamp, format, index, relative = std::move(relative), nested] {
              check_revision(source, stamp);
              auto temp = temporary_directory();
              const std::array chosen{index};
              chaoszip::extract(
                  source, temp->path, s.progress, Conflict::fail,
                  ReadOptions{
                      .password = prompt_for(s.hwnd), .indices = chosen, .format = format, .restore_metadata = false});
              auto file = temp->path / relative;
              if (!fs::is_regular_file(file))
                  throw std::runtime_error("Archive entry did not produce a regular file");
              if (s.progress.cancel)
                  throw std::runtime_error("Cancelled");
              if (nested) {
                  load_pending(s, file, ReadOptions{.password = prompt_for(s.hwnd)});
                  s.transition = State::Transition::nested;
              } else {
                  if (s.parents.empty())
                      s.pendingExternalCopy = ExternalCopy{source, file, stamp, index, s.entries[index].path, format};
                  s.pendingExternal = std::move(file);
              }
              s.pendingTemp = std::move(temp);
          });
}
void open_parent(State& s) {
    if (s.busy || s.parents.empty())
        return;
    auto parent = s.parents.back();
    start(s, L"Returning to parent archive", [&s, parent = std::move(parent)] {
        load_pending(s, parent.path, ReadOptions{.password = prompt_for(s.hwnd), .format = parent.format}, &parent);
        s.transition = State::Transition::parent;
    });
}
void create_from(State& s, std::vector<fs::path> files) {
    if (s.busy || files.empty())
        return;
    auto options = ask_create_options(s.hwnd, s.config.size_units);
    if (!options)
        return;
    auto dest = save_file(s.hwnd, options->options.format, options->extension);
    if (dest.empty())
        return;
    auto conflict = Conflict::fail;
    if (fs::exists(dest)) {
        if (options->options.volume_bytes) {
            MessageBoxW(s.hwnd, L"Choose an unused base name for numbered volumes.", L"Create archive",
                        MB_ICONINFORMATION);
            return;
        }
        if (MessageBoxW(s.hwnd, L"Replace the existing archive after creation succeeds?", L"Create archive",
                        MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        conflict = Conflict::replace;
    }
    start(s, L"Creating archive",
          [&s, files = std::move(files), dest = std::move(dest), conflict,
           options = std::move(options->options)]() mutable {
              struct Wipe {
                  std::optional<std::wstring>& value;
                  ~Wipe() {
                      if (value && !value->empty())
                          SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
                  }
              } wipe{options.password};
              auto actual = chaoszip::create(dest, files, s.progress, conflict, options);
              if (!s.singleInstance && !s.current.empty()) {
                  inst::launch(s.executable, inst::Request{options.format, {fs::absolute(actual)}});
                  return;
              }
              load_pending(s, actual,
                           ReadOptions{.password = [&options] { return options.password; }, .format = options.format});
              s.transition = State::Transition::normal;
          });
}
void add_from(State& s, std::vector<fs::path> files) {
    if (s.busy || s.current.empty() || files.empty() || !s.parents.empty())
        return;
    int replace =
        MessageBoxW(s.hwnd, L"Replace existing files with the same archive path? Choose No to skip conflicts.",
                    L"Add to archive", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (replace == IDCANCEL)
        return;
    auto source = s.current;
    auto stamp = s.currentRevision;
    auto directory = s.directory;
    auto format = s.currentFormat;
    auto conflict = replace == IDYES ? Conflict::replace : Conflict::skip;
    start(s, L"Updating archive",
          [&s, source, stamp, directory = std::move(directory), files = std::move(files), conflict,
           format = std::move(format)] {
              check_revision(source, stamp);
              auto password = operation_password(s.hwnd);
              chaoszip::edit(
                  source, files, s.progress,
                  EditOptions{.directory = directory, .conflict = conflict, .format = format, .password = password});
              load_pending(s, source, ReadOptions{.password = password, .format = format});
          });
}
std::wstring display_time(uint64_t ticks) {
    FILETIME ft{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        return L"Unavailable";
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.wYear, local.wMonth, local.wDay, local.wHour,
                       local.wMinute, local.wSecond);
}
bool apply_appearance(State& s, const ap::Preferences& p) {
    if (!ap::valid(p))
        throw std::invalid_argument("Font sizes must be 6–72 pt; interface scale 50–300%");
    s.config.appearance = p;
    update_fonts(s);
    theme(s);
    layout(s);
    try {
        if (s.configPath.empty())
            return false;
        cfg::save_section(s.configPath, s.config, cfg::Section::appearance);
        return true;
    } catch (...) {
        return false;
    }
}
void set_appearance_fields(HWND dlg, const ap::Preferences& p) {
    for (auto [id, value] : {std::pair{IDC_UI_FONT, p.ui}, std::pair{IDC_LIST_FONT, p.list},
                             std::pair{IDC_MONO_FONT, p.mono}, std::pair{IDC_CJK_FONT, p.cjk}})
        SetDlgItemTextW(dlg, id, value.c_str());
    for (auto [id, value] :
         {std::pair{IDC_UI_PT, p.ui_pt}, std::pair{IDC_LIST_PT, p.list_pt}, std::pair{IDC_MONO_PT, p.mono_pt},
          std::pair{IDC_CJK_PT, p.cjk_pt}, std::pair{IDC_SCALE, p.scale}})
        SetDlgItemInt(dlg, id, value, FALSE);
    SendDlgItemMessageW(dlg, IDC_THEME, CB_SETCURSEL, static_cast<WPARAM>(p.theme), 0);
    SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_SETCURSEL, static_cast<WPARAM>(p.mode), 0);
    CheckDlgButton(dlg, IDC_FOLLOW_TEXT, p.follow_text_scale ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_LIGATURES, p.ligatures ? BST_CHECKED : BST_UNCHECKED);
}
INT_PTR CALLBACK appearance_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        s = reinterpret_cast<State*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        try {
            auto fonts = installed_fonts(*s);
            for (int id : {IDC_UI_FONT, IDC_LIST_FONT, IDC_CJK_FONT, IDC_MONO_FONT}) {
                const auto& names = id == IDC_MONO_FONT ? fonts.mono : fonts.all;
                if (id == IDC_LIST_FONT || id == IDC_CJK_FONT)
                    SendDlgItemMessageW(dlg, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
                for (const auto& font : names)
                    SendDlgItemMessageW(dlg, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(font.c_str()));
            }
            for (auto label : {L"System", L"Light", L"Dark"})
                SendDlgItemMessageW(dlg, IDC_THEME, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            for (auto label : {L"Proportional", L"Tabular numerals", L"Latin + digits monospace"})
                SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            set_appearance_fields(dlg, s->config.appearance);
        } catch (...) {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND && s) {
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_APPEAR_DEFAULTS) {
            set_appearance_fields(dlg, ap::Preferences{});
            return TRUE;
        }
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDC_APPEAR_APPLY) {
            try {
                ap::Preferences p;
                p.ui = read_edit(dlg, IDC_UI_FONT);
                p.list = read_edit(dlg, IDC_LIST_FONT);
                p.mono = read_edit(dlg, IDC_MONO_FONT);
                p.cjk = read_edit(dlg, IDC_CJK_FONT);
                auto number = [&](int id) {
                    BOOL ok{};
                    auto value = GetDlgItemInt(dlg, id, &ok, FALSE);
                    if (!ok)
                        throw std::invalid_argument("Enter a positive integer");
                    return value;
                };
                p.ui_pt = number(IDC_UI_PT);
                p.list_pt = number(IDC_LIST_PT);
                p.mono_pt = number(IDC_MONO_PT);
                p.cjk_pt = number(IDC_CJK_PT);
                p.scale = number(IDC_SCALE);
                p.theme = static_cast<ap::Theme>(SendDlgItemMessageW(dlg, IDC_THEME, CB_GETCURSEL, 0, 0));
                p.mode = static_cast<ap::Mono>(SendDlgItemMessageW(dlg, IDC_MONO_MODE, CB_GETCURSEL, 0, 0));
                p.follow_text_scale = IsDlgButtonChecked(dlg, IDC_FOLLOW_TEXT) == BST_CHECKED;
                p.ligatures = IsDlgButtonChecked(dlg, IDC_LIGATURES) == BST_CHECKED;
                if (!apply_appearance(*s, p))
                    MessageBoxW(
                        dlg, L"Appearance applied for this session, but the portable settings file could not be saved.",
                        L"Appearance", MB_ICONWARNING);
                if (LOWORD(wp) == IDOK)
                    EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"Appearance", MB_ICONERROR);
            }
            return TRUE;
        }
    }
    return FALSE;
}
std::wstring menu_label(const State& s, int id, std::wstring text) {
    auto tab = text.find(L'\t');
    if (tab != text.npos)
        text.resize(tab);
    auto command = std::ranges::find(shortcutCommands, id);
    if (command != shortcutCommands.end()) {
        auto chord = s.config.hotkeys[static_cast<size_t>(command - shortcutCommands.begin())];
        if (chord.key)
            text += L"\t" + hk::label(chord);
    }
    return text;
}
void update_shortcut_labels(State& s, HMENU menu) {
    if (!menu)
        return;
    for (int i = 0; i < GetMenuItemCount(menu); ++i) {
        if (auto sub = GetSubMenu(menu, i)) {
            update_shortcut_labels(s, sub);
            continue;
        }
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STRING;
        if (!GetMenuItemInfoW(menu, i, TRUE, &item) || (item.fType & MFT_SEPARATOR))
            continue;
        std::wstring text(item.cch + 1, L'\0');
        item.dwTypeData = text.data();
        item.cch = static_cast<UINT>(text.size());
        if (!GetMenuItemInfoW(menu, i, TRUE, &item))
            continue;
        text.resize(item.cch);
        text = menu_label(s, static_cast<int>(item.wID), std::move(text));
        MENUITEMINFOW replacement{sizeof(replacement)};
        replacement.fMask = MIIM_STRING;
        replacement.dwTypeData = text.data();
        SetMenuItemInfoW(menu, i, TRUE, &replacement);
    }
}
uint8_t held_modifiers() {
    uint8_t value = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        value |= hk::ctrl;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        value |= hk::shift;
    if (GetKeyState(VK_MENU) & 0x8000)
        value |= hk::alt;
    return value;
}
bool win_key_held() {
    return (GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000);
}
struct ShortcutDialog {
    State& state;
    hk::Bindings draft;
    size_t selected{};
    bool recording = false;
};
void show_shortcut(HWND dlg, ShortcutDialog& data) {
    auto chord = data.draft[data.selected];
    SetDlgItemTextW(dlg, IDC_SHORTCUT_CAPTURE, hk::label(chord).c_str());
    SetDlgItemTextW(dlg, IDC_SHORTCUT_SCOPE,
                    hk::commands()[data.selected].list_only
                        ? L"Scope: archive file list"
                        : L"Scope: main window (native text editing takes priority)");
    SetDlgItemTextW(dlg, IDC_SHORTCUT_RECORD, L"Record...");
}
void populate_shortcuts(HWND dlg, ShortcutDialog& data) {
    SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_RESETCONTENT, 0, 0);
    for (const auto& command : hk::commands()) {
        auto label = std::wstring(command.label) + L"  —  " + hk::label(data.draft[action_index(command.action)]);
        SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_SETCURSEL, data.selected, 0);
    show_shortcut(dlg, data);
}
LRESULT CALLBACK shortcut_capture(HWND edit, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    auto& data = *reinterpret_cast<ShortcutDialog*>(ref);
    auto dlg = GetParent(edit);
    if (message == WM_GETDLGCODE && data.recording)
        return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (message == WM_KILLFOCUS && data.recording) {
        data.recording = false;
        show_shortcut(dlg, data);
    }
    if (data.recording && (message == WM_KEYDOWN || message == WM_SYSKEYDOWN))
        try {
            if (wp == VK_CONTROL || wp == VK_SHIFT || wp == VK_MENU || wp == VK_LCONTROL || wp == VK_RCONTROL ||
                wp == VK_LSHIFT || wp == VK_RSHIFT || wp == VK_LMENU || wp == VK_RMENU || wp == VK_LWIN ||
                wp == VK_RWIN)
                return 0;
            if (wp > 0xfe || win_key_held())
                return 0;
            hk::Chord chord{static_cast<uint16_t>(wp), held_modifiers()};
            if (!hk::valid(chord)) {
                SetDlgItemTextW(dlg, IDC_SHORTCUT_SCOPE,
                                L"This key combination belongs to Windows or cannot be bound.");
                return 0;
            }
            data.recording = false;
            if (auto other = hk::lookup(data.draft, chord); other && action_index(*other) != data.selected) {
                auto question = std::format(L"{} is assigned to {}. Reassign it here and clear the previous binding?",
                                            hk::label(chord), hk::commands()[action_index(*other)].label);
                if (MessageBoxW(dlg, question.c_str(), L"Shortcut conflict",
                                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
                    populate_shortcuts(dlg, data);
                    return 0;
                }
                data.draft[action_index(*other)] = {};
            }
            data.draft[data.selected] = chord;
            populate_shortcuts(dlg, data);
            return 0;
        } catch (...) {
            data.recording = false;
            MessageBoxW(dlg, L"Could not record the shortcut.", L"Keyboard shortcuts", MB_ICONERROR);
            return 0;
        }
    if (data.recording && (message == WM_CHAR || message == WM_SYSCHAR))
        return 0;
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(edit, shortcut_capture, id);
    return DefSubclassProc(edit, message, wp, lp);
}
INT_PTR CALLBACK shortcuts_dialog(HWND dlg, UINT message, WPARAM wp, LPARAM lp) {
    auto* data = reinterpret_cast<ShortcutDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (message == WM_INITDIALOG) {
        data = reinterpret_cast<ShortcutDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        if (!SetWindowSubclass(GetDlgItem(dlg, IDC_SHORTCUT_CAPTURE), shortcut_capture, 1,
                               reinterpret_cast<DWORD_PTR>(data))) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        populate_shortcuts(dlg, *data);
        return TRUE;
    }
    if (message == WM_COMMAND && data) {
        const auto id = LOWORD(wp);
        if (id == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_ACTION && HIWORD(wp) == CBN_SELCHANGE) {
            auto index = SendDlgItemMessageW(dlg, IDC_SHORTCUT_ACTION, CB_GETCURSEL, 0, 0);
            if (index >= 0 && static_cast<size_t>(index) < hk::count)
                data->selected = static_cast<size_t>(index);
            data->recording = false;
            show_shortcut(dlg, *data);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_RECORD) {
            data->recording = true;
            SetDlgItemTextW(dlg, IDC_SHORTCUT_CAPTURE, L"Press a key or combination...");
            SetFocus(GetDlgItem(dlg, IDC_SHORTCUT_CAPTURE));
            return TRUE;
        }
        if (id == IDC_SHORTCUT_CLEAR) {
            data->recording = false;
            data->draft[data->selected] = {};
            populate_shortcuts(dlg, *data);
            return TRUE;
        }
        if (id == IDC_SHORTCUT_DEFAULTS) {
            data->recording = false;
            data->draft = hk::defaults();
            populate_shortcuts(dlg, *data);
            return TRUE;
        }
        if (id == IDOK || id == IDC_SHORTCUT_APPLY) {
            try {
                if (!hk::valid(data->draft))
                    throw std::runtime_error("Invalid or duplicate keyboard shortcut");
                auto& s = data->state;
                s.config.hotkeys = data->draft;
                update_shortcut_labels(s, s.menu);
                DrawMenuBar(s.hwnd);
                try {
                    if (s.configPath.empty())
                        throw std::runtime_error("No portable configuration path");
                    cfg::save_section(s.configPath, s.config, cfg::Section::hotkeys);
                } catch (...) {
                    MessageBoxW(
                        dlg, L"Shortcuts applied for this session, but the portable configuration could not be saved.",
                        L"Keyboard shortcuts", MB_ICONWARNING);
                }
                if (id == IDOK)
                    EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"Keyboard shortcuts", MB_ICONERROR);
            }
            return TRUE;
        }
    }
    return FALSE;
}
bool dispatch_shortcut(State& s, const MSG& message) {
    if (message.message != WM_KEYDOWN && message.message != WM_SYSKEYDOWN)
        return false;
    if (message.wParam > 0xfe || win_key_held())
        return false;
    if (message.hwnd != s.hwnd && !IsChild(s.hwnd, message.hwnd))
        return false;
    hk::Chord chord{static_cast<uint16_t>(message.wParam), held_modifiers()};
    auto action = hk::lookup(s.config.hotkeys, chord);
    if (!action)
        return false;
    auto index = action_index(*action);
    auto id = shortcutCommands[index];
    auto focus = GetFocus();
    if (hk::commands()[index].list_only && focus != s.list)
        return false;
    if (s.busy && id != Cancel && id != ExitApp)
        return false;
    if (id == Cancel && !s.busy)
        return false;
    if (focus == s.search || focus == s.address) {
        if (id != NextTab && id != PreviousTab && hk::native_edit_key(chord))
            return false;
    }
    if (id != Open && id != Create && id != Appearance && id != HotkeySettings && id != ExitApp && id != Cancel &&
        id != NewTab && id != CloseTab && id != NextTab && id != PreviousTab && id != SingleInstance &&
        s.current.empty())
        return false;
    if (!s.parents.empty() && (id == Add || id == Remove || id == Rename || id == NewFolder || id == WriteBack))
        return false;
    if (id == WriteBack && (!s.externalCopy || s.externalCopy->archive != s.current ||
                            s.externalCopy->archiveRevision != s.currentRevision))
        return false;
    // Consume repeats so one held key cannot reopen modal dialogs or repeat deletion.
    if ((message.lParam & (static_cast<LPARAM>(1) << 30)) == 0)
        SendMessageW(s.hwnd, WM_COMMAND, id, 0);
    return true;
}
void command(State& s, int id) {
    if (id == Cancel) {
        s.progress.cancel = true;
        return;
    }
    if (id == ExitApp) {
        SendMessageW(s.hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (s.busy)
        return;
    if (id == SingleInstance) {
        auto desired = cfg::load(s.configPath);
        desired.single_instance = !desired.single_instance;
        cfg::save_section(s.configPath, desired, cfg::Section::general);
        s.config.single_instance = desired.single_instance;
        CheckMenuItem(s.menu, SingleInstance, MF_BYCOMMAND | (desired.single_instance ? MF_CHECKED : MF_UNCHECKED));
        MessageBoxW(s.hwnd, L"Single-instance preference saved. Close all chaos.zip windows and restart to apply it.",
                    L"Single instance", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (id == NewTab) {
        new_tab(s);
        return;
    }
    if (id == CloseTab) {
        close_tab(s);
        return;
    }
    if (id == NextTab || id == PreviousTab) {
        if (s.tabs.size() > 1) {
            const auto target =
                id == NextTab ? (s.activeTab + 1) % s.tabs.size() : (s.activeTab + s.tabs.size() - 1) % s.tabs.size();
            switch_tab(s, target);
        }
        return;
    }
    if (id == RevealArchive) {
        reveal_archive(s);
        return;
    }
    if (id == HotkeySettings) {
        ShortcutDialog data{s, s.config.hotkeys};
        DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SHORTCUTS), s.hwnd, shortcuts_dialog,
                        reinterpret_cast<LPARAM>(&data));
        return;
    }
    if (id == ActivateEntry) {
        open_folder(s, ListView_GetNextItem(s.list, -1, LVNI_FOCUSED));
        return;
    }
    if (id == Appearance) {
        DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_APPEARANCE), s.hwnd, appearance_dialog,
                        reinterpret_cast<LPARAM>(&s));
        return;
    }
    if (!s.parents.empty() && (id == Add || id == Remove || id == Rename || id == NewFolder))
        return;
    if (id == WriteBack) {
        if (!s.externalCopy || !s.parents.empty() || s.current != s.externalCopy->archive ||
            s.currentRevision != s.externalCopy->archiveRevision)
            throw std::runtime_error("The original archive has changed or is not open. The external copy is retained.");
        auto copy = *s.externalCopy;
        if (copy.index >= s.entries.size() || s.entries[copy.index].path != copy.entryPath)
            throw std::runtime_error("The original entry is no longer available");
        auto question = std::format(
            L"Replace {} with the contents of {}?\nSave the file in the external application before continuing.",
            copy.entryPath, copy.disk.wstring());
        if (MessageBoxW(s.hwnd, question.c_str(), L"Write back external file",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return;
        start(s, L"Updating archive", [&s, copy = std::move(copy)] {
            check_revision(copy.archive, copy.archiveRevision);
            auto password = operation_password(s.hwnd);
            const std::array replacements{Replacement{copy.index, copy.disk}};
            chaoszip::edit(copy.archive, {}, s.progress,
                           EditOptions{.format = copy.format, .replacements = replacements, .password = password});
            load_pending(s, copy.archive, ReadOptions{.password = password, .format = copy.format});
        });
        return;
    }
    if (id == OpenEntry || id == OpenNested) {
        auto rows = selected_rows(s);
        if (rows.size() == 1)
            open_entry(s, rows.front(), id == OpenNested);
        return;
    }
    if (id == CloseArchive) {
        if (!s.parents.empty()) {
            open_parent(s);
            return;
        }
        close_tab(s);
        return;
    }
    if (id == Refresh && !s.current.empty()) {
        auto source = s.current;
        auto format = s.currentFormat;
        start(s, L"Refreshing archive", [&s, source, format] {
            load_pending(s, source, ReadOptions{.password = prompt_for(s.hwnd), .format = format});
        });
        return;
    }
    if (id == SelectAll && !s.current.empty()) {
        ListView_SetItemState(s.list, -1, LVIS_SELECTED, LVIS_SELECTED);
        return;
    }
    if (id == EnterFolder && !s.current.empty()) {
        auto rows = selected_rows(s);
        if (rows.size() == 1 && rows.front().directory)
            navigate(s, rows.front().path);
        return;
    }
    if (id == Rename && !s.current.empty()) {
        auto rows = selected_rows(s);
        if (rows.size() != 1) {
            MessageBoxW(s.hwnd, L"Select one file or folder to rename.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto leaf = fs::path(rows.front().path).filename().wstring();
        auto name = ask_name(s.hwnd, L"Rename", leaf);
        if (!name || *name == leaf)
            return;
        auto row = std::move(rows.front());
        auto source = s.current;
        auto stamp = s.currentRevision;
        auto format = s.currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, format, row = std::move(row), name = std::move(*name)] {
            check_revision(source, stamp);
            auto renames = rename_entries(s.entries, row, name);
            auto password = operation_password(s.hwnd);
            chaoszip::edit(source, {}, s.progress,
                           EditOptions{.format = format, .rename = renames, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format});
        });
        return;
    }
    if (id == NewFolder && !s.current.empty()) {
        auto name = ask_name(s.hwnd, L"New folder", L"New folder");
        if (!name)
            return;
        auto path = (fs::path(s.directory) / safe_relative(*name)).wstring();
        auto source = s.current;
        auto stamp = s.currentRevision;
        auto format = s.currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, format, path = std::move(path)] {
            check_revision(source, stamp);
            const std::array folders{path};
            auto password = operation_password(s.hwnd);
            chaoszip::edit(source, {}, s.progress,
                           EditOptions{.format = format, .folders = folders, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format});
        });
        return;
    }
    if (id == CopyPaths && !s.current.empty()) {
        auto rows = selected_rows(s);
        if (rows.empty())
            return;
        std::wstring text;
        for (const auto& row : rows) {
            if (!text.empty())
                text += L"\r\n";
            text += row.path;
        }
        HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
        if (!data)
            throw std::bad_alloc();
        auto* ptr = GlobalLock(data);
        if (!ptr) {
            GlobalFree(data);
            throw std::runtime_error("Cannot allocate clipboard text");
        }
        memcpy(ptr, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(data);
        if (!OpenClipboard(s.hwnd)) {
            GlobalFree(data);
            throw std::runtime_error("Cannot open clipboard");
        }
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, data)) {
            GlobalFree(data);
            CloseClipboard();
            throw std::runtime_error("Cannot write clipboard");
        }
        CloseClipboard();
        return;
    }
    if (id == Properties && !s.current.empty()) {
        auto rows = selected_rows(s);
        auto text =
            std::format(L"Archive: {}\nFormat: {}\nArchive size: {}\nEntries: {}", s.current.wstring(), s.currentFormat,
                        display::size_detail(s.currentRevision.size, s.config.size_units), s.entries.size());
        if (rows.size() == 1) {
            const auto& row = rows.front();
            text += L"\n\nEntry: " + row.path;
            if (row.index) {
                const auto& entry = s.entries[*row.index];
                text += std::format(
                    L"\nSize: {}\nPacked: {}\nEncrypted: {}", display::size_detail(entry.size, s.config.size_units),
                    display::size_detail(entry.packed, s.config.size_units), entry.encrypted ? L"Yes" : L"No");
                if (entry.modified_time)
                    text += L"\nModified (local): " + display_time(*entry.modified_time);
            } else
                text += L"\nFolder (implicit)";
        } else if (!rows.empty())
            text += std::format(L"\n\nSelected rows: {}", rows.size());
        MessageBoxW(s.hwnd, text.c_str(), L"Properties", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (id == PreviousPage && s.pageStart >= pageSize) {
        s.pageStart -= pageSize;
        show_page(s);
        return;
    }
    if (id == NextPage && s.pageStart + pageSize < s.rows.size()) {
        s.pageStart += pageSize;
        show_page(s);
        return;
    }
    if (id == Up) {
        if (!s.directory.empty())
            navigate(s, parent_directory(s.directory));
        else
            open_parent(s);
        return;
    }
    if (id == Open) {
        if (auto chosen = choose_archive(s.hwnd))
            open_archive(s, std::move(chosen->path), std::move(chosen->format));
    }
    if (id == Create || (id == Add && !s.current.empty())) {
        int choice =
            MessageBoxW(s.hwnd, L"Select folders? Choose No to select files.",
                        id == Create ? L"Create archive" : L"Add to archive", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (choice == IDCANCEL)
            return;
        auto files = select_files(s.hwnd, true, choice == IDYES);
        if (files.empty())
            return;
        if (id == Create)
            create_from(s, std::move(files));
        else
            add_from(s, std::move(files));
        return;
    }
    if (id == Remove && !s.current.empty()) {
        auto indices = selection(s);
        if (indices.empty()) {
            MessageBoxW(s.hwnd, L"Select entries to remove.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        auto question =
            std::format(L"Remove {} selected archive entries, including selected folders' contents?", indices.size());
        if (MessageBoxW(s.hwnd, question.c_str(), L"Remove from archive", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) !=
            IDYES)
            return;
        auto source = s.current;
        auto stamp = s.currentRevision;
        auto format = s.currentFormat;
        start(s, L"Updating archive", [&s, source, stamp, indices = std::move(indices), format = std::move(format)] {
            check_revision(source, stamp);
            auto password = operation_password(s.hwnd);
            chaoszip::edit(source, {}, s.progress,
                           EditOptions{.remove = indices, .format = format, .password = password});
            load_pending(s, source, ReadOptions{.password = password, .format = format});
        });
    }
    if ((id == Extract || id == ExtractSelected || id == ExtractAll) && !s.current.empty()) {
        auto indices = id == ExtractAll ? std::vector<uint32_t>{} : selection(s);
        if (id == ExtractSelected && indices.empty()) {
            MessageBoxW(s.hwnd, L"Select entries to extract.", L"chaos.zip", MB_ICONINFORMATION);
            return;
        }
        if (id == Extract && !indices.empty()) {
            int scope = MessageBoxW(s.hwnd, L"Extract selected entries? Choose No to extract the entire archive.",
                                    L"Extract archive", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (scope == IDCANCEL)
                return;
            if (scope == IDNO)
                indices.clear();
        }
        auto dirs = select_files(s.hwnd, false, true);
        if (dirs.empty())
            return;
        auto source = s.current;
        auto stamp = s.currentRevision;
        auto dest = dirs.front();
        auto format = s.currentFormat;
        const TASKDIALOG_BUTTON options[] = {
            {201, L"Replace existing files"}, {202, L"Skip existing files"}, {203, L"Rename extracted files"}};
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = s.hwnd;
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"chaos.zip";
        config.pszMainInstruction = L"Choose how to handle existing files";
        config.pButtons = options;
        config.cButtons = 3;
        config.nDefaultButton = 202;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&config, &choice, nullptr, nullptr)) || choice == IDCANCEL)
            return;
        auto conflict = choice == 201 ? Conflict::replace : choice == 203 ? Conflict::rename : Conflict::skip;
        start(s, L"Extracting",
              [&s, source, stamp, dest, conflict, indices = std::move(indices), format = std::move(format)] {
                  check_revision(source, stamp);
                  chaoszip::extract(source, dest, s.progress, conflict,
                                    ReadOptions{.password = prompt_for(s.hwnd), .indices = indices, .format = format});
              });
    }
    if (id == Test && !s.current.empty()) {
        auto path = s.current;
        auto stamp = s.currentRevision;
        auto format = s.currentFormat;
        start(s, L"Testing integrity", [&s, path, stamp, format = std::move(format)] {
            check_revision(path, stamp);
            chaoszip::test(path, s.progress, ReadOptions{.password = prompt_for(s.hwnd), .format = format});
        });
    }
}
void dropped(State& s, std::vector<fs::path> paths) {
    if (s.busy || paths.empty())
        return;
    const bool singleFile = paths.size() == 1 && fs::is_regular_file(paths.front());
    if (singleFile && s.current.empty()) {
        const TASKDIALOG_BUTTON buttons[] = {{401, L"Open as archive"}, {402, L"Create a new archive"}};
        TASKDIALOGCONFIG cfg{};
        cfg.cbSize = sizeof(cfg);
        cfg.hwndParent = s.hwnd;
        cfg.pszWindowTitle = L"chaos.zip";
        cfg.pszMainInstruction = L"Open or compress the dropped file?";
        cfg.pButtons = buttons;
        cfg.cButtons = 2;
        cfg.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        cfg.nDefaultButton = 401;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&cfg, &choice, nullptr, nullptr)))
            return;
        if (choice == 401)
            open_archive(s, std::move(paths.front()));
        else if (choice == 402)
            create_from(s, std::move(paths));
        return;
    }
    if (s.current.empty()) {
        create_from(s, std::move(paths));
        return;
    }
    std::vector<TASKDIALOG_BUTTON> buttons;
    if (singleFile)
        buttons.push_back({401, L"Open as archive"});
    buttons.push_back({402, L"Create a new archive"});
    if (s.parents.empty())
        buttons.push_back({403, L"Add to current archive"});
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = s.hwnd;
    cfg.pszWindowTitle = L"chaos.zip";
    cfg.pszMainInstruction = L"What should happen to the dropped files?";
    cfg.pButtons = buttons.data();
    cfg.cButtons = static_cast<UINT>(buttons.size());
    cfg.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    cfg.nDefaultButton = singleFile ? 401 : s.parents.empty() ? 403 : 402;
    int choice = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&cfg, &choice, nullptr, nullptr)))
        return;
    if (choice == 401)
        open_archive(s, std::move(paths.front()));
    else if (choice == 402)
        create_from(s, std::move(paths));
    else if (choice == 403)
        add_from(s, std::move(paths));
}
HMENU make_menu() {
    auto root = CreateMenu();
    auto file = CreatePopupMenu();
    auto edit = CreatePopupMenu();
    auto view = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, Open, L"&Open archive...\tCtrl+O");
    AppendMenuW(file, MF_STRING, NewTab, L"New tab");
    AppendMenuW(file, MF_STRING, Create, L"&Create archive...\tCtrl+N");
    AppendMenuW(file, MF_STRING, CloseArchive, L"&Close archive\tCtrl+W");
    AppendMenuW(file, MF_STRING, CloseTab, L"Close tab");
    AppendMenuW(file, MF_STRING, RevealArchive, L"Show archive in Explorer");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, Test, L"&Test archive");
    AppendMenuW(file, MF_STRING, Cancel, L"Cancel operation\tEsc");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ExitApp, L"E&xit");
    AppendMenuW(edit, MF_STRING, ActivateEntry, L"Activate focused entry");
    AppendMenuW(edit, MF_STRING, OpenEntry, L"Open entry in associated app...");
    AppendMenuW(edit, MF_STRING, OpenNested, L"Open entry as archive");
    AppendMenuW(edit, MF_STRING, WriteBack, L"Write back last opened file...");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Add, L"&Add files or folders...");
    AppendMenuW(edit, MF_STRING, NewFolder, L"New &folder...\tCtrl+Shift+N");
    AppendMenuW(edit, MF_STRING, Rename, L"&Rename...\tF2");
    AppendMenuW(edit, MF_STRING, Remove, L"&Remove\tDel");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, Extract, L"Extract...");
    AppendMenuW(edit, MF_STRING, ExtractSelected, L"Extract selected...");
    AppendMenuW(edit, MF_STRING, ExtractAll, L"Extract all...");
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, SelectAll, L"Select visible page\tCtrl+A");
    AppendMenuW(edit, MF_STRING, CopyPaths, L"Copy archive paths\tCtrl+C");
    AppendMenuW(edit, MF_STRING, Properties, L"Properties\tAlt+Enter");
    AppendMenuW(view, MF_STRING, Refresh, L"&Refresh\tF5");
    AppendMenuW(view, MF_STRING, Up, L"&Up\tBackspace");
    AppendMenuW(view, MF_STRING, PreviousTab, L"Previous tab");
    AppendMenuW(view, MF_STRING, NextTab, L"Next tab");
    AppendMenuW(view, MF_STRING, PreviousPage, L"Previous page");
    AppendMenuW(view, MF_STRING, NextPage, L"Next page");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, Appearance, L"&Appearance...");
    AppendMenuW(view, MF_STRING, HotkeySettings, L"&Keyboard shortcuts...");
    AppendMenuW(view, MF_STRING, SingleInstance, L"Single instance (restart required)");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), L"&Edit");
    AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");
    return root;
}
void context_menu(State& s, LPARAM lp) {
    if (s.busy || s.current.empty())
        return;
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (pt.x == -1 && pt.y == -1) {
        RECT item{};
        int focused = ListView_GetNextItem(s.list, -1, LVNI_FOCUSED);
        if (focused >= 0 && ListView_GetItemRect(s.list, focused, &item, LVIR_BOUNDS)) {
            pt = {item.left, item.bottom};
            ClientToScreen(s.list, &pt);
        } else
            GetCursorPos(&pt);
    } else {
        POINT client = pt;
        ScreenToClient(s.list, &client);
        LVHITTESTINFO hit{};
        hit.pt = client;
        int item = ListView_HitTest(s.list, &hit);
        if (item >= 0 && !(ListView_GetItemState(s.list, item, LVIS_SELECTED) & LVIS_SELECTED)) {
            ListView_SetItemState(s.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(s.list, item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }
    auto rows = selected_rows(s);
    auto menu = CreatePopupMenu();
    if (!menu)
        return;
    auto add = [&](int id, const wchar_t* label, bool enabled = true) {
        auto text = menu_label(s, id, label);
        AppendMenuW(menu, MF_STRING | (enabled ? MF_ENABLED : MF_GRAYED), id, text.c_str());
    };
    add(EnterFolder, L"Open folder", rows.size() == 1 && rows.front().directory);
    add(OpenEntry, L"Open in associated app...", rows.size() == 1 && !rows.front().directory);
    add(OpenNested, L"Open as nested archive", rows.size() == 1 && !rows.front().directory);
    add(ExtractSelected, L"Extract selected...", !rows.empty());
    add(ExtractAll, L"Extract all...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(Add, L"Add files or folders...", s.parents.empty());
    add(NewFolder, L"New folder...", s.parents.empty());
    add(Rename, L"Rename...", s.parents.empty() && rows.size() == 1);
    add(Remove, L"Remove", s.parents.empty() && !rows.empty());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(CopyPaths, L"Copy archive paths", !rows.empty());
    add(Properties, L"Properties");
    add(Refresh, L"Refresh");
    auto id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, s.hwnd, nullptr);
    DestroyMenu(menu);
    if (id)
        SendMessageW(s.hwnd, WM_COMMAND, id, 0);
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
        if (value && !s->progress.cancel)
            *value = ask_password(hwnd);
        if (value && !*value)
            s->progress.cancel = true;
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
        if (d->CtlType == ODT_TAB && d->hwndItem == s->tabBar && d->itemID < s->tabs.size()) {
            const bool selected = d->itemID == s->activeTab;
            auto fill = selected ? (s->highContrast ? GetSysColor(COLOR_HIGHLIGHT)
                                    : s->dark       ? RGB(53, 71, 95)
                                                    : RGB(219, 233, 251))
                                 : s->panel();
            auto fg = selected && s->highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : s->fg();
            const auto text = tab_title(selected ? static_cast<const ArchiveView&>(*s) : s->tabs[d->itemID]);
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
            rebuild(*s, s->directory, read_edit(hwnd, Search), column,
                    s->sortColumn == column ? !s->descending : false);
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
            if (i >= 0 && s->pageStart + static_cast<size_t>(i) < s->rows.size()) {
                auto index = s->pageStart + static_cast<size_t>(i);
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
            if (!s->busy)
                rebuild(*s, s->directory, read_edit(hwnd, Search), s->sortColumn, s->descending);
            return 0;
        }
        if (wp != 1)
            break;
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
                return 0;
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
            s->progress.cancel = true;
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (s->coordinator)
            s->coordinator->unpublish(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    // Configure protection before loading the archive engine or opening user files.
    (void)chaoszip::security::harden_process();
    if (!supported()) {
        MessageBoxW(nullptr, L"Windows 11 25H2 (build 26200) or newer is required.", L"chaos.zip", MB_ICONERROR);
        return 1;
    }
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (...) {
        return 1;
    }
    INITCOMMONCONTROLSEX cc{sizeof(cc),
                            ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_TAB_CLASSES};
    InitCommonControlsEx(&cc);
    State s;
    try {
        std::wstring path(32768, L'\0');
        auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length && length < path.size()) {
            path.resize(length);
            s.executable = fs::path(path);
            s.configPath = s.executable.parent_path() / cfg::filename;
            s.config = cfg::load(s.configPath);
        } else
            s.configLoadFailed = true;
    } catch (...) {
        s.configLoadFailed = true;
    }
    inst::Request request;
    try {
        if (s.executable.empty())
            throw std::runtime_error("Cannot locate executable");
        request = startup_request();
        s.singleInstance = s.config.single_instance;
        if (s.singleInstance) {
            s.coordinator = std::make_unique<inst::Coordinator>(inst::scope(s.executable));
            if (!s.coordinator->acquire_or_forward(request, s.executable))
                return 0;
        }
    } catch (const std::exception& e) {
        MessageBoxW(nullptr, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
        return 1;
    }
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.lpfnWndProc = wnd;
    wc.lpszClassName = L"chaoszip.Main";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CHAOSZIP));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm =
        reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_CHAOSZIP), IMAGE_ICON,
                                           GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!RegisterClassExW(&wc))
        return 1;
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"chaos.zip", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                              CW_USEDEFAULT, 900, 620, nullptr, nullptr, instance, &s);
    if (!hwnd)
        return 1;
    try {
        if (s.coordinator)
            s.coordinator->publish(hwnd);
    } catch (const std::exception& e) {
        MessageBoxW(hwnd, wide(e.what()).c_str(), L"chaos.zip", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }
    winrt::Windows::UI::ViewManagement::UISettings settings{nullptr};
    winrt::event_token textToken{};
    bool subscribed = false;
    try {
        settings = winrt::Windows::UI::ViewManagement::UISettings();
        textToken = settings.TextScaleFactorChanged(
            [hwnd](auto const&, auto const&) { PostMessageW(hwnd, textScaleChanged, 0, 0); });
        subscribed = true;
    } catch (...) {
    }
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    if (s.configLoadFailed)
        MessageBoxW(hwnd, L"Could not load chaoszip.ini. Default settings are active for this session.",
                    L"chaos.zip configuration", MB_ICONWARNING);
    if (!request.paths.empty()) {
        s.openRequests.push_back(std::move(request));
        if (!SetTimer(hwnd, 3, 150, nullptr)) {
            MessageBoxW(hwnd, L"Cannot queue archive open request.", L"chaos.zip", MB_ICONERROR);
            DestroyWindow(hwnd);
            return 1;
        }
    }
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (dispatch_shortcut(s, msg))
            continue;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (subscribed)
        try {
            settings.TextScaleFactorChanged(textToken);
        } catch (...) {
        }
    return static_cast<int>(msg.wParam);
}
