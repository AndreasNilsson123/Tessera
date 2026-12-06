# tcull: the culling module

Layer 2 of the engine (docs/engine-plan.md). Decides, on the CPU, what is worth drawing: spheres and boxes against a view frustum,
a maximum distance and a smallest on-screen size, in batches, over a bounding volume hierarchy (BVH), and against a small CPU depth
buffer you draw big occluders into (software occlusion). It needs only the math
module (`tmath`); there is no GPU, GL or Tessera code in it (`scripts/check-modules.py` enforces that).

A stable C API in the style of Tessera's (`modules/culling/include/tcull/tcull.h`): structs that start with `structSize`, an opaque
handle, a result code from every call. The implementation is C++17 behind it. Built as a static library (`Tcull::tcull`).

```c
TcullCullDesc d = {0};
d.structSize = sizeof d;
d.tests = TCULL_TEST_FRUSTUM | TCULL_TEST_DISTANCE;
d.frustum = &frustum;                       /* tmFrustumFromMatrix(&viewProjection, flags) */
d.eye[0] = eye.x; d.eye[1] = eye.y; d.eye[2] = eye.z;
d.maxDistance = 500.0f;

/* batched: one result byte per object, saying why it was culled */
tcullCullBoxes(&d, boxes, count, results);
tcullCompactVisible(results, count, indices, capacity, &visible);

/* or over a hierarchy built once and refitted when things move */
TcullBvhDesc bd = {0};
bd.structSize = sizeof bd; bd.bounds = boxes; bd.count = count;
TcullBvh bvh; tcullBvhCreate(&bd, &bvh);
tcullBvhCull(bvh, &d, indices, capacity, &visible);
tcullBvhRefit(bvh, movedBoxes, count);
tcullBvhDestroy(bvh);

/* occlusion: draw a few big solid occluders, then test what the frustum left (same results array) */
TcullOcclusionDesc od = {0};
od.structSize = sizeof od; od.width = 320; od.height = 180;   /* od.flags = TCULL_OCCLUSION_REVERSE_Z if the matrix is reverse-Z */
TcullOcclusion occ; tcullOcclusionCreate(&od, &occ);
tcullOcclusionClear(occ);                                      /* each frame */
tcullOcclusionRasterizeBoxes(occ, &viewProjection, occluderBoxes, occluderCount);
tcullOcclusionTestBoxes(occ, &viewProjection, boxes, count, results);   /* writes TCULL_CULLED_OCCLUDED */
tcullOcclusionDestroy(occ);
```

## What each call does

| Call | |
|---|---|
| `tcullCullSpheres`, `tcullCullBoxes` | one byte per object: `TCULL_VISIBLE_INSIDE` (wholly inside the frustum), `TCULL_VISIBLE_PARTIAL` (crosses a plane, or the frustum was not tested), or a culled value that names the first test that culled it: `TCULL_CULLED_DISTANCE`, `TCULL_CULLED_SIZE`, then the frustum plane (`LEFT RIGHT BOTTOM TOP DEPTH0 DEPTH1`) |
| `tcullCompactVisible` | the indices of the objects not culled, ascending; `TCULL_ERROR_BUFFER_TOO_SMALL` with the full count when `capacity` is too small, never a write past it |
| `tcullBvhCreate` | median split along the widest axis: balanced, so the depth is at most about log2(n) + 1 whatever the objects look like. One memory block, from your `tmAllocator` or `malloc` |
| `tcullBvhRefit` | new boxes for the same objects, O(n), tree unchanged. Rebuild when the objects have moved far (queries slow down) |
| `tcullBvhCull` | the indices of what the tests do not cull; agrees with `tcullCullBoxes` over the same boxes. With only the frustum test, a node wholly inside is accepted without looking at its objects |
| `tcullBvhGetInfo` | item, node and depth counts and the bounds of everything |
| `tcullOcclusionCreate`, `Destroy`, `Clear` | a depth buffer (`width` x `height` floats, at most 8192 a side and 2^24 pixels) in one block, from your `tmAllocator` or `malloc`; cleared to "nothing drawn" |
| `tcullOcclusionRasterize` | draws indexed or plain triangles (with a vertex stride), both faces, keeping the nearest depth; triangles are clipped against the near plane. A bad index draws nothing and is an error; a triangle with a NaN or infinite vertex is skipped |
| `tcullOcclusionRasterizeBoxes` | draws each box as its 12 triangles |
| `tcullOcclusionTestBoxes` | for each box not already culled in the results array: `TCULL_CULLED_OCCLUDED` when every pixel its screen rectangle touches holds something nearer than the box's nearest point. A box that reaches the near plane, or is wholly off the screen, is left as it was |
| `tcullOcclusionGetDepth` | the buffer, for debugging overlays and tests (0 nearest, 1 farthest, whatever the projection) |

The tests, in the order they are applied: **distance** (nothing of the object within `maxDistance` of the eye), **size** (the bounding
sphere covers fewer than `minPixels` on screen; `pixelsPerUnit` = viewport height / (2 tan(fovY / 2)); perspective views only; an object
the eye is inside is never "too small"), **frustum** (conservative: near a corner it may say `PARTIAL` for a volume that is just outside,
never `CULLED` for one that is partly inside).

