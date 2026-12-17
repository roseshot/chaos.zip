#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <span>
#include <vector>
#include <functional>
#include <optional>
#include <string_view>

namespace chaoszip {
namespace fs = std::filesystem;
struct Entry {
    std::wstring path;
    uint64_t size{};
    bool directory{};
    uint64_t packed{};
    bool encrypted{};
};
struct Progress {
    std::atomic<uint64_t> total{}, completed{};
    std::atomic<bool> cancel{};
};
using PasswordPrompt = std::function<std::optional<std::wstring>()>;
struct ReadOptions {
    PasswordPrompt password{};
    // Empty selection means all entries; explicit indices are sorted and deduplicated.
    std::span<const uint32_t> indices{};
    std::wstring format{}; // Empty means automatic detection.
};
// Format identities and extensions are supplied by the loaded engine, not a product whitelist.
struct FormatInfo {
    std::wstring name;
    std::vector<std::wstring> extensions;
    bool readable=false;
    bool writable=false;
    bool compression_level=false;
    bool password=false;
    bool header_encryption=false;
};
[[nodiscard]] std::vector<FormatInfo> formats();
struct CreateOptions {
    std::wstring format=L"7z";
    // nullopt lets the selected handler use its native defaults.
    std::optional<unsigned> level{};
    std::optional<std::wstring> password{};
    bool encrypt_headers=false;
};
struct ArchiveListing {
    std::wstring format;
    std::vector<Entry> entries;
};
[[nodiscard]] ArchiveListing inspect(const fs::path&, Progress&, const ReadOptions& = {});
[[nodiscard]] std::vector<Entry> list(const fs::path&, Progress&, const ReadOptions& = {});
enum class Conflict { fail, skip, replace, rename };
void extract(const fs::path& archive, const fs::path& directory, Progress&, Conflict = Conflict::fail, const ReadOptions& = {});
void test(const fs::path&, Progress&, const ReadOptions& = {});
void create(const fs::path& archive, std::span<const fs::path> files, Progress&, Conflict = Conflict::fail, const CreateOptions& = {});
// Update copies retained entries via the engine and stages a replacement archive.
struct EditOptions {
    std::wstring directory;
    std::span<const uint32_t> remove{};
    Conflict conflict=Conflict::fail;
    std::wstring format;
};
void edit(const fs::path&, std::span<const fs::path> additions, Progress&, const EditOptions& = {});
[[nodiscard]] fs::path safe_relative(std::wstring name);
}
