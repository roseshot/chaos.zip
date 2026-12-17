#include "model/workspace.hpp"
#include <algorithm>
#include <stdexcept>

namespace chaoszip::model {
Revision revision(const fs::path& path) {
    return {fs::file_size(path), fs::last_write_time(path)};
}
void check_revision(const fs::path& path, const Revision& expected) {
    if (revision(path) != expected)
        throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
}
bool Workspace::select(size_t index) noexcept {
    if (index >= views_.size() || index == active_)
        return false;
    active_ = index;
    return true;
}
void Workspace::append() {
    views_.emplace_back();
    active_ = views_.size() - 1;
}
void Workspace::close_active() {
    if (views_.size() == 1) {
        views_.front() = ArchiveView{};
        return;
    }
    views_.erase(views_.begin() + static_cast<std::ptrdiff_t>(active_));
    active_ = std::min(active_, views_.size() - 1);
}
}
