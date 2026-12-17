# chaos.zip

A native Windows 11 archive manager using the official 7-Zip engine directly.
Open, browse, and update supported archives; create archives in formats exposed by the loaded 7-Zip engine from selected
files or folders, choose compression level and encryption, extract selected entries or all into a user-selected directory, test integrity, and cancel background
operations. No bit7z, Windows App SDK, .NET, WebView2, or installed VC++ runtime.

## Build

Target Windows 11 25H2 (build 26200) or newer, x64 or ARM64. Use Visual Studio
with Desktop development with C++, a current Windows SDK, CMake 3.25+ and Git.
C++26 is the required language mode (MSVC /std:c++latest); use current compiler
and standard-library support, and prefer modern standard facilities where implemented.
C++26 is still a draft; no claim of full compiler conformance is made.
CI uses CMake 4.5.1, the current Windows runner toolchain and checkout v7.
CI builds and tests locally on the runner; no Actions artifacts are uploaded or downloaded.
The build fetches SHA-256-pinned official 7-Zip 26.06 source headers unless
SEVENZIP_SOURCE_DIR is supplied. Override SEVENZIP_SOURCE_URL and
SEVENZIP_SOURCE_SHA256 together for another matching official release. Obtain the corresponding official 7z.dll for
the target architecture from https://github.com/ip7z/7zip/releases/tag/26.06.

    cmake -S . -B build -A x64 -DSEVENZIP_DLL=C:/path/to/7z.dll
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

Use -A ARM64 for an ARM64 build. Run build/Release/chaos.zip.exe.
The DLL is loaded only from the executable directory with restricted dependency
search. The source and DLL must be from the same official release.

## Architecture

The root C++ namespace and CMake project are `chaoszip`; CMake targets are
`chaoszip`, `chaoszip_archive` and `chaoszip_tests`. The product and executable
retain their `chaos.zip` branding.

- Win32 window, native virtual ListView, Direct2D/DirectWrite header,
  owner-drawn command buttons, documented DWM attributes, system theme via
  Windows.UI.ViewManagement, native file dialogs, Per-Monitor V2 DPI.
- Official IInArchive/IOutArchive and stream/callback interfaces with RAII.
- Static MSVC CRT (/MT for Release); no third-party GUI or archive wrapper.
- Worker thread, atomic progress/cancellation, main-thread UI updates.
- Modern standard C++: ranges, span, concepts, format, source_location,
  move_only_function, bit_cast, and feature-tested newer facilities.

## Scope and safety

This is an initial implementation, not a production-hardened archiver. It
supports password prompts, 7z header encryption, ZIP AES-256 creation and compression levels.
Readable and writable format information is enumerated at runtime via GetNumberOfFormats,
GetHandlerProperty2 and interface probing. Creation offers all engine-advertised writers,
with handler defaults or a compression level when accepted. The engine enforces each
format's input rules (for example single-stream formats require one regular file).
Automatic opening prioritizes binary signatures (including multi-signatures and
nonzero signature offsets) exported by the loaded engine, followed by official
handler validation. Extensions break ties or assist signature-less formats;
upstream extension-only flags are honored. Search-capable handlers can discover
embedded archives without an application-defined scan limit. Pre-archive executable
handlers are deferred until embedded-archive discovery. This is a lightweight
integration of upstream metadata and handlers, not a full port of 7-Zip's CArc scanner. The open dialog also offers each readable format;
subsequent operations retain the detected or explicitly chosen handler.
Raw single-stream names fall back to the archive name. The volume callback supports
engine-requested sibling volume files; it refuses traversal and reparse targets.
Encryption creation options remain implemented for 7z and ZIP; arbitrary future writer
options are not inferred from the presence of ISetProperties.
It does not yet support editing format-specific multi-volume archives, multi-password archive updates,
or full filesystem metadata restoration. Ordinary standalone and generic numbered 7z/ZIP
archives can be updated through staged add, replace, skip and remove operations.
Embedded or trailing-data archives are not rewritten. The original is retained until
an update succeeds. Existing entries are copied by the engine, not unpacked to disk.
Passwords are not written to disk; they exist in process memory while in use.
Selected extraction and removal preserve engine indices across filtering and sorting.
The UI checks the size and last-write time of each opened physical archive file
before using the opened view; reopen if it changes externally. These checks are
not a filesystem transaction.
Selection is scoped to the displayed page; selecting a directory includes its descendants.
The UI uses a hierarchical virtual list, native controls, recursive folder search,
column sorting, and keyboard folder navigation; full Fluent styling,
high-contrast fidelity and visible client-area Mica require further work.

