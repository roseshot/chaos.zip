#pragma once
#include <Windows.h>
#include <CommCtrl.h>
#include <d2d1.h>
#include <dwrite_1.h>
#include <wrl/client.h>
#include <cmath>
#include <string>
#include <unordered_map>

namespace chaoszip::ui {
using Microsoft::WRL::ComPtr;
class OwnedFont {
public:
    OwnedFont() = default;
    explicit OwnedFont(HFONT value) noexcept : value_(value) {}
    ~OwnedFont() {
        reset();
    }
    OwnedFont(const OwnedFont&) = delete;
    OwnedFont& operator=(const OwnedFont&) = delete;
    [[nodiscard]] HFONT get() const noexcept {
        return value_;
    }
    void reset(HFONT value = nullptr) noexcept {
        if (value_ == value)
            return;
        if (value_)
            DeleteObject(value_);
        value_ = value;
    }

private:
    HFONT value_{};
};
struct RenderResources {
    UINT dpi = 96;
    bool dark = false, highContrast = false;
    double textScale = 1.0, layoutScale = 1.0, fontScale = 1.0;
    std::wstring uiFamily, listFamily, monoFamily, cjkFamily;
    OwnedFont uiFont, listFont, monoFont;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> title, subtitle, listText, metricText;
    ComPtr<ID2D1DCRenderTarget> dcTarget;
    void initialize(UINT windowDpi) noexcept;
    void change_dpi(UINT windowDpi) noexcept;
    void discard_targets() noexcept;
    [[nodiscard]] int px(int n) const {
        return static_cast<int>(std::lround(n * layoutScale * dpi / 96.0));
    }
    [[nodiscard]] float dip(double n) const {
        return static_cast<float>(n * layoutScale);
    }
    [[nodiscard]] float font_dip(unsigned pt) const {
        return static_cast<float>(pt * (96.0 / 72.0) * fontScale);
    }
    [[nodiscard]] COLORREF fg() const {
        return highContrast ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(238, 238, 238) : RGB(28, 28, 28);
    }
    [[nodiscard]] COLORREF bg() const {
        return highContrast ? GetSysColor(COLOR_WINDOW) : dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
    }
    [[nodiscard]] COLORREF panel() const {
        return highContrast ? GetSysColor(COLOR_WINDOW) : dark ? RGB(40, 40, 40) : RGB(255, 255, 255);
    }
};
// Shared Shell list is borrowed. Only the cached indexes are owned here.
struct FileIcons {
    HIMAGELIST shellImages{};
    int folderImage = -1, genericImage = -1;
    std::unordered_map<std::wstring, int> fileImages;
};
}
