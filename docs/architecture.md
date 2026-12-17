# Architecture

chaos.zip is a native Windows desktop application using C++26 and the official
7-Zip engine. The product executable and portable configuration remain unchanged.

| Module | Responsibility | Dependencies |
| --- | --- | --- |
| app | Process startup, OS support, message loop | ui, platform |
| ui | Win32 window, rendering, dialogs, commands, workspace, jobs | model, settings, platform |
| model | Browser hierarchy, selection, display formatting | archive |
| archive | Engine API, discovery, streams, extraction, staged updates | official 7-Zip headers, Windows |
| settings | Appearance, hotkeys, unified INI | platform |
| platform | Instance routing and process hardening | Windows |

The UI's private State composes window resources, a model::Workspace, a model::Task, a PendingResult and transfer telemetry.
The workspace model owns all tab data and nested temporary directories; the UI workspace module projects it into native controls. Task owns worker lifetime, cancellation and exception capture; jobs owns UI start/completion and progress,
operations coordinates archive actions, commands routes menu/shortcut actions,
and presentation/file_list owns drawing and icon lookup. Window dispatches
messages; modal dialogs have separate implementations. The engine does not
depend on the GUI, and no upstream SDK header leaks into its public archive.hpp.
engine_internal.hpp is private; the upstream COM GUIDs are instantiated only
in guids.cpp. The public API is in archive/archive.hpp.

CMake uses explicit source lists and target dependencies, not file globs.
Compiler options and pinned upstream acquisition live in cmake/. Test driver
dispatches independent preferences, safe path/browser, workspace/task lifecycle, archive roundtrip and sparse large-file suites.
GUI capture is split into PowerShell orchestration, capture helpers, smoke
tests and a native C# interop source; C# is used only in CI, never in the app.
No installed runtime, new service, registry configuration, compatibility layer,
or new release/merge gate is introduced by the reorganization.

The window's child handles and attached menu are borrowed via WindowControls;
control creation validates handles before presenting the workspace. RenderResources
owns Direct2D/DirectWrite objects and RAII GDI fonts, and invalidates device targets
on DPI changes. FileIcons owns only its extension cache, not the shared system
image list. Window messages delegate control construction and owner drawing.
config::Session owns the in-memory settings
snapshot and portable path, with const reads and explicit mutations. Field saves
merge under the existing interprocess lock; toggling single-instance preference
reads and writes under one lock. The active IPC mode still changes on restart.

The text-render module takes RenderResources and appearance preferences, not the
full UI State. Font discovery, fallback and text layout are independent of the
workspace, configuration storage and job controller.

Shell transfer separates the selection-only export plan (model/export), native
OLE CF_HDROP packaging and copy-only drag source (platform/file_drag), and
GUI-mediated extraction (ui/drag_out). The OLE object retains the staged data
and never advertises asynchronous transfer or move semantics.

Optional Shell association management lives in platform/associations and the
UI shell_settings dialog. Registration reads upstream format extensions, writes
only namespaced HKCU metadata and never edits system defaults. Isolated tests
use a temporary registry root to verify update/removal and preservation of
unrelated handlers. GUI capture opens the dialog without applying changes.

Explorer quick actions use a separate explicit startup request (platform/shell_request),
model/quick_archive for non-overwriting output selection and engine invocation, and
ui/quick_actions for the existing worker/progress/password flow. Quick jobs do not
travel through the file-open IPC channel.

Internationalization: `src/i18n` owns stable typed message IDs, positional
format arguments, language negotiation, localized validation errors and native
dialog selection. `resources/dialogs.rcinc` is one shared dialog layout compiled
with twenty locale-specific resource catalogs. `src/i18n/locales.inc` drives tags,
menu choices, native resource IDs, direction and screenshot enumeration.
Independent message catalogs preserve the same stable message IDs. Arabic,
Hebrew and Persian use mirrored native window
and dialog geometry, native ListView rendering and DirectWrite RTL text. The selected UI language is fixed
for each running instance; the config session persists only its language tag.
Archive/model identifiers, paths, IPC and keyboard bindings remain invariant.
Tests enumerate the actual executable's dialog languages and check placeholders
across all messages; the nightly GUI capture verifies localized dialog captions.

Archive listings carry the physical revision of the successful engine session:
the primary file and sibling streams from the selected handler and optional
Split transport. The workspace and external-copy records own that same revision;
existing view checks compare its file sizes and timestamps, and Properties
reports the combined physical size. No guessed volume sequence is enumerated.

Numbered 7z/ZIP updates use the upstream inner writer over Split's joined
seekable input, one logical staged archive and the same streaming volume
staging used for creation. The archive module owns revision validation;
UI edits pass their open-view revision to the writer. Publication withdraws
the old entry point, retains original files in a sibling recovery directory,
and publishes the new entry point last. Rollback restores originals on failure;
this is not a multi-file filesystem transaction.

Archive view indexing: `ArchiveIndex` owns the engine-order entries, normalized
paths and sorted engine-index permutation. Ordinal prefix ranges use binary
search; non-search browsing jumps over collapsed directory subtrees. Scoped
search, selection, rename and export share the same immutable index. Workers
build it with the listing, recheck the physical revision, and publish it together
with the new rows after join. Each tab owns its index independently; no cached
views refer to a movable entry buffer. Index construction adds O(n) storage and
O(n log n) sorting, while directory browsing no longer scans unrelated subtrees.
