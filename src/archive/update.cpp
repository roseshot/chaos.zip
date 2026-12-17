#include "archive/engine_internal.hpp"
namespace chaoszip {
using namespace archive_detail;
namespace {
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
void verify_editable(Session& s, const ArchiveRevision& original) {
    if (s.format != sevenZipId && s.format != zipId)
        throw std::runtime_error("Editing this archive format is not implemented");
    if (s.has_external_volumes() && !s.split_archive)
        throw std::runtime_error("Editing format-specific volumes is not implemented");
    // Inspect the logical stream, not merely the first physical volume.
    std::array<unsigned char, 6> magic{};
    UInt64 saved{};
    check(s.stream->Seek(0, FILE_CURRENT, &saved), "Save archive position");
    check(s.stream->Seek(0, FILE_BEGIN, nullptr), "Seek archive signature");
    UInt32 offset = 0;
    while (offset < magic.size()) {
        UInt32 got{};
        check(s.stream->Read(magic.data() + offset, static_cast<UInt32>(magic.size() - offset), &got),
              "Read archive signature");
        if (!got)
            break;
        offset += got;
    }
    check(s.stream->Seek(static_cast<Int64>(saved), FILE_BEGIN, nullptr), "Restore archive position");
    constexpr std::array<unsigned char, 6> sig7{0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c};
    const bool plain = s.format == sevenZipId
                           ? offset == magic.size() && magic == sig7
                           : offset >= 4 && magic[0] == 0x50 && magic[1] == 0x4b &&
                                 ((magic[2] == 3 && magic[3] == 4) || (magic[2] == 5 && magic[3] == 6));
    if (!plain)
        throw std::runtime_error("Editing embedded archives is not implemented");
    Variant size;
    check(s.arc->GetArchiveProperty(kpidPhySize, &size.v), "Read physical archive size");
    const auto actual = original.size();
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
            *out = open_input(item(i).disk, &p_, AccessPattern::sequential);
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override {
        return result == 0 ? S_OK : E_FAIL;
    }
};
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
using StagedParts = std::vector<std::unique_ptr<StagedFile>>;
StagedParts stage_volumes(StagedFile& archive, const fs::path& base, uint64_t limit, Progress& progress) {
    archive.stream.Reset();
    const auto size = fs::file_size(archive.temporary);
    if (!size)
        throw std::runtime_error("Engine produced an empty archive stream");
    if (!limit)
        throw std::invalid_argument("Volume size must be positive");
    progress.begin(Phase::publishing, ProgressUnit::bytes, size);
    ComPtr<IInStream> input;
    input.Attach(open_input(archive.temporary, &progress, AccessPattern::sequential));
    StagedParts parts;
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
    return parts;
}
fs::path publish_volumes(StagedFile& archive, const fs::path& base, uint64_t limit, Progress& progress) {
    auto parts = stage_volumes(archive, base, limit, progress);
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
// Only the numbered transport actually opened by upstream Split can be rewritten.
// Preserve the first volume's size as the output split size.
uint64_t numbered_limit(const fs::path& first, const ArchiveRevision& original) {
    auto base = first;
    base.replace_extension();
    std::map<std::wstring, const ArchivePart*, NameLess> byName;
    for (const auto& part : original.parts)
        byName.emplace(part.path.wstring(), &part);
    for (size_t i = 0; i < original.parts.size(); ++i)
        if (!byName.contains(volume_path(base, i + 1).wstring()))
            throw std::runtime_error("Archive does not use a consecutive numbered volume set");
    return byName.at(first.wstring())->size;
}
void replace_volumes(StagedFile& archive, const fs::path& first, uint64_t limit, const ArchiveRevision& original,
                     Progress& progress) {
    auto base = first;
    base.replace_extension();
    auto parts = stage_volumes(archive, base, limit, progress);
    // Check only paths that could collide or become part of the new/old
    // contiguous set. Unrelated numbered files beyond a gap are left alone.
    auto check_unowned = [&](const fs::path& path) {
        if (std::ranges::none_of(
                original.parts,
                [&](const ArchivePart& part) { return same_name(part.path.wstring(), path.wstring()); }) &&
            attributes(path) != INVALID_FILE_ATTRIBUTES)
            throw std::runtime_error("A numbered volume outside this archive conflicts with the update");
    };
    for (const auto& part : parts)
        check_unowned(part->destination);
    check_unowned(volume_path(base, original.parts.size() + 1));
    check_unowned(volume_path(base, parts.size() + 1));
    check_revision(original);
    if (progress.cancel)
        throw std::runtime_error("Cancelled");

    // Same-directory moves keep originals available for rollback without copying
    // their payloads. Prepare all paths before moving anything.
    const auto backup = temporary_sibling(first);
    std::vector<std::pair<fs::path, fs::path>> moves;
    moves.reserve(original.parts.size());
    moves.emplace_back(first, backup / first.filename());
    for (const auto& part : original.parts)
        if (!same_name(part.path.wstring(), first.wstring()))
            moves.emplace_back(part.path, backup / part.path.filename());
    if (!CreateDirectoryW(backup.c_str(), nullptr))
        check(last_error(), "Create volume recovery directory");
    size_t moved = 0, published = 0;
    try {
        // Withdraw the entry point first; publish the new entry point last.
        for (const auto& [source, saved] : moves) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            if (!MoveFileExW(source.c_str(), saved.c_str(), MOVEFILE_WRITE_THROUGH))
                check(last_error(), "Save original archive volume");
            ++moved;
        }
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            if (progress.cancel)
                throw std::runtime_error("Cancelled");
            (*it)->commit(Conflict::fail);
            ++published;
        }
    } catch (...) {
        bool restored = true;
        for (size_t i = 0; i < published; ++i)
            if (!DeleteFileW(parts[parts.size() - 1 - i]->destination.c_str()))
                restored = false;
        while (moved) {
            const auto& [source, saved] = moves[--moved];
            if (!MoveFileExW(saved.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH))
                restored = false;
        }
        if (!restored)
            throw std::runtime_error(
                "Volume rollback incomplete; original files retained in the sibling .chaoszip-*.tmp recovery directory");
        RemoveDirectoryW(backup.c_str());
        throw;
    }
    // The new set is complete. Old volumes (including surplus parts) may now
    // be removed. A cleanup failure leaves recoverable originals, not a failed edit.
    std::error_code ec;
    fs::remove_all(backup, ec);
    if (ec)
        ++progress.metadata_warnings;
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
    ArchiveRevision original;
    std::optional<uint64_t> volumeLimit;
    StagedFile out(dest, progress);
    PasswordContext password(options.password, progress);
    PasswordPrompt reuse = [&password] { return password.value; };
    bool encryptedArchive = false, encryptedHeaders = false;
    std::wstring detectedFormat;
    std::vector<std::pair<std::wstring, bool>> expectedEncryption;
    struct ReplacementRevision {
        fs::path disk;
        uintmax_t size;
        fs::file_time_type time;
    };
    std::vector<ReplacementRevision> replacementRevisions;
    {
        Session session(dest, progress, password, options.format);
        original = session.revision();
        if (options.expected_revision && original != *options.expected_revision)
            throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
        verify_editable(session, original);
        if (session.split_archive)
            volumeLimit = numbered_limit(dest, original);
        auto reject_source = [&](const Input& file) {
            if (!file.disk.empty() && std::ranges::any_of(original.parts, [&](const ArchivePart& part) {
                    return same_name(part.path.wstring(), fs::absolute(file.disk).lexically_normal().wstring());
                }))
                throw std::runtime_error("Cannot include an archive volume in itself");
        };
        for (const auto& file : incoming)
            reject_source(file);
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
            replacementRevisions.push_back(
                {replacement.disk, fs::file_size(replacement.disk), fs::last_write_time(replacement.disk)});
            auto files = collect_inputs(dest, std::span{&replacement.disk, size_t{1}}, progress);
            if (files.size() != 1 || files.front().directory)
                throw std::runtime_error("Replacement must be one regular file");
            reject_source(files.front());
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
                    expectedEncryption.emplace_back(normalized_name(item.name), item.old == newItem || item.encrypted);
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
        auto listing =
            inspect(out.temporary, progress, ReadOptions{.password = verifyPassword, .format = detectedFormat});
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
        if (fs::file_size(replacement.disk) != replacement.size ||
            fs::last_write_time(replacement.disk) != replacement.time)
            throw std::runtime_error("Replacement file changed while updating; save it and try again");
    check_revision(original);
    if (volumeLimit) {
        if (!encryptedArchive) {
            out.stream.Reset();
            run_extract(out.temporary, {}, progress, true, Conflict::fail, ReadOptions{.format = detectedFormat});
        }
        replace_volumes(out, dest, *volumeLimit, original, progress);
    } else {
        progress.begin(Phase::publishing);
        out.commit(Conflict::replace);
    }
}

}
