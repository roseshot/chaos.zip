#pragma once
#include "archive/archive.hpp"
#include "model/browser.hpp"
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
struct Revision {
    uintmax_t size{};
    fs::file_time_type modified{};
    auto operator==(const Revision&) const -> bool = default;
};
Revision revision(const fs::path&);
void check_revision(const fs::path&, const Revision&);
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
std::wstring wide(const char*);
inline constexpr UINT requestPassword = WM_APP + 1;
inline constexpr UINT textScaleChanged = WM_APP + 2;
}