**Occlusion conventions.** The matrix is world to clip space, as for `tmFrustumFromMatrix`; pass `TCULL_OCCLUSION_REVERSE_Z` and
`TCULL_OCCLUSION_CLIP_NEG_ONE` when it was built with the matching `TM_PROJ_*` flags (the test covers all four combinations). Pixel (0, 0)
is the lower left. **The occluders must lie inside the real geometry:** whatever they cover hides what is behind, so use inner boxes, not
bounding boxes, for walls and terrain. The test is conservative, never calls an object hidden that a pixel-level reading shows a gap in,
except for the depth of an occluder across a single pixel (it is sampled at the pixel centre), so keep occluders a little inside their
object. A box is only tested against what it projects onto: it says nothing about the part off the screen.

## Rules

- **Errors:** null pointers, a `structSize` that is too small, a count over 2^30 - 1, a non-finite or inverted box, a negative or NaN
  parameter: `TCULL_ERROR_INVALID_ARGUMENT`, and nothing is changed. A test bit this build does not know:
  `TCULL_ERROR_UNSUPPORTED`. A caller built against a shorter struct is read only as far as its `structSize`; the rest reads as zero.
- **NaN objects:** the batched calls report them visible (no test can prove otherwise); the hierarchy refuses them at creation and refit.
- **Threads:** the calls that only read (`tcullCull*`, `tcullCompactVisible`, `tcullBvhCull`, `tcullBvhGetInfo`, `tcullOcclusionTestBoxes`,
  `tcullOcclusionGetDepth`) can run concurrently, on one BVH or depth buffer too. Create, refit, destroy, and for a depth buffer clear and
  rasterize, need it to themselves.
- **Memory:** the batched calls, `tcullBvhCull` and every `tcullOcclusion*` call except create allocate nothing. `tcullBvhCreate` makes one allocation, 16-byte aligned, and
  `tcullBvhDestroy` returns it with the size it was asked for.
- **Determinism:** same input, same output on every platform and compiler: the build uses `-ffp-contract=off`, the partition that builds the
  tree has a total order (centre, then index), and the order of `tcullBvhCull`'s output is the tree's.
- **Features:** `tcullGetBuildInfo().features`. `TCULL_WITH_BVH=OFF` (CMake) builds without the hierarchy: its functions stay and answer
  `TCULL_ERROR_UNSUPPORTED` (tested with a second build of the library, `culling_nobvh`). `TCULL_WITH_OCCLUSION=OFF` does the same for the
  `tcullOcclusion*` functions (`culling_noocc`). `TCULL_FEATURE_BVH` and `TCULL_FEATURE_OCCLUSION` in the build info say which are in.

## Tests and benchmark

`ctest -R culling`: `culling` (about 93,000 checks: every batched result against a longhand reference and against the geometry itself,
sample points inside each object; the hierarchy against the batch for 9 sizes x 4 leaf sizes x 6 test sets; refit while objects move a
little and a lot; argument validation; an allocator that counts, fails and misaligns; 4 threads on one BVH), `culling_nobvh`, and
`culling_occlusion` (about 160,000 checks: the depth buffer against a brute-force reference that casts a ray through every pixel centre at every
triangle in double precision and takes the depth from the camera's own formula, not the matrix, for all four projection flag combinations
and with triangles that cross the near plane; index lists and strides give the same buffer; box occluders equal their triangles; every box
test bracketed by a strict and a lenient version of the reference; hand-made scenes with a wall, a gap and the near plane; argument
validation; an allocator that counts, fails and misaligns; 4 threads on one buffer), `culling_noocc`, and
`culling_bench`. The benchmark prints ns per object and, in an optimised build, compares with `modules/culling/bench/baseline.txt`; it
reports a result more than 3x slower and still exits 0 (timing on a shared machine is noise). Re-record with
`tcull_bench --record` from a Release build. Baseline (Windows 11, MSVC 14.38, Release, 100,000 objects): spheres against a frustum
17 ns, boxes 30-40 ns, BVH build 1.0 us, refit 46 ns, BVH query 7 ns per object; occlusion, in a 320 x 180 buffer: 17 us to draw one large
occluder box (it covers about a quarter of the screen), 180 ns per box tested.

## Not done

SIMD and threaded batches (the scalar path is the reference they will be tested against), structure-of-arrays input (the plan called for
it; it pays off with SIMD, so it comes with it), a depth pyramid to make `tcullOcclusionTestBoxes` and large occluders cheaper (the rasterizer works in double precision per pixel; fine
for tens of occluders, replace it when it shows up in a profile), the GPU-side occlusion hook (an interface for the draw layer, E4), orthographic
occlusion tests (the code is projection-agnostic, the tests use perspective), a shared library build and its export check
(`abi-check.py --lib`), the symbol prefix of ADR 0022, orthographic size culling, and a build quality better than the median split (SAH).
