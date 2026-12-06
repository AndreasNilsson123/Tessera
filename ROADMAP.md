# Tessera Roadmap

Tessera is a native OpenGL / OpenGL ES context creation library. It is meant to be consumed by LWJGL-style
Java applications and to run **inside the same process as other GL users** (JavaFX, Swing/AWT, other native libraries).

## Guiding principles

1. **Be a good guest.** Tessera never mutates process-global state it did not create. Every public call that touches a
   native "current" context saves and restores the caller's previous context/drawable on that thread.
2. **Own everything we use.** Own hidden windows, own window class (unique per module instance), own display connection,
   own message handling. We never subclass, hook, or `SetPixelFormat` a window we did not create.
3. **No surprises across the ABI.** Stable C ABI. No exceptions, no `abort`/`exit`, no output to stdout/stderr, no
   global initializers with side effects. Every failure is an error code plus a thread-local message.
4. **Explicit threading model.** Documented thread affinity per object. Misuse is detected and reported, not UB.
5. **Fail soft, degrade predictably.** Request → negotiate → report what was actually obtained. Never silently hand
   back a context that is weaker than what the caller demanded unless they allowed fallback.
6. **Test against the hostile case first.** JavaFX coexistence, multi-context, multi-thread and teardown tests are
   part of every phase's exit criteria, not a late add-on.

## Architecture (target)

```
┌────────────────────────────────────────────────────────────┐
│ Java bindings   (Panama/FFM primary, JNI fallback)         │  LWJGL-compatible
├────────────────────────────────────────────────────────────┤
│ tessera.h  — stable C ABI, versioned, handle-based         │
├────────────────────────────────────────────────────────────┤
│ Core (C++): config negotiation, context registry,          │
│ current-context tracker, error/log, loader, quirks DB      │
├───────────┬───────────┬───────────┬────────────┬───────────┤
│ WGL       │ GLX       │ EGL       │ CGL/NSGL   │ OSMesa/   │
│ (Windows) │ (X11)     │ (Wayland, │ (macOS)    │ headless  │
│           │           │ X11, GBM, │            │           │
│           │           │ surfaceless, ANGLE)    │           │
└───────────┴───────────┴───────────┴────────────┴───────────┘
```

Key decisions to make in Phase 0 (recorded as ADRs in `docs/adr/`):

- Core language: C++17 with a pure-C public header (recommended) vs. plain C.
- Java binding: FFM/Panama (JDK 22+) as primary; JNI shim for older JDKs / LWJGL 3 integration.
- Handle model: opaque 64-bit handles + generation counter (stale-handle detection) instead of raw pointers.
- Function loading: Tessera exposes `tesseraGetProcAddress` and returns native handles so LWJGL can call
  `GL.createCapabilities()` against our loader. Tessera itself links **no** GL entry points beyond what it needs.

---

## Status at a glance

Phases 0-9 are **built and tested on the one machine this was developed on** (Windows 11 + NVIDIA RTX 3060 Laptop, driver 546.30; Ubuntu 22.04 under WSLg with Mesa 23.2 D3D12). Everything that needs other hardware, other operating systems, a remote CI, or a decision from the project owner has been moved to **Phase 10**; ideas for new capabilities are in **Phase 11**. Nothing below is claimed beyond what `docs/compat.md` lists as run.

| Phase | What shipped | Detail |
|---|---|---|
| 0 Foundations | CMake layout, hidden-by-default symbols, ABI policy, presets (`ci`, `asan-ubsan`, `tsan`, `tidy`, `java`), clang-format/tidy, GitHub Actions workflow (never run) | `docs/abi-policy.md`, `docs/ci.md` |
| 1 Core API | Error model, generation-checked handles, refcounted init/terminate, foreign-context guard, loader, config negotiation, `getInfo` read back from the driver | ADR 0001, 0003 |
| 2 Windows (WGL) | Bootstrap + ARB context/pixel-format negotiation, own window host thread, pbuffer/hidden-window/none surfaces, sharing, swap interval | ADR 0004 |
| 3 Linux (GLX) | Own `Display*`, scoped X error handler, FBConfig/ARB_create_context, pbuffer/hidden window, thread-exit release | ADR 0005 |
| 4 EGL | Surfaceless/device/default platforms, per-API state save/restore, never `eglTerminate`, GLES 2/3 and desktop GL, backend selection | ADR 0006 |
| 5 macOS (CGL) | Whole backend, passing against a fake `OpenGL.framework` with fault injection | ADR 0007 |
| 6 Robustness | Deferred destruction, reset status + lost state + recreate, debug-output forwarding, 192-combination attribute matrix, fault sweep | ADR 0008 |
| 7 Java | JNI (11+) and FFM (22+) in one multi-release jar, LWJGL adapter, JavaFX coexistence tests | ADR 0009, `docs/java.md` |
| 8 Interop & advanced | Native handles (GL<->D3D11 shared texture proven), window attach (WGL, GLX), context pre-warming, GPU selection by index/render node/PCI | ADR 0010, `docs/interop.md` |
| 9 Hardening | Seeded fuzzing under sanitizers (found and fixed an over-read), leak-tracked soak (10,200 cycles flat on Windows), security self-review, threading/coexistence/troubleshooting/compat docs, verified CMake package | `docs/security-review.md`, `docs/compat.md` |
| post-9 Diagnostics | `tesseraProbe` (ABI 0.6.0) and the `tessera-diag` tool | `docs/diag.md` |
| post-9 Context-loss events | `tesseraSetContextLostCallback` / `tesseraIsContextLost` (ABI 0.9.0), Java `setContextLostListener` / `isLost` | ADR 0011 |
| post-9 Swap control and pacing | `tesseraGetSwapControl` (ABI 0.10.0), `tessera-diag --bench-swap`, Java `swapControl()` | ADR 0012 |
| post-9 Driver features | context priority, EGL device selection by UUID, `XInitThreads` detection (ABI 0.11.0) | ADR 0013 |
| post-9 Other toolkits' windows | `tesseraCreateContextForNativeWindow`, Wayland and X11 windows through EGL, `tesseraResizeWindow` (ABI 0.12.0) | ADR 0014 |
| 12 Selection depth | **Planned, not started:** format ranking and enumeration, relaxation and acceleration reporting, quirk table, adapter inventory, attempt trace | see Phase 12 |
| 13 Source SDK | **Done and verified here (Windows MSVC, Linux gcc/clang): 13.1 to 13.7**: source manifest and completeness test; embeddable build (`add_subdirectory`, `tessera-embed.cmake`, FetchContent); the compiler lines without CMake, unity, deterministic and offline; backend and feature switches, loader defaults, `TESSERA_NO_ENV`, `tesseraGetBuildInfo`; a symbol prefix (four copies in one process) and the linking modes; C++17 and no-RTTI contracts, strict warning sets, cost report, a tested/builds/untested table; the porting kit (guide, template backend, conformance suite, extra-backend hook); the reproducible source archive and its clean-directory smoke test; recipes for FetchContent, vendoring, plain compilers, plugins and an application's own JNI library. **Open:** the CI jobs written for this have run only as far as written, their first remote run pending; macOS and the BSDs have run none of it; MinGW, clang-cl, FreeBSD and Android are untested; window code is not removable (policy only); see Phase 13 | see Phase 13 |

Verified here: WGL (NVIDIA), GLX and EGL (Mesa), Java JNI+FFM on Windows (JavaFX D3D and software pipelines), Java JNI on Linux (JavaFX software **and OpenGL/es2** pipelines, LWJGL; Mesa D3D12 via WSLg and llvmpipe), ASan/UBSan/TSan on everything that needs no GPU.

**CI (GitHub Actions) has run** and everything passes except the two macOS jobs, which never got a runner (relabelled `macos-latest`; result unknown). Passing: MSVC Debug/Release, gcc 13 Debug/Release, clang 18, ASan+UBSan, TSan, WGL on the hosted GDI-Generic GL 1.1 renderer, GLX+EGL on Xvfb/llvmpipe, Java on JDK 21 (JNI) and 25 (FFM), lint (clang-format 18.1.8 + clang-tidy). Running it found and fixed: a stack-overflow in the scoped X error handler (JavaFX es2), a crash at thread exit after `tesseraTerminate` (GLX connection now kept open), best-effort requests returning a context below the requested minimum version (GDI GL 1.1), plus several warnings that only newer compilers report. All of those jobs are now blocking. See Phase 10 for everything else.

### Decisions that departed from the original plan (kept because they explain the code)

- Windows work happens on one private message-pumping host thread (always on), not an optional mode (ADR 0004).
- `XInitThreads()` is called by Tessera before opening its own connection (ADR 0005); never `eglTerminate` (ADR 0006).
- EGL has no native X11/Wayland/GBM platforms: Tessera renders to pbuffers or nothing and needs no window system connection.
- FFM bindings are hand-written, not `jextract`ed; the JNI glue is compiled into the same native library (ADR 0009).
- `tesseraDestroyContext` of a context current on another thread succeeds and defers the teardown to that thread (changed API in 0.4.0).
- Interop is "hand out the native objects", not a wrapper API (ADR 0010).
- No quirks database yet: workarounds are one-off code in the backends. Phase 12.3 turns them into a tested, switch-off-able table.

---

## Phase 10 — Finish what is unverified (the road to 1.0)

Everything here was implemented-but-untested, deliberately skipped, or needs something the development machine does not have. Grouped by what is needed to close it.

### 10.1 Needs other hardware or operating systems

