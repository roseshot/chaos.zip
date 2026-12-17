#include "archive/engine_internal.hpp"
namespace chaoszip::archive_detail {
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
namespace chaoszip {
using namespace archive_detail;
void extract(const fs::path& a, const fs::path& root, Progress& p, Conflict conflict, const ReadOptions& options) {
    run_extract(a, root, p, false, conflict, options);
}
void test(const fs::path& a, Progress& p, const ReadOptions& options) {
    run_extract(a, {}, p, true, Conflict::fail, options);
}
}