No arbitrary archive item-count or format detection scan limit is imposed.
The engine controls format detection; the virtual ListView pages large lists
without limiting archive contents. Item indices remain bounded by the official
7-Zip ABI and available memory.

Extraction refuses absolute/traversal/device/ADS paths, links reported by the
engine, and reparse points. Those features need dedicated safe implementations.
Existing directories are supported; the user chooses replace, skip, or rename for
conflicts. Creation supports recursive folders and explicit archive replacement.
Regular file output is staged beside its destination and published after success;
previously completed files may remain after a later error or cancellation.
No arbitrary decompression quota is imposed. Extraction is not race-proof
against hostile concurrent filesystem mutation. Cancellation is cooperative.

## Large files and resource management

Archive data uses 64-bit seek/size and bounded streaming calls; the full payload
is not buffered in application memory. Source-file reads and extraction writes
use sequential access hints; archive streams retain random seeking. Read/write
counters measure bytes transferred through the application streams (not physical
disk throughput); scanning can revisit bytes, so it reports bytes read rather than
an invented percentage. Coding progress comes from the handler. ETA is an
estimate, and is omitted when a total or rate is unavailable.

The UI shows throughput, available system RAM and destination free space when
known. Free-space information is advisory; there is no imposed capacity gate.
The create dialog exposes thread count and memory tuning for handlers accepting
upstream `mt` and `memuse` properties. Blank uses native engine defaults; the
optional adaptive budget samples currently available physical memory. An
explicit budget is passed unchanged. These are engine tuning options, not hard
process-memory ceilings; actual use is determined by the codec.

Listing, view filtering and sorting run on the worker with cooperative
cancellation. Metadata and browser rows still reside in memory; true on-demand
engine metadata paging is not implemented. Large-file tests build sparse TAR
fixtures with members larger than 4 GiB, 100 GiB and 1 TiB and extract a small
marker beyond each offset. This verifies real 64-bit seeking and selective
extraction, not full TiB compression/decompression throughput. Sparse tests
require a filesystem supporting Windows sparse files.

## Distribution

Distribute chaos.zip.exe beside the matching official 7z.dll. The engine is
not checked into this repository. Before distributing the DLL, include the
official license notices, LGPL and unRAR terms and satisfy corresponding
source and other applicable obligations. Official source:
https://github.com/ip7z/7zip/releases/tag/26.06. Preserve the repository LICENSE.

Build and test on real Windows 11 25H2/26H2 before release.

### Basic archive interactions

Native menus, context menus and keyboard shortcuts expose open/create/close,
refresh, add, rename, new folder, remove, extract selected/all, test, copy paths,
and properties. Mixed file/folder drag-and-drop offers create or add (and open
for a single file). Rename and empty-folder creation use staged 7z/ZIP updates;
implicit folder renames update all descendants. Generic numbered 7z/ZIP sets support the same editing commands; format-specific volume containers remain read-only for edits. No automatic execution of archive entries. Double-clicking a file offers opening a
separate temporary copy in the Windows associated application after confirmation.
Temporary external copies are marked with Internet-zone information when supported
and retained after launch (external applications may still use them). Use Edit → Write back last opened file after saving in the external application;
this explicitly replaces the original entry only if the archive revision is unchanged.
The temporary copy is retained; users may remove it when finished.
Open as nested archive uses a temporary copy and a read-only nested view; Up or
Close returns to the parent archive. Nested temporary directories are cleaned up
when leaving the nested view or on normal application exit.

