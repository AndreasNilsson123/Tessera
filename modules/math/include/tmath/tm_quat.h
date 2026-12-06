/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Quaternions and transform composition. Included by tmath.h. */
#ifndef TM_QUAT_H
#define TM_QUAT_H

typedef struct tmQuat {
    float x, y, z, w;
} tmQuat;

TM_INLINE tmQuat tmQuatIdentity(void) {
    tmQuat q = {0.0f, 0.0f, 0.0f, 1.0f};
    return q;
}

/** a * b: b is applied first. */
TM_INLINE tmQuat tmQuatMul(tmQuat a, tmQuat b) {
    tmQuat q;
    q.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
    q.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
    q.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
    q.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
    return q;
}

TM_INLINE tmQuat tmQuatConjugate(tmQuat a) {
    tmQuat q = {-a.x, -a.y, -a.z, a.w};
    return q;
}
TM_INLINE float tmQuatDot(tmQuat a, tmQuat b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

/** a / |a|; the identity when |a| is 0. */
TM_INLINE tmQuat tmQuatNormalize(tmQuat a) {
    float l = sqrtf(tmQuatDot(a, a));
    tmQuat q;
    if (!(l > 0.0f))
        return tmQuatIdentity();
    q.x = a.x / l;
    q.y = a.y / l;
    q.z = a.z / l;
    q.w = a.w / l;
    return q;
}

/** Rotation by `radians` about `axis` (normalised here; a zero axis gives the identity). */
TM_INLINE tmQuat tmQuatFromAxisAngle(tmVec3 axis, float radians) {
    tmVec3 n = tmV3Normalize(axis);
    float s = sinf(radians * 0.5f);
    tmQuat q;
    q.x = n.x * s;
    q.y = n.y * s;
    q.z = n.z * s;
    q.w = (n.x == 0.0f && n.y == 0.0f && n.z == 0.0f) ? 1.0f : cosf(radians * 0.5f);
    return q;
}

/** Rotates v by the unit quaternion q. */
TM_INLINE tmVec3 tmQuatRotate(tmQuat q, tmVec3 v) {
    tmVec3 u = tmV3(q.x, q.y, q.z);
    tmVec3 t = tmV3Scale(tmV3Cross(u, v), 2.0f);
    return tmV3Add(tmV3Add(v, tmV3Scale(t, q.w)), tmV3Cross(u, t));
}

TM_INLINE tmMat3 tmQuatToMat3(tmQuat q) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z,
          wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    tmMat3 r;
    r.m[0] = 1.0f - 2.0f * (yy + zz);
    r.m[1] = 2.0f * (xy + wz);
    r.m[2] = 2.0f * (xz - wy);
    r.m[3] = 2.0f * (xy - wz);
    r.m[4] = 1.0f - 2.0f * (xx + zz);
    r.m[5] = 2.0f * (yz + wx);
    r.m[6] = 2.0f * (xz + wy);
    r.m[7] = 2.0f * (yz - wx);
    r.m[8] = 1.0f - 2.0f * (xx + yy);
    return r;
}