- [~] **macOS**: the CGL backend has now run against the **real `OpenGL.framework`** on GitHub's hosted `macos-latest` VM (19 Nov 2026): `test_cgl` passes, `tessera-diag` shows Apple Software Renderer (OpenGL 2.1 legacy, 4.1 core, forward-compatible only), the Java tests pass on JDK 21 (JNI) and 25 (FFM) including LWJGL, JavaFX software and GLFW (with `-XstartOnFirstThread`). Real findings: a link error in two test executables, and a "relaxed" log line that never fired because CGL returns the closest pixel format instead of failing. **Not done:** a real Mac (Apple Silicon and Intel) with a GPU, JavaFX on Metal, hardware-specific behaviour, `NSView` attach.
- [ ] **Other GPU vendors**: AMD, Intel (Windows and Linux), NVIDIA proprietary on Linux. Re-run the attribute matrix, window attach, `dxinterop` and the soak; fill `docs/compat.md`.
- [ ] **Real X server / non-WSL Linux**: a real Xorg session with a hardware driver, non-GLVND `libGL`, 32-bit. (Xvfb + llvmpipe and clang are done in CI.) Swap-control extensions are untested because neither WSLg nor llvmpipe advertises them.
- [~] **Multi-GPU**: render-node, PCI and **UUID** (`EGL_EXT_device_persistent_id`) matching in `TESSERA_EGL_DEVICE` is implemented and tested against faked multi-GPU device lists (index range, by-path resolution, any-case UUIDs, partial attributes, ambiguity, missing extension); the one real EGL device of WSLg reports neither a render node nor a UUID, so the real-device positive cases have not run. A machine with two GPUs is still needed.
- [~] **Java on Linux and macOS**: Linux is done (JDK 21 locally and in CI, JNI; JDK 25 FFM in CI). macOS: not run.
- [x] **Other GL users next to Tessera (Bundle 1)**: GLFW through LWJGL (guest guarantees, concurrent rendering and churn, attach to a `GLFW_NO_API` window, terminate with a live Tessera context; Windows WGL and Linux GLX, Mesa D3D12 and llvmpipe; both bindings on Windows), Java2D's OpenGL pipeline (AWT/Swing; `WGLGraphicsConfig` and `GLXGraphicsConfig`), and a longer JavaFX run (`-DTESSERA_JAVA_STRESS=ON`: 6000 frames and thousands of churned contexts on d3d / es2, 0 wrong). **Found and fixed two real bugs:** a Wayland/EGL host (GLFW's Wayland platform) made Tessera's GLX context creation fail with `BadAccess` and its context was never restored (Mesa keeps one current context per thread across GLX and EGL; both backends now capture/restore and release the other API's state, `src/platform/common/cross_api.*`; native tests with a host context of the other API, mutation-checked), and `Tessera.procAddress` returned 0 before Tessera had created a context, so LWJGL could not resolve functions for a host's context. Still not tested: SDL, Qt, macOS, a Wayland compositor in CI (checked by hand on WSLg), hybrid-GPU laptops, runs of hours.
- [~] **JavaFX `es2` (OpenGL) pipeline next to Tessera**: passes on Linux with Mesa (D3D12 and llvmpipe, 25/25 runs after the fix; ~50% crashed before it, which is how the X error handler bug was found). Needs `-Dprism.forceGPU=true` because JavaFX does not allow-list Mesa. Not done: a real hardware driver (NVIDIA/AMD/Intel on Xorg), a run of hours, macOS (Metal/ES2).
- [ ] **Driver issue to watch:** on WSL's Mesa D3D12 driver (Mesa 23.2 over NVIDIA), having 12 GLX contexts alive at once made a later, unrelated `glXDestroyContext` (of a window-attached context) crash inside `swrast_dri.so` (the Gallium megadriver). llvmpipe, NVIDIA/WGL and EGL did not; ASan was clean; a raw-libGL reproduction was not achieved, so it is attributed to the driver but not proven. Tests keep at most 8 contexts alive at once. If it reproduces on a native driver, it is Tessera's to fix. **Reproduced again on 19 Nov 2026 through Tessera:** the Java layer fuzzer (`NativeFuzz`) left a dozen GLX contexts alive and glibc reported heap corruption in about 90% of seeds; ASan over Tessera's own code was clean, and with the live-context count bounded 0 of 30 seeds failed, which is what points at the driver. Still not reproduced against a raw libGL, still not seen on llvmpipe or NVIDIA.
- [ ] A real GPU reset (TDR / device removal) with a robust context: `GUILTY`/`INNOCENT`/`UNKNOWN`, sticky lost state and recreate are tested only on a fake backend. Also hot-unplug and display changes.

### 10.2 Implemented but never exercised

- [~] Robust access, reset notification, `KHR_no_error`, release-flush: the strict-request matrix on NVIDIA/WGL, Mesa GLX, Mesa EGL and Apple's software CGL is recorded in `docs/compat.md` (NVIDIA grants all four; Mesa GLX refuses robustness; CGL refuses all). Context priority is implemented for GLX and EGL (ADR 0013), WGL has no extension; no driver here grants it. **Not verified:** the granted paths of `GLX_EXT_context_priority` / `EGL_IMG_context_priority`, and a real reset with a robust context.
- [~] DWM swap-interval behaviour: measured on a composited window (120 Hz: vsync on 8.32 ms/frame, off 0.3-0.5 ms, all of 0/1/2/-1 read back); `GLX_EXT/MESA/SGI_swap_control` selection is unit-tested, but no server here advertises them (ADR 0012). Exclusive fullscreen, variable refresh and Optimus are untested.
- [~] WGL share-order validation is not needed (sharing is requested at creation through `wglCreateContextAttribsARB`, and the legacy path calls `wglShareLists` on fresh contexts); context priority is implemented for GLX and EGL and does not exist for WGL (ADR 0013).
- [x] Fault-injection of the WGL, GLX and EGL failure paths (`tests/test_fault.cpp`): every failable driver call that goes through the backends' function tables (93 / 218 / 301 on WGL / GLX / EGL) is failed once and then every call from there on, against the real driver through the public API, checking result codes, handles, the other library's context and native-object leaks (contexts, pbuffers, windows, colormaps). **It found no bug.** A mutation (skipping a release) makes it report 183 problems, so it does detect leaks; also clean under ASan/UBSan. Not injectable: direct Win32 calls (`CreateWindowEx`, `SetPixelFormat`) and asynchronous X errors.
- [x] The Linux memory growth seen in the soak: **not Tessera's.** With a fake backend Tessera is flat over 270,000 contexts on 3 threads (guard in `test_core`); the same create/use/destroy loop written straight against libX11/libGL grows the same way on Mesa's D3D12 driver with 3 threads (about 2 KB per context, 6.5 MB per 3000 contexts) and not on llvmpipe or with one thread. Not tested: a non-Mesa driver.
- [x] CI: the workflow has run; see the status above. Open: the macOS jobs, and a scheduled (nightly) soak.

### 10.3 Not implemented (known gaps)