Creation supplies source timestamps and attributes to handlers. Extraction restores
available timestamps and ordinary DOS read-only/hidden/archive attributes after
publishing files; newly created explicit directories are restored after descendants.
Existing directories and skipped files are not altered. Unsupported or failed
metadata restoration is reported as a warning, not a failed payload extraction.
ACLs, alternate streams and links are not restored. Temporary viewing copies omit
metadata restoration intentionally.

### Numbered volumes and compression methods

Create supports generic numbered splits (`archive.7z.001`, `.002`, ...), for any
writable format exposed by the engine. Specify bytes or a binary unit such as
`64MiB`. The first part is published last; existing numbered sets are not
replaced. Compression uses a staged full archive followed by streaming splitting,
so temporary disk use can approach twice the compressed size. Publishing a set
is not a filesystem transaction; partial publication is rolled back best-effort.
Open `.001` uses upstream Split's seekable stream and then probes the inner
format without writing a merged archive. Explicit Split opens the raw transport.
Format-specific multi-volume containers are handled only to the extent upstream
callbacks support them. Generic numbered 7z/ZIP sets can be edited in place. The GUI's
external-change check covers the primary file and every sibling volume actually
opened by the selected upstream handler. Archive properties report their combined
physical size. Unopened siblings (including newly added volumes) are not tracked;
reopen to discover them. This is not a filesystem transaction.
Edits use the same upstream writer as standalone archives, verify the logical
staged output, then split it using the first existing part's size. The set can
grow or shrink; obsolete parts are removed only after successful publication.
Original volumes are moved into a unique sibling recovery directory before
publishing the new first part last. Cancellation or a failed move rolls back
best-effort. If rollback is blocked, original files remain in the recovery
directory (`.chaoszip-*.tmp`); do not delete it until recovery is complete.
Unrelated numbered files are never overwritten. A process crash or concurrent
filesystem mutation is not transactionally recoverable by the app.
7z and ZIP accept optional upstream method strings (e.g. `LZMA2:d=16m` or
`Deflate`); 7z also exposes solid mode. Blank keeps engine defaults. The engine
validates codec options; this is not a separate codec or method whitelist.

### Appearance and fonts

View → Appearance configures interface, file-list, monospace and optional CJK
font families and independent point sizes. Font enumeration comes from the Windows
DirectWrite system collection; the monospace picker uses IsMonospacedFont.
Default UI: Segoe UI Variable (fallback Segoe UI); default monospace: Cascadia Mono
(fallback Consolas). No font files are distributed. The list, archive subtitle and
status/metrics use DirectWrite text layouts with Latin/digit ranges and CJK fallback.
Modes: proportional, OpenType tabular numerals (`tnum`, when the font supports it),
and Latin/digits monospace. The ligature switch controls standard, contextual and
discretionary ligatures and contextual alternates in these DirectWrite layouts.
Apply changes without restarting. Follow Windows accessibility text-size changes,
choose System/Light/Dark, and configure 6–72 pt and 50–300% UI scale. Toolbar
buttons wrap when needed; the list font controls row height. Extremely large sizes
may require a larger window; native menus and system dialogs retain OS styling.
Settings are stored in the unified UTF-8 `chaoszip.ini` beside the executable;
if that directory is read-only, settings apply for the session with a warning.

### Keyboard shortcuts

