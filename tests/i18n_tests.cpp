#include "i18n/i18n.hpp"
#include "settings/config.hpp"
#include "settings/hotkeys.hpp"
#include "test_support.hpp"
#include "dialogs.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace chaoszip::tests {
namespace {
std::vector<std::wstring> fields(std::wstring_view value) {
    std::vector<std::wstring> result;
    for (size_t pos = 0; pos < value.size(); ++pos) {
        if (value[pos] == L'{') {
            if (pos + 1 < value.size() && value[pos + 1] == L'{') {
                ++pos;
                continue;
            }
            auto end = value.find(L'}', pos + 1);
            require(end != value.npos);
            result.emplace_back(value.substr(pos + 1, end - pos - 1));
            pos = end;
        } else if (value[pos] == L'}') {
            require(pos + 1 < value.size() && value[pos + 1] == L'}');
            ++pos;
        }
    }
    std::ranges::sort(result);
    return result;
}
BOOL CALLBACK collect_languages(HMODULE, LPCWSTR, LPCWSTR, WORD lang, LONG_PTR value) {
    // Fixed-size result avoids throwing through the Win32 callback.
    auto& mask = *reinterpret_cast<unsigned*>(value);
    using i18n::Language;
    if (lang == i18n::resource_language(Language::en_us))
        mask |= 1;
    if (lang == i18n::resource_language(Language::zh_hans))
        mask |= 2;
    if (lang == i18n::resource_language(Language::zh_hant))
        mask |= 4;
    return TRUE;
}
void native_resources() {
    std::wstring path(32768, L'\0');
    auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    require(length && length < path.size());
    path.resize(length);
    auto exe = std::filesystem::path(path).parent_path() / L"chaos.zip.exe";
    auto handle = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    require(handle != nullptr);
    struct Release {
        HMODULE value;
        ~Release() {
            FreeLibrary(value);
        }
    } release{handle};
    for (int id : {IDD_PASSWORD, IDD_CREATE_OPTIONS, IDD_ENTRY_NAME, IDD_APPEARANCE, IDD_SHORTCUTS, IDD_SHELL}) {
        unsigned mask{};
        require(EnumResourceLanguagesW(handle, RT_DIALOG, MAKEINTRESOURCEW(id), collect_languages,
                                       reinterpret_cast<LONG_PTR>(&mask)));
        require(mask == 7);
    }
}
}
void internationalization() {
    using i18n::Language;
    using i18n::Preference;
    using i18n::Text;
    using namespace std::literals;
    require(i18n::resolve(Preference::system, std::array{L"de-DE"sv, L"zh-HK"sv, L"en-US"sv}) == Language::zh_hant);
    require(i18n::resolve(Preference::system, std::array{L"ZH-hans-CN"sv}) == Language::zh_hans);
    require(i18n::resolve(Preference::system, std::array{L"zh-SG"sv}) == Language::zh_hans);
    require(i18n::resolve(Preference::system, std::array{L"zh-TW"sv}) == Language::zh_hant);
    require(i18n::resolve(Preference::system, std::array{L"en-GB"sv, L"zh-TW"sv}) == Language::en_us);
    require(i18n::resolve(Preference::system, std::array{L"ja-JP"sv}) == Language::en_us);
    require(i18n::resolve(Preference::zh_hant, std::array{L"en-US"sv}) == Language::zh_hant);
    for (auto choice : {Preference::system, Preference::en_us, Preference::zh_hans, Preference::zh_hant})
        require(i18n::parse_preference(i18n::tag(choice)) == choice);
    require(i18n::parse_preference("ZH-hAnT") == Preference::zh_hant);
    require(i18n::parse_preference("unknown") == Preference::system);
    for (size_t n = 0; n < static_cast<size_t>(Text::count); ++n) {
        auto id = static_cast<Text>(n);
        auto expected = fields(i18n::text(id, Language::en_us));
        for (auto lang : {Language::en_us, Language::zh_hans, Language::zh_hant}) {
            std::wstring_view value(i18n::text(id, lang));
            require(!value.empty() && fields(value) == expected);
            if (!expected.empty()) {
                int a = 1, b = 2, c = 3, d = 4;
                require(!std::vformat(value, std::make_wformat_args(a, b, c, d)).empty());
            }
        }
    }
    const auto before = hotkeys::serialize(hotkeys::defaults());
    i18n::initialize(Preference::zh_hans);
    require(std::wstring_view(i18n::text(Text::open)) == L"打开");
    require(i18n::format(Text::selected_rows, 2).find(L"2") != std::wstring::npos);
    require(i18n::error_text(i18n::Error(Text::err_single_name)) == i18n::text(Text::err_single_name));
    i18n::initialize(Preference::zh_hant);
    require(std::wstring_view(i18n::text(Text::open)) == L"開啟");
    require(hotkeys::serialize(hotkeys::defaults()) == before);
    i18n::initialize(Preference::en_us);
    require(std::wstring_view(i18n::text(Text::open)) == L"Open");
    SYSTEMTIME date{2026, 12, 5, 18, 12, 30, 0, 0};
    require(i18n::date_time(date) != i18n::text(Text::unavailable));
    native_resources();
}
}
