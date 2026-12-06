# Porting Tessera to another platform, or adding a backend

This page is for you if the platform you ship for is not one Tessera has a backend for (a BSD with its own GL stack, an embedded Linux,
a console, a vendor's GPU driver), or if you need a backend of your own next to the shipped ones. You build Tessera from source
([sdk.md](sdk.md)) and add the backend **from your own tree, without editing a single file of Tessera's**.

> **What this interface is, and is not.** A backend is written against Tessera's C++ source interface (`modules/context/src/core/backend.hpp` and the
> helpers beside it). That interface is **not** part of the C ABI and **not** a promise: it is not exported from shared builds, it
> has its own version number, `TESSERA_BACKEND_API_VERSION` (now **1**), and it may change in any release, in which case the number goes
> up and a backend written for the old one stops compiling instead of misbehaving. The C API your *users* see does not change
> with your backend. Decision: [ADR 0022](adr/0022-features-loader-defaults-symbol-prefix.md).

## The shortest path

1. Copy `modules/context/porting/null_backend/` (a complete backend that talks to no driver) into your tree and rename it.
2. Replace the places marked `PORT:` with the calls of your platform's GL API. There are about a dozen.
3. Build Tessera with your backend added, using the three variables below.
4. Run the conformance suite (`modules/context/porting/conformance/tessera_conformance.c`) against it. It passes, or you document each skip.

The null backend already passes the suite, and so does the build described in step 3 with the null backend as the only backend
(`ctest -R extra_backend`, which is the same flow as yours with nothing of your own in it). A port therefore starts from something that
works and breaks it, if it does, in a place the suite can point at.

## Adding it to the build

Three variables (CMake: root build or `tessera-embed.cmake`; by hand: `-D` and your own source list, see [sdk.md](sdk.md)):

| Variable | Meaning |
|---|---|
| `TESSERA_EXTRA_BACKENDS_HEADER` | the **file name** of a header of yours. It declares `void tessera::context::registerExtraBackends(std::vector<std::shared_ptr<tessera::context::Backend>>& out);` |
| `TESSERA_EXTRA_SOURCES` | absolute paths of the sources that implement it and your backend |
| `TESSERA_EXTRA_INCLUDE_DIRS` | where to find that header and your backend's own headers |

```cmake
set(TESSERA_WITH_GLX OFF)   # whatever of the built-in backends your platform does not have
set(TESSERA_WITH_EGL OFF)
set(TESSERA_EXTRA_BACKENDS_HEADER my_backends.hpp)
set(TESSERA_EXTRA_SOURCES "${CMAKE_CURRENT_LIST_DIR}/my_backend.cpp" "${CMAKE_CURRENT_LIST_DIR}/my_backends.cpp")
set(TESSERA_EXTRA_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}")
include(third_party/tessera/modules/context/cmake/tessera-embed.cmake)
```

`registerExtraBackends` is called once per `tesseraInit`, after the built-in backends are registered; what it appends comes after them in
the default order, and is named by `TESSERA_BACKEND` / `TESSERA_DEFAULT_BACKENDS` like any other (`name()` is the name). The header starts
with `static_assert(TESSERA_BACKEND_API_VERSION == 1, "...")`, so that a Tessera with another interface refuses to compile it
(`modules/context/tests/extra_backend/extra_backends.hpp` is the smallest example). `tesseraGetBuildInfo` reports `TESSERA_BUILD_FLAG_EXTRA_BACKENDS`.

## The two classes

Everything a backend is, is two classes (`modules/context/src/core/backend.hpp`):

* **`ContextObject`**, one per native context. `describe` says what was **granted** (read back from the driver, never copied from the
  request). `bindCurrent` / `unbindCurrent` talk to the driver; *which thread owns a context is the core's business*, not yours.
  `swapBuffers`, `setSwapInterval`, `getSwapControl`, `queryResetStatus`, `nativeHandles` are optional (the defaults say
  `UNSUPPORTED`). The destructor releases the native resources and must not throw.
* **`Backend`**, one per platform API. `name()`, `createContext`, and the optional parts: `enumerateConfigs`, `chooseWindowFormat`,
  `createContextForWindow`, `enumerateAdapters`, `supportsAdapterSelection`, `shareProblem`, `sharesAcrossApis`, `getProcAddress`.

