#include "model/browser.hpp"
#include <Windows.h>
#include <algorithm>
#include <map>
#include <set>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace chaoszip {
std::wstring archive_path(std::wstring path) {
    std::ranges::replace(path, L'/', L'\\');
    while (!path.empty() && path.back() == L'\\')
        path.pop_back();
    return path;
}
std::wstring parent_directory(std::wstring_view path) {
    auto pos = path.rfind(L'\\');
    return pos == std::wstring_view::npos ? std::wstring{} : std::wstring(path.substr(0, pos));
}
namespace {
int compare(std::wstring_view a, std::wstring_view b) {
    if (a.empty() || b.empty())
        return a.empty() ? (b.empty() ? 0 : -1) : 1;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) -
           CSTR_EQUAL;
}
bool matches(std::wstring_view text, std::wstring_view query) {
    if (query.empty())
        return true;
    if (text.empty())
        return false;
    return FindStringOrdinal(FIND_FROMSTART, text.data(), static_cast<int>(text.size()), query.data(),
                             static_cast<int>(query.size()), TRUE) >= 0;
}
}
ArchiveIndex::ArchiveIndex(std::vector<Entry> entries, Progress* progress) : entries_(std::move(entries)) {
    if (progress)
        progress->begin(Phase::listing, ProgressUnit::items, entries_.size());
    paths_.reserve(entries_.size());
    order_.reserve(entries_.size());
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (progress && progress->cancel)
            throw std::runtime_error("Cancelled");
        paths_.push_back(archive_path(entries_[i].path));
        order_.push_back(static_cast<uint32_t>(i));
        if (progress)
            progress->completed = i + 1;
    }
    if (progress)
        progress->begin(Phase::listing);
    std::ranges::sort(order_, [&](uint32_t a, uint32_t b) {
        if (progress && progress->cancel)
            throw std::runtime_error("Cancelled");
        const int order = paths_[a].compare(paths_[b]);
        return order ? order < 0 : a < b;
    });
    if (progress && progress->cancel)
        throw std::runtime_error("Cancelled");
}
std::span<const uint32_t> ArchiveIndex::range(std::wstring_view prefix) const noexcept {
    if (prefix.empty() || order_.empty())
        return order_;
    const auto first = std::lower_bound(order_.begin(), order_.end(), prefix, [&](uint32_t i, std::wstring_view value) {
        return paths_[i].compare(value) < 0;
    });
    const auto last = std::partition_point(
        first, order_.end(), [&](uint32_t i) { return std::wstring_view(paths_[i]).starts_with(prefix); });
    return std::span<const uint32_t>(order_).subspan(static_cast<size_t>(first - order_.begin()),
                                                     static_cast<size_t>(last - first));
}
std::vector<BrowserRow> browse(const ArchiveIndex& archive, const BrowserOptions& options) {
    std::vector<BrowserRow> rows;
    std::map<std::wstring, size_t> folders;
    const auto entries = archive.entries();
    const auto prefix = options.directory.empty() ? std::wstring{} : std::wstring(options.directory) + L"\\";
    const auto candidates = archive.range(prefix);
    if (options.progress)
        options.progress->begin(Phase::listing, ProgressUnit::items, candidates.size());
    for (size_t position = 0; position < candidates.size(); ++position) {
        if (options.progress) {
            if (options.progress->cancel)
                throw std::runtime_error("Cancelled");
            options.progress->completed = position + 1;
        }
        const auto i = candidates[position];
        const auto& entry = entries[i];
        const auto& path = archive.path(i);
        if (path.size() <= prefix.size()) {
            if (prefix.empty() && matches(entry.path, options.query))
                rows.push_back({entry.path, path, i, entry.directory});
            continue;
        }
        auto relative = std::wstring_view(path).substr(prefix.size());
        if (relative.front() == L'\\' || !options.query.empty()) {
            if (matches(relative, options.query))
                rows.push_back({std::wstring(relative), path, i, entry.directory});
            continue;
        }
        const auto slash = relative.find(L'\\');
        if (slash != std::wstring_view::npos || entry.directory) {
            auto name = std::wstring(relative.substr(0, slash));
            auto full = prefix + name;
            // Sorted paths make each descendant range contiguous. A normal
            // directory view needs one folder row, not every descendant.
            // Search deliberately visits every candidate within its scope.
            if (slash != std::wstring_view::npos)
                position += archive.range(full + L"\\").size() - 1;
            auto [it, inserted] = folders.try_emplace(full, rows.size());
            if (inserted)
                rows.push_back({std::move(name), std::move(full), std::nullopt, true});
            if (slash == std::wstring_view::npos)
                rows[it->second].index = i;
        } else
            rows.push_back({std::wstring(relative), path, i, false});
    }
    if (options.progress) {
        if (options.progress->cancel)
            throw std::runtime_error("Cancelled");
        options.progress->completed = candidates.size();
        options.progress->begin(Phase::listing);
    }
    std::ranges::sort(rows, [&](const BrowserRow& a, const BrowserRow& b) {
        if (options.progress && options.progress->cancel)
            throw std::runtime_error("Cancelled");
        if (a.directory != b.directory)
            return a.directory;
        auto metric = [&](const BrowserRow& x) -> uint64_t {
            if (!x.index)
                return 0;
            const auto& e = entries[*x.index];
            switch (options.sort_column) {
            case 1:
                return e.size;
            case 3:
                return e.packed;
            case 4:
                return e.encrypted;
            default:
                return 0;
            }
        };
        int order = 0;
        if (options.sort_column == 1 || options.sort_column == 3 || options.sort_column == 4) {
            auto x = metric(a), y = metric(b);
            order = x < y ? -1 : x > y ? 1 : 0;
        }
        if (!order)
            order = compare(a.name, b.name);
        if (!order)
            order = a.path.compare(b.path);
        if (!order)
            return a.index < b.index;
        return options.descending ? order > 0 : order < 0;
    });
    if (options.progress && options.progress->cancel)
        throw std::runtime_error("Cancelled");
    return rows;
}
std::vector<uint32_t> selected_indices(const ArchiveIndex& archive, std::span<const BrowserRow> selection) {
    const auto entries = archive.entries();
    std::set<std::wstring, std::less<>> directories;
    std::vector<uint32_t> result;
    for (const auto& row : selection) {
        if (row.index) {
            if (*row.index >= entries.size())
                throw std::invalid_argument("Invalid archive selection");
            result.push_back(*row.index);
        }
        if (row.directory)
            directories.insert(row.path);
    }
    for (const auto& directory : directories) {
        // A selected ancestor already contributes the entire subtree.
        bool covered = false;
        for (auto parent = parent_directory(directory); !parent.empty(); parent = parent_directory(parent))
            if (directories.contains(parent)) {
                covered = true;
                break;
            }
        if (covered)
            continue;
        for (auto i : archive.range(directory)) {
            if (archive.path(i) != directory)
                break;
            if (entries[i].directory)
                result.push_back(i);
        }
        if (!directory.empty()) {
            const auto descendants = archive.range(directory + L"\\");
            result.insert(result.end(), descendants.begin(), descendants.end());
        }
    }
    std::ranges::sort(result);
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
std::vector<RenameEntry> rename_entries(const ArchiveIndex& archive, const BrowserRow& row, std::wstring_view leaf) {
    const auto entries = archive.entries();
    auto name = safe_relative(std::wstring(leaf));
    if (name.has_parent_path())
        throw std::invalid_argument("Enter a single file or folder name");
    auto target = (fs::path(parent_directory(row.path)) / name).wstring();
    std::vector<RenameEntry> result;
    if (!row.directory) {
        if (!row.index || *row.index >= entries.size())
            throw std::invalid_argument("No archive entry selected");
        result.push_back({*row.index, std::move(target)});
        return result;
    }
    if (row.path != target) {
        const auto same = archive.range(target);
        if ((!same.empty() && archive.path(same.front()) == target) || !archive.range(target + L"\\").empty())
            throw std::invalid_argument("Rename target directory already exists");
    }
    for (auto i : archive.range(row.path)) {
        if (archive.path(i) != row.path)
            break;
        if (entries[i].directory)
            result.push_back({i, target});
    }
    for (auto i : archive.range(row.path + L"\\"))
        result.push_back({i, target + archive.path(i).substr(row.path.size())});
    if (result.empty())
        throw std::invalid_argument("No archive entries selected");
    std::ranges::sort(result, {}, &RenameEntry::index);
    return result;
}
}
