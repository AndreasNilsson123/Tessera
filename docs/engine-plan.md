# Engine plan: from a context library to renderer building blocks

Status: DRAFT, nothing here is built yet. Decisions marked **decided** came from the project owner; the rest are proposals.

## Goal

A real-time renderer and visualization toolkit made of small, robust building blocks (context creation, culling, draw
submission, anti-aliasing, ...). You can take any subset of them. A game layer (scene, ECS, physics, input) may be added later
on top of the public API; nothing here assumes one.

## Decided

| Topic | Decision |
|---|---|
| Target | Real-time renderer / visualization toolkit first, open for a game layer above it later |
| Layout | One repository, one subdirectory per module, one CI |
| Tessera | Stays as the context module. Its ABI (0.18.0) and the published release are untouched |
| Naming | New modules get their own prefix; no rename of Tessera |
| API | A stable C ABI per module: opaque handles, `structSize` on every struct, versioned, bindable from Java/FFM |
| Dependencies | Strict layers. CPU-only modules never touch GL. Only the draw layer talks to Tessera |
| Graphics API | OpenGL/GLES now, behind a thin device interface so a Vulkan backend can be added without touching culling or scene code |
| Export | The existing source SDK flow (`make-sdk.py`, `sdk-smoke.py`), extended to export a chosen subset of modules |

## Layers

```
        (later) game layer: scene, ECS, physics, input ...     uses only public APIs
  ------------------------------------------------------------------------------
  5  post      anti-aliasing, tonemapping                       needs 4
  4  draw      device interface, buffers, shaders, draw types,  needs 1, 3
               render graph                                      (only layer that calls Tessera)
  3  context   Tessera (unchanged)                              no engine dependency
  2  culling   frustum, later occlusion                         needs 1 only, no GPU
  1  math      vectors, matrices, bounds, frustums, allocators  needs nothing
```

Rule: a module may depend only on modules in a lower layer, and layers 1 and 2 may not include a GL header or link a GPU
library. CI enforces both (see "Enforcement").

## Order

1. **Batch 1 (proposed): math, culling, and the export mechanism.** Cheap, fully testable without a GPU, and it proves that
   "export just these modules" works before the dependency graph gets harder.
2. **Batch 2: draw and render graph.** The biggest design risk (device interface, resource lifetime, shader handling).
3. **Batch 3: anti-aliasing and post-processing.** Needs render targets from batch 2.

The owner picked all four blocks for the first round; splitting them into three batches is a recommendation, not a decision.

## Enforcement (proposed)

- Each module declares its dependencies in one place (`modules/<name>/module.json`: name, layer, depends, cpu-only flag, source manifest, extra files; JSON, like `modules/context/cmake/sources.json`, so Python and CMake both read it).
- A CI check fails when a `cpu-only` module includes a GL/Tessera header or links anything outside its declared dependencies.
- The SDK export reads the same declarations: asking for `culling` pulls in `math` and nothing else.
- Every module is built and tested alone from an empty directory (as `sdk-smoke.py` does for Tessera today).

## Per module (checklist for adding one)

- [ ] Own prefix, own header under `include/<module>/`, own version macros (`<PREFIX>_VERSION_*`, `<PREFIX>_ABI_VERSION`); `GetBuildInfo` when it has compiled code
- [ ] C ABI only at the boundary; `structSize` on every struct that crosses it; opaque handles
- [ ] Declares its dependencies and the cpu-only flag
- [ ] ABI baseline file and the existing ABI-diff check cover it
- [ ] Tests that need no GPU run in CI on all three operating systems
- [ ] Appears in the export tool and has a passing export-from-empty-directory test
- [ ] Documented: what it is for, what it does not do, thread rules

## Conventions every module follows

These are the rules Tessera already lives by (ADRs 0001-0023), written down once so a new module does not reinvent them.

- **Handles and structs:** opaque handles; every struct that crosses the boundary starts with `structSize` and the library reads
  only that many bytes from the caller's memory (tested in the fuzz test). New fields are only ever added in reserved space.
- **Errors:** every call returns a `Result`; the detail is a per-thread message string. No exceptions and no `abort` across the
  boundary; invalid input is a result code, never a crash. Out-of-memory is a result code too.
