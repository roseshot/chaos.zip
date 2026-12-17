#pragma once
#include "model/workspace.hpp"
#include <chrono>
namespace chaoszip::ui {
// Written by the worker; consumed by the UI only after task.join().
struct PendingResult {
    std::wstring completionMessage;
    fs::path pendingPath;
    std::unique_ptr<model::TemporaryDirectory> pendingTemp;
    fs::path pendingExternal;
    std::optional<model::ExternalCopy> pendingExternalCopy;
    enum class Transition { none, normal, nested, parent } transition = Transition::none;
    ArchiveIndex pendingContents;
    std::vector<BrowserRow> pendingRows;
    bool pendingView = false;
    std::wstring viewDirectory, viewQuery;
    int viewSort = 0;
    bool viewDescending = false;
    bool pendingReady = false;
    ArchiveRevision pendingRevision{};
    std::wstring pendingFormat;
};
struct TransferSample {
    std::chrono::steady_clock::time_point sampled{};
    uint64_t previousRead{}, previousWrite{}, previousDone{};
    Phase previousPhase = Phase::idle;
    ProgressUnit previousUnit = ProgressUnit::unknown;
    double readRate{}, writeRate{}, workRate{};
};
}
