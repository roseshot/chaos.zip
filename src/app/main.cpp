#include "ui/window.hpp"
#include "ui/quick_actions.hpp"
#include "platform/security.hpp"
#include "ui/commands.hpp"
#include "dialogs.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winternl.h>
#include <shellapi.h>
#include <ole2.h>
#include <utility>

namespace chaoszip::ui {
namespace {
bool supported() {
    using Fn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    RTL_OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    return fn && fn(&v) == 0 && v.dwMajorVersion >= 10 && v.dwBuildNumber >= 26200;
}
}
int run(HINSTANCE instance, int show) {
    // Configure protection before loading the archive engine or opening user files.
    (void)chaoszip::security::harden_process();
    i18n::initialize(i18n::Preference::system);
    if (!supported()) {
        i18n::message_box(nullptr, i18n::text(i18n::Text::unsupported_os), L"chaos.zip", MB_ICONERROR);
        return 1;
    }
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (...) {
        return 1;
    }
    if (FAILED(OleInitialize(nullptr)))
        return 1;
    struct OleLifetime {
        ~OleLifetime() {
            OleUninitialize();
        }
    } ole;
    INITCOMMONCONTROLSEX cc{sizeof(cc),
                            ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_TAB_CLASSES};
    InitCommonControlsEx(&cc);
    State s;
    try {
        std::wstring path(32768, L'\0');
        auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length && length < path.size()) {
            path.resize(length);
            s.executable = fs::path(path);
            s.settings.open(s.executable.parent_path() / cfg::filename);
        }
    } catch (const std::exception& e) {
        i18n::message_box(nullptr, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        return 1;
    }
    i18n::initialize(s.settings.values().language);
    s.message = i18n::text(i18n::Text::welcome);
    inst::Request request;
    std::optional<shell::QuickRequest> quick;
    try {
        if (s.executable.empty())
            throw std::runtime_error("Cannot locate executable");
        quick = shell::startup_quick();
        if (!quick)
            request = startup_request();
        s.singleInstance = !quick && s.settings.values().single_instance;
        if (s.singleInstance) {
            s.coordinator = std::make_unique<inst::Coordinator>(inst::scope(s.executable));
            if (!s.coordinator->acquire_or_forward(request, s.executable))
                return 0;
        }
    } catch (const std::exception& e) {
        i18n::message_box(nullptr, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        return 1;
    }
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.lpfnWndProc = wnd;
    wc.lpszClassName = L"chaoszip.Main";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_CHAOSZIP));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm =
        reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_CHAOSZIP), IMAGE_ICON,
                                           GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!RegisterClassExW(&wc))
        return 1;
    const DWORD ex = i18n::rtl() ? WS_EX_LAYOUTRTL | WS_EX_NOINHERITLAYOUT | WS_EX_RTLREADING : 0;
    HWND hwnd = CreateWindowExW(ex, wc.lpszClassName, L"chaos.zip", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 900, 620, nullptr, nullptr, instance, &s);
    if (!hwnd)
        return 1;
    try {
        if (s.coordinator)
            s.coordinator->publish(hwnd);
    } catch (const std::exception& e) {
        i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }
    winrt::Windows::UI::ViewManagement::UISettings settings{nullptr};
    winrt::event_token textToken{};
    bool subscribed = false;
    try {
        settings = winrt::Windows::UI::ViewManagement::UISettings();
        textToken = settings.TextScaleFactorChanged(
            [hwnd](auto const&, auto const&) { PostMessageW(hwnd, textScaleChanged, 0, 0); });
        subscribed = true;
    } catch (...) {
    }
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    if (s.settings.load_failed())
        i18n::message_box(hwnd, i18n::text(i18n::Text::config_load_failed), i18n::text(i18n::Text::config_title),
                          MB_ICONWARNING);
    if (quick) {
        try {
            start_quick_action(s, std::move(*quick));
        } catch (const std::exception& e) {
            i18n::message_box(hwnd, i18n::error_text(e).c_str(), L"chaos.zip", MB_ICONERROR);
        }
    }
    if (!request.paths.empty()) {
        s.openRequests.push_back(std::move(request));
        if (!SetTimer(hwnd, 3, 150, nullptr)) {
            i18n::message_box(hwnd, i18n::text(i18n::Text::queue_failed), L"chaos.zip", MB_ICONERROR);
            DestroyWindow(hwnd);
            return 1;
        }
    }
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (dispatch_shortcut(s, msg))
            continue;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    // An unexpected message-loop exit must still service synchronous password
    // callbacks while cancelling, before destroying the captured state.
    if (s.task.running()) {
        s.task.cancel();
        while (!s.task.ready()) {
            MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
            MSG sent{};
            PeekMessageW(&sent, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        (void)s.task.join();
    }
    if (subscribed)
        try {
            settings.TextScaleFactorChanged(textToken);
        } catch (...) {
        }
    return static_cast<int>(msg.wParam);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    return chaoszip::ui::run(instance, show);
}
