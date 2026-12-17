#include "model/export.hpp"
#include "platform/file_drag.hpp"
#include "test_support.hpp"
#include <Windows.h>
#include <shellapi.h>
#include <ole2.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <array>
#include <string>

namespace chaoszip::tests {
using Microsoft::WRL::ComPtr;
void shell_transfer() {
    const auto initialized = OleInitialize(nullptr);
    require(SUCCEEDED(initialized));
    struct Ole {
        ~Ole() {
            OleUninitialize();
        }
    } ole;
    const std::vector<Entry> entries{
        {L"folder/a.txt", 3}, {L"folder/sub/b.txt", 4}, {L"folder-other/c.txt", 5}, {L"empty", 0, true}};
    const std::vector<BrowserRow> chosen{
        {L"folder", L"folder", {}, true}, {L"a.txt", L"folder\\a.txt", 0, false}, {L"empty", L"empty", 3, true}};
    const ArchiveIndex index(entries);
    auto plan = model::export_plan(index, chosen);
    require(plan.indices == std::vector<uint32_t>{0, 1, 3});
    require(plan.roots.size() == 2 && plan.roots[0] == L"empty" && plan.roots[1] == L"folder");
    bool rejected = false;
    try {
        const std::array unsafe{Entry{L"../outside.txt", 1}};
        const std::array row{BrowserRow{L"outside.txt", L"..\\outside.txt", 0, false}};
        (void)model::export_plan(ArchiveIndex(std::vector<Entry>(unsafe.begin(), unsafe.end())), row);
    } catch (...) {
        rejected = true;
    }
    require(rejected);
    const shell::Paths paths{fs::path(L"C:\\sample folder\\中文.txt"), fs::path(L"C:\\sample folder\\empty")};
    int calls = 0;
    ComPtr<IDataObject> data;
    require(SUCCEEDED(shell::make_file_data(
        [&] {
            ++calls;
            return paths;
        },
        data.GetAddressOf())));
    FORMATETC files{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    require(data->QueryGetData(&files) == S_OK && calls == 0);
    ComPtr<IEnumFORMATETC> enumeration;
    require(SUCCEEDED(data->EnumFormatEtc(DATADIR_GET, enumeration.GetAddressOf())));
    FORMATETC listed{};
    require(enumeration->Next(1, &listed, nullptr) == S_OK && listed.cfFormat == CF_HDROP && calls == 0);
    FORMATETC preferred{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT)), nullptr,
                        DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM effect{};
    require(SUCCEEDED(data->GetData(&preferred, &effect)));
    auto* copy = static_cast<DWORD*>(GlobalLock(effect.hGlobal));
    require(copy && *copy == DROPEFFECT_COPY);
    GlobalUnlock(effect.hGlobal);
    ReleaseStgMedium(&effect);
    require(calls == 0);
    for (int attempt = 0; attempt < 2; ++attempt) {
        STGMEDIUM medium{};
        require(data->GetData(&files, &medium) == S_OK);
        auto drop = reinterpret_cast<HDROP>(medium.hGlobal);
        require(DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == paths.size());
        for (UINT i = 0; i < paths.size(); ++i) {
            std::wstring value(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
            const auto length = DragQueryFileW(drop, i, value.data(), static_cast<UINT>(value.size()));
            value.resize(length);
            require(value == paths[i].native());
        }
        ReleaseStgMedium(&medium);
        require(calls == 1);
    }
    FORMATETC unsupported{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    require(data->QueryGetData(&unsupported) == DV_E_FORMATETC);
    data.Reset();
    int cancelled = 0;
    require(SUCCEEDED(shell::make_file_data(
        [&] {
            ++cancelled;
            return shell::Paths{};
        },
        data.GetAddressOf())));
    STGMEDIUM medium{};
    require(data->GetData(&files, &medium) == E_ABORT);
    require(data->GetData(&files, &medium) == E_ABORT && cancelled == 1);
}
}
