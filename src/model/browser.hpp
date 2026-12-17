#pragma once
#include "archive/archive.hpp"

namespace chaoszip {
// Own the engine-order entries and a case-sensitive normalized path index.
// The index is immutable after construction and moves with the archive view.
class ArchiveIndex {
public:
    ArchiveIndex() = default;
    explicit ArchiveIndex(std::vector<Entry>, Progress* = nullptr);
    ArchiveIndex(const ArchiveIndex&) = delete;
    ArchiveIndex& operator=(const ArchiveIndex&) = delete;
    ArchiveIndex(ArchiveIndex&&) noexcept = default;
    ArchiveIndex& operator=(ArchiveIndex&&) noexcept = default;
    [[nodiscard]] std::span<const Entry> entries() const noexcept { return entries_; }
    [[nodiscard]] const std::wstring& path(uint32_t index) const { return paths_.at(index); }
    // Engine indices in ordinal path order. The returned span is valid for
    // the lifetime of this index and includes only paths with this prefix.
    [[nodiscard]] std::span<const uint32_t> range(std::wstring_view prefix) const noexcept;
private:
    std::vector<Entry> entries_;
    std::vector<std::wstring> paths_;
    std::vector<uint32_t> order_;
};
struct BrowserRow {
    std::wstring name;
    std::wstring path;
    std::optional<uint32_t> index;
    bool directory{};
};
struct BrowserOptions {
    std::wstring_view directory;
    std::wstring_view query;
    int sort_column = 0;
    bool descending = false;
    Progress* progress = nullptr;
};
[[nodiscard]] std::wstring archive_path(std::wstring path);
[[nodiscard]] std::wstring parent_directory(std::wstring_view path);
[[nodiscard]] std::vector<BrowserRow> browse(const ArchiveIndex&, const BrowserOptions& = {});
// Rename a visible file or directory, including implicit directory descendants.
[[nodiscard]] std::vector<RenameEntry> rename_entries(const ArchiveIndex&, const BrowserRow&,
                                                      std::wstring_view leaf);
[[nodiscard]] std::vector<uint32_t> selected_indices(const ArchiveIndex&, std::span<const BrowserRow>);
}