View → Keyboard shortcuts allows recording Ctrl/Shift/Alt and ordinary virtual
keys, clearing individual bindings, explicitly reassigning a conflicting chord,
restoring defaults, and applying changes immediately. Menu labels follow the
active bindings. The 33 commands use stable identifiers in the `[hotkeys]` section of
`chaoszip.ini` beside the executable. Text-editing shortcuts and IME
input retain priority; list-only commands are active in the archive list.
Windows-reserved shortcuts and global/background registration are not supported.
If the portable directory is read-only, changes apply for the current session.

### Portable configuration

One UTF-8 INI file, `chaoszip.ini`, stores `[appearance]` and `[hotkeys]`.
Settings changes merge their own section into the current configuration under a
session-local named mutex and use a shared atomic file replacement path. Missing files or sections use defaults; the
application creates the file on the first successful settings save.
Only the current UTF-8 INI layout is supported. This is a breaking configuration
reset: no previous formats are read, converted or removed automatically.
No persistent backup or separate per-feature config is created by normal saves.

### GUI screenshots

The [nightly build and GUI screenshots workflow](.github/workflows/screenshots.yml)
builds and runs the actual ARM64 application on Windows 11 25H2. It captures a
synthetic ZIP fixture in light and dark mode, plus the Appearance and Keyboard
shortcuts dialogs and a two-tab view. It also runs native ARM64 regression tests
and checks tab creation, switching and closing via the actual GUI. Images are committed to [screenshots/](screenshots/) on main;
no Actions Artifacts are used. The workflow runs daily at 05:00 UTC (`0 5 * * *`),
with optional manual dispatch. Source pushes and formatting do not trigger it.
A stale run does not overwrite newer source screenshots or nightly output.
Capture failures do not publish placeholder images. The runner must expose a
usable desktop/window capture surface; screenshots are not a GUI test suite.

### Code formatting

The [Code formatting workflow](.github/workflows/format.yml) automatically
formats tracked first-party C++ code with the pinned clang-format version
and commits changes to main. It can also be run manually from Actions.
See [C++ style](docs/cpp-style.md) for the shared formatting rules.

### Encrypted archive updates

Standalone and generic numbered 7z and ZIP archives can be edited using a single password. The engine
authenticates the original archive before updating and tests the staged result
before publishing it. Header encryption is preserved for 7z; new/replacement
nonempty payloads in encrypted archives are encrypted, with ZIP AES256 for new
ZIP payloads. Existing nonempty entries must retain their encryption flags.
Multi-password archives and encryption changes the engine cannot preserve are
not published. These checks require additional full decode passes for encrypted
updates. External writeback is explicit and applies to the last opened regular
file from an unchanged top-level archive; it is not automatic monitoring or a
persistent edit session. Nested and format-specific multi-volume edits remain unsupported.

### Tabs and process protection

With single-instance mode enabled, open or create another archive to add a tab;
Ctrl+T creates an empty tab,
Ctrl+Tab / Ctrl+Shift+Tab switch tabs, and Ctrl+Shift+W closes a tab (including
its nested views). Ctrl+W returns from a nested archive or closes a top-level tab.
Each tab owns its listing, current folder, search, sorting, page and nested temp
files. The worker is shared: tab switches wait for the current operation to end
or be cancelled. Reopen/refresh after external changes. File → Show archive in
Explorer selects the top-level archive without registering associations.

First-party binaries use stack cookies, CFG, DEP and high-entropy ASLR; x64
executables are marked CET shadow-stack compatible. Startup requests compatible
heap and DLL-search/ASLR mitigations and retains existing system policies.
These are exploit mitigations, not DRM or a guarantee against privileged memory
access. The upstream DLL is not rebuilt, and no policy explicitly bans debugging, accessibility tools,
child processes or unsigned official DLLs. CI prints PE load-config
metadata and runtime mitigation status; unsupported runtime policies are not a
startup gate. Optional Windows Shell integration is described below.

### Single instance / independent processes

View → Single instance (restart required) toggles the single-instance preference
(default off). Close all windows of this portable installation and relaunch to
apply a mode change. The setting is `[general]` / `single_instance=0` or `1`
in the same UTF-8 `chaoszip.ini`.