- **Memory:** the core never allocates behind your back in a hot call. Anything per-frame takes caller-provided storage or an
  allocator passed at creation (math supplies the allocator types). Which calls allocate is stated in the header.
- **Threads:** each handle type says what may be called from which thread and what is enforced. Default: a handle is used from one
  thread at a time; read-only queries on immutable data (math, culling inputs) are free-threaded.
- **Determinism:** CPU modules give the same output for the same input on all platforms (no `-ffast-math`, no reliance on
  uninitialized memory). Tests compare against stored expected values.
- **Logging:** one callback per module, off by default, never writes to stdout. Same pattern as Tessera's log.
- **Versioning and ABI:** version macros, `GetVersion`, `GetAbiVersion`, `GetBuildInfo` in every module. The ABI-diff check runs
  on every module header. Pre-1.0 a minor bump may break, as in `docs/abi-policy.md`.

## Core features per module

What "done" means for each block. Each line is a feature the module must have to be worth exporting alone; anything not listed
is out of scope for the first version.

**math (layer 1)**
- Types: `Vec2/3/4`, `Mat3/4`, `Quat`, `Aabb`, `Sphere`, `Plane`, `Frustum`, `Ray`; float and double variants only where needed.
- Operations: arithmetic, dot/cross, normalize, inverse and transpose, matrix compose and decompose, projection builders
  (perspective, orthographic, reverse-Z, infinite far), look-at, slerp.
- Conventions stated once and tested: right-handed, column-major storage, clip depth range 0..1 with a switch for -1..1.
  The GL clip-space difference is handled here, not in each caller.
- Geometry tests: ray/AABB, ray/sphere, ray/triangle, AABB/AABB, sphere/AABB, plane classification.
- Allocators: linear (per-frame; with a mark and rewind it is also the stack) and pool, plus an allocator interface the other modules accept.
- No dependency and no platform code, so it also exports as a plain header-and-source pair.

**culling (layer 2)**
- Frustum culling of spheres and AABBs, single and batched (structure-of-arrays input, visibility bitset or index list out).
- Hierarchical culling over a caller-owned bounding volume hierarchy; the module builds and refits it but does not own scene data.
- Distance and size culling (small-feature rejection with a screen-space threshold).
- Occlusion culling in two forms: a CPU software depth rasterizer (works anywhere, testable in CI) and a hook for GPU-side
  results fed back by the draw layer. The second is only an interface in batch 1.
- Results include why an object was culled, for debugging overlays.
- Batched calls may use SIMD and threads; the scalar path is always compiled and is the reference the others are tested against.

**draw (layer 4)**
- Device interface: create and destroy buffers, textures, samplers, shaders, pipelines and render targets; state is baked into
  pipeline objects, not set one flag at a time.
- Command recording separate from execution, so a frame can be recorded on one thread and submitted on the context thread.
- Draw types: indexed, non-indexed, instanced, multi-draw and indirect (when the device has them); compute dispatch as a feature.
- A frame loop helper tied to Tessera: acquire, record, present, with context-loss recovery that rebuilds resources from their
  descriptions (Tessera already reports loss and its cause).
- Render graph: passes declare the resources they read and write; the graph orders them, allocates transient targets, and drops
  passes whose output is never used. Optional in batch 2: the plain command API must work without it.
- Resource uploads: staging, persistent mapping where available, a fallback where not.

**post (layer 5)**
- Anti-aliasing: MSAA resolve, FXAA, SMAA; temporal AA as a later step because it needs motion vectors from the application.
- Tonemapping operators, color-space conversion, bloom, a generic full-screen pass helper.
- Every effect is a render-graph pass or a plain function over render targets, so it can be used without the graph.

## Feature availability

The central question for a toolkit that runs on whatever GPU the user has: what can I use here, and what happens when I ask for
something that is missing? Tessera answers in three tiers, and the engine modules do the same.

1. **Compile-time features (what the build contains).** Same pattern as ADR 0022: a feature is a CMake switch that keeps the entry
   point, answers `UNSUPPORTED` when absent, and is reported by `GetBuildInfo().features`. Examples: SIMD paths, the software
   occlusion rasterizer, the render graph, the compute path. The C API and the ABI baseline are identical in every configuration.
