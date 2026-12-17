#include "model/browser.hpp"
#include <Windows.h>
#include <algorithm>
#include <map>
#include <set>
#include <ranges>
#include <stdexcept>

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
std::vector<BrowserRow> browse(std::span<const Entry> entries, const BrowserOptions& options) {
    std::vector<BrowserRow> rows;
    std::map<std::wstring, size_t> folders;
    const auto prefix = options.directory.empty() ? std::wstring{} : std::wstring(options.directory) + L"\\";
    if (options.progress)
        options.progress->begin(Phase::listing, ProgressUnit::items, entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        if (options.progress) {
            if (options.progress->cancel)
                throw std::runtime_error("Cancelled");
            options.progress->completed = i + 1;
        }
        const auto& entry = entries[i];
        auto path = archive_path(entry.path);
        if (!path.starts_with(prefix))
            continue;
        if (path.size() <= prefix.size()) {
            if (prefix.empty() && matches(entry.path, options.query))
                rows.push_back({entry.path, path, static_cast<uint32_t>(i), entry.directory});
            continue;
        }
        auto relative = std::wstring_view(path).substr(prefix.size());
        if (relative.front() == L'\\') {
            if (matches(relative, options.query))
                rows.push_back({std::wstring(relative), std::move(path), static_cast<uint32_t>(i), entry.directory});
            continue;
        }
        if (!options.query.empty()) {
            if (matches(relative, options.query))
                rows.push_back({std::wstring(relative), std::move(path), static_cast<uint32_t>(i), entry.directory});
            continue;
        }
        const auto slash = relative.find(L'\\');
        if (slash != std::wstring_view::npos || entry.directory) {
            auto name = std::wstring(relative.substr(0, slash));
            auto full = prefix + name;
            auto [it, inserted] = folders.try_emplace(full, rows.size());
            if (inserted)
                rows.push_back({std::move(name), std::move(full), std::nullopt, true});
            if (slash == std::wstring_view::npos)
                rows[it->second].index = static_cast<uint32_t>(i);
        } else
            rows.push_back({std::wstring(relative), std::move(path), static_cast<uint32_t>(i), false});
    }
    if (options.progress)
        options.progress->begin(Phase::listing);
    std::ranges::stable_sort(rows, [&](const BrowserRow& a, const BrowserRow& b) {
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
    return rows;
}
std::vector<uint32_t> selected_indices(std::span<const Entry> entries, std::span<const BrowserRow> selection) {
    std::set<std::wstring, std::less<>> directories;
    std::set<uint32_t> result;
    for (const auto& row : selection) {
        if (row.index)
            result.insert(*row.index);
        if (row.directory)
            directories.insert(row.path);
    }
    if (!directories.empty())
        for (size_t i = 0; i < entries.size(); ++i) {
            auto path = archive_path(entries[i].path);
            if (entries[i].directory && directories.contains(path)) {
                result.insert(static_cast<uint32_t>(i));
                continue;
            }
            auto parent = parent_directory(path);
            while (!parent.empty()) {
                if (directories.contains(parent)) {
                    result.insert(static_cast<uint32_t>(i));
                    break;
                }
                parent = parent_directory(parent);
            }
        }
    return {result.begin(), result.end()};
}
std::vector<RenameEntry> rename_entries(std::span<const Entry> entries, const BrowserRow& row, std::wstring_view leaf) {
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
    // An implicit directory has no index; a path boundary includes its descendants.
    const auto prefix = row.path + L"\\";
    const auto targetPrefix = target + L"\\";
    if (row.path != target) {
        for (const auto& entry : entries) {
            auto path = archive_path(entry.path);
            if (path == target || path.starts_with(targetPrefix))
                throw std::invalid_argument("Rename target directory already exists");
        }
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        auto path = archive_path(entries[i].path);
        if (path == row.path && entries[i].directory)
            result.push_back({static_cast<uint32_t>(i), target});
        else if (path.starts_with(prefix))
            result.push_back({static_cast<uint32_t>(i), target + path.substr(row.path.size())});
    }
    if (result.empty())
        throw std::invalid_argument("No archive entries selected");
    return result;
}

}
