/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/**
 * tmath: vectors, matrices, quaternions, bounding volumes and allocators for the Tessera engine modules
 * (docs/math.md).
 *
 * Header only, C99 and C++ (every function is `static inline`; there is nothing to link but the C math
 * library). Layer 1: it depends on nothing and never touches a GPU, GL or Tessera header
 * (scripts/check-modules.py enforces that).
 *
 * Conventions, stated once:
 *   - right-handed; a camera looks down -Z, +Y is up;
 *   - matrices are column-major (m[column * N + row]) and act on column vectors: M * v; tmMat4Mul(a, b)
 * applies b first;
 *   - a quaternion is (x, y, z, w) with w the scalar part; rotations are counter-clockwise looking down the
 * axis;
 *   - clip depth is 0..1 unless TM_PROJ_CLIP_NEG_ONE (the OpenGL default) asks for -1..1;
 *   - a plane is (normal, d): points with dot(normal, p) + d >= 0 are on its positive side, which is the
 * inside of a frustum.
 *
 * Exactness: + - * / and sqrt follow IEEE; sinf, cosf, tanf and acosf are the C library's, so results that
 * use them may differ in the last digits between platforms. The library has no global state and is safe to
 * call from any thread.
 */
#ifndef TMATH_H
#define TMATH_H

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define TMATH_VERSION_MAJOR 0
#define TMATH_VERSION_MINOR 1
#define TMATH_VERSION_PATCH 0
/** Bumped when the layout of a type or the meaning of a function changes. Pre-1.0 a minor version may do so.
 */
#define TMATH_ABI_VERSION 1

#define TM_INLINE static inline
#define TM_PI 3.14159265358979323846f

/* The order matters (each header uses the types of those before it), so the formatter must not sort it. */
/* clang-format off */
#include "tm_vec.h"
#include "tm_mat.h"
#include "tm_quat.h"
#include "tm_geom.h"
#include "tm_alloc.h"
/* clang-format on */

/* The layout of every type is part of the ABI (a program may pass them between modules built apart). A
 * compile error here means the layout changed: bump TMATH_ABI_VERSION on purpose. */
#define TM_LAYOUT(type, size) typedef char tm_layout_##type[(sizeof(type) == (size)) ? 1 : -1]
TM_LAYOUT(tmVec2, 8);
TM_LAYOUT(tmVec3, 12);
TM_LAYOUT(tmVec4, 16);
TM_LAYOUT(tmMat3, 36);
TM_LAYOUT(tmMat4, 64);
TM_LAYOUT(tmQuat, 16);
TM_LAYOUT(tmAabb, 24);
TM_LAYOUT(tmSphere, 16);
TM_LAYOUT(tmPlane, 16);
TM_LAYOUT(tmRay, 24);
TM_LAYOUT(tmFrustum, 96);
#undef TM_LAYOUT

#endif /* TMATH_H */
