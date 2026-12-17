#include "archive/engine_internal.hpp"
namespace chaoszip::archive_detail {
Library::Library() {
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
Library::~Library() {
    FreeLibrary(module);
}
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
Metadata archive_metadata(IInArchive& a, UInt32 i) {
    Metadata result{time_prop(a, i, kpidCTime), time_prop(a, i, kpidATime), time_prop(a, i, kpidMTime)};
    Variant p;
    if (a.GetProperty(i, kpidAttrib, &p.v) == S_OK && p.v.vt == VT_UI4)
        result.attributes = p.v.ulVal;
    return result;
}
Entry entry(IInArchive& a, UInt32 i, std::wstring_view defaultName) {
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
static ArchivePart snapshot(const fs::path& path) {
    return {path, fs::file_size(path), fs::last_write_time(path)};
}
class OpenCallback final : public Ref<OpenCallback, IArchiveOpenCallback, &IID_IArchiveOpenCallback,
                                      ICryptoGetTextPassword, IArchiveOpenVolumeCallback> {
    Progress& p_;
    PasswordContext& password_;
    fs::path path_;
    std::wstring logical_name_;
    std::optional<UInt64> logical_size_;

public:
    std::map<fs::path, ArchivePart> parts;
    OpenCallback(Progress& p, PasswordContext& password, const fs::path& path, std::wstring logicalName = {},
                 std::optional<UInt64> logicalSize = {})
        : p_(p), password_(password), path_(fs::absolute(path).lexically_normal()), logical_name_(std::move(logicalName)),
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
            ComPtr<IInStream> input;
            input.Attach(open_input(volume, &p_));
            // The stream holds a read-only sharing handle while sampling metadata.
            if (!parts.contains(volume))
                parts.emplace(volume, snapshot(volume));
            *stream = input.Detach();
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
Session::Session(const fs::path& path, Progress& progress, PasswordContext& password, std::wstring_view requested) {
    progress.begin(Phase::scanning, ProgressUnit::unknown);
    stream.Attach(open_input(path, &progress));
    primary = snapshot(fs::absolute(path).lexically_normal());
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
                auto* volumes = new OpenCallback(progress, password, path);
                callback.Attach(volumes);
                if (outer->Open(stream.Get(), nullptr, callback.Get()) == S_OK) {
                    ComPtr<IInArchiveGetStream> getter;
                    ComPtr<ISequentialInStream> sequential;
                    ComPtr<IInStream> joined;
                    if (outer->QueryInterface(IID_IInArchiveGetStream,
                                              reinterpret_cast<void**>(getter.GetAddressOf())) == S_OK &&
                        getter->GetStream(0, sequential.GetAddressOf()) == S_OK && sequential &&
                        sequential->QueryInterface(IID_IInStream, reinterpret_cast<void**>(joined.GetAddressOf())) ==
                            S_OK &&
                        joined) {
                        logicalPath.replace_extension();
                        split_volume_callback = volumes;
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
            if (item.extension && item.handler->signatures.empty() && !(item.handler->flags & NArcInfoFlags::kPreArc) &&
                attempt(item, false))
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
Session::~Session() {
    if (arc)
        arc->Close();
    arc.Reset();
    stream.Reset();
    if (split_archive)
        split_archive->Close();
}
bool Session::has_external_volumes() const noexcept {
    return split_archive || (volume_callback && !volume_callback->parts.empty());
}
ArchiveRevision Session::revision() const {
    std::map<fs::path, ArchivePart> parts;
    parts.emplace(primary.path, primary);
    for (const auto* callback : {split_volume_callback, volume_callback}) {
        if (callback)
            parts.insert(callback->parts.begin(), callback->parts.end());
    }
    ArchiveRevision result;
    result.parts.reserve(parts.size());
    for (auto& [path, part] : parts)
        result.parts.push_back(std::move(part));
    return result;
}
}
namespace chaoszip {
using namespace archive_detail;
void check_revision(const ArchiveRevision& expected) {
    for (const auto& part : expected.parts) {
        std::error_code ec;
        const auto size = fs::file_size(part.path, ec);
        if (ec || size != part.size)
            throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
        const auto modified = fs::last_write_time(part.path, ec);
        if (ec || modified != part.modified)
            throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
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
    return {std::move(s.format_name), std::move(result), s.revision()};
}
std::vector<Entry> list(const fs::path& p, Progress& progress, const ReadOptions& options) {
    return inspect(p, progress, options).entries;
}
}
