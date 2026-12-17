#include "ui/quick_actions.hpp"
#include "ui/state.hpp"
#include "ui/jobs.hpp"
#include "ui/dialogs.hpp"
#include "model/quick_archive.hpp"
#include <utility>
namespace chaoszip::ui {
void start_quick_action(State& s, shell::QuickRequest request) {
    using enum shell::QuickAction;
    const bool extracting = request.action == extract_here || request.action == extract_folder;
    start(s, extracting ? L"Extracting archive" : L"Creating archive", [&s, request = std::move(request)] {
        auto path = model::quick_archive(request, s.task.progress(), prompt_for(s.window.hwnd));
        s.result.completionMessage = L"Completed: " + path.native();
    });
}
}
