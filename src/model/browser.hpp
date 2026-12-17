#pragma once
#include "archive/archive.hpp"

namespace chaoszip {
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
[[nodiscard]] std::vector<BrowserRow> browse(std::span<const Entry>, const BrowserOptions& = {});
// Rename a visible file or directory, including implicit directory descendants.
[[nodiscard]] std::vector<RenameEntry> rename_entries(std::span<const Entry>, const BrowserRow&,
                                                      std::wstring_view leaf);
[[nodiscard]] std::vector<uint32_t> selected_indices(std::span<const Entry>, std::span<const BrowserRow>);
}
