#pragma once
#include <Windows.h>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace chaoszip::shell {
struct Registration {
    std::filesystem::path executable;
    std::vector<std::wstring> extensions;
    bool quick_compress = false;
};
[[nodiscard]] std::vector<std::wstring> normalize_extensions(std::span<const std::wstring>);
[[nodiscard]] Registration registered(HKEY root = HKEY_CURRENT_USER);
// The root parameter allows isolated registry tests. In production, only
// HKCU is used. These functions never modify default associations/UserChoice.
void register_types(const std::filesystem::path&, std::span<const std::wstring>, HKEY root = HKEY_CURRENT_USER,
                    bool quick_compress = false);
void unregister_types(HKEY root = HKEY_CURRENT_USER);
void notify_associations() noexcept;
[[nodiscard]] bool open_default_apps(HWND owner) noexcept;
}
