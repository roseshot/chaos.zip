#include "ui/dialogs.hpp"
#include "dialogs.h"
#include <shobjidl.h>
#include <algorithm>
#include <format>
#include <limits>
#include <cwchar>
#include <utility>
#include <shellapi.h>
namespace chaoszip::ui {
std::vector<fs::path> select_files(HWND hwnd, bool multi, bool folder) {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.GetAddressOf()))))
        return {};
    FILEOPENDIALOGOPTIONS o{};
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST) |
                  (multi ? FOS_ALLOWMULTISELECT : 0));
    if (FAILED(d->Show(hwnd)))
        return {};
    ComPtr<IShellItemArray> a;
    if (FAILED(d->GetResults(a.GetAddressOf())))
        return {};
    DWORD n{};
    a->GetCount(&n);
    std::vector<fs::path> paths;
    for (DWORD i = 0; i < n; ++i) {
        ComPtr<IShellItem> item;
        if (FAILED(a->GetItemAt(i, item.GetAddressOf())))
            continue;
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            paths.emplace_back(p);
            CoTaskMemFree(p);
        }
    }
    return paths;
}
std::wstring read_edit(HWND dlg, int id) {
    HWND edit = GetDlgItem(dlg, id);
    int count = GetWindowTextLengthW(edit);
    std::wstring value(static_cast<size_t>(count) + 1, L'\0');
    GetWindowTextW(edit, value.data(), count + 1);
    value.resize(count);
    return value;
}
struct NameDialog {
    std::wstring title, value;
};
INT_PTR CALLBACK name_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* state = reinterpret_cast<NameDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, state->title.c_str());
        SetDlgItemTextW(dlg, IDC_ENTRY_NAME, state->value.c_str());
        SendDlgItemMessageW(dlg, IDC_ENTRY_NAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(dlg, IDC_ENTRY_NAME));
        return FALSE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wp) == IDOK) {
            auto* state = reinterpret_cast<NameDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
            try {
                auto name = read_edit(dlg, IDC_ENTRY_NAME);
                auto part = safe_relative(name);
                if (part.has_parent_path())
                    throw std::invalid_argument("Enter a single name, not a path");
                state->value = std::move(name);
                EndDialog(dlg, IDOK);
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"chaos.zip", MB_ICONINFORMATION);
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<std::wstring> ask_name(HWND owner, std::wstring title, std::wstring value) {
    NameDialog state{std::move(title), std::move(value)};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_ENTRY_NAME), owner, name_dialog,
                        reinterpret_cast<LPARAM>(&state)) != IDOK)
        return std::nullopt;
    return std::move(state.value);
}
INT_PTR CALLBACK password_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wp) == IDOK) {
            auto* value = reinterpret_cast<std::optional<std::wstring>*>(GetWindowLongPtrW(dlg, DWLP_USER));
            try {
                *value = read_edit(dlg, IDC_PASSWORD);
            } catch (...) {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<std::wstring> ask_password(HWND owner) {
    std::optional<std::wstring> value;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PASSWORD), owner, password_dialog,
                        reinterpret_cast<LPARAM>(&value)) != IDOK)
        return std::nullopt;
    return value;
}
PasswordPrompt prompt_for(HWND owner) {
    return [owner] {
        std::optional<std::wstring> value;
        SendMessageW(owner, requestPassword, 0, reinterpret_cast<LPARAM>(&value));
        return value;
    };
}
// Share one in-memory credential between the edit and subsequent listing.
PasswordPrompt operation_password(HWND owner) {
    struct Cache {
        std::optional<std::wstring> value;
        bool requested = false;
        ~Cache() {
            if (value && !value->empty())
                SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
        }
    };
    auto cache = std::make_shared<Cache>();
    return [owner, cache] {
        if (!cache->requested) {
            cache->requested = true;
            cache->value = prompt_for(owner)();
        }
        return cache->value;
    };
}
const FormatInfo* selected_format(HWND dlg, const CreateDialog& state) {
    auto index = SendDlgItemMessageW(dlg, IDC_FORMAT, CB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= state.formats.size())
        return nullptr;
    return &state.formats[static_cast<size_t>(index)];
}
void format_controls(HWND dlg, const CreateDialog& state) {
    const auto* format = selected_format(dlg, state);
    if (!format)
        return;
    EnableWindow(GetDlgItem(dlg, IDC_LEVEL), format->compression_level);
    EnableWindow(GetDlgItem(dlg, IDC_METHOD), format->method_options);
    EnableWindow(GetDlgItem(dlg, IDC_SOLID), format->solid_options);
    if (!format->method_options)
        SetDlgItemTextW(dlg, IDC_METHOD, L"");
    SendDlgItemMessageW(dlg, IDC_SOLID, CB_SETCURSEL, 0, 0);
    EnableWindow(GetDlgItem(dlg, IDC_PASSWORD), format->password);
    EnableWindow(GetDlgItem(dlg, IDC_HEADERS), format->header_encryption);
    EnableWindow(GetDlgItem(dlg, IDC_THREADS), format->thread_options);
    EnableWindow(GetDlgItem(dlg, IDC_ADAPTIVE), format->memory_options);
    EnableWindow(GetDlgItem(dlg, IDC_MEMORY),
                 format->memory_options && IsDlgButtonChecked(dlg, IDC_ADAPTIVE) != BST_CHECKED);
    if (!format->memory_options)
        CheckDlgButton(dlg, IDC_ADAPTIVE, BST_UNCHECKED);
    if (!format->header_encryption)
        CheckDlgButton(dlg, IDC_HEADERS, BST_UNCHECKED);
    if (!format->password)
        SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
    SendDlgItemMessageW(dlg, IDC_LEVEL, CB_SETCURSEL, 0, 0);
}
std::optional<uint64_t> optional_number(HWND dlg, int id) {
    auto value = read_edit(dlg, id);
    if (value.empty())
        return std::nullopt;
    if (!std::ranges::all_of(value, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        throw std::invalid_argument("Enter a positive integer or leave blank for engine default");
    size_t end = 0;
    auto number = std::stoull(value, &end);
    if (!number || end != value.size())
        throw std::invalid_argument("Enter a positive integer or leave blank");
    return number;
}
std::optional<uint64_t> volume_size(HWND dlg) {
    auto text = read_edit(dlg, IDC_VOLUME);
    if (text.empty())
        return std::nullopt;
    const auto end = text.find_first_not_of(L"0123456789");
    if (end == 0)
        throw std::invalid_argument("Enter a positive volume size, e.g. 64MiB");
    auto number = std::stoull(text.substr(0, end));
    auto suffix = end == std::wstring::npos ? std::wstring{} : text.substr(end);
    std::ranges::transform(suffix, suffix.begin(), [](wchar_t c) {
        return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    });
    uint64_t multiplier = 1;
    if (suffix == L"kib")
        multiplier = 1ull << 10;
    else if (suffix == L"mib")
        multiplier = 1ull << 20;
    else if (suffix == L"gib")
        multiplier = 1ull << 30;
    else if (suffix == L"tib")
        multiplier = 1ull << 40;
    else if (!suffix.empty() && suffix != L"b")
        throw std::invalid_argument("Use bytes, KiB, MiB, GiB or TiB");
    if (!number || number > UINT64_MAX / multiplier)
        throw std::out_of_range("Volume size must be positive and fit 64 bits");
    return number * multiplier;
}
INT_PTR CALLBACK create_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<CreateDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        state = reinterpret_cast<CreateDialog*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        size_t preferred = 0;
        for (size_t i = 0; i < state->formats.size(); ++i) {
            const auto& format = state->formats[i];
            if (format.name == L"7z")
                preferred = i;
            auto label = format.name;
            if (!format.extensions.empty())
                label += L" (*." + format.extensions.front() + L")";
            SendDlgItemMessageW(dlg, IDC_FORMAT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendDlgItemMessageW(dlg, IDC_FORMAT, CB_SETCURSEL, preferred, 0);
        SendDlgItemMessageW(dlg, IDC_LEVEL, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Engine default"));
        for (unsigned i = 0; i <= 9; ++i) {
            auto label = std::to_wstring(i);
            SendDlgItemMessageW(dlg, IDC_LEVEL, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        for (auto label : {L"Engine default", L"Non-solid", L"Solid"})
            SendDlgItemMessageW(dlg, IDC_SOLID, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dlg, IDC_SOLID, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(dlg, IDC_METHOD, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(L"Default or e.g. LZMA2:d=16m"));
        SendDlgItemMessageW(dlg, IDC_VOLUME, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Blank or e.g. 64MiB"));
        const auto resources = system_resources();
        auto hint = std::format(L"System: {} available RAM / {} logical processors",
                                display::size_text(resources.available_memory, state->size_units),
                                resources.logical_processors);
        SetDlgItemTextW(dlg, IDC_RESOURCES, hint.c_str());
        format_controls(dlg, *state);
        return TRUE;
    }
    if (msg == WM_COMMAND && state) {
        if (LOWORD(wp) == IDC_FORMAT && HIWORD(wp) == CBN_SELCHANGE) {
            format_controls(dlg, *state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_ADAPTIVE) {
            auto* format = selected_format(dlg, *state);
            EnableWindow(GetDlgItem(dlg, IDC_MEMORY),
                         format && format->memory_options && IsDlgButtonChecked(dlg, IDC_ADAPTIVE) != BST_CHECKED);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK) {
            try {
                const auto* format = selected_format(dlg, *state);
                if (!format)
                    return TRUE;
                auto& opts = state->options;
                opts.format = format->name;
                state->extension = format->extensions.empty() ? std::wstring{} : format->extensions.front();
                auto level = SendDlgItemMessageW(dlg, IDC_LEVEL, CB_GETCURSEL, 0, 0);
                opts.level = format->compression_level && level > 0 ? std::optional{static_cast<unsigned>(level - 1)}
                                                                    : std::nullopt;
                auto password = format->password ? read_edit(dlg, IDC_PASSWORD) : std::wstring{};
                opts.volume_bytes = volume_size(dlg);
                opts.method = format->method_options ? read_edit(dlg, IDC_METHOD) : std::wstring{};
                auto solid = SendDlgItemMessageW(dlg, IDC_SOLID, CB_GETCURSEL, 0, 0);
                opts.solid = format->solid_options && solid > 0 ? std::optional<bool>{solid == 2} : std::nullopt;
                opts.resources = {};
                if (format->thread_options) {
                    auto n = optional_number(dlg, IDC_THREADS);
                    if (n && !std::in_range<unsigned>(*n))
                        throw std::out_of_range("Thread count exceeds engine integer range");
                    if (n)
                        opts.resources.threads = static_cast<unsigned>(*n);
                }
                if (format->memory_options) {
                    opts.resources.adaptive_memory = IsDlgButtonChecked(dlg, IDC_ADAPTIVE) == BST_CHECKED;
                    if (!opts.resources.adaptive_memory) {
                        auto mib = optional_number(dlg, IDC_MEMORY);
                        if (mib && *mib > (UINT64_MAX >> 20))
                            throw std::out_of_range("Memory budget exceeds 64-bit range");
                        if (mib)
                            opts.resources.memory_bytes = *mib << 20;
                    }
                }
                opts.encrypt_headers = format->header_encryption && IsDlgButtonChecked(dlg, IDC_HEADERS) == BST_CHECKED;
                if (opts.encrypt_headers && password.empty()) {
                    MessageBoxW(dlg, L"Enter a password to encrypt file names.", L"chaos.zip", MB_ICONINFORMATION);
                    return TRUE;
                }
                if (!password.empty())
                    opts.password = std::move(password);
                else
                    opts.password.reset();
            } catch (const std::exception& e) {
                MessageBoxW(dlg, wide(e.what()).c_str(), L"chaos.zip", MB_ICONINFORMATION);
                return TRUE;
            }
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            SetDlgItemTextW(dlg, IDC_PASSWORD, L"");
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}
std::optional<CreateDialog> ask_create_options(HWND owner, display::UnitSystem sizeUnits) {
    CreateDialog state;
    state.size_units = sizeUnits;
    state.formats = chaoszip::formats();
    std::erase_if(state.formats, [](const FormatInfo& format) { return !format.writable; });
    if (state.formats.empty())
        throw std::runtime_error("No writable formats in the loaded 7-Zip engine");
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CREATE_OPTIONS), owner, create_dialog,
                        reinterpret_cast<LPARAM>(&state)) != IDOK)
        return std::nullopt;
    return state;
}
fs::path save_file(HWND hwnd, const std::wstring& format, const std::wstring& extension) {
    ComPtr<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.GetAddressOf()))))
        return {};
    const auto label = format + L" archive";
    const auto pattern = extension.empty() ? std::wstring(L"*.*") : L"*." + extension;
    const auto filename = extension.empty() ? std::wstring(L"archive") : L"archive." + extension;
    COMDLG_FILTERSPEC filter{label.c_str(), pattern.c_str()};
    d->SetFileTypes(1, &filter);
    if (!extension.empty())
        d->SetDefaultExtension(extension.c_str());
    d->SetFileName(filename.c_str());
    if (FAILED(d->Show(hwnd)))
        return {};
    ComPtr<IShellItem> item;
    if (FAILED(d->GetResult(item.GetAddressOf())))
        return {};
    PWSTR p = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
        return {};
    fs::path result(p);
    CoTaskMemFree(p);
    return result;
}
// ListView uses signed indices. Page the display, not the archive engine.
std::optional<OpenSelection> choose_archive(HWND hwnd) {
    auto available = chaoszip::formats();
    std::erase_if(available, [](const FormatInfo& f) { return !f.readable; });
    std::vector<std::wstring> labels{L"All files (automatic detection)"}, patterns{L"*.*"};
    for (const auto& format : available) {
        labels.push_back(format.name);
        std::wstring pattern;
        for (const auto& ext : format.extensions) {
            if (!pattern.empty())
                pattern += L';';
            pattern += L"*." + ext;
        }
        patterns.push_back(pattern.empty() ? L"*.*" : std::move(pattern));
    }
    std::vector<COMDLG_FILTERSPEC> filters;
    for (size_t i = 0; i < labels.size(); ++i)
        filters.push_back({labels[i].c_str(), patterns[i].c_str()});
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(
            CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf()))))
        return std::nullopt;
    FILEOPENDIALOGOPTIONS flags{};
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
    dialog->SetFileTypeIndex(1);
    if (FAILED(dialog->Show(hwnd)))
        return std::nullopt;
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.GetAddressOf())))
        return std::nullopt;
    PWSTR raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)))
        return std::nullopt;
    struct Free {
        PWSTR p;
        ~Free() {
            CoTaskMemFree(p);
        }
    } free{raw};
    UINT index = 1;
    dialog->GetFileTypeIndex(&index);
    std::wstring format;
    if (index >= 2 && index - 2 < available.size())
        format = available[index - 2].name;
    return OpenSelection{fs::path(raw), std::move(format)};
}
}
