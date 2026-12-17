#pragma once
#include <Windows.h>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chaoszip::instance {
struct Request {
    std::wstring format;
    std::vector<std::filesystem::path> paths;
    bool operator==(const Request&) const = default;
};
inline constexpr ULONG_PTR copydata_tag = 0x435A4950; // CZIP; only file-open requests.
[[nodiscard]] std::vector<wchar_t> encode(const Request&);
[[nodiscard]] std::optional<Request> decode(std::span<const wchar_t>);
[[nodiscard]] std::wstring quote(std::wstring_view);
[[nodiscard]] std::wstring scope(const std::filesystem::path& executable);
void launch(const std::filesystem::path& executable, const Request&);
class Coordinator {
    HANDLE mutex_{};
    bool owner_{};
    std::wstring name_;

public:
    explicit Coordinator(std::wstring name);
    ~Coordinator();
    Coordinator(const Coordinator&) = delete;
    Coordinator& operator=(const Coordinator&) = delete;
    // true: become primary; false: request acknowledged by existing primary.
    // Errors are reported, not silently converted into duplicate instances.
    bool acquire_or_forward(const Request&, const std::filesystem::path& executable);
    void publish(HWND);
    void unpublish(HWND) noexcept;
};
}