2. **Device capabilities (what this GPU and driver can do).** Queried once per device and stored in a plain struct
   (`DeviceCaps`): API version, limits (max texture size, max attachments, max samples), and a bitset of named features
   (instancing, indirect draw, compute, sparse buffers, timer queries, sRGB framebuffers, float render targets, ...). The struct
   is versioned by `structSize`. It comes from real queries through Tessera's loader, never from the vendor string.
3. **Driver quirks (what is known to be broken).** Tessera's quirk table already exists for context creation. The draw layer gets
   its own table keyed the same way (vendor, driver, renderer). A quirk may switch a capability off in `DeviceCaps`; it never
   adds one. Each entry names the evidence it came from, as in `docs/quirks.md`.

**How a request is handled.**
- A resource or pipeline description may list **required** features and **preferred** ones. Missing required features fail the
  call with `UNSUPPORTED` and a message naming the feature; missing preferred ones are skipped and recorded.
- Where a fallback exists the library takes it automatically only if the description says it may (`ALLOW_FALLBACK`): for example
  indirect draw becomes a loop of direct draws, MSAA falls back to FXAA, a float target falls back to a half-float one. The
  fallback taken is reported back in the result struct, so a caller can see it happened.
- Nothing silently gets worse: either the exact thing, a documented fallback the caller allowed, or an error.
- A `ExplainFeature(name)` call returns the same kind of text as `tessera-diag --explain`: what is missing, what was tried, the
  smallest change that works.
- Capabilities and the fallbacks taken are exported by `tessera-diag` (or its engine successor) as JSON, so compatibility results
  go into `docs/compat.md` as for contexts today.
- Tests: a fake device that reports a chosen capability set lets CI run every fallback path without a GPU, the same way
  `cgl_fake` tests the macOS backend on other systems.

## Dependencies on the outside

- **Third-party code:** none in layers 1-2. The draw layer may use one shader front end (see open question 3); anything added
  must be vendored with its licence, listed in the SBOM, and removable by a build switch.
- **Language:** C++17 internally as today, C ABI at the boundary, no RTTI or exceptions required of the caller.
- **Platforms:** the CPU modules must build wherever Tessera does (Windows, Linux, macOS, plus the cross builds). The draw layer
  is as portable as Tessera's backends.

## Testing and quality gates

- **No GPU in CI for layers 1-2:** unit tests, property tests (random input against the scalar reference), and fuzz tests for any
  parser or deserializer. This is what makes them cheap to export.
- **Draw and post:** a fake device for logic and fallbacks; the real GPU tests carry the `gpu` label and run on the owner's
  machines and the self-hosted-style jobs, as Tessera's do. Image comparison tests use a stored reference and a tolerance, and
  record which driver produced the reference.
- **Sanitizers:** the existing TSan and ASan/UBSan presets cover every module.
- **Dependency check** (see Enforcement) and **export check** run on every push.
- **Benchmarks:** each CPU module has a micro-benchmark with a recorded baseline; a large regression is reported, not a failure
  (timing on shared runners is noisy).
- **Release gate:** the same `release-check.py` idea per module: versions agree, ABI baseline up to date, compat notes current.

## Export mechanics

- A module list file (`modules/<name>/module.json`) is the single source of truth: sources, public headers, dependencies,
  cpu-only flag, features, version.
- `make-sdk.py --modules culling,context` resolves dependencies (here `math` is added), checks the result against the layer
  rules, and builds an archive containing only those modules' sources, headers, CMake files, licences, SBOM entries and tests.
- `sdk-smoke.py` builds and tests every named subset from an empty directory. CI covers the common ones (`math`, `math+culling`,
  `context`, `math+culling+context+draw`) and one random subset per run, to catch a hidden dependency.
- An exported subset has its own `<Name>Config.cmake`, so `find_package(Engine COMPONENTS math culling)` works the same way
  whether it came from an export or the full tree.
- Symbol prefixing from ADR 0022 applies to every module, so two products can embed different versions side by side.
- Prebuilt binaries per module are a later addition; the source subset is the primary delivery.

## Milestones and exit criteria

