# ADR 0022: optional features, loader defaults and a symbol prefix for embedders (ROADMAP 13.3)

Status: accepted. ABI 0.18.0, additive only: three macro groups (`TESSERA_BUILD_FLAG_SYMBOL_PREFIX`, `TESSERA_BUILD_FLAG_PINNED_DEFAULTS`,
`TESSERA_FEATURE_*`) and one field, `TesseraBuildInfo::features`, which took 8 of the 48 reserved bytes (the struct stays 176 bytes).
Continues [ADR 0021](0021-build-configuration-and-build-info.md).

## Problem

After ADR 0021 an embedder could choose backends and ignore the environment, but not leave out the parts of the library they do not
ship, not fix the library a product loads, and not put a second copy of Tessera into a process that already has one.

## Decisions

1. **Optional features are compile-time switches that keep the entry point** (`TESSERA_WITH_POOL`, `_WINDOW_ATTACH`, `_DXGI`, `_TRACE`,
   `_QUIRKS`; `src/core/build_config.hpp`). The C API and the ABI check are the same in every configuration; a part that is missing
   answers `TESSERA_ERROR_UNSUPPORTED` (a function that returns a count returns 0). The question "is it in?" is asked of a function
   (`compiledFeatures()`), not a constant, so the compiler does not turn a deliberate early return into unreachable-code warnings.
   `tesseraGetBuildInfo().features` reports what is in. What each switch removes: the pool's code (POOL), `dxgi1_6.h` and the DXGI code
   (DXGI, Windows only), the recorder (TRACE: `traceAdd` and friends compile to nothing), the table of driver quirks (QUIRKS: it is empty,
   so no workaround applies). **WINDOW_ATTACH removes nothing from the binary**: it makes the four attach entry points refuse, which is
   the policy a product that never touches foreign windows wants; the backends' window code is untouched, because it is interleaved with
   the code every context needs.
2. **Loader defaults are string macros** (`TESSERA_DEFAULT_BACKENDS`, `_EGL_LIBRARY`, `_GLX_LIBRARY`, `_CGL_LIBRARY`). They take effect
   when the matching environment variable is not set, and always under `TESSERA_NO_ENV`, so a product can fix what its users'
   environment would otherwise choose. A library that is named and does not load is **not** replaced by the system's: pinning means the
   named file or nothing (the unavailable backend reports itself in the log and requests fall through to `UNSUPPORTED`). On Windows the
   path must still be absolute (ADR 0015) and may be written with forward slashes, which `DynamicLibrary::openPath` turns into
   backslashes: forward slashes are the only spelling that survives a command line unharmed, and `LoadLibraryEx` with the altered search
   flags wants backslashes. CMake refuses values that need escaping (quote, backslash, semicolon). `TESSERA_BUILD_FLAG_PINNED_DEFAULTS`
   marks such a build.
3. **The symbol prefix renames by the preprocessor** (`include/tessera/tessera_prefix.h`, 39 lines `#define tesseraX
   <prefix>tesseraX`, reached through `tessera_export.h`), so no source is edited and a program written against `tessera.h` compiles
   unchanged. `scripts/abi-check.py` checks that the list is exactly the declared functions (a missing line would export that function
   under the plain name) and, with `--lib <file> --prefix <p>`, that a built library exports exactly `<p>tessera*` and nothing under the
   plain names. Types and macros are not renamed: they are the same in every copy.
4. **Two static copies must also not share C++ symbols**, so a prefixed build renames the C++ namespace too. This is done on the compiler
   command line (`-Dtessera=<prefix>tessera`), not in a header: the first attempt put the macro in `tessera_export.h` and failed at
   once, because `quirks.hpp` and other internal headers open `namespace tessera` before they reach it. The header now refuses a prefixed
   build that lacks the definition. CMake adds it (`tessera-embed.cmake`, the root `CMakeLists.txt`).
5. **What the test found.** Four copies in one process (`prefix_four_copies`) found the one real collision: the Windows host window's class
   name was `TesseraHost_<module>_<counter>`, and the counter is per copy, so two copies in one executable both registered
   `..._0` and the second could not create a context. The counter's own address is now part of the name. The test was weakened once by a
   change meant to make it stricter (a probe context that consumed counter 0 before the other copies started); the version that stays
   keeps the first copy's context alive when the second starts, and fails when the fix is taken out (mutation-checked).
6. **A prefixed shared library gets a prefixed file name** (`acme_tessera.dll`, `libacme_tessera.so`), so that two can sit in one
   directory; the exports are checked as above (`prefix_shared_exports`). The root build caught itself out here once: its prefix
   definition was set before the variable it was appended to was overwritten, so a prefixed shared build exported the plain names. The
   check is what found it, which is why it exists.
7. **Linking modes.** Static into a program and static into a plugin with hidden symbols need nothing new. A static copy that is the C
   API of a shared library of the embedder's (an engine) needs `TESSERA_REEXPORT` (export attributes on a static build) and the archive
   linked whole; `tests/reexport` builds that and checks the exports. Not tried: Tessera as an object library inside an Android app's
   native library (13.7).

## Not done

- Removing the backends' window code for `TESSERA_WITH_WINDOW_ATTACH=0` (it is policy only).
- A switch for the CPU renderer's code (still `TESSERA_WITH_SOFTWARE` = registration only, ADR 0021).
- The prefix with the Java wrappers (the JNI glue calls the renamed functions, so a prefixed build of it is consistent, but no test builds it).
- macOS and BSD have run none of these tests.
