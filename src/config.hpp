#pragma once
#include "appearance.hpp"
#include "hotkeys.hpp"
#include <filesystem>
#include <string>
#include <string_view>
namespace chaoszip::config {
inline constexpr wchar_t filename[] = L"chaoszip.ini";
struct Settings {
    appearance::Preferences appearance;
    hotkeys::Bindings hotkeys = chaoszip::hotkeys::defaults();
    bool single_instance = false;
    bool operator==(const Settings&) const = default;
};
// UTF-8 INI, with independent section parsing and one publication path.
[[nodiscard]] std::string serialize(const Settings&);
[[nodiscard]] Settings parse(std::string_view);
[[nodiscard]] Settings load(const std::filesystem::path&);
void save(const std::filesystem::path&, const Settings&);
enum class Section { general, appearance, hotkeys };
// Update just the changed section under a cross-process lock.
void save_section(const std::filesystem::path&, const Settings&, Section);
}
