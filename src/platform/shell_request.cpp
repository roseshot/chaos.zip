#include "platform/shell_request.hpp"
#include <Windows.h>
#include <shellapi.h>
#include <array>
#include <stdexcept>
#include <vector>
namespace chaoszip::shell {
std::wstring_view argument(QuickAction action) noexcept {
    switch (action) {
    case QuickAction::extract_here:
        return L"--shell-extract-here";
    case QuickAction::extract_folder:
        return L"--shell-extract-folder";
    case QuickAction::compress_7z:
        return L"--shell-compress-7z";
    case QuickAction::compress_zip:
        return L"--shell-compress-zip";
    }
    return {};
}
std::optional<QuickRequest> parse_quick(std::span<const std::wstring_view> args) {
    if (args.empty() || !args.front().starts_with(L"--shell-"))
        return {};
    constexpr std::array actions{QuickAction::extract_here, QuickAction::extract_folder, QuickAction::compress_7z,
                                 QuickAction::compress_zip};
    for (auto action : actions) {
        if (args.front() != argument(action))
            continue;
        if (args.size() != 2 || args[1].empty() || args[1].find(L'\0') != args[1].npos)
            throw std::invalid_argument("Shell action requires exactly one source path");
        std::filesystem::path source(args[1]);
        if (!source.is_absolute())
            throw std::invalid_argument("Shell action requires an absolute source path");
        return QuickRequest{action, source.lexically_normal()};
    }
    throw std::invalid_argument("Unknown Shell action");
}
std::optional<QuickRequest> startup_quick() {
    int count{};
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv)
        throw std::runtime_error("Cannot read command line");
    struct Free {
        LPWSTR* ptr;
        ~Free() {
            LocalFree(ptr);
        }
    } free{argv};
    std::vector<std::wstring_view> args;
    for (int i = 1; i < count; ++i)
        args.emplace_back(argv[i]);
    return parse_quick(args);
}
}