- [~] Drawable-less `SURFACE_NONE`: **GLX done** (the context is made current without any drawable; verified on Mesa D3D12 and llvmpipe including offscreen FBO rendering; a hidden window is the fallback for a driver that refuses, exercised by the fault sweep). **WGL is impossible**: `wglMakeCurrent(NULL, rc)` fails with `ERROR_INVALID_HANDLE` on the NVIDIA driver, so WGL keeps its internal 1x1 window (documented in `tessera.h`).
- [x] Detecting whether the host already called `XInitThreads` (ADR 0013): libX11's `_Xglobal_lock`, logged, tested in two processes.
- [~] GPU selection on Windows (ABI 0.7.0, `adapterLuid` / `gpuPreference`, Java `gpuPreference()` / `adapterLuid()`): **verification, not switching.** A process cannot make Windows load a different GPU's OpenGL driver, so Tessera resolves the adapter through DXGI (`EnumAdapterByGpuPreference`) and checks that the OpenGL driver it got belongs to it by PCI vendor; a mismatch (or several adapters of one vendor, which cannot be told apart) fails with `NO_MATCHING_CONFIG` instead of silently using another GPU. Other backends refuse the request (`UNSUPPORTED`; EGL has `TESSERA_EGL_DEVICE`). Tested here on the one real adapter plus the Basic Render Driver (mutation-checked). **Not implemented:** actually targeting a GPU with `WGL_NV_gpu_affinity` / `WGL_AMD_gpu_association` (this GeForce exposes neither, so it could not be tested); **not tested:** a hybrid Intel+NVIDIA/AMD machine, where the check matters most. Document for hosts: `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` must be exported by the EXE.
- [~] ANGLE through the EGL backend on Windows: done (ADR 0015: absolute-path loading with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`, ES contexts, `HWND` surfaces, a CPU device), tested on the development machine. Mesa on Windows and Metal-backed ANGLE on macOS (CGL is deprecated) are not done.
- [~] Interop beyond the handles: **EGLImage between two contexts verified** on Linux (`test_eglimage`: Mesa D3D12 and llvmpipe), after fixing the EGL backend not resolving `egl*` names through `tesseraGetProcAddress`. Not done: dma-buf export/import with fences (the Mesa drivers here lack the extensions), IOSurface (macOS), Vulkan `GL_EXT_memory_object` + semaphores. Each needs a consumer to test against.
- [~] Window attach: EGL window surfaces (X11) and Wayland `wl_surface` done and tested on WSLg (ADR 0014, ABI 0.12.0). macOS `NSView` is designed only.
- [~] The quirks database: now planned as Phase 12.3. The rule is unchanged (no entry without a reproducible symptom and a test); the first entries are the workarounds already in the code.

### 10.4 Release engineering

- [x] **Java bindings for the Phase 8 and probe calls** (`Context.nativeHandles`, `Tessera.prewarm`, `Context.createForWindow`, `Tessera.probe`; JNI and FFM): tested on Windows (both bindings, plus LWJGL identity checks against `WGL`) and on Linux (JNI, `GLX` identity check). Window attach is covered by argument validation only in Java (a real window needs a toolkit; the native tests cover it). The package is now the real one, `io.github.andreasnilsson123.tessera` (Maven `io.github.andreasnilsson123:tessera`).
- [~] **Maven artifacts**: `scripts/assemble-release.py` assembles one multi-platform multi-release jar (natives for Windows, Linux, macOS, `module-info`), sources/javadoc jars, the LWJGL adapter, POMs, a CycloneDX SBOM, checksums and a Maven bundle, reproducibly; verified on a Windows+Linux pair (the assembled jar runs `SelfTest` from its embedded natives on both, and as a named module). `release.yml` drives it from CI with a draft GitHub release. **Not done:** the workflow itself has not run; GPG signing and the Central Portal upload are untested; the macOS native has never run; nothing is published (`docs/releasing.md`).
- [~] **Conan recipe verified** (`conan create` builds, installs and runs a consumer on Linux; also a CI job). **vcpkg port written but untested** (vcpkg could not be run here); neither is submitted to a public registry.
- [~] API reference: `tessera.h` is the C reference (documented in place); Javadoc is generated into the release (`-javadoc.jar`). The C header's comments are Doxygen-style and `doxygen docs/Doxyfile` builds an HTML reference with warnings as errors (verified locally; a CI lint step and a release asset `tessera-<v>-c-api-docs.zip` exist but the release workflow has not run).
- [~] Coverage-guided fuzzing: libFuzzer targets for the C API (`fuzz_api`) and the version parser (`fuzz_glversion`), `fuzz` preset, CI job (1 min) and nightly (10 min); 15.9 M inputs locally, no findings (one harness bug fixed). Not done: fuzzing the JNI glue and Java layer, an independent security review.
- [~] Soak: `nightly.yml` runs 30 min on Linux and 15 min on Windows (software GL) plus the fault sweeps. The 24 h run on real hardware and X resource / Mach port tracking are not done.
- [~] Coexistence matrix filled in: JavaFX {d3d, es2, sw, metal} x OS x Tessera {hidden, offscreen, surfaceless, shared}. Done locally (5 Dec 2026): all four
  surface modes with d3d and sw on Windows (NVIDIA/WGL) and with es2 and sw on Linux (WSLg Mesa), JNI binding; the run checks the granted surface and, for
  `shared`, that a texture of the group is visible. **Not done:** metal; on macOS only `sw`, where CGL grants every mode as surfaceless, the FFM binding, a real Xorg hardware driver, CI (first run pending).

### 10.5 Decisions only the project owner can make (these gate the 1.0 freeze)

- [ ] Is on-screen rendering into caller-supplied windows part of 1.0? (It exists for WGL/GLX; it is the biggest API surface still open.)
- [ ] Minimum GL and GLES version floor (3.2 core? 2.1 compat? GLES 2.0?).
- [ ] Do we ship our own ANGLE/Mesa builds, or only detect system ones?
- [ ] Real package/group names, license, release cadence.
- [ ] **Freeze ABI v1.** Deliberately not done: the ABI changed as recently as 0.7.0 and only one GPU vendor has been tested. Freezing is a one-line version change; living with a wrong freeze is not. Suggested gate: 10.1 (at least AMD or Intel on Windows, and macOS) plus the decisions above plus CI green on a real remote **plus the Phase 12 ABI batch (0.10.0)**, so the freeze is not followed by additive-but-needed fields such as `info.relaxed`, adapter ids and the attempt trace. Also decide here whether "minimum version" means a floor or an exact request (12.2).

**Exit for 1.0:** the 10.1 items that have hardware available are green and recorded in `docs/compat.md`; 10.5 decided; CI has run green at least once; ABI frozen and tagged.

---

## Phase 11 — Feature candidates (post-1.0 unless noted)

New capabilities worth considering, with a recommendation. Items 1, 2, 5 and 7 are done; the rest are not started. Ordered by value per effort.

1. ~~**`tessera-diag` command-line tool**~~ **Done** (`docs/diag.md`): text and JSON report, per-backend strict-request matrix, runs on Windows (WGL) and Linux (GLX, EGL under WSLg); macOS/CGL untested like the rest of CGL.
2. ~~**Capability probe API**~~ **Done**: `tesseraProbe` (ABI 0.6.0), tested on WGL/GLX/EGL with a foreign context current, on the fake backend, fuzzed, and under ASan/UBSan/TSan. Java: `Tessera.probe` (JNI and FFM).
3. **Software/headless fallback backend** (OSMesa or a bundled llvmpipe/WARP path): guarantees `createContext` works on machines with no GPU or broken drivers (CI runners, remote desktops, containers). Related to the "do we ship Mesa" decision.
4. **Windows multi-GPU selection** (10.3) exposed as a config field (`adapterPreference`: default / high-performance / low-power / by LUID), with the same "never silently another GPU" rule used for EGL.
5. ~~**Context-loss recovery helper**~~ **Done** (ABI 0.9.0, ADR 0011): a once-per-context lost callback and `tesseraIsContextLost` (Java `setContextLostListener`, `isLost`); the "recreate and re-share" helper is the existing `tesseraRecreateContext` called from the callback (an automatic in-library recreate would change handles under the application). Tested on the fake backend (mutation-checked); the Java upcalls' event delivery and a real GPU reset are not verified.
6. ~~**Frame pacing helpers**~~ **Done** (ABI 0.10.0, ADR 0012) for window-attached contexts: swap-interval negotiation reported back (what was applied), adaptive-sync availability, and a vsync-off benchmark mode. Only for attached windows; Tessera's own hidden drawables do not present.
7. ~~**Pool improvements**~~ **Done** (ABI 0.8.0): `tesseraPoolTopUp` / `tesseraGetPooledCount` / `tesseraPoolClear` (per-request counts; refilling is a call your own thread makes, Tessera starts no threads), Java `topUpPool` / `pooledContextCount(config)` / `clearPool`, tested on the fake backend and on WGL/GLX/EGL. Only never-used contexts, as before.
8. **Metal/ANGLE path on macOS** and **ANGLE on Windows/Linux** as an alternative GLES provider (10.3), once a loader policy is decided.
9. **More language bindings** over the C ABI, cheap because it is stable and struct-size-prefixed: C#/.NET (P/Invoke), Rust (`-sys` crate), Python (`ctypes`/`cffi`). Only worth it if there is a consumer; the Java layer is the template.
10. **Wayland-native window attach** and **EGL window surfaces** (10.3), if the answer to "on-screen in 1.0?" is yes.
11. **Release hardening**: SBOM, reproducible builds, signed releases, a nightly soak on a self-hosted GPU runner publishing the table to the repo.
12. **Out of scope on purpose** (keep it that way unless the principles change): creating or managing windows for the application, loading GL function pointers for the application beyond `getProcAddress`, wrapping GL itself, input handling. Tessera is the context layer; GLFW/SDL/LWJGL own the rest.

---

## Phase 12 — Context selection depth

Goal: make *choosing* a context as strong as *creating and surviving with* one. Today the negotiation is
declarative and verified (request → plan → create → read back → strict re-check), but the choice itself is
largely delegated to the driver (`configs[0]`, "the server sorts best-first"), failures are explained by one
message, driver knowledge is ad hoc, and the host cannot take part in the decision. These tasks close those gaps
without breaking the principles above: no threads, nothing process-global, nothing silently weaker.

Rules for every item: it lands with a fake-backend test (so it runs in CI without a GPU), a real-driver test where
one exists, and an entry in `docs/compat.md` for what was actually run. Items marked **ABI** change
`tessera.h` and must be batched into one ABI bump (0.10.0) *before* the 1.0 freeze (see 10.5).

### 12.1 Selecting the framebuffer format ourselves

Today: attributes are built per attempt and the first result wins; the relaxation order (samples → sRGB → depth)
is fixed and only logged.

- [x] **Deterministic candidate ranking** (chunk 11, ABI 0.16.0, ADR 0019). One shared function (`format_rank.hpp`) ranks the
  formats each backend lists (WGL: every pixel format by ARB attribute query, or GDI without it; GLX: every FBConfig; EGL: every config):
  no missing requirement, then caveats, smallest excess, exact samples over larger, a native visual, lowest id. Tested against
  reversed, adversarial and 200 shuffled orders (`test_formats`) and against the three real drivers (`formatsExplained`: the first
  format of the list is the one a create takes). **CGL has no enumeration call**: it keeps its ladder (same priority list) and lists
  what the ladder yields; verified on the fake framework and the hosted macOS VM. Deviation: caveats rank before the excess.
- [x] **Say what was relaxed**: `TesseraContextInfo.relaxed` (samples, sRGB, depth, stencil, alpha, colour, version, flags), computed in
  one place from the request and what the driver reports; strict contexts report 0 (checked on every real backend), best effort
  reports what it gave up (64 samples: samples, on all three real drivers). **ABI** (took the info's reserved bytes, size unchanged)
- [x] **Relaxation priority**: `TesseraContextConfig::relaxFirst` (up to four categories, most expendable first; default samples, sRGB,
  depth, stencil; alpha and colour only when listed). Tested on the ranking (the same two formats give opposite winners) and on the CGL
  ladder. **Not verified on a real driver where the two categories conflict**: NVIDIA and Mesa serve every combination tried.
- [x] **Hardware vs. software awareness**: `TesseraContextInfo.accelerated` and `TESSERA_FLAG_REQUIRE_ACCELERATED` (checked on the
  context that was made; falls through to the next backend). Verified: served on all three real drivers, refused with the renderer's
  name on a fake CPU backend and through the probe. **Not yet seen refusing a real CPU renderer**: the hosted runners (GDI Generic,
  Apple Software Renderer) do that in CI. **ABI**
- [x] **Enumerate before you choose**: `tesseraEnumerateConfigs` (WGL 160 formats for depth 24, Mesa GLX 136, EGL 32 on this machine)
  and `configIndex` (a context made with index 2 reports that format's id, on all three real backends, and on the CGL fake). **Not done
  as written**: `tesseraProbe` was not rebuilt on top of it (a probe must really create; the create uses the same ranking). **ABI**
- [x] **Window-format handoff**: `tesseraChooseWindowFormat` for Win32 (pixel format index), and X11 on GLX and on EGL (visual id and
  depth). Tested with windows built by hand from the returned number (plain Win32 calls; raw libX11 `XCreateWindow`) and attached strictly:
  same format id, nothing relaxed, the window's format untouched. **Not offered**: Wayland, ANGLE `HWND` (any format works), macOS. **ABI**

Exit: ranking is order-independent under the shuffle test; every relaxation appears in `info.relaxed`; a host can
choose a format, create its own window with it, and attach under STRICT with no pixel-format mutation.

### 12.2 Version and profile negotiation

Today: a ladder (4.6 → 3.2) exists only for "core/compat with no version"; an explicit version is tried exactly
once; ES is fixed to 2.0 when unspecified; every failed rung is a real driver call.

- [x] **ES ladder** (ABI 0.13.0, ADR 0016): unspecified ES walks 3.2, 3.1, 3.0, 2.0 on every backend that creates by version (EGL, WGL, GLX ES profiles); verified on NVIDIA/WGL (3.2), Mesa D3D12 (3.1) and llvmpipe (3.2). **Not verified:** GLX/WGL ES profiles on a driver that has only `*_create_context_es2_profile` with 3.x.
- [x] **"Minimum" means minimum**: the field is a floor (newest first, down to the request) and `TESSERA_FLAG_EXACT_VERSION` asks the driver for exactly it; the owner's decision (10.5) is still to be recorded, this is the recommendation of `docs/decisions-1.0.md`. Pinned by `test_core` (ladder shapes, every row) and `test_versions` (real drivers: floor = newest on WGL, GLX, EGL, software; exact = 3.3 on NVIDIA; Mesa may answer newer).
- [x] **Remember what worked**: `VersionMemory`, counted on a driver stand-in (5 calls the first time, 1 the second, a changed driver falls back to the full ladder); dropped on the last `tesseraTerminate`. Not shared across processes (on purpose).
- [x] **Map driver refusal codes in one table**: `create_errors.hpp` for WGL, GLX, EGL, CGL, a test per row.
  CI (21 Nov 2026, all green): `test_versions` ran on Windows (WGL on the runner's software GL; ANGLE/WARP now reports ES 3.1 where it reported 3.0 before, the ladder at work), Linux llvmpipe (GLX and EGL) and macOS (CGL: 4.1 for "at least 3.3", as the pixel format dictates).

Exit (met, see above): unspecified ES on a 3.x driver returns 3.x; the second identical create makes no failing driver calls (counted on a driver stand-in); the "minimum" semantics are documented and tested; the owner's decision is the one open part.

### 12.3 Driver quirks, with evidence

This replaces the open "quirks database" item in 10.3. The rule stays: **no entry without a reproducible symptom
and a regression test.** What changes is that the first entries already exist, scattered as one-off code.

- [~] **Driver identity, once per backend** (chunk 12, ADR 0020). **WGL only**: read from the bootstrap context. GLX and EGL have no
  bootstrap context (the GL strings exist only after the first context) and no entry needs them yet, so they are not built. Capture `GL_VENDOR` / `GL_RENDERER` / `GL_VERSION`, the platform
  driver version (Windows driver version string, Mesa version from `GL_VERSION`, EGL vendor) and the extension set
  at bootstrap (the WGL bootstrap context and the EGL/GLX display already exist), expose it read-only to the
  planning code.
- [x] **Data-driven quirk table** (`quirks.def`, ADR 0020, docs/quirks.md). Of the actions below only `ReuseParentFormat` exists: the others
  wait for an entry that needs one. Applied quirks are logged at INFO and are a `TESSERA_ATTEMPT_QUIRK` step in the trace (probe report,
  `tessera-diag`, Java `Attempt.Kind.QUIRK`); `TESSERA_QUIRKS=off|-id|+id`. Entries are `{ id, backend, vendor/renderer match, driver-version range, OS,
  action, evidence, test }`; actions are a closed set (drop an attribute, reorder or skip an attempt, force a
  fallback surface, tolerate an error code, cap a resource count, warn). Applied quirks are logged at INFO with
  their id, reported in `TesseraProbeReport` and `tessera-diag`, and can be switched off with
  `TESSERA_QUIRKS=off` (or per id) so a host can tell whether a quirk is the cause of a problem.
- [~] **Seed it with what this repo already knows**: **one real seed** (`wgl-gdi-generic-share-same-format`). The roadmap's other four are not
  vendor-conditioned in the code (generic, failure-detected or table-by-error-code) or have no second system (the Mesa D3D12 crash), so they
  are not entries; ADR 0020 says why for each. The list that was meant, for reference: (each becomes an entry plus its existing test, then the
  ad-hoc code is removed): WGL `wglMakeCurrent(NULL, rc)` refused by NVIDIA (hidden-window fallback), NVIDIA
  answering an unsupported combination with `ERROR_INVALID_DATA`, GLVND returning a stub for any `gl*` name, one
  current context per thread across GLX and EGL on Mesa, Mesa D3D12 `glXDestroyContext` crash with many live
  contexts (10.1; mitigation = cap/serialise, only if reproduced on a second system).
- [x] **Evidence intake** (`tessera-diag --report`: the `--json` report plus the OpenGL extension list and the applied quirks; display names masked; tested on WGL, 403 extensions). `tessera-diag --report` writes a self-contained, anonymised bundle (identity, extension
  list, per-backend strict matrix, applied quirks, Tessera version) meant to be attached to an issue; a quirk PR
  must reference one. Nothing is sent anywhere.
- [x] **Expiry** (`scripts/check-quirks.py`, ctest `quirks_check`: warns after two minor versions without re-verification, fails after four; the table in `docs/quirks.md` is generated and checked). Each entry carries the driver version it was last seen on; `docs/compat.md` lists entries with no
  re-verification in a release cycle so dead workarounds get removed rather than accumulate.

Exit: the table ships with the one seed there is, it fails its test when disabled (forced on NVIDIA here; on the hosted runner in CI), and no
vendor-name `if` remains in backend code outside the table.

### 12.4 Platforms and hosts - DONE (chunk 9, ABI 0.14.0, ADRs 0014, 0015, 0017)

- [x] **Wayland.** EGL on a `wl_display` the *host* owns: attach to a borrowed `wl_surface` through a `wl_egl_window`, no connection of
  our own, never dispatching the host's queue (ABI 0.12.0, ADR 0014; `display` is the native-display argument). Tested against a real
  compositor (WSLg) with a hand-made client and with GLFW's Wayland window from Java. **Not verified:** a headless weston in CI (not
  added), a mapped surface with frame callbacks.
- [x] **EGL window surfaces on X11 and Windows (ANGLE)**: X11 in 0.12.0; ANGLE `HWND` surfaces in chunk 7 (ADR 0015), run in CI on the
  hosted Windows runner.
- [x] **Attach with an explicit native display on X11** (0.14.0): `TesseraNativeWindow::display` may be the host's `Display*`; Tessera
  reads the server name (`XDisplayString`) and opens its own connection to that server, for GLX and EGL (the host's connection is
  never used: Xlib is not thread-safe without `XInitThreads`). Tested with the default connection and one opened with an explicit
  name (`test_glx`, `test_eglwindow`). **Not verified:** a server other than `$DISPLAY`'s, another screen.
- [x] **Foreign-state matrix**: `docs/coexistence.md` lists what each backend saves and restores (context, draw/read drawable, bound
  EGL API, the other API's thread state, connections, the X error handler) and what is deliberately not preserved (last-error codes),
  written from the `*ForeignOps` code and the tests that check it. The existing coexistence tests already cover context, other-API
  and display ownership; **not covered:** a GLX drawable on a different screen.
- [x] **Detect, don't assume, host threading**: `XInitThreads` detection (0.11.0, ADR 0013) and, new, an EGL display the host already
  initialised is detected (`eglQueryString` before our `eglInitialize`) and logged once; `egl_host_first` runs it in a fresh process.

### 12.5 One way to say "this GPU" - DONE except real targeting on Windows and hardware we do not have (chunk 9, ABI 0.14.0, ADR 0017)

- [x] **Adapter inventory**: `tesseraEnumerateAdapters` (WGL: DXGI, `luid:`; EGL: devices, `uuid:`/`node:`/`index:`; CGL: renderers,
  `cgl:0x...`; GLX lists nothing). Java `Tessera.enumerateAdapters()`. Integrated vs discrete on Windows is a memory heuristic.
- [x] **One selection field**: `TesseraContextConfig::adapter` (the last reserved bytes, size unchanged), honoured by WGL (as a LUID,
  verified), EGL (device platform, one display per device) and CGL (renderer id), `UNSUPPORTED` on GLX, never replaced by another GPU;
  `TESSERA_EGL_DEVICE` stays as the environment spelling.
- [x] **Report who served the context**: `TesseraContextInfo::adapter` and `adapterClass` on every backend (GLX: class only).
- [x] **CGL renderer selection**: `kCGLPFARendererID`, offline renderers allowed as the last attempt (cost documented in ADR 0017).
  Verified against the fake CGL (3 renderers, one offline, one software) and, in CI, the real framework on the macOS VM.
  CI (21 Nov 2026): on the real macOS framework the hosted VM has one renderer, `cgl:0x01020400` (Apple Software Renderer, software),
  which serves the default context and is selected by its own id; its id carries bits beyond the 0x20400 family (the family mask is
  applied). The Windows runner has Hyper-V's adapter next to WARP (two adapters of one vendor, both "Microsoft"): an explicit,
  verified id is reported as requested there, and a default context's adapter is unknown (ambiguous), as designed.
- [ ] **Real targeting on Windows** (`WGL_NV_gpu_affinity`, `WGL_AMD_gpu_association`): not done; there is still no hardware here that
  exposes them. Windows stays verify-only.
- [~] **Hybrid-laptop advisory**: implemented and logged once per process; the decision is a pure function covered by unit tests with fake
  adapter lists. **Not verified on a real hybrid machine** (this one has a single GPU plus WARP), so no claim that the advice appears
  where it should on one.

### 12.6 Loss and reset beyond polling - DONE except the real reset (chunk 10, ABI 0.15.0, ADR 0018)

- [x] **Opportunistic polling**: a robust context with reset notification is checked inside `tesseraMakeCurrent` and `tesseraSwapBuffers`;
  the lost callback fires without the application polling; opt-out `TESSERA_FLAG_NO_RESET_POLL`; still no Tessera threads. Tested on the
  fake backend (swap, make-current after a reset while away, the opt-out, contexts without reset notification) and, through the real
  upcalls, in Java.
- [x] **Recreate onto a different adapter**: `tesseraRecreateContextWithPolicy` (same adapter / any hardware / allow software) with
  `ADAPTER_CHANGED` and `SOFTWARE` reported; the share-group rule unchanged (an empty group when the new device cannot share). Tested on a
  fake backend with two GPUs and a CPU device (removal, fallback, refusal); the Java SelfTest runs all three policies on the real driver.
- [ ] **Real reset test** (10.1): **not done, waiting for the owner's go-ahead** (it can blank the screen). Claims stay "fake backend only".
- [x] **Distinguish loss causes**: `tesseraGetLossCause` (`GPU_RESET`, `DEVICE`, `WINDOW_GONE`) and `TESSERA_ERROR_WINDOW_GONE`. WGL and GLX
  window-gone are verified on real windows; the EGL case is implemented but Mesa's X11 platform does not report it (the swap passes).

### 12.7 Sharing, explained - DONE (chunk 10, ABI 0.15.0, ADR 0018)

- [x] **Preflight**: `tesseraCanShare` with reasons (parent lost, API, profile, backend, adapter, display, format); on every real backend
  the verdict is compared with the real create for ten request variants (`sharingExplained`), on the CGL fake and fake backends for the
  rest. **Not verified:** CGL on a real Mac beyond the hosted VM, and a "yes" is never a promise.
- [x] **Introspection**: `tesseraGetShareGroup` (group id, members, alive); Java `Context.shareGroup()`.
- [x] **Cross-format sharing on WGL/GLX**: measured on NVIDIA/WGL (a different depth-buffer size breaks it, nothing else tried does), Mesa
  GLX D3D12 and EGL D3D12/llvmpipe (nothing breaks it); the library now reuses the parent's pixel format on WGL when it serves the
  request, and refuses a deeper one with a reason. The "ranking in 12.1" part waits for 12.1 itself. **Not measured:** AMD, Intel, a
  non-GLVND Linux driver.

### 12.8 Explaining a failed selection

- [x] **Attempt trace** (chunk 11, ABI 0.16.0): `tesseraGetAttempts` (the calling thread's last create, probe, attach, enumeration or
  window-format call; 64 steps), `TesseraProbeReport.attempts`, and a DEBUG log of the trace on any failed create. Steps: formats tried
  (with the shortfall: "no format has 64 samples (the most is 16)"), version rungs with the driver's refusal, window surfaces, backends
  that declined. Tested on a fake backend (order, stride, bounds, thread isolation, old struct sizes) and on the real drivers.
- [x] **`tessera-diag --explain SPEC`**: prints the request, the result, the attempt trace and the smallest change that works (each edit
  alone, or together when no single one is enough). Every trial is a real `tesseraProbe`, so the ranking and the version ladder are the
  library's. Seen here: 64 samples -> "lower the samples to 16" and "allow best effort"; depth 32 -> "lower the depth buffer to 16 bits".
  Text and JSON; ctest `diag_explain`, `diag_explain_usage`.
- [x] **Compat table from data**: `compat-from-diag.py --embed/--check-doc`; the generated block of `docs/compat.md` (two machines) is
  checked against the stored `tessera-diag --json` runs by ctest `compat_doc`. The hand-written rows (hosted runners, macOS) remain: they
  have no stored run.

### Suggested order

| Order | Item | Why first | Touches ABI |
|---|---|---|---|
| 1 | 12.1 relaxed-report + acceleration class | cheapest honest-answer gain; unblocks CI-style "software returned" cases | yes |
| 2 | 12.3 quirk table with seed entries | turns existing ad-hoc code into tested data; needs no new hardware | no |
| 3 | 12.8 attempt trace | makes every later item debuggable | yes |
| 4 | 12.1 ranking + enumerate + window-format handoff | the largest structural gap; biggest integration win | yes |
| 5 | 12.2 ES ladder + version cache + "minimum" decision | small, mostly internal; one owner decision | maybe |
| 6 | 12.5 adapter inventory/selection/report | needs hybrid/multi-GPU hardware for real confidence | yes |
| 7 | 12.6, 12.7 | depend on 12.1/12.5 shapes | yes |
| 8 | 12.4 Wayland and host-display attach | needs a compositor in CI | yes |

Items 1, 3, 4, 5, 6, 7 and 8 together are the **0.10.0** ABI batch: do the ABI-touching parts in one bump so the
1.0 freeze is not preceded by a string of small breaking releases.

---

## Phase 13 — Source SDK (build the core into your own project)

Goal: let others take Tessera's **source** and build it for the platforms *they* support, instead of consuming our
prebuilt libraries. The SDK is a source distribution plus the machinery that makes it safe to embed: a manifest,
a build that behaves when vendored, compile-time switches for what to include, a way to add a platform, and CI that
proves the archive builds from a clean directory. We publish **no binaries** as part of it.

Why this is cheap for Tessera, and where it is not (read from the tree, not assumed):

- Tessera has **no third-party dependencies** and the whole library is about 68 files / 11k lines. GL, EGL, X11 and
  CGL are reached through `dlopen` / `LoadLibrary`, so an embedder needs no GL or X11 development packages; the
  only link-time needs are `gdi32`/`user32` (Windows), `dl` and threads.
- `tessera_export.h` is hand-written and `TESSERA_STATIC` already exists, so a static build with a clean C ABI works
  today.
- Was not embeddable as-is (all fixed in Phase 13): the root `CMakeLists.txt` called `include(CTest)` (a `BUILD_TESTING` cache entry in the parent), built the tests and `tessera-diag` by
  default, added install rules to the parent's `cmake --install` and configured CPack; its `CMAKE_CXX_STANDARD` / PIC / visibility `set()`s overrode the embedder's own choices for
  Tessera's targets; the source list lived only inside that file; backends were chosen by `WIN32`/`UNIX` checks rather than by the embedder; `env.cpp` let `TESSERA_*` environment
  variables steer a shipped product; and the backends used `dynamic_pointer_cast`, so RTTI was a hidden requirement.

Rules for every item: nothing here may change the C ABI's behaviour; a feature that is compiled out still exports
its symbol and returns `TESSERA_ERROR_UNSUPPORTED` (the ABI check must pass on every configuration). Every recipe
we document is built by CI from the SDK archive, never from the full repository.

### 13.1 One list of sources

- [x] **A machine-readable source manifest**: `cmake/sources.json` lists every file under `src/` and `include/` by
  component (`core`, `wgl`, `glx`, `egl`, `cross_api`, `cgl`; each with the platforms it is built for). The root
  `CMakeLists.txt` and `cmake/tessera-embed.cmake` read it through `cmake/TesseraSources.cmake` (CMake re-configures when
  it changes); `scripts/check-sources.py --list` prints the compile units for a platform. **Not in the manifest yet:** the
  JNI glue under `bindings/java`, the diag tool and the tests (they are add-ons, to be listed when the archive generator
  exists, 13.6).
- [x] **A test that the manifest is complete**: ctest `sources_check` / `sources_check_selftest` (`scripts/check-sources.py`)
  fail if a file under `src/` or `include/` is not listed, a listed file is missing, a file is listed twice, a compile
  unit is filed as a header or the reverse, the schema is wrong, or a quoted `#include` points at a file that is not
  listed; the self-test makes eight such mutations and requires each to be reported. Passes on Windows (MSVC) and Linux
  (gcc, Ubuntu 22.04).
- [x] **A public/private line that is enforced:** the manifest has a separate `public_headers` list and the check requires
  every other file to be under `src/`; stated in `docs/sdk.md`; the archive's own `README.md` (generated by `make-sdk.py`) says what is
  public and what is not.

### 13.2 A build that behaves when vendored

- [x] **No leakage into the parent build.** Language level, PIC and visibility are now properties of Tessera's own
  targets (`tessera_apply_target_defaults`); the directory-wide `CMAKE_*` defaults, `include(CTest)`, tests, tools and
  `TESSERA_INSTALL` (install rules, CMake package, CPack) default on only when Tessera is the top-level project, and an
  embedded Tessera follows the parent's `BUILD_SHARED_LIBS` (static when unset). Test: `tests/embed` is a stand-in parent
  (C++20, default visibility, PIC off, no CTest) that vendors this checkout and asserts at configure time that its own
  settings are unchanged, no `BUILD_TESTING` cache entry and no `test_*`/`tessera-diag` targets appeared, `tessera` is
  C++17 and static, its own target is still C++20; then builds and runs a C consumer and checks that the parent's
  `cmake --install` installs nothing of Tessera's and CPack was not configured. Mutation-checked by hand
  (`-DTESSERA_INSTALL=ON` installs 11 Tessera files, which the test rejects; `-DTESSERA_BUILD_TESTS=ON` creates test
  targets, which the configure-time asserts reject). Ctest `embed_subdirectory`; passes on Windows (MSVC, VS generator)
  and Linux (gcc, Makefiles). **Not tested:** macOS through this path; `FetchContent` (it is `add_subdirectory` underneath,
  but no job fetches).
- [x] **A tiny entry point for embedders**: `cmake/tessera-embed.cmake` (`include()` after `project(... C CXX)`) defines
  `Tessera::tessera`, a static library from the manifest, with no tests, tool, Java, install or packaging, and without
  reading or changing the caller's `CMAKE_*` settings; Tessera's warning flags are opt-in (`TESSERA_EMBED_WARNINGS`).
  Ctest `embed_embed`, same checks and platforms as above. **Not tested:** `ExternalProject`.
- [x] **A recipe with no CMake at all**: `cmake/build-recipe.py` (in the archive) reads the manifest and prints, or with `--run` executes, the
  compiler lines for MSVC, gcc and clang (`--json` gives them as data, `--define`/`--cxxflag` pass switches and flags, `--cxx`/`--ar` select a cross
  compiler). `tests/recipe/run.py` runs exactly those lines, with no CMake in between, links the embed test's consumer against the result and
  runs it; the consumer asserts the backends and features the library reports. Passing here (ctest `recipe_*`, and from the archive in
  `sdk-smoke.py`): MSVC static, shared, unity, deterministic, without RTTI, strict, a switch variant with `TESSERA_NO_ENV`, x86 (run) and ARM64
  (built and linked); gcc 11 and clang 14 on Linux: static, shared, unity, deterministic, without RTTI, strict, a switch variant, aarch64 cross
  (built and linked). **Not run:** macOS (the Apple `libtool -D` archive step in particular), 32-bit Linux (`recipe_gcc_m32` skips here for want of
  32-bit C++ libraries), gcc 13 and clang 18 (CI), MinGW and clang-cl.
- [x] **Optional unity build**: `build-recipe.py --unity` writes one translation unit per component (core, wgl, glx, egl, cross_api, cgl) that
  includes the component's files. The ODR question was answered by trying: no two files of a component clash, on MSVC, gcc and clang, so no source change
  was needed; the compile-and-run tests (`recipe_*_unity`, the unity legs of `sdk-smoke.py`) run the embed consumer, and the unity builds are also
  checked for determinism.
- [x] **Offline and deterministic.** `scripts/check-offline.py` (ctest `offline_check`, with a self-test of ten mutations) fails on `FetchContent`,
  `ExternalProject`, `file(DOWNLOAD)`, `execute_process`, `add_custom_command`, `configure_file`, `try_compile`, a `find_package` other than Threads
  (Java for the optional bindings) or `find_program` in the build files, and on `__DATE__`/`__TIME__`/`__TIMESTAMP__` in the source. Two builds of the
  same source give the same object files and library, byte for byte (`--deterministic` in the recipe tests, MSVC with `/Brepro`, GNU with `ar rcsD`;
  mutation-checked: without `/Brepro` the MSVC objects differ). Checked on MSVC, gcc and clang.

### 13.3 Compile-time switches for what gets included

Today the platform decides; the embedder should.

- [x] **Backend selection**: `TESSERA_WITH_WGL`, `_GLX`, `_EGL`, `_CGL`, `_SOFTWARE` (CMake options of the root build, plain variables
  before `include(tessera-embed.cmake)`, `-D` for a hand-written build); defaults are the platform's. `src/core/build_config.hpp` is the
  one place that supplies the defaults and rejects impossible combinations; `platform/builtin.cpp` registers exactly what is
  compiled in; `cmake/sources.json` names the option that governs each component, so a backend that is off is not compiled.
  `cross_api` has empty stand-ins when only one of GLX/EGL is built (it replaces the `_WIN32` copy that lived in
  `egl_backend.cpp`). Tested: default, EGL off, native backend off (EGL only), and everything off with `TESSERA_NO_ENV`
  (`embed_*` ctests, each asserting the backend mask the library reports; the last also that creating a context returns
  `UNSUPPORTED`), and the same four legs on the unpacked SDK archive (`sdk-smoke.py`). Windows (MSVC) and Linux (gcc) pass;
  macOS and BSD have not run it. **Limits:** `TESSERA_WITH_SOFTWARE=0` stops the CPU renderer being *registered* (its code
  stays in the EGL unit); Tessera's own tests assume the defaults, so the root CMake refuses tests together with a
  non-default switch; ADR 0021.
- [x] **Feature trimming**: `TESSERA_WITH_POOL`, `_WINDOW_ATTACH`, `_DXGI` (Windows), `_TRACE`, `_QUIRKS`. An entry point of a part that is left out keeps its
  symbol and returns `UNSUPPORTED` (a count returns 0); `tesseraGetBuildInfo().features` (`TESSERA_FEATURE_*`, ABI 0.18.0: a field taken from the reserved
  space) says what a library has, `tessera-diag` prints it. What each removes: the pool's code; `dxgi1_6.h` and the DXGI code; the trace recorder; the
  quirk table (the table is empty, nothing applies). **`TESSERA_WITH_WINDOW_ATTACH=0` removes nothing from the binary**: it makes the four attach entry points
  refuse, because the backends' window code is interleaved with what every context needs. Tested (`features_default`, `features_all_off`, `features_no_pool`,
  `features_no_trace`, ctest): the reported mask, and that every missing part answers `UNSUPPORTED` while the present ones do not (mutation-checked for
  trace and DXGI). The quirk switch is covered by the mask only (no test runs a driver that would need a workaround without it). ADR 0022.
