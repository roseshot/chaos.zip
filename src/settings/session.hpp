#pragma once
#include "settings/config.hpp"

namespace chaoszip::config {
// UI-thread-owned snapshot of portable preferences. The file remains the
// source of truth for persisted fields; applying one field never overwrites
// unrelated changes made by another instance.
class Session {
public:
    void open(std::filesystem::path path);
    [[nodiscard]] const Settings& values() const noexcept {
        return values_;
    }
    [[nodiscard]] bool load_failed() const noexcept {
        return loadFailed_;
    }
    [[nodiscard]] bool set_appearance(const appearance::Preferences&);
    [[nodiscard]] bool set_hotkeys(const hotkeys::Bindings&);
    [[nodiscard]] bool toggle_size_units();
    [[nodiscard]] bool set_language(i18n::Preference);
    // Changes the saved preference, not the running instance's routing mode.
    [[nodiscard]] bool toggle_single_instance();

private:
    [[nodiscard]] bool persist(Section) const noexcept;
    std::filesystem::path path_;
    Settings values_;
    bool loadFailed_ = false;
};
}