Off: launching an archive from Explorer or the command line starts an independent
process. File → Open (including drag/drop Open as archive) uses the empty startup
window for the first archive and launches a new process when an archive is already
open. Creating an archive from an occupied window also opens the result in a new
process; encrypted output may require entering its password again. Ctrl+T opens
a new window.

On: a session-local named mutex coordinates the primary instance per Windows user
and executable path. Subsequent launches forward absolute file paths (and an
optional explicit handler name) via WM_COPYDATA, acknowledge the request and exit.
The existing UI queues opens during active work or modal dialogs, then opens each
archive in its own tab. Empty launches activate the primary window. No passwords,
commands, persistent IPC files, global hooks or elevation bypasses are involved.
The normal Windows message-integrity rules remain in force. Unavailable or hung
receivers report an error rather than silently opening a duplicate. Independent
portable copies at different paths are not merged. The GUI workflow tests both
cross-process modes using a disposable installation and Unicode archive names.

### Human-readable sizes

Size and Packed columns use B, KiB, MiB, GiB, TiB, PiB or EiB automatically.
Binary multiples use one decimal; byte counts below 1024 remain integers.
Properties retains exact bytes alongside the readable size. Sorting and the
archive engine continue to use original 64-bit byte counts. Transfer rates,
free space and memory hints use the same unit conventions.

Click a file's Size or Packed cell to switch between IEC (1024, KiB/MiB/GiB)
and SI (1000, kB/MB/GB). All tabs in the current window share the preference,
and future instances load it from `[general] size_base` in `chaoszip.ini`.
Column headers indicate IEC/SI; header clicks still sort and file size cells
never launch the associated application on double-click. Folder sizes stay blank.
Properties retain exact bytes and rates/capacities follow the same preference.

### Native icons

The executable embeds an original multi-resolution archive-box icon (16–256 px)
for Explorer, title bar and taskbar. Archive list rows use Windows Shell file-type
and folder icons. Icons are resolved lazily by extension from synthetic names and
attributes, without extracting or opening archive contents. The native system
image list is borrowed, never destroyed; custom drawing scales the icon to the
current row height and DPI while retaining native text/image fallback.

### Source layout

See [Architecture](docs/architecture.md) for the source modules, target dependencies and regression test structure.

### Latest nightly

The daily workflow builds and tests x64 and ARM64 and captures the native GUI on Windows 11.
It publishes exactly one portable ZIP at `night/chaos.zip-nightly.zip`, containing both
architectures, notices and the corresponding official 7-Zip source. See [night/](night/)
after the first successful publication. The same path is replaced on subsequent successful
runs; dated folders, additional nightly packages, GitHub Releases and Actions Artifacts are
not created. Git history still retains previously committed snapshots. Failed or stale runs
leave the last successful snapshot intact.

### Explorer drag-out

Select archive files or folders and drag them from the file list to Explorer or
another application accepting CF_HDROP. The OLE transfer is copy-only. Data is
materialized on demand through the existing selected extraction engine into a
unique temporary directory, with password prompts, cancellation and progress.
Directory selections include their descendants; overlapping selections are
coalesced. No files are deleted from the source archive. Temporary data is owned
by the synchronous data object and removed when released. Targets that request
data during hover can initiate extraction before the mouse is released. This
implementation uses physical staged files rather than virtual streams and does
not negotiate asynchronous Shell data extraction. Large selections need temporary
disk space in addition to the destination. Shell decides destination conflicts.

### Optional Windows Shell integration

