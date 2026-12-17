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
}

}
