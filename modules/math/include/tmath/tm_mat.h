/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Matrices and projections. Included by tmath.h. Column-major: element (row r, column c) is m[c * N + r]. */
#ifndef TM_MAT_H
#define TM_MAT_H

typedef struct tmMat3 {
    float m[9];
} tmMat3;
typedef struct tmMat4 {
    float m[16];
} tmMat4;

/** Projection flags (tmMat4Perspective, tmMat4Ortho, tmFrustumFromMatrix). */
#define TM_PROJ_REVERSE_Z                                                                                    \
    1u /**< near maps to depth 1 and far to 0: far better float precision for deep scenes */
#define TM_PROJ_INFINITE_FAR 2u /**< perspective only: no far plane (the far argument is ignored) */
#define TM_PROJ_CLIP_NEG_ONE                                                                                 \
    4u /**< clip depth -1..1 (OpenGL's default) instead of 0..1 (Vulkan, D3D, glClipControl) */

TM_INLINE tmMat3 tmMat3Identity(void) {
    tmMat3 r = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    return r;
}

TM_INLINE tmMat4 tmMat4Identity(void) {
    tmMat4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    return r;
}

/** a * b: b is applied first. */
TM_INLINE tmMat4 tmMat4Mul(const tmMat4* a, const tmMat4* b) {
    tmMat4 r;
    int c, row, k;
    for (c = 0; c < 4; ++c)
        for (row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (k = 0; k < 4; ++k)
                s += a->m[k * 4 + row] * b->m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

TM_INLINE tmMat3 tmMat3Mul(const tmMat3* a, const tmMat3* b) {
    tmMat3 r;
    int c, row, k;
    for (c = 0; c < 3; ++c)
        for (row = 0; row < 3; ++row) {
            float s = 0.0f;
            for (k = 0; k < 3; ++k)
                s += a->m[k * 3 + row] * b->m[c * 3 + k];
            r.m[c * 3 + row] = s;
        }
    return r;
}

TM_INLINE tmMat4 tmMat4Transpose(const tmMat4* a) {
    tmMat4 r;
    int c, row;
    for (c = 0; c < 4; ++c)
        for (row = 0; row < 4; ++row)
            r.m[row * 4 + c] = a->m[c * 4 + row];
    return r;
}

TM_INLINE tmMat3 tmMat3Transpose(const tmMat3* a) {
    tmMat3 r;
    int c, row;
    for (c = 0; c < 3; ++c)
        for (row = 0; row < 3; ++row)
            r.m[row * 3 + c] = a->m[c * 3 + row];
    return r;
}

/** The upper-left 3x3 (rotation and scale, no translation). */
TM_INLINE tmMat3 tmMat3FromMat4(const tmMat4* a) {
    tmMat3 r;
    int c, row;
    for (c = 0; c < 3; ++c)
        for (row = 0; row < 3; ++row)
            r.m[c * 3 + row] = a->m[c * 4 + row];
    return r;
}

/**
 * Inverse of a general 4x4 (computed in double). Returns 1 and writes *out, or 0 and leaves *out alone when
 * the matrix is singular (determinant 0) or has non-finite elements. A nearly singular matrix gives an
 * inverse with large error: the caller decides what "nearly" means for its data.
 */
TM_INLINE int tmMat4Inverse(const tmMat4* a, tmMat4* out) {
    double m[16], inv[16], det;
    int i;
    for (i = 0; i < 16; ++i)
        m[i] = (double)a->m[i];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (det == 0.0 || det != det || det - det != 0.0)
        return 0;
    det = 1.0 / det;
    for (i = 0; i < 16; ++i) {
        double v = inv[i] * det;
        if (v != v || v - v != 0.0)
            return 0; /* overflow to infinity or NaN: the matrix is too close to singular to invert in float
                       */
    }
    for (i = 0; i < 16; ++i)
        out->m[i] = (float)(inv[i] * det);
    return 1;
}

/** Inverse of a 3x3 (computed in double); same contract as tmMat4Inverse. */
TM_INLINE int tmMat3Inverse(const tmMat3* a, tmMat3* out) {
    double m[9], c[9], det;
    int i;
    for (i = 0; i < 9; ++i)
        m[i] = (double)a->m[i];
    c[0] = m[4] * m[8] - m[7] * m[5];
    c[1] = m[7] * m[2] - m[1] * m[8];
    c[2] = m[1] * m[5] - m[4] * m[2];
    c[3] = m[6] * m[5] - m[3] * m[8];
    c[4] = m[0] * m[8] - m[6] * m[2];
    c[5] = m[3] * m[2] - m[0] * m[5];
    c[6] = m[3] * m[7] - m[6] * m[4];
    c[7] = m[6] * m[1] - m[0] * m[7];
    c[8] = m[0] * m[4] - m[3] * m[1];
    det = m[0] * c[0] + m[1] * c[3] + m[2] * c[6];
    if (det == 0.0 || det != det || det - det != 0.0)
        return 0;
    det = 1.0 / det;
    for (i = 0; i < 9; ++i) {
        double v = c[i] * det;
        if (v != v || v - v != 0.0)
            return 0;
    }
    /* c holds the adjugate in column-major order already */
    for (i = 0; i < 9; ++i)
        out->m[i] = (float)(c[i] * det);
    return 1;
}

TM_INLINE tmMat4 tmMat4Translation(tmVec3 t) {
    tmMat4 r = tmMat4Identity();
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

TM_INLINE tmMat4 tmMat4Scaling(tmVec3 s) {
    tmMat4 r = tmMat4Identity();
    r.m[0] = s.x;
    r.m[5] = s.y;
    r.m[10] = s.z;
    return r;
}

/** M * (p, 1) without the perspective divide: for affine matrices (translation, rotation, scale). */
TM_INLINE tmVec3 tmMat4TransformPoint(const tmMat4* a, tmVec3 p) {
    return tmV3(a->m[0] * p.x + a->m[4] * p.y + a->m[8] * p.z + a->m[12],
                a->m[1] * p.x + a->m[5] * p.y + a->m[9] * p.z + a->m[13],
                a->m[2] * p.x + a->m[6] * p.y + a->m[10] * p.z + a->m[14]);
}

/** M * (d, 0): a direction, unaffected by translation. */
TM_INLINE tmVec3 tmMat4TransformDir(const tmMat4* a, tmVec3 d) {
    return tmV3(a->m[0] * d.x + a->m[4] * d.y + a->m[8] * d.z, a->m[1] * d.x + a->m[5] * d.y + a->m[9] * d.z,
                a->m[2] * d.x + a->m[6] * d.y + a->m[10] * d.z);
}

/** M * v for a full homogeneous vector: use it with projection matrices (divide by w yourself). */
TM_INLINE tmVec4 tmMat4TransformVec4(const tmMat4* a, tmVec4 v) {
    return tmV4(a->m[0] * v.x + a->m[4] * v.y + a->m[8] * v.z + a->m[12] * v.w,
                a->m[1] * v.x + a->m[5] * v.y + a->m[9] * v.z + a->m[13] * v.w,
                a->m[2] * v.x + a->m[6] * v.y + a->m[10] * v.z + a->m[14] * v.w,
                a->m[3] * v.x + a->m[7] * v.y + a->m[11] * v.z + a->m[15] * v.w);
}

TM_INLINE tmVec3 tmMat3MulVec3(const tmMat3* a, tmVec3 v) {
    return tmV3(a->m[0] * v.x + a->m[3] * v.y + a->m[6] * v.z, a->m[1] * v.x + a->m[4] * v.y + a->m[7] * v.z,
                a->m[2] * v.x + a->m[5] * v.y + a->m[8] * v.z);
}

/** View matrix of a camera at `eye` looking at `center`. `up` must not be parallel to the view direction (the
 * result is then degenerate: the zero vector is used for the side axis). */
TM_INLINE tmMat4 tmMat4LookAt(tmVec3 eye, tmVec3 center, tmVec3 up) {
    tmVec3 f = tmV3Normalize(tmV3Sub(center, eye));
    tmVec3 s = tmV3Normalize(tmV3Cross(f, up));
    tmVec3 u = tmV3Cross(s, f);
    tmMat4 r = tmMat4Identity();
    r.m[0] = s.x;
    r.m[4] = s.y;
    r.m[8] = s.z;
    r.m[12] = -tmV3Dot(s, eye);
    r.m[1] = u.x;
    r.m[5] = u.y;
    r.m[9] = u.z;
    r.m[13] = -tmV3Dot(u, eye);
    r.m[2] = -f.x;
    r.m[6] = -f.y;
    r.m[10] = -f.z;
    r.m[14] = tmV3Dot(f, eye);
    return r;
}

/**
 * Perspective projection of a camera looking down -Z. fovY in radians, aspect = width / height, 0 < near <
 * far (far is ignored with TM_PROJ_INFINITE_FAR). View-space depth -near maps to depth 0 (1 with
 * TM_PROJ_REVERSE_Z), -far to 1 (0); the depth range is 0..1, or -1..1 with TM_PROJ_CLIP_NEG_ONE.
 */
TM_INLINE tmMat4 tmMat4Perspective(float fovY, float aspect, float n, float f, unsigned flags) {
    /* clip z = A * z + B with clip w = -z */
    float t = tanf(fovY * 0.5f), a, b;
    tmMat4 r = {{0}};
    if (flags & TM_PROJ_INFINITE_FAR) {
        a = (flags & TM_PROJ_REVERSE_Z) ? 0.0f : -1.0f;
        b = (flags & TM_PROJ_REVERSE_Z) ? n : -n;
    } else if (flags & TM_PROJ_REVERSE_Z) {
        a = n / (f - n);
        b = n * f / (f - n);
    } else {
        a = f / (n - f);
        b = n * f / (n - f);
    }
    if (flags & TM_PROJ_CLIP_NEG_ONE) { /* z' = 2z - w, and w = -z */
        a = 2.0f * a + 1.0f;
        b = 2.0f * b;
    }
    r.m[0] = 1.0f / (aspect * t);
    r.m[5] = 1.0f / t;
    r.m[10] = a;
    r.m[11] = -1.0f;
    r.m[14] = b;
    return r;
}

/** Orthographic projection of the box [l, r] x [b, t] x [-near, -far] (TM_PROJ_INFINITE_FAR is ignored). */
TM_INLINE tmMat4 tmMat4Ortho(float l, float rt, float b, float t, float n, float f, unsigned flags) {
    /* clip z = A * z + B with clip w = 1 */
    float a = (flags & TM_PROJ_REVERSE_Z) ? 1.0f / (f - n) : -1.0f / (f - n);
    float c = (flags & TM_PROJ_REVERSE_Z) ? f / (f - n) : -n / (f - n);
    tmMat4 r = tmMat4Identity();
    if (flags & TM_PROJ_CLIP_NEG_ONE) { /* z' = 2z - w, and w = 1 */
        a = 2.0f * a;
        c = 2.0f * c - 1.0f;
    }
    r.m[0] = 2.0f / (rt - l);
    r.m[5] = 2.0f / (t - b);
    r.m[10] = a;
    r.m[12] = -(rt + l) / (rt - l);
    r.m[13] = -(t + b) / (t - b);
    r.m[14] = c;
    return r;
}

#endif /* TM_MAT_H */
