#include "archive.hpp"
#include "browser.hpp"
#include "config.hpp"
#include "security.hpp"
#include "size_text.hpp"
#include "instance.hpp"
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
using namespace chaoszip;
void require(bool b, std::source_location where = std::source_location::current()) {
    if (!b)
        throw std::runtime_error(std::format("Test assertion failed at {}:{}", where.file_name(), where.line()));
}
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
int main(int argc, char** argv) {
    try {
        require(display::size_text(0) == L"0 B");
        require(display::size_text(1) == L"1 B");
        require(display::size_text(1023) == L"1023 B");
        require(display::size_text(1024) == L"1.0 KiB");
        require(display::size_text(1536) == L"1.5 KiB");
        require(display::size_text((1ull << 20) - 1) == L"1.0 MiB");
        require(display::size_text(1ull << 30) == L"1.0 GiB");
        require(display::size_text(100ull << 30) == L"100.0 GiB");
        require(display::size_text(1ull << 40) == L"1.0 TiB");
        require(display::size_text(1ull << 50) == L"1.0 PiB");
        require(display::size_text(1ull << 60) == L"1.0 EiB");
        require(display::size_text(UINT64_MAX) == L"16.0 EiB");
        require(display::size_detail(1536) == L"1.5 KiB (1536 bytes)");
        require(display::rate_text(1536.0) == L"1.5 KiB/s");
        require(display::rate_text(0.0) == L"0.0 B/s");
        require(display::rate_text(-1.0) == L"—");
        constexpr auto si = display::UnitSystem::si;
        require(display::size_text(999, si) == L"999 B");
        require(display::size_text(1000, si) == L"1.0 kB");
        require(display::size_text(1536, si) == L"1.5 kB");
        require(display::size_text(1048576, si) == L"1.0 MB");
        require(display::size_text(999999, si) == L"1.0 MB");
        require(display::size_text(UINT64_MAX, si) == L"18.4 EB");
        require(display::size_detail(1000, si) == L"1.0 kB (1000 bytes)");
        require(display::rate_text(1000.0, si) == L"1.0 kB/s");
        const auto mitigation = chaoszip::security::harden_process();
        std::println(
            "Process mitigations: heap={}, DLL search={}, bottom-up ASLR={}, high entropy={}, System32={}, CFG={}",
            mitigation.heap_termination, mitigation.restricted_dll_search, mitigation.bottom_up_aslr,
            mitigation.high_entropy_aslr, mitigation.prefer_system32, mitigation.control_flow_guard);
        namespace hk = chaoszip::hotkeys;
        auto keys = hk::defaults();
        require(hk::valid(keys));
        require(hk::lookup(keys, {'O', hk::ctrl}) == hk::Action::open);
        require(hk::lookup(keys, {VK_RETURN, 0}) == hk::Action::activate);
        require(hk::lookup(keys, {'T', hk::ctrl}) == hk::Action::new_tab);
        require(hk::lookup(keys, {VK_TAB, hk::ctrl}) == hk::Action::next_tab);
        require(hk::lookup(keys, {VK_TAB, hk::ctrl | hk::shift}) == hk::Action::previous_tab);
        require(hk::lookup(keys, {'W', hk::ctrl | hk::shift}) == hk::Action::close_tab);
        require(!hk::valid(hk::Chord{VK_F4, hk::alt}));
        require(!hk::valid(hk::Chord{VK_CONTROL, 0}));
        require(hk::native_edit_key({'C', hk::ctrl}) && !hk::native_edit_key({'O', hk::ctrl}));
        auto keyIndex = [](hk::Action action) { return static_cast<size_t>(action); };
        keys[keyIndex(hk::Action::open)] = {'K', hk::ctrl | hk::shift};
        keys[keyIndex(hk::Action::copy_paths)] = {};
        require(hk::valid(keys) && !hk::lookup(keys, {'O', hk::ctrl}));
        require(hk::parse(hk::serialize(keys)) == keys);
        auto conflicting = keys;
        conflicting[keyIndex(hk::Action::create)] = keys[keyIndex(hk::Action::open)];
        require(!hk::valid(conflicting));
        require(hk::parse("open=78,1\n") == hk::defaults());
        require(hk::parse("open=999,1\n") == hk::defaults());
        namespace ap = chaoszip::appearance;
        auto prefs = ap::Preferences{};
        require(ap::valid(prefs));
        prefs.ui = L"Microsoft YaHei UI";
        prefs.list = L"Segoe UI";
        prefs.mono = L"Consolas";
        prefs.cjk = L"微软雅黑";
        prefs.ui_pt = 12;
        prefs.list_pt = 13;
        prefs.mono_pt = 14;
        prefs.cjk_pt = 15;
        prefs.scale = 125;
        prefs.theme = ap::Theme::dark;
        prefs.mode = ap::Mono::tabular;
        prefs.follow_text_scale = false;
        prefs.ligatures = true;
        require(ap::parse(ap::serialize(prefs)) == prefs);
        require(ap::parse(L"scale=0\n") == ap::Preferences{});
        require(ap::parse(L"future=value\n") == ap::Preferences{});
        auto ranges = ap::runs(L"A1中文e\u0301\U00020000.txt");
        require(ranges.size() == 7);
        require(ranges[0].script == ap::Script::latin && ranges[0].length == 1);
        require(ranges[1].script == ap::Script::digit && ranges[1].start == 1);
        require(ranges[2].script == ap::Script::cjk && ranges[2].length == 2);
        require(ranges[3].script == ap::Script::latin && ranges[3].length == 2);
        require(ranges[4].script == ap::Script::cjk && ranges[4].length == 2);
        namespace cfg = chaoszip::config;
        cfg::Settings settings{prefs, keys, true, si};
        require(cfg::parse("[general]\nsize_base=1000\n").size_units == si);
        require(cfg::parse("[general]\nsize_base=1024\n").size_units == display::UnitSystem::iec);
        require(!cfg::Settings{}.single_instance);
        require(cfg::parse("[general]\nsingle_instance=1\n").single_instance);
        require(!cfg::parse("[general]\nsingle_instance=0\n").single_instance);
        namespace inst = chaoszip::instance;
        inst::Request request{L"7z", {fs::path(L"C:\\sample folder\\中文.7z")}};
        require(inst::decode(inst::encode(request)) == request);
        require(inst::decode(inst::encode({})) == inst::Request{});
        require(!inst::decode(std::array{L'x'}));
        require(!inst::decode(std::array{L'\0', L'x', L'\0'}));
        require(inst::quote(L"a b") == L"\"a b\"");
        require(cfg::parse(cfg::serialize(settings)) == settings);
        require(cfg::parse("\xef\xbb\xbf" + cfg::serialize(settings)) == settings);
        require(cfg::parse(cfg::serialize(settings) + "\n[future]\nui=Other\nopen=78,1\n") == settings);
        require(cfg::parse("[appearance]\nscale=0\n[hotkeys]\n" + hk::serialize(keys)) ==
                cfg::Settings{ap::Preferences{}, keys});
        auto configRoot =
            fs::temp_directory_path() / (L"chaoszip-config-test-" + std::to_wstring(GetCurrentProcessId()));
        require(fs::create_directory(configRoot));
        struct ConfigCleanup {
            fs::path p;
            ~ConfigCleanup() {
                std::error_code ec;
                fs::remove_all(p, ec);
            }
        } configCleanup{configRoot};
        auto config = configRoot / cfg::filename;
        require(cfg::load(config) == cfg::Settings{} && !fs::exists(config));
        cfg::save(config, settings);
        require(cfg::load(config) == settings);
        auto stale = settings;
        stale.single_instance = false;
        stale.appearance.ui_pt = 19;
        cfg::save_section(config, stale, cfg::Section::appearance);
        require(cfg::load(config).single_instance && cfg::load(config).appearance.ui_pt == 19);
        stale.size_units = display::UnitSystem::iec;
        cfg::save_section(config, stale, cfg::Section::size_units);
        auto merged = cfg::load(config);
        require(merged.single_instance && merged.appearance.ui_pt == 19 && merged.hotkeys == keys &&
                merged.size_units == display::UnitSystem::iec);
        cfg::save(config, settings);
        settings.appearance.ui_pt = 18;
        cfg::save(config, settings);
        require(cfg::load(config).hotkeys == keys);
        settings.hotkeys = hk::defaults();
        cfg::save(config, settings);
        require(cfg::load(config).appearance.ui_pt == 18);
        require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
        fs::remove(config);
        require(cfg::load(config) == cfg::Settings{} && !fs::exists(config));
        cfg::save(config, cfg::Settings{});
        require(cfg::load(config) == cfg::Settings{});
        require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
        // A failed save must not destroy the current configuration.
        auto invalidSettings = settings;
        invalidSettings.appearance.ui_pt = 0;
        bool saveRejected = false;
        try {
            cfg::save(config, invalidSettings);
        } catch (...) {
            saveRejected = true;
        }
        require(saveRejected && cfg::load(config) == cfg::Settings{});
        require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
        require(safe_relative(L"folder/a.txt") == fs::path(L"folder\\a.txt"));
        for (const auto* p : {L"..\\escape", L"C:\\escape", L"\\root", L"a//b", L"a:stream", L"aux.txt", L"dir\\COM1",
                              L"trailing.", L"dot\\..", L"NUL .txt", L"COM\u00b9.txt"}) {
            bool rejected = false;
            try {
                (void)safe_relative(p);
            } catch (...) {
                rejected = true;
            }
            require(rejected);
        }
        const std::array model{Entry{L"src/a.txt", 8, false, 4, false}, Entry{L"src/sub/b.txt", 20, false, 9, true},
                               Entry{L"src/empty/", 0, true}, Entry{L"README.txt", 10, false, 5, false},
                               Entry{L"other/a.txt", 3, false, 2, false}};
        auto rootRows = browse(model);
        require(rootRows.size() == 3 && rootRows[0].name == L"other" && rootRows[1].name == L"src" &&
                rootRows[1].directory);
        auto selected = selected_indices(model, std::span<const BrowserRow>{rootRows}.subspan(1, 1));
        require(selected == std::vector<uint32_t>{0, 1, 2});
        auto children = browse(model, BrowserOptions{.directory = L"src"});
        require(children.size() == 3 && children[0].name == L"empty" && children[1].name == L"sub");
        auto found = browse(model, BrowserOptions{.query = L"A.TXT", .sort_column = 1, .descending = true});
        require(found.size() == 2 && found[0].index == 0 && found[1].index == 4);
        require(parent_directory(L"src\\sub") == L"src");
        auto renames = rename_entries(model, rootRows[1], L"source");
        require(renames.size() == 3 && renames[0].index == 0 && renames[0].path == L"source\\a.txt");
        bool conflictRename = false;
        try {
            (void)rename_entries(model, rootRows[1], L"other");
        } catch (...) {
            conflictRename = true;
        }
        require(conflictRename);
        if (argc > 1 && std::string_view(argv[1]) == "large") {
            large_files();
            return 0;
        }
        auto resources = system_resources();
        require(resources.logical_processors > 0);
        Progress telemetry;
        telemetry.reset();
        auto browsed = browse(model, BrowserOptions{.progress = &telemetry});
        require(browsed.size() == rootRows.size());
        telemetry.cancel = true;
        bool stopped = false;
        try {
            (void)browse(model, BrowserOptions{.progress = &telemetry});
        } catch (...) {
            stopped = true;
        }
        require(stopped);
        if (argc > 1 && std::string_view(argv[1]) == "roundtrip") {
            auto root = fs::temp_directory_path() / (L"chaoszip-test-" + std::to_wstring(GetCurrentProcessId()));
            require(fs::create_directory(root));
            struct Cleanup {
                fs::path p;
                ~Cleanup() {
                    std::error_code ec;
                    fs::remove_all(p, ec);
                }
            } cleanup{root};
            auto input = root / L"hello.txt", arc = root / L"sample.7z", out = root / L"output";
            {
                std::ofstream f(input, std::ios::binary);
                f << "hello chaos";
            }
            Progress p;
            // 2020-01-01 UTC, on a whole two-second ZIP timestamp boundary.
            constexpr uint64_t timestamp = 132223104000000000ull;
            FILETIME stamp{static_cast<DWORD>(timestamp), static_cast<DWORD>(timestamp >> 32)};
            {
                auto file = CreateFileW(input.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                        0, nullptr);
                require(file != INVALID_HANDLE_VALUE);
                const bool ok = SetFileTime(file, nullptr, nullptr, &stamp) != FALSE;
                CloseHandle(file);
                require(ok);
            }
            auto metadataArc = root / L"metadata.7z";
            create(metadataArc, std::array{input}, p);
            auto metadata = list(metadataArc, p);
            require(metadata.size() == 1 && metadata.front().modified_time == timestamp);
            auto metadataOut = root / L"metadata-out";
            extract(metadataArc, metadataOut, p);
            WIN32_FILE_ATTRIBUTE_DATA restored{};
            require(GetFileAttributesExW((metadataOut / L"hello.txt").c_str(), GetFileExInfoStandard, &restored));
            require(((static_cast<uint64_t>(restored.ftLastWriteTime.dwHighDateTime) << 32) |
                     restored.ftLastWriteTime.dwLowDateTime) == timestamp);
            require(p.metadata_warnings == 0);
            auto metadataFolder = root / L"metadata-folder";
            fs::create_directory(metadataFolder);
            auto hidden = metadataFolder / L"hidden.txt";
            {
                std::ofstream file(hidden);
                file << "hidden";
            }
            require(SetFileAttributesW(hidden.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
            {
                auto dir = CreateFileW(metadataFolder.c_str(), FILE_WRITE_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                require(dir != INVALID_HANDLE_VALUE);
                bool ok = SetFileTime(dir, nullptr, nullptr, &stamp) != FALSE;
                CloseHandle(dir);
                require(ok);
            }
            auto folderArc = root / L"folder-metadata.7z";
            create(folderArc, std::array{metadataFolder}, p);
            auto folderOut = root / L"folder-metadata-out";
            extract(folderArc, folderOut, p);
            auto restoredFolder = folderOut / L"metadata-folder";
            require(GetFileAttributesExW(restoredFolder.c_str(), GetFileExInfoStandard, &restored));
            require(((static_cast<uint64_t>(restored.ftLastWriteTime.dwHighDateTime) << 32) |
                     restored.ftLastWriteTime.dwLowDateTime) == timestamp);
            require((GetFileAttributesW((restoredFolder / L"hidden.txt").c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0);
            auto outer = root / L"nested.zip";
            create(outer, std::array{metadataArc}, p, Conflict::fail, CreateOptions{.format = L"zip"});
            const auto outerListing = inspect(outer, p);
            require(outerListing.entries.size() == 1);
            const std::array nestedSelection{uint32_t{0}};
            auto nestedOut = root / L"nested-out";
            extract(outer, nestedOut, p, Conflict::fail,
                    ReadOptions{.indices = nestedSelection, .format = outerListing.format, .restore_metadata = false});
            auto nested = inspect(nestedOut / L"metadata.7z", p);
            require(nested.format == L"7z" && nested.entries.front().path == L"hello.txt");
            const auto available = formats();
            require(!available.empty());
            require(std::ranges::any_of(
                available, [](const FormatInfo& f) { return f.name == L"7z" && f.readable && f.writable; }));
            require(std::ranges::any_of(available, [](const FormatInfo& f) { return f.readable && !f.writable; }));
            for (const auto& format : available) {
                if (!format.writable)
                    continue;
                std::println("Testing writable format: {}", fs::path(format.name).string());
                auto file = root / (format.name + (format.extensions.empty() ? L"" : L"." + format.extensions.front()));
                auto dest = root / (format.name + L"-decoded");
                create(file, std::array{input}, p, Conflict::fail, CreateOptions{.format = format.name});
                auto decoded = inspect(file, p, ReadOptions{.format = format.name});
                require(decoded.format == format.name && !decoded.entries.empty());
                test(file, p, ReadOptions{.format = format.name});
                extract(file, dest, p, Conflict::fail, ReadOptions{.format = format.name});
                bool matching = false;
                for (const auto& item : fs::recursive_directory_iterator(dest)) {
                    if (!item.is_regular_file())
                        continue;
                    std::ifstream data(item.path(), std::ios::binary);
                    if (std::string(std::istreambuf_iterator<char>(data), {}) == "hello chaos")
                        matching = true;
                }
                require(matching);
            }
            auto seven = std::ranges::find_if(available, [](const FormatInfo& f) { return f.name == L"7z"; });
            require(seven != available.end() && seven->thread_options && seven->memory_options);
            auto configured = root / L"configured.7z";
            p.reset();
            create(configured, std::array{input}, p, Conflict::fail,
                   CreateOptions{.format = L"7z", .resources = {.memory_bytes = 256ull << 20, .threads = 2}});
            require(p.read_bytes >= 11 && p.written_bytes > 0);
            require(inspect(configured, p).entries.size() == 1);
            auto adaptive = root / L"adaptive.7z";
            p.reset();
            create(adaptive, std::array{input}, p, Conflict::fail,
                   CreateOptions{.format = L"7z", .resources = {.adaptive_memory = true}});
            test(adaptive, p);
            for (const auto* format : {L"7z", L"zip"}) {
                p.reset();
                auto base = root / (std::wstring(L"volumes.") + format);
                CreateOptions options{.format = format, .volume_bytes = 64};
                if (std::wstring_view(format) == L"7z") {
                    options.method = L"LZMA2:d=16m";
                    options.solid = false;
                } else
                    options.method = L"Deflate";
                auto first = create(base, std::array{input}, p, Conflict::fail, options);
                require(first == fs::path(base.wstring() + L".001") && !fs::exists(base));
                require(fs::exists(fs::path(base.wstring() + L".002")));
                auto split = inspect(first, p);
                require(split.format == format && split.entries.size() == 1);
                test(first, p, ReadOptions{.format = split.format});
                auto target = root / (std::wstring(L"volumes-out-") + format);
                extract(first, target, p, Conflict::fail, ReadOptions{.format = split.format});
                std::ifstream data(target / L"hello.txt", std::ios::binary);
                require(std::string(std::istreambuf_iterator<char>(data), {}) == "hello chaos");
                auto raw = inspect(first, p, ReadOptions{.format = L"Split"});
                require(raw.format == L"Split" && raw.entries.size() == 1);
                bool collision = false;
                try {
                    create(base, std::array{input}, p, Conflict::replace, options);
                } catch (...) {
                    collision = true;
                }
                require(collision);
                test(first, p, ReadOptions{.format = split.format});
                bool editRejected = false;
                const std::array remove{uint32_t{0}};
                try {
                    edit(first, {}, p, EditOptions{.remove = remove, .format = split.format});
                } catch (...) {
                    editRejected = true;
                }
                require(editRejected);
                test(first, p, ReadOptions{.format = split.format});
            }
            create(arc, std::array{input}, p);
            // Detection is driven by content, not the extension.
            auto disguised = root / L"renamed.zip", extensionless = root / L"extensionless";
            fs::copy_file(arc, disguised);
            fs::copy_file(arc, extensionless);
            require(inspect(disguised, p).format == L"7z");
            require(inspect(extensionless, p).format == L"7z");
            auto decoded = inspect(disguised, p);
            test(disguised, p, ReadOptions{.format = decoded.format});
            extract(disguised, root / L"disguised-out", p, Conflict::fail, ReadOptions{.format = decoded.format});
            require(fs::exists(root / L"disguised-out" / L"hello.txt"));
            auto zipPlain = root / L"plain.zip";
            create(zipPlain, std::array{input}, p, Conflict::fail, CreateOptions{.format = L"zip"});
            auto misleading = root / L"zip-as-7z.7z";
            fs::copy_file(zipPlain, misleading);
            require(inspect(misleading, p).format == L"zip");
            auto zipNoExt = root / L"zip-without-extension";
            fs::copy_file(zipPlain, zipNoExt);
            require(inspect(zipNoExt, p).format == L"zip");
            auto tar = root / L"offset.tar";
            create(tar, std::array{input}, p, Conflict::fail, CreateOptions{.format = L"tar"});
            auto tarRenamed = root / L"tar-as-zip.zip";
            fs::copy_file(tar, tarRenamed);
            require(inspect(tarRenamed, p).format == L"tar");
            auto text = root / L"not-an-archive.7z";
            {
                std::ofstream plain(text, std::ios::binary);
                plain << "ordinary text, not a 7z archive";
            }
            bool rejected = false;
            try {
                (void)inspect(text, p, ReadOptions{.format = L"7z"});
            } catch (...) {
                rejected = true;
            }
            require(rejected);
            // An embedded archive beyond the formerly hard-coded 1 MiB search limit.
            auto embedded = root / L"embedded.bin";
            {
                std::ofstream host(embedded, std::ios::binary);
                const std::string prefix(2 * 1024 * 1024, 'Q');
                host.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
                std::ifstream content(arc, std::ios::binary);
                host << content.rdbuf();
            }
            require(inspect(embedded, p).format == L"7z");
            test(embedded, p, ReadOptions{.format = L"7z"});
            auto entries = list(arc, p);
            require(entries.size() == 1 && entries[0].path == L"hello.txt" && entries[0].size == 11);
            test(arc, p);
            extract(arc, out, p);
            std::ifstream f(out / L"hello.txt", std::ios::binary);
            std::string result((std::istreambuf_iterator<char>(f)), {});
            require(result == "hello chaos");
            f.close();
            bool refused = false;
            try {
                extract(arc, out, p);
            } catch (...) {
                refused = true;
            }
            require(refused);
            {
                std::ofstream old(out / L"hello.txt", std::ios::binary | std::ios::trunc);
                old << "existing";
            }
            extract(arc, out, p, Conflict::skip);
            {
                std::ifstream old(out / L"hello.txt", std::ios::binary);
                std::string content((std::istreambuf_iterator<char>(old)), {});
                require(content == "existing");
            }
            extract(arc, out, p, Conflict::rename);
            require(fs::exists(out / L"hello (1).txt"));
            extract(arc, out, p, Conflict::replace);
            {
                std::ifstream replaced(out / L"hello.txt", std::ios::binary);
                std::string content((std::istreambuf_iterator<char>(replaced)), {});
                require(content == "hello chaos");
            }
            auto folder = root / L"folder";
            fs::create_directories(folder / L"empty");
            {
                std::ofstream child(folder / L"child.txt");
                child << "child";
            }
            create(arc, std::array{folder}, p, Conflict::replace);
            auto tree = list(arc, p);
            require(tree.size() == 3);
            auto treeOut = root / L"tree";
            extract(arc, treeOut, p);
            require(fs::is_directory(treeOut / L"folder" / L"empty") && fs::exists(treeOut / L"folder" / L"child.txt"));
            auto childIndex = std::ranges::find_if(tree, [](const Entry& e) { return e.path.ends_with(L"child.txt"); });
            require(childIndex != tree.end());
            const std::array chosen{static_cast<uint32_t>(childIndex - tree.begin())};
            auto selectedOut = root / L"selected";
            extract(arc, selectedOut, p, Conflict::fail, ReadOptions{.indices = chosen});
            require(fs::exists(selectedOut / L"folder" / L"child.txt") &&
                    !fs::exists(selectedOut / L"folder" / L"empty"));
            const auto password = std::wstring(L"test-password");
            const ReadOptions read{.password = [&] { return std::optional{password}; }};
            auto encrypted = root / L"encrypted.7z";
            create(encrypted, std::array{input}, p, Conflict::fail,
                   CreateOptions{.password = password, .encrypt_headers = true});
            require(list(encrypted, p, read).size() == 1);
            bool missing = false;
            try {
                (void)list(encrypted, p);
            } catch (...) {
                missing = true;
            }
            require(missing);
            test(encrypted, p, read);
            auto decrypted = root / L"decrypted";
            extract(encrypted, decrypted, p, Conflict::fail, read);
            require(fs::exists(decrypted / L"hello.txt"));
            auto zip = root / L"encrypted.zip";
            create(zip, std::array{input}, p, Conflict::fail,
                   CreateOptions{.format = L"zip", .level = 7, .password = password});
            auto zipped = list(zip, p);
            require(zipped.size() == 1 && zipped.front().encrypted);
            test(zip, p, read);
            bool wrong = false;
            try {
                test(zip, p, ReadOptions{.password = [] { return std::optional{std::wstring(L"wrong")}; }});
            } catch (...) {
                wrong = true;
            }
            require(wrong);
            // Editing is staged: retain old data, add new files, replace conflicts, remove selected entries.
            auto added = root / L"added.txt";
            {
                std::ofstream content(added, std::ios::binary);
                content << "added";
            }
            auto read_bytes = [](const fs::path& path) {
                std::ifstream f(path, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(f), {});
            };
            for (auto format : {L"7z", L"zip"}) {
                for (bool headers : {false, true}) {
                    if (headers && std::wstring_view(format) == L"zip")
                        continue;
                    auto name = std::wstring(L"secure-edit-") + (headers ? L"headers." : L"data.") + format;
                    auto target = root / name;
                    create(target, std::array{input}, p, Conflict::fail,
                           CreateOptions{.format = format, .password = password, .encrypt_headers = headers});
                    auto bytes = read_bytes(target);
                    bool badPassword = false;
                    try {
                        edit(target, std::array{added}, p, EditOptions{.format = format, .password = [] {
                                                                           return std::optional{std::wstring(L"bad")};
                                                                       }});
                    } catch (...) {
                        badPassword = true;
                    }
                    require(badPassword && read_bytes(target) == bytes);
                    edit(target, std::array{added}, p, EditOptions{.format = format, .password = read.password});
                    auto entries = list(target, p, read);
                    require(entries.size() == 2 &&
                            std::ranges::all_of(entries, [](const Entry& e) { return e.encrypted; }));
                    auto original =
                        std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"hello.txt"; });
                    require(original != entries.end());
                    const std::array replacements{
                        Replacement{static_cast<uint32_t>(original - entries.begin()), added}};
                    edit(target, {}, p,
                         EditOptions{.format = format, .replacements = replacements, .password = read.password});
                    entries = list(target, p, read);
                    auto addedEntry =
                        std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"added.txt"; });
                    require(addedEntry != entries.end());
                    const std::array rename{
                        RenameEntry{static_cast<uint32_t>(addedEntry - entries.begin()), L"renamed.txt"}};
                    edit(target, {}, p, EditOptions{.format = format, .rename = rename, .password = read.password});
                    auto verify = root / (name + L"-out");
                    extract(target, verify, p, Conflict::fail, read);
                    require(read_bytes(verify / L"hello.txt") == "added" &&
                            read_bytes(verify / L"renamed.txt") == "added");
                    entries = list(target, p, read);
                    auto removeEntry =
                        std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"renamed.txt"; });
                    require(removeEntry != entries.end());
                    const std::array remove{static_cast<uint32_t>(removeEntry - entries.begin())};
                    edit(target, {}, p, EditOptions{.remove = remove, .format = format, .password = read.password});
                    require(list(target, p, read).size() == 1);
                    test(target, p, read);
                    bool needsPassword = false;
                    try {
                        (void)list(target, p, ReadOptions{.format = format});
                    } catch (...) {
                        needsPassword = true;
                    }
                    require(needsPassword == headers);
                }
            }
            for (auto format : {L"7z", L"zip"}) {
                {
                    std::ofstream content(input, std::ios::binary | std::ios::trunc);
                    content << "hello chaos";
                }
                auto editable = root / (std::wstring_view(format) == L"zip" ? L"edit.zip" : L"edit.7z");
                create(editable, std::array{input}, p, Conflict::fail, CreateOptions{.format = format});
                edit(editable, std::array{added}, p, EditOptions{.directory = L"nested"});
                auto contents = list(editable, p);
                require(contents.size() == 2);
                auto original = std::ranges::find_if(contents, [](const Entry& e) { return e.path == L"hello.txt"; });
                require(original != contents.end());
                const std::array directReplace{Replacement{static_cast<uint32_t>(original - contents.begin()), input}};
                edit(editable, {}, p, EditOptions{.replacements = directReplace});
                contents = list(editable, p);
                require(contents.size() == 2 &&
                        std::ranges::any_of(contents, [](const Entry& e) { return e.path == L"hello.txt"; }));
                auto verify = root / (std::wstring_view(format) == L"zip" ? L"zip-edit-out" : L"7z-edit-out");
                extract(editable, verify, p);
                require(read_bytes(verify / L"nested" / L"added.txt") == "added");
                require(read_bytes(verify / L"hello.txt") == "hello chaos");
                const auto before = read_bytes(editable);
                bool refused = false;
                try {
                    edit(editable, std::array{input}, p);
                } catch (...) {
                    refused = true;
                }
                require(refused && read_bytes(editable) == before);
                const std::array invalid{uint32_t{999}};
                refused = false;
                try {
                    edit(editable, {}, p, EditOptions{.remove = invalid});
                } catch (...) {
                    refused = true;
                }
                require(refused && read_bytes(editable) == before);
                p.cancel = true;
                refused = false;
                try {
                    edit(editable, std::array{added}, p);
                } catch (...) {
                    refused = true;
                }
                p.cancel = false;
                require(refused && read_bytes(editable) == before);
                {
                    std::ofstream content(input, std::ios::binary | std::ios::trunc);
                    content << "changed";
                }
                edit(editable, std::array{input}, p, EditOptions{.conflict = Conflict::skip});
                contents = list(editable, p);
                original = std::ranges::find_if(contents, [](const Entry& e) { return e.path == L"hello.txt"; });
                require(original != contents.end());
                const auto previousSize = original->size;
                edit(editable, std::array{input}, p, EditOptions{.conflict = Conflict::replace});
                contents = list(editable, p);
                original = std::ranges::find_if(contents, [](const Entry& e) { return e.path == L"hello.txt"; });
                require(original != contents.end() && original->size == 7);
                require(previousSize == 11);
                extract(editable, verify, p, Conflict::replace);
                require(read_bytes(verify / L"hello.txt") == "changed");
                const std::array remove{static_cast<uint32_t>(original - contents.begin())};
                edit(editable, {}, p, EditOptions{.remove = remove});
                auto remaining = list(editable, p);
                require(remaining.size() == 1 && remaining.front().path.ends_with(L"added.txt"));
                auto rootView = browse(remaining);
                auto rename = rename_entries(remaining, rootView.front(), L"renamed");
                edit(editable, {}, p, EditOptions{.rename = rename});
                remaining = list(editable, p);
                require(remaining.size() == 1 && archive_path(remaining.front().path) == L"renamed\\added.txt");
                const std::array folders{std::wstring(L"empty")};
                edit(editable, {}, p, EditOptions{.folders = folders});
                remaining = list(editable, p);
                require(remaining.size() == 2);
                const auto beforeRename = read_bytes(editable);
                auto current = std::ranges::find_if(remaining, [](const Entry& e) { return !e.directory; });
                require(current != remaining.end());
                const std::array collision{RenameEntry{static_cast<uint32_t>(current - remaining.begin()), L"empty"}};
                bool collisionRejected = false;
                try {
                    edit(editable, {}, p, EditOptions{.rename = collision});
                } catch (...) {
                    collisionRejected = true;
                }
                require(collisionRejected && read_bytes(editable) == beforeRename);
                const std::array fileRename{
                    RenameEntry{static_cast<uint32_t>(current - remaining.begin()), L"renamed\\final.txt"}};
                edit(editable, {}, p, EditOptions{.rename = fileRename});
                auto renamedOut = root / (std::wstring_view(format) == L"zip" ? L"zip-renamed" : L"7z-renamed");
                extract(editable, renamedOut, p);
                require(read_bytes(renamedOut / L"renamed" / L"final.txt") == "added" &&
                        fs::is_directory(renamedOut / L"empty"));
                test(editable, p);
                const std::array both{uint32_t{0}, uint32_t{1}};
                edit(editable, {}, p, EditOptions{.remove = both});
                require(list(editable, p).empty());
            }
            bool refusedEdit = false;
            try {
                edit(zip, std::array{added}, p);
            } catch (...) {
                refusedEdit = true;
            }
            require(refusedEdit);
            test(zip, p, read);
        }
        return 0;
    } catch (const std::exception& e) {
        std::println(stderr, "{}", e.what());
        return 1;
    }
}
