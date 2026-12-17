#include "archive/engine_internal.hpp"
namespace chaoszip::archive_detail {
void check(HRESULT hr, std::string_view operation, std::source_location where) {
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
namespace {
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
}
IInStream* open_input(const fs::path& p, Progress* progress, AccessPattern access) { return new In(p, progress, access); }
IOutStream* open_output(const fs::path& p, Progress& progress, AccessPattern access) { return new Out(p, progress, access); }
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
StagedFile::StagedFile(const fs::path& dest, Progress& progress, AccessPattern access)
        : temporary(temporary_sibling(dest)), destination(dest) {
        stream.Attach(open_output(temporary, progress, access));
    }
StagedFile::~StagedFile() {
        stream.Reset();
        if (!temporary.empty())
            DeleteFileW(temporary.c_str());
    }
bool StagedFile::commit(Conflict conflict) {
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
}
