#include "platform/file_drag.hpp"
#include <shellapi.h>
#include <ole2.h>
#include <shlobj.h>
#include <wrl/implements.h>
#include <cstddef>
#include <new>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace chaoszip::shell {
namespace {
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
FORMATETC format(CLIPFORMAT cf) noexcept {
    return {cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
}
CLIPFORMAT preferred() noexcept {
    static const auto value = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    return value;
}
class FileData final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDataObject> {
    Materialize materialize_;
    Paths paths_;
    bool attempted_ = false;
    HRESULT result_ = E_FAIL;

public:
    explicit FileData(Materialize materialize) : materialize_(std::move(materialize)) {}
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* request) noexcept override {
        if (!request)
            return E_POINTER;
        if (request->cfFormat != CF_HDROP && (!preferred() || request->cfFormat != preferred()))
            return DV_E_FORMATETC;
        if (request->dwAspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (request->lindex != -1)
            return DV_E_LINDEX;
        if (!(request->tymed & TYMED_HGLOBAL))
            return DV_E_TYMED;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* request, STGMEDIUM* medium) noexcept override {
        if (!medium)
            return E_POINTER;
        *medium = {};
        auto hr = QueryGetData(request);
        if (FAILED(hr))
            return hr;
        try {
            HGLOBAL handle{};
            if (request->cfFormat == CF_HDROP) {
                if (!attempted_) {
                    // Set before entering user code; nested OLE calls must not
                    // start a second extraction while the first is in progress.
                    attempted_ = true;
                    paths_ = materialize_();
                    result_ = paths_.empty() ? E_ABORT : S_OK;
                }
                if (FAILED(result_))
                    return result_;
                handle = file_drop_handle(paths_);
            } else {
                handle = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
                if (handle) {
                    auto* value = static_cast<DWORD*>(GlobalLock(handle));
                    if (!value) {
                        GlobalFree(handle);
                        return E_OUTOFMEMORY;
                    }
                    *value = DROPEFFECT_COPY;
                    GlobalUnlock(handle);
                }
            }
            if (!handle)
                return E_OUTOFMEMORY;
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = handle;
            return S_OK;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) noexcept override {
        return DATA_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) noexcept override {
        if (!out)
            return E_POINTER;
        *out = {};
        return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) noexcept override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) noexcept override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET)
            return E_NOTIMPL;
        FORMATETC formats[]{format(CF_HDROP), format(preferred())};
        return SHCreateStdEnumFmtEtc(preferred() ? 2 : 1, formats, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) noexcept override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) noexcept override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA** out) noexcept override {
        if (out)
            *out = nullptr;
        return OLE_E_ADVISENOTSUPPORTED;
    }
};
class DropSource final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropSource> {
    std::function<bool()> cancelled_;

public:
    explicit DropSource(std::function<bool()> cancelled) : cancelled_(std::move(cancelled)) {}
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) noexcept override {
        try {
            if (escape || (keys & MK_RBUTTON) || (cancelled_ && cancelled_()))
                return DRAGDROP_S_CANCEL;
        } catch (...) {
            return DRAGDROP_S_CANCEL;
        }
        if (!(keys & MK_LBUTTON))
            return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) noexcept override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }
};
}
HGLOBAL file_drop_handle(std::span<const std::filesystem::path> paths) {
    if (paths.empty())
        throw std::invalid_argument("No files to transfer");
    constexpr auto max = (std::numeric_limits<size_t>::max() - sizeof(DROPFILES)) / sizeof(wchar_t);
    size_t count = 1;
    for (const auto& path : paths) {
        const auto& name = path.native();
        if (!path.is_absolute() || name.empty() || name.find(L'\0') != name.npos)
            throw std::invalid_argument("Invalid file drop path");
        if (name.size() >= max - count)
            throw std::length_error("File drop payload too large");
        count += name.size() + 1;
    }
    auto handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + count * sizeof(wchar_t));
    if (!handle)
        throw std::bad_alloc();
    auto* header = static_cast<DROPFILES*>(GlobalLock(handle));
    if (!header) {
        GlobalFree(handle);
        throw std::bad_alloc();
    }
    header->pFiles = sizeof(DROPFILES);
    header->fWide = TRUE;
    auto* out = reinterpret_cast<wchar_t*>(reinterpret_cast<std::byte*>(header) + sizeof(DROPFILES));
    for (const auto& path : paths) {
        const auto& name = path.native();
        std::memcpy(out, name.c_str(), (name.size() + 1) * sizeof(wchar_t));
        out += name.size() + 1;
    }
    GlobalUnlock(handle);
    return handle;
}
HRESULT make_file_data(Materialize materialize, IDataObject** out) noexcept {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (!materialize)
        return E_INVALIDARG;
    try {
        auto data = Make<FileData>(std::move(materialize));
        return data ? data.CopyTo(out) : E_OUTOFMEMORY;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}
HRESULT drag_copy(IDataObject* data, DWORD* effect, std::function<bool()> cancelled) noexcept {
    if (!data || !effect)
        return E_POINTER;
    *effect = DROPEFFECT_NONE;
    try {
        auto source = Make<DropSource>(std::move(cancelled));
        return source ? DoDragDrop(data, source.Get(), DROPEFFECT_COPY, effect) : E_OUTOFMEMORY;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}
}
