#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

namespace chaoszip::display {
enum class UnitSystem { iec, si };
inline constexpr std::array binary_units{L"B", L"KiB", L"MiB", L"GiB", L"TiB", L"PiB", L"EiB"};
inline constexpr std::array decimal_units{L"B", L"kB", L"MB", L"GB", L"TB", L"PB", L"EB"};
[[nodiscard]] constexpr uint64_t base(UnitSystem system) noexcept {
    return system == UnitSystem::si ? 1000 : 1024;
}
[[nodiscard]] constexpr const auto& units(UnitSystem system) noexcept {
    return system == UnitSystem::si ? decimal_units : binary_units;
}
// Integer arithmetic preserves the complete uint64_t range, including EiB/EB.
[[nodiscard]] inline std::wstring size_text(uint64_t bytes, UnitSystem system = UnitSystem::iec) {
    const auto radix = base(system);
    const auto& names = units(system);
    if (bytes < radix)
        return std::format(L"{} B", bytes);
    uint64_t divisor = radix;
    size_t unit = 1;
    while (unit + 1 < names.size() && bytes / divisor >= radix) {
        divisor *= radix;
        ++unit;
    }
    // The largest divisor is 2^60, so 10 * remainder + divisor / 2 fits uint64_t.
    auto tenths = (bytes / divisor) * 10 + ((bytes % divisor) * 10 + divisor / 2) / divisor;
    if (tenths >= radix * 10 && unit + 1 < names.size()) {
        ++unit;
        tenths = 10;
    }
    return std::format(L"{}.{} {}", tenths / 10, tenths % 10, names[unit]);
}
[[nodiscard]] inline std::wstring size_detail(uint64_t bytes, UnitSystem system = UnitSystem::iec) {
    if (bytes < base(system))
        return size_text(bytes, system);
    return std::format(L"{} ({} bytes)", size_text(bytes, system), bytes);
}
[[nodiscard]] inline std::wstring rate_text(double bytes_per_second, UnitSystem system = UnitSystem::iec) {
    if (!std::isfinite(bytes_per_second) || bytes_per_second < 0)
        return L"—";
    const auto radix = static_cast<double>(base(system));
    const auto& names = units(system);
    size_t unit = 0;
    while (bytes_per_second >= radix && unit + 1 < names.size()) {
        bytes_per_second /= radix;
        ++unit;
    }
    if (bytes_per_second >= radix - 0.05 && unit + 1 < names.size()) {
        bytes_per_second /= radix;
        ++unit;
    }
    return std::format(L"{:.1f} {}/s", bytes_per_second, names[unit]);
}
}