Open View → Windows Shell integration. Select extensions from the readable
formats reported by the installed 7-Zip engine and click Register selected.
This explicitly registers Open with chaos.zip and a classic Explorer context
menu verb (Windows 11: Show more options), using the current executable's full
path. Windows defaults opens the OS Default apps page; chaos.zip never assigns
itself as the default or edits UserChoice. Remove registration removes only
chaos.zip's ProgID, capabilities, named OpenWithProgids values and verb keys.
Windows may ask for another default if chaos.zip was the chosen handler.
Only one registration is maintained per user; moving the portable folder
requires registering the new path or removing the old registration. The app
itself remains portable and runs without registry changes unless requested.
Registry entries represent OS shell registration, not application preferences;
chaoszip.ini remains the sole configuration file. No elevation, background
service, COM shell extension, or packaged runtime is installed.

### Explorer quick actions

Re-register selected archive extensions to enable Extract here and Extract to folder
in the classic Windows context menu. The optional compression checkbox adds Compress
to 7z / ZIP for files and filesystem directories. These commands take one selected
item, start a separate progress window (even in single-instance browsing mode), and
use the existing engine, password prompts and cancellation. Extract here auto-renames
conflicting regular files; directory/file conflicts can fail. Extract to folder creates
a new sibling `<archive>.extracted` directory with a numeric suffix on collision.
Compression appends `.7z` or `.zip` to the source name and chooses an unused sibling
name without replacing existing archives. Failed/cancelled extraction may leave
completed output files. Re-register to change the context menus; removing registration
removes the quick actions as well. No additional configuration file or shell DLL.

### Languages / 國際化

Choose View → Language: Follow Windows or one of 20 embedded UI languages:

| Language | Tag | Direction |
| --- | --- | --- |
| English | `en-US` | LTR |
| 繁體中文 | `zh-Hant` | LTR |
| 日本語 | `ja-JP` | LTR |
| Español | `es-ES` | LTR |
| العربية | `ar-SA` | RTL |
| Français | `fr-FR` | LTR |
| Deutsch | `de-DE` | LTR |
| Português (Brasil) | `pt-BR` | LTR |
| Русский | `ru-RU` | LTR |
| 한국어 | `ko-KR` | LTR |
| Italiano | `it-IT` | LTR |
| Nederlands | `nl-NL` | LTR |
| Polski | `pl-PL` | LTR |
| Türkçe | `tr-TR` | LTR |
| हिन्दी | `hi-IN` | LTR |
| Bahasa Indonesia | `id-ID` | LTR |
| Tiếng Việt | `vi-VN` | LTR |
| ไทย | `th-TH` | LTR |
| עברית | `he-IL` | RTL |
| فارسی | `fa-IR` | RTL |

The preference is a stable BCP 47 tag or `system`
in `[general] language` in the sole `chaoszip.ini`. Restart all windows to apply.
Windows preferred UI languages are consulted in order; unsupported languages
fall back to English if no supported preferred language is found. Arabic, Hebrew and Persian mirror the main window,
native tabs, file list, menus and dialog templates, with RTL reading order. The
mirrored list uses native rendering to avoid mirrored Direct2D DC issues.
Archive names and paths are not rewritten. All first-party menus, controls, dialogs, operation
messages and shortcut labels use embedded translations. Windows-owned controls
use installed OS UI languages; low-level engine and OS error details remain
available in their original diagnostic language. Date/time follows Windows regional
settings. Archive paths, format names, configuration keys and IEC/SI symbols are
not translated. Re-register optional Explorer integration to update its labels.
No language files or runtime dependencies are required alongside the executable.

### Indexed archive browsing

Each open tab owns an immutable, case-sensitive normalized path index alongside
its original engine-order entry metadata. Opening or refreshing builds the index
on the existing cancellable background worker. Directory navigation skips entire
unexpanded subtrees; scoped recursive search, directory selections and directory
renames only traverse matching path ranges. Search remains ordinal
case-insensitive and engine indices, original names and extraction validation
remain unchanged. The index is released with its tab and replaced only when the
new listing is successfully built. Global recursive search still visits every
entry; there is no fixed entry-count limit imposed by the index.
