#pragma once
#include "model/browser.hpp"

namespace chaoszip::model {
struct ExportPlan {
    std::vector<uint32_t> indices;
    std::vector<fs::path> roots;
};
// Select files and directory descendants without exporting any unselected sibling.
[[nodiscard]] ExportPlan export_plan(std::span<const Entry>, std::span<const BrowserRow>);
}
