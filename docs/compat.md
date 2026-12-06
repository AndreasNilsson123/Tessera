# Compatibility matrix

Only what was actually run is marked as verified. "Not run" means there is no evidence either way, not that it is broken.
This project has been developed on one machine plus GitHub's hosted runners, so most vendor/OS rows are still empty; filling them
is the point of this file. Last updated at ABI 0.18.0.

**What 0.18.0 covers** (5 Dec 2026): on the development machine, the GPU tests without the soak (Windows WGL; WSL2 GLX and EGL) and the
`tessera-diag` runs below, which grant exactly what they granted at 0.16.0; the hosted CI runners and macOS, all green in CI. **Not re-run
at 0.18.0:** ANGLE and the `software` backend (their tests were skipped), the soak, frame pacing, and the sharing measurements; those
keep the version they were taken at.

## Verified

| Platform | Backend | GPU / driver | Suites run | Result |
|---|---|---|---|---|
| Windows 11 (the development machine) | WGL | NVIDIA GeForce RTX 3060 Laptop, driver 546.30, 120 Hz display (DWM) | everything that needs no CI: `abi`, `header_c`, `core`, `fuzz`, `wgl` (192-combination attribute matrix, window attach in the integer and described forms, pooling, native handles, swap control and DWM frame pacing, priority refusal, probe), `dxinterop` (GL<->D3D11 shared texture), `fault_wgl`, `soak`, `tessera-diag` incl. `--bench-swap`; Java: JNI + FFM (SelfTest, lost events through the real upcalls with the test hook, hostile-argument fuzz under `-Xcheck:jni`), LWJGL 3.3.4, GLFW (own window next to Tessera; attach to a `GLFW_NO_API` window), Java2D OpenGL (AWT), JavaFX 21 (D3D and software pipelines) | pass |
| Ubuntu 22.04 (WSL2 + WSLg) | GLX | Mesa 23.2.1, D3D12 driver over the RTX 3060 | `glx` (window attach, swap control, priority refusal, pooling, native handles), `glx_xinitthreads_host` / `_none`, `fault_glx`; Java JNI (SelfTest, lost events, GLFW on X11) | pass |
| Ubuntu 22.04 (WSL2 + WSLg) | EGL | Mesa 23.2.1 (surfaceless platform, device platform index 0) | `egl` (device selection refusals, priority refusal, pooling, native handles), `eglimage`, `fault_egl`, **`eglwindow_x11` and `eglwindow_wayland`** (an X11 window and a real Wayland surface on WSLg's compositor, through EGL); Java: GLFW on its **Wayland platform** attached through `createForNativeWindow` (`java_glfw_wayland`) | pass |
| macOS on GitHub's hosted `macos-latest` VM (arm64) | CGL | **Apple Software Renderer** (OpenGL 2.1 APPLE-23.1.1 legacy, 4.1 core), no GPU | `cgl` (the real `OpenGL.framework`, first run 19 Nov 2026), `cgl_fake`, `core`, `fuzz`; Java JNI + FFM on JDK 21 and 25 (SelfTest, LWJGL, JavaFX software pipeline; GLFW with `-XstartOnFirstThread`) | pass |
| Windows 11 (the development machine) | EGL on **ANGLE** (the libEGL of VS Code/Electron, `TESSERA_EGL_LIBRARY`) | ANGLE over Direct3D 11 on the NVIDIA RTX 3060 Laptop (ES 3.0), and ANGLE's **WARP** (Microsoft Basic Render Driver) through `TESSERA_BACKEND=software` | `software` and `angle_egl` (`test_software`): pbuffer context, clear and read back, an `HWND` window surface with swap and swap control, desktop GL refused with `UNSUPPORTED`; a relative `TESSERA_EGL_LIBRARY` refused | pass |
| Ubuntu 22.04 (WSL2 + WSLg) | EGL, `software` | Mesa 23.2.1 **llvmpipe** (with `LIBGL_ALWAYS_SOFTWARE=1`; without it the backend refuses the D3D12 GPU driver, which also reports `EGL_MESA_device_software`) | `software`: ES 3.2 context, clear and read back, desktop GL 3.3 core also created | pass (and the refusal path) |
| Windows Server on GitHub's hosted runner | WGL | Microsoft GDI Generic (OpenGL 1.1), no GPU | `wgl` (it found two real bugs: best-effort requests below the minimum version, and a best-effort priority request failing on a driver without `ARB_create_context`), soak, diag | pass |
| Ubuntu 24.04 on GitHub's hosted runner | GLX + EGL | Mesa llvmpipe over Xvfb | `glx`, `egl`, Java JNI (JDK 21) and FFM (JDK 25), JavaFX software and **OpenGL (es2)** pipelines next to Tessera, LWJGL, GLFW | pass |
| Ubuntu 22.04 (WSL2), gcc 11 | none (no GPU needed) | none | ASan+UBSan and TSan over `abi`, `header_c`, `core` (incl. the threaded lost-callback test), `fuzz`, CGL-against-fake | pass |
| Ubuntu 24.04 on GitHub's hosted runner | none | none | libFuzzer on the C API (`fuzz_api`, every entry point added up to 0.12.0) and the version parser: 1 minute per push, 10 minutes nightly | pass |
| vcpkg port (Linux, Windows, macOS), Conan recipe (Linux) | none | none | install from the checkout + `find_package` consumer (C-only) | pass |

JDKs: SelfTest ran on 17 and 21 (JNI), 22, 25 and 28 (FFM), 19 (JNI) locally; 21 (JNI) and 25 (FFM) in CI on Linux and macOS.

## Optional features, by driver (strict requests, from `tessera-diag`)

`ok` = a strict request was satisfied and read back; `refused` = the driver cannot give exactly that (a best-effort request would
drop it with a log line). Nothing here is assumed from a spec: each cell is a context that was created, inspected and destroyed.

| Feature | WGL, NVIDIA 546.30 | GLX, Mesa 23.2 D3D12 | EGL, Mesa 23.2 D3D12 | CGL, Apple Software Renderer |
|---|---|---|---|---|
| Highest GL core profile | 4.6 | 4.2 | 4.2 (GLES 3.1) | 4.1 (forward-compatible only) |
| OpenGL ES contexts | yes (3.2) | yes (3.1) | yes (3.1) | no (UNSUPPORTED: use ANGLE/EGL) |
| Debug context | ok | ok | ok | refused |
| Forward-compatible | ok | ok | ok | ok (always, for core) |
| Robust access / reset notification | ok / ok | **refused** (`GLX_ARB_create_context_robustness` missing) | ok / ok | refused |
| `KHR_no_error` | ok | ok | ok | refused |
| Release-flush control | ok | ok | ok | refused |
| 4x / 8x MSAA | ok / ok | ok / ok | ok / ok (pbuffer) | ok / ok (reported 9 samples for 8) |
| sRGB framebuffer | ok | ok | refused (`BAD_MATCH` on the pbuffer) | refused |
| Float colour buffer | ok (16-bit) | refused | ok (16-bit) | ok (32-bit) |
| Stereo | refused | refused | refused | refused |
| Double-buffered | ok | ok | refused (pbuffers/surfaceless are single-buffered; **window surfaces are double-buffered**) | ok |
| Pbuffer / no-drawable (FBO only) | ok / ok (a 1x1 window; WGL cannot go without) | ok / ok | ok / ok | ok / ok |
| Swap control (window) | control + adaptive + read-back (0, 1, 2, -1 read back as requested) | none | EGL window surfaces: control, no adaptive, no read-back | none |
| Context priority | **no WGL extension exists** (strict refused) | refused (`GLX_EXT_context_priority` not advertised) | refused (`EGL_IMG_context_priority` not advertised) | n/a |
| Device UUID / render node (`EGL_EXT_device_persistent_id`) | n/a | n/a | the single WSL device reports neither | n/a |

Not covered by a cell: a driver that **grants** a context priority, a device UUID that is **reported**, and swap control through a
GLX server that advertises the extensions: those code paths are tested by unit tests over their decision logic and over fakes
(`test_core`), not against a real driver.

## Generated from `tessera-diag` (ABI 0.18.0)

The tables between the markers are produced by `scripts/compat-from-diag.py` from the stored runs in `docs/compat-samples/`
(`windows-nvidia-rtx3060-0.18.0.json`, `wsl2-mesa-d3d12-0.18.0.json`) and checked against them by the `compat_doc` test, so what
they claim for these two machines is what the runs said. Regenerate after a new run with
`python scripts/compat-from-diag.py <files> --label "<machine>" ... --embed docs/compat.md`. The hand-written tables above stay for
the machines that have no stored run (the hosted CI runners, macOS).

<!-- compat:generated:begin -->

### Verified (rows)

| Platform | Backend | GPU / driver | Suites run | Result |
|---|---|---|---|---|
| Windows 11, NVIDIA GeForce RTX 3060 Laptop (driver 546.30) | WGL | NVIDIA GeForce RTX 3060 Laptop GPU/PCIe/SSE2, 4.6.0 NVIDIA 546.30 (NVIDIA Corporation) | `tessera-diag` (27 of 28 strict cases granted) | pass (diag 0.18.0, ABI 1) |
| WSL2 Ubuntu 22.04, Mesa 23.2 over Direct3D 12 (RTX 3060) | GLX | D3D12 (NVIDIA GeForce RTX 3060 Laptop GPU), 4.2 (Compatibility Profile) Mesa 23.2.1-1ubuntu3.1~22.04.4 (Microsoft Corporation) | `tessera-diag` (19 of 28 strict cases granted) | pass (diag 0.18.0, ABI 1) |
| WSL2 Ubuntu 22.04, Mesa 23.2 over Direct3D 12 (RTX 3060) | EGL | D3D12 (NVIDIA GeForce RTX 3060 Laptop GPU), 4.2 (Compatibility Profile) Mesa 23.2.1-1ubuntu3.1~22.04.4 (Microsoft Corporation) | `tessera-diag` (21 of 28 strict cases granted) | pass (diag 0.18.0, ABI 1) |

### Optional features, by driver

| Feature | WGL, NVIDIA GeForce RTX 3060 Laptop GPU/PCIe/SSE2 | GLX, D3D12 (NVIDIA GeForce RTX 3060 Laptop GPU) | EGL, D3D12 (NVIDIA GeForce RTX 3060 Laptop GPU) |
|---|---|---|---|
| Highest GL core profile | 4.6 | 4.1 | 4.1 |
| OpenGL ES contexts | yes (3.2) | yes (3.1) | yes (3.1) |
| Debug context | ok | ok | ok |
| Forward-compatible | ok | ok | ok |
| Robust access / reset notification | ok / ok | **refused** (required extension missing: GLX_ARB_create_context_robustness) | ok / ok |
| `KHR_no_error` | ok | ok | ok |
| Release-flush control | ok | ok | ok |
| 4x / 8x MSAA | ok / ok | ok / ok | ok / ok |
| sRGB framebuffer | ok | ok | ok |
| Float colour buffer | ok | **refused** (no framebuffer configuration matches the requested configuration: the ...) | ok |
| Stereo | **refused** (no pixel format matches the requested configuration: the driver offers...) | **refused** (no framebuffer configuration matches the requested configuration: the ...) | **refused** (stereo is not available through EGL pbuffers) |
| Double-buffered | ok | ok | **refused** (EGL pbuffer/surfaceless drawables are single-buffered: drop TESSERA_FL...) |
| Pbuffer / no-drawable (FBO only) | ok / ok | ok / ok | ok / ok |
| Swap control (window) | control + adaptive + read-back | none | none |
| Renders on (the baseline context) | hardware | hardware | hardware |
| Formats serving a default request (best) | 176 (best: rgba 8888, depth 0, stencil 0, 0x, id 14) | 204 (best: rgba 8888, depth 0, stencil 0, 0x, id 136) | 32 (best: rgba 8888, depth 0, stencil 0, 0x, id 1) |

<!-- compat:generated:end -->

Driver-specific workarounds, with their evidence and when each was last seen, are in [quirks.md](quirks.md).

## Sharing between contexts, measured (ABI 0.15.0)

`tests/interop_common.hpp: sharingExplained` creates a parent, then a context with `shareWith` for each difference below, and prints
what happened next to `tesseraCanShare`'s verdict (the two must agree). "ok" = the create succeeded and the objects are shared.

| Difference from the parent | WGL, NVIDIA 546.30 | GLX, Mesa 23.2 D3D12 | EGL, Mesa 23.2 D3D12 and llvmpipe |
|---|---|---|---|
| Same request; stencil 8; 4x MSAA; sRGB; alpha 8; debug context; core 3.3 against a compatibility parent | ok | ok | ok |
| Float colour buffer | ok | not creatable here at all | ok |
| Depth buffer 16 or 32 bits against the parent's 24 | ok (see the correction below) | ok | ok |
| OpenGL ES child of an OpenGL parent | ok (accepted by the driver) | ok | refused by Tessera (verdict `API_MISMATCH`) |

**Windows Server on the hosted runner (Microsoft GDI Generic, OpenGL 1.1):** it refuses to share between ANY two different pixel
formats (an alpha channel against none: `wglShareLists` "the pixel format is invalid"), and that is reported as `NO_MATCHING_CONFIG` with
the reason, not as a platform error; `tesseraCanShare` does not predict it (a "yes" is best knowledge). The child reuses the parent's
pixel format when it already serves the request, which is what lets two contexts of the same request share there.

**Correction (ABI 0.16.0, ADR 0019): the "NVIDIA depth rule" of 0.15.0 does not exist.** Before the ranking, asking for depth 16 or 32 made
`wglChoosePixelFormatARB` return one of Microsoft's generic (GDI) formats, which have those depths, and a generic format cannot share
with the driver's own. The 168 accelerated, double-buffered window formats of the NVIDIA driver (546.30) come in 44 kinds (depth 0 or 24,
stencil 0 or 8, alpha 0, 8 or 16, 8-bit or 16-bit float colour, 0 to 16 samples); one context of each kind was paired with one of each
kind, 1,936 ordered pairs through `wglShareLists`, and all of them shared. There is no 16- or 32-bit depth window format on this driver.
Software formats are no longer candidates when the machine has a driver of its own, so a depth request is served by the 24-bit format
(or best-effort gives depth up), and `tesseraCanShare` predicts no format mismatch on WGL.

