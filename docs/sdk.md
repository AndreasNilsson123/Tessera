# Building Tessera from source inside your own project

This page is for people who want to compile Tessera's **source** into their own product, for the platforms they support,
instead of shipping our prebuilt library. It describes what exists today; the full plan is ROADMAP Phase 13, and
anything not listed under "What works now" is not done yet.

Tessera has no third-party dependencies. GL, EGL, X11 and CGL are loaded at run time, so you need no GL or X11 development
packages. The link-time needs are `gdi32` and `user32` on Windows, and `dl` and the thread library on Linux and macOS.
You need a C++17 compiler (the public header is plain C99).

## What is public

Only `include/tessera/` is public (`tessera.h`, `tessera_export.h`). Everything under `src/` is private and may change in
any release. The C ABI is described in [abi-policy.md](abi-policy.md).

## The list of source files

`cmake/sources.json` is the one list of files. The root `CMakeLists.txt`, `cmake/tessera-embed.cmake` and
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

## Two ways to bring it into a CMake project

**As a subdirectory** (`add_subdirectory`, or `FetchContent`):

```cmake
add_subdirectory(third_party/tessera)          # or FetchContent_MakeAvailable(tessera)
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

When Tessera is not the top-level project it changes nothing of yours: no tests, no `tessera-diag`, no install rules,
no CPack, no `BUILD_TESTING` cache entry, and it follows your `BUILD_SHARED_LIBS` (static if you set nothing). Switches, if
you want any of that: `TESSERA_BUILD_SHARED`, `TESSERA_BUILD_TESTS`, `TESSERA_BUILD_TOOLS`, `TESSERA_INSTALL`.

**Source only, as a single static library** (`include()`):

```cmake
project(my_app C CXX)
include(third_party/tessera/cmake/tessera-embed.cmake)
target_link_libraries(my_app PRIVATE Tessera::tessera)
```

This builds only the library from the manifest. No options are read except `TESSERA_EMBED_WARNINGS=ON` (use Tessera's own
warning flags; default off so your build log stays yours).

In both cases Tessera's language level (C++17), PIC and hidden-symbol settings are properties of Tessera's own targets.
Your `CMAKE_CXX_STANDARD`, `CMAKE_POSITION_INDEPENDENT_CODE` and visibility settings are neither read nor changed, and your
own targets keep them. `ctest -R embed_` proves this with a stand-in parent project (C++20, default visibility, no CTest)
for both ways, including that `cmake --install` of the parent installs nothing of Tessera's, and links and runs a plain C
consumer.

## What works now, and what does not

Works and is tested: Windows x64 (MSVC) and Linux x64 (gcc), both ways above and the archive; macOS builds in CI through the
normal build, not yet through these entry points or the archive.

Not done yet (see ROADMAP Phase 13): switches for features inside a backend (window attach, adapters, trace, quirks, the pool),
compile-time loader defaults, a symbol prefix for two copies in one process, a plain compiler-line recipe without CMake (you can
pass the switches above with `-D`, but nothing lists the files and flags for you yet), a unity build, the porting guide and
conformance suite, and compile-only jobs for other targets (ARM64, 32-bit, MinGW, BSD, Android).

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
include(third_party/tessera/cmake/tessera-embed.cmake)
```

`tesseraGetBuildInfo()` (and `tessera-diag`) says what a given library contains: the backends, whether the environment is ignored,
the compiler, the C++ standard, the target. With every backend off the library still builds, initialises and answers; it just cannot
serve a request. Tessera's own tests assume the defaults, so the root CMake refuses `TESSERA_BUILD_TESTS=ON` together with a
non-default switch. Background and what is not done: [ADR 0021](adr/0021-build-configuration-and-build-info.md).

## The source archive

`python scripts/make-sdk.py` builds `tessera-<version>-sdk-src.zip` and `.tar.gz` (one top-level directory), a CycloneDX SBOM
(`.cdx.json`), and a `.sha256` file; release builds use `--ref <tag>` so the archive is exactly what was committed, and
`--previous <older archive>` also writes a page of what changed for embedders. It holds the files of `cmake/sources.json`, the
CMake that reads them, the licence files, `docs/sdk.md`, `docs/abi-policy.md`, a `README.md` and `tessera-sdk.json` (version,
ABI, commit, components, every file with its SHA-256). It holds no binary: the generator refuses any file with a NUL byte or
one that the manifest does not list. Tests, `tessera-diag` and the Java bindings are not in it.

Reproducibility: files are normalised to LF, sorted and stamped with one time, so the file contents and `tessera-sdk.json` are
the same on every machine; the archive bytes are the same for the same Python and zlib (checked by `make-sdk.py --self-test`).

`python scripts/sdk-smoke.py --archive <archive>` proves the archive on its own: it unpacks it into an empty directory, checks
every file against `tessera-sdk.json`, builds it three ways (a C++17 parent that `include()`s the embed file, a C++20 parent that
`add_subdirectory()`s it, and the SDK's own root `CMakeLists.txt` as the top-level project with an install), links and runs a C
consumer, consumes the installed package with `find_package(Tessera)`, and checks the shared library's exports against the ABI
baseline. Where the machine has an OpenGL driver the consumer also creates a context from the library it just built. Only the
stand-in parent project and the ABI checker come from a repository checkout; none of Tessera's source does.

## C++ standard

Tessera's source is **C++17** and uses nothing newer; your own code can be on any standard from C++11 up (the public header is
plain C99).

- Built with CMake (either way above), Tessera's targets are compiled as C++17 whatever your project's `CMAKE_CXX_STANDARD`
  says, and your own targets keep your setting. Proven with a C++17 parent and a C++20 parent (`tests/embed`).
- If you compile the files yourself, pass `-std=c++17` (or `/std:c++17`; a later standard works too). A build on an older level
  stops at the first include with `Tessera's own source needs C++17: compile it with -std=c++17 (or later)`, not with an unrelated
  error somewhere inside; ctest `cxx_standard` checks that every compile unit does so.
- The C header compiles as C++11 and later (`tests/embed/header_cxx11.cpp`; on MSVC, whose lowest mode is C++14, as C++14).
- Tested compilers: MSVC 19.38 (Visual Studio 2022), gcc 11 and 13, clang 18, Apple clang. Older compilers are untested, even
  where they claim C++17.

## Requirements you should know about

- C++17 with exceptions on: they are used inside and never cross the C API.
- RTTI is currently required: the backends use `dynamic_pointer_cast`. (ROADMAP 13.4 decides whether to remove that.)
- The licence is Apache-2.0: keep `LICENSE` and `NOTICE` with the code you vendor.
