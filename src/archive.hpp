#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <span>
#include <vector>

namespace chaos {
namespace fs = std::filesystem;
struct Entry {
    std::wstring path;
    uint64_t size{};
    bool directory{};
};
struct Progress {
    std::atomic<uint64_t> total{}, completed{};
    std::atomic<bool> cancel{};
};
[[nodiscard]] std::vector<Entry> list(const fs::path&, Progress&);
enum class Conflict { fail, skip, replace, rename };
void extract(const fs::path& archive, const fs::path& directory, Progress&, Conflict = Conflict::fail);
void test(const fs::path&, Progress&);
void create(const fs::path& archive, std::span<const fs::path> files, Progress&, Conflict = Conflict::fail);
[[nodiscard]] fs::path safe_relative(std::wstring name);
}
