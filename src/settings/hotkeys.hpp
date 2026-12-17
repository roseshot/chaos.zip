#pragma once
#include "i18n/i18n.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace chaoszip::hotkeys {
enum class Action : size_t {
    open,
    create,
    close,
    add,
    remove,
    extract,
    extract_selected,
    extract_all,
    test,
    cancel,
    rename,
    new_folder,
    refresh,
    up,
    activate,
    select_all,
    copy_paths,
    properties,
    open_entry,
    open_nested,
    previous_page,
    next_page,
    appearance,
    preferences,
    exit_app,
    write_back,
    new_tab,
    close_tab,
    next_tab,
    previous_tab,
    reveal_archive,
    single_instance,
    shell_settings,
    count
};
enum Modifier : uint8_t { ctrl = 1, shift = 2, alt = 4 };
struct Chord {
    uint16_t key{};
    uint8_t modifiers{};
    bool operator==(const Chord&) const = default;
};
struct Command {
    Action action;
    std::string_view id;
    i18n::Text label;
    Chord initial;
    bool list_only = false;
};
inline constexpr size_t count = static_cast<size_t>(Action::count);
using Bindings = std::array<Chord, count>;
[[nodiscard]] const std::array<Command, count>& commands() noexcept;
[[nodiscard]] Bindings defaults() noexcept;
[[nodiscard]] bool valid(Chord) noexcept;
[[nodiscard]] bool valid(const Bindings&) noexcept;
[[nodiscard]] std::optional<Action> lookup(const Bindings&, Chord) noexcept;
[[nodiscard]] std::wstring label(Chord);
[[nodiscard]] bool native_edit_key(Chord) noexcept;
[[nodiscard]] std::string serialize(const Bindings&);
[[nodiscard]] Bindings parse(std::string_view);
}
