# Building Tessera from source inside your own project

This page is for people who want to compile Tessera's **source** into their own product, for the platforms they support,
instead of shipping our prebuilt library. It describes what exists and how each part is tested (ROADMAP Phase 13); what is
not done is said in "What works now, and what does not". Adding a platform or a backend of your own: [porting.md](porting.md).

Tessera has no third-party dependencies. GL, EGL, X11 and CGL are loaded at run time, so you need no GL or X11 development
packages. The link-time needs are `gdi32` and `user32` on Windows, and `dl` and the thread library on Linux and macOS.
You need a C++17 compiler (the public header is plain C99).

## What is public

Only `modules/context/include/tessera/` is public (`tessera.h`, `tessera_export.h`). Everything under `src/` is private and may change in
any release. The C ABI is described in [abi-policy.md](abi-policy.md).

## The list of source files

`modules/context/cmake/sources.json` is the one list of files. `modules/context/CMakeLists.txt`, `modules/context/cmake/tessera-embed.cmake` and
`scripts/check-sources.py` all read it; nothing else lists files. It groups them into components (`core`, `wgl`, `glx`, `egl`,
`cross_api`, `cgl`) and says which platforms each one is built for:

| Component | Built when | Contains |
|---|---|---|
| `core` | always | handle table, runtime, config negotiation, quirks, shared helpers, the backend registry |
| `wgl` | Windows | WGL backend, the window host thread, adapter (DXGI) lookup |
| `egl` | Windows, Linux/BSD | EGL backend (on Windows: ANGLE and the software backend) |
| `glx` | Linux/BSD (`UNIX AND NOT APPLE`) | GLX backend |
| `cross_api` | Linux/BSD | saving and releasing the other API's current context when GLX and EGL share a process |
| `cgl` | macOS | CGL backend (compiled on every platform for the tests, linked on Apple only) |

`ctest -R sources_check` fails if a file under `src/` or `include/` is missing from the manifest, a listed file does not
exist, a compile unit is filed as a header (or the reverse), or a quoted `#include` points at something not listed.
`python scripts/check-sources.py --list` prints the compile units for the current platform (add `--when windows|unix|apple`),
which is what a build system other than CMake needs to compile.

## Ways to bring it into your build

**As a subdirectory** (`add_subdirectory`, or `FetchContent`):

