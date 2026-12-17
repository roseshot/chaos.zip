#include "model/quick_archive.hpp"
#include <Windows.h>
#include <array>
#include <format>
#include <stdexcept>
#include <system_error>
namespace chaoszip::model {
namespace {
fs::path source_path(const fs::path& path) {
    if (!path.is_absolute())
        throw std::invalid_argument("Source path must be absolute");
    auto source = path.lexically_normal();
    if (source.filename().empty())
        source = source.parent_path();
    if (source == source.root_path() || source.filename().empty())
        throw std::invalid_argument("Select a file or directory, not a volume root");
    return source;
}
bool occupied(const fs::path& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        return true;
    auto error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return false;
    throw std::system_error(static_cast<int>(error), std::system_category(), "Inspect output path");
}
fs::path candidate(const fs::path& base, uint64_t number) {
    if (!number)
        return base;
    return base.parent_path() / std::format(L"{} ({}){}", base.stem().native(), number, base.extension().native());
}
fs::path unused_file(const fs::path& base, Progress& progress) {
    for (uint64_t n = 0;; ++n) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        auto path = candidate(base, n);
        if (!occupied(path))
            return path;
        if (n == UINT64_MAX)
            throw std::runtime_error("No unused output name");
    }
}
fs::path new_folder(const fs::path& base, Progress& progress) {
    for (uint64_t n = 0;; ++n) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        auto path = candidate(base, n);
        if (CreateDirectoryW(path.c_str(), nullptr))
            return path;
        const auto error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
            throw std::system_error(static_cast<int>(error), std::system_category(), "Create extraction directory");
        if (n == UINT64_MAX)
            throw std::runtime_error("No unused output name");
    }
}
}
fs::path quick_archive(const shell::QuickRequest& request, Progress& progress, const PasswordPrompt& password) {
    const auto source = source_path(request.source);
    const auto attr = GetFileAttributesW(source.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Open source");
    using enum shell::QuickAction;
    if (request.action == extract_here || request.action == extract_folder) {
        if (attr & FILE_ATTRIBUTE_DIRECTORY)
            throw std::invalid_argument("Select an archive file");
        const auto dest =
            request.action == extract_here
                ? source.parent_path()
                : new_folder(source.parent_path() / (source.filename().native() + L".extracted"), progress);
        // A failed/cancelled extraction may already have published complete
        // files. Keep these visible, never recursively delete user output.
        extract(source, dest, progress, request.action == extract_here ? Conflict::rename : Conflict::fail,
                ReadOptions{.password = password});
        return dest;
    }
    if (request.action != compress_7z && request.action != compress_zip)
        throw std::invalid_argument("Unknown quick action");
    const bool zip = request.action == compress_zip;
    auto dest = unused_file(source.parent_path() / (source.filename().native() + (zip ? L".zip" : L".7z")), progress);
    // No-replace commit protects against concurrent creators.
    return create(dest, std::array{source}, progress, Conflict::fail, CreateOptions{.format = zip ? L"zip" : L"7z"});
}
}