- [x] **Environment policy**: `TESSERA_NO_ENV` (CMake option, embed variable, or `-D`) makes every `TESSERA_*` variable inert. All of
  them are read through `readEnv()` / `envIsSet()` in `core/env.cpp`; `scripts/check-env-policy.py` (ctest `env_policy`, with a
  self-test of four mutations) fails on any other read of a `TESSERA_*` name and on a variable `docs/environment.md` does not
  describe. **Its first run found** one stray `getenv("TESSERA_NO_XINITTHREADS")` in the GLX backend (now `envIsSet`, which keeps
  "set to anything, even empty" semantics) and two undocumented variables (`TESSERA_QUIRKS`, `TESSERA_TEST_LOSE_ON_SWAP`, now
  documented). Proved end to end: a consumer sets `TESSERA_BACKEND=bogus`; a normal build logs the unknown backend, a
  `TESSERA_NO_ENV` build does not (mutation-checked by making `readEnv` ignore the switch: the test then fails). System variables
  (`DISPLAY`) still apply.
- [x] **Loader defaults**: `TESSERA_DEFAULT_BACKENDS`, `TESSERA_DEFAULT_EGL_LIBRARY`, `TESSERA_DEFAULT_GLX_LIBRARY`, `TESSERA_DEFAULT_CGL_LIBRARY` (CMake
  strings, `-D` with a string literal by hand). They apply when the matching `TESSERA_*` variable is unset, and always under `TESSERA_NO_ENV`; a library that
  is named and does not load is **not** replaced by the system's (ADR 0015's absolute-path rule for Windows still holds; forward slashes are accepted and
  turned into backslashes in `DynamicLibrary::openPath`). `TESSERA_BUILD_FLAG_PINNED_DEFAULTS` marks such a build. Tested (`defaults_backend_list`,
  `defaults_backend_list_no_env`, `defaults_library_pinned`, `defaults_glx_library_pinned`): the log names the compiled-in source, the request answers
  `UNSUPPORTED` with no fallback to the system's library, the environment wins over the compiled-in list, and `TESSERA_NO_ENV` leaves only the compiled-in
  one; mutation-checked for the backend list and the EGL path. **Not tested:** a *working* vendored library (no ANGLE or Mesa copy here to point at),
  macOS (`TESSERA_DEFAULT_CGL_LIBRARY` is covered by a leg that macOS CI will run).