The context class says `TESSERA_CONTEXT_CLASS_TAG` in its body and the backend recovers it with `contextCast<T>()`, because Tessera builds
and tests without RTTI (`-fno-rtti`): no `dynamic_cast`.

## The contract, as a checklist

Each line is something the core relies on. The ADR says why.

**Failure codes**
- [ ] `UNSUPPORTED` means "I cannot serve this request **at all**; ask the next backend", and it must have **no side effects** (nothing
  created, nothing left current, nothing logged as an error). A backend that was the right one but could not do it says something else.
- [ ] `NO_MATCHING_CONFIG` for a request the platform cannot meet: no format has these bits, the version is newer than offered, a context
  flag cannot be honoured in strict mode. `PLATFORM` for a native call that failed. `OUT_OF_MEMORY` for that. **Every failure sets the
  last-error message** (`tessera::context::fail(code, text)`), and the text says what and why; a code alone is a bug.
- [ ] Never let an exception out of a `noexcept` method, and never let one out of a C entry point (the core's `guarded()` catches what a
  `Backend` method throws, but a port should not rely on it).

**What belongs to the caller**
- [ ] Capture the caller's native current context at the start of anything you do and put it back on every path out
  (`ScopedForeignState<YourOps>`, `modules/context/src/core/foreign_state.hpp`; `NullForeignOps` is the empty one). Creating a context **never** leaves one
  current and never disturbs one the caller (or JavaFX, or another toolkit) has current. ADR 0006, 0010, 0013.
- [ ] `unbindCurrent` releases the native context **only if it is still the native current one** of this thread: some other library may
  have changed it since.
- [ ] Never terminate, close or unregister a display, connection or device that other components of the process may share (ADR 0006: Tessera
  never calls `eglTerminate`; ADR 0005: the X connection).
- [ ] Load the platform's libraries through `DynamicLibrary` (`modules/context/src/core/library.hpp`): by name from the system directory, or by absolute
  path (`openPath`) when the build pins one; never from the current directory or `PATH`. ADR 0015.
- [ ] Read no environment variable except through `readEnv` / `envIsSet` (`modules/context/src/core/env.hpp`): a build with `TESSERA_NO_ENV` relies on it,
  and `scripts/check-env-policy.py` fails on any other read of a `TESSERA_*` name (add the variable to `docs/environment.md`). ADR 0021.

**Choosing what to create**
- [ ] List the framebuffer formats the platform offers as `FormatCandidate`s (unique native `id` each) and rank them with
  `makeWish` + `rankFormats` (`modules/context/src/platform/common/format_rank.hpp`), **never** by the driver's own order. Strict requests get only formats
  that meet them completely; best effort also those that lack only what it may give up (`relaxFirst`). `TesseraContextConfig::configIndex`
  (1-based) picks another format of the same ranking. `explainNoFormat` writes the sentence for the error. ADR 0019.
- [ ] The requested version is a **minimum**, never relaxed (strict or not); `TESSERA_FLAG_EXACT_VERSION` makes it exact; OpenGL ES with
  no version tries 3.2, 3.1, 3.0, 2.0. If your platform creates contexts by version, `version_negotiation.hpp` has the ladder, the memory
  of what worked and the classification of a driver's refusal. ADR 0016.
- [ ] Context flags the platform cannot honour: strict fails with `NO_MATCHING_CONFIG`, best effort drops them and `describe` reports the
  truth (the core computes `relaxed` from request and answer, `relaxedFrom`). ADR 0019.
- [ ] A share parent is yours or it is not: `contextCast<YourContext>(shareWith)`; if not, `UNSUPPORTED` ("another backend's context").
  What only you know about sharing (a legacy context that cannot share with a core one) is `shareProblem`, which must not touch the driver.
  The share group itself is the core's. ADR 0018.
- [ ] If the platform can name a GPU, say so: `supportsAdapterSelection` (false by default: the core then never asks you for a request that
  names one) and `enumerateAdapters` with a stable text id. Never switch GPUs behind the caller's back. ADR 0017.

