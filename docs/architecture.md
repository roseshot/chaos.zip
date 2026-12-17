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