- [x] **Symbol prefix**: `TESSERA_SYMBOL_PREFIX=acme_` renames every exported function through `include/tessera/tessera_prefix.h` (reached from
  `tessera_export.h`; no source is edited) and, with `-Dtessera=acme_tessera` (CMake adds it), the C++ namespace, so two static copies share no internal
  symbol either. `abi-check.py` checks that the list renames exactly the declared functions and, with `--lib F --prefix P`, that a library exports exactly
  `Ptessera*` and nothing under the plain names. A prefixed shared library is also named with the prefix. **Test `prefix_four_copies`**: an unprefixed copy and
  three prefixed ones in one process (three static in one executable, one inside a plugin library), each with its own log callback, last-error text, init and
  environment, and, on a machine with a driver, each copy's context kept current while each other copy creates and destroys one (12 ordered pairs, real
  contexts on NVIDIA/WGL and Mesa/GLX). **It found two bugs:** the Windows host-window class name was only unique per process (two copies in one executable both
  registered `..._0`; fixed, mutation-checked), and the namespace rename cannot live in a header (`quirks.hpp` opens the namespace before the export header is
  reached). `prefix_shared_exports` covers the root CMake path and found that a prefixed shared build exported the plain names (a variable overwritten in
  the wrong order). ADR 0022. **Not tested:** macOS, the prefix with the Java wrappers.
