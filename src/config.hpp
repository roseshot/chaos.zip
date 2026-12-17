#pragma once
#include "appearance.hpp"
#include "hotkeys.hpp"
#include <filesystem>
#include <string>
#include <string_view>
namespace chaoszip::config {
inline constexpr wchar_t filename[]=L"chaoszip.ini";
struct Settings {
    appearance::Preferences appearance;
    hotkeys::Bindings hotkeys=chaoszip::hotkeys::defaults();
    bool operator==(const Settings&) const=default;
};
struct LoadResult {
    Settings settings;
    bool migration_incomplete=false;
};
// UTF-8 INI, with independent section parsing and one publication path.
[[nodiscard]] std::string serialize(const Settings&);
[[nodiscard]] Settings parse(std::string_view);
[[nodiscard]] Settings load(const std::filesystem::path&);
void save(const std::filesystem::path&,const Settings&);
// Only import legacy files if the unified configuration does not exist.
[[nodiscard]] LoadResult load_or_migrate(const std::filesystem::path&);
}
