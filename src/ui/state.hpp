#pragma once
#include "archive/archive.hpp"
#include "model/browser.hpp"
#include "model/workspace.hpp"
#include "model/task.hpp"
#include "ui/job_state.hpp"
#include "settings/session.hpp"
#include "platform/instance.hpp"
#include "ui/commands.hpp"
#include "ui/window_controls.hpp"
#include "ui/render_resources.hpp"
#include <Windows.h>
#include <deque>
#include <memory>
#include <stdexcept>
namespace chaoszip::ui {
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
    WindowControls window;
    model::Workspace workspace;
    RenderResources render;
    FileIcons icons;
    bool busy = false, closing = false;
    cfg::Session settings;
    fs::path executable;
    bool singleInstance = false;
    std::unique_ptr<inst::Coordinator> coordinator;
    std::deque<inst::Request> openRequests;
    PendingResult result;
    TransferSample telemetry;
    bool resetting = false;
    std::wstring message = L"Open an archive or create a new one.";
    // Destroyed first, before any state captured by the worker.
    model::Task task;
};
std::wstring wide(const char*);
inline constexpr UINT requestPassword = WM_APP + 1;
inline constexpr UINT textScaleChanged = WM_APP + 2;
}
