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
