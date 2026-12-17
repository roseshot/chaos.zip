#include "i18n/i18n.hpp"
#include <array>
#include <algorithm>
#include <climits>
#include <atomic>
#include <vector>
#include <stdexcept>

namespace chaoszip::i18n {
namespace {
constexpr std::array catalog{
#define CZ_TEXT(id, en, hans, hant) std::array{en, hans, hant},
#include "i18n/catalog.inc"
#undef CZ_TEXT
};
static_assert(catalog.size() == static_cast<size_t>(Text::count));
static_assert([] {
    for (const auto& row : catalog)
        for (auto value : row)
            if (!value || !*value)
                return false;
    return true;
}());
std::atomic<Language> language{Language::en_us};
bool equal(std::wstring_view a, std::wstring_view b) noexcept {
    return a.size() == b.size() && CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                                        static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}
bool prefix(std::wstring_view value, std::wstring_view first) noexcept {
    return value.size() >= first.size() && equal(value.substr(0, first.size()), first) &&
           (value.size() == first.size() || value[first.size()] == L'-');
}
std::optional<Language> match(std::wstring_view value) noexcept {
    if (prefix(value, L"zh-Hant") || prefix(value, L"zh-TW") || prefix(value, L"zh-HK") || prefix(value, L"zh-MO"))
        return Language::zh_hant;
    if (prefix(value, L"zh"))
        return Language::zh_hans;
    if (prefix(value, L"en"))
        return Language::en_us;
    return {};
}
std::wstring utf8(std::string_view value) {
    if (value.empty())
        return {};
    if (value.size() > INT_MAX)
        return text(Text::unknown_error);
    const int count = static_cast<int>(value.size());
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), count, nullptr, 0);
    if (!size)
        return text(Text::unknown_error);
    std::wstring result(size, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), count, result.data(), size) != size)
        return text(Text::unknown_error);
    return result;
}
}
std::string_view tag(Preference choice) noexcept {
    switch (choice) {
    case Preference::en_us:
        return "en-US";
    case Preference::zh_hans:
        return "zh-Hans";
    case Preference::zh_hant:
        return "zh-Hant";
    default:
        return "system";
    }
}
Preference parse_preference(std::string_view value) noexcept {
    const auto matches = [&](std::string_view expected) {
        if (value.size() != expected.size())
            return false;
        auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 'a' - 'A') : ch; };
        for (size_t i = 0; i < value.size(); ++i)
            if (lower(value[i]) != lower(expected[i]))
                return false;
        return true;
    };
    if (matches("en-US"))
        return Preference::en_us;
    if (matches("zh-Hans"))
        return Preference::zh_hans;
    if (matches("zh-Hant"))
        return Preference::zh_hant;
    return Preference::system;
}
Language resolve(Preference choice, std::span<const std::wstring_view> preferred) noexcept {
    switch (choice) {
    case Preference::en_us:
        return Language::en_us;
    case Preference::zh_hans:
        return Language::zh_hans;
    case Preference::zh_hant:
        return Language::zh_hant;
    default:
        for (auto value : preferred)
            if (auto found = match(value))
                return *found;
        return Language::en_us;
    }
}
void initialize(Preference choice) {
    ULONG count{}, size{};
    std::vector<wchar_t> buffer;
    std::vector<std::wstring_view> preferred;
    if (choice == Preference::system && GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) &&
        size) {
        buffer.resize(size);
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, buffer.data(), &size)) {
            const auto* ptr = buffer.data();
            const auto* end = ptr + buffer.size();
            while (ptr < end && *ptr) {
                const auto* zero = std::find(ptr, end, L'\0');
                if (zero == end)
                    break;
                preferred.emplace_back(ptr, static_cast<size_t>(zero - ptr));
                ptr = zero + 1;
            }
        }
    }
    auto selected = resolve(choice, preferred);
    language.store(selected, std::memory_order_relaxed);
    // OS-owned dialogs may still fall back to installed Windows UI languages.
    // Double-NUL terminated language-name list for system-owned UI.
    std::wstring names(locale_name(selected));
    names.push_back(L'\0');
    ULONG applied{};
    if (!SetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, names.c_str(), &applied))
        SetThreadUILanguage(resource_language(selected));
}
Language current() noexcept {
    return language.load(std::memory_order_relaxed);
}
const wchar_t* text(Text id, Language selected) noexcept {
    const auto i = static_cast<size_t>(id);
    const auto j = static_cast<size_t>(selected);
    return i < catalog.size() ? catalog[i][j < 3 ? j : 0] : L"";
}
const wchar_t* text(Text id) noexcept {
    return text(id, current());
}
const wchar_t* locale_name(Language value) noexcept {
    switch (value) {
    case Language::zh_hans:
        return L"zh-CN";
    case Language::zh_hant:
        return L"zh-TW";
    default:
        return L"en-US";
    }
}
LANGID resource_language(Language value) noexcept {
    switch (value) {
    case Language::zh_hans:
        return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
    case Language::zh_hant:
        return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL);
    default:
        return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    }
}
INT_PTR dialog(HINSTANCE instance, LPCWSTR name, HWND owner, DLGPROC proc, LPARAM parameter) {
    auto resource = FindResourceExW(instance, RT_DIALOG, name, resource_language(current()));
    if (!resource)
        resource = FindResourceExW(instance, RT_DIALOG, name, resource_language(Language::en_us));
    if (!resource)
        return -1;
    auto loaded = LoadResource(instance, resource);
    auto data = loaded ? static_cast<const DLGTEMPLATE*>(LockResource(loaded)) : nullptr;
    if (!data)
        return -1;
    return DialogBoxIndirectParamW(instance, data, owner, proc, parameter);
}
std::wstring date_time(const SYSTEMTIME& value) {
    // Regional formatting is independent of the selected UI language.
    LPCWSTR locale = LOCALE_NAME_USER_DEFAULT;
    wchar_t date[128]{}, time[128]{};
    if (!GetDateFormatEx(locale, DATE_SHORTDATE, &value, nullptr, date, 128, nullptr) ||
        !GetTimeFormatEx(locale, 0, &value, nullptr, time, 128))
        return text(Text::unavailable);
    return std::wstring(date) + L" " + time;
}
namespace {
std::string english_error(Text id) {
    std::wstring_view value(text(id, Language::en_us));
    if (value.empty() || value.size() > INT_MAX)
        return "Operation failed";
    int count = static_cast<int>(value.size());
    int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), count, nullptr, 0, nullptr, nullptr);
    if (!size)
        return "Operation failed";
    std::string result(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), count, result.data(), size, nullptr,
                            nullptr) != size)
        return "Operation failed";
    return result;
}
}
Error::Error(Text id) : std::runtime_error(english_error(id)), id_(id) {}
std::wstring error_text(const std::exception& error) {
    if (auto localized = dynamic_cast<const Error*>(&error))
        return text(localized->id());
    auto detail = utf8(error.what());
    if (current() == Language::en_us)
        return detail;
    return format(Text::diagnostic, detail);
}
}
