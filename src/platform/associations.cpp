#include "i18n/i18n.hpp"
#include "platform/associations.hpp"
#include "platform/instance.hpp"
#include "platform/shell_request.hpp"
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <string_view>

namespace chaoszip::shell {
namespace {
constexpr wchar_t appName[] = L"chaos.zip";
constexpr wchar_t progId[] = L"chaoszip.Archive";
constexpr wchar_t classes[] = L"Software\\Classes\\";
constexpr wchar_t appKey[] = L"Software\\Classes\\chaoszip.Archive";
constexpr wchar_t capabilities[] = L"Software\\Classes\\chaoszip.Archive\\Capabilities";
constexpr wchar_t associations[] = L"Software\\Classes\\chaoszip.Archive\\Capabilities\\FileAssociations";
constexpr wchar_t registeredApps[] = L"Software\\RegisteredApplications";
constexpr wchar_t metadata[] = L"Software\\Classes\\chaoszip.Archive\\Registration";
struct Key {
    HKEY value{};
    Key() = default;
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    Key(Key&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ~Key() {
        if (value)
            RegCloseKey(value);
    }
};
bool missing(LSTATUS code) noexcept {
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
}
void check(LSTATUS code) {
    if (code != ERROR_SUCCESS)
        throw std::system_error(static_cast<int>(code), std::system_category(), "Shell registration");
}
Key open(HKEY root, const std::wstring& path, REGSAM access, bool create = false) {
    Key key;
    auto code = create ? RegCreateKeyExW(root, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, access, nullptr,
                                         &key.value, nullptr)
                       : RegOpenKeyExW(root, path.c_str(), 0, access, &key.value);
    if (!create && missing(code))
        return key;
    check(code);
    return key;
}
void put(HKEY root, const std::wstring& path, const wchar_t* name, const std::wstring& value) {
    if (value.size() >= (std::numeric_limits<DWORD>::max)() / sizeof(wchar_t))
        throw std::length_error("Registry value too long");
    auto key = open(root, path, KEY_SET_VALUE, true);
    check(RegSetValueExW(key.value, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                         static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))));
}
std::wstring read(HKEY root, const std::wstring& path, const wchar_t* name) {
    DWORD bytes{};
    auto code = RegGetValueW(root, path.c_str(), name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes);
    if (missing(code))
        return {};
    check(code);
    if (bytes % sizeof(wchar_t) || !bytes)
        throw std::runtime_error("Invalid registration value");
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    check(RegGetValueW(root, path.c_str(), name, RRF_RT_REG_SZ, nullptr, value.data(), &bytes));
    value.resize(bytes / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0')
        value.pop_back();
    if (value.find(L'\0') != value.npos)
        throw std::runtime_error("Invalid registration value");
    return value;
}
void erase_value(HKEY root, const std::wstring& path, const wchar_t* name) {
    auto key = open(root, path, KEY_SET_VALUE);
    if (!key.value)
        return;
    auto code = RegDeleteValueW(key.value, name);
    if (!missing(code))
        check(code);
}
void erase_tree(HKEY root, const std::wstring& path) {
    // RegDeleteTree removes the named subtree, not its parent or siblings.
    auto code = RegDeleteTreeW(root, path.c_str());
    if (!missing(code))
        check(code);
}
std::wstring verb(const std::wstring& ext, std::wstring_view name = L"chaoszip.Open") {
    return std::wstring(classes) + L"SystemFileAssociations\\" + ext + L"\\shell\\" + std::wstring(name);
}
std::wstring compress_verb(std::wstring_view type, std::wstring_view name) {
    return std::wstring(classes) + std::wstring(type) + L"\\shell\\" + std::wstring(name);
}
void write_verb(HKEY root, const std::wstring& path, const std::wstring& label, const std::wstring& icon,
                const std::wstring& command) {
    put(root, path, L"MUIVerb", label);
    put(root, path, L"Icon", icon);
    put(root, path, L"MultiSelectModel", L"Single");
    put(root, path + L"\\command", nullptr, command);
}
void remove_compression(HKEY root) {
    for (auto type : {L"*", L"Directory"})
        for (auto name : {L"chaoszip.Compress7z", L"chaoszip.CompressZip"})
            erase_tree(root, compress_verb(type, name));
}
std::wstring open_with(const std::wstring& ext) {
    return std::wstring(classes) + ext + L"\\OpenWithProgids";
}
std::wstring joined(std::span<const std::wstring> values) {
    std::wstring out;
    for (const auto& v : values) {
        if (!out.empty())
            out += L' ';
        out += v;
    }
    return out;
}
std::vector<std::wstring> split(std::wstring_view input) {
    std::vector<std::wstring> result;
    while (!input.empty()) {
        auto n = input.find(L' ');
        if (n != 0)
            result.emplace_back(input.substr(0, n));
        if (n == input.npos)
            break;
        input.remove_prefix(n + 1);
    }
    return result;
}
void remove_extension(HKEY root, const std::wstring& ext) {
    erase_value(root, open_with(ext), progId);
    erase_tree(root, verb(ext));
    erase_tree(root, verb(ext, L"chaoszip.ExtractHere"));
    erase_tree(root, verb(ext, L"chaoszip.ExtractFolder"));
    erase_value(root, associations, ext.c_str());
}
}
std::vector<std::wstring> normalize_extensions(std::span<const std::wstring> extensions) {
    std::set<std::wstring> unique;
    for (const auto& value : extensions) {
        std::wstring ext = value.starts_with(L'.') ? value.substr(1) : value;
        // One registry path component only; upstream pseudo-patterns are not
        // Windows filename extensions. Do not allow registry separators.
        if (ext.empty() || !std::ranges::all_of(ext, [](wchar_t ch) {
                return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') ||
                       ch == L'_' || ch == L'-' || ch == L'+';
            }))
            continue;
        for (auto& ch : ext)
            if (ch >= L'A' && ch <= L'Z')
                ch += L'a' - L'A';
        unique.insert(L"." + ext);
    }
    return {unique.begin(), unique.end()};
}
Registration registered(HKEY root) {
    return {read(root, metadata, L"Executable"), normalize_extensions(split(read(root, metadata, L"Extensions"))),
            read(root, metadata, L"QuickCompress") == L"1"};
}
void register_types(const std::filesystem::path& executable, std::span<const std::wstring> extensions, HKEY root,
                    bool quick_compress) {
    if (!executable.is_absolute() || executable.native().find(L'"') != std::wstring::npos ||
        executable.native().find(L'\0') != std::wstring::npos)
        throw std::invalid_argument("Invalid executable path");
    auto selected = normalize_extensions(extensions);
    if (selected.empty())
        throw std::invalid_argument("Select at least one file extension");
    const auto previous = registered(root);
    std::set<std::wstring> known(previous.extensions.begin(), previous.extensions.end());
    known.insert(selected.begin(), selected.end());
    const std::vector<std::wstring> all(known.begin(), known.end());
    // Store the union first so a failed/partial write can still be removed
    // or repaired without enumerating unrelated registry keys.
    put(root, metadata, L"Extensions", joined(all));
    put(root, metadata, L"Executable", executable.native());
    auto command = instance::quote(executable.native()) + L" \"%1\"";
    auto icon = instance::quote(executable.native()) + L",0";
    auto action_command = [&](QuickAction action) {
        return instance::quote(executable.native()) + L" " + std::wstring(argument(action)) + L" \"%1\"";
    };
    put(root, appKey, nullptr, i18n::text(i18n::Text::shell_archive));
    put(root, std::wstring(appKey) + L"\\DefaultIcon", nullptr, icon);
    put(root, std::wstring(appKey) + L"\\shell", nullptr, L"open");
    put(root, std::wstring(appKey) + L"\\shell\\open\\command", nullptr, command);
    put(root, capabilities, L"ApplicationName", appName);
    put(root, capabilities, L"ApplicationDescription", i18n::text(i18n::Text::shell_description));
    put(root, capabilities, L"ApplicationIcon", icon);
    for (const auto& ext : selected) {
        put(root, associations, ext.c_str(), progId);
        // OpenWithProgids accepts an empty REG_SZ or REG_NONE value.
        put(root, open_with(ext), progId, L"");
        write_verb(root, verb(ext), i18n::text(i18n::Text::shell_open), icon, command);
        write_verb(root, verb(ext, L"chaoszip.ExtractHere"), i18n::text(i18n::Text::shell_extract_here), icon,
                   action_command(QuickAction::extract_here));
        write_verb(root, verb(ext, L"chaoszip.ExtractFolder"), i18n::text(i18n::Text::shell_extract_folder), icon,
                   action_command(QuickAction::extract_folder));
    }
    for (const auto& ext : previous.extensions)
        if (!std::ranges::binary_search(selected, ext))
            remove_extension(root, ext);
    if (quick_compress) {
        for (auto type : {L"*", L"Directory"}) {
            write_verb(root, compress_verb(type, L"chaoszip.Compress7z"), i18n::text(i18n::Text::shell_compress_7z),
                       icon, action_command(QuickAction::compress_7z));
            write_verb(root, compress_verb(type, L"chaoszip.CompressZip"), i18n::text(i18n::Text::shell_compress_zip),
                       icon, action_command(QuickAction::compress_zip));
        }
    } else
        remove_compression(root);
    put(root, metadata, L"QuickCompress", quick_compress ? L"1" : L"0");
    put(root, registeredApps, appName, capabilities);
    put(root, metadata, L"Extensions", joined(selected));
}
void unregister_types(HKEY root) {
    auto current = registered(root);
    if (current.executable.empty() && current.extensions.empty())
        return;
    for (const auto& ext : current.extensions)
        remove_extension(root, ext);
    remove_compression(root);
    if (read(root, registeredApps, appName) == capabilities)
        erase_value(root, registeredApps, appName);
    erase_tree(root, appKey);
}
void notify_associations() noexcept {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
bool open_default_apps(HWND owner) noexcept {
    auto result = ShellExecuteW(owner, L"open", L"ms-settings:defaultapps?registeredAppUser=chaos.zip", nullptr,
                                nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}
}
