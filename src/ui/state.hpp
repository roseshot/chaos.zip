#pragma once
#include "archive/archive.hpp"
#include "model/browser.hpp"
#include "model/workspace.hpp"
#include "model/task.hpp"
#include "ui/job_state.hpp"
#include "settings/config.hpp"
#include "platform/instance.hpp"
#include "ui/commands.hpp"
#include <Windows.h>
#include <CommCtrl.h>
#include <d2d1.h>
#include <dwrite_1.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <stdexcept>
namespace chaoszip::ui {
using Microsoft::WRL::ComPtr;
namespace ap = chaoszip::appearance;
namespace cfg = chaoszip::config;
namespace inst = chaoszip::instance;
using model::ArchiveView;
using model::ExternalCopy;
using model::ParentArchive;
using model::Revision;
using model::TemporaryDirectory;
using model::revision;
using model::check_revision;
struct State {
    HWND hwnd{}, list{}, status{}, previous{}, next{}, up{}, address{}, search{}, meter{}, metrics{}, tabBar{};
    model::Workspace workspace;
    HMENU menu{};
    std::array<HWND, 7> buttons{};
    UINT dpi = 96;
    bool dark = false, busy = false, closing = false, highContrast = false;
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
    PendingResult result;
    TransferSample telemetry;
    bool resetting = false;
    std::wstring message = L"Open an archive or create a new one.";
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> title, subtitle, listText, metricText;
    ComPtr<ID2D1DCRenderTarget> dcTarget;
    // Destroyed first, before any state captured by the worker.
    model::Task task;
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
std::wstring wide(const char*);
inline constexpr UINT requestPassword = WM_APP + 1;
inline constexpr UINT textScaleChanged = WM_APP + 2;
}
