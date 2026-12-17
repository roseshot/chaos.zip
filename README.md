# chaos.zip

A native Windows 11 archive manager using the official 7-Zip engine directly.
Initial implementation: open and browse archives, create 7z archives from selected
regular files, extract into a new directory, test integrity, and cancel background
operations. No bit7z, Windows App SDK, .NET, WebView2, or installed VC++ runtime.

## Build

Target Windows 11 25H2 (build 26200) or newer, x64 or ARM64. Use Visual Studio
with Desktop development with C++, a current Windows SDK, CMake 3.25+ and Git.
The build fetches SHA-256-pinned official 7-Zip 26.05 source headers unless
SEVENZIP_SOURCE_DIR is supplied. Obtain the corresponding official 7z.dll for
the target architecture from https://github.com/ip7z/7zip/releases/tag/26.05.

    cmake -S . -B build -A x64 -DSEVENZIP_DLL=C:/path/to/7z.dll
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

Use -A ARM64 for an ARM64 build. Run build/Release/chaos.zip.exe.
The DLL is loaded only from the executable directory with restricted dependency
search. The source and DLL must be from the same official release.

## Architecture

- Win32 window, native virtual ListView, Direct2D/DirectWrite header,
  owner-drawn command buttons, documented DWM attributes, system theme via
  Windows.UI.ViewManagement, native file dialogs, Per-Monitor V2 DPI.
- Official IInArchive/IOutArchive and stream/callback interfaces with RAII.
- Static MSVC CRT (/MT for Release); no third-party GUI or archive wrapper.
- Worker thread, atomic progress/cancellation, main-thread UI updates.

## Scope and safety

This is an initial implementation, not a production-hardened archiver. It
does not yet support password prompts, encrypted headers, multi-volume archives,
recursive folder creation, in-place archive updates, configurable compression,
archive hierarchy navigation, shell registration, or file metadata restoration.
The UI uses a flat virtual list and native controls; full Fluent styling,
high-contrast fidelity and visible client-area Mica require further work.

Extraction refuses absolute/traversal/device/ADS paths, links reported by the
engine, reparse directories and overwrites. It creates a new output directory;
partial extraction may remain after errors or cancellation. It does not yet
implement decompression quotas or race-proof handle-relative extraction, so
do not use it on untrusted archives in hostile writable directories. Creation
never overwrites an existing file. Cancellation is cooperative.

## Distribution

Distribute chaos.zip.exe beside the matching official 7z.dll. The engine is
not checked into this repository. Before distributing the DLL, include the
official license notices, LGPL and unRAR terms and satisfy corresponding
source and other applicable obligations. Official source:
https://github.com/ip7z/7zip/releases/tag/26.05. Preserve the repository LICENSE.

Build and test on real Windows 11 25H2/26H2 before release.
