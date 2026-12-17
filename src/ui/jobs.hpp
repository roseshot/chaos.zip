#pragma once
#include "ui/state.hpp"
#include <functional>
namespace chaoszip::ui {

using Job = model::Task::Work;
void start(State&, std::wstring, Job);
void poll_job(State&);
void controls(State&);
enum class ViewPolicy { reset, retain };
void load_pending(State&, const fs::path&, const ReadOptions& = {}, ViewPolicy = ViewPolicy::reset,
                  const ParentArchive* = nullptr);
}
