# ADR 0021: what a build contains, chosen by whoever compiles it (ROADMAP 13.3)

Status: accepted. One new function, `tesseraGetBuildInfo` (ABI 0.17.0; baseline updated, nothing removed or changed).

## Problem

Someone who builds Tessera from source (docs/sdk.md) knows which platforms and drivers their product supports; Tessera used to decide
by `#if _WIN32` / `__linux__` alone. They could not leave a backend out, could not see afterwards which ones a given library had, and
could not stop `TESSERA_*` environment variables of their *users* from choosing which driver or library the product loads.

## Decisions

1. **Backends are compile-time switches**: `TESSERA_WITH_WGL`, `_GLX`, `_EGL`, `_CGL`, `_SOFTWARE`, each 0 or 1. `src/core/build_config.hpp`
   is the one place that turns "not given" into the platform's default (WGL+EGL+software on Windows, GLX+EGL+software on Linux/BSD, CGL
   on macOS) and rejects impossible combinations with one-line `#error`s (WGL off Windows; software without EGL). `platform/builtin.cpp`
   registers exactly what is compiled in. CMake carries the switches as options (`TESSERA_WITH_*`; the root `CMakeLists.txt`) or plain
   variables set before `include(cmake/tessera-embed.cmake)`; `cmake/sources.json` says which option governs which component, so a
   backend that is off is not even compiled. A hand-written build passes the same names with `-D`.
2. **The C API does not change with the configuration.** A backend that is not there is simply not registered; a request only it could
   serve fails with `UNSUPPORTED`, which is what the runtime already did for "no backend can serve this". With every backend off the
   library still links, initialises and answers (tested: `embed_no_backends_no_env`).
3. **`cross_api` stands in for the API that is not there.** GLX and EGL share one current context per thread on Mesa, so each backend
   saves and releases the other's. With only one of them built there is nothing to guard: `cross_api.hpp` then supplies empty
   stand-ins and `cross_api.cpp` compiles to nothing, replacing the `#if defined(_WIN32)` copy that lived in `egl_backend.cpp`.
   Tested in both directions (`embed_without_egl`, `embed_egl_only`).
4. **`TESSERA_NO_ENV`** compiles every Tessera environment variable out. It works because there is exactly one reader:
   `readEnv()` / `envIsSet()` in `core/env.cpp`. `scripts/check-env-policy.py` (ctest `env_policy`) keeps it that way, and its first run
   found one stray `getenv("TESSERA_NO_XINITTHREADS")` in the GLX backend and two variables (`TESSERA_QUIRKS`,
   `TESSERA_TEST_LOSE_ON_SWAP`) that docs/environment.md did not describe. System variables (`DISPLAY`) are not Tessera's and still
   apply. Proved by running a consumer with `TESSERA_BACKEND=bogus`: a normal build logs the unknown name, a `TESSERA_NO_ENV` build does not.
5. **`tesseraGetBuildInfo`** reports version, ABI, the backends compiled in (`TESSERA_BACKEND_*`), flags (`NO_ENV`, `STATIC`, `TEST_HOOKS`),
   the C++ standard, compiler and target. It needs no `tesseraInit`, takes no lock and touches nothing, so a host can ask first and adapt.
   `tessera-diag` prints it. The struct ends in reserved space; features that become switchable later get their own bits or fields then.
6. **Tessera's own tests assume the platform defaults**, so the root `CMakeLists.txt` refuses `TESSERA_BUILD_TESTS=ON` together with a
   non-default switch (the SDK smoke test and `tests/embed` are what cover the switches).

## Not done (still ROADMAP 13.3)

- Switches for features inside a backend (window attach, adapter selection with its DXGI dependency, trace, quirks, the pool).
- Compile-time loader defaults for a vendored ANGLE or Mesa; the symbol prefix for two copies in one process.
- `TESSERA_WITH_SOFTWARE=0` only stops the CPU renderer being *registered*: its code still lives in the EGL translation unit.
- A BSD configuration: the defaults treat any `__unix__` that is not Linux or macOS like Linux, untested.
- Java wrappers for `tesseraGetBuildInfo`.
