#include "model/workspace.hpp"
#include <algorithm>
#include <stdexcept>

namespace chaoszip::model {
void check_revision(const ArchiveRevision& expected) {
    for (const auto& part : expected.parts) {
        std::error_code ec;
        const auto size = fs::file_size(part.path, ec);
        if (ec || size != part.size)
            throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
        const auto modified = fs::last_write_time(part.path, ec);
        if (ec || modified != part.modified)
            throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
    }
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