| Milestone | Contents | Done when |
|---|---|---|
| E0 | `modules/` layout, `module.json`, dependency check, export tool with only Tessera in it | exporting `context` alone reproduces today's SDK (verified: same bytes as before the change; `modules_check`, `modules_check_selftest`) |
| E1 | math | all listed operations tested against references; exports alone; ABI baseline recorded. **Done locally on Windows (MSVC) and, once WSL has run, Linux; see "E1 status" below** |
| E2 | culling (frustum, batched, hierarchy, distance) | agrees with the scalar reference under random input; exports with math only; benchmark baseline |
| E3 | culling: software occlusion | tested against a brute-force reference; feature switch keeps the entry point. **Done: see docs/culling.md** (`TCULL_WITH_OCCLUSION`, tests `culling_occlusion` and `culling_noocc`) |
| E4 | draw: device interface, buffers, shaders, pipelines, command recording, frame loop | triangle and instanced scene render on WGL and EGL; fake-device tests for every fallback; context-loss recovery tested. **Done on WGL and the fake device: see docs/draw.md** (tests `draw_fake`, `draw_gl`; EGL and Linux/macOS runs come from CI) |
| E5 | draw: render graph, indirect and compute | graph reorders and prunes correctly; capability-gated paths tested on and off |
| E6 | post: MSAA resolve, FXAA, tonemap | image tests pass on two drivers; each works without the graph |
| E7 | SMAA, bloom, temporal AA hooks | as E6 |

Each milestone is ticked only when verified, with what was not verified written next to it, and with CI green (the working
agreement in `ROADMAP.md`).

## Risks

- **The device interface is the hard design problem.** Too close to OpenGL and a Vulkan backend needs a rewrite; too abstract and
  GL pays for it. Mitigation: write the interface against a recorded set of real scenes first, and build a second tiny backend
  (the fake device is one) before freezing it.
- **Scope.** Four modules and an export system is a lot for one maintainer. Mitigation: E0-E3 deliver a usable partial SDK on
  their own; stop there if needed.
- **ABI churn.** Every module adds an ABI to keep stable. Mitigation: pre-1.0 per-module version numbers, and no module is
  frozen before it has been used by at least one real program.
- **Hidden coupling.** A convenient include breaks a partial export. Mitigation: the dependency check and the random-subset
  export test.
- **Hardware coverage.** The draw layer will be verified on the same few machines as Tessera. Compatibility notes will say so.

## Open questions

1. **Names and prefixes** (for example `tmath`, `tcull`, `tdraw`).
2. **Versioning (decided in E1):** per module. Each module's version and ABI number are macros in its own header (`modules/<name>/module.json` names the header and the prefix); an exported archive lists them in `tessera-sdk.json` and is named after its modules (`tessera-sdk-math-context-src`), not after one version.
3. **Shaders** (batch 2): GLSL only, or a cross-compiler so a later Vulkan backend can share them.
4. **Release assets:** one SDK archive per module subset on demand, or fixed bundles such as `core` and `full`.
5. **Directory layout:** where Tessera's sources move, if at all. Moving them touches the SDK file list, the ABI baseline
   paths and the Java build, so the proposal is to leave Tessera where it is and add `modules/` beside it.

## Not decided here

Scene graph, ECS, physics, audio, input, asset pipeline and scripting. They belong to a possible game layer and are out of
scope until the renderer blocks exist.

## E1 status (math)

`modules/math` (docs/math.md): a header-only INTERFACE library, `tmath`, C99 and C++17. Types are floats only.
Built: vectors, 3x3 and 4x4 matrices with inverse, look-at, perspective and orthographic projections for every combination of
reverse-Z, infinite far and 0..1 / -1..1 clip depth, quaternions with slerp and compose/decompose, boxes, spheres, planes, rays,
frustum extraction and conservative classification, a linear (with mark/rewind) and a pool allocator behind a `tmAllocator`
interface.

Changes from the plan above, decided while building it:
- **Header only, so no `GetBuildInfo` or exported functions:** the ABI is the layout of the types (sizes asserted at compile time in
  `tmath.h`) plus `TMATH_ABI_VERSION`. There is no symbol list for `abi-check.py` to compare, so no baseline file.
- **Frustum construction and per-object classification are in math, not culling.** They are a few lines each and culling's scalar
  reference needs them; culling will add the batched, hierarchical and occlusion forms.