**Lifetime, threads, loss**
- [ ] A context is current on at most one thread; **the core enforces it** and reclaims ownership of an exited thread. You only talk to
  the driver in `bindCurrent` / `unbindCurrent`. A context destroyed while another thread holds it is torn down by *that* thread, later:
  your destructor must cope with being run there.
- [ ] A context that the platform reports lost is reported as `TESSERA_ERROR_CONTEXT_LOST` from `bindCurrent` or `swapBuffers` (or through
  `queryResetStatus`), so that the core can mark it lost and fire the callback. ADR 0008, 0011, 0018.
- [ ] If your platform needs a thread of its own for window handling, it is yours to own and join (ADR 0004 is the Windows example).

**Telling people what happened**
- [ ] `traceBackend(name)` first, then `traceConfig` / `traceVersion` / `traceSurface` for each step you try: that is what
  `tesseraGetAttempts` and `tessera-diag --explain` show. `logf` for things worth a log line; never write to stdout or stderr.
- [ ] A workaround for a specific driver is a **quirk** (`modules/context/src/platform/common/quirks.def`, ADR 0020), not an `if` on a vendor string: an
  entry needs a reproducible symptom, evidence and a test that fails when it is switched off. `quirkApplies("id", identity)` at the place
  it matters.

## Reading a complete backend: CGL

The macOS backend (`modules/context/src/platform/cgl/`) is the best worked example: a **complete** backend that is also compiled and tested on every other
platform, against a fake library (`modules/context/tests/fake_cgl.cpp`, `modules/context/tests/test_cgl_fake.cpp`), so a port can do the same and be tested before it has a
machine to run on.

| File | What it is |
|---|---|
| `cgl_types.hpp` | the slice of the native API the backend uses, declared by hand, so that building needs no platform headers |
| `cgl_api.hpp/.cpp` | loads the library at run time (`DynamicLibrary`), resolves the entry points, and says what "the caller's current context" is (`CglForeignOps`) |
| `cgl_backend.hpp/.cpp` | `CglContext : ContextObject` and the `Backend`: negotiation, creation, sharing, adapters |
| `modules/context/tests/fake_cgl.cpp` | a library that exports the same entry points and fails on demand |

## Testing it

* **The conformance suite** (`modules/context/porting/conformance/tessera_conformance.c`): one C file, public API only. It runs against whatever backends
  the library contains, one at a time (`--backend NAME` for one of yours), prints a line per check and writes JSON with `--json FILE`
  (the shape `tessera-diag --json` writes: a `backends` array, each with its `checks`). Compile it against your build:

  ```sh
  cc -std=c99 -Iinclude -DTESSERA_STATIC modules/context/porting/conformance/tessera_conformance.c libtessera.a -lstdc++ -ldl -pthread -o conformance
  ./conformance --backend myplatform --json result.json
  ```

  Exit 0: everything passed or was skipped *with a reason*; 1: a check failed; 77: no backend could make a context here.
  It checks, per backend: a default context and what it reports about itself; the requested version as a minimum; a strict request that
  cannot be met and a best-effort one that can, with `relaxed` set; a 32-request matrix of colour, depth, stencil and sample counts, each
  either granted with at least what was asked or refused with `NO_MATCHING_CONFIG`; the ranked format list and `configIndex`; the thread
  rules (`WRONG_THREAD`, destroy while current); sharing and the share group; swap interval, swap, swap control; null, zero and stale
  arguments; `tesseraProbe` and the attempt trace; the pool; 40 creates and destroys in a row; and, in a build with `TESSERA_TEST_HOOKS`,
  loss and recreation.
* **What it cannot do**, and a port writes for itself (each shipped backend has them in `modules/context/tests/test_<backend>.cpp`): that the caller's native
  current context survives everything Tessera does, with a context made through *your platform's own* API; that a context renders;
  and the fault sweep, where each native call fails in turn (use a fake library, as CGL does).
* A backend is **working** when the suite passes or each skip is documented, and its own tests cover the three things above.

## Where this is tested

`ctest -R "extra_backend|conformance"` in a checkout; `scripts/sdk-smoke.py` repeats the extra-backend build from the unpacked source
archive, where `porting/` and this page are included.
