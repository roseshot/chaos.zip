#include "platform/associations.hpp"
#include "platform/shell_request.hpp"
#include "test_support.hpp"
#include <Windows.h>
#include <objbase.h>
#include <array>
#include <string>
#include <vector>

namespace chaoszip::tests {
namespace {
struct IsolatedRegistry {
    std::wstring path;
    HKEY root{};
    IsolatedRegistry() {
        GUID id{};
        require(SUCCEEDED(CoCreateGuid(&id)));
        wchar_t text[40]{};
        require(StringFromGUID2(id, text, 40) > 0);
        path = std::wstring(L"Software\\chaoszip-test-") + text;
        DWORD disposition{};
        require(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                                nullptr, &root, &disposition) == ERROR_SUCCESS);
        require(disposition == REG_CREATED_NEW_KEY);
    }
    ~IsolatedRegistry() {
        if (root)
            RegCloseKey(root);
        RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    }
    void put(const wchar_t* path, const wchar_t* name, const wchar_t* value) {
        HKEY key{};
        require(RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS);
        auto result = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value),
                                     static_cast<DWORD>((std::wstring_view(value).size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
        require(result == ERROR_SUCCESS);
    }
    bool equals(const wchar_t* path, const wchar_t* name, const wchar_t* expected) {
        wchar_t buffer[1024]{};
        DWORD bytes = sizeof(buffer);
        return RegGetValueW(root, path, name, RRF_RT_REG_SZ, nullptr, buffer, &bytes) == ERROR_SUCCESS &&
               std::wstring_view(buffer) == expected;
    }
    bool exists(const wchar_t* path) {
        HKEY key{};
        auto result = RegOpenKeyExW(root, path, 0, KEY_READ, &key);
        if (key)
            RegCloseKey(key);
        return result == ERROR_SUCCESS;
    }
};
}
void shell_associations() {
    const std::array<std::wstring, 10> raw{L"ZIP", L".zip", L"7Z", L"001", L"tar", L".", L"*", L"a\\b", L"../bad", L""};
    require(shell::normalize_extensions(raw) == std::vector<std::wstring>{L".001", L".7z", L".tar", L".zip"});
    using namespace std::literals;
    auto request = shell::parse_quick(std::array{L"--shell-extract-folder"sv, L"C:\\archive space\\中文.7z"sv});
    require(request && request->action == shell::QuickAction::extract_folder &&
            request->source == std::filesystem::path(L"C:\\archive space\\中文.7z"));
    require(!shell::parse_quick(std::array{L"C:\\a.zip"sv}));
    for (const auto& args :
         {std::array{L"--shell-unknown"sv, L"C:\\a.zip"sv}, std::array{L"--shell-compress-7z"sv, L"relative.txt"sv}}) {
        bool rejected = false;
        try {
            (void)shell::parse_quick(args);
        } catch (...) {
            rejected = true;
        }
        require(rejected);
    }
    IsolatedRegistry test;
    constexpr auto zip = L"Software\\Classes\\.zip";
    constexpr auto zipOpen = L"Software\\Classes\\.zip\\OpenWithProgids";
    constexpr auto zipVerb = L"Software\\Classes\\SystemFileAssociations\\.zip\\shell\\chaoszip.Open";
    constexpr auto zipOther = L"Software\\Classes\\SystemFileAssociations\\.zip\\shell\\other";
    constexpr auto apps = L"Software\\RegisteredApplications";
    constexpr auto choices = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.zip\\UserChoice";
    test.put(zip, nullptr, L"Other.Zip");
    test.put(zipOpen, L"Other.Zip", L"");
    test.put(zipOther, nullptr, L"Other verb");
    test.put(apps, L"Other app", L"Other.Capabilities");
    test.put(choices, L"ProgId", L"Other.Zip");
    require(shell::registered(test.root).extensions.empty());
    const std::filesystem::path exe = L"C:\\Portable Folder\\chaos.zip.exe";
    const std::array<std::wstring, 2> first{L".zip", L".7z"};
    shell::register_types(exe, first, test.root, true);
    const auto registered = shell::registered(test.root);
    require(registered.executable == exe && registered.extensions == std::vector<std::wstring>{L".7z", L".zip"});
    require(test.equals(zip, nullptr, L"Other.Zip"));
    require(test.equals(choices, L"ProgId", L"Other.Zip"));
    require(test.equals(zipOpen, L"Other.Zip", L""));
    require(test.equals(zipOpen, L"chaoszip.Archive", L""));
    require(test.equals(L"Software\\Classes\\chaoszip.Archive\\shell\\open\\command", nullptr,
                        L"\"C:\\Portable Folder\\chaos.zip.exe\" \"%1\""));
    require(test.equals(L"Software\\Classes\\chaoszip.Archive\\Capabilities\\FileAssociations", L".zip",
                        L"chaoszip.Archive"));
    require(test.equals(apps, L"chaos.zip", L"Software\\Classes\\chaoszip.Archive\\Capabilities"));
    require(test.exists(zipVerb) && test.exists(zipOther));
    require(registered.quick_compress);
    require(test.equals(L"Software\\Classes\\SystemFileAssociations\\.zip\\shell\\chaoszip.ExtractHere\\command",
                        nullptr, L"\"C:\\Portable Folder\\chaos.zip.exe\" --shell-extract-here \"%1\""));
    require(test.equals(L"Software\\Classes\\*\\shell\\chaoszip.Compress7z\\command", nullptr,
                        L"\"C:\\Portable Folder\\chaos.zip.exe\" --shell-compress-7z \"%1\""));
    require(test.exists(L"Software\\Classes\\Directory\\shell\\chaoszip.CompressZip"));
    const std::array<std::wstring, 1> next{L".tar"};
    const std::filesystem::path moved = L"C:\\New Location\\chaos.zip.exe";
    shell::register_types(moved, next, test.root);
    require(shell::registered(test.root).executable == moved);
    require(!shell::registered(test.root).quick_compress);
    require(!test.exists(L"Software\\Classes\\*\\shell\\chaoszip.Compress7z"));
    require(!test.exists(L"Software\\Classes\\Directory\\shell\\chaoszip.CompressZip"));
    require(!test.exists(L"Software\\Classes\\SystemFileAssociations\\.zip\\shell\\chaoszip.ExtractHere"));
    require(shell::registered(test.root).extensions == std::vector<std::wstring>{L".tar"});
    require(!test.exists(zipVerb) && !test.equals(zipOpen, L"chaoszip.Archive", L""));
    require(test.equals(L"Software\\Classes\\SystemFileAssociations\\.tar\\shell\\chaoszip.Open\\command", nullptr,
                        L"\"C:\\New Location\\chaos.zip.exe\" \"%1\""));
    shell::register_types(moved, next, test.root, true);
    shell::unregister_types(test.root);
    require(!test.exists(L"Software\\Classes\\Directory\\shell\\chaoszip.CompressZip"));
    require(!test.exists(L"Software\\Classes\\SystemFileAssociations\\.tar\\shell\\chaoszip.ExtractFolder"));
    shell::unregister_types(test.root); // idempotent
    require(!test.exists(L"Software\\Classes\\chaoszip.Archive"));
    require(!test.exists(L"Software\\Classes\\SystemFileAssociations\\.tar\\shell\\chaoszip.Open"));
    require(!test.equals(apps, L"chaos.zip", L"Software\\Classes\\chaoszip.Archive\\Capabilities"));
    require(test.equals(apps, L"Other app", L"Other.Capabilities"));
    require(test.equals(zip, nullptr, L"Other.Zip") && test.equals(zipOpen, L"Other.Zip", L"") &&
            test.exists(zipOther));
    require(test.equals(choices, L"ProgId", L"Other.Zip"));
}
}
