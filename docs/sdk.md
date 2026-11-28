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

Works and is tested: Windows x64 (MSVC) and Linux x64 (gcc), both ways above; macOS builds in CI through the normal build,
not yet through these two entry points.

Not done yet (see ROADMAP Phase 13): compile-time switches to leave out a backend or feature, `TESSERA_NO_ENV`, a symbol
prefix for two copies in one process, a plain compiler-line recipe without CMake, a unity build, the source archive and its
clean-directory CI job, the porting guide and conformance suite, and compile-only jobs for other targets (ARM64, 32-bit,
MinGW, BSD, Android).

## Requirements you should know about

- C++17 with exceptions on: they are used inside and never cross the C API.
- RTTI is currently required: the backends use `dynamic_pointer_cast`. (ROADMAP 13.4 decides whether to remove that.)
- The licence is Apache-2.0: keep `LICENSE` and `NOTICE` with the code you vendor.
