#pragma once
#include <Windows.h>
#include <array>

namespace chaoszip::ui {
// Borrowed child HWNDs and the window-owned attached menu. Win32 destroys
// these with their parent; this object never releases an attached handle.
struct WindowControls {
    HWND hwnd{}, list{}, status{}, previous{}, next{}, up{}, address{}, search{}, meter{}, metrics{}, tabBar{};
    HMENU menu{};
    std::array<HWND, 7> buttons{};
    [[nodiscard]] bool complete() const noexcept;
};
struct State;
void create_controls(State&);
}