Not measured: AMD and Intel drivers, macOS beyond the hosted VM (there a core and a legacy context cannot share: verdict
`PROFILE_MISMATCH`, tested on the fake and the real framework).

## Frame pacing, measured

`tessera-diag --bench-swap` in a 640x360 window on the RTX 3060 Laptop (120 Hz, DWM): vsync on 8.32 ms/frame (120.2 fps, 0 dropped),
off about 0.4 ms (2100+ fps), adaptive 8.32 ms. A single-buffered window never paces.

## Leak and soak data

- Windows, GDI software renderer on a hosted runner, 15 minutes (nightly): handles 8, GDI 0, USER 0 constant; memory 351 MB after
  warm-up, 358 MB at 830 s (flat within the allocator's noise). The ctest timeout had cut the run off at 900 s; fixed.
- Windows, NVIDIA, development machine: 10,200 create/use/destroy cycles on 3 threads, handles/GDI/USER flat.
- Linux: the 30-minute nightly soak has the same timeout fix; the long coexistence workflow (`coexistence-long.yml`) records its
  tables in the job summaries (see the roadmap, chunk 5, for what has been reviewed).
- Memory growth seen with 3 threads on Mesa's D3D12 driver is the driver's (a raw libX11/libGL loop grows the same way).

## Not run

| Combination | Why it matters |
|---|---|
| AMD, Intel (Windows and Linux), NVIDIA proprietary on Linux | Vendor drivers differ in `WGL_ARB_create_context` strictness, robustness, flush control and sRGB/float format support; the attribute matrix and strict/best-effort behaviour should be rerun on each. Context priority and device UUIDs are only grantable there |
| macOS on real hardware (Apple Silicon, Intel) | The hosted VM only has Apple's software renderer: no GPU-specific behaviour, no Metal-backed JavaFX run, no window server session |
| A real X server with a hardware driver (Xorg) | GLX swap-control extensions are untested because neither WSLg nor llvmpipe advertises them |
| ANGLE | Not supported yet (loader restrictions, see ROADMAP 10.3) |
| AWT/Swing windows as an attach target | Their native window ids are not public API |
| macOS `NSView` attach | Designed only (ADR 0014) |
| A real GPU reset (TDR) with robustness | `getResetStatus`, loss, lost events and recreate are tested against fakes, through the Java upcalls with a test hook, and by polling healthy contexts; no driver has been made to reset |
| Multi-GPU machines | Render-node / PCI / UUID matching is tested on faked device lists only; hybrid Intel+NVIDIA/AMD for `adapterLuid` / `gpuPreference` |
| A surface that is shown on Wayland (frame callbacks) | The test surface is never mapped, so vsync swaps are not exercised, only interval 0 |

## How to contribute a row

```
cmake --preset ci && cmake --build --preset ci
build/ci/tools/diag/tessera-diag --json > diag.json   # what this machine can create (docs/diag.md)
build/ci/tools/diag/tessera-diag --bench-swap 3       # frame pacing, where a window can be made
ctest --preset ci-gpu                                  # needs a real driver; prints the renderer string
TESSERA_SOAK_CYCLES=3000 build/ci/tests/test_soak      # leak table
```

Record OS, GPU, driver version, the suites that ran, and failures verbatim.
