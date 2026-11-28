# Environment variables

All are optional and read when the relevant part of Tessera initialises. None is needed in normal use.

| Variable | Effect |
|---|---|
| `TESSERA_BACKEND` | Comma-separated list of backends to use, in order: `wgl` (Windows), `glx`, `egl` (Linux), `cgl` (macOS), `software` (the CPU renderer: Mesa llvmpipe through EGL, ANGLE's WARP or SwiftShader; known by name only, never in the default order: `wgl,software` means "the GPU, else the CPU"; ADR 0015). Unknown names are ignored with a warning; an empty result means every create fails with `UNSUPPORTED`. Default: the platform's own order (Linux: GLX, then EGL). Read by `tesseraInit` (when the first reference is taken). |
| `TESSERA_EGL_PLATFORM` | Force the EGL display platform: `surfaceless`, `device`, `default` or `angle`. Default: try them in that order (an ANGLE `libEGL` is recognised by its client extension and used first). |
| `TESSERA_EGL_DEVICE` | (A spelling of `TesseraContextConfig::adapter`, which beats it and has the same forms with a prefix: `uuid:`, `node:`, `pci:`, `index:`; see ADR 0017.) The GPU to use, on the `device` platform: an index (from `eglQueryDevicesEXT`, unstable between boots), a DRM render node such as `/dev/dri/renderD128`, a PCI address such as `0000:01:00.0` (resolved through `/dev/dri/by-path`), a UUID, or `software` (the first device that reports `EGL_MESA_device_software`; the `software` backend then checks that the renderer really is a CPU one). An explicit choice is never replaced by another GPU: if nothing matches, display creation fails with a message saying so. A device UUID (`EGL_EXT_device_persistent_id`; `uuid:` prefix optional, dashed or 32 hex digits) names a GPU stably across reboots. |
| `TESSERA_EGL_LIBRARY` | Path of the EGL library to load instead of `libEGL.so.1` (a specific vendor, or an optional ANGLE / Mesa build, ADR 0015). Windows: the **absolute** path of `libEGL.dll`; a bare or relative name is refused (the default is System32 only). The library's own folder is searched for its dependencies (`libGLESv2.dll`, `d3dcompiler_47.dll`), then System32; never the current directory or `PATH`. |
| `TESSERA_CGL_LIBRARY` | Path of the library to load instead of `/System/Library/Frameworks/OpenGL.framework/OpenGL` (the tests point it at a fake). |
| `TESSERA_NO_XINITTHREADS` | Set to anything to stop the GLX backend calling `XInitThreads()`. Only for hosts that guarantee Xlib is already thread-safe (ADR 0005). |
| `TESSERA_QUIRKS` | `off` applies no driver quirk; `-id[,-id]` switches the named ones off; `+id[,+id]` applies them on every driver (to find out whether a quirk would help). See [quirks.md](quirks.md). |
| `TESSERA_TEST_LOSE_ON_SWAP` | Only in a build made with `TESSERA_TEST_HOOKS` (never a release): `1` makes `tesseraSwapBuffers` report a lost context, so context-lost events can be tested without a GPU reset. |

A source build can ignore every variable above: compiled with `TESSERA_NO_ENV` (CMake option `TESSERA_NO_ENV=ON`, or `-DTESSERA_NO_ENV`
when compiling by hand), no `TESSERA_*` variable has any effect, for a product whose users' environment must not choose which driver or
library gets loaded. `tesseraGetBuildInfo` reports it (`TESSERA_BUILD_FLAG_NO_ENV`). System variables such as `DISPLAY` are not
Tessera's and still apply. `scripts/check-env-policy.py` (ctest `env_policy`) keeps every `TESSERA_*` read behind one function.

A source build can also carry its own defaults for `TESSERA_BACKEND` (`TESSERA_DEFAULT_BACKENDS`), `TESSERA_EGL_LIBRARY`
(`TESSERA_DEFAULT_EGL_LIBRARY`) and `TESSERA_CGL_LIBRARY` (`TESSERA_DEFAULT_CGL_LIBRARY`), and the library of the GLX backend
(`TESSERA_DEFAULT_GLX_LIBRARY`, which has no variable). The variable wins when it is set; with `TESSERA_NO_ENV` only the compiled-in
default is left. See [sdk.md](sdk.md) ("Loader defaults").

Tessera never writes to stdout or stderr; use `tesseraSetLogCallback` to see what it decided (backend, relaxed
configurations, dropped requests).

## Java system properties

Set with `-D` on the JVM command line (see `java.md`).

| Property | Effect |
|---|---|
| `tessera.library.path` | Load this native library file instead of the copy embedded in the jar. |
| `tessera.binding` | `auto` (default), `jni` or `ffm`. `ffm` needs Java 22+. |
