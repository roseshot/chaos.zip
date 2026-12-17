# C++ direction

C++26 is the project language baseline. Use the latest compiler mode and
standard library implementation; use standardized C++26 facilities as the
toolchain implements them. Prefer standard facilities over home-grown
abstractions, and prefer RAII, ownership-aware types, ranges, concepts,
value semantics and explicit error handling. Keep Win32 and 7-Zip ABI
boundaries native and compatible.

Use feature-test macros when an individual draft facility is not yet
implemented everywhere. Do not require experimental facilities merely
for their novelty, or introduce runtime dependencies, arbitrary product
limits, or lint/approval gates to enforce style.

Use C++23 facilities when the corresponding C++26 additions are not
available. Do not rewrite working code solely to claim a newer standard.

Use `chaoszip` as the root C++ namespace; nested namespaces use
`chaoszip::archive`, `chaoszip::ui`, or other appropriate component names.
Internal CMake identifiers use `chaoszip` (`chaoszip_archive`,
`chaoszip_tests`, `chaoszip::archive`, `chaoszip::app`). The public product
and executable remain `chaos.zip` and `chaos.zip.exe`.

## Formatting

The repository uses clang-format 23.1.8 with the root `.clang-format`
(LLVM-derived, four spaces, 120-column limit, latest C++ syntax). Keep
Win32, WinRT and 7-Zip include order and macro bodies unchanged. The
formatter does not insert/remove control-flow braces or rewrite qualifiers.
EditorConfig applies matching indentation, UTF-8 and LF to C++ files.

The independent Code formatting workflow runs on main source/header changes
or manual dispatch and formats tracked first-party C++ files in src/, tests/
and resources/. It creates one style commit only when formatting changes,
never force-pushes and does not require a PR or a formatting approval gate.
After an automatic formatting commit it dispatches native build and GUI
screenshot workflows for the formatted revision. Formatting is not a substitute
for compiler diagnostics, static analysis or code review.
