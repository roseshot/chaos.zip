#include "ui/operations.hpp"
#include "ui/dialogs.hpp"
#include "ui/jobs.hpp"
#include "ui/workspace.hpp"
#include <algorithm>
#include <format>
#include <utility>
#include <shellapi.h>
namespace chaoszip::ui {
void open_archive(State& s, fs::path path, std::wstring format) {
    if (!s.singleInstance && !s.workspace.active().current.empty()) {
        inst::launch(s.executable, inst::Request{std::move(format), {fs::absolute(path)}});
        return;
    }
    start(s, L"Reading archive", [&s, path = std::move(path), format = std::move(format)] {
        load_pending(s, path, ReadOptions{.password = prompt_for(s.window.hwnd), .format = format});
        s.result.transition = PendingResult::Transition::normal;
    });
}
std::unique_ptr<TemporaryDirectory> temporary_directory() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("Cannot generate temporary directory name");
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, 40))
        throw std::runtime_error("Cannot name temporary directory");
    auto path = fs::temp_directory_path() / (std::wstring(L"chaoszip-") + name);
    auto result = std::make_unique<TemporaryDirectory>(fs::path{});
    if (!CreateDirectoryW(path.c_str(), nullptr))
        throw std::runtime_error("Cannot create temporary directory");
    result->path = std::move(path);
    return result;
}
bool mark_internet_zone(const fs::path& path) {
    // Conservative provenance for files extracted from an arbitrary archive.
    // Never disable the shell's own attachment/security checks.
    auto stream = path.wstring() + L":Zone.Identifier";
    HANDLE file = CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    constexpr char zone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written{};
    bool ok = WriteFile(file, zone, sizeof(zone) - 1, &written, nullptr) && written == sizeof(zone) - 1;
    CloseHandle(file);
    return ok;
}
void open_entry(State& s, const BrowserRow& row, bool nested) {
    if (s.busy || row.directory || !row.index || *row.index >= s.workspace.active().entries.size())
        return;
    if (!nested &&
        MessageBoxW(
            s.window.hwnd,
            L"Open a temporary copy using the Windows associated application? Files from an untrusted archive may be unsafe. Changes are saved to the archive only by an explicit Write back command.",
            L"Open archive entry", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    auto relative = safe_relative(s.workspace.active().entries[*row.index].path);
    auto source = s.workspace.active().current;
    auto stamp = s.workspace.active().currentRevision;
    auto format = s.workspace.active().currentFormat;
    auto index = *row.index;
    start(s, nested ? L"Opening nested archive" : L"Preparing file",
          [&s, source, stamp, format, index, relative = std::move(relative), nested] {
              check_revision(source, stamp);
              auto temp = temporary_directory();
              const std::array chosen{index};
              chaoszip::extract(source, temp->path, s.task.progress(), Conflict::fail,
                                ReadOptions{.password = prompt_for(s.window.hwnd),
                                            .indices = chosen,
                                            .format = format,
                                            .restore_metadata = false});
              auto file = temp->path / relative;
              if (!fs::is_regular_file(file))
                  throw std::runtime_error("Archive entry did not produce a regular file");
              if (s.task.progress().cancel)
                  throw std::runtime_error("Cancelled");
              if (nested) {
                  load_pending(s, file, ReadOptions{.password = prompt_for(s.window.hwnd)});
                  s.result.transition = PendingResult::Transition::nested;
              } else {
                  if (s.workspace.active().parents.empty())
                      s.result.pendingExternalCopy =
                          ExternalCopy{source, file, stamp, index, s.workspace.active().entries[index].path, format};
                  s.result.pendingExternal = std::move(file);
              }
              s.result.pendingTemp = std::move(temp);
          });
}
void open_parent(State& s) {
    if (s.busy || s.workspace.active().parents.empty())
        return;
    auto parent = s.workspace.active().parents.back();
    start(s, L"Returning to parent archive", [&s, parent = std::move(parent)] {
        load_pending(s, parent.path, ReadOptions{.password = prompt_for(s.window.hwnd), .format = parent.format},
                     ViewPolicy::reset, &parent);
        s.result.transition = PendingResult::Transition::parent;
    });
}
void create_from(State& s, std::vector<fs::path> files) {
    if (s.busy || files.empty())
        return;
    auto options = ask_create_options(s.window.hwnd, s.settings.values().size_units);
    if (!options)
        return;
    auto dest = save_file(s.window.hwnd, options->options.format, options->extension);
    if (dest.empty())
        return;
    auto conflict = Conflict::fail;
    if (fs::exists(dest)) {
        if (options->options.volume_bytes) {
            MessageBoxW(s.window.hwnd, L"Choose an unused base name for numbered volumes.", L"Create archive",
                        MB_ICONINFORMATION);
            return;
        }
        if (MessageBoxW(s.window.hwnd, L"Replace the existing archive after creation succeeds?", L"Create archive",
                        MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        conflict = Conflict::replace;
    }
    start(s, L"Creating archive",
          [&s, files = std::move(files), dest = std::move(dest), conflict,
           options = std::move(options->options)]() mutable {
              struct Wipe {
                  std::optional<std::wstring>& value;
                  ~Wipe() {
                      if (value && !value->empty())
                          SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
                  }
              } wipe{options.password};
              auto actual = chaoszip::create(dest, files, s.task.progress(), conflict, options);
              if (!s.singleInstance && !s.workspace.active().current.empty()) {
                  inst::launch(s.executable, inst::Request{options.format, {fs::absolute(actual)}});
                  return;
              }
              load_pending(s, actual,
                           ReadOptions{.password = [&options] { return options.password; }, .format = options.format});
              s.result.transition = PendingResult::Transition::normal;
          });
}
void add_from(State& s, std::vector<fs::path> files) {
    if (s.busy || s.workspace.active().current.empty() || files.empty() || !s.workspace.active().parents.empty())
        return;
    int replace =
        MessageBoxW(s.window.hwnd, L"Replace existing files with the same archive path? Choose No to skip conflicts.",
                    L"Add to archive", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (replace == IDCANCEL)
        return;
    auto source = s.workspace.active().current;
    auto stamp = s.workspace.active().currentRevision;
    auto directory = s.workspace.active().directory;
    auto format = s.workspace.active().currentFormat;
    auto conflict = replace == IDYES ? Conflict::replace : Conflict::skip;
    start(s, L"Updating archive",
          [&s, source, stamp, directory = std::move(directory), files = std::move(files), conflict,
           format = std::move(format)] {
              check_revision(source, stamp);
              auto password = operation_password(s.window.hwnd);
              chaoszip::edit(
                  source, files, s.task.progress(),
                  EditOptions{.directory = directory, .conflict = conflict, .format = format, .password = password});
              load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
          });
}
void dropped(State& s, std::vector<fs::path> paths) {
    if (s.busy || paths.empty())
        return;
    const bool singleFile = paths.size() == 1 && fs::is_regular_file(paths.front());
    if (singleFile && s.workspace.active().current.empty()) {
        const TASKDIALOG_BUTTON buttons[] = {{401, L"Open as archive"}, {402, L"Create a new archive"}};
        TASKDIALOGCONFIG cfg{};
        cfg.cbSize = sizeof(cfg);
        cfg.hwndParent = s.window.hwnd;
        cfg.pszWindowTitle = L"chaos.zip";
        cfg.pszMainInstruction = L"Open or compress the dropped file?";
        cfg.pButtons = buttons;
        cfg.cButtons = 2;
        cfg.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        cfg.nDefaultButton = 401;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&cfg, &choice, nullptr, nullptr)))
            return;
        if (choice == 401)
            open_archive(s, std::move(paths.front()));
        else if (choice == 402)
            create_from(s, std::move(paths));
        return;
    }
    if (s.workspace.active().current.empty()) {
        create_from(s, std::move(paths));
        return;
    }
    std::vector<TASKDIALOG_BUTTON> buttons;
    if (singleFile)
        buttons.push_back({401, L"Open as archive"});
    buttons.push_back({402, L"Create a new archive"});
    if (s.workspace.active().parents.empty())
        buttons.push_back({403, L"Add to current archive"});
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = s.window.hwnd;
    cfg.pszWindowTitle = L"chaos.zip";
    cfg.pszMainInstruction = L"What should happen to the dropped files?";
    cfg.pButtons = buttons.data();
    cfg.cButtons = static_cast<UINT>(buttons.size());
    cfg.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    cfg.nDefaultButton = singleFile ? 401 : s.workspace.active().parents.empty() ? 403 : 402;
    int choice = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&cfg, &choice, nullptr, nullptr)))
        return;
    if (choice == 401)
        open_archive(s, std::move(paths.front()));
    else if (choice == 402)
        create_from(s, std::move(paths));
    else if (choice == 403)
        add_from(s, std::move(paths));
}
}
