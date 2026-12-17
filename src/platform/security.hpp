#pragma once

namespace chaoszip::security {
struct Mitigations {
    bool heap_termination{};
    bool restricted_dll_search{};
    bool bottom_up_aslr{};
    bool high_entropy_aslr{};
    bool prefer_system32{};
    bool control_flow_guard{};
};
// Request compatible mitigations for this process, without modifying OS-wide
// policies or preventing supported debugging/accessibility tooling.
[[nodiscard]] Mitigations harden_process() noexcept;
}