```cmake
add_subdirectory(third_party/tessera)          # a directory you vendored
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

```cmake
include(FetchContent)                          # a release download: the source archive is the URL
FetchContent_Declare(tessera URL https://example.com/tessera-0.18.0-sdk-src.zip URL_HASH SHA256=<the .sha256 next to it>)
FetchContent_MakeAvailable(tessera)
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

(`scripts/sdk-smoke.py` runs the second one with the archive as the URL, and `ctest -R recipe_fetchcontent` with a checkout;
the archive unpacks into one top-level directory, which FetchContent strips.)

When Tessera is not the top-level project it changes nothing of yours: no tests, no `tessera-diag`, no install rules,
no CPack, no `BUILD_TESTING` cache entry, and it follows your `BUILD_SHARED_LIBS` (static if you set nothing). Switches, if
you want any of that: `TESSERA_BUILD_SHARED`, `TESSERA_BUILD_TESTS`, `TESSERA_BUILD_TOOLS`, `TESSERA_INSTALL`.

**Source only, as a single static library** (`include()`):

```cmake
project(my_app C CXX)
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

This builds only the library from the manifest. No options are read except `TESSERA_EMBED_WARNINGS=ON` (use Tessera's own
warning flags; default off so your build log stays yours).

**With no CMake at all**: `python modules/context/cmake/build-recipe.py` reads the manifest and prints the exact compiler lines for MSVC, gcc or clang
(see "Without CMake" below).

In the CMake cases Tessera's language level (C++17), PIC and hidden-symbol settings are properties of Tessera's own targets.
Your `CMAKE_CXX_STANDARD`, `CMAKE_POSITION_INDEPENDENT_CODE` and visibility settings are neither read nor changed, and your
own targets keep them. `ctest -R embed_` proves this with a stand-in parent project (C++20, default visibility, no CTest)
for both ways, including that `cmake --install` of the parent installs nothing of Tessera's, and links and runs a plain C
consumer.

## What works now, and what does not

Works and is tested (a recorded run, here, with the tests named in each section): Windows x64 (MSVC) and Linux x64 (gcc, and clang for the
no-CMake recipe), through the CMake entry points, the no-CMake recipe and the archive. Targets and what each is: "Targets", below.

**Not done**: macOS and the BSDs have not run these entry points, the archive or the recipe (the normal build runs in CI on macOS);
the CI jobs that were added for this (`sdk-smoke`, the recipe and strict jobs, the cross-compile jobs) are described in
ROADMAP.md (in the repository) with what each has and has not shown; MinGW-w64, FreeBSD and the Android NDK are untested; the
window code of the backends is not removable by `TESSERA_WITH_WINDOW_ATTACH=0` (it only makes the entry points refuse); the Java FFM binding
needs the C API re-exported from an application's own library (the JNI binding does not); Meson and Bazel snippets are not provided
(the recipe's `--json` gives their input, and nobody has asked).

## Choosing what is built

By default Tessera builds the backends its platform has. Turn one off and its source is not compiled; the C API stays the same, and
a request only that backend could serve fails with `UNSUPPORTED`.

| Switch (CMake option or variable; `-D` for a hand-written build) | Default |
|---|---|
| `TESSERA_WITH_WGL` | Windows |
| `TESSERA_WITH_GLX` | Linux/BSD |
| `TESSERA_WITH_EGL` | Windows (ANGLE and the CPU renderer), Linux/BSD |
| `TESSERA_WITH_CGL` | macOS |
| `TESSERA_WITH_SOFTWARE` (the CPU renderer, reached through EGL; registration only) | on wherever EGL is on |
| `TESSERA_NO_ENV` | off: no `TESSERA_*` environment variable has any effect when on ([environment.md](environment.md)) |

```cmake
set(TESSERA_WITH_GLX OFF)                 # a product that only ever runs on Wayland/EGL, say
set(TESSERA_NO_ENV ON)
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
```

`tesseraGetBuildInfo()` (and `tessera-diag`) says what a given library contains: the backends, the optional features, whether the
environment is ignored, whether it carries a symbol prefix or compiled-in defaults, the compiler, the C++ standard, the target. With
every backend off the library still builds, initialises and answers; it just cannot serve a request. Tessera's own tests assume the
defaults, so the root CMake refuses `TESSERA_BUILD_TESTS=ON` together with a non-default switch. Background and what is not done:
[ADR 0021](adr/0021-build-configuration-and-build-info.md), [ADR 0022](adr/0022-features-loader-defaults-symbol-prefix.md) and
[ADR 0023](adr/0023-recipe-contract-ports.md) (the recipe, the compiler contract, ports).

### Optional features

Parts of the library that you can leave out. Each keeps its entry points (the C API and the ABI check do not change); an entry point of
a part that is missing returns `TESSERA_ERROR_UNSUPPORTED` (a function that returns a count returns 0). `tesseraGetBuildInfo().features`
(`TESSERA_FEATURE_*`) says which parts a library has.

| Switch | Default | What leaving it out does |
|---|---|---|
| `TESSERA_WITH_POOL` | on | no pre-warmed contexts: `tesseraPrewarmContexts` and `tesseraPoolTopUp` fail, the pool's code is not built |
| `TESSERA_WITH_WINDOW_ATTACH` | on | `tesseraCreateContextForWindow`, `...ForNativeWindow`, `tesseraChooseWindowFormat`, `tesseraResizeWindow` fail. A policy switch: the backends' window code is still compiled |
| `TESSERA_WITH_DXGI` | on (Windows only) | no adapter list or choice through DXGI on WGL; `dxgi1_6.h` is not needed to build |
| `TESSERA_WITH_TRACE` | on | `tesseraGetAttempts` fails and nothing is recorded |
| `TESSERA_WITH_QUIRKS` | on | the driver quirk table is empty: no workaround for a known driver bug ever applies (see [quirks.md](quirks.md)) |

### Loader defaults

What the environment would otherwise choose can be fixed when you build. A default applies when the matching environment variable is
not set, and always with `TESSERA_NO_ENV`. They are strings; write paths with forward slashes (Tessera turns them into backslashes
where Windows wants them).

| Setting | Replaces | Notes |
|---|---|---|
| `TESSERA_DEFAULT_BACKENDS` | `TESSERA_BACKEND` | a list such as `egl` or `wgl,software` (on Windows `egl` is only reachable by name, so a vendored ANGLE needs this) |
| `TESSERA_DEFAULT_EGL_LIBRARY` | `TESSERA_EGL_LIBRARY` | the libEGL to load (a vendored ANGLE or Mesa). Windows: an absolute path, as always ([ADR 0015](adr/0015-loader-policy-and-software-backend.md)) |
| `TESSERA_DEFAULT_GLX_LIBRARY` | `libGL.so.1`, then `libGLX.so.0` | the libGL of the GLX backend |
| `TESSERA_DEFAULT_CGL_LIBRARY` | the OpenGL framework | the library of the CGL backend |

A named library that cannot be loaded is **not** replaced by the system's: the backend is unavailable, which is what pinning means.
`TESSERA_BUILD_FLAG_PINNED_DEFAULTS` marks a library that has any of these.

```cmake
set(TESSERA_NO_ENV ON)
set(TESSERA_DEFAULT_BACKENDS egl)
set(TESSERA_DEFAULT_EGL_LIBRARY "${CMAKE_CURRENT_LIST_DIR}/angle/libEGL.dll")  # absolute, forward slashes
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
```

### Symbol prefix: two copies in one process

`TESSERA_SYMBOL_PREFIX=acme_` renames every exported function (`acme_tesseraInit`, `acme_tesseraCreateContext`, ...), and the library's C++
namespace with it, so a copy of yours can live next to a host application's own copy, a plugin's, or the shared library a Java binding
loads. Types and macros are not renamed. The code that uses a prefixed copy is compiled with the same definition (the CMake target
passes it on: `TESSERA_SYMBOL_PREFIX` is a public compile definition), and the header does the rest, so no source changes:

```cmake
set(TESSERA_EMBED_TARGET tessera_mine)         # a name of your own, so that two copies can coexist in one project
set(TESSERA_SYMBOL_PREFIX acme_)
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
target_link_libraries(my_app PRIVATE Tessera::tessera_mine)
```

With the root `CMakeLists.txt`, `-DTESSERA_SYMBOL_PREFIX=acme_` also names the shared library `acme_tessera` (`acme_tessera.dll`,
`libacme_tessera.so`), so two can sit in one directory. A hand-written build passes `-DTESSERA_SYMBOL_PREFIX=acme_` **and**
`-Dtessera=acme_tessera` (the C++ namespace; the header stops the build if it is missing) when it compiles Tessera, and the first only
when it compiles code that uses it. `TesseraBuildInfo::flags` says `TESSERA_BUILD_FLAG_SYMBOL_PREFIX`.

What stays per copy and what two copies still share: each copy has its own handle table, last-error text, log callback, pool, backends
and window-host thread (its window classes carry a name unique to the copy). They share what belongs to the operating system: the one
native current context of a thread (a copy saves and restores whoever had it, as Tessera always does), the X display server and the
driver's own state. Tested (`prefix_four_copies`): an unprefixed copy and three prefixed ones in one process, three static in the
executable and one inside a plugin library, each initialising, logging, failing and making contexts independently, with another copy's
context current. It found one real collision on the way: the Windows window-class name was unique per process, not per copy.

### Linking modes

All three are built by CI, from this checkout and from the archive:

1. **Static into a program** (`modules/context/tests/embed`, the default of `tessera-embed.cmake`): the C API is not exported; hidden symbols.
2. **Static into a shared library of yours, nothing exported** (`modules/context/tests/prefix`, the plugin): the library's symbols are hidden, so another
   copy in the program does not see them even without a prefix; use a prefix when the symbols are visible.
3. **Static into a shared library that offers the C API itself** (`modules/context/tests/reexport`): set `TESSERA_EMBED_REEXPORT` (it defines
   `TESSERA_REEXPORT`), and link the archive **whole** (`/WHOLEARCHIVE:<lib>` on MSVC, `-Wl,--whole-archive` with GNU ld and lld,
   `-Wl,-force_load,<lib>` on Apple): a static archive only contributes the members something refers to, and an API meant for other
   people is referred to by nobody inside the library. The test checks that the library's exports are exactly the header's functions.
   Programs that use that library see the plain header.

## Without CMake

`python modules/context/cmake/build-recipe.py` (Python 3.8+, nothing else) reads `modules/context/cmake/sources.json` and prints the commands that build the library;
`--run` executes them, `--json` prints them as data (every command as an argument list, plus what a program that uses the library needs:
include directory, definitions, libraries), `--unity` builds one generated translation unit per component instead of one per file.

```sh
python modules/context/cmake/build-recipe.py --compiler gcc                      # prints: g++ -std=c++17 -O2 -fPIC -fvisibility=hidden ... -c modules/context/src/core/api.cpp -o ...
python modules/context/cmake/build-recipe.py --compiler clang --kind shared --run --out build-tessera
python modules/context/cmake/build-recipe.py --compiler msvc --define TESSERA_WITH_EGL=0 --define TESSERA_NO_ENV --run
python modules/context/cmake/build-recipe.py --compiler gcc --cxx aarch64-linux-gnu-g++ --ar aarch64-linux-gnu-ar --target linux --run     # a cross build
```

The flags are the ones CMake gives Tessera's targets: `-std=c++17 -O2 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden` (GNU, Clang),
`/std:c++17 /EHsc /utf-8 /permissive- /O2 /MD` (MSVC), the definitions `TESSERA_BUILDING` and (static) `TESSERA_STATIC`, include directories
`include` and `src`. A program that uses the static library compiles with `TESSERA_STATIC` and links the library plus `-lstdc++ -ldl -pthread`
(Linux), `-lc++` (macOS) or `gdi32.lib user32.lib` (Windows); MSVC code must use the same runtime (`/MD`). `--define` takes any switch of this
page, string literals with their quotes (`--define 'TESSERA_DEFAULT_BACKENDS="egl"'`).

Tested, by running exactly these lines and linking the embed test's consumer against the result (`ctest -R recipe_`, and `sdk-smoke.py` from the
archive): static, shared, unity, a configuration with a backend left out and `TESSERA_NO_ENV`, without RTTI, and under the strict warning sets
below, on MSVC (x64, x86; ARM64 built and linked only) and on gcc 11 and clang 14 on Linux (aarch64 built and linked only). The unity build needed
no source change: no two files of a component clash.

**Offline, and the same every time.** The library build fetches nothing and generates nothing: `scripts/check-offline.py` (ctest `offline_check`) fails
on `FetchContent`, `ExternalProject`, `file(DOWNLOAD)`, `execute_process`, `add_custom_command`, `configure_file`, `try_compile` or any `find_package`
other than Threads (and Java, only for the optional Java bindings) in the build files, and on `__DATE__`, `__TIME__` or `__TIMESTAMP__` in the
source. Two builds of the same source give the same object files and library, byte for byte (`--deterministic` in the recipe tests: gcc and clang
as they are, MSVC with `/Brepro`, which the recipe passes; with the flag taken out the MSVC objects differ).

## The source archive

`python scripts/make-sdk.py` builds `tessera-<version>-sdk-src.zip` and `.tar.gz` (one top-level directory), a CycloneDX SBOM
(`.cdx.json`), and a `.sha256` file; release builds use `--ref <tag>` so the archive is exactly what was committed, and
`--previous <older archive>` also writes a page of what changed for embedders. It holds the files of `modules/context/cmake/sources.json`, the
CMake that reads them, `modules/context/cmake/build-recipe.py`, the licence files, this page and the pages it links to, the porting kit (`modules/context/porting/`: the
template backend and the conformance suite, with `docs/porting.md`), the optional JNI glue (`bindings/java/src/jni/tessera_jni.cpp`), a
`README.md` and `tessera-sdk.json` (version, ABI, commit, components, every file with its SHA-256). It holds no binary: the generator refuses
any file with a NUL byte or one that the manifest does not list. Tests, `tessera-diag` and the Java classes are not in it (they live in the
full repository, as the release jar does).

Other modules (docs/engine-plan.md): `make-sdk.py --modules math` (or `math,context`) exports those modules and what they depend on, named `tessera-sdk-<modules>-src`, with a README and `tessera-sdk.json` that list each module's version and ABI. The module descriptions are `modules/*/module.json`; `scripts/check-modules.py` checks them, and `scripts/module-smoke.py --modules <list>` builds and tests the export from an empty directory. `--previous` is for the Tessera SDK alone.

Reproducibility: files are normalised to LF, sorted and stamped with one time, so the file contents and `tessera-sdk.json` are
the same on every machine; the archive bytes are the same for the same Python and zlib (checked by `make-sdk.py --self-test`).

`python scripts/sdk-smoke.py --archive <archive>` proves the archive on its own: it unpacks it into an empty directory, checks
every file against `tessera-sdk.json`, builds it these ways: a C++17 parent that `include()`s the embed file; a C++20 parent that
`add_subdirectory()`s it; the backend and feature switches (four configurations, each asserting what `tesseraGetBuildInfo` reports); four
copies side by side with symbol prefixes, and the root build as a prefixed shared library; `FetchContent` with the archive as the URL; the
template backend added through `TESSERA_EXTRA_BACKENDS_HEADER` with the conformance suite run against it; the no-CMake recipe (static,
unity, twice to compare); and the SDK's own root `CMakeLists.txt` as the top-level project with an install. It links and runs a C
consumer, consumes the installed package with `find_package(Tessera)`, and checks the shared library's exports against the ABI
baseline. Where the machine has an OpenGL driver the consumer also creates a context from the library it just built. Only the
stand-in parent project and the ABI checker come from a repository checkout; none of Tessera's source does.

## C++ standard

Tessera's source is **C++17** and uses nothing newer; your own code can be on any standard from C++11 up (the public header is
plain C99).

- Built with CMake (either way above), Tessera's targets are compiled as C++17 whatever your project's `CMAKE_CXX_STANDARD`
  says, and your own targets keep your setting. Proven with a C++17 parent and a C++20 parent (`modules/context/tests/embed`).
- If you compile the files yourself, pass `-std=c++17` (or `/std:c++17`; a later standard works too). A build on an older level
  stops at the first include with `Tessera's own source needs C++17: compile it with -std=c++17 (or later)`, not with an unrelated
  error somewhere inside; ctest `cxx_standard` checks that every compile unit does so.
- The C header compiles as C++11 and later (`modules/context/tests/embed/header_cxx11.cpp`; on MSVC, whose lowest mode is C++14, as C++14), also with
  `-fno-exceptions -fno-rtti` (`/GR-`, `_HAS_EXCEPTIONS=0`) and warnings as errors, and it raises no `-Wold-style-cast` in your C++ (the
  casts in its macros and inline helpers are `static_cast` there).
- Compilers run here, with what ran: MSVC 19.38 (Visual Studio 2022) and gcc 11.4 and clang 14 on Linux: the whole test suite and the recipe
  tests. gcc 13, clang 18 and Apple clang run in CI only as far as `.github/workflows/ci.yml` says. Older compilers are untested, even where they
  claim C++17.

## Requirements you should know about

- C++17, **with exceptions on**: the library catches `std::bad_alloc` and every other exception at each entry point of the C API
  (`guarded()`), and none crosses it. A build with `-fno-exceptions` is not supported and not tried.
- **RTTI is not needed.** The backends used `dynamic_cast` to recognise their own contexts; they now compare a tag (`TESSERA_CONTEXT_CLASS_TAG`),
  and the whole library is built and tested with `-fno-rtti` (`/GR-`, with C4541 an error) on MSVC, gcc and clang (`recipe_*_no_rtti`).
- The licence is Apache-2.0: keep `LICENSE` and `NOTICE` with the code you vendor.

## Strict warnings

What a stricter embedder will see when they build Tessera under their own flags, as a test (`recipe_gcc_strict`, `recipe_clang_strict`,
`recipe_msvc_strict`; all with warnings as errors): gcc `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast
-Wcast-align -Wcast-qual -Wnon-virtual-dtor -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
-Wduplicated-cond -Wduplicated-branches -Wlogical-op -Wundef -Wzero-as-null-pointer-constant -Wextra-semi -Wmissing-declarations
-Wredundant-decls -Wswitch-enum`; clang the same family plus `-Wcomma -Wunreachable-code-aggressive -Wthread-safety -Wshadow-all
-Wmissing-prototypes -Wmissing-variable-declarations ...`; MSVC `/W4 /analyze`. The sets are spelled out, not `-Weverything`, so that a newer
compiler does not break the build with a group that did not exist yet. Left out on purpose: `-Wc++98-compat*` and `-Wpre-c++17-compat`
(the source is C++17), `-Wpadded`, `-Wweak-vtables`, `-Wexit-time-destructors`, `-Wglobal-constructors` (layout and start-up costs, not
defects), and for gcc `-Wuseless-cast` (the casts are needed on other targets: `long` is 32 bits on Windows). Building this set found two things:
the public header's C casts (every embedder using `-Wold-style-cast` saw them) and a loop in the format ranking that wrote one slot per element
of an unbounded vector (it is bounded now; `/analyze` found it).

## Targets, in three words

*tested*: the test suite or the recipe tests ran on that target and passed; *builds*: it compiled and linked, never run; *untested*: expected
to work, nothing was tried. Nothing moves up without a recorded run.

| Target | Compiler | | What ran |
|---|---|---|---|
| Windows x64 | MSVC 19.38 | tested | everything in this checkout's ctest (with an NVIDIA GPU through WGL), the archive smoke test, the recipe in all its variants |
| Windows x86 (32-bit) | MSVC 19.38 | tested | the recipe: the library built and the consumer **run** under 64-bit Windows, reporting `windows-x86`; no GL context was made |
| Windows ARM64 | MSVC 19.38 | builds | the recipe, built and linked |
| Linux x64 | gcc 11.4, clang 14 | tested | the whole suite (WSL Ubuntu 22.04, Mesa over Direct3D 12), the archive smoke test, the recipe |
| Linux aarch64 | gcc 11.4 cross | builds | the recipe, built and linked |
| Linux x86 (32-bit) | gcc | builds in CI only | `recipe_gcc_m32` is skipped on a machine without 32-bit C++ libraries; CI installs them |
| macOS (Apple clang) | | CI only | the normal build and the tests that need no driver; not the recipe, the archive or the switches |
| Windows x64 | clang-cl 16.0.5 | tested | the recipe (`--compiler msvc --cxx clang-cl`): static, shared and `/W4 /WX`, the consumer run; no GL context was made |
| FreeBSD, MinGW-w64, Android NDK | | untested | |

## What each switch costs

The static library and a clean build on one core, with the compiler lines of the recipe (`python scripts/cost-report.py --markdown`; CI runs it
and keeps the result). These numbers belong to the machine and compiler they were measured on: compare the rows with each other.

| Configuration | Windows, MSVC 19.38 | Linux, gcc 11.4 |
|---|---|---|
| default | 6275 KiB, 20 s | 818 KiB, 16 s |
| without EGL (the native backend only) | 4309 KiB, 18 s | 547 KiB, 12 s |
| EGL only (no native backend) | 4660 KiB, 14 s | 620 KiB, 15 s |
| no optional features | 6078 KiB, 21 s | 798 KiB, 15 s |
| no backends (the core alone) | 2494 KiB, 10 s | 353 KiB, 8 s |

(Windows: AMD Ryzen 5 5600H, 12 threads, one used; the MSVC archive keeps the unlinked `/O2` objects, so it is much larger than the GNU one.)

## Recipes

Each of these is built by CI from this checkout or from the archive, never described without being run:

| Recipe | How | Tested by |
|---|---|---|
| (a) FetchContent | `FetchContent_Declare(tessera URL <archive>)`, above | `recipe_fetchcontent`; `sdk-smoke.py` with the archive |
| (b) a vendored directory | `add_subdirectory(third_party/tessera)` | `embed_subdirectory` and the archive |
| (c) plain compiler lines | `python modules/context/cmake/build-recipe.py`, above | `recipe_*` and the archive |
| (d) a static copy inside a plugin or engine library, hidden or re-exported, with a symbol prefix | "Symbol prefix" and "Linking modes", above | `prefix_four_copies`, `linking_reexport` |
| (e) an application's own native library with the JNI glue and a static Tessera inside | below | `java_jni_app_library`, `java_shutdown_app_library` |

**(e) The application's own native library (Java).** `bindings/java/src/jni/tessera_jni.cpp` is in the archive. Compile it into your own shared library
next to a static Tessera, and point the Java side at that file:

```cmake
set(TESSERA_EMBED_TARGET tessera_in_app)
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
find_package(JNI REQUIRED)
add_library(my_app_native SHARED third_party/tessera/bindings/java/src/jni/tessera_jni.cpp my_own_jni.cpp)
target_include_directories(my_app_native SYSTEM PRIVATE ${JNI_INCLUDE_DIRS})
target_link_libraries(my_app_native PRIVATE tessera_in_app)
```

and start the JVM with `-Dtessera.library.path=/path/to/my_app_native.dll` (the Tessera jar's loader then uses that file instead of its own copy).
The same Java self-test and shutdown test that run against Tessera's own library run against a library built this way (JNI binding; the FFM binding looks
the C API up by name, so it needs the C API re-exported from your library, "Linking modes" above). A Gradle build that drives CMake (Android's
`externalNativeBuild`) is the same CMake file; Gradle itself is not run by any test here. Meson and Bazel snippets are not provided: `build-recipe.py
--json` is their input, and a snippet nobody builds would be a claim.

## Adding a platform

A platform Tessera has no backend for is a [port](porting.md): copy `modules/context/porting/null_backend/`, replace the marked places, add it with
`TESSERA_EXTRA_BACKENDS_HEADER`, and run the conformance suite. `ctest -R "extra_backend|conformance"`.
