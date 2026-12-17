#include "archive/archive.hpp"
#include <algorithm>
#include <cwctype>
#include <stdexcept>
#include <array>
#include <string_view>
#include <ranges>

namespace chaoszip {
fs::path safe_relative(std::wstring name) {
    std::ranges::replace(name, L'/', L'\\');
    if (name.empty() || name.front() == L'\\' || name.back() == L'\\')
        throw std::runtime_error("Invalid archive path");
    fs::path result;
    size_t start = 0;
    while (start < name.size()) {
        auto end = name.find(L'\\', start);
        auto part = name.substr(start, end == std::wstring::npos ? end : end - start);
        if (part.empty() || part == L"." || part == L".." || part.back() == L'.' || part.back() == L' ' ||
            part.find_first_of(L"<>:\"|?*") != std::wstring::npos ||
            std::ranges::any_of(part, [](wchar_t c) { return c < 32; }))
            throw std::runtime_error("Unsafe archive path");
        auto base = part.substr(0, part.find(L'.'));
        while (!base.empty() && base.back() == L' ')
            base.pop_back();
        std::ranges::transform(base, base.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
        constexpr std::array<std::wstring_view, 6> devices{L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
        if (std::ranges::contains(devices, std::wstring_view{base}) ||
            (base.size() == 4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
             std::wstring_view(L"123456789\u00b9\u00b2\u00b3").contains(base[3])))
            throw std::runtime_error("Reserved Windows device name");
        result /= part;
        if (end == std::wstring::npos)
            break;
        start = end + 1;
    }
    return result;
}
}
