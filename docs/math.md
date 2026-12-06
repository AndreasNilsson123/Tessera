# tmath: the math module

Layer 1 of the engine (docs/engine-plan.md). Vectors, matrices, quaternions, bounding volumes, planes, rays, frustums and
allocators. **Header only**, C99 and C++, with nothing to link but the C math library, and no GPU, GL or Tessera code
(`scripts/check-modules.py` fails the build if a file of this module includes such a header).

```c
#include "tmath/tmath.h"

tmMat4 view = tmMat4LookAt(tmV3(0, 2, 5), tmV3(0, 0, 0), tmV3(0, 1, 0));
tmMat4 proj = tmMat4Perspective(1.0f, 16.0f / 9.0f, 0.1f, 0.0f, TM_PROJ_REVERSE_Z | TM_PROJ_INFINITE_FAR);
tmMat4 vp = tmMat4Mul(&proj, &view);
tmFrustum fr = tmFrustumFromMatrix(&vp, TM_PROJ_REVERSE_Z | TM_PROJ_INFINITE_FAR);
if (tmFrustumClassifySphere(&fr, sphere) != TM_OUTSIDE) { /* draw it */ }
```

With CMake: `target_link_libraries(app PRIVATE Tmath::tmath)`, or just add `modules/math/include` to the include path.

## Conventions

| | |
|---|---|
| Handedness | right-handed; a camera looks down -Z, +Y is up |
| Matrices | column-major (`m[column * N + row]`), column vectors: `M * v`; `tmMat4Mul(a, b)` applies `b` first |
| Quaternions | `(x, y, z, w)`, `w` is the scalar part; counter-clockwise looking down the axis |
| Clip depth | 0..1; `TM_PROJ_CLIP_NEG_ONE` gives OpenGL's -1..1; `TM_PROJ_REVERSE_Z` maps near to 1; `TM_PROJ_INFINITE_FAR` drops the far plane |
| Planes | `(normal, d)`; `dot(normal, p) + d >= 0` is the positive side, the inside of a frustum |
| Precision | `float`; the inverse is computed in double |

The GL clip-space difference is handled in the projection and frustum functions, once, by the flags, not by each caller.

## What is in it

- **Vectors:** `tmVec2/3/4` with add, subtract, scale, dot; for `tmVec3` also cross, length, normalise (the zero vector for zero input,
  never NaN), min, max, lerp.
- **Matrices:** `tmMat3`, `tmMat4`: identity, multiply, transpose, inverse (returns 0 for a singular or non-finite matrix and leaves
  the output alone), translation, scaling, point/direction/homogeneous transforms, look-at, perspective and orthographic projections.
- **Quaternions:** multiply, conjugate, normalise, from axis and angle, rotate a vector, to and from a rotation matrix, slerp,
  and `tmMat4Compose` / `tmMat4Decompose` for translation + rotation + scale (a mirror is reported as a negative x scale).
- **Volumes:** `tmAabb` (expand, merge, overlap, transform), `tmSphere`, `tmPlane`, `tmRay`, and the tests between them: sphere or
  box against a plane, sphere against box, ray against sphere, box and triangle.
- **Frustum:** `tmFrustumFromMatrix` and a conservative classification of spheres and boxes (`TM_INSIDE`, `TM_INTERSECTS`, `TM_OUTSIDE`).
  Near a corner it may say `TM_INTERSECTS` for a volume that is just outside; it never says `TM_OUTSIDE` for one that is partly inside.
- **Allocators** over memory you own, none calling `malloc`: `tmLinear` (bump; with `tmLinearMark` / `tmLinearRewind` it is a stack)
  and `tmPool` (fixed blocks, O(1)); `tmAllocator` is the interface the other modules accept, with adapters for both.

## Rules

- **Threads:** no global state. Everything is callable from any thread; an allocator is used by one thread at a time.
- **Errors:** a function that can fail returns 0 or `NULL` and changes nothing; there is no exception and no `abort`.
  Not detected, and so the caller's rule: freeing a pool block twice.
- **Exactness:** `+ - * /` and `sqrt` are IEEE; `sinf`, `cosf`, `tanf` and `acosf` are the C library's, so a result that uses them can
  differ in the last digits between platforms. Do not compare such results for equality.
- **ABI:** the types are plain structs of floats. Their sizes are checked at compile time in `tmath.h`; `TMATH_ABI_VERSION` changes
  when a layout or a meaning does. Before 1.0 a minor version may change either (docs/abi-policy.md).

## Tests

`modules/math/tests/test_math.c` compares against double-precision references, definitions and sampling (a fixed seed, no GPU):
products and inverses against a double implementation, projection depth at near and far for all eight flag combinations,
frustum planes against the clip-space definition, volumes against random points inside them, rays against sampling, allocators
against alignment, exhaustion and invalid frees. `test_math_cpp.cpp` includes the header from C++17 under the strict warnings.
`ctest -R math_`.

## Not done

Double-precision types, SIMD paths, fixed-point, a random-number or noise library, curves and splines, matrix decomposition with
shear. Add them when a module needs them, not before.
