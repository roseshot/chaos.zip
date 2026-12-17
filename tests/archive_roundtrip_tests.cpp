#include "archive/archive.hpp"
#include "model/browser.hpp"
#include "model/export.hpp"
#include "model/quick_archive.hpp"
#include <Windows.h>
#include <winioctl.h>
#include <cstring>
#include <chrono>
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
void roundtrip() {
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
    {
        using enum shell::QuickAction;
        auto fixture = root / L"quick";
        fs::create_directory(fixture);
        auto item = fixture / L"中文 file.txt";
        std::ofstream(item) << "original";
        const auto archive7z = model::quick_archive({compress_7z, item}, p);
        require(archive7z.filename() == L"中文 file.txt.7z");
        const auto duplicate = model::quick_archive({compress_7z, item}, p);
        require(duplicate != archive7z && fs::exists(archive7z) && fs::exists(duplicate));
        const auto archiveZip = model::quick_archive({compress_zip, item}, p);
        require(archiveZip.filename() == L"中文 file.txt.zip");
        const auto extracted = model::quick_archive({extract_folder, archiveZip}, p);
        require(fs::is_regular_file(extracted / item.filename()));
        const auto again = model::quick_archive({extract_folder, archiveZip}, p);
        require(again != extracted && fs::is_regular_file(again / item.filename()));
        require(model::quick_archive({extract_here, archive7z}, p) == fixture);
        require(fs::is_regular_file(fixture / L"中文 file (1).txt"));
        std::string content;
        std::ifstream(item) >> content;
        require(content == "original");
        const auto dir = fixture / L"folder";
        fs::create_directory(dir);
        std::ofstream(dir / L"a.txt") << "a";
        const auto dirArchive = model::quick_archive({compress_zip, dir}, p);
        const auto dirOut = model::quick_archive({extract_folder, dirArchive}, p);
        require(fs::is_regular_file(dirOut / L"folder" / L"a.txt"));
        p.reset();
    }
    // 2020-01-01 UTC, on a whole two-second ZIP timestamp boundary.
    constexpr uint64_t timestamp = 132223104000000000ull;
    FILETIME stamp{static_cast<DWORD>(timestamp), static_cast<DWORD>(timestamp >> 32)};
    {
        auto file =
            CreateFileW(input.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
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
    require(std::ranges::any_of(available,
                                [](const FormatInfo& f) { return f.name == L"7z" && f.readable && f.writable; }));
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
        require(split.revision == raw.revision);
        require(split.revision.parts.size() >= 2);
        const auto second = fs::path(base.wstring() + L".002");
        require(std::ranges::any_of(split.revision.parts, [&](const ArchivePart& part) {
            return part.path == fs::absolute(second) && part.size == fs::file_size(second);
        }));
        uintmax_t totalBytes = 0;
        size_t partCount = 0;
        for (const auto& item : fs::directory_iterator(root)) {
            if (item.path().filename().wstring().starts_with(base.filename().wstring() + L".")) {
                totalBytes += item.file_size();
                ++partCount;
            }
        }
        require(split.revision.parts.size() == partCount && split.revision.size() == totalBytes);
        check_revision(split.revision);
        bool collision = false;
        try {
            create(base, std::array{input}, p, Conflict::replace, options);
        } catch (...) {
            collision = true;
        }
        require(collision);
        test(first, p, ReadOptions{.format = split.format});
        // A changed or missing sibling must invalidate the same open view.
        const auto originalTime = fs::last_write_time(second);
        fs::last_write_time(second, originalTime - std::chrono::hours(1));
        bool changed = false;
        try {
            check_revision(split.revision);
        } catch (const std::runtime_error&) {
            changed = true;
        }
        require(changed);
        fs::last_write_time(second, originalTime);
        check_revision(split.revision);
        const auto moved = fs::path(second.wstring() + L".moved");
        fs::rename(second, moved);
        bool missing = false;
        try {
            check_revision(split.revision);
        } catch (const std::runtime_error&) {
            missing = true;
        }
        require(missing);
        fs::rename(moved, second);
        check_revision(split.revision);
        test(first, p, ReadOptions{.format = split.format});

        const auto unrelated = fs::path(base.wstring() + L".999");
        std::ofstream(unrelated) << "unrelated";
        const std::array cancelledRename{RenameEntry{0, L"cancelled.txt"}};
        p.cancel = true;
        bool cancelled = false;
        try {
            edit(first, {}, p, EditOptions{.format = split.format, .rename = cancelledRename});
        } catch (...) {
            cancelled = true;
        }
        p.reset();
        require(cancelled);
        check_revision(split.revision);
        // A locked sibling makes publication fail after the first part has been
        // withdrawn. All original bytes and timestamps must survive rollback.
        const std::array rename{RenameEntry{0, L"renamed.txt"}};
        HANDLE locked = CreateFileW(second.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        require(locked != INVALID_HANDLE_VALUE);
        bool rolledBack = false;
        try {
            edit(first, {}, p,
                 EditOptions{.format = split.format, .rename = rename, .expected_revision = &split.revision});
        } catch (...) {
            rolledBack = true;
        }
        CloseHandle(locked);
        require(rolledBack);
        check_revision(split.revision);
        test(first, p, ReadOptions{.format = split.format});
        require(list(first, p).front().path == L"hello.txt");

        auto large = root / L"split-payload.bin";
        {
            std::ofstream payload(large, std::ios::binary);
            uint32_t random = 123456789;
            for (size_t i = 0; i < 4096; ++i) {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                payload.put(static_cast<char>(random & 255));
            }
        }
        edit(first, std::array{large}, p,
             EditOptions{.format = split.format, .rename = rename, .expected_revision = &split.revision});
        auto grown = inspect(first, p);
        require(grown.entries.size() == 2 && grown.revision.parts.size() > split.revision.parts.size());
        bool stale = false;
        try {
            edit(first, {}, p,
                 EditOptions{.format = split.format, .rename = rename, .expected_revision = &split.revision});
        } catch (...) {
            stale = true;
        }
        require(stale);
        check_revision(grown.revision);
        auto largeEntry =
            std::ranges::find_if(grown.entries, [](const Entry& item) { return item.path == L"split-payload.bin"; });
        require(largeEntry != grown.entries.end());
        const std::array replace{Replacement{static_cast<uint32_t>(largeEntry - grown.entries.begin()), input}};
        edit(first, {}, p,
             EditOptions{.format = split.format, .replacements = replace, .expected_revision = &grown.revision});
        auto shrunk = inspect(first, p);
        require(shrunk.revision.parts.size() < grown.revision.parts.size());
        for (const auto& part : grown.revision.parts)
            if (std::ranges::none_of(shrunk.revision.parts,
                                     [&](const ArchivePart& item) { return item.path == part.path; }))
                require(!fs::exists(part.path));
        const std::array folders{std::wstring(L"empty")};
        edit(first, {}, p, EditOptions{.format = split.format, .folders = folders});
        auto result = inspect(first, p);
        auto removeEntry =
            std::ranges::find_if(result.entries, [](const Entry& item) { return item.path == L"split-payload.bin"; });
        require(removeEntry != result.entries.end());
        const std::array remove{static_cast<uint32_t>(removeEntry - result.entries.begin())};
        edit(first, {}, p, EditOptions{.remove = remove, .format = split.format});
        auto final = inspect(first, p);
        require(final.entries.size() == 2);
        require(std::ranges::any_of(final.entries,
                                    [](const Entry& item) { return item.directory && item.path == L"empty"; }));
        test(first, p, ReadOptions{.format = split.format});
        auto finalOut = root / (std::wstring(L"split-edited-") + format);
        extract(first, finalOut, p);
        std::ifstream renamedData(finalOut / L"renamed.txt", std::ios::binary);
        require(std::string(std::istreambuf_iterator<char>(renamedData), {}) == "hello chaos");
        require(fs::is_directory(finalOut / L"empty"));
        std::ifstream unrelatedData(unrelated);
        require(std::string(std::istreambuf_iterator<char>(unrelatedData), {}) == "unrelated");
        unrelatedData.close();
        fs::remove(unrelated);
        const auto one = create(root / (std::wstring(L"one-volume.") + format), std::array{input}, p, Conflict::fail,
                                CreateOptions{.format = format, .volume_bytes = 65536});
        auto single = inspect(one, p);
        require(single.revision.parts.size() == 1);
        edit(one, std::array{large}, p, EditOptions{.format = format, .expected_revision = &single.revision});
        require(list(one, p).size() == 2);
        test(one, p);
    }
    create(arc, std::array{input}, p);
    // Detection is driven by content, not the extension.
    auto disguised = root / L"renamed.zip", extensionless = root / L"extensionless";
    fs::copy_file(arc, disguised);
    fs::copy_file(arc, extensionless);
    const auto standalone = inspect(disguised, p);
    require(standalone.format == L"7z" && standalone.revision.parts.size() == 1);
    require(standalone.revision.size() == fs::file_size(disguised));
    check_revision(standalone.revision);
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
    require(fs::exists(selectedOut / L"folder" / L"child.txt") && !fs::exists(selectedOut / L"folder" / L"empty"));
    // A drag from inside a folder exports just the selected leaf, whereas
    // dragging the folder exports its whole subtree, including empty folders.
    const ArchiveIndex exportEntries(list(arc, p), &p);
    const auto rootRows = browse(exportEntries);
    const auto folderRow =
        std::ranges::find_if(rootRows, [](const BrowserRow& row) { return row.directory && row.path == L"folder"; });
    require(folderRow != rootRows.end());
    const auto folderPlan = model::export_plan(exportEntries, std::span{&*folderRow, size_t{1}});
    require(folderPlan.roots == std::vector<fs::path>{L"folder"});
    const auto dragOut = root / L"drag-out";
    extract(arc, dragOut, p, Conflict::fail, ReadOptions{.indices = folderPlan.indices, .restore_metadata = false});
    require(fs::is_regular_file(dragOut / L"folder" / L"child.txt"));
    require(fs::is_directory(dragOut / L"folder" / L"empty"));
    require(!fs::exists(dragOut / L"hello.txt"));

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
    // A single-password split set uses the same authentication and preservation
    // path as a standalone archive; wrong passwords never withdraw any volume.
    for (auto format : {L"7z", L"zip"}) {
        auto target = create(root / (std::wstring(L"secure-split.") + format), std::array{input}, p, Conflict::fail,
                             CreateOptions{.format = format,
                                           .password = password,
                                           .encrypt_headers = std::wstring_view(format) == L"7z",
                                           .volume_bytes = 64});
        auto before = inspect(target, p, read);
        std::vector<std::string> bytes;
        for (const auto& part : before.revision.parts)
            bytes.push_back(read_bytes(part.path));
        bool rejected = false;
        try {
            edit(target, std::array{added}, p,
                 EditOptions{.format = format, .password = [] { return std::optional{std::wstring(L"bad")}; }});
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        check_revision(before.revision);
        for (size_t i = 0; i < bytes.size(); ++i)
            require(read_bytes(before.revision.parts[i].path) == bytes[i]);
        edit(target, std::array{added}, p,
             EditOptions{.format = format, .password = read.password, .expected_revision = &before.revision});
        auto entries = list(target, p, read);
        require(entries.size() == 2 && std::ranges::all_of(entries, [](const Entry& item) { return item.encrypted; }));
        test(target, p, read);
    }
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
                edit(target, std::array{added}, p,
                     EditOptions{.format = format, .password = [] { return std::optional{std::wstring(L"bad")}; }});
            } catch (...) {
                badPassword = true;
            }
            require(badPassword && read_bytes(target) == bytes);
            edit(target, std::array{added}, p, EditOptions{.format = format, .password = read.password});
            auto entries = list(target, p, read);
            require(entries.size() == 2 && std::ranges::all_of(entries, [](const Entry& e) { return e.encrypted; }));
            auto original = std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"hello.txt"; });
            require(original != entries.end());
            const std::array replacements{Replacement{static_cast<uint32_t>(original - entries.begin()), added}};
            edit(target, {}, p, EditOptions{.format = format, .replacements = replacements, .password = read.password});
            entries = list(target, p, read);
            auto addedEntry = std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"added.txt"; });
            require(addedEntry != entries.end());
            const std::array rename{RenameEntry{static_cast<uint32_t>(addedEntry - entries.begin()), L"renamed.txt"}};
            edit(target, {}, p, EditOptions{.format = format, .rename = rename, .password = read.password});
            auto verify = root / (name + L"-out");
            extract(target, verify, p, Conflict::fail, read);
            require(read_bytes(verify / L"hello.txt") == "added" && read_bytes(verify / L"renamed.txt") == "added");
            entries = list(target, p, read);
            auto removeEntry = std::ranges::find_if(entries, [](const Entry& e) { return e.path == L"renamed.txt"; });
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
        const ArchiveIndex remainingIndex(remaining, &p);
        auto rootView = browse(remainingIndex);
        auto rename = rename_entries(remainingIndex, rootView.front(), L"renamed");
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

}
