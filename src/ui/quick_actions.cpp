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
    start(s, extracting ? i18n::text(i18n::Text::extracting_archive) : i18n::text(i18n::Text::creating_archive),
          [&s, request = std::move(request)] {
              auto path = model::quick_archive(request, s.task.progress(), prompt_for(s.window.hwnd));
              s.result.completionMessage = i18n::text(i18n::Text::completed_prefix) + path.native();
          });
}
}
