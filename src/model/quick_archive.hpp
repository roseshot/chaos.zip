#pragma once
#include "archive/archive.hpp"
#include "platform/shell_request.hpp"
namespace chaoszip::model {
// Never replace existing files. Returns the actual output path.
[[nodiscard]] fs::path quick_archive(const shell::QuickRequest&, Progress&, const PasswordPrompt& = {});
}
