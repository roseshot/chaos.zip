#include "archive/archive.hpp"
#include <Windows.h>
#include <winioctl.h>
#include <cstring>
#include <fstream>
#include <print>
#include <cstdio>
#include <array>
#include <format>
#include <source_location>
#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "test_support.hpp"
namespace chaoszip::tests {
// A sparse TAR is a real archive whose first member occupies a logical hole.
// This verifies 64-bit archive size, seek and selective decode without writing TiB of zeroes.
std::array<char, 512> tar_header(std::string_view name, uint64_t size) {
    std::array<char, 512> block{};
    std::memcpy(block.data(), name.data(), name.size());
    auto field = [&](size_t at, std::string_view value) { std::memcpy(block.data() + at, value.data(), value.size()); };
    field(100, "0000644");
    field(108, "0000000");
    field(116, "0000000");
    // GNU base-256 size encoding, also supported by the official TAR handler.
    block[124] = static_cast<char>(0x80);
    for (unsigned i = 0; i < 8; ++i)
        block[135 - i] = static_cast<char>((size >> (8 * i)) & 255);
    field(136, "00000000000");
    std::fill_n(block.data() + 148, 8, ' ');
    block[156] = '0';
    field(257, "ustar");
    field(263, "00");
    unsigned sum = 0;
    for (unsigned char byte : block)
        sum += byte;
    std::snprintf(block.data() + 148, 7, "%06o", sum);
    block[155] = ' ';
    return block;
}
void sparse_tar(const fs::path& path, uint64_t logical) {
    struct File {
        HANDLE h;
        ~File() {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
    };
    File file{CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    require(file.h != INVALID_HANDLE_VALUE);
    DWORD returned{};
    require(DeviceIoControl(file.h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != FALSE);
    auto write = [&](const void* data, DWORD size) {
        DWORD written{};
        require(WriteFile(file.h, data, size, &written, nullptr) && written == size);
    };
    auto first = tar_header("huge.bin", logical);
    write(first.data(), 512);
    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(512 + logical);
    require(SetFilePointerEx(file.h, offset, nullptr, FILE_BEGIN) != FALSE);
    constexpr std::string_view payload = "chaoszip 64-bit seek";
    auto last = tar_header("marker.txt", payload.size());
    write(last.data(), 512);
    std::array<char, 512> data{};
    std::memcpy(data.data(), payload.data(), payload.size());
    write(data.data(), 512);
    std::array<char, 1024> end{};
    write(end.data(), 1024);
}
void large_files() {
    auto root = fs::temp_directory_path() / (L"chaoszip-large-" + std::to_wstring(GetCurrentProcessId()));
    require(fs::create_directory(root));
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{root};
    constexpr std::string_view payload = "chaoszip 64-bit seek";
    for (uint64_t size : {(4ull << 30) + 512, (100ull << 30), (1ull << 40)}) {
        auto archive = root / (std::to_wstring(size) + L".tar");
        sparse_tar(archive, size);
        require(fs::file_size(archive) > size);
        Progress p;
        auto model = inspect(archive, p);
        require(model.format == L"tar" && model.entries.size() == 2);
        require(model.entries[0].size == size && model.entries[1].path == L"marker.txt");
        require(p.read_bytes < size);
        const std::array indices{uint32_t{1}};
        const auto target = root / (std::to_wstring(size) + L"-out");
        p.reset();
        extract(archive, target, p, Conflict::fail, ReadOptions{.indices = indices, .format = model.format});
        std::ifstream marker(target / L"marker.txt", std::ios::binary);
        require(std::string(std::istreambuf_iterator<char>(marker), {}) == payload);
        require(p.written_bytes == payload.size() && p.read_bytes < size);
        require(p.free_space != Progress::unknown_space);
        p.reset();
        p.cancel = true;
        bool cancelled = false;
        try {
            (void)inspect(archive, p);
        } catch (...) {
            cancelled = true;
        }
        require(cancelled);
        std::println("Sparse TAR: {} bytes, selective extraction passed", size);
    }
}

}
