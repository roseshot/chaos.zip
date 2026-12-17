#include "platform/instance.hpp"
#include <sddl.h>
#include <algorithm>
#include <chrono>
#include <format>
#include <limits>
#include <stdexcept>
#include <utility>
#include <cstdint>
#include <cstddef>

namespace chaoszip::instance {
namespace fs = std::filesystem;
namespace {
struct Handle {
    HANDLE h{};
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
std::wstring canonical_path(const fs::path& path) {
    std::error_code ec;
    auto resolved = fs::canonical(path, ec);
    if (ec)
        resolved = fs::absolute(path).lexically_normal();
    auto value = resolved.wstring();
    if (!std::in_range<DWORD>(value.size()))
        throw std::length_error("Executable path too long");
    CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}
std::wstring user_sid(HANDLE process) {
    Handle token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.h))
        throw std::runtime_error("Cannot identify process user");
    DWORD size{};
    GetTokenInformation(token.h, TokenUser, nullptr, 0, &size);
    if (!size)
        throw std::runtime_error("Cannot query process user");
    std::vector<std::byte> data(size);
    if (!GetTokenInformation(token.h, TokenUser, data.data(), size, &size))
        throw std::runtime_error("Cannot query process user");
    auto user = reinterpret_cast<const TOKEN_USER*>(data.data());
    LPWSTR sid{};
    if (!ConvertSidToStringSidW(user->User.Sid, &sid))
        throw std::runtime_error("Cannot identify process user");
    struct Free {
        LPWSTR p;
        ~Free() {
            LocalFree(p);
        }
    } release{sid};
    return sid;
}
bool same_executable(HWND hwnd, const fs::path& executable) {
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (!process.h)
        return false;
    std::wstring image(32768, L'\0');
    DWORD length = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.h, 0, image.data(), &length))
        return false;
    image.resize(length);
    return canonical_path(image) == canonical_path(executable) && user_sid(process.h) == user_sid(GetCurrentProcess());
}
}
std::vector<wchar_t> encode(const Request& request) {
    std::vector<wchar_t> result;
    auto add = [&](std::wstring_view value) {
        if (value.find(L'\0') != value.npos)
            throw std::invalid_argument("Embedded NUL in open request");
        result.insert(result.end(), value.begin(), value.end());
        result.push_back(L'\0');
    };
    add(request.format);
    for (const auto& path : request.paths) {
        if (!path.is_absolute())
            throw std::invalid_argument("Open request paths must be absolute");
        add(path.native());
    }
    if (result.size() > MAXDWORD / sizeof(wchar_t))
        throw std::length_error("Open request exceeds Win32 message size");
    return result;
}
std::optional<Request> decode(std::span<const wchar_t> data) {
    if (data.empty() || data.back() != L'\0')
        return {};
    Request result;
    size_t begin = 0;
    bool first = true;
    for (size_t i = 0; i < data.size(); ++i) {
        if (data[i] != L'\0')
            continue;
        std::wstring_view value(data.data() + begin, i - begin);
        if (first) {
            result.format = value;
            first = false;
        } else {
            if (value.empty())
                return {};
            fs::path path(value);
            if (!path.is_absolute())
                return {};
            result.paths.push_back(std::move(path));
        }
        begin = i + 1;
    }
    if (!result.format.empty() && result.paths.size() != 1)
        return {};
    return result;
}
std::wstring quote(std::wstring_view value) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (auto ch : value) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        if (ch == L'"')
            result.append(slashes + 1, L'\\');
        result.append(slashes, L'\\');
        slashes = 0;
        result.push_back(ch);
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}
std::wstring scope(const fs::path& executable) {
    // Stable installation-local rendezvous; not a cryptographic authentication token.
    uint64_t hash = 14695981039346656037ull;
    for (auto ch : canonical_path(executable)) {
        hash ^= static_cast<uint16_t>(ch);
        hash *= 1099511628211ull;
    }
    return std::format(L"chaoszip.instance.{}.{:016x}", user_sid(GetCurrentProcess()), hash);
}
void launch(const fs::path& executable, const Request& request) {
    std::wstring command = quote(executable.native());
    if (!request.format.empty())
        command += L" --open-format " + quote(request.format);
    for (const auto& path : request.paths)
        command += L" " + quote(fs::absolute(path).native());
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                        &pi))
        throw std::runtime_error("Cannot launch a new chaos.zip process");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
Coordinator::Coordinator(std::wstring name) : name_(std::move(name)) {
    auto mutexName = L"Local\\" + name_;
    mutex_ = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!mutex_)
        throw std::runtime_error("Cannot create single-instance rendezvous");
}
Coordinator::~Coordinator() {
    if (owner_)
        ReleaseMutex(mutex_);
    if (mutex_)
        CloseHandle(mutex_);
}
bool Coordinator::acquire_or_forward(const Request& request, const fs::path& executable) {
    auto data = encode(request);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    do {
        auto status = WaitForSingleObject(mutex_, 0);
        if (status == WAIT_OBJECT_0 || status == WAIT_ABANDONED) {
            owner_ = true;
            return true;
        }
        if (status != WAIT_TIMEOUT)
            throw std::runtime_error("Cannot acquire single-instance rendezvous");
        for (HWND hwnd = nullptr; (hwnd = FindWindowExW(nullptr, hwnd, L"chaoszip.Main", nullptr));) {
            if (!GetPropW(hwnd, name_.c_str()))
                continue;
            try {
                if (!same_executable(hwnd, executable))
                    continue;
            } catch (...) {
                continue;
            }
            COPYDATASTRUCT message{copydata_tag, static_cast<DWORD>(data.size() * sizeof(wchar_t)), data.data()};
            DWORD_PTR accepted{};
            DWORD pid{};
            GetWindowThreadProcessId(hwnd, &pid);
            AllowSetForegroundWindow(pid);
            if (!SendMessageTimeoutW(hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&message),
                                     SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 3000, &accepted) ||
                !accepted)
                throw std::runtime_error("Existing instance could not accept the open request");
            return false;
        }
        Sleep(100);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Existing instance is not ready or cannot be reached");
}
void Coordinator::publish(HWND hwnd) {
    if (!owner_ || !SetPropW(hwnd, name_.c_str(), reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1))))
        throw std::runtime_error("Cannot publish single-instance window");
}
void Coordinator::unpublish(HWND hwnd) noexcept {
    if (owner_)
        RemovePropW(hwnd, name_.c_str());
}
}
