# Development batches

Related functionality is developed together rather than as separate planning,
scaffolding, UI-only and test-only phases. This is a working roadmap, not a
release or merge gate.

1. Archive operations: format handling, creation and extraction options,
   encryption/passwords, selected operations, updates, multi-volume handling,
   metadata and safe file semantics. This batch is underway: 7z/ZIP creation,
   password callbacks, compression levels, selected extraction and tests.
2. Native experience: directory navigation, tabs, search, sorting, selection,
   Fluent visuals, keyboard access, accessibility, DPI and background tasks.
3. Windows integration and distribution: associations, Explorer integration,
   native x64/ARM64 validation, portable packaging, licensing and release checks.

Use direct main commits with Conventional Commits. No PR or new branch is
required; CI does not upload/download Actions artifacts. C++26 and direct
official 7-Zip interfaces remain the baseline.
