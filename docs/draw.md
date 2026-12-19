# draw (tdraw)

Layer 4. A small renderer on top of a Tessera context: buffers, shaders, pipelines, recorded command lists and
a frame loop, behind a C ABI with the prefix `tdraw` (version macros `TDRAW_VERSION_*`, `TDRAW_ABI_VERSION`).
Depends on `math` and `context`. Header: `tdraw/tdraw.h`.

## Model

- A **device** (`tdrawDeviceCreate`) wraps the GL / GLES context that is current on the calling thread. GL is
  loaded through `tesseraGetProcAddress`; no GL header is needed. Minimum: OpenGL 3.3 or OpenGL ES 3.0.
  Shaders are GLSL and must use `layout(location = N)` for vertex inputs.
- **Buffers**, **shaders** and **pipelines** are opaque handles. A pipeline bakes in the vertex layout, uniform
  blocks and fixed-function state. It keeps the shader sources, so everything can be re-created from
  descriptions.
- A **command list** records clear, viewport, bind and draw calls into a byte array. It is checked while
  recording and again at submit. A list that is wrong at submit runs nothing.
- The device is not thread-safe. Call it from the thread that owns the GL context.

## Capabilities and fallbacks

`tdrawGetCaps` reports a feature mask: `INSTANCING`, `BASE_VERTEX`, `BASE_INSTANCE`, `INDEX_U32`,
`UNIFORM_BUFFER`. `tdrawExplainFeature` says in words why one is missing. With
`TDRAW_COMMANDS_ALLOW_FALLBACK` a draw that needs `BASE_VERTEX` or `BASE_INSTANCE` is emulated by moving the
vertex-buffer offsets (per-vertex bindings by `baseVertex * stride`, per-instance bindings by
`firstInstance * stride`) and restoring them after the draw. `TdrawSubmitInfo.fallbacksTaken` says which were
used. Without the flag, or for a feature with no fallback, the call fails with `TDRAW_ERROR_UNSUPPORTED` and a
message that names the feature. `TdrawDeviceDesc.disableFeatures` removes bits, to test a fallback on a GPU
that has the feature.

## Lost contexts

`tdrawRecover` calls `tesseraRecreateContext`, makes the new context current and re-creates every buffer,
shader and pipeline. Handles stay valid. Buffers created with `TDRAW_BUFFER_SHADOW` keep a CPU copy and are
refilled; others report `tdrawBufferContentsLost` until they are written again. `tdrawDeviceRebuild` does the
rebuild alone, for an application that made the new context itself.

## Fake device

`TDRAW_DEVICE_FAKE` makes a device with no GPU, with caps from `fakeCaps`. It logs one line per device call
(`tdrawFakeGetLog`) and `tdrawFakeLoseContext` simulates a loss. The fake treats a shader containing `#error`
as a compile failure. The tests use it to check every fallback and the rebuild exactly.

## Limits

- Draws are not bounds-checked against buffer sizes; the driver decides what an out-of-range read does.
- `tdrawDeviceDestroy` invalidates all handles made from the device.
- The GL context must be current for every device call.
- Pipeline-level fallback does not exist yet (`TDRAW_PIPELINE_ALLOW_FALLBACK` is reserved).
- Tested on Windows (WGL, OpenGL 4.6) and the fake device; EGL and Linux/macOS runs come from CI.
