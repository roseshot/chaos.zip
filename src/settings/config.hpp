#pragma once
#include "settings/appearance.hpp"
#include "settings/hotkeys.hpp"
#include "model/size_text.hpp"
#include <filesystem>
#include <string>
#include <string_view>
namespace chaoszip::config {
inline constexpr wchar_t filename[] = L"chaoszip.ini";
struct Settings {
    appearance::Preferences appearance;
    hotkeys::Bindings hotkeys = chaoszip::hotkeys::defaults();
    bool single_instance = false;
    display::UnitSystem size_units = display::UnitSystem::iec;
    bool operator==(const Settings&) const = default;
};
// UTF-8 INI, with independent section parsing and one publication path.
[[nodiscard]] std::string serialize(const Settings&);
[[nodiscard]] Settings parse(std::string_view);
[[nodiscard]] Settings load(const std::filesystem::path&);
void save(const std::filesystem::path&, const Settings&);
enum class Section { general, appearance, hotkeys, size_units };
// Update just the changed section under a cross-process lock.
void save_section(const std::filesystem::path&, const Settings&, Section);
[[nodiscard]] bool toggle_single_instance(const std::filesystem::path&);
}
