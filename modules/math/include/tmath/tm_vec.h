/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Vectors. Included by tmath.h. */
#ifndef TM_VEC_H
#define TM_VEC_H

typedef struct tmVec2 {
    float x, y;
} tmVec2;
typedef struct tmVec3 {
    float x, y, z;
} tmVec3;
typedef struct tmVec4 {
    float x, y, z, w;
} tmVec4;

TM_INLINE tmVec2 tmV2(float x, float y) {
    tmVec2 v = {x, y};
    return v;
}
TM_INLINE tmVec3 tmV3(float x, float y, float z) {
    tmVec3 v = {x, y, z};
    return v;
}
TM_INLINE tmVec4 tmV4(float x, float y, float z, float w) {
    tmVec4 v = {x, y, z, w};
    return v;
}

TM_INLINE tmVec2 tmV2Add(tmVec2 a, tmVec2 b) {
    return tmV2(a.x + b.x, a.y + b.y);
}
TM_INLINE tmVec2 tmV2Sub(tmVec2 a, tmVec2 b) {
    return tmV2(a.x - b.x, a.y - b.y);
}
TM_INLINE tmVec2 tmV2Scale(tmVec2 a, float s) {
    return tmV2(a.x * s, a.y * s);
}
TM_INLINE float tmV2Dot(tmVec2 a, tmVec2 b) {
    return a.x * b.x + a.y * b.y;
}

TM_INLINE tmVec3 tmV3Add(tmVec3 a, tmVec3 b) {
    return tmV3(a.x + b.x, a.y + b.y, a.z + b.z);
}
TM_INLINE tmVec3 tmV3Sub(tmVec3 a, tmVec3 b) {
    return tmV3(a.x - b.x, a.y - b.y, a.z - b.z);
}
TM_INLINE tmVec3 tmV3Scale(tmVec3 a, float s) {
    return tmV3(a.x * s, a.y * s, a.z * s);
}
TM_INLINE tmVec3 tmV3Min(tmVec3 a, tmVec3 b) {
    return tmV3(fminf(a.x, b.x), fminf(a.y, b.y), fminf(a.z, b.z));
}
TM_INLINE tmVec3 tmV3Max(tmVec3 a, tmVec3 b) {
    return tmV3(fmaxf(a.x, b.x), fmaxf(a.y, b.y), fmaxf(a.z, b.z));
}
TM_INLINE tmVec3 tmV3Lerp(tmVec3 a, tmVec3 b, float t) {
    return tmV3Add(a, tmV3Scale(tmV3Sub(b, a), t));
}
TM_INLINE float tmV3Dot(tmVec3 a, tmVec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
TM_INLINE tmVec3 tmV3Cross(tmVec3 a, tmVec3 b) {
    return tmV3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
TM_INLINE float tmV3LengthSq(tmVec3 a) {
    return tmV3Dot(a, a);
}
TM_INLINE float tmV3Length(tmVec3 a) {
    return sqrtf(tmV3Dot(a, a));
}
/** a / |a|; the zero vector (not NaN) when |a| is 0, so a caller that feeds it a degenerate input gets a
 * harmless result. */
TM_INLINE tmVec3 tmV3Normalize(tmVec3 a) {
    float l = tmV3Length(a);
    return l > 0.0f ? tmV3Scale(a, 1.0f / l) : tmV3(0.0f, 0.0f, 0.0f);
}

TM_INLINE tmVec4 tmV4Add(tmVec4 a, tmVec4 b) {
    return tmV4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w);
}
TM_INLINE tmVec4 tmV4Sub(tmVec4 a, tmVec4 b) {
    return tmV4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w);
}
TM_INLINE tmVec4 tmV4Scale(tmVec4 a, float s) {
    return tmV4(a.x * s, a.y * s, a.z * s, a.w * s);
}
TM_INLINE float tmV4Dot(tmVec4 a, tmVec4 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

#endif /* TM_VEC_H */
