#pragma once
#include "archive/archive.hpp"
#include <Windows.h>
#include <propidl.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <7zip/Archive/IArchive.h>
#include <7zip/IPassword.h>
#include <mutex>
#include <map>
#include <fstream>
#include <ranges>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <memory>
#include <set>
#include <stdexcept>
#include <format>
#include <concepts>
#include <source_location>
#include <bit>
#include <array>
#include <string_view>
#include <system_error>

namespace chaoszip::archive_detail {
using Microsoft::WRL::ComPtr;
void check(HRESULT, std::string_view, std::source_location where = std::source_location::current());
HRESULT last_error() noexcept;
struct Variant {
    PROPVARIANT v{};
    ~Variant() {
        PropVariantClear(&v);
    }
};
template <class D, std::derived_from<IUnknown> I, const GUID* Id, class... Extra>
class Ref : public I, public Extra... {
    std::atomic<ULONG> refs_{1};

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) noexcept override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == *Id)
            *out = static_cast<I*>(this);
        else if constexpr (std::derived_from<I, IProgress>) {
            if (id == IID_IProgress)
                *out = static_cast<IProgress*>(this);
        }
        if constexpr (std::derived_from<I, ISequentialInStream>) {
            if (id == IID_ISequentialInStream)
                *out = static_cast<ISequentialInStream*>(this);
        }
        if constexpr (std::derived_from<I, ISequentialOutStream>) {
            if (id == IID_ISequentialOutStream)
                *out = static_cast<ISequentialOutStream*>(this);
        }
        if constexpr ((std::same_as<Extra, ICryptoGetTextPassword> || ...)) {
            if (id == IID_ICryptoGetTextPassword)
                *out = static_cast<ICryptoGetTextPassword*>(this);
        }
        if constexpr ((std::same_as<Extra, ICryptoGetTextPassword2> || ...)) {
            if (id == IID_ICryptoGetTextPassword2)
                *out = static_cast<ICryptoGetTextPassword2*>(this);
        }
        if constexpr ((std::same_as<Extra, IArchiveOpenVolumeCallback> || ...)) {
            if (id == IID_IArchiveOpenVolumeCallback)
                *out = static_cast<IArchiveOpenVolumeCallback*>(this);
        }
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        auto n = --refs_;
        if (!n)
            delete static_cast<D*>(this);
        return n;
    }
};
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value) : h(value) {}
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    Handle(const Handle&) = delete;
};
enum class AccessPattern { normal, sequential };
IInStream* open_input(const fs::path&, Progress* = nullptr, AccessPattern = AccessPattern::normal);
IOutStream* open_output(const fs::path&, Progress&, AccessPattern = AccessPattern::normal);
struct Library {
    HMODULE module{};
    using CreateFn = HRESULT(WINAPI*)(const GUID*, const GUID*, void**);
    using CountFn = HRESULT(WINAPI*)(UInt32*);
    using PropertyFn = HRESULT(WINAPI*)(UInt32, PROPID, PROPVARIANT*);
    CreateFn create{};
    CountFn count{};
    PropertyFn property{};
    Library();
    ~Library();
    Library(const Library&) = delete;
};
std::wstring string_prop(IInArchive&, UInt32, PROPID);
bool bool_prop(IInArchive&, UInt32, PROPID);
bool present(IInArchive&, UInt32, PROPID);
uint64_t size_prop(IInArchive&, UInt32, PROPID);
struct Metadata {
    std::optional<FILETIME> created, accessed, modified;
    std::optional<DWORD> attributes;
};
Metadata archive_metadata(IInArchive&, UInt32);
Entry entry(IInArchive&, UInt32, std::wstring_view defaultName = L"content");
// The supplied password is scoped to one operation, never persisted by the application.
struct PasswordContext {
    const PasswordPrompt& prompt;
    Progress& progress;
    std::mutex mutex;
    std::optional<std::wstring> value;
    bool requested = false;
    PasswordContext(const PasswordPrompt& p, Progress& job) : prompt(p), progress(job) {}
    ~PasswordContext() {
        if (value && !value->empty())
            SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
    }
    HRESULT get(BSTR* out) noexcept {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        try {
            std::lock_guard guard(mutex);
            if (progress.cancel)
                return E_ABORT;
            if (!requested) {
                requested = true;
                if (prompt)
                    value = prompt();
            }
            if (!value)
                return E_ABORT;
            if (!std::in_range<UINT>(value->size()))
                return E_INVALIDARG;
            *out = SysAllocStringLen(value->data(), static_cast<UINT>(value->size()));
            return *out ? S_OK : E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }
};
inline constexpr GUID sevenZipId = {0x23170F69, 0x40C1, 0x278A, {0x10, 0, 0, 1, 0x10, 0x07, 0, 0}};
inline constexpr GUID zipId = {0x23170F69, 0x40C1, 0x278A, {0x10, 0, 0, 1, 0x10, 0x01, 0, 0}};
struct Handler {
    GUID id{};
    FormatInfo info;
    UInt32 flags{};
    UInt32 signature_offset{};
    std::vector<std::vector<unsigned char>> signatures;
    std::vector<std::wstring> additional_extensions;
};
bool same_name(std::wstring_view, std::wstring_view);
std::vector<Handler> handlers(Library&, bool);
class OpenCallback;
struct Session {
    Library lib;
    ComPtr<IArchiveOpenCallback> split_callback;
    ComPtr<IInArchive> split_archive;
    ComPtr<IInStream> stream;
    ComPtr<IArchiveOpenCallback> open_callback;
    OpenCallback* volume_callback{};
    OpenCallback* split_volume_callback{};
    ArchivePart primary;
    ComPtr<IInArchive> arc;
    GUID format{};
    std::wstring default_name = L"content";
    std::wstring format_name;
    Session(const fs::path&, Progress&, PasswordContext&, std::wstring_view requested = {});
    ~Session();
    bool has_external_volumes() const noexcept;
    [[nodiscard]] ArchiveRevision revision() const;
};
HRESULT progress_total(Progress&, UInt64) noexcept;
HRESULT progress_done(Progress&, const UInt64*) noexcept;
void directory(const fs::path&);
void directory_tree(const fs::path&);
DWORD attributes(const fs::path&);
void restore_metadata(const fs::path&, const Metadata&, bool, Progress&) noexcept;
fs::path temporary_sibling(const fs::path&);
struct StagedFile {
    fs::path temporary;
    fs::path destination;
    ComPtr<IOutStream> stream;
    StagedFile(const fs::path&, Progress&, AccessPattern = AccessPattern::normal);
    ~StagedFile();
    bool commit(Conflict);
};
void run_extract(const fs::path&, const fs::path&, Progress&, bool, Conflict, const ReadOptions&);
}
