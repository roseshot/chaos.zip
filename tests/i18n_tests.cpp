#include "i18n/i18n.hpp"
#include "settings/config.hpp"
#include "settings/hotkeys.hpp"
#include "test_support.hpp"
#include "dialogs.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <cstring>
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
    const auto languages = i18n::locales();
    for (size_t i = 0; i < languages.size(); ++i)
        if (lang == languages[i].resource)
            mask |= 1u << i;
    if (std::ranges::none_of(languages, [&](const i18n::Locale& item) { return item.resource == lang; }))
        mask |= 1u << 31;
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
        require(mask == (1u << i18n::locales().size()) - 1);
        for (const auto& locale : i18n::locales()) {
            auto resource = FindResourceExW(handle, RT_DIALOG, MAKEINTRESOURCEW(id), locale.resource);
            require(resource != nullptr && SizeofResource(handle, resource) >= 18);
            auto loaded = LoadResource(handle, resource);
            auto bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
            require(bytes != nullptr);
            WORD signature{};
            DWORD exStyle{};
            std::memcpy(&signature, bytes + 2, sizeof(signature));
            std::memcpy(&exStyle, bytes + 8, sizeof(exStyle));
            require(signature == 0xffff);
            require(((exStyle & WS_EX_LAYOUTRTL) != 0) == locale.rtl);
        }
    }
}
}
void internationalization() {
    using i18n::Language;
    using i18n::Preference;
    using i18n::Text;
    using namespace std::literals;
    require(i18n::resolve(Preference::system, std::array{L"sw-KE"sv, L"zh-HK"sv, L"en-US"sv}) == Language::zh_hant);
    require(i18n::resolve(Preference::system, std::array{L"zh-CN"sv, L"ja-JP"sv}) == Language::ja_jp);
    require(i18n::resolve(Preference::system, std::array{L"zh-SG"sv}) == Language::en_us);
    require(i18n::resolve(Preference::system, std::array{L"zh-TW"sv}) == Language::zh_hant);
    require(i18n::resolve(Preference::system, std::array{L"es-MX"sv}) == Language::es_es);
    require(i18n::resolve(Preference::system, std::array{L"de-AT"sv}) == Language::de_de);
    require(i18n::resolve(Preference::system, std::array{L"pt-PT"sv}) == Language::pt_br);
    require(i18n::resolve(Preference::system, std::array{L"he-IL"sv}) == Language::he_il);
    require(i18n::resolve(Preference::system, std::array{L"fa-AF"sv}) == Language::fa_ir);
    require(i18n::locales().size() == 20);
    require(i18n::resolve(Preference::system, std::array{L"ar-EG"sv}) == Language::ar_sa);
    require(i18n::resolve(Preference::system, std::array{L"en-GB"sv, L"zh-TW"sv}) == Language::en_us);
    require(i18n::parse_preference("unknown") == Preference::system);
    require(i18n::parse_preference("ZH-hAnT") == Preference::zh_hant);
    for (const auto& item : i18n::locales()) {
        require(i18n::parse_preference(i18n::tag(item.preference)) == item.preference);
        require(i18n::resolve(item.preference, {}) == item.language);
        const auto parsed = config::parse(std::string("[general]\nlanguage=") + std::string(item.tag) + "\n");
        require(parsed.language == item.preference &&
                config::parse(config::serialize(parsed)).language == item.preference);
        require(i18n::rtl(item.language) == (item.language == Language::ar_sa || item.language == Language::he_il ||
                                             item.language == Language::fa_ir));
        const std::wstring_view windows_name(item.windows_name);
        require(i18n::resolve(Preference::system, std::span(&windows_name, 1)) == item.language);
    }
    for (size_t n = 0; n < static_cast<size_t>(Text::count); ++n) {
        auto id = static_cast<Text>(n);
        auto expected = fields(i18n::text(id, Language::en_us));
        for (const auto& locale : i18n::locales()) {
            const auto lang = locale.language;
            std::wstring_view value(i18n::text(id, lang));
            require(!value.empty() && fields(value) == expected);
            if (!expected.empty()) {
                int a = 1, b = 2, c = 3, d = 4;
                require(!std::vformat(value, std::make_wformat_args(a, b, c, d)).empty());
            }
        }
    }
    const auto before = hotkeys::serialize(hotkeys::defaults());
    i18n::initialize(Preference::ar_sa);
    require(i18n::rtl() && std::wstring_view(i18n::text(Text::open)) == L"فتح");
    require(i18n::format(Text::selected_rows, 2).find(L"2") != std::wstring::npos);
    require(i18n::error_text(i18n::Error(Text::err_single_name)) == i18n::text(Text::err_single_name));
    i18n::initialize(Preference::he_il);
    require(i18n::rtl() && std::wstring_view(i18n::text(Text::open)) == L"פתיחה");
    i18n::initialize(Preference::fa_ir);
    require(i18n::rtl() && std::wstring_view(i18n::text(Text::open)) == L"باز کردن");
    i18n::initialize(Preference::zh_hant);
    require(std::wstring_view(i18n::text(Text::open)) == L"開啟");
    require(hotkeys::serialize(hotkeys::defaults()) == before);
    i18n::initialize(Preference::ja_jp);
    require(!i18n::rtl() && std::wstring_view(i18n::text(Text::open)) == L"開く");
    i18n::initialize(Preference::es_es);
    require(std::wstring_view(i18n::text(Text::open)) == L"Abrir");
    i18n::initialize(Preference::en_us);
    require(std::wstring_view(i18n::text(Text::open)) == L"Open");
    SYSTEMTIME date{2026, 12, 5, 18, 12, 30, 0, 0};
    require(i18n::date_time(date) != i18n::text(Text::unavailable));
    native_resources();
}
}
