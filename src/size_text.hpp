#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

namespace chaoszip::display {
inline constexpr std::array units{L"B", L"KiB", L"MiB", L"GiB", L"TiB", L"PiB", L"EiB"};

// Integer arithmetic preserves the complete uint64_t range, including EiB.
// Use one decimal for binary multiples, promoting a rounded 1024.0 to the next unit.
[[nodiscard]] inline std::wstring size_text(uint64_t bytes) {
    if (bytes < 1024)
        return std::format(L"{} B", bytes);
    uint64_t divisor = 1024;
    size_t unit = 1;
    while (unit + 1 < units.size() && bytes / divisor >= 1024) {
        divisor *= 1024;
        ++unit;
    }
    // The largest divisor is 2^60; 10 * remainder + divisor / 2 fits uint64_t.
    auto tenths = (bytes / divisor) * 10 + ((bytes % divisor) * 10 + divisor / 2) / divisor;
    if (tenths >= 10240 && unit + 1 < units.size()) {
        ++unit;
        tenths = 10;
    }
    return std::format(L"{}.{} {}", tenths / 10, tenths % 10, units[unit]);
}
[[nodiscard]] inline std::wstring size_detail(uint64_t bytes) {
    if (bytes < 1024)
        return size_text(bytes);
    return std::format(L"{} ({} bytes)", size_text(bytes), bytes);
}
[[nodiscard]] inline std::wstring rate_text(double bytes_per_second) {
    if (!std::isfinite(bytes_per_second) || bytes_per_second < 0)
        return L"—";
    size_t unit = 0;
    while (bytes_per_second >= 1024.0 && unit + 1 < units.size()) {
        bytes_per_second /= 1024.0;
        ++unit;
    }
    if (bytes_per_second >= 1023.95 && unit + 1 < units.size()) {
        bytes_per_second /= 1024.0;
        ++unit;
    }
    return std::format(L"{:.1f} {}/s", bytes_per_second, units[unit]);
}
}
