#include "model/export.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>
namespace chaoszip::model {
ExportPlan export_plan(const ArchiveIndex& archive, std::span<const BrowserRow> rows) {
    const auto entries = archive.entries();
    ExportPlan plan;
    plan.indices = selected_indices(archive, rows);
    if (plan.indices.empty())
        throw std::invalid_argument("No archive entries selected");
    std::set<fs::path> roots;
    for (auto index : plan.indices) {
        if (index >= entries.size())
            throw std::invalid_argument("Invalid archive selection");
        // Validate the actual engine entry before exposing any path to the Shell.
        (void)safe_relative(archive.path(index));
    }
    for (const auto& row : rows) {
        if (row.index && *row.index >= entries.size())
            throw std::invalid_argument("Invalid archive selection");
        if (!row.directory && (!row.index || entries[*row.index].directory))
            throw std::invalid_argument("Invalid file selection");
        auto root = safe_relative(row.directory ? row.path : archive.path(*row.index));
        roots.insert(std::move(root));
    }
    for (const auto& root : roots) {
        bool covered = false;
        for (auto parent = root.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            if (roots.contains(parent)) {
                covered = true;
                break;
            }
        }
        if (!covered)
            plan.roots.push_back(root);
    }
    if (plan.roots.empty())
        throw std::invalid_argument("No files to transfer");
    return plan;
}
}
