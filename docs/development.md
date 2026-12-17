# Development batches

Related functionality is developed together rather than as separate planning,
scaffolding, UI-only and test-only phases. This is a working roadmap, not a
release or merge gate.

1. Archive operations: format handling, creation and extraction options,
   encryption/passwords, selected operations, updates, multi-volume handling,
   metadata and safe file semantics. This batch is underway: 7z/ZIP creation,
   password callbacks, compression levels, selected extraction, staged
   7z/ZIP updates, dynamic upstream format discovery/creation, content-first detection and tests. Format-specific multi-volume and multi-password editing remain open.
2. Native experience: directory navigation, recursive search, sorting and selection
   are implemented in the current batch; remaining work includes tabs,
   Fluent visuals, keyboard access, accessibility, DPI and background tasks.
3. Windows integration and distribution: associations, Explorer integration,
   native x64/ARM64 validation, portable packaging, licensing and release checks.

Combine the related engine, UI, tests and documentation into a coherent feature
commit rather than committing each small edit independently.

Use direct main commits with Conventional Commits. No PR or new branch is
required; CI does not upload/download Actions artifacts. C++26 and direct
official 7-Zip interfaces remain the baseline.

Large-file batch: streaming cancellation and byte counters, advisory disk/RAM telemetry, engine-native resource options, background view construction, and sparse 64-bit seek regression tests. Full payload benchmarks, shared signature scanning, and on-demand metadata storage remain follow-up work. Generic numbered volume creation is implemented.

Prioritize complete everyday archive workflows before optional resource tuning,
advanced visualization or shell integration. Basic interactions batch: rename,
new folder, menus, keyboard shortcuts, properties, refresh/close, and mixed drag/drop.

Basic workflows continued: temporary file opening, nested read-only archive views,
parent navigation, timestamp and ordinary attribute preservation, regression tests.

Basic archive batch: generic numbered volume creation, upstream seekable split
reading, method strings and solid mode, roundtrip and conflict tests. Format-specific volume updates and Explorer drag-out remain follow-up work.

Appearance batch: installed fonts, independent point sizes, Latin/digit/CJK runs,
OpenType features, DPI/text-scale changes, theme preference, portable persistence
and parser/Unicode/configuration tests. Full native-dialog styling and visual
regression coverage remain follow-up work.

Keyboard shortcuts batch: single command catalog, configurable foreground chords,
conflict reassignment, native text editing priority, dynamic menu labels, portable
persistence and regression tests. Also fix the missing C++/WinRT Foundation
header required by the text-scale event delegate in the appearance batch.

Unify appearance and hotkey preferences under one portable UTF-8 INI and one
shared persistence API. Use the current configuration format only; missing
settings use defaults. Breaking changes do not require compatibility or conversion
layers during initial development. Test cross-section preservation and reset.

Archive editing batch: single-password 7z/ZIP updates, encrypted source and staged
result authentication, explicit entry replacement and external file writeback with
archive revision checks. Multi-password updates, format-specific volume updates, and shell
drag-out remain follow-up work.

Native workspace batch: independent archive tabs with nested temporary-file
ownership, configurable tab navigation and Explorer reveal. First-party memory
hardening uses MSVC stack cookies, CFG, NX/ASLR, x64 CET marking and compatible
Windows process policies. Explorer drag-out and association registration remain open.

Single-instance preference: installation/user/session-scoped rendezvous, path-only
open requests and deferred UI queue, independent process launching when disabled,
section-level config saves, startup and IPC serialization tests, and actual
cross-process GUI smoke tests. Mode changes require closing all instances first.

Native icon batch: embedded multi-resolution ICO and DPI-aware Shell file/folder
icons, lazily cached by extension, using synthetic paths and system image-list
ownership. GUI capture verifies the presence of executable and list icons.

Structural refactor: independent app, UI, archive, model, platform and settings modules; explicit per-module CMake targets and separate regression suites. Repair and split GUI capture tooling. See [Architecture](architecture.md).

Workspace/task refactor: single ownership of tab views in the model, explicit
load view policy, joined worker lifetime with exception_ptr and atomic completion,
separate pending results and transfer samples, and regression tests for selection,
cleanup, cancellation and restart. Queue GUI mouse down/up before awaiting results
so native ListView tracking cannot block the smoke-test sender.

UI composition batch: separate window handles, render resources, Shell icon cache,
and portable configuration session; split control creation and owner drawing out
of the message handler. GDI fonts use RAII, configuration writes have explicit
field mutations, and single-instance toggling is serialized across processes.

Shell integration: copy-only drag-out of selected archive entries, lazy staged
extraction, selection and safe path validation, progress/password/cancellation,
and independent CF_HDROP format and model tests. File associations and virtual
stream/async drag-out remain follow-up work.

Optional per-user Windows Shell registration: selected upstream extensions,
OpenWithProgids, static Explorer verb, RegisteredApplications/Capabilities,
Windows Default apps URI, relocation and removal, and isolated registry tests.

Explorer quick action batch: static single-selection Extract here / folder and optional
Compress 7z / ZIP, strict command-line parsing, collision-safe output selection,
existing task progress and password flow, registry and archive regression tests.

I18n batch: twenty embedded languages, including Arabic, Hebrew and Persian RTL;
stable message IDs in `src/i18n/messages.inc`, independent per-language catalogs,
a shared locale descriptor table, shared native dialog layout and locale headers,
Windows preferred-language negotiation, positional format placeholders, localized
validation errors and independently persisted language preference. Add translations
and native resource coverage when adding a locale. Keep diagnostic details and all
machine-readable keys independent of the UI locale. Native RTL window/dialog/menu
layout, bidi rendering and localized screenshot coverage. No legacy translation layer.

Multi-volume archive batch: generic numbered 7z/ZIP creation, upstream seekable
Split reading, physical revision tracking and aggregate size, ordinary and
single-password editing (add, replace, rename, remove and new folders), logical
staging, set growth/shrink, first-part-last publication and original-volume
rollback. The same editing commands and revision checks operate on standalone
and numbered archives. Tests cover raw/joined views, changed/missing parts,
locked-volume rollback, growth/shrink, payload roundtrip and encrypted edits.
Format-specific volume rewriting and multi-password editing remain open.

Indexed archive browsing batch: immutable per-tab path index, sorted ordinal
prefix ranges, subtree skipping in ordinary directory views, scoped recursive
search, indexed directory selection/rename and drag export, cancellation and
revision checks before publication. Original engine-order entries and indices
remain authoritative. Regression coverage includes 100,007 entries, overlapping
selections, path-prefix boundaries, explicit/implicit folders, case-distinct
names, mixed separators, cancellation and tab ownership. The index retains
normalized path strings in memory; deferred engine metadata and whole-archive
search acceleration are independent follow-up work.
