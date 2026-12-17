#include "archive.hpp"
#include <Windows.h>
#include <propidl.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <Common/MyInitGuid.h>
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

namespace chaoszip {
void Progress::reset() noexcept {
    total = 0;
    completed = 0;
    read_bytes = 0;
    written_bytes = 0;
    metadata_warnings = 0;
    free_space = unknown_space;
    unit = ProgressUnit::unknown;
    phase = Phase::idle;
    cancel = false;
}
void Progress::begin(Phase value, ProgressUnit kind, uint64_t limit) noexcept {
    completed = 0;
    total = limit;
    unit = kind;
    phase = value;
}
SystemResources system_resources() noexcept {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    SystemResources result{};
    if (GlobalMemoryStatusEx(&memory)) {
        result.available_memory = memory.ullAvailPhys;
        result.total_memory = memory.ullTotalPhys;
    }
    result.logical_processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return result;
}
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr, std::string_view operation, std::source_location where = std::source_location::current()) {
    if (hr == S_OK)
        return;
    auto message = std::format("{} (HRESULT 0x{:08X}, line {})", operation, static_cast<uint32_t>(hr), where.line());
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32) {
        auto code = HRESULT_CODE(hr);
        throw std::system_error(static_cast<int>(code), std::system_category(), std::move(message));
    }
    if (hr == E_OUTOFMEMORY)
        throw std::runtime_error(message + ": insufficient memory");
    if (hr == E_ABORT)
        throw std::runtime_error(message + ": cancelled");
    throw std::runtime_error(message);
}
HRESULT last_error() noexcept {
    return HRESULT_FROM_WIN32(GetLastError());
}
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
HRESULT seek(HANDLE h, Int64 offset, UInt32 origin, UInt64* pos) noexcept {
    if (origin > FILE_END)
        return E_INVALIDARG;
    LARGE_INTEGER d{}, p{};
    d.QuadPart = offset;
    if (!SetFilePointerEx(h, d, &p, origin))
        return last_error();
    if (pos)
        *pos = static_cast<UInt64>(p.QuadPart);
    return S_OK;
}
enum class AccessPattern { normal, sequential };
class In final : public Ref<In, IInStream, &IID_IInStream> {
    Handle file_;
    Progress* progress_;

public:
    explicit In(const fs::path& p, Progress* progress = nullptr, AccessPattern access = AccessPattern::normal)
        : file_(CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
                                (access == AccessPattern::sequential ? FILE_FLAG_SEQUENTIAL_SCAN : 0),
                            nullptr)),
          progress_(progress) {
        if (file_.h == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Cannot open input");
        BY_HANDLE_FILE_INFORMATION i{};
        if (!GetFileInformationByHandle(file_.h, &i) ||
            (i.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw std::runtime_error("Input is not a regular file");
    }
    HRESULT STDMETHODCALLTYPE Read(void* data, UInt32 size, UInt32* done) noexcept override {
        if (progress_ && progress_->cancel) {
            if (done)
                *done = 0;
            return E_ABORT;
        }
        DWORD n = 0;
        BOOL ok = ReadFile(file_.h, data, size, &n, nullptr);
        auto hr = ok ? S_OK : last_error();
        if (done)
            *done = n;
        if (progress_)
            progress_->read_bytes.fetch_add(n, std::memory_order_relaxed);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Seek(Int64 offset, UInt32 origin, UInt64* pos) noexcept override {
        if (progress_ && progress_->cancel)
            return E_ABORT;
        return seek(file_.h, offset, origin, pos);
    }
};
class Out final : public Ref<Out, IOutStream, &IID_IOutStream> {
    Handle file_;
    Progress& progress_;
    std::wstring directory_;
    ULONGLONG last_space_query_{};
    void sample_space(bool force = false) noexcept {
        auto now = GetTickCount64();
        if (!force && now - last_space_query_ < 1000)
            return;
        last_space_query_ = now;
        ULARGE_INTEGER free{};
        progress_.free_space =
            GetDiskFreeSpaceExW(directory_.c_str(), &free, nullptr, nullptr) ? free.QuadPart : Progress::unknown_space;
    }

public:
    Out(const fs::path& p, Progress& progress, AccessPattern access = AccessPattern::normal)
        : file_(CreateFileW(
              p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
              FILE_ATTRIBUTE_NORMAL | (access == AccessPattern::sequential ? FILE_FLAG_SEQUENTIAL_SCAN : 0), nullptr)),
          progress_(progress), directory_(p.parent_path().wstring()) {
        if (file_.h == INVALID_HANDLE_VALUE)
            check(last_error(), "Create output");
        sample_space(true);
    }
    HRESULT STDMETHODCALLTYPE Write(const void* data, UInt32 size, UInt32* done) noexcept override {
        if (progress_.cancel) {
            if (done)
                *done = 0;
            return E_ABORT;
        }
        DWORD n = 0;
        BOOL ok = WriteFile(file_.h, data, size, &n, nullptr);
        auto hr = ok ? S_OK : last_error();
        if (done)
            *done = n;
        progress_.written_bytes.fetch_add(n, std::memory_order_relaxed);
        sample_space();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Seek(Int64 offset, UInt32 origin, UInt64* pos) noexcept override {
        if (progress_.cancel)
            return E_ABORT;
        return seek(file_.h, offset, origin, pos);
    }
    HRESULT STDMETHODCALLTYPE SetSize(UInt64 size) noexcept override {
        if (progress_.cancel)
            return E_ABORT;
        if (!std::in_range<Int64>(size))
            return E_INVALIDARG;
        UInt64 old{};
        auto hr = seek(file_.h, 0, FILE_CURRENT, &old);
        if (FAILED(hr))
            return hr;
        hr = seek(file_.h, static_cast<Int64>(size), FILE_BEGIN, nullptr);
        if (FAILED(hr))
            return hr;
        if (!SetEndOfFile(file_.h))
            return last_error();
        sample_space();
        return seek(file_.h, static_cast<Int64>(old), FILE_BEGIN, nullptr);
    }
};
struct Library {
    HMODULE module{};
    using CreateFn = HRESULT(WINAPI*)(const GUID*, const GUID*, void**);
    using CountFn = HRESULT(WINAPI*)(UInt32*);
    using PropertyFn = HRESULT(WINAPI*)(UInt32, PROPID, PROPVARIANT*);
    CreateFn create{};
    CountFn count{};
    PropertyFn property{};
    Library() {
        std::wstring path(32768, L'\0');
        DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!n || n >= path.size())
            throw std::runtime_error("Cannot locate executable");
        path.resize(n);
        auto dll = fs::path(path).parent_path() / L"7z.dll";
        module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            throw std::runtime_error("Place the matching official 7z.dll beside the executable");
        create = reinterpret_cast<CreateFn>(GetProcAddress(module, "CreateObject"));
        count = reinterpret_cast<CountFn>(GetProcAddress(module, "GetNumberOfFormats"));
        property = reinterpret_cast<PropertyFn>(GetProcAddress(module, "GetHandlerProperty2"));
        if (!create || !count || !property) {
            FreeLibrary(module);
            throw std::runtime_error("Invalid 7-Zip engine");
        }
    }
    ~Library() {
        FreeLibrary(module);
    }
    Library(const Library&) = delete;
};
std::wstring string_prop(IInArchive& a, UInt32 i, PROPID id) {
    Variant p;
    check(a.GetProperty(i, id, &p.v), "Get property");
    return p.v.vt == VT_BSTR && p.v.bstrVal ? std::wstring(p.v.bstrVal, SysStringLen(p.v.bstrVal)) : L"";
}
bool bool_prop(IInArchive& a, UInt32 i, PROPID id) {
    Variant p;
    check(a.GetProperty(i, id, &p.v), "Get property");
    return p.v.vt == VT_BOOL && p.v.boolVal != VARIANT_FALSE;
}
bool present(IInArchive& a, UInt32 i, PROPID id) {
    Variant p;
    check(a.GetProperty(i, id, &p.v), "Get property");
    return p.v.vt != VT_EMPTY && p.v.vt != VT_NULL &&
           !(p.v.vt == VT_BSTR && (!p.v.bstrVal || !SysStringLen(p.v.bstrVal))) &&
           !(p.v.vt == VT_BOOL && p.v.boolVal == VARIANT_FALSE);
}
uint64_t size_prop(IInArchive& a, UInt32 i, PROPID id) {
    Variant p;
    check(a.GetProperty(i, id, &p.v), "Get property");
    if (p.v.vt == VT_UI8)
        return p.v.uhVal.QuadPart;
    if (p.v.vt == VT_UI4)
        return p.v.ulVal;
    return 0;
}
std::optional<FILETIME> time_prop(IInArchive& a, UInt32 i, PROPID id) {
    Variant p;
    if (a.GetProperty(i, id, &p.v) == S_OK && p.v.vt == VT_FILETIME)
        return p.v.filetime;
    return std::nullopt;
}
struct Metadata {
    std::optional<FILETIME> created, accessed, modified;
    std::optional<DWORD> attributes;
};
Metadata archive_metadata(IInArchive& a, UInt32 i) {
    Metadata result{time_prop(a, i, kpidCTime), time_prop(a, i, kpidATime), time_prop(a, i, kpidMTime)};
    Variant p;
    if (a.GetProperty(i, kpidAttrib, &p.v) == S_OK && p.v.vt == VT_UI4)
        result.attributes = p.v.ulVal;
    return result;
}
Entry entry(IInArchive& a, UInt32 i, std::wstring_view defaultName = L"content") {
    auto p = string_prop(a, i, kpidPath);
    if (p.empty())
        p = string_prop(a, i, kpidName);
    if (p.empty())
        p = defaultName;
    auto mtime = time_prop(a, i, kpidMTime);
    std::optional<uint64_t> ticks;
    if (mtime)
        ticks = (static_cast<uint64_t>(mtime->dwHighDateTime) << 32) | mtime->dwLowDateTime;
    return {std::move(p),
            size_prop(a, i, kpidSize),
            bool_prop(a, i, kpidIsDir),
            size_prop(a, i, kpidPackSize),
            bool_prop(a, i, kpidEncrypted),
            ticks};
}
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
class OpenCallback final : public Ref<OpenCallback, IArchiveOpenCallback, &IID_IArchiveOpenCallback,
                                      ICryptoGetTextPassword, IArchiveOpenVolumeCallback> {
    Progress& p_;
    PasswordContext& password_;
    fs::path path_;
    std::wstring logical_name_;
    std::optional<UInt64> logical_size_;

public:
    bool opened_volume = false;
    OpenCallback(Progress& p, PasswordContext& password, const fs::path& path, std::wstring logicalName = {},
                 std::optional<UInt64> logicalSize = {})
        : p_(p), password_(password), path_(fs::absolute(path)), logical_name_(std::move(logicalName)),
          logical_size_(logicalSize) {}
    HRESULT STDMETHODCALLTYPE GetProperty(PROPID id, PROPVARIANT* value) noexcept override {
        if (!value)
            return E_POINTER;
        PropVariantInit(value);
        try {
            if (id == kpidName) {
                auto name = logical_name_.empty() ? path_.filename().wstring() : logical_name_;
                value->bstrVal = SysAllocStringLen(name.data(), static_cast<UINT>(name.size()));
                if (!value->bstrVal)
                    return E_OUTOFMEMORY;
                value->vt = VT_BSTR;
            } else if (id == kpidSize) {
                value->uhVal.QuadPart = logical_size_ ? *logical_size_ : fs::file_size(path_);
                value->vt = VT_UI8;
            } else if (id == kpidIsDir) {
                value->boolVal = VARIANT_FALSE;
                value->vt = VT_BOOL;
            } else if (id == kpidAttrib) {
                auto attr = GetFileAttributesW(path_.c_str());
                if (attr != INVALID_FILE_ATTRIBUTES) {
                    value->ulVal = attr;
                    value->vt = VT_UI4;
                }
            }
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE GetStream(const wchar_t* name, IInStream** stream) noexcept override {
        if (!stream)
            return E_POINTER;
        *stream = nullptr;
        if (p_.cancel)
            return E_ABORT;
        // A joined numbered stream is already complete; do not follow a second volume chain.
        if (logical_size_)
            return S_FALSE;
        if (!name || !*name)
            return E_INVALIDARG;
        try {
            auto relative = safe_relative(name);
            // Upstream may request additional volumes, never arbitrary paths or network targets.
            if (relative.has_parent_path())
                return E_ACCESSDENIED;
            auto volume = path_.parent_path() / relative;
            auto attr = GetFileAttributesW(volume.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) {
                auto error = GetLastError();
                return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? S_FALSE
                                                                                      : HRESULT_FROM_WIN32(error);
            }
            if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
                return E_ACCESSDENIED;
            *stream = new In(volume, &p_);
            opened_volume = true;
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* out) noexcept override {
        return password_.get(out);
    }
    HRESULT STDMETHODCALLTYPE SetTotal(const UInt64*, const UInt64*) noexcept override {
        return p_.cancel ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64*, const UInt64*) noexcept override {
        return p_.cancel ? E_ABORT : S_OK;
    }
};
constexpr GUID sevenZipId = {0x23170F69, 0x40C1, 0x278A, {0x10, 0, 0, 1, 0x10, 0x07, 0, 0}};
constexpr GUID zipId = {0x23170F69, 0x40C1, 0x278A, {0x10, 0, 0, 1, 0x10, 0x01, 0, 0}};
struct Handler {
    GUID id{};
    FormatInfo info;
    UInt32 flags{};
    UInt32 signature_offset{};
    std::vector<std::vector<unsigned char>> signatures;
    std::vector<std::wstring> additional_extensions;
};
bool same_name(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size())
        return false;
    if (a.empty())
        return true;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}
std::wstring handler_string(Library& lib, UInt32 i, PROPID prop) {
    Variant value;
    if (lib.property(i, prop, &value.v) != S_OK || value.v.vt != VT_BSTR || !value.v.bstrVal)
        return {};
    return {value.v.bstrVal, SysStringLen(value.v.bstrVal)};
}
std::vector<std::wstring> words(std::wstring value) {
    std::wistringstream stream(std::move(value));
    std::vector<std::wstring> result;
    for (std::wstring word; stream >> word;)
        result.push_back(std::move(word));
    return result;
}
std::vector<unsigned char> handler_bytes(Library& lib, UInt32 index, PROPID prop) {
    Variant value;
    if (lib.property(index, prop, &value.v) != S_OK || value.v.vt != VT_BSTR || !value.v.bstrVal)
        return {};
    // Signature metadata is a binary BSTR, not UTF-16 text.
    const auto* first = reinterpret_cast<const unsigned char*>(value.v.bstrVal);
    return {first, first + SysStringByteLen(value.v.bstrVal)};
}
std::vector<std::vector<unsigned char>> handler_signatures(Library& lib, UInt32 index) {
    auto single = handler_bytes(lib, index, NArchive::NHandlerPropID::kSignature);
    if (!single.empty())
        return {std::move(single)};
    auto multiple = handler_bytes(lib, index, NArchive::NHandlerPropID::kMultiSignature);
    std::vector<std::vector<unsigned char>> result;
    // Same length-prefixed representation used by upstream ParseSignatures.
    size_t pos = 0;
    while (pos < multiple.size()) {
        size_t length = multiple[pos++];
        if (length > multiple.size() - pos)
            return {};
        if (length)
            result.emplace_back(multiple.begin() + pos, multiple.begin() + pos + length);
        pos += length;
    }
    return result;
}
std::vector<Handler> handlers(Library& lib, bool probe) {
    UInt32 count{};
    check(lib.count(&count), "Enumerate formats");
    std::vector<Handler> result;
    result.reserve(count);
    for (UInt32 i = 0; i < count; ++i) {
        Variant id;
        if (lib.property(i, NArchive::NHandlerPropID::kClassID, &id.v) != S_OK || id.v.vt != VT_BSTR || !id.v.bstrVal ||
            SysStringByteLen(id.v.bstrVal) != sizeof(GUID))
            continue;
        std::array<std::byte, sizeof(GUID)> bytes{};
        std::memcpy(bytes.data(), id.v.bstrVal, bytes.size());
        Handler handler;
        handler.id = std::bit_cast<GUID>(bytes);
        handler.info.name = handler_string(lib, i, NArchive::NHandlerPropID::kName);
        if (handler.info.name.empty())
            continue;
        handler.info.extensions = words(handler_string(lib, i, NArchive::NHandlerPropID::kExtension));
        handler.additional_extensions = words(handler_string(lib, i, NArchive::NHandlerPropID::kAddExtension));
        Variant flags;
        if (lib.property(i, NArchive::NHandlerPropID::kFlags, &flags.v) == S_OK && flags.v.vt == VT_UI4)
            handler.flags = flags.v.ulVal;
        Variant offset;
        if (lib.property(i, NArchive::NHandlerPropID::kSignatureOffset, &offset.v) == S_OK && offset.v.vt == VT_UI4)
            handler.signature_offset = offset.v.ulVal;
        handler.signatures = handler_signatures(lib, i);
        Variant update;
        handler.info.writable = lib.property(i, NArchive::NHandlerPropID::kUpdate, &update.v) == S_OK &&
                                update.v.vt == VT_BOOL && update.v.boolVal != VARIANT_FALSE;
        handler.info.password = handler.id == sevenZipId || handler.id == zipId;
        handler.info.header_encryption = handler.id == sevenZipId;
        handler.info.method_options = handler.id == sevenZipId || handler.id == zipId;
        handler.info.solid_options = handler.id == sevenZipId;
        if (probe) {
            ComPtr<IInArchive> reader;
            handler.info.readable =
                lib.create(&handler.id, &IID_IInArchive, reinterpret_cast<void**>(reader.GetAddressOf())) == S_OK &&
                reader;
            if (handler.info.writable) {
                ComPtr<IOutArchive> writer;
                handler.info.writable = lib.create(&handler.id, &IID_IOutArchive,
                                                   reinterpret_cast<void**>(writer.GetAddressOf())) == S_OK &&
                                        writer;
                if (writer) {
                    ComPtr<ISetProperties> properties;
                    if (writer->QueryInterface(IID_ISetProperties,
                                               reinterpret_cast<void**>(properties.GetAddressOf())) == S_OK &&
                        properties) {
                        const wchar_t* name = L"x";
                        PROPVARIANT level{};
                        level.vt = VT_UI4;
                        level.ulVal = 5;
                        handler.info.compression_level = properties->SetProperties(&name, &level, 1) == S_OK;
                        name = L"mt";
                        level.ulVal = 2;
                        handler.info.thread_options = properties->SetProperties(&name, &level, 1) == S_OK;
                        name = L"memuse";
                        level.vt = VT_UI8;
                        level.uhVal.QuadPart = 512ull << 20;
                        handler.info.memory_options = properties->SetProperties(&name, &level, 1) == S_OK;
                    }
                }
            }
        }
        result.push_back(std::move(handler));
    }
    return result;
}
bool matches_extension(const Handler& handler, const fs::path& path) {
    auto extension = path.extension().wstring();
    if (extension.starts_with(L'.'))
        extension.erase(0, 1);
    return std::ranges::any_of(handler.info.extensions,
                               [&](const auto& candidate) { return same_name(candidate, extension); });
}
size_t signature_match(IInStream& stream, const Handler& handler, UInt64 fileSize) {
    if (handler.signatures.empty() || handler.signature_offset >= fileSize)
        return 0;
    size_t length = 0;
    for (const auto& signature : handler.signatures)
        length = std::max(length, signature.size());
    length = static_cast<size_t>(std::min<UInt64>(length, fileSize - handler.signature_offset));
    if (!length)
        return 0;
    std::vector<unsigned char> bytes(length);
    check(stream.Seek(handler.signature_offset, FILE_BEGIN, nullptr), "Seek to format signature");
    size_t read = 0;
    while (read < bytes.size()) {
        UInt32 count{};
        check(stream.Read(bytes.data() + read, static_cast<UInt32>(bytes.size() - read), &count),
              "Read format signature");
        if (!count)
            break;
        read += count;
    }
    size_t matched = 0;
    for (const auto& signature : handler.signatures)
        if (signature.size() <= read && std::ranges::equal(signature, std::span(bytes).first(signature.size())))
            matched = std::max(matched, signature.size());
    return matched;
}
std::wstring fallback_name(const Handler& handler, const fs::path& path) {
    const auto name = path.filename().wstring();
    if (!(handler.flags & NArcInfoFlags::kKeepName))
        return L"content";
    auto extension = path.extension().wstring();
    if (extension.starts_with(L'.'))
        extension.erase(0, 1);
    for (size_t i = 0; i < handler.info.extensions.size(); ++i) {
        if (!same_name(handler.info.extensions[i], extension))
            continue;
        auto base = path.stem().wstring();
        if (i < handler.additional_extensions.size()) {
            auto extra = handler.additional_extensions[i];
            if (!extra.empty() && extra != L"*") {
                if (!extra.starts_with(L'.'))
                    base += L'.';
                base += extra;
            }
        }
        if (!base.empty() && base != L"." && base != L"..")
            return base;
    }
    return name.empty() ? L"content" : name + L".out";
}
struct Session {
    Library lib;
    ComPtr<IArchiveOpenCallback> split_callback;
    ComPtr<IInArchive> split_archive;
    ComPtr<IInStream> stream;
    ComPtr<IArchiveOpenCallback> open_callback;
    OpenCallback* volume_callback{};
    ComPtr<IInArchive> arc;
    GUID format{};
    std::wstring default_name = L"content";
    std::wstring format_name;
    Session(const fs::path& path, Progress& progress, PasswordContext& password, std::wstring_view requested = {}) {
        progress.begin(Phase::scanning, ProgressUnit::unknown);
        stream.Attach(new In(path, &progress));
        auto available = handlers(lib, false);
        fs::path logicalPath = path;
        // Numeric volume names are a transport hint, not an archive format
        // decision. Upstream Split validates the sequence and provides IInStream.
        if (path.extension() == L".001" && !same_name(requested, L"Split")) {
            auto handler =
                std::ranges::find_if(available, [](const Handler& h) { return same_name(h.info.name, L"Split"); });
            if (handler != available.end()) {
                ComPtr<IInArchive> outer;
                if (lib.create(&handler->id, &IID_IInArchive, reinterpret_cast<void**>(outer.GetAddressOf())) == S_OK &&
                    outer) {
                    ComPtr<IArchiveOpenCallback> callback;
                    callback.Attach(new OpenCallback(progress, password, path));
                    if (outer->Open(stream.Get(), nullptr, callback.Get()) == S_OK) {
                        ComPtr<IInArchiveGetStream> getter;
                        ComPtr<ISequentialInStream> sequential;
                        ComPtr<IInStream> joined;
                        if (outer->QueryInterface(IID_IInArchiveGetStream,
                                                  reinterpret_cast<void**>(getter.GetAddressOf())) == S_OK &&
                            getter->GetStream(0, sequential.GetAddressOf()) == S_OK && sequential &&
                            sequential->QueryInterface(IID_IInStream,
                                                       reinterpret_cast<void**>(joined.GetAddressOf())) == S_OK &&
                            joined) {
                            logicalPath.replace_extension();
                            split_callback = std::move(callback);
                            split_archive = std::move(outer);
                            stream = std::move(joined);
                        }
                    }
                }
                check(stream->Seek(0, FILE_BEGIN, nullptr), "Rewind volume stream");
            }
        }
        struct Candidate {
            const Handler* handler;
            size_t signature{};
            bool extension{};
            bool front_tried = false;
            bool scan_tried = false;
        };
        std::vector<Candidate> candidates;
        UInt64 fileSize{};
        check(stream->Seek(0, FILE_END, &fileSize), "Read archive stream size");
        check(stream->Seek(0, FILE_BEGIN, nullptr), "Rewind archive stream");
        for (const auto& handler : available) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            if (!requested.empty() && !same_name(handler.info.name, requested))
                continue;
            if (split_archive && same_name(handler.info.name, L"Split"))
                continue;
            const bool extension = matches_extension(handler, logicalPath);
            // Upstream explicitly marks a few formats as extension-only for automatic open.
            if (requested.empty() && (handler.flags & NArcInfoFlags::kByExtOnlyOpen) && !extension)
                continue;
            candidates.push_back(
                {&handler, requested.empty() ? signature_match(*stream.Get(), handler, fileSize) : 0, extension});
        }
        // Longer signatures are stronger evidence; extension is only a tie-breaker.
        std::ranges::stable_sort(candidates, [](const Candidate& a, const Candidate& b) {
            if (a.signature != b.signature)
                return a.signature > b.signature;
            return a.extension > b.extension;
        });
        const UInt64 startOnly = 0;
        auto attempt = [&](Candidate& item, bool scan) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            if (scan ? item.scan_tried : item.front_tried)
                return false;
            if (scan)
                item.scan_tried = true;
            else
                item.front_tried = true;
            const auto& handler = *item.handler;
            ComPtr<IInArchive> candidate;
            if (lib.create(&handler.id, &IID_IInArchive, reinterpret_cast<void**>(candidate.GetAddressOf())) != S_OK ||
                !candidate)
                return false;
            // Each attempt owns its callback and volume state; only the successful
            // one survives the open and remains valid through extraction.
            ComPtr<IArchiveOpenCallback> callback;
            auto* volumes = new OpenCallback(progress, password, path,
                                             split_archive ? logicalPath.filename().wstring() : std::wstring{},
                                             split_archive ? std::optional<UInt64>{fileSize} : std::nullopt);
            callback.Attach(volumes);
            check(stream->Seek(0, FILE_BEGIN, nullptr), "Rewind archive");
            const auto hr = candidate->Open(stream.Get(), scan ? nullptr : &startOnly, callback.Get());
            if (hr == S_OK) {
                format = handler.id;
                format_name = handler.info.name;
                default_name = fallback_name(handler, logicalPath);
                volume_callback = volumes;
                open_callback = std::move(callback);
                arc = std::move(candidate);
                return true;
            }
            candidate->Close();
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            if (password.requested)
                throw std::runtime_error(password.value
                                             ? "Cannot open encrypted archive; check password or archive integrity"
                                             : "Password required or cancelled");
            return false;
        };
        if (!requested.empty()) {
            // Explicit format selection bypasses automatic ranking and permits
            // the handler's own embedded-archive search.
            for (auto& item : candidates)
                if (attempt(item, true))
                    return;
        } else {
            // First validate signatures at their engine-declared offsets.
            // Executable stubs marked kPreArc are deferred for SFX recognition.
            for (auto& item : candidates)
                if (item.signature && !(item.handler->flags & NArcInfoFlags::kPreArc) && attempt(item, false))
                    return;
            // Some formats can validate at the end of the file, e.g. disk images.
            for (auto& item : candidates)
                if ((item.handler->flags & NArcInfoFlags::kBackwardOpen) && attempt(item, false))
                    return;
            // Recognize ordinary signature-less formats with an extension hint
            // by structural validation, not by the filename alone.
            for (auto& item : candidates)
                if (item.extension && item.handler->signatures.empty() &&
                    !(item.handler->flags & NArcInfoFlags::kPreArc) && attempt(item, false))
                    return;
            // Delegate embedded-archive discovery to handlers that advertise it.
            // nullptr means no application-defined search limit.
            for (auto& item : candidates)
                if ((item.handler->flags & NArcInfoFlags::kFindSignature) &&
                    !(item.handler->flags & NArcInfoFlags::kPureStartOpen) && attempt(item, true))
                    return;
            // Do not discard handlers just because a signature is absent or
            // mismatched; some variants need their own structural checks.
            for (auto& item : candidates)
                if (attempt(item, false))
                    return;
            // Preserve upstream search support for other formats, without
            // re-running handlers that are explicitly start-only.
            for (auto& item : candidates)
                if (!(item.handler->flags & NArcInfoFlags::kPureStartOpen) && attempt(item, true))
                    return;
        }
        // Raw split data may not contain any recognized inner archive. Preserve
        // the upstream Split view in automatic mode, rather than hiding it.
        if (split_archive && requested.empty() && !progress.cancel) {
            auto handler =
                std::ranges::find_if(available, [](const Handler& h) { return same_name(h.info.name, L"Split"); });
            format = handler->id;
            format_name = handler->info.name;
            default_name = logicalPath.filename().wstring();
            arc = split_archive;
            open_callback = split_callback;
            return;
        }
        throw std::runtime_error(progress.cancel ? "Cancelled" : "Unsupported or damaged archive");
    }
    ~Session() {
        if (arc)
            arc->Close();
        arc.Reset();
        stream.Reset();
        if (split_archive)
            split_archive->Close();
    }
};
HRESULT progress_total(Progress& p, UInt64 n) noexcept {
    p.total = n;
    return p.cancel ? E_ABORT : S_OK;
}
HRESULT progress_done(Progress& p, const UInt64* n) noexcept {
    if (n)
        p.completed = *n;
    return p.cancel ? E_ABORT : S_OK;
}
void directory(const fs::path& p) {
    if (!CreateDirectoryW(p.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        throw std::runtime_error("Cannot create directory");
    DWORD attr = GetFileAttributesW(p.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Unsafe extraction directory");
}
// Check every existing ancestor. This is not a race-proof handle-relative sandbox.
void directory_tree(const fs::path& path) {
    auto full = fs::absolute(path).lexically_normal();
    auto p = full.root_path();
    for (const auto& part : full.relative_path()) {
        p /= part;
        directory(p);
    }
}
DWORD attributes(const fs::path& p) {
    auto attr = GetFileAttributesW(p.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            throw std::runtime_error("Cannot inspect output path");
    } else if (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) {
        throw std::runtime_error("Unsafe output path");
    }
    return attr;
}
fs::path temporary_sibling(const fs::path& path) {
    GUID id{};
    check(CoCreateGuid(&id), "Create temporary name");
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, 40))
        throw std::runtime_error("Cannot name temporary file");
    return path.parent_path() / (std::format(L".chaoszip-{}.tmp", name));
}
// Restore only ordinary attributes, never link/device/reparse/security metadata.
void restore_metadata(const fs::path& path, const Metadata& metadata, bool dir, Progress& progress) noexcept {
    if (metadata.created || metadata.accessed || metadata.modified) {
        Handle file(CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | (dir ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (file.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file.h, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !SetFileTime(file.h, metadata.created ? &*metadata.created : nullptr,
                         metadata.accessed ? &*metadata.accessed : nullptr,
                         metadata.modified ? &*metadata.modified : nullptr))
            ++progress.metadata_warnings;
    }
    if (metadata.attributes) {
        constexpr DWORD ordinary = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE;
        auto attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            ++progress.metadata_warnings;
            return;
        }
        // Preserve other existing filesystem flags; only set ordinary DOS bits.
        DWORD next = (attr & ~(ordinary | FILE_ATTRIBUTE_NORMAL)) | (*metadata.attributes & ordinary);
        // SetFileAttributes cannot set directory/compression/sparse flags.
        constexpr DWORD settable = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE |
                                   FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_ATTRIBUTE_OFFLINE |
                                   FILE_ATTRIBUTE_TEMPORARY;
        next &= settable;
        if (!SetFileAttributesW(path.c_str(), next ? next : FILE_ATTRIBUTE_NORMAL))
            ++progress.metadata_warnings;
    }
}
struct StagedFile {
    fs::path temporary;
    fs::path destination;
    ComPtr<IOutStream> stream;
    StagedFile(const fs::path& dest, Progress& progress, AccessPattern access = AccessPattern::normal)
        : temporary(temporary_sibling(dest)), destination(dest) {
        stream.Attach(new Out(temporary, progress, access));
    }
    ~StagedFile() {
        stream.Reset();
        if (!temporary.empty())
            DeleteFileW(temporary.c_str());
    }
    bool commit(Conflict conflict) {
        stream.Reset();
        auto attr = attributes(destination);
        if (attr != INVALID_FILE_ATTRIBUTES) {
            if (attr & FILE_ATTRIBUTE_DIRECTORY)
                throw std::runtime_error("Output conflicts with a directory");
            if (conflict == Conflict::skip)
                return false;
            if (conflict == Conflict::fail)
                throw std::runtime_error("Output already exists");
        }
        if (conflict == Conflict::rename && attr != INVALID_FILE_ATTRIBUTES) {
            auto original = destination;
            uint64_t suffix = 1;
            for (;;) {
                destination = original.parent_path() / (std::format(L"{} ({}){}", original.stem().wstring(), suffix++,
                                                                    original.extension().wstring()));
                if (MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
                    temporary.clear();
                    return true;
                }
                auto error = GetLastError();
                if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
                    throw std::runtime_error("Cannot publish renamed output");
            }
        }
        DWORD flags = MOVEFILE_WRITE_THROUGH;
        if (conflict == Conflict::replace)
            flags |= MOVEFILE_REPLACE_EXISTING;
        if (!MoveFileExW(temporary.c_str(), destination.c_str(), flags)) {
            auto err = GetLastError();
            if (conflict == Conflict::skip && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS))
                return false;
            throw std::runtime_error("Cannot publish output file");
        }
        temporary.clear();
        return true;
    }
};
class Extract final
    : public Ref<Extract, IArchiveExtractCallback, &IID_IArchiveExtractCallback, ICryptoGetTextPassword> {
    IInArchive& arc_;
    fs::path root_;
    Progress& p_;
    bool testing_;
    Conflict conflict_;
    PasswordContext& password_;
    std::wstring defaultName_;
    std::unique_ptr<StagedFile> active_;
    bool restore_;
    Metadata active_metadata_;
    std::set<fs::path> created_directories_;
    std::map<fs::path, Metadata> directory_metadata_;

public:
    bool error = false;
    HRESULT output_error = S_OK;
    Extract(IInArchive& a, fs::path root, Progress& p, bool testing, Conflict conflict, PasswordContext& password,
            std::wstring defaultName, bool restore)
        : arc_(a), root_(std::move(root)), p_(p), testing_(testing), conflict_(conflict), password_(password),
          defaultName_(std::move(defaultName)), restore_(restore) {}
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* out) noexcept override {
        return password_.get(out);
    }
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override {
        return progress_total(p_, n);
    }
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override {
        return progress_done(p_, n);
    }
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i, ISequentialOutStream** out, Int32 mode) noexcept override {
        *out = nullptr;
        active_.reset();
        if (p_.cancel)
            return E_ABORT;
        if (testing_ || mode != NArchive::NExtract::NAskMode::kExtract)
            return S_OK;
        try {
            if (present(arc_, i, kpidSymLink) || present(arc_, i, kpidHardLink) || present(arc_, i, kpidNtReparse) ||
                bool_prop(arc_, i, kpidIsAltStream) || bool_prop(arc_, i, kpidIsAnti) ||
                (size_prop(arc_, i, kpidAttrib) & FILE_ATTRIBUTE_REPARSE_POINT))
                return E_ACCESSDENIED;
            auto e = entry(arc_, i, defaultName_);
            if (e.directory)
                while (!e.path.empty() && (e.path.back() == L'/' || e.path.back() == L'\\'))
                    e.path.pop_back();
            auto rel = safe_relative(e.path);
            auto parent = root_;
            for (const auto& component : rel.parent_path()) {
                parent /= component;
                bool absent = attributes(parent) == INVALID_FILE_ATTRIBUTES;
                directory(parent);
                if (absent)
                    created_directories_.insert(parent);
            }
            auto dest = root_ / rel;
            if (e.directory) {
                bool absent = attributes(dest) == INVALID_FILE_ATTRIBUTES;
                directory(dest);
                if (absent)
                    created_directories_.insert(dest);
                if (restore_ && created_directories_.contains(dest))
                    directory_metadata_.insert_or_assign(dest, archive_metadata(arc_, i));
                return S_OK;
            }
            auto attr = attributes(dest);
            if (attr != INVALID_FILE_ATTRIBUTES) {
                if (attr & FILE_ATTRIBUTE_DIRECTORY)
                    return E_ACCESSDENIED;
                if (conflict_ == Conflict::skip)
                    return S_OK;
                if (conflict_ == Conflict::fail)
                    return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            }
            if (restore_)
                active_metadata_ = archive_metadata(arc_, i);
            active_ = std::make_unique<StagedFile>(dest, p_, AccessPattern::sequential);
            *out = active_->stream.Get();
            (*out)->AddRef();
            return S_OK;
        } catch (const std::system_error& e) {
            output_error = HRESULT_FROM_WIN32(e.code().value());
            return output_error;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE PrepareOperation(Int32) noexcept override {
        return p_.cancel ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override {
        if (p_.cancel) {
            active_.reset();
            return E_ABORT;
        }
        if (result != NArchive::NExtract::NOperationResult::kOK) {
            active_.reset();
            error = true;
            return E_FAIL;
        }
        try {
            if (active_) {
                if (active_->commit(conflict_) && restore_)
                    restore_metadata(active_->destination, active_metadata_, false, p_);
                active_.reset();
            }
            return S_OK;
        } catch (...) {
            active_.reset();
            error = true;
            return E_FAIL;
        }
    }
    void finish_metadata() {
        // Descendants precede parents; child creation no longer changes their times.
        for (auto it = directory_metadata_.rbegin(); it != directory_metadata_.rend(); ++it)
            restore_metadata(it->first, it->second, true, p_);
    }
};
constexpr UInt32 newItem = (std::numeric_limits<UInt32>::max)();
struct Input {
    fs::path disk;
    std::wstring name;
    uint64_t size;
    bool directory;
    UInt32 old = newItem;
    bool renamed = false;
    Metadata metadata{};
    bool encrypted = false;
};
struct NameLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
std::wstring normalized_name(std::wstring name) {
    std::ranges::replace(name, L'/', L'\\');
    while (!name.empty() && name.back() == L'\\')
        name.pop_back();
    return name;
}
std::vector<Input> collect_inputs(const fs::path& dest, std::span<const fs::path> paths, Progress& progress,
                                  const fs::path& prefix = {}) {
    std::vector<Input> files;
    std::set<std::wstring, NameLess> names;
    auto add = [&](const fs::path& p, const fs::path& relative) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        auto name = safe_relative(relative.wstring()).wstring();
        auto attr = attributes(p);
        if (attr == INVALID_FILE_ATTRIBUTES)
            throw std::runtime_error("Input no longer exists");
        if (CompareStringOrdinal(fs::absolute(p).lexically_normal().c_str(), -1, dest.c_str(), -1, TRUE) == CSTR_EQUAL)
            throw std::runtime_error("Cannot include the output archive in itself");
        if (!names.insert(name).second)
            throw std::runtime_error("Duplicate archive path");
        if (files.size() == newItem)
            throw std::runtime_error("7-Zip item index capacity exceeded");
        bool dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &data))
            check(last_error(), "Read input attributes");
        files.push_back(
            {p, std::move(name), dir ? 0 : fs::file_size(p), dir, newItem, false,
             Metadata{data.ftCreationTime, data.ftLastAccessTime, data.ftLastWriteTime, data.dwFileAttributes}});
        progress.completed = files.size();
        return dir;
    };
    for (const auto& selected : paths) {
        auto p = fs::absolute(selected).lexically_normal();
        auto root = p.filename();
        if (root.empty())
            root = p.parent_path().filename();
        if (root.empty())
            throw std::runtime_error("Select a named folder rather than a volume root");
        root = prefix / root;
        if (add(p, root)) {
            for (const auto& item : fs::recursive_directory_iterator(p))
                add(item.path(), root / item.path().lexically_relative(p));
        }
    }
    return files;
}
void verify_editable(Session& s, const fs::path& path) {
    if (s.format != sevenZipId && s.format != zipId)
        throw std::runtime_error("Editing this archive format is not implemented");
    if (s.split_archive || (s.volume_callback && s.volume_callback->opened_volume))
        throw std::runtime_error("Multi-volume archive updates are not implemented");
    // Rewriting an embedded archive or an archive with appended data would discard its host.
    std::array<unsigned char, 6> magic{};
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(magic.data()), static_cast<std::streamsize>(magic.size()));
    constexpr std::array<unsigned char, 6> sig7{0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c};
    const bool plain = s.format == sevenZipId
                           ? magic == sig7
                           : magic[0] == 0x50 && magic[1] == 0x4b &&
                                 ((magic[2] == 3 && magic[3] == 4) || (magic[2] == 5 && magic[3] == 6));
    if (!plain)
        throw std::runtime_error("Editing embedded or split archives is not implemented");
    Variant size;
    check(s.arc->GetArchiveProperty(kpidPhySize, &size.v), "Read physical archive size");
    const auto actual = fs::file_size(path);
    if ((size.v.vt != VT_UI8 && size.v.vt != VT_UI4) || (size.v.vt == VT_UI8 && size.v.uhVal.QuadPart != actual) ||
        (size.v.vt == VT_UI4 && size.v.ulVal != actual))
        throw std::runtime_error("Editing archives with external or trailing data is not implemented");
}
class Update final : public Ref<Update, IArchiveUpdateCallback, &IID_IArchiveUpdateCallback, ICryptoGetTextPassword2,
                                ICryptoGetTextPassword> {
    std::span<const Input> files_;
    Progress& p_;
    const CreateOptions& options_;
    IInArchive* source_;
    PasswordContext* password_;

public:
    Update(std::span<const Input> f, Progress& p, const CreateOptions& options, IInArchive* source = nullptr,
           PasswordContext* password = nullptr)
        : files_(f), p_(p), options_(options), source_(source), password_(password) {}
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* out) noexcept override {
        if (password_)
            return password_->get(out);
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return E_ABORT;
    }
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword2(Int32* defined, BSTR* out) noexcept override {
        if (!defined || !out)
            return E_POINTER;
        *defined = password_ != nullptr || options_.password.has_value();
        *out = nullptr;
        if (p_.cancel)
            return E_ABORT;
        if (password_)
            return password_->get(out);
        if (!options_.password)
            return S_OK;
        if (!std::in_range<UINT>(options_.password->size()))
            return E_INVALIDARG;
        *out = SysAllocStringLen(options_.password->data(), static_cast<UINT>(options_.password->size()));
        return *out ? S_OK : E_OUTOFMEMORY;
    }

private:
    // The ABI-facing methods check the index before calling this accessor.
    [[nodiscard]] const Input& item(UInt32 i) const noexcept {
#if defined(__cpp_lib_span) && __cpp_lib_span >= 202311L
        return files_.at(i); // C++26 checked access when available.
#else
        return files_[i];
#endif
    }

public:
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override {
        return progress_total(p_, n);
    }
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override {
        return progress_done(p_, n);
    }
    HRESULT STDMETHODCALLTYPE GetUpdateItemInfo(UInt32 i, Int32* data, Int32* props, UInt32* old) noexcept override {
        if (i >= files_.size())
            return E_INVALIDARG;
        const auto source = item(i).old;
        if (data)
            *data = source == newItem;
        if (props)
            *props = source == newItem || item(i).renamed;
        if (old)
            *old = source;
        return p_.cancel ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperty(UInt32 i, PROPID id, PROPVARIANT* value) noexcept override {
        if (i >= files_.size())
            return E_INVALIDARG;
        PropVariantInit(value);
        const auto& f = item(i);
        if (f.old != newItem) {
            if (!f.renamed)
                return S_OK;
            // Preserve upstream properties for a metadata-only rename.
            if (id != kpidPath && id != kpidIsDir && id != kpidSize)
                return source_ ? source_->GetProperty(f.old, id, value) : E_UNEXPECTED;
        }
        switch (id) {
        case kpidPath:
            if (!std::in_range<UINT>(f.name.size()))
                return E_INVALIDARG;
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocStringLen(f.name.data(), static_cast<UINT>(f.name.size()));
            if (!value->bstrVal)
                return E_OUTOFMEMORY;
            break;
        case kpidIsDir:
            value->vt = VT_BOOL;
            value->boolVal = f.directory ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case kpidSize:
            value->vt = VT_UI8;
            value->uhVal.QuadPart = f.size;
            break;
        case kpidAttrib:
            if (f.metadata.attributes) {
                value->vt = VT_UI4;
                value->ulVal = *f.metadata.attributes;
            }
            break;
        case kpidCTime:
            if (f.metadata.created) {
                value->vt = VT_FILETIME;
                value->filetime = *f.metadata.created;
            }
            break;
        case kpidATime:
            if (f.metadata.accessed) {
                value->vt = VT_FILETIME;
                value->filetime = *f.metadata.accessed;
            }
            break;
        case kpidMTime:
            if (f.metadata.modified) {
                value->vt = VT_FILETIME;
                value->filetime = *f.metadata.modified;
            }
            break;
        default:
            break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i, ISequentialInStream** out) noexcept override {
        *out = nullptr;
        if (p_.cancel)
            return E_ABORT;
        if (i >= files_.size())
            return E_INVALIDARG;
        if (item(i).old != newItem)
            return E_UNEXPECTED;
        if (item(i).directory)
            return S_OK;
        try {
            *out = new In(item(i).disk, &p_, AccessPattern::sequential);
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override {
        return result == 0 ? S_OK : E_FAIL;
    }
};
void run_extract(const fs::path& path, const fs::path& root, Progress& p, bool testing, Conflict conflict,
                 const ReadOptions& options) {
    PasswordContext password(options.password, p);
    Session s(path, p, password, options.format);
    std::vector<UInt32> indices;
    if (!options.indices.empty())
        indices.assign(options.indices.begin(), options.indices.end());
    if (!indices.empty()) {
        std::ranges::sort(indices);
        auto duplicates = std::ranges::unique(indices);
        indices.erase(duplicates.begin(), duplicates.end());
        UInt32 count{};
        check(s.arc->GetNumberOfItems(&count), "Count items");
        if (indices.back() >= count)
            throw std::runtime_error("Selected archive entry no longer exists");
    }
    if (!testing)
        directory_tree(root);
    p.begin(Phase::coding, ProgressUnit::bytes);
    auto* callback = new Extract(*s.arc.Get(), testing ? root : fs::absolute(root).lexically_normal(), p, testing,
                                 conflict, password, s.default_name, options.restore_metadata);
    ComPtr<IArchiveExtractCallback> cb;
    cb.Attach(callback);
    auto hr = s.arc->Extract(indices.empty() ? nullptr : indices.data(),
                             indices.empty() ? static_cast<UInt32>(-1) : static_cast<UInt32>(indices.size()),
                             testing ? 1 : 0, cb.Get());
    if (callback->output_error != S_OK)
        check(callback->output_error, "Create extracted file");
    check(hr, testing ? "Test failed" : "Extraction failed; partial output may remain");
    if (callback->error)
        throw std::runtime_error("Archive item failed");
    if (!testing && !p.cancel)
        callback->finish_metadata();
}
}
std::vector<FormatInfo> formats() {
    Library lib;
    auto available = handlers(lib, true);
    std::vector<FormatInfo> result;
    result.reserve(available.size());
    for (auto& handler : available)
        result.push_back(std::move(handler.info));
    std::ranges::sort(result, [](const FormatInfo& a, const FormatInfo& b) { return a.name < b.name; });
    return result;
}
ArchiveListing inspect(const fs::path& p, Progress& progress, const ReadOptions& options) {
    PasswordContext password(options.password, progress);
    Session s(p, progress, password, options.format);
    UInt32 n{};
    check(s.arc->GetNumberOfItems(&n), "Count items");
    std::vector<Entry> result;
    progress.begin(Phase::listing, ProgressUnit::items, n);
    result.reserve(n);
    for (UInt32 i = 0; i < n; ++i) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        result.push_back(entry(*s.arc.Get(), i, s.default_name));
        progress.completed = i + 1;
    }
    return {std::move(s.format_name), std::move(result)};
}
std::vector<Entry> list(const fs::path& p, Progress& progress, const ReadOptions& options) {
    return inspect(p, progress, options).entries;
}
void extract(const fs::path& a, const fs::path& root, Progress& p, Conflict conflict, const ReadOptions& options) {
    run_extract(a, root, p, false, conflict, options);
}
void test(const fs::path& a, Progress& p, const ReadOptions& options) {
    run_extract(a, {}, p, true, Conflict::fail, options);
}
namespace {
fs::path volume_path(const fs::path& base, uint64_t number) {
    return base.parent_path() / std::format(L"{}.{:03}", base.filename().wstring(), number);
}
void check_volume_destination(const fs::path& base) {
    const auto prefix = base.filename().wstring() + L".";
    for (const auto& item : fs::directory_iterator(base.parent_path())) {
        auto name = item.path().filename().wstring();
        if (name.size() < prefix.size() + 3 || !same_name(std::wstring_view(name).substr(0, prefix.size()), prefix))
            continue;
        auto suffix = std::wstring_view(name).substr(prefix.size());
        if (std::ranges::all_of(suffix, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
            throw std::runtime_error("A numbered volume set already exists; choose an unused archive name");
    }
}
fs::path publish_volumes(StagedFile& archive, const fs::path& base, uint64_t limit, Progress& progress) {
    archive.stream.Reset();
    const auto size = fs::file_size(archive.temporary);
    if (!size)
        throw std::runtime_error("Engine produced an empty archive stream");
    if (!limit)
        throw std::invalid_argument("Volume size must be positive");
    progress.begin(Phase::publishing, ProgressUnit::bytes, size);
    ComPtr<IInStream> input;
    input.Attach(new In(archive.temporary, &progress, AccessPattern::sequential));
    std::vector<std::unique_ptr<StagedFile>> parts;
    std::vector<unsigned char> buffer(1u << 20);
    uint64_t remaining = size, number = 1;
    while (remaining) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        auto part = std::make_unique<StagedFile>(volume_path(base, number++), progress, AccessPattern::sequential);
        uint64_t left = std::min(remaining, limit);
        while (left) {
            auto request = static_cast<UInt32>(std::min<uint64_t>(left, buffer.size()));
            UInt32 read{};
            check(input->Read(buffer.data(), request, &read), "Read staged archive");
            if (!read)
                throw std::runtime_error("Unexpected end of staged archive");
            UInt32 offset = 0;
            while (offset < read) {
                UInt32 written{};
                check(part->stream->Write(buffer.data() + offset, read - offset, &written), "Write volume");
                if (!written)
                    throw std::runtime_error("Unable to write archive volume");
                offset += written;
            }
            left -= read;
            remaining -= read;
            progress.completed = size - remaining;
        }
        part->stream.Reset();
        parts.push_back(std::move(part));
    }
    input.Reset();
    // Keep the first part unpublished until all later parts are in place.
    // Windows cannot atomically publish an entire volume set.
    check_volume_destination(base);
    std::vector<fs::path> published;
    published.reserve(parts.size());
    try {
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            published.push_back((*it)->destination);
            try {
                (*it)->commit(Conflict::fail);
            } catch (...) {
                published.pop_back();
                throw;
            }
        }
    } catch (...) {
        for (const auto& path : published)
            DeleteFileW(path.c_str());
        throw;
    }
    return parts.front()->destination;
}
}
fs::path create(const fs::path& path, std::span<const fs::path> paths, Progress& progress, Conflict conflict,
                const CreateOptions& options) {
    if (paths.empty())
        throw std::runtime_error("Select files or folders");
    auto dest = fs::absolute(path).lexically_normal();
    auto destAttr = attributes(dest);
    if (destAttr != INVALID_FILE_ATTRIBUTES) {
        if (destAttr & FILE_ATTRIBUTE_DIRECTORY)
            throw std::runtime_error("Archive output is a directory");
        if (options.volume_bytes)
            throw std::runtime_error("Choose an unused base name for a numbered archive");
        if (conflict == Conflict::skip)
            return dest;
        if (conflict == Conflict::fail)
            throw std::runtime_error("Archive already exists");
    }
    if (options.volume_bytes) {
        if (!*options.volume_bytes)
            throw std::invalid_argument("Volume size must be positive");
        check_volume_destination(dest);
    }
    progress.begin(Phase::collecting, ProgressUnit::items);
    auto files = collect_inputs(dest, paths, progress);
    if (options.level && *options.level > 9)
        throw std::invalid_argument("7-Zip compression level must be 0–9");
    Library lib;
    auto available = handlers(lib, false);
    auto selected =
        std::ranges::find_if(available, [&](const Handler& item) { return same_name(item.info.name, options.format); });
    if (selected == available.end() || !selected->info.writable)
        throw std::runtime_error("The loaded 7-Zip engine does not provide a writer for this format");
    if (options.password && !selected->info.password)
        throw std::invalid_argument("Password creation options are not implemented for this format");
    if (options.encrypt_headers && (!selected->info.header_encryption || !options.password))
        throw std::invalid_argument("Header encryption requires a supported format and password");
    ComPtr<IOutArchive> arc;
    check(lib.create(&selected->id, &IID_IOutArchive, reinterpret_cast<void**>(arc.GetAddressOf())),
          "Create archive writer");
    if (!arc)
        throw std::runtime_error("Engine returned no writer");
    std::array<const wchar_t*, 6> propertyNames{};
    std::array<PROPVARIANT, 6> values{};
    UInt32 count = 0;
    if (options.level) {
        propertyNames[count] = L"x";
        values[count].vt = VT_UI4;
        values[count++].ulVal = *options.level;
    }
    Variant encryption;
    if (options.encrypt_headers) {
        propertyNames[count] = L"he";
        values[count].vt = VT_BOOL;
        values[count++].boolVal = VARIANT_TRUE;
    } else if (selected->id == zipId && options.password) {
        propertyNames[count] = L"em";
        encryption.v.vt = VT_BSTR;
        encryption.v.bstrVal = SysAllocString(L"AES256");
        if (!encryption.v.bstrVal)
            throw std::bad_alloc();
        values[count++] = encryption.v;
    }
    if (options.resources.threads) {
        propertyNames[count] = L"mt";
        values[count].vt = VT_UI4;
        values[count++].ulVal = *options.resources.threads;
    }
    auto memory = options.resources.memory_bytes;
    if (!memory && options.resources.adaptive_memory) {
        auto resources = system_resources();
        if (resources.available_memory)
            memory = resources.available_memory;
    }
    if (memory) {
        propertyNames[count] = L"memuse";
        values[count].vt = VT_UI8;
        values[count++].uhVal.QuadPart = *memory;
    }
    Variant method;
    if (!options.method.empty()) {
        if (!selected->info.method_options)
            throw std::invalid_argument("Method syntax is not implemented for this handler");
        if (!std::in_range<UINT>(options.method.size()))
            throw std::invalid_argument("Method string exceeds ABI capacity");
        method.v.vt = VT_BSTR;
        method.v.bstrVal = SysAllocStringLen(options.method.data(), static_cast<UINT>(options.method.size()));
        if (!method.v.bstrVal)
            throw std::bad_alloc();
        propertyNames[count] = selected->id == sevenZipId ? L"0" : L"m";
        values[count++] = method.v;
    }
    if (options.solid) {
        if (!selected->info.solid_options)
            throw std::invalid_argument("Solid mode is not supported by this handler");
        propertyNames[count] = L"s";
        values[count].vt = VT_BOOL;
        values[count++].boolVal = *options.solid ? VARIANT_TRUE : VARIANT_FALSE;
    }
    if (count) {
        ComPtr<ISetProperties> props;
        check(arc->QueryInterface(IID_ISetProperties, reinterpret_cast<void**>(props.GetAddressOf())),
              "Get compression properties");
        check(props->SetProperties(propertyNames.data(), values.data(), count), "Set compression properties");
    }
    ComPtr<IArchiveUpdateCallback> cb;
    cb.Attach(new Update(files, progress, options));
    StagedFile out(dest, progress);
    progress.begin(Phase::coding, ProgressUnit::bytes);
    check(arc->UpdateItems(out.stream.Get(), static_cast<UInt32>(files.size()), cb.Get()), "Create archive");
    arc.Reset();
    if (progress.cancel)
        throw std::runtime_error("Cancelled");
    if (options.volume_bytes)
        return publish_volumes(out, dest, *options.volume_bytes, progress);
    progress.begin(Phase::publishing);
    out.commit(conflict);
    return out.destination;
}
void edit(const fs::path& path, std::span<const fs::path> additions, Progress& progress, const EditOptions& options) {
    if (additions.empty() && options.remove.empty() && options.rename.empty() && options.folders.empty() &&
        options.replacements.empty())
        return;
    const auto dest = fs::absolute(path).lexically_normal();
    if (attributes(dest) == INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error("Archive no longer exists");
    progress.begin(Phase::collecting, ProgressUnit::items);
    auto incoming = collect_inputs(dest, additions, progress,
                                   options.directory.empty() ? fs::path{} : safe_relative(options.directory));
    for (const auto& folder : options.folders) {
        if (progress.cancel)
            throw std::runtime_error("Cancelled");
        incoming.push_back({{}, safe_relative(folder).wstring(), 0, true});
    }
    const auto originalSize = fs::file_size(dest);
    const auto originalTime = fs::last_write_time(dest);
    StagedFile out(dest, progress);
    PasswordContext password(options.password, progress);
    PasswordPrompt reuse = [&password] { return password.value; };
    bool encryptedArchive = false, encryptedHeaders = false;
    std::wstring detectedFormat;
    std::vector<std::pair<std::wstring, bool>> expectedEncryption;
    struct ReplacementRevision { fs::path disk; uintmax_t size; fs::file_time_type time; };
    std::vector<ReplacementRevision> replacementRevisions;
    {
        Session session(dest, progress, password, options.format);
        verify_editable(session, dest);
        detectedFormat = session.format_name;
        encryptedHeaders = session.format == sevenZipId && password.requested && password.value.has_value();
        encryptedArchive = encryptedHeaders;
        UInt32 count{};
        check(session.arc->GetNumberOfItems(&count), "Count archive items");
        std::set<UInt32> removed;
        if (!options.remove.empty())
            removed.insert(options.remove.begin(), options.remove.end());
        if (!removed.empty() && *removed.rbegin() >= count)
            throw std::runtime_error("Selected item no longer exists");
        for (const auto& replacement : options.replacements) {
            if (replacement.index >= count || !removed.insert(replacement.index).second)
                throw std::runtime_error("Invalid or repeated replacement index");
            auto old = entry(*session.arc.Get(), replacement.index);
            if (old.directory)
                throw std::runtime_error("Cannot replace directory content with a file");
            const auto attr = attributes(replacement.disk);
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
                throw std::runtime_error("Replacement must be one regular file");
            replacementRevisions.push_back({replacement.disk, fs::file_size(replacement.disk),
                                            fs::last_write_time(replacement.disk)});
            auto files = collect_inputs(dest, std::span{&replacement.disk, size_t{1}}, progress);
            if (files.size() != 1 || files.front().directory)
                throw std::runtime_error("Replacement must be one regular file");
            files.front().name = safe_relative(old.path).wstring();
            incoming.push_back(std::move(files.front()));
        }
        std::map<UInt32, std::wstring> renamed;
        for (const auto& item : options.rename) {
            if (item.index >= count || removed.contains(item.index))
                throw std::runtime_error("Invalid rename index");
            if (!renamed.try_emplace(item.index, safe_relative(item.path).wstring()).second)
                throw std::runtime_error("Duplicate rename index");
        }
        std::vector<Input> retained;
        std::map<std::wstring, std::vector<size_t>> existing;
        for (UInt32 i = 0; i < count; ++i) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            auto e = entry(*session.arc.Get(), i);
            encryptedArchive |= e.encrypted;
            if (removed.contains(i))
                continue;
            auto name = normalized_name(e.path);
            bool changed = false;
            if (auto found = renamed.find(i); found != renamed.end()) {
                changed = found->second != name;
                name = found->second;
            }
            existing[name].push_back(retained.size());
            retained.push_back({{}, std::move(name), e.size, e.directory, i, changed, {}, e.encrypted});
        }
        // Check only renamed items against the resulting namespace. Other legacy
        // entries are retained without silently normalizing their original names.
        for (const auto& file : retained) {
            if (!file.renamed)
                continue;
            if (existing.at(file.name).size() != 1)
                throw std::runtime_error("Rename target already exists");
            for (auto parent = fs::path(file.name).parent_path(); !parent.empty(); parent = parent.parent_path()) {
                if (auto found = existing.find(parent.wstring()); found != existing.end())
                    for (auto index : found->second)
                        if (!retained[index].directory)
                            throw std::runtime_error("Rename target has a file as parent");
            }
            if (!file.directory) {
                auto prefix = file.name + L"\\";
                auto child = existing.lower_bound(prefix);
                if (child != existing.end() && child->first.starts_with(prefix))
                    throw std::runtime_error("Rename target conflicts with a directory subtree");
            }
        }
        // An implicit directory may already exist even without an explicit directory entry.
        // Prevent merging a renamed directory into an existing unrelated subtree.
        for (const auto& file : retained) {
            if (!file.renamed || !file.directory)
                continue;
            auto prefix = file.name + L"\\";
            for (auto it = existing.lower_bound(prefix); it != existing.end() && it->first.starts_with(prefix); ++it)
                for (auto index : it->second)
                    if (!retained[index].renamed)
                        throw std::runtime_error("Rename target directory already exists");
        }
        std::set<size_t> replaced;
        std::set<std::wstring, NameLess> incomingNames;
        std::vector<Input> accepted;
        for (auto& file : incoming) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            if (!incomingNames.insert(file.name).second)
                throw std::runtime_error("Duplicate incoming archive path");
            // No new file may shadow a parent directory or a subtree.
            auto ancestor = fs::path(file.name).parent_path();
            for (; !ancestor.empty(); ancestor = ancestor.parent_path()) {
                if (auto found = existing.find(ancestor.wstring()); found != existing.end())
                    for (auto index : found->second)
                        if (!retained[index].directory)
                            throw std::runtime_error("Archive path conflicts with an existing file");
            }
            if (auto found = existing.find(file.name); found != existing.end()) {
                bool allDirectories =
                    std::ranges::all_of(found->second, [&](size_t i) { return retained[i].directory; });
                if (file.directory && allDirectories)
                    continue;
                if (std::ranges::any_of(found->second,
                                        [&](size_t i) { return retained[i].directory != file.directory; }))
                    throw std::runtime_error("File and folder names conflict in archive");
                if (options.conflict == Conflict::skip)
                    continue;
                if (options.conflict != Conflict::replace)
                    throw std::runtime_error("Archive entry already exists; choose replace or skip");
                replaced.insert(found->second.begin(), found->second.end());
            }
            if (!file.directory) {
                const auto prefix = file.name + L"\\";
                auto child = existing.lower_bound(prefix);
                if (child != existing.end() && child->first.starts_with(prefix))
                    throw std::runtime_error("Archive file conflicts with a directory subtree");
            }
            accepted.push_back(std::move(file));
        }
        if (removed.empty() && accepted.empty() &&
            std::ranges::none_of(retained, [](const Input& i) { return i.renamed; }))
            return;
        std::vector<Input> items;
        for (size_t i = 0; i < retained.size(); ++i)
            if (!replaced.contains(i))
                items.push_back(std::move(retained[i]));
        if (accepted.size() > newItem - items.size())
            throw std::runtime_error("7-Zip item index capacity exceeded");
        items.append_range(accepted | std::views::as_rvalue);
        ComPtr<IOutArchive> writer;
        check(session.arc->QueryInterface(IID_IOutArchive, reinterpret_cast<void**>(writer.GetAddressOf())),
              "Get archive update interface");
        const CreateOptions defaults{};
        if (encryptedArchive) {
            // Authenticate the original payload even when the engine can copy encrypted
            // blocks without decoding them. Wrong passwords must never publish an update.
            BSTR supplied{};
            check(password.get(&supplied), "Password required to edit encrypted archive");
            if (supplied) {
                SecureZeroMemory(supplied, SysStringByteLen(supplied));
                SysFreeString(supplied);
            }
            run_extract(dest, {}, progress, true, Conflict::fail,
                        ReadOptions{.password = reuse, .format = detectedFormat});
            ComPtr<ISetProperties> properties;
            check(writer->QueryInterface(IID_ISetProperties, reinterpret_cast<void**>(properties.GetAddressOf())),
                  "Get encryption settings");
            Variant value;
            const wchar_t* key = nullptr;
            if (session.format == sevenZipId) {
                key = L"he";
                value.v.vt = VT_BOOL;
                value.v.boolVal = encryptedHeaders ? VARIANT_TRUE : VARIANT_FALSE;
            } else {
                key = L"em";
                value.v.vt = VT_BSTR;
                value.v.bstrVal = SysAllocString(L"AES256");
                if (!value.v.bstrVal)
                    throw std::bad_alloc();
            }
            check(properties->SetProperties(&key, &value.v, 1), "Preserve archive encryption");
            for (const auto& item : items)
                if (!item.directory && item.size)
                    expectedEncryption.emplace_back(normalized_name(item.name),
                                                    item.old == newItem || item.encrypted);
        }
        ComPtr<IArchiveUpdateCallback> cb;
        cb.Attach(new Update(items, progress, defaults, session.arc.Get(), encryptedArchive ? &password : nullptr));
        progress.begin(Phase::coding, ProgressUnit::bytes);
        check(writer->UpdateItems(out.stream.Get(), static_cast<UInt32>(items.size()), cb.Get()), "Update archive");
        // The source stream and writer are released before replacing the original.
    }
    if (progress.cancel)
        throw std::runtime_error("Cancelled");
    if (encryptedArchive) {
        out.stream.Reset();
        bool headerPrompt = false;
        PasswordPrompt verifyPassword = [&] {
            headerPrompt = true;
            return password.value;
        };
        auto listing = inspect(out.temporary, progress,
                               ReadOptions{.password = verifyPassword, .format = detectedFormat});
        if (!listing.entries.empty() && headerPrompt != encryptedHeaders)
            throw std::runtime_error("Updated archive changed header encryption; original retained");
        std::vector<std::pair<std::wstring, bool>> actual;
        for (const auto& item : listing.entries)
            if (!item.directory && item.size)
                actual.emplace_back(normalized_name(item.path), item.encrypted);
        std::ranges::sort(actual);
        std::ranges::sort(expectedEncryption);
        if (actual != expectedEncryption)
            throw std::runtime_error("Updated archive changed entry encryption; original retained");
        run_extract(out.temporary, {}, progress, true, Conflict::fail,
                    ReadOptions{.password = reuse, .format = detectedFormat});
    }
    if (progress.cancel)
        throw std::runtime_error("Cancelled");
    for (const auto& replacement : replacementRevisions)
        if (fs::file_size(replacement.disk) != replacement.size || fs::last_write_time(replacement.disk) != replacement.time)
            throw std::runtime_error("Replacement file changed while updating; save it and try again");
    if (fs::file_size(dest) != originalSize || fs::last_write_time(dest) != originalTime)
        throw std::runtime_error("Archive changed during update; reopen it before continuing");
    progress.begin(Phase::publishing);
    out.commit(Conflict::replace);
}

}
