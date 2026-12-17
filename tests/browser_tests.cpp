#include "archive/archive.hpp"
#include "model/browser.hpp"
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
void paths_and_browser() {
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
    const ArchiveIndex index(std::vector<Entry>(model.begin(), model.end()));
    auto rootRows = browse(index);
    require(rootRows.size() == 3 && rootRows[0].name == L"other" && rootRows[1].name == L"src" &&
            rootRows[1].directory);
    auto selected = selected_indices(index, std::span<const BrowserRow>{rootRows}.subspan(1, 1));
    require(selected == std::vector<uint32_t>{0, 1, 2});
    auto children = browse(index, BrowserOptions{.directory = L"src"});
    require(children.size() == 3 && children[0].name == L"empty" && children[1].name == L"sub");
    auto found = browse(index, BrowserOptions{.query = L"A.TXT", .sort_column = 1, .descending = true});
    require(found.size() == 2 && found[0].index == 0 && found[1].index == 4);
    require(parent_directory(L"src\\sub") == L"src");
    auto renames = rename_entries(index, rootRows[1], L"source");
    require(renames.size() == 3 && renames[0].index == 0 && renames[0].path == L"source\\a.txt");
    bool conflictRename = false;
    try {
        (void)rename_entries(index, rootRows[1], L"other");
    } catch (...) {
        conflictRename = true;
    }
    require(conflictRename);
    auto resources = system_resources();
    require(resources.logical_processors > 0);
    Progress telemetry;
    telemetry.reset();
    auto browsed = browse(index, BrowserOptions{.progress = &telemetry});
    require(browsed.size() == rootRows.size());
    telemetry.cancel = true;
    bool stopped = false;
    try {
        (void)browse(index, BrowserOptions{.progress = &telemetry});
    } catch (...) {
        stopped = true;
    }
    require(stopped);

    // Large unrelated subtrees do not enter a scoped browse or selection.
    std::vector<Entry> many;
    for (size_t i = 0; i < 100000; ++i)
        many.push_back({L"unrelated/" + std::to_wstring(i) + L"/file.txt", i});
    many.push_back({L"target/sub/file.txt", 7});
    many.push_back({L"target/empty/", 0, true});
    many.push_back({L"target-other/file.txt", 8});
    many.push_back({L"target\\sub\\other.txt", 9});
    many.push_back({L"Target/file.txt", 10});
    many.push_back({L"target/", 0, true});
    many.push_back({L"target", 0, true});
    const ArchiveIndex large(std::move(many));
    require(large.entries().size() == 100007);
    require(large.range(L"target\\").size() == 3);
    require(large.range(L"absent\\").empty());
    require(large.range(L"").size() == large.entries().size());
    telemetry.reset();
    auto scoped = browse(large, BrowserOptions{.directory = L"target", .progress = &telemetry});
    require(scoped.size() == 2 && scoped[0].name == L"empty" && scoped[1].name == L"sub");
    auto search = browse(large, BrowserOptions{.directory = L"target", .query = L"FILE.TXT"});
    require(search.size() == 1 && search[0].index == 100000);
    auto root = browse(large);
    auto folder = std::ranges::find_if(root, [](const BrowserRow& r) { return r.path == L"target"; });
    require(folder != root.end() && folder->index == 100006);
    const std::array chosen{*folder, scoped[1]};
    require(selected_indices(large, chosen) == std::vector<uint32_t>{100000, 100001, 100003, 100005, 100006});
    const auto moved = rename_entries(large, *folder, L"renamed");
    require(moved.size() == 5 && moved.front().index == 100000 && moved.front().path == L"renamed\\sub\\file.txt");
    telemetry.reset();
    telemetry.cancel = true;
    bool indexCancelled = false;
    try {
        (void)ArchiveIndex({Entry{L"file.txt", 1}}, &telemetry);
    } catch (...) {
        indexCancelled = true;
    }
    require(indexCancelled);
    require(browse(ArchiveIndex{}).empty());
    const ArchiveIndex edge({Entry{L"root-x/a", 1}, Entry{L"root/child/file", 2},
                             Entry{L"root", 3}, Entry{L"root/", 0, true},
                             Entry{L"root/child", 0, true}, Entry{L"root/childish/a", 4},
                             Entry{L"root//odd", 5}, Entry{L"root/child/second", 6},
                             Entry{L"\\absolute", 7}, Entry{L"", 0}});
    auto edgeRoot = browse(edge);
    require(edgeRoot.size() == 5);
    auto rootDirectory = std::ranges::find_if(edgeRoot, [](const BrowserRow& row) {
        return row.path == L"root" && row.directory;
    });
    require(rootDirectory != edgeRoot.end() && rootDirectory->index == 3);
    auto edgeRows = browse(edge, BrowserOptions{.directory = L"root"});
    require(edgeRows.size() == 3);
    auto child = std::ranges::find_if(edgeRows, [](const BrowserRow& row) { return row.path == L"root\\child"; });
    require(child != edgeRows.end() && child->index == 4);
    require(selected_indices(edge, std::span(&*child, 1)) == std::vector<uint32_t>{1, 4, 7});
    require(selected_indices(edge, std::span(&*rootDirectory, 1)) == std::vector<uint32_t>{1, 3, 4, 5, 6, 7});
    auto reverse = browse(edge, BrowserOptions{.directory = L"root", .query = L"child", .sort_column = 1, .descending = true});
    require(reverse.size() == 4 && reverse.front().index == 4 && reverse[1].index == 7);
    bool targetConflict = false;
    try {
        (void)rename_entries(edge, *rootDirectory, L"root-x");
    } catch (...) {
        targetConflict = true;
    }
    require(targetConflict);
}

}
