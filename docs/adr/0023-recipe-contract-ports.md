# ADR 0023: building without CMake, the contract with the compiler, and ports (ROADMAP 13.2, 13.4, 13.5, 13.7)

Status: accepted. ABI unchanged (0.18.0). Continues [ADR 0021](0021-build-configuration-and-build-info.md) and [ADR 0022](0022-features-loader-defaults-symbol-prefix.md).

## Decisions

1. **The compiler lines are generated from the manifest and run by a test, not written in a document.** `cmake/build-recipe.py` reads
   `cmake/sources.json` and prints (or, with `--run`, executes) the commands for MSVC, gcc and clang. `tests/recipe/run.py` runs exactly
   those, with no CMake between, links the embed test's consumer against the result and runs it. A recipe that is only described goes stale;
   this one is the test. Argument lists, not shell strings: the same plan serves `--json` for people who port it to another build system.
2. **A unity build is one generated translation unit per component**, written next to the objects. It needed no source change: no two
   files of a component clash (tried on MSVC, gcc and clang before it was offered).
3. **Deterministic by flags, offline by a check.** Objects and library are byte-identical across two builds when the recipe passes `/Brepro`
   (MSVC), `ar rcsD` (GNU) or `libtool -D` (Apple); without `/Brepro` the MSVC objects differ, which the test shows. `scripts/check-offline.py`
   reads the build files and the sources instead of trying to observe "no network".
4. **RTTI is not required.** The backends downcast `ContextObject` to their own class eight times; they now compare a tag
   (`TESSERA_CONTEXT_CLASS_TAG`, `contextCast<T>`), so the library builds with `-fno-rtti` / `/GR-` (with C4541 an error: MSVC only warns about a
   `dynamic_cast` it cannot honour). **Exceptions stay required**: every entry point of the C API catches what the C++ inside throws; supporting
   `-fno-exceptions` would be a different library.
5. **The strict-warning sets are explicit lists, not `-Weverything`**, and every group left out has a reason in docs/sdk.md. Building them found the header's C
   casts (seen by every embedder using `-Wold-style-cast`; the macros and helpers now cast with `static_cast` under C++, spelled the same
   for C so the ABI baseline's macro text did not change) and an unbounded write in `keyOf` (`/analyze`).
6. **A "builds" row means compiled and linked, a "tested" row means run.** Windows x86 runs under a 64-bit Windows, so it is *tested* (the library
   builds and the consumer runs and reports `windows-x86`; no context is made). Other rows are *builds* or *untested*, and the CI jobs for
   them fail rather than skip when the tools are missing.
7. **A backend of your own is added without editing Tessera**: `TESSERA_EXTRA_BACKENDS_HEADER` names a header that declares
   `tessera::registerExtraBackends`, `TESSERA_EXTRA_SOURCES` the sources, `TESSERA_EXTRA_INCLUDE_DIRS` where to look. It is a C++ source
   interface, versioned separately (`TESSERA_BACKEND_API_VERSION`, 1), not exported from shared builds and free to change in any release;
   the header of the embedder starts with a `static_assert` on that number, so a mismatch is a compile error. This is the "backend hook only"
   answer to the owner decision in ROADMAP 13: no C++ extension surface is promised.
8. **The template is a complete backend, and the suite is public C.** `porting/null_backend/` implements the whole contract (ranking through
   the shared format code, strict and best-effort, flags, sharing, configs) with every platform call marked `PORT:`, and passes the
   conformance suite. `porting/conformance/tessera_conformance.c` uses only the public header, so a port can compile it against its own library;
   it writes JSON in the shape of `tessera-diag`. What it cannot check (the caller's native context surviving, rendering, the fault sweep)
   needs the platform's own API, and it says so in a skip instead of pretending. The suite was made to fail by a backend that returns the wrong
   error code (three checks fail) and one that lies about samples (one fails).
9. **An application's own native library is a normal use.** The Java loader already takes `-Dtessera.library.path`; the JNI glue is in the
   archive, and `java_jni_app_library` runs the Java self-test against a shared library built from that glue and a static Tessera. The FFM
   binding resolves the C API by name and so needs it re-exported (ADR 0022), which is not run.

## Not done

- macOS and BSD ran none of this; the CI jobs that would are written and had not run when this was written (see ROADMAP 13).
- No Gradle run: Android's `externalNativeBuild` drives the same CMake file, which is tested without Gradle.
- No Meson or Bazel snippet (`--json` is their input).
- Windows on ARM64 and Linux aarch64 are compiled and linked only.
