#include "ui/state.hpp"

namespace chaoszip::ui {
Revision revision(const fs::path& path) {
    return {fs::file_size(path), fs::last_write_time(path)};
}
void check_revision(const fs::path& path, const Revision& expected) {
    if (revision(path) != expected)
        throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
}
std::wstring wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0)
        return L"Operation failed";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    w.pop_back();
    return w;
}
}