- **Not done:** double-precision variants, SIMD, Vec2/Vec4 length and normalise, shear in decompose. None is needed yet.
- **Mat4 inverse is general and computed in double** (about 3x slower than an affine inverse); a fast affine inverse can be added
  next to it when a hot path asks for one.

Checks added: `check-modules.py` now scans a cpu-only module's files for GL, window-system, `dlfcn.h` and Tessera includes and reads each
module's version macros; `make-sdk.py --modules a,b` exports any set (math alone gets a generated top-level `CMakeLists.txt`; with
context, Tessera's own is kept and picks up `modules/*`); `module-smoke.py` builds and tests an export from an empty directory.

## E2 status (culling)

Built `modules/culling` (`tcull`, layer 2, cpu-only, depends on math): batched sphere and box culling against a frustum, a maximum
distance and a smallest on-screen size, with the culling reason per object; a BVH (median split, refit, query); a build without the
BVH (`TCULL_WITH_BVH=OFF`) that answers `UNSUPPORTED`; a benchmark with a recorded baseline. See `docs/culling.md`.

Changes from the plan above, decided while building it:
- **AoS input instead of SoA.** SoA pays off with SIMD, which is not written yet; the scalar path is the reference SIMD will be tested against.
- **Compiled static library, not header-only:** it has an opaque handle and a feature switch, so it is a real C ABI with a baseline
  (`docs/abi/culling.json`, checked by `abi_check_culling`; `abi-check.py` now takes `--api-prefix` and `--symbols`).
- **Shared shape:** `modules/ModuleOptions.cmake` holds the warning and sanitizer settings every module uses; math uses it too.
- **Deferred:** SIMD and threaded batches, a shared build with `abi-check --lib`, the symbol prefix, orthographic size culling, SAH builds.

Verified on Windows (MSVC): 93,000 checks, no-BVH build, export from an empty directory, ABI baseline, 12 mutations all caught. Not yet
run on Linux or macOS.

Also fixed after the E1 CI run: gcc `maybe-uninitialized` in the math test, MSVC C4723 in `tmRayAabb` callers, clang-format on the new
modules, and `module-smoke.py` reading ctest's summary on macOS (it prints "100% tests passed out of N" there).

## Context as a module (done)

Tessera, the context module, now lives in `modules/context/` the way every other module does: `include/`, `src/`, `cmake/` (the source
manifest, the CMake that reads it, the embed entry point, `build-recipe.py`), `tests/`, `tools/diag/`, `porting/` and its own
`CMakeLists.txt`. Nothing of its code or ABI changed; the public include path is still `<tessera/tessera.h>`.

- **The top-level `CMakeLists.txt`** only declares what every module shares (CTest, `TESSERA_BUILD_TESTS`, `TESSERA_WARNINGS_AS_ERRORS`,
  `TESSERA_SANITIZE`), adds every module under `modules/`, and configures CPack. `scripts/CMakeLists.txt` registers the checks of the
  repository itself (module layout, the SDK generator, release scripts, per-module export smoke tests).
- **The exporter has one path for the build:** the archive of any set of modules carries the repository's own top-level
  `CMakeLists.txt` (it adds whichever modules are present), so the generated top-level file is gone. The README text still differs
  between the Tessera-only archive and a subset.
- **Build directories keep their names** (`build/<preset>/tests`, `tools/diag`, `bindings/java`; the library is still written to the top
  of the build tree) so that CI and scripts did not change.
- **Embedders:** the documented entry points moved with the files: `include(<sdk>/modules/context/cmake/tessera-embed.cmake)` and
  `python <sdk>/modules/context/cmake/build-recipe.py`. `add_subdirectory(<sdk>)` is unchanged.
- **Stayed at the top level:** `bindings/` (language bindings), `docs/`, `packaging/`, `scripts/`.
- **Namespaces:** `tessera` is the root of the C++ namespaces and each module has its own below it: the context library's internals are
  `tessera::context` (and `tessera::context::win32`, `::x11`, `::egl`, `::cgl`, `::crossapi`), the culling module's are `tessera::cull`;
  math is a C header and has none. The C ABIs (`tessera*`, `tcull*`, `tm*`) are unchanged. `-Dtessera=<prefix>tessera` still renames the
  root, so a prefixed build gets `<prefix>tessera::context`. An extra backend now declares `tessera::context::registerExtraBackends()`.