/** The unit quaternion of a rotation matrix (no scale, no shear: use tmMat4Decompose for those). */
TM_INLINE tmQuat tmQuatFromMat3(const tmMat3* a) {
    const float* m = a->m; /* element (row r, column c) = m[c * 3 + r] */
    float tr = m[0] + m[4] + m[8], s;
    tmQuat q;
    if (tr > 0.0f) {
        s = sqrtf(tr + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m[5] - m[7]) / s;
        q.y = (m[6] - m[2]) / s;
        q.z = (m[1] - m[3]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        s = sqrtf(1.0f + m[0] - m[4] - m[8]) * 2.0f;
        q.w = (m[5] - m[7]) / s;
        q.x = 0.25f * s;
        q.y = (m[3] + m[1]) / s;
        q.z = (m[6] + m[2]) / s;
    } else if (m[4] > m[8]) {
        s = sqrtf(1.0f + m[4] - m[0] - m[8]) * 2.0f;
        q.w = (m[6] - m[2]) / s;
        q.x = (m[3] + m[1]) / s;
        q.y = 0.25f * s;
        q.z = (m[7] + m[5]) / s;
    } else {
        s = sqrtf(1.0f + m[8] - m[0] - m[4]) * 2.0f;
        q.w = (m[1] - m[3]) / s;
        q.x = (m[6] + m[2]) / s;
        q.y = (m[7] + m[5]) / s;
        q.z = 0.25f * s;
    }
    return tmQuatNormalize(q);
}

/** Spherical interpolation along the shorter arc; falls back to a normalised lerp when the quaternions are
 * nearly equal. */
TM_INLINE tmQuat tmQuatSlerp(tmQuat a, tmQuat b, float t) {
    float d = tmQuatDot(a, b), wa, wb;
    tmQuat q;
    if (d < 0.0f) {
        b.x = -b.x;
        b.y = -b.y;
        b.z = -b.z;
        b.w = -b.w;
        d = -d;
    }
    if (d > 0.9995f) {
        wa = 1.0f - t;
        wb = t;
    } else {
        float theta = acosf(d), s = sinf(theta);
        wa = sinf((1.0f - t) * theta) / s;
        wb = sinf(t * theta) / s;
    }
    q.x = wa * a.x + wb * b.x;
    q.y = wa * a.y + wb * b.y;
    q.z = wa * a.z + wb * b.z;
    q.w = wa * a.w + wb * b.w;
    return tmQuatNormalize(q);
}

TM_INLINE tmMat4 tmQuatToMat4(tmQuat q) {
    tmMat3 r3 = tmQuatToMat3(q);
    tmMat4 r = tmMat4Identity();
    int c, row;
    for (c = 0; c < 3; ++c)
        for (row = 0; row < 3; ++row)
            r.m[c * 4 + row] = r3.m[c * 3 + row];
    return r;
}

/** T * R * S: scale first, then rotate, then translate. */
TM_INLINE tmMat4 tmMat4Compose(tmVec3 translation, tmQuat rotation, tmVec3 scale) {
    tmMat4 r = tmQuatToMat4(rotation);
    int row;
    for (row = 0; row < 3; ++row) {
        r.m[row] *= scale.x;
        r.m[4 + row] *= scale.y;
        r.m[8 + row] *= scale.z;
    }
    r.m[12] = translation.x;
    r.m[13] = translation.y;
    r.m[14] = translation.z;
    return r;
}

/**
 * Splits an affine matrix made of translation, rotation and scale (no shear, no perspective) back into its
 * parts. A negative determinant is reported as a negative x scale. Returns 0 (outputs untouched) when a scale
 * is 0 or a value is not finite.
 */
TM_INLINE int tmMat4Decompose(const tmMat4* a, tmVec3* translation, tmQuat* rotation, tmVec3* scale) {
    tmVec3 c0 = tmV3(a->m[0], a->m[1], a->m[2]), c1 = tmV3(a->m[4], a->m[5], a->m[6]),
           c2 = tmV3(a->m[8], a->m[9], a->m[10]);
    float sx = tmV3Length(c0), sy = tmV3Length(c1), sz = tmV3Length(c2);
    tmMat3 r3;
    if (!(sx > 0.0f && sy > 0.0f && sz > 0.0f) || sx - sx != 0.0f || sy - sy != 0.0f || sz - sz != 0.0f)
        return 0;
    if (tmV3Dot(tmV3Cross(c0, c1), c2) < 0.0f)
        sx = -sx;
    c0 = tmV3Scale(c0, 1.0f / sx);
    c1 = tmV3Scale(c1, 1.0f / sy);
    c2 = tmV3Scale(c2, 1.0f / sz);
    r3.m[0] = c0.x;
    r3.m[1] = c0.y;
    r3.m[2] = c0.z;
    r3.m[3] = c1.x;
    r3.m[4] = c1.y;
    r3.m[5] = c1.z;
    r3.m[6] = c2.x;
    r3.m[7] = c2.y;
    r3.m[8] = c2.z;
    *translation = tmV3(a->m[12], a->m[13], a->m[14]);
    *rotation = tmQuatFromMat3(&r3);
    *scale = tmV3(sx, sy, sz);
    return 1;
}

#endif /* TM_QUAT_H */
