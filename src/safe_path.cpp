#include "archive.hpp"
#include <algorithm>
#include <cwctype>
#include <stdexcept>

namespace chaos {
fs::path safe_relative(std::wstring name) {
    std::replace(name.begin(), name.end(), L'/', L'\\');
    if (name.empty() || name.front() == L'\\' || name.back() == L'\\')
        throw std::runtime_error("Invalid archive path");
    fs::path result;
    size_t start = 0;
    while (start < name.size()) {
        auto end = name.find(L'\\', start);
        auto part = name.substr(start, end == std::wstring::npos ? end : end-start);
        if (part.empty() || part == L"." || part == L".." || part.back() == L'.' ||
            part.back() == L' ' || part.find_first_of(L"<>:\"|?*") != std::wstring::npos ||
            std::any_of(part.begin(), part.end(), [](wchar_t c){return c < 32;}))
            throw std::runtime_error("Unsafe archive path");
        auto base = part.substr(0, part.find(L'.'));
        while (!base.empty() && base.back()==L' ') base.pop_back();
        std::transform(base.begin(),base.end(),base.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towupper(c));});
        if (base==L"CON" || base==L"PRN" || base==L"AUX" || base==L"NUL" ||
            base==L"CONIN$" || base==L"CONOUT$" ||
            (base.size()==4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
             (std::wstring(L"123456789\u00b9\u00b2\u00b3").find(base[3])!=std::wstring::npos)))
            throw std::runtime_error("Reserved Windows device name");
        result /= part;
        if (end == std::wstring::npos) break;
        start = end+1;
    }
    return result;
}
}
