#pragma once
#include <Windows.h>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <exception>
#include <stdexcept>

namespace chaoszip::i18n {
enum class Language {
#define CZ_LOCALE(id, ...) id,
#include "i18n/locales.inc"
#undef CZ_LOCALE
    count
};
enum class Preference {
    system,
#define CZ_LOCALE(id, ...) id,
#include "i18n/locales.inc"
#undef CZ_LOCALE
    count
};
struct Locale {
    Language language;
    Preference preference;
    std::string_view tag;
    const wchar_t* windows_name;
    const wchar_t* native_name;
    LANGID resource;
    bool rtl;
};
[[nodiscard]] std::span<const Locale> locales() noexcept;
[[nodiscard]] bool rtl(Language) noexcept;
[[nodiscard]] bool rtl() noexcept;
int message_box(HWND, LPCWSTR, LPCWSTR, UINT);
enum class Text {
#define CZ_TEXT(id) id,
#include "i18n/messages.inc"
#undef CZ_TEXT
    count
};
[[nodiscard]] std::string_view tag(Preference) noexcept;
[[nodiscard]] Preference parse_preference(std::string_view) noexcept;
[[nodiscard]] Language resolve(Preference, std::span<const std::wstring_view>) noexcept;
void initialize(Preference);
[[nodiscard]] Language current() noexcept;
[[nodiscard]] const wchar_t* text(Text, Language) noexcept;
[[nodiscard]] const wchar_t* text(Text) noexcept;
[[nodiscard]] const wchar_t* locale_name(Language) noexcept;
[[nodiscard]] LANGID resource_language(Language) noexcept;
template <class... Args> [[nodiscard]] std::wstring format(Text id, Args&&... args) {
    return std::vformat(std::wstring_view(text(id)), std::make_wformat_args(args...));
}
// Native dialog templates are selected explicitly, independently of OS fallback.
INT_PTR dialog(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM);
[[nodiscard]] std::wstring date_time(const SYSTEMTIME&);
// User-facing validation failures carry a stable message ID; low-level
// engine/OS exceptions remain language-neutral diagnostics.
class Error : public std::runtime_error {
    Text id_;

public:
    explicit Error(Text);
    [[nodiscard]] Text id() const noexcept {
        return id_;
    }
};
[[nodiscard]] std::wstring error_text(const std::exception&);
}