- [x] **Linking modes documented and tested** (docs/sdk.md "Linking modes"): static into a program (`tests/embed`); static into a plugin library with hidden
  symbols (the plugin of `prefix_four_copies`); static with the C API re-exported (`TESSERA_EMBED_REEXPORT` / `TESSERA_REEXPORT`, the archive linked whole;
  `linking_reexport` builds a shared library with the static copy inside, links a program to it, calls the API through it and checks that its exports are exactly
  the header's functions; mutation-checked by dropping `/WHOLEARCHIVE`).

### 13.4 Toolchains and targets, stated honestly

- [x] **Requirements as a contract** in `docs/sdk.md` ("C++ standard", "Requirements"). C++17 and nothing newer; CMake builds Tessera's targets as C++17 whatever the
  parent uses (C++17 and C++20 parents, `tests/embed`); `tessera_export.h` refuses another level at the first include (ctest `cxx_standard`); the C header is
  proven usable from C++11 (C++14 on MSVC), with `-fno-exceptions -fno-rtti` and warnings as errors (a step of every recipe test). **RTTI is not required**
  (decided and done): the eight `dynamic_cast`s became a tag compare (`TESSERA_CONTEXT_CLASS_TAG`, `contextCast<T>`); the whole library is built and tested with
  `-fno-rtti` / `/GR-` (`recipe_*_no_rtti`; MSVC with C4541 an error, because it only warns about a `dynamic_cast` it cannot honour; mutation-checked by
  putting one back). **Exceptions stay required** and the page says so: `guarded()` catches everything at the C boundary; a `-fno-exceptions` build is not
  supported and not tried. Compilers that have run here: MSVC 19.38, gcc 11.4 and clang 14 (Linux); gcc 13, clang 18 and Apple clang only in CI.
- [~] **Compile-only CI for targets we cannot run**: done here with the recipe: Windows **x86** (built, and *run* under 64-bit Windows: `windows-x86`), Windows
  **ARM64** (built and linked), Linux **aarch64** (gcc cross, built and linked). `ci.yml` has `cross-linux` (aarch64, 32-bit x86 with `g++-multilib`, strict sets;
  fails rather than skips) and `cross-windows` (x86 run, ARM64 informational). **clang-cl** (16.0.5) builds through the recipe's MSVC command lines, static, shared and under `/W4 /WX` (which found an
  unused constant), and its consumer runs. The **macOS universal** recipe test passed in CI (5 Dec 2026). **Not done:** MinGW-w64 (the one here is GCC 6.3, which cannot
  do C++17), a FreeBSD build and an Android NDK build for the EGL path; 32-bit Linux built and passed in CI (5 Dec 2026, `recipe_gcc_m32`).
- [x] **A support table with three words, not one** (docs/sdk.md "Targets, in three words"): *tested* (a recorded run), *builds* (compiled and linked,
  never run), *untested*. Today: Windows x64 and Linux x64 tested; Windows x86 tested as far as the consumer runs (no context made); Windows ARM64 and Linux
  aarch64 builds; macOS CI-only; FreeBSD, MinGW-w64, clang-cl and Android untested. Nothing moves up without a recorded run.
- [x] **Embedder-strict warnings.** The public header compiled as C++11/14/17/20 and with `-fno-exceptions -fno-rtti -Werror` (every recipe test). The strict sets are tests
  (`recipe_gcc_strict`, `recipe_clang_strict`, `recipe_msvc_strict` = `/W4 /WX /analyze`), spelled out in docs/sdk.md with the groups left out and why (not
  `-Weverything`, so that a newer compiler cannot break the build with a group that did not exist). Building them found: the header's C casts (macros and inline
  helpers; every embedder using `-Wold-style-cast` saw them; now `static_cast` in C++, the C text unchanged so the ABI baseline did not move), and `/analyze`'s
  C28020, a real latent overrun in `keyOf` (a loop wrote one slot per element of a vector of unbounded length; now bounded). **Not run:** gcc 13 and clang 18 on
  these sets (CI), and clang-tidy on the new code (the `lint` job).
- [x] **Cost report**: `scripts/cost-report.py` builds five configurations with the recipe and reports the static library size and a clean one-core build time (table or
  JSON); CI runs it on three OSes and keeps the result (`cost-report` job). This machine (docs/sdk.md has the table): Windows MSVC default 6275 KiB / 20 s,
  core alone 2494 KiB / 10 s; Linux gcc 11 default 818 KiB / 16 s, core alone 353 KiB / 8 s. The numbers belong to the machine; only the order of the rows is meant to carry.

### 13.5 Adding a platform or a backend

For a platform we do not ship (a BSD, a console, an embedded Linux, a vendor's GPU stack).

- [x] **`docs/porting.md`**: the `Backend` / `ContextObject` contract as a checklist built from the ADRs (failure codes and `UNSUPPORTED` without side effects; the caller's
  context; never terminate a shared display; format ranking; version as a minimum; flags and `relaxed`; sharing; adapters; threads; loss; tracing; quirks; the loader
  and the environment policy), the CGL backend as the worked example (a complete backend, compiled and tested on every platform against a fake library), how to add the
  backend to a build, how to test it. In the archive.
- [x] **A conformance suite a port can run**: `porting/conformance/tessera_conformance.c`, one C file, **public API only** (so a port compiles it against its own library),
  writes text and JSON (a `backends` array with `checks`, the shape of `tessera-diag --json`). Per backend, 17 checks: a default context and what it reports; the requested
  version as a minimum (strict and best effort); an impossible strict request (`NO_MATCHING_CONFIG` with a message); best effort with `relaxed` set; a 32-request matrix
  of colour/depth/stencil/samples; the ranked format list and `configIndex`; the thread rules; sharing and the share group; swap interval, swap, swap control; hostile
  arguments and stale handles; probe; the attempt trace; the pool; 40 creates and destroys; loss and recreate (a build with `TESSERA_TEST_HOOKS`). Three are skips with a
  reason, by design: the foreign-context guard and the fault sweep need the platform's own API (each shipped backend has them in `tests/test_<backend>.cpp`; the page tells a
  port to write its own), and loss without the hook. **Results here:** WGL 16 passed, 0 failed, 3 skipped on NVIDIA; the null backend 16/0/3 (17/0/2 with the hook, ctest
  `extra_backend_null_loss`). **The suite can fail:** it caught a backend returning `PLATFORM` for an impossible request (three checks) and one that overstates its sample count
  (one check). It found a wrong assumption of mine on the way (a version of 99 is refused by the core as out of range before any backend is asked). **Not split out of the
  existing backend tests:** they stay as they are; the suite is new, written against the public API.
- [x] **A registration hook that needs no edits to Tessera's files**: `TESSERA_EXTRA_BACKENDS_HEADER` (a file name) declares
  `void tessera::registerExtraBackends(std::vector<std::shared_ptr<tessera::Backend>>&)`; `TESSERA_EXTRA_SOURCES` and `TESSERA_EXTRA_INCLUDE_DIRS` add the sources (CMake root build and
  `tessera-embed.cmake`; `-D` by hand). Called once per `tesseraInit` after the built-in backends; the extras are named like any other. A C++ source interface: not exported, versioned
  by `TESSERA_BACKEND_API_VERSION` (1), and the embedder's header `static_assert`s it. `tesseraGetBuildInfo` reports `TESSERA_BUILD_FLAG_EXTRA_BACKENDS`. ADR 0023.
- [x] **A template backend**: `porting/null_backend/` (in the archive), a complete backend that talks to no driver, every platform call marked `PORT:`, using the shared format ranking,
  flags, sharing and configs. Ctest `extra_backend_null` vendors Tessera with *every* built-in backend off and the null backend as the only one, and runs the conformance suite
  against it: passes. `scripts/sdk-smoke.py` repeats it from the unpacked archive.

### 13.6 Producing the archive

- [x] **`scripts/make-sdk.py`** builds `tessera-<version>-sdk-src.{zip,tar.gz}` (one top-level directory) from the working tree or,
  with `--ref`, from a tag/commit exactly as committed (`git archive`): the files of `cmake/sources.json`, the root
  `CMakeLists.txt` and the CMake it reads, the licence files, `docs/sdk.md`, `docs/abi-policy.md`, a generated `README.md` and
  `tessera-sdk.json` (version, ABI, commit, components, every file with size and SHA-256); 80 files, about 190 KB zipped. It
  **refuses** a tree that does not match the manifest (via `check-sources.py`), any file with a NUL byte or invalid UTF-8, and
  a missing licence file. **Not in it yet:** the optional add-ons (tests, `tessera-diag`, the JNI glue, later the conformance
  suite): the tests need most of the repository (scripts, compat samples, ADR links), so they are a separate decision.
- [x] **Reproducible and checkable**: files are read as LF, sorted, stamped with one time (`SOURCE_DATE_EPOCH`, else the commit
  time) with fixed owner and mode, and the gzip header carries no name or time; `make-sdk.py --self-test` (ctest
  `sdk_make_selftest`) requires two builds to be byte-identical, a CRLF working tree to give the same bytes as an LF one, zip and
  tar to hold the same files, and every hash in `tessera-sdk.json` to match. A CycloneDX SBOM (`.cdx.json`, every file with its
  SHA-256) and a `.sha256` file accompany the archives. Checked by hand: a Windows (CRLF checkout) and a Linux build give the
  same SHA-256 for 78 of 79 files, the exception being the generated README, which names the commit. **Honest limit:** the
  archive *bytes* are the same only for the same Python/zlib; the file contents and `tessera-sdk.json` are meant to be the same
  everywhere (the CI job below compares them across three OSes). The SBOM does not reuse `assemble-release.py` (a different,
  small document).
- [~] **SDK smoke job in CI** (and `release.yml`): `scripts/sdk-smoke.py` unpacks the archive into an empty directory, verifies every file against `tessera-sdk.json`, then builds it
  with nothing but the unpacked copy as Tessera's source: a C++17 parent that `include()`s `cmake/tessera-embed.cmake`; a C++20 parent that `add_subdirectory()`s the root; the four
  switch configurations; four prefixed copies side by side and the root build as a prefixed shared library; `FetchContent` with the archive as the URL; the template backend with the
  conformance suite; the no-CMake recipe (static, unity, deterministic); and the SDK's own root `CMakeLists.txt` as the top-level project (shared library, install, a separate project
  using `find_package(Tessera)`), then the shared library's exports against the ABI baseline. Where a driver exists the consumers create contexts from the libraries they built.
  CI: jobs `sdk-smoke` (Ubuntu, Windows, macOS; zip and tar.gz; `--require-clean`) and `sdk-same-everywhere`, and a release job `sdk`. **Passed here:** Windows (MSVC, from the zip) and Linux (gcc 11 and clang 14, Mesa over Direct3D 12, from the tar.gz), every leg above, with real contexts from the libraries it built (GL 4.6 NVIDIA/WGL; D3D12 Mesa/GLX) and the conformance suite 16/0/3 against the template backend. It found two bugs of the smoke test itself on the way (a Windows path with backslashes inside a generated CMake string, in FetchContent and in the extra-backend project). **Not run:** the CI jobs on a remote (the first run is recorded below), macOS.
