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
    std::optional<uint64_t> modified_time{}; // Windows FILETIME ticks.
};
enum class Phase { idle, scanning, collecting, listing, coding, publishing };
enum class ProgressUnit { bytes, items, unknown };
struct Progress {
    static constexpr uint64_t unknown_space = UINT64_MAX;
    std::atomic<uint64_t> total{}, completed{}, read_bytes{}, written_bytes{}, metadata_warnings{};
    std::atomic<uint64_t> free_space{unknown_space};
    std::atomic<Phase> phase{Phase::idle};
    std::atomic<ProgressUnit> unit{ProgressUnit::unknown};
    std::atomic<bool> cancel{};
    void reset() noexcept;
    void begin(Phase, ProgressUnit = ProgressUnit::unknown, uint64_t total = 0) noexcept;
};
struct SystemResources {
    uint64_t available_memory{};
    uint64_t total_memory{};
    unsigned logical_processors{};
};
[[nodiscard]] SystemResources system_resources() noexcept;
struct ResourceOptions {
    bool adaptive_memory = false; // Use currently available RAM as the upstream tuning budget.
    std::optional<uint64_t> memory_bytes{};
    std::optional<unsigned> threads{};
};
using PasswordPrompt = std::function<std::optional<std::wstring>()>;
struct ReadOptions {
    PasswordPrompt password{};
    // Empty selection means all entries; explicit indices are sorted and deduplicated.
    std::span<const uint32_t> indices{};
    std::wstring format{}; // Empty means automatic detection.
    bool restore_metadata = true;
};
// Format identities and extensions are supplied by the loaded engine, not a product whitelist.
struct FormatInfo {
    std::wstring name;
    std::vector<std::wstring> extensions;
    bool readable = false;
    bool writable = false;
    bool compression_level = false;
    bool password = false;
    bool header_encryption = false;
    bool thread_options = false;
    bool memory_options = false;
    bool method_options = false;
    bool solid_options = false;
};
[[nodiscard]] std::vector<FormatInfo> formats();
struct CreateOptions {
    std::wstring format = L"7z";
    // nullopt lets the selected handler use its native defaults.
    std::optional<unsigned> level{};
    std::optional<std::wstring> password{};
    bool encrypt_headers = false;
    ResourceOptions resources{};
    std::optional<uint64_t> volume_bytes{}; // Generic numbered split, e.g. archive.7z.001.
    std::wstring method{};                  // Upstream method string, including codec parameters.
    std::optional<bool> solid{};
};
// Physical files actually opened by the selected handler, including split transport.
struct ArchivePart {
    fs::path path;
    uintmax_t size{};
    fs::file_time_type modified{};
    bool operator==(const ArchivePart&) const = default;
};
struct ArchiveRevision {
    std::vector<ArchivePart> parts;
    [[nodiscard]] uintmax_t size() const noexcept {
        uintmax_t total = 0;
        for (const auto& part : parts)
            total += part.size;
        return total;
    }
    bool operator==(const ArchiveRevision&) const = default;
};
void check_revision(const ArchiveRevision&);
struct ArchiveListing {
    std::wstring format;
    std::vector<Entry> entries;
    ArchiveRevision revision;
};
[[nodiscard]] ArchiveListing inspect(const fs::path&, Progress&, const ReadOptions& = {});
[[nodiscard]] std::vector<Entry> list(const fs::path&, Progress&, const ReadOptions& = {});
enum class Conflict { fail, skip, replace, rename };
void extract(const fs::path& archive, const fs::path& directory, Progress&, Conflict = Conflict::fail,
             const ReadOptions& = {});
void test(const fs::path&, Progress&, const ReadOptions& = {});
// Returns the actual output path (first part for numbered volumes).
fs::path create(const fs::path& archive, std::span<const fs::path> files, Progress&, Conflict = Conflict::fail,
                const CreateOptions& = {});
// Update copies retained entries via the engine and stages a replacement archive.
struct RenameEntry {
    uint32_t index;
    std::wstring path;
};
struct Replacement {
    uint32_t index;
    fs::path disk;
};
struct EditOptions {
    std::wstring directory;
    std::span<const uint32_t> remove{};
    Conflict conflict = Conflict::fail;
    std::wstring format;
    std::span<const RenameEntry> rename{};
    std::span<const std::wstring> folders{}; // Full archive-relative paths.
    std::span<const Replacement> replacements{};
    PasswordPrompt password{};
    const ArchiveRevision* expected_revision = nullptr; // Optional open-view snapshot.
};
void edit(const fs::path&, std::span<const fs::path> additions, Progress&, const EditOptions& = {});
[[nodiscard]] fs::path safe_relative(std::wstring name);
}
