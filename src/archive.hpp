#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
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
std::vector<Entry> list(const fs::path&, Progress&);
void extract(const fs::path& archive, const fs::path& newDirectory, Progress&);
void test(const fs::path&, Progress&);
void create(const fs::path& archive, const std::vector<fs::path>& files, Progress&);
fs::path safe_relative(std::wstring name);
}
