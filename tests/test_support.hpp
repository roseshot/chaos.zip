#pragma once
#include <source_location>
#include <stdexcept>
#include <format>
namespace chaoszip::tests {
inline void require(bool b, std::source_location where = std::source_location::current()) {
    if (!b)
        throw std::runtime_error(std::format("Test assertion failed at {}:{}", where.file_name(), where.line()));
}
void preferences();
void paths_and_browser();
void large_files();
void roundtrip();
void workspace_and_tasks();
void shell_transfer();
void shell_associations();
void internationalization();
}
