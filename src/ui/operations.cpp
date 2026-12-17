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
    start(s, i18n::text(i18n::Text::reading_archive), [&s, path = std::move(path), format = std::move(format)] {
        load_pending(s, path, ReadOptions{.password = prompt_for(s.window.hwnd), .format = format});
        s.result.transition = PendingResult::Transition::normal;
    });
}
std::unique_ptr<TemporaryDirectory> temporary_directory() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw i18n::Error(i18n::Text::err_temp_id);
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, 40))
        throw i18n::Error(i18n::Text::err_temp_name);
    auto path = fs::temp_directory_path() / (std::wstring(L"chaoszip-") + name);
    auto result = std::make_unique<TemporaryDirectory>(fs::path{});
    if (!CreateDirectoryW(path.c_str(), nullptr))
        throw i18n::Error(i18n::Text::err_temp_create);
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
    if (s.busy || row.directory || !row.index || *row.index >= s.workspace.active().contents.entries().size())
        return;
    if (!nested &&
        i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::external_open_question),
                          i18n::text(i18n::Text::open_entry), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    auto relative = safe_relative(s.workspace.active().contents.entries()[*row.index].path);
    auto source = s.workspace.active().current;
    auto stamp = s.workspace.active().currentRevision;
    auto format = s.workspace.active().currentFormat;
    auto index = *row.index;
    start(s, nested ? i18n::text(i18n::Text::opening_nested) : i18n::text(i18n::Text::preparing_file),
          [&s, source, stamp, format, index, relative = std::move(relative), nested] {
              check_revision(stamp);
              auto temp = temporary_directory();
              const std::array chosen{index};
              chaoszip::extract(source, temp->path, s.task.progress(), Conflict::fail,
                                ReadOptions{.password = prompt_for(s.window.hwnd),
                                            .indices = chosen,
                                            .format = format,
                                            .restore_metadata = false});
              auto file = temp->path / relative;
              if (!fs::is_regular_file(file))
                  throw i18n::Error(i18n::Text::err_not_regular);
              if (s.task.progress().cancel)
                  throw i18n::Error(i18n::Text::cancelled);
              if (nested) {
                  load_pending(s, file, ReadOptions{.password = prompt_for(s.window.hwnd)});
                  s.result.transition = PendingResult::Transition::nested;
              } else {
                  if (s.workspace.active().parents.empty())
                      s.result.pendingExternalCopy = ExternalCopy{
                          source, file, stamp, index, s.workspace.active().contents.entries()[index].path, format};
                  s.result.pendingExternal = std::move(file);
              }
              s.result.pendingTemp = std::move(temp);
          });
}
void open_parent(State& s) {
    if (s.busy || s.workspace.active().parents.empty())
        return;
    auto parent = s.workspace.active().parents.back();
    start(s, i18n::text(i18n::Text::return_parent), [&s, parent = std::move(parent)] {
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
            i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::unused_volume),
                              i18n::text(i18n::Text::create_archive), MB_ICONINFORMATION);
            return;
        }
        if (i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::replace_archive),
                              i18n::text(i18n::Text::create_archive), MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        conflict = Conflict::replace;
    }
    start(s, i18n::text(i18n::Text::creating_archive),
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
    int replace = i18n::message_box(s.window.hwnd, i18n::text(i18n::Text::add_conflict),
                                    i18n::text(i18n::Text::add_archive), MB_YESNOCANCEL | MB_ICONQUESTION);
    if (replace == IDCANCEL)
        return;
    auto source = s.workspace.active().current;
    auto stamp = s.workspace.active().currentRevision;
    auto directory = s.workspace.active().directory;
    auto format = s.workspace.active().currentFormat;
    auto conflict = replace == IDYES ? Conflict::replace : Conflict::skip;
    start(s, i18n::text(i18n::Text::updating_archive),
          [&s, source, stamp, directory = std::move(directory), files = std::move(files), conflict,
           format = std::move(format)] {
              check_revision(stamp);
              auto password = operation_password(s.window.hwnd);
              chaoszip::edit(source, files, s.task.progress(),
                             EditOptions{.directory = directory,
                                         .conflict = conflict,
                                         .format = format,
                                         .password = password,
                                         .expected_revision = &stamp});
              load_pending(s, source, ReadOptions{.password = password, .format = format}, ViewPolicy::retain);
          });
}
void dropped(State& s, std::vector<fs::path> paths) {
    if (s.busy || paths.empty())
        return;
    const bool singleFile = paths.size() == 1 && fs::is_regular_file(paths.front());
    if (singleFile && s.workspace.active().current.empty()) {
        const TASKDIALOG_BUTTON buttons[] = {{401, i18n::text(i18n::Text::open_as_archive)},
                                             {402, i18n::text(i18n::Text::create_new_archive)}};
        TASKDIALOGCONFIG cfg{};
        cfg.cbSize = sizeof(cfg);
        cfg.hwndParent = s.window.hwnd;
        if (i18n::rtl())
            cfg.dwFlags = TDF_RTL_LAYOUT;
        cfg.pszWindowTitle = L"chaos.zip";
        cfg.pszMainInstruction = i18n::text(i18n::Text::drop_question);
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
        buttons.push_back({401, i18n::text(i18n::Text::open_as_archive)});
    buttons.push_back({402, i18n::text(i18n::Text::create_new_archive)});
    if (s.workspace.active().parents.empty())
        buttons.push_back({403, i18n::text(i18n::Text::add_current)});
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = s.window.hwnd;
    if (i18n::rtl())
        cfg.dwFlags = TDF_RTL_LAYOUT;
    cfg.pszWindowTitle = L"chaos.zip";
    cfg.pszMainInstruction = i18n::text(i18n::Text::drop_multiple_question);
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
