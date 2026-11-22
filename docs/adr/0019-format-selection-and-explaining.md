# ADR 0019: choosing the framebuffer format ourselves, and explaining a failed selection (ROADMAP 12.1 and 12.8)

Status: accepted (chunk 11, ABI 0.16.0: three functions, three structs, one flag; `TesseraContextConfig`, `TesseraProbeReport`
grew by appending, `TesseraContextInfo` kept its size).

## What was wrong

Every backend built an attribute list, asked the driver to choose, and took the first answer; what was relaxed was a log line; the
relaxation order was fixed; a context could be a CPU renderer without the caller being told; the formats the driver offered could not be
seen; a host could not build its own window from the format Tessera would use; and a failed request said only why the *last* step failed.

## Decisions

1. **One ranking function** (`platform/common/format_rank.hpp`), pure logic with no driver, used by WGL, GLX and EGL. Each backend
   lists the formats its driver offers for the kind of drawable (WGL: `wglGetPixelFormatAttribivARB` over every index, or
   `DescribePixelFormat` without the ARB extension; GLX: `glXChooseFBConfig` with the drawable and render type only, then
   `glXGetFBConfigAttrib`; EGL: `eglChooseConfig` with surface and renderable type only, then `eglGetConfigAttrib`) and the shared
   function ranks them. The key, compared in order: the shortfall of each part of the request, the part given up *last* first; the
   caveat class (software, slow or non-conformant, clean); the excess in colour, depth and stencil bits; the excess in samples (exact over
   larger); double buffering (a window is double-buffered unless the driver has nothing else); a format that has an alpha channel when
   none was asked; a format that has a native visual; the lowest native id. The last key makes the order total, so the result does not
   depend on the order the driver listed the formats in. `tests/test_formats.cpp` runs the ranking against reversed, "heaviest first",
   id-descending and 200 shuffled orders of a 70-format list and requires the identical result.
   - **Deviation from the roadmap text**: caveats rank *before* the excess, not after it. A slow or software format with a smaller
     excess must not win over a clean one with a slightly larger excess.
   - Software formats (WGL: no acceleration) are left out of the list altogether when the machine has a driver of its own. Without
     this the ranking could return Microsoft's GDI format for a request the GPU cannot meet (see the correction below).
   - **CGL cannot list its pixel formats** (the framework has no enumeration call). It keeps its choice ladder, now ordered by the same
     priority list (`formatAttempts(..., giveUp)`), and `tesseraEnumerateConfigs` on CGL lists the distinct formats the ladder yields, in
     ladder order, with `nativeId` 0. Verified on the fake framework and on the hosted macOS VM, not on other Macs.
2. **What may be given up first is the caller's**: `TesseraContextConfig::relaxFirst` (up to four `TESSERA_RELAXED_*` categories, most
   expendable first). What is not listed follows in the default order samples, sRGB, depth, stencil; alpha and colour bits are given up
   only when listed. A strict request gives up nothing (the list is ignored).
3. **What was relaxed is a fact, computed in one place**: `TesseraContextInfo::relaxed` is derived from the request and what the driver
   reports (`relaxedFrom`), after the backend has described the context. It therefore also catches a driver that grants less than the
   format it advertised, and it does not depend on which backend or code path made the context. It includes the version (never, for a
   minimum) and the context flags that were dropped. The new fields took the last 8 bytes of the info's reserved space
   (`configId` uint32, `relaxed` uint16, `accelerated` uint8) so `TesseraProbeReport`'s offsets did not move.
4. **Hardware or CPU**: `TesseraContextInfo::accelerated` is `SOFTWARE` for a renderer `isCpuRenderer` recognises (llvmpipe, softpipe,
   swrast, SwiftShader, WARP / Basic Render, GDI Generic, Apple Software Renderer) or an adapter class that says so, `HARDWARE` for any
   other renderer string, `UNKNOWN` without one. `TESSERA_FLAG_REQUIRE_ACCELERATED` is checked on the context that was made (so it also
   covers a driver that falls back to software by itself): the context is destroyed, the failure is recorded in the trace, the next
   backend is tried, and if none is accelerated the result is `NO_MATCHING_CONFIG` with the renderer's name.
