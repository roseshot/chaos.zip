#pragma once
#include <Windows.h>
#include <oleidl.h>
#include <filesystem>
#include <functional>
#include <span>
#include <vector>

namespace chaoszip::shell {
using Paths = std::vector<std::filesystem::path>;
using Materialize = std::function<Paths()>;
// Ownership of a successful HGLOBAL is transferred to the caller.
[[nodiscard]] HGLOBAL file_drop_handle(std::span<const std::filesystem::path> paths);
// A synchronous, copy-only data object. It renders CF_HDROP lazily and caches
// the returned paths. The callback's captures own the staging files.
[[nodiscard]] HRESULT make_file_data(Materialize, IDataObject** out) noexcept;
[[nodiscard]] HRESULT drag_copy(IDataObject*, DWORD* effect, std::function<bool()> cancelled = {}) noexcept;
}
