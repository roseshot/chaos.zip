#pragma once
#include "ui/state.hpp"
#include <functional>
namespace chaoszip::ui {

using Job = std::move_only_function<void()>;
void start(State&, std::wstring, Job);
void poll_job(State&);
void controls(State&);
void load_pending(State&, const fs::path&, const ReadOptions& = {}, const ParentArchive* = nullptr);
}