5. **Enumerate before you choose**: `tesseraEnumerateConfigs` returns the ranked list for a request from the first backend that can
   serve it, no context created (WGL makes a hidden window for its device context). `TesseraContextConfig::configIndex` takes the n-th
   entry of that list; a position that does not exist, or a format the driver then refuses, is `NO_MATCHING_CONFIG`, never another
   format. **`tesseraProbe` was not rebuilt on top of the enumeration**: a probe's value is that it really creates the context, and the
   create already goes through the same ranking.
6. **Window-format handoff**: `tesseraChooseWindowFormat(config, kind)` returns the number the host builds its window with (WGL pixel
   format index for `SetPixelFormat`; GLX FBConfig's visual id and depth; EGL `EGL_NATIVE_VISUAL_ID` on X11). The attach path then
   adopts the window's format. On GLX the configurations of the window's visual are ranked (leniently: a window's visual is what its
   owner made it; strict mode checks the result afterwards), so the same request gets the same configuration whether Tessera or the host
   built the window. Not offered: Wayland (any config works with a `wl_egl_window`), ANGLE on Windows (any format works for an `HWND`),
   macOS (`NSView` attach is not implemented, ADR 0014).
7. **The attempt trace** (`core/trace.hpp`): every step of a create, probe, attach, enumeration or window-format call is appended to a
   bounded thread-local list (64 steps): the formats tried and why one failed, the version rungs with the driver's refusal, the window
   surfaces, and each backend that declined or failed. `tesseraGetAttempts` reads it, `TesseraProbeReport` carries the first 16, and a
   failed create logs it at DEBUG. Recording costs a bounded copy per step and no driver call.
8. **`tessera-diag --explain SPEC`** probes the request, prints the trace, and then looks for the smallest change that works by probing
   variations of the request (each edit alone, in a fixed order of semantic cost: flags, sRGB/float/stereo/double, samples, stencil,
   alpha, depth, version, profile, surface, best effort; and, if no single edit is enough, all of them in turn). Every trial is a real
   `tesseraProbe`, so the suggestion comes from the library's own ranking and version ladder; there is no second implementation of either.
9. **Compat table from data**: `scripts/compat-from-diag.py --embed` writes the tables into `docs/compat.md` between markers and
   `--check-doc` (ctest `compat_doc`) fails when the block differs from what the stored `tessera-diag --json` runs generate. The two
   current machines (Windows + NVIDIA, WSL2 + Mesa D3D12) are covered; the hand-written rows for machines with no stored run remain.

## Correction of ADR 0018

Chunk 10 recorded "NVIDIA/WGL cannot share contexts whose depth buffers differ in size (16 or 32 bits against the parent's 24)".
That was an artefact of the old selection, not a driver rule: asking for depth 16 or 32 made `wglChoosePixelFormatARB` return one of
Microsoft's *generic* (GDI) formats, which have those depths, and a generic format cannot share with the driver's own. With the ranking
those formats are not candidates. Measured on the NVIDIA driver (546.30): the 168 accelerated, double-buffered window formats come in 44 distinct
kinds (depth 0 or 24, stencil 0 or 8, alpha 0, 8 or 16, 8-bit or 16-bit float colour, 0 to 16 samples); one context of each kind was
paired with one of each kind, 1,936 ordered pairs through `wglShareLists`, and every pair shared. There is no 16- or 32-bit depth format
among them. `tesseraCanShare` therefore no longer predicts `FORMAT_MISMATCH` on WGL (the value stays in the
header; no backend returns it today), and the reuse of the parent's format when it serves the request stays: it is what lets the hosted
runner's GDI renderer, which refuses any two different formats, share.

## Not verified

- The relaxation priority against a real driver where the two categories really conflict (the fake and the ranking tests cover it;
  NVIDIA and Mesa serve every combination tried).
- `TESSERA_FLAG_REQUIRE_ACCELERATED` refusing a real CPU renderer (covered on fake backends; the hosted runners exercise it in CI).
- AMD, Intel, macOS beyond the hosted VM: the ranking is the same code, the listings are not measured there.
- The Windows machine here lists 176 formats for a default request, Mesa 204 (GLX) and 32 (EGL): other drivers list more or fewer.
