#pragma once
#include "model/browser.hpp"
#include <memory>
#include <utility>

namespace chaoszip::model {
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
// The owner thread changes tabs only while no worker is using the active view.
class Workspace {
public:
    Workspace() = default;
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    [[nodiscard]] size_t count() const noexcept {
        return views_.size();
    }
    [[nodiscard]] size_t active_index() const noexcept {
        return active_;
    }
    [[nodiscard]] ArchiveView& active() noexcept {
        return views_[active_];
    }
    [[nodiscard]] const ArchiveView& active() const noexcept {
        return views_[active_];
    }
    [[nodiscard]] const ArchiveView& view(size_t index) const {
        return views_.at(index);
    }
    [[nodiscard]] bool select(size_t index) noexcept;
    void append();
    void close_active();

private:
    std::vector<ArchiveView> views_ = std::vector<ArchiveView>(1);
    size_t active_ = 0;
};
}