- [~] **A release asset**: `release.yml` builds the archive from the tagged commit (`--ref`), smoke-tests the zip and the tar.gz, and
  attaches `tessera-<v>-sdk-src.zip`, `.tar.gz` and `.cdx.json` to the draft release and `SHA256SUMS`. **Not run;** `docs/releasing.md`
  does not mention it yet.
- [~] **Updating a vendored copy**: `make-sdk.py --previous <older archive|tessera-sdk.json>` writes `tessera-<v>-sdk-changes.md`
  (ABI change, components added/removed, files added/removed/changed; tested). Deterministic ordering and line endings keep a
  vendored-copy diff readable. **Left to the maintainer:** new compile switches and new system libraries, which a file list cannot
  show (the page has a marked place for them); a release step that calls it with the previous release is not wired.
- [x] **What the licence asks of a vendor**: the archive's `README.md` and `docs/sdk.md` say to keep `LICENSE` and `NOTICE` with
  vendored code (not legal advice).

### 13.7 Integration recipes (only ones CI builds)

- [x] `docs/sdk.md` ("Ways to bring it into your build", "Without CMake", "Symbol prefix", "Linking modes", "Recipes"), each exercised by a test: (a) **FetchContent**
  (`recipe_fetchcontent` with the checkout; `sdk-smoke.py` with the archive as the URL); (b) a vendored directory with `add_subdirectory` (`embed_subdirectory`); (c) **plain compiler
  lines** (`recipe_*`); (d) a static copy inside a plugin or engine library, hidden or re-exported, with a prefix (`prefix_four_copies`, `linking_reexport`); (e) **an application's own
  native library** carrying the JNI glue and a static Tessera: `bindings/java/src/jni/tessera_jni.cpp` is in the archive, and `java_jni_app_library` and
  `java_shutdown_app_library` run the Java self-test and shutdown test through `-Dtessera.library.path=my_app_native.dll` (JNI binding; the FFM binding resolves the C API by name and so
  needs it re-exported, not run). **(f) Meson and Bazel snippets: not provided** (the item said "only if someone needs them and CI builds them"; `build-recipe.py --json` is their input).
  **Gradle is not run** by any test: Android's `externalNativeBuild` drives the same CMake file.
- [ ] Out of scope on purpose: package-manager integration for the SDK itself (the existing vcpkg and Conan ports
  stay the binary route), a Tessera-owned build system, and any promise about a platform marked "builds".

### Decisions for the owner

- [~] Does the SDK promise a C++ extension surface (13.5), or only the C API plus a documented-as-unstable backend
  hook? Recommendation: the latter, versioned separately. **Implemented as recommended, pending your decision:** `TESSERA_EXTRA_BACKENDS_HEADER`, versioned by `TESSERA_BACKEND_API_VERSION`, not exported.
- [~] Default for `TESSERA_NO_ENV` in the SDK: off (same behaviour as the shipped library) with a prominent note.
  Recommendation: off. **Implemented as recommended, pending your decision** (docs/environment.md and docs/sdk.md say what the option does).
- [~] Is `-fno-rtti` a supported configuration (13.4)? Recommendation: yes, if the change is a small tag instead of
  `dynamic_pointer_cast`; otherwise document RTTI as required. **Implemented as recommended, pending your decision:** a tag, built and tested without RTTI on three compilers.
- [~] Does the SDK gate 1.0? Recommendation: **no**, apart from the additive ABI of this phase (`tesseraGetBuildInfo` and what 0.17.0 and 0.18.0 added to it: features, flags,
  taken from reserved space), which should join the pre-freeze ABI batch; the rest is build and packaging work that does not touch the frozen surface. **ABI is at 0.18.0 and additive only.**
- [ ] Where the archive is hosted and what it is called (same naming decision as 10.5).

### Suggested order

| Order | Item | Why first | Touches ABI | Needs |
|---|---|---|---|---|
| 1 | 13.1 manifest + completeness test | everything else reads it | no | **done** |
| 2 | 13.2 no leakage into the parent build, embed entry point | the part most likely to fail an embedder on day one | no | **done** (with the recipe, unity and determinism) |
| 3 | 13.6 `make-sdk.py` + SDK smoke job (Windows/Linux/macOS) | proves the archive builds with nothing else around | no | CI (**done locally**; passed locally on Windows and Linux; the CI jobs: first remote run pending) |
| 4 | 13.3 backend and feature switches, `TESSERA_NO_ENV`, loader defaults | the embedder's control over what ships | `tesseraGetBuildInfo` and its fields only | nothing (**done**) |
| 5 | 13.3 symbol prefix + two-copies test | needed before anyone embeds next to another copy | no | nothing (**done**: found two bugs) |
| 6 | 13.4 requirements contract, RTTI decision, strict-warning job | turns "builds for me" into a stated promise | no | (**done**; decisions implemented as recommended) |
| 7 | 13.7 recipes | only the ones CI already builds | no | (**done**) |
| 8 | 13.5 porting guide, conformance suite, extra-backend hook | the part that enables new platforms; largest effort | no | (**done** with a template backend; a real second platform would prove it further) |
| 9 | 13.4 cross-compile jobs (ARM64, 32-bit, MinGW, BSD, Android) | "builds" rows; cheap once the recipe exists | no | **partly done**: x86, ARM64 (Windows), aarch64 (Linux); 32-bit Linux in CI; clang-cl (Windows); macOS universal in CI; MinGW, BSD, Android open |

---

## Next chunks (planned 2026-11-19)

Phases 10 and 11 above are the backlog; this is the order to work through it. Each chunk is a unit that can be finished, tested and committed on its own. "Needs" says what, besides this machine (Windows 11 + NVIDIA, WSL Ubuntu with Mesa) and GitHub Actions, a chunk depends on.

