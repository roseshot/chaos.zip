#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
namespace chaoszip::shell {
enum class QuickAction { extract_here, extract_folder, compress_7z, compress_zip };
struct QuickRequest {
    QuickAction action;
    std::filesystem::path source;
};
[[nodiscard]] std::wstring_view argument(QuickAction) noexcept;
[[nodiscard]] std::optional<QuickRequest> parse_quick(std::span<const std::wstring_view>);
[[nodiscard]] std::optional<QuickRequest> startup_quick();
}
