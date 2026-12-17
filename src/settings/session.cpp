#include "settings/session.hpp"
#include <stdexcept>
#include <utility>

namespace chaoszip::config {
void Session::open(std::filesystem::path path) {
    path_ = std::move(path);
    values_ = Settings{};
    loadFailed_ = false;
    try {
        if (path_.empty())
            throw std::runtime_error("No portable configuration path");
        values_ = load(path_);
    } catch (...) {
        loadFailed_ = true;
    }
}
bool Session::persist(Section section) const noexcept {
    try {
        if (path_.empty())
            return false;
        save_section(path_, values_, section);
        return true;
    } catch (...) {
        return false;
    }
}
bool Session::set_appearance(const appearance::Preferences& value) {
    if (!appearance::valid(value))
        throw std::invalid_argument("Invalid appearance settings");
    values_.appearance = value;
    return persist(Section::appearance);
}
bool Session::set_hotkeys(const hotkeys::Bindings& value) {
    values_.hotkeys = value;
    return persist(Section::hotkeys);
}
bool Session::toggle_size_units() {
    values_.size_units =
        values_.size_units == display::UnitSystem::iec ? display::UnitSystem::si : display::UnitSystem::iec;
    return persist(Section::size_units);
}
bool Session::set_language(i18n::Preference value) {
    const auto old = values_.language;
    values_.language = value;
    if (persist(Section::language))
        return true;
    values_.language = old;
    return false;
}
bool Session::toggle_single_instance() {
    if (path_.empty())
        throw std::runtime_error("No portable configuration path");
    values_.single_instance = config::toggle_single_instance(path_);
    return values_.single_instance;
}
}