### Chunk 1 - Remote CI and release pipeline proof - DONE
- [x] Both macOS jobs green (first real CGL run 19 Nov 2026: `test_cgl` passes on Apple's software renderer; Java JNI+FFM pass); two real bugs found and fixed (link error, CGL "relaxed" log).
- [x] `release.yml` dry run succeeds end to end (three native builds, assemble, Doxygen zip); first run had found a missing output directory and the GDI-renderer test failure.
- [x] `nightly.yml` runs; the first run found the soak ctest timeout (fixed); the rerun passes.
- [x] vcpkg port installs and links a C-only consumer on Linux, Windows and macOS in CI (found two packaging bugs, fixed).
- [x] Workflows documented in `docs/ci.md` (models, triggers, cost controls).

### Chunk 2 - Swap control and frame pacing (ABI 0.10.0) - DONE (ADR 0012)
Needs: nothing (real vsync behaviour needs a display; window attach tests already exist on WGL/GLX).
- [x] `tesseraGetSwapControl` reports what is in effect: capabilities (control / adaptive / read-back), the last requested interval, what the driver reports (`applied`, hidden unless the backend really read it) and the clamp (`maxInterval`, GLX EXT). WGL reads back through `wglGetSwapIntervalEXT` (NVIDIA: 0, 1, 2, -1 all read back as requested), GLX through `glXQueryDrawable` / `glXGetSwapIntervalMESA`.
- [x] `GLX_EXT/MESA/SGI_swap_control` selection and the adaptive/read-back rules are one pure function set (`platform/common/swap_control.hpp`) covered by a case matrix in `test_core` (advertised-but-unresolved, preference order, EXT-only adaptive); the core's handling (requested tracking, hiding unread values, struct sizes, lost-context) is tested on a fake backend. **Not verified:** a real server that advertises the GLX extensions (WSLg and llvmpipe advertise none, so the GLX test runs the "nothing available" branch there).
- [x] `tessera-diag --bench-swap [S]`: vsync on / off / adaptive in a window of its own (Win32 and X11), frames, mean/min/p99/max, fps and dropped frames, text and JSON; the normal report gained a swap-control line. Its first run found that a single-buffered window never paces (documented in `tessera.h`).
- [x] DWM test on a real composited window (`test_wgl`, "swap control and frame pacing"): on a 120 Hz display vsync on = 8.32 ms/frame (120.2 fps), off = 0.3-0.5 ms; asserts the relation on whatever display is present and the UNSUPPORTED path on the GDI renderer. **Not verified:** exclusive fullscreen, variable refresh, Optimus.
- [x] Java `Context.swapControl()` / `SwapControl` (JNI and FFM, both tested), `docs/java.md`, `docs/diag.md`, ADR 0012.

### Chunk 3 - Window attach beyond WGL/GLX (ABI 0.12.0, ADR 0014) - DONE except AWT
Needs: the 10.5 decision "on-screen in 1.0?" (**started on the owner's instruction to do chunks 1-5; please confirm the decision in 10.5**); WSLg for X11 and Wayland testing.
- [x] EGL window surfaces: `tesseraCreateContextForNativeWindow` / `tesseraResizeWindow`; an X11 window through EGL (Tessera's own connection to `$DISPLAY`) and a Wayland surface (a `wl_egl_window` owned by the context), with the borrow/ownership rules of the WGL/GLX attach. Tested in `tests/test_eglwindow.cpp` (render and read back, swap, resize, destroy, re-attach, refusals) and `test_wgl` (the described Win32 form, kind mismatches, argument validation). Found on the way: the EGL 1.5 core platform entry point takes pointer-sized attributes (mixing it up with the EXT one crashed Mesa).
- [x] Wayland attach on WSLg's compositor: the test makes a real `wl_surface` through `libwayland-client` by hand; and Java attaches to **GLFW's own Wayland window** (`java_glfw_wayland`, LWJGL, JNI). **Not verified:** a surface that is shown and receives frame callbacks (the test surface is never mapped, so only interval 0 is exercised; a vsync swap on an unmapped surface would block), a second compositor, a window destroyed under a live EGL context.
- [~] Java with a real window on Linux: GLFW `GLFW_NO_API` windows on X11 (integer and described form) and on Wayland, both bindings. **AWT/Swing is not done**: the native window ids of AWT components are not public API (they need JDK-internal access), so there is nothing supported to attach to.
- [x] macOS `NSView`: design note and the `TESSERA_WINDOW_COCOA` slot in the ABI (ADR 0014, section "macOS"); not implementable without a Mac. ADR 0014 also records the resize, thread and teardown rules for every borrowed window.

### Chunk 4 - Driver features that exist but are unproven or missing (ABI 0.11.0, ADR 0013)
Needs: nothing extra; multi-GPU and AMD/Intel parts of these stay in 10.1.
- [x] Context priority: `TesseraContextConfig::priority` / `TesseraContextInfo::priority`, GLX (`GLX_EXT_context_priority`) and EGL (`EGL_IMG_context_priority`) with read-back; strict compares the read-back, best-effort drops and logs; **WGL has no such extension** (refused in strict mode). Java `ContextConfig.Priority` / `ContextInfo.priority()`. Tested: the plan and strict-satisfaction logic and validation (`test_core`), strict refusal on real WGL, GLX and EGL (Mesa advertises neither extension), Java on both bindings. **Not verified:** a driver that grants a priority (needs e.g. Intel/AMD Mesa or NVIDIA on Linux); the granted path is covered by the plan/satisfaction unit tests only.
- [x] EGL device selection by render node, PCI address and **UUID** (`EGL_EXT_device_persistent_id`): the matching rules are one pure function tested against faked multi-GPU lists (index range, by-path PCI resolution, any-case/32-digit UUIDs, partial attribute support, ambiguity refusal, missing-extension reasons). `test_egl` also names the real device by its render node and UUID where the driver reports them. **Not verified:** a machine with two GPUs; WSLg's single device reports neither a render node nor a UUID, so the real-device positive cases did not run there.
- [x] `XInitThreads` detection: libX11's `_Xglobal_lock` says whether the host already initialised Xlib threading; Tessera logs which side acted and skips the call when the host did it. Tested in two fresh processes (host first / not) with libX11's own lock as the witness.
- [x] Robust access, reset notification, `KHR_no_error`, release-flush matrix on NVIDIA/WGL and Mesa GLX/EGL, recorded in `docs/compat.md` (what was granted, refused, untested).

### Chunk 5 - Verification and hardening of what already exists
Needs: WSL for the sanitizer builds. A real GPU reset needs the owner's consent to provoke a TDR.
- [x] ASan/UBSan and TSan on Linux (WSL, gcc 11) over everything added since ABI 0.7.0: pass, including the new threaded lost-callback test (4 threads losing contexts while the callback is replaced). The GPU-backed tests stay out of the sanitizer presets (NVIDIA's WSL driver is uninstrumented).
- [x] Fuzzing the newer entry points: `fuzz_api` (libFuzzer: **11.1 million inputs in 2 minutes**, no findings) and the seeded `test_fuzz` cover `tesseraGetSwapControl`, the pool (`TopUp`, `GetPooledCount`, `Clear`), `tesseraIsContextLost` and the lost callback; and a new Java layer fuzzer, `NativeFuzz`, throws hostile handles/arrays/strings at every JNI and FFM entry point under `-Xcheck:jni` (JNI misuse fails the test). It found **no Tessera bug**. On Linux it did find the Mesa D3D12 problem already noted in 10.1: it reproduced through Tessera (heap corruption detected by glibc in about 90% of seeds) as soon as the fuzzer let a dozen GLX contexts stay alive; ASan on Tessera's own code stayed clean, and with the live-context count bounded 0 of 30 seeds fail.
- [x] Lost events through the real upcalls: the `java` preset builds a test hook (`TESSERA_TEST_HOOKS`, never in a release) that makes `swapBuffers` report a lost context; `LostEventsTest` follows the event through JNI and FFM (once per context, on the detecting thread, recreate from inside the listener, a throwing listener, removal, a second thread).
- [x] The longer coexistence run as a scheduled job: `coexistence-long.yml` (weekly, or on demand with 1-5 hours): soak on Linux and Windows and the JavaFX stress next to Tessera, tables in the job summaries. First run (1 hour, 19 Nov 2026): Linux and Windows soaks passed 3600 s; the JavaFX es2 stress next to Tessera passed (1191 s).
- [ ] A real GPU reset on Windows: **not done, waiting for the owner's go-ahead**. Provoking a TDR (a deliberately long shader) can blank the screen and make other applications lose their GPU context; the test is easy to write (robust context, run the shader in a throwaway process, expect `GUILTY`/`INNOCENT`, recreate), but it should be run on purpose, not as a side effect.

### Chunk 6 - 1.0 decisions and the freeze machinery - DONE (the owner's decisions themselves are still open)
Needs: the owner for the decisions; the tooling needs nothing.
- [x] A one-page decision memo with a recommendation for each 10.5 item: `docs/decisions-1.0.md` (on-screen in 1.0 with a scope statement, no enforced GL floor but a documented support floor and a floor-means-floor version semantics to implement before the freeze, system-only ANGLE/Mesa for 1.0, keep names and licence with a name search, cadence). It has a decision record table; **the decisions are the owner's and none is made yet**.
- [x] An ABI check in CI: `scripts/abi-check.py` compares the header (functions with signatures, struct layouts with offsets, `#define` values) with `docs/abi/baseline.json` and the exports of the built library (a pure-Python PE reader on Windows, `nm` elsewhere) with the header; registered as ctest `abi_check` and `abi_check_selftest`, so every CI job that has Python runs it. Verified: a mutated header fails (changed signature, field type, macro value); a stale library fails; run against the git history of the header it reports exactly one break between 0.2 and 0.12 (the removal of the `TESSERA_CONTEXT_*_INIT` macros in 0.3) and found a macro-parser bug in the process. The export listing passed through `nm` on WSL (Ubuntu 22.04) and on the hosted macOS runner (`nm -gU`), and through the PE reader on Windows; CI is green on 7b27439.
- [x] A compatibility-matrix generator: `scripts/compat-from-diag.py` turns `tessera-diag --json` files into the "Verified" rows and the feature-by-driver table (ctest `compat_generator`, run on two stored real outputs in `docs/compat-samples/`); its Windows output equals the hand-written column of `docs/compat.md`. `docs/compat.md` itself was not regenerated, it has hand-made content the diag does not produce.
- [x] A release-candidate checklist and the freeze procedure: `docs/freeze.md`, backed by `scripts/release-check.py` (`--rc`, `--freeze`, `--tag`, `--set-version`; ctest `release_check`). It found real drift on its first run (the vcpkg manifest said 0.9.0, the header 0.12.0; fixed) and `--freeze` lists every open ROADMAP 10.x item as a reason not to freeze (an accepted gap is marked `ACCEPTED-FOR-1.0`). Also fixed: the README still said 0.7 and "macOS never run".

### Chunk 8 - Version negotiation (12.2) - DONE (this is Phase 12.2; the four items are listed there)

### Chunk 9 - Hosts and GPUs (12.4 and 12.5) - DONE except real targeting on Windows (see the two sections above)

### Chunk 10 - Loss and sharing (12.6 and 12.7) - DONE except the real reset test (see the two sections above)

### Chunk 11 - Choosing the format and explaining a failure (12.1 and 12.8) - DONE (see the two sections above; ADR 0019)

### Chunk 12 - Driver quirks (12.3) - DONE for what exists (one seed, WGL identity only; see the section above and ADR 0020)

### Chunk 7 - Software/headless fallback and ANGLE/Mesa - DONE on the recommendation of `docs/decisions-1.0.md` item 3 (system only for 1.0; the owner has not recorded the decision)
Needs: the 10.5 decision "do we ship Mesa/ANGLE?" (**started on the owner's go-ahead; it assumes "no bundled binaries in the release", the reversible choice**), an ANGLE build to test against.
- [x] ADR 0015 (loader policy): system first, then an explicit absolute path (`TESSERA_EGL_LIBRARY`); on Windows `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | SEARCH_SYSTEM32` through `DynamicLibrary::openPath`, absolute paths only. Verified: a relative `TESSERA_EGL_LIBRARY` is refused (the test skips), an absolute one finds `libGLESv2.dll`/`d3dcompiler_47.dll` beside it. **Not verified:** that a planted DLL in the current directory is ignored (follows from the flags, no test plants one).
- [x] The EGL backend builds and runs on Windows against **ANGLE** (the libEGL that VS Code/Electron ships): `TESSERA_BACKEND=egl` gives ES 3.0 over Direct3D 11 on the RTX 3060, a pbuffer context renders and reads back, an `HWND` window surface swaps (`tesseraCreateContextForWindow` through EGL), desktop GL is refused with a clear `UNSUPPORTED`. CI's Windows job downloads the ANGLE inside a pinned Electron 33.2.0 release (SHA-256 checked before use) and runs both tests on the hosted runner (no GPU: ANGLE falls back to WARP; green, 21 Nov 2026). **Not done:** Metal-backed ANGLE on macOS, ANGLE on Linux, Vulkan-backed ANGLE with a real driver.
- [x] The `software` backend: `TESSERA_BACKEND=software` (never in the default order; `wgl,software` = GPU else CPU). Windows: ANGLE's WARP (verified: "Microsoft Basic Render Driver" while the NVIDIA GPU is present and untouched). Linux: Mesa's software device, with the renderer checked afterwards (`isCpuRenderer`); it found that WSL's D3D12 GPU driver also reports `EGL_MESA_device_software`, so on that machine the backend correctly refuses unless `LIBGL_ALWAYS_SOFTWARE=1` is set (then llvmpipe, verified). **Not verified:** a machine whose GPU driver is truly absent (tested with the GPU present and refused/ignored; CI's llvmpipe runner is the CPU-only case, pending), SwiftShader on Windows (WARP answered first), OSMesa (not implemented; llvmpipe through EGL covers it).
- [x] Packaging and SBOM: `scripts/package-provider.py` makes `tessera-<v>-<name>-<os>-<arch>.zip` (+ `PROVIDER.json` with hashes, a README) and refuses a folder without a licence; `scripts/assemble-release.py --provider` copies it next to the release artifacts, checksums it and adds an `"optional"` CycloneDX component with nested file hashes (verified end to end on a real ANGLE folder; the Maven bundle stays free of it). The official release workflow does not build or fetch a provider.

Suggested order: 1, 2, 4, 5 now (no outside decisions); 6 in parallel with the owner's decisions; 3 and 7 once those are made.

---

## Phase 14 — Engine building blocks (draft)

Beyond the context library: math, culling, draw and post-processing modules that can be exported as a subset. Draft plan, decisions and open questions in [docs/engine-plan.md](docs/engine-plan.md). Not started; does not gate 1.0 of Tessera.

---

## Coexistence checklist (applies to every change)

- [ ] Does it change anything process-global (DPI awareness, error handlers, signal handlers, locale, env vars, working directory, COM init, `timeBeginPeriod`, AppKit app state)? → Don't, or scope and restore.
- [ ] Does it call `make current`? → Wrapped by the foreign-context guard.
- [ ] Does it create a native window/display/connection? → Own it, name it uniquely, destroy only ours.
- [ ] Does it call `Terminate`/`Close`/`Unload` on something shared? → Only if we created it.
- [ ] Which thread may call it, and is that enforced?
- [ ] Does teardown work when the host app has already torn down its own GL?
- [ ] Is there a test with a foreign context current on the calling thread before and after the call?
- [ ] Does it read caller memory? → Only up to the caller's `structSize`; add the case to `tests/test_fuzz.cpp`.

## Milestones

| Milestone | Phases | State |
|---|---|---|
| M1 – Alpha | 0, 1, 2 | Done (Windows WGL, JavaFX D3D/sw coexistence) |
| M2 – Beta | 3, 4 | Done on Mesa/WSLg; not on a real Xorg/Wayland desktop |
| M3 – RC | 5, 6, 7 | Done except macOS (fake driver only) and Java on Linux/macOS |
| M4 – Hardened | 8, 9 | Done on one machine |
| M4.5 – Selection depth | 12 (ABI batch 0.10.0) | Planned; ABI parts must precede the freeze, the rest can follow 1.0 |
| M5 – 1.0 | 10 | Open: other hardware, a real CI run, owner decisions, then freeze |
| M6 – Source SDK | 13 | Planned; does not gate 1.0 except `tesseraGetBuildInfo` (one ABI addition) |
| Later | 11 | Candidates |
