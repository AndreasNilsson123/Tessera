/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* tmath against independent references: double-precision arithmetic, definitions (a point is in a box if ...)
 * and sampling. A fixed seed makes every run the same. No GPU, no Tessera: this runs anywhere a C compiler
 * does. */
#include <stdio.h>
#include <string.h>

#include "tmath/tmath.h"

static int g_checks, g_fail;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        ++g_checks;                                                                                          \
        if (!(c)) {                                                                                          \
            ++g_fail;                                                                                        \
            printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);                                     \
        }                                                                                                    \
    } while (0)
#define NEAR(a, b, eps) CHECK(fabs((double)(a) - (double)(b)) <= (double)(eps))

static uint32_t g_rng = 12345u;
static float frand(float lo, float hi) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return lo + (hi - lo) * ((float)(g_rng >> 8) / 16777216.0f);
}
static tmVec3 rvec(float lo, float hi) {
    return tmV3(frand(lo, hi), frand(lo, hi), frand(lo, hi));
}
static tmQuat rquat(void) {
    tmQuat q;
    q.x = frand(-1, 1);
    q.y = frand(-1, 1);
    q.z = frand(-1, 1);
    q.w = frand(-1, 1);
    return tmQuatNormalize(q);
}
static tmMat4 rtrs(void) {
    return tmMat4Compose(rvec(-5, 5), rquat(), rvec(0.5f, 2.0f));
}

/* ---- double references ---- */
static void ref_mul(const double* a, const double* b, double* r) {
    int c, row, k;
    for (c = 0; c < 4; ++c)
        for (row = 0; row < 4; ++row) {
            double s = 0;
            for (k = 0; k < 4; ++k)
                s += a[k * 4 + row] * b[c * 4 + k];
            r[c * 4 + row] = s;
        }
}
static void to_d(const tmMat4* m, double* d) {
    int i;
    for (i = 0; i < 16; ++i)
        d[i] = (double)m->m[i];
}

static void test_vec(void) {
    int i;
    tmVec3 z = tmV3Normalize(tmV3(0, 0, 0));
    CHECK(z.x == 0 && z.y == 0 && z.z == 0);
    for (i = 0; i < 200; ++i) {
        tmVec3 a = rvec(-3, 3), b = rvec(-3, 3), c = tmV3Cross(a, b), d = tmV3Cross(b, a);
        double scale = (double)tmV3Length(a) * (double)tmV3Length(b) * 1.0 + 1.0;
        NEAR(tmV3Dot(c, a), 0, 1e-5 * scale * (double)tmV3Length(a));
        NEAR(tmV3Dot(c, b), 0, 1e-5 * scale * (double)tmV3Length(b));
        NEAR(c.x, -d.x, 1e-6);
        NEAR(c.y, -d.y, 1e-6);
        NEAR(c.z, -d.z, 1e-6);
        NEAR(tmV3Length(tmV3Normalize(a)), 1.0, 1e-6);
        NEAR(tmV3Dot(a, b), (double)a.x * b.x + (double)a.y * b.y + (double)a.z * b.z, 1e-5);
        {
            tmVec3 l = tmV3Lerp(a, b, 0.0f), m = tmV3Lerp(a, b, 1.0f);
            NEAR(l.x, a.x, 1e-6);
            NEAR(m.y, b.y, 1e-5);
        }
    }
    CHECK(tmV3Cross(tmV3(1, 0, 0), tmV3(0, 1, 0)).z == 1.0f); /* right-handed */
}

static void test_mat(void) {
    int i, k;
    tmMat4 id = tmMat4Identity(), sing = {{0}};
    for (i = 0; i < 100; ++i) {
        tmMat4 a, b, p, back, inv = tmMat4Identity();
        double da[16], db[16], dp[16];
        for (k = 0; k < 16; ++k) {
            a.m[k] = frand(-2, 2);
            b.m[k] = frand(-2, 2);
        }
        p = tmMat4Mul(&a, &b);
        to_d(&a, da);
        to_d(&b, db);
        ref_mul(da, db, dp);
        for (k = 0; k < 16; ++k)
            NEAR(p.m[k], dp[k], 1e-5);
        {
            tmMat4 t = tmMat4Transpose(&a), tt = tmMat4Transpose(&t);
            CHECK(memcmp(&tt, &a, sizeof a) == 0);
            CHECK(t.m[1] == a.m[4] && t.m[4] == a.m[1]);
        }
        a = rtrs();
        CHECK(tmMat4Inverse(&a, &inv));
        back = tmMat4Mul(&a, &inv);
        for (k = 0; k < 16; ++k)
            NEAR(back.m[k], id.m[k], 2e-4);
    }
    { /* a general (projective) matrix */
        tmMat4 pr = tmMat4Perspective(1.0f, 1.5f, 0.1f, 100.0f, 0), back, inv = tmMat4Identity();
        int k2;
        CHECK(tmMat4Inverse(&pr, &inv));
        back = tmMat4Mul(&pr, &inv);
        for (k2 = 0; k2 < 16; ++k2)
            NEAR(back.m[k2], id.m[k2], 1e-4);
    }
    { /* singular and non-finite: refused, output untouched */
        tmMat4 out = tmMat4Identity(), dup = tmMat4Identity();
        dup.m[4] = 1;
        dup.m[5] = 0; /* column 1 equals column 0 */
        CHECK(!tmMat4Inverse(&sing, &out));
        CHECK(!tmMat4Inverse(&dup, &out));
        sing = tmMat4Identity();
        sing.m[3] = NAN;
        CHECK(!tmMat4Inverse(&sing, &out));
        sing.m[3] = INFINITY;
        CHECK(!tmMat4Inverse(&sing, &out));
        CHECK(memcmp(&out, &id, sizeof out) == 0);
    }
    for (i = 0; i < 100; ++i) { /* 3x3 */
        tmMat3 a = tmQuatToMat3(rquat()), back, id3 = tmMat3Identity(), t, inv = tmMat3Identity();
        tmVec3 s = rvec(0.5f, 2.0f);
        for (k = 0; k < 3; ++k) {
            a.m[k] *= s.x;
            a.m[3 + k] *= s.y;
            a.m[6 + k] *= s.z;
        }
        CHECK(tmMat3Inverse(&a, &inv));
        back = tmMat3Mul(&a, &inv);
        for (k = 0; k < 9; ++k)
            NEAR(back.m[k], id3.m[k], 2e-5);
        t = tmMat3Transpose(&a);
        CHECK(t.m[1] == a.m[3] && t.m[5] == a.m[7]);
    }
    {
        tmMat3 z3 = {{0}}, out3 = tmMat3Identity();
        CHECK(!tmMat3Inverse(&z3, &out3));
        CHECK(out3.m[0] == 1.0f);
    }
    { /* translation, scale, points and directions */
        tmMat4 t = tmMat4Translation(tmV3(1, 2, 3)), s = tmMat4Scaling(tmV3(2, 3, 4));
        tmVec3 p = tmMat4TransformPoint(&t, tmV3(1, 1, 1)), d = tmMat4TransformDir(&t, tmV3(1, 1, 1)),
               q = tmMat4TransformPoint(&s, tmV3(1, 1, 1));
        tmMat4 ts = tmMat4Mul(&t, &s);
        tmVec3 r = tmMat4TransformPoint(&ts, tmV3(1, 1, 1));
        CHECK(p.x == 2 && p.y == 3 && p.z == 4);
        CHECK(d.x == 1 && d.y == 1 && d.z == 1);
        CHECK(q.x == 2 && q.y == 3 && q.z == 4);
        CHECK(r.x == 3 && r.y == 5 && r.z == 7); /* scale first, then translate */
    }
    { /* look-at: the eye is the origin, the target is straight ahead on -Z, up stays up */
        tmVec3 eye = tmV3(3, 4, 5), at = tmV3(-1, 2, 0);
        tmMat4 v = tmMat4LookAt(eye, at, tmV3(0, 1, 0));
        tmVec3 e = tmMat4TransformPoint(&v, eye), c = tmMat4TransformPoint(&v, at), up;
        NEAR(e.x, 0, 1e-5);
        NEAR(e.y, 0, 1e-5);
        NEAR(e.z, 0, 1e-5);
        NEAR(c.x, 0, 1e-5);
        NEAR(c.y, 0, 1e-5);
        NEAR(c.z, -tmV3Length(tmV3Sub(at, eye)), 1e-5);
        up = tmMat4TransformDir(&v, tmV3(0, 1, 0));
        CHECK(up.y > 0.0f);
    }
}

/* depth at the near and far planes for each flag combination */
static void test_projection(void) {
    unsigned flags;
    const float fov = 1.0f, aspect = 1.5f, n = 0.1f, f = 100.0f;
    float th = tanf(fov * 0.5f);
    for (flags = 0; flags < 8; ++flags) {
        int rev = (flags & TM_PROJ_REVERSE_Z) != 0, neg = (flags & TM_PROJ_CLIP_NEG_ONE) != 0,
            inf = (flags & TM_PROJ_INFINITE_FAR) != 0;
        double lo = neg ? -1.0 : 0.0, hi = 1.0;
        double dnear = rev ? hi : lo, dfar = rev ? lo : hi;
        tmMat4 pr = tmMat4Perspective(fov, aspect, n, f, flags),
               orth = tmMat4Ortho(-3, 3, -2, 2, n, f, flags);
        tmVec4 c, e;
        c = tmMat4TransformVec4(&pr, tmV4(0, 0, -n, 1));
        NEAR(c.z / c.w, dnear, 1e-5);
        c = tmMat4TransformVec4(&pr, tmV4(0, 0, inf ? -1e6f : -f, 1));
        NEAR(c.z / c.w, dfar, inf ? 1e-3 : 1e-5);
        c = tmMat4TransformVec4(&pr, tmV4(0, 0, -1.0f, 1)); /* a point in between is between */
        CHECK(c.z / c.w > lo - 1e-6 && c.z / c.w < hi + 1e-6);
        e = tmMat4TransformVec4(&pr, tmV4(th * aspect * n, th * n, -n, 1)); /* the corner of the near plane */
        NEAR(e.x / e.w, 1.0, 1e-5);
        NEAR(e.y / e.w, 1.0, 1e-5);
        CHECK(e.w > 0);
        /* orthographic: w stays 1 and the box maps to the cube */
        c = tmMat4TransformVec4(&orth, tmV4(3, 2, -n, 1));
        NEAR(c.x, 1.0, 1e-6);
        NEAR(c.y, 1.0, 1e-6);
        NEAR(c.z, dnear, 1e-5);
        NEAR(c.w, 1.0, 1e-6);
        c = tmMat4TransformVec4(&orth, tmV4(-3, -2, -f, 1));
        NEAR(c.x, -1.0, 1e-6);
        NEAR(c.y, -1.0, 1e-6);
        NEAR(c.z, dfar, 1e-5);
    }
    { /* reversed depth keeps more precision far away: depth of two far points differs */
        tmMat4 pr = tmMat4Perspective(fov, aspect, n, f, TM_PROJ_REVERSE_Z | TM_PROJ_INFINITE_FAR);
        tmVec4 a = tmMat4TransformVec4(&pr, tmV4(0, 0, -50.0f, 1)),
               b = tmMat4TransformVec4(&pr, tmV4(0, 0, -51.0f, 1));
        CHECK(a.z / a.w > b.z / b.w);
    }
}

static void test_quat(void) {
    int i;
    tmQuat q90 = tmQuatFromAxisAngle(tmV3(0, 0, 1), TM_PI * 0.5f), id = tmQuatIdentity(),
           zero = tmQuatFromAxisAngle(tmV3(0, 0, 0), 1.0f);
    tmVec3 r = tmQuatRotate(q90, tmV3(1, 0, 0));
    NEAR(r.x, 0, 1e-6);
    NEAR(r.y, 1, 1e-6);
    NEAR(r.z, 0, 1e-6); /* counter-clockwise looking down the axis */
    CHECK(zero.w == 1.0f && zero.x == 0.0f);
    CHECK(tmQuatNormalize((tmQuat){0, 0, 0, 0}).w == 1.0f);
    for (i = 0; i < 200; ++i) {
        tmQuat q = rquat(), p = rquat(), m, back;
        tmVec3 v = rvec(-4, 4), a, b, axis = tmV3Normalize(rvec(-1, 1));
        tmMat3 m3 = tmQuatToMat3(q);
        tmMat4 m4 = tmQuatToMat4(q);
        double ang = (double)frand(-3, 3), c = cos(ang), s = sin(ang);
        a = tmQuatRotate(q, v);
        b = tmMat3MulVec3(&m3, v);
        NEAR(a.x, b.x, 2e-5);
        NEAR(a.y, b.y, 2e-5);
        NEAR(a.z, b.z, 2e-5);
        b = tmMat4TransformDir(&m4, v);
        NEAR(a.x, b.x, 2e-5);
        NEAR(a.y, b.y, 2e-5);
        NEAR(a.z, b.z, 2e-5);
        NEAR(tmV3Length(a), tmV3Length(v), 1e-4);
        { /* Rodrigues in double */
            double d = (double)tmV3Dot(axis, v);
            tmVec3 cr = tmV3Cross(axis, v), rot = tmQuatRotate(tmQuatFromAxisAngle(axis, (float)ang), v);
            NEAR(rot.x, v.x * c + cr.x * s + axis.x * d * (1 - c), 3e-4);
            NEAR(rot.y, v.y * c + cr.y * s + axis.y * d * (1 - c), 3e-4);
            NEAR(rot.z, v.z * c + cr.z * s + axis.z * d * (1 - c), 3e-4);
        }
        back = tmQuatFromMat3(&m3);
        NEAR(fabsf(tmQuatDot(back, q)), 1.0, 1e-5);
        m = tmQuatMul(q, tmQuatConjugate(q));
        NEAR(m.w, 1, 1e-5);
        NEAR(m.x, 0, 1e-5);
        { /* (q * p) v == q (p v) */
            tmQuat qp = tmQuatMul(q, p);
            tmVec3 l = tmQuatRotate(qp, v), rr = tmQuatRotate(q, tmQuatRotate(p, v));
            NEAR(l.x, rr.x, 3e-5);
            NEAR(l.y, rr.y, 3e-5);
            NEAR(l.z, rr.z, 3e-5);
        }
        { /* slerp: ends, and the middle is equally far from both */
            tmQuat s0 = tmQuatSlerp(q, p, 0.0f), s1 = tmQuatSlerp(q, p, 1.0f), mid = tmQuatSlerp(q, p, 0.5f);
            NEAR(fabsf(tmQuatDot(s0, q)), 1.0, 1e-5);
            NEAR(fabsf(tmQuatDot(s1, p)), 1.0, 1e-5);
            NEAR(tmQuatDot(mid, mid), 1.0, 1e-5);
            NEAR(fabsf(tmQuatDot(mid, q)), fabsf(tmQuatDot(mid, p)), 1e-4);
            { /* the shorter arc: the middle is at least as close to q as the nearer of +-p is */
                float dq = fabsf(tmQuatDot(q, p));
                CHECK(tmQuatDot(mid, q) >= dq - 1e-4f); /* positive: not the long way round */
            }
        }
    }
    { /* a rotation through every quadrant of the matrix-to-quaternion branches */
        float angles[4] = {0.1f, 2.0f, 3.0f, 3.14f};
        int a, ax;
        for (ax = 0; ax < 3; ++ax)
            for (a = 0; a < 4; ++a) {
                tmVec3 axis = tmV3(ax == 0 ? 1.0f : 0.0f, ax == 1 ? 1.0f : 0.0f, ax == 2 ? 1.0f : 0.0f);
                tmQuat q = tmQuatFromAxisAngle(axis, angles[a]);
                tmMat3 m3 = tmQuatToMat3(q);
                tmQuat back = tmQuatFromMat3(&m3);
                NEAR(fabsf(tmQuatDot(back, q)), 1.0, 1e-5);
            }
    }
    { /* slerp of identical and opposite quaternions stays finite and unit */
        tmQuat same = tmQuatSlerp(id, id, 0.3f), neg = id, o;
        neg.w = -1.0f;
        o = tmQuatSlerp(id, neg, 0.5f);
        NEAR(tmQuatDot(same, same), 1.0, 1e-6);
        NEAR(tmQuatDot(o, o), 1.0, 1e-6);
    }
    for (i = 0; i < 200; ++i) { /* compose / decompose */
        tmVec3 t = rvec(-5, 5), s = rvec(0.3f, 3.0f), t2 = t, s2 = s;
        tmQuat q = rquat(), q2 = q;
        tmMat4 m, m2;
        int k;
        if (i % 4 == 0)
            s.x = -s.x; /* a mirror */
        m = tmMat4Compose(t, q, s);
        CHECK(tmMat4Decompose(&m, &t2, &q2, &s2));
        m2 = tmMat4Compose(t2, q2, s2);
        for (k = 0; k < 16; ++k)
            NEAR(m.m[k], m2.m[k], 2e-4);
        NEAR(t2.x, t.x, 1e-6);
    }
    {
        tmMat4 zs = tmMat4Scaling(tmV3(1, 0, 1));
        tmVec3 t = tmV3(7, 7, 7), s;
        tmQuat q = id;
        CHECK(!tmMat4Decompose(&zs, &t, &q, &s));
        CHECK(t.x == 7.0f); /* untouched */
    }
}

/* the minimum, over the six frustum conditions, of how far inside a point is in normalised device units (< 0:
 * outside) */
static double ndc_slack(const tmMat4* vp, tmVec3 p, unsigned flags) {
    tmVec4 c = tmMat4TransformVec4(vp, tmV4(p.x, p.y, p.z, 1.0f));
    double lo = (flags & TM_PROJ_CLIP_NEG_ONE) ? -1.0 : 0.0, z, m;
    if (c.w <= 0.0f)
        return -1.0;
    z = (double)c.z / (double)c.w;
    m = 1.0 - (double)c.x / c.w;
    m = fmin(m, 1.0 + (double)c.x / c.w);
    m = fmin(m, 1.0 - (double)c.y / c.w);
    m = fmin(m, 1.0 + (double)c.y / c.w);
    m = fmin(m, 1.0 - z);
    m = fmin(m, z - lo);
    return m;
}

static void test_frustum(void) {
    unsigned flags;
    int i, j;
    for (flags = 0; flags < 8; ++flags) {
        tmMat4 view = tmMat4LookAt(tmV3(2, 1, 4), tmV3(0, 0, -3), tmV3(0, 1, 0));
        tmMat4 proj = tmMat4Perspective(1.1f, 1.3f, 0.5f, 60.0f, flags), vp = tmMat4Mul(&proj, &view);
        tmFrustum fr = tmFrustumFromMatrix(&vp, flags);
        int sphereInside = 0, sphereOutside = 0, boxInside = 0, boxOutside = 0;
        for (i = 0; i < 600;
             ++i) { /* points: the planes agree with the clip-space definition away from the boundary */
            tmVec3 p = rvec(-60, 60);
            double slack = ndc_slack(&vp, p, flags);
            float dmin = FLT_MAX;
            for (j = 0; j < 6; ++j)
                dmin = fminf(dmin, tmPlaneDistance(fr.planes[j], p));
            if (slack > 0.02)
                CHECK(dmin >= -1e-3f);
            if (slack < -0.02)
                CHECK(dmin < 1e-3f);
        }
        for (i = 0; i < 1500; ++i) { /* volumes: INSIDE / OUTSIDE must be true of every point in them
                                        (conservative otherwise) */
            tmSphere s;
            tmAabb b;
            int cs, cb, k;
            s.center = rvec(-40, 40);
            s.radius = frand(0.05f, 4.0f);
            b.min = rvec(-40, 40);
            b.max = tmV3Add(b.min, rvec(0.05f, 8.0f));
            cs = tmFrustumClassifySphere(&fr, s);
            cb = tmFrustumClassifyAabb(&fr, b);
            sphereInside += cs == TM_INSIDE;
            sphereOutside += cs == TM_OUTSIDE;
            boxInside += cb == TM_INSIDE;
            boxOutside += cb == TM_OUTSIDE;
            for (k = 0; k < 24; ++k) {
                tmVec3 d = tmV3Normalize(rvec(-1, 1)),
                       ps = tmV3Add(s.center, tmV3Scale(d, s.radius * frand(0, 1)));
                tmVec3 pb = tmV3(frand(b.min.x, b.max.x), frand(b.min.y, b.max.y), frand(b.min.z, b.max.z));
                if (cs == TM_INSIDE)
                    CHECK(ndc_slack(&vp, ps, flags) > -1e-2);
                if (cs == TM_OUTSIDE)
                    CHECK(ndc_slack(&vp, ps, flags) < 1e-2);
                if (cb == TM_INSIDE)
                    CHECK(ndc_slack(&vp, pb, flags) > -1e-2);
                if (cb == TM_OUTSIDE)
                    CHECK(ndc_slack(&vp, pb, flags) < 1e-2);
            }
        }
        /* the sample must have exercised both answers, or the test above proved nothing */
        if (!(sphereInside > 10 && sphereOutside > 100 && boxInside > 10 && boxOutside > 100))
            printf("flags %u: sphere inside %d outside %d, box inside %d outside %d\n", flags, sphereInside,
                   sphereOutside, boxInside, boxOutside);
        CHECK(sphereInside > 10 && sphereOutside > 100 && boxInside > 10 && boxOutside > 100);
        if (flags & TM_PROJ_INFINITE_FAR) { /* no far plane: a point very far ahead is not culled by depth */
            /* the plane that would be the far plane has no normal and a positive offset: every point is in
             * front of it */
            tmPlane degenerate = fr.planes[(flags & TM_PROJ_REVERSE_Z) ? TM_PLANE_DEPTH0 : TM_PLANE_DEPTH1];
            CHECK(degenerate.normal.x == 0.0f && degenerate.normal.y == 0.0f && degenerate.normal.z == 0.0f &&
                  degenerate.d > 0.0f);
        }
    }
}

static int in_box_shrunk(tmAabb b, tmVec3 p, float m) {
    return p.x > b.min.x + m && p.x < b.max.x - m && p.y > b.min.y + m && p.y < b.max.y - m &&
           p.z > b.min.z + m && p.z < b.max.z - m;
}

static void test_geometry(void) {
    int i, k;
    tmAabb box = tmAabbEmpty();
    box = tmAabbExpand(box, tmV3(1, 2, 3));
    box = tmAabbExpand(box, tmV3(-1, 5, 0));
    CHECK(box.min.x == -1 && box.max.y == 5 && box.min.z == 0);
    CHECK(tmAabbContainsPoint(box, tmV3(0, 3, 1)) && !tmAabbContainsPoint(box, tmV3(0, 3, 4)));
    {
        tmAabb m = tmAabbMerge(box, tmAabbExpand(tmAabbEmpty(), tmV3(9, 9, 9)));
        CHECK(m.max.x == 9 && m.min.x == -1);
        CHECK(tmAabbCenter(box).y == 3.5f && tmAabbExtents(box).x == 1.0f);
    }
    { /* overlap: touching counts, a gap does not */
        tmAabb a = {{0, 0, 0}, {1, 1, 1}}, t = {{1, 0, 0}, {2, 1, 1}}, g = {{1.001f, 0, 0}, {2, 1, 1}};
        CHECK(tmAabbOverlap(a, t) && !tmAabbOverlap(a, g));
        CHECK(tmAabbOverlap(t, a) && !tmAabbOverlap(g, a));
    }
    for (i = 0; i < 300; ++i) { /* box overlap against the intersection box */
        tmAabb a, b;
        int expect;
        a.min = rvec(-3, 3);
        a.max = tmV3Add(a.min, rvec(0.1f, 3));
        b.min = rvec(-3, 3);
        b.max = tmV3Add(b.min, rvec(0.1f, 3));
        {
            tmVec3 lo = tmV3Max(a.min, b.min), hi = tmV3Min(a.max, b.max);
            expect = lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z;
        }
        CHECK(tmAabbOverlap(a, b) == expect);
    }
    { /* sphere / box */
        tmAabb b = {{0, 0, 0}, {1, 1, 1}};
        tmSphere near_ = {{2, 0.5f, 0.5f}, 1.01f}, far_ = {{2, 0.5f, 0.5f}, 0.99f},
                 in = {{0.5f, 0.5f, 0.5f}, 0.1f};
        CHECK(tmSphereAabbOverlap(near_, b) && !tmSphereAabbOverlap(far_, b) && tmSphereAabbOverlap(in, b));
    }
    for (i = 0; i < 200;
         ++i) { /* a transformed box contains the transformed corners, and is the tightest such box */
        tmAabb b, tb;
        tmMat4 m = rtrs();
        tmAabb ref = tmAabbEmpty();
        b.min = rvec(-3, 0);
        b.max = rvec(0.5f, 4);
        for (k = 0; k < 8; ++k) {
            tmVec3 c =
                tmV3((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z);
            ref = tmAabbExpand(ref, tmMat4TransformPoint(&m, c));
        }
        tb = tmAabbTransform(b, &m);
        NEAR(tb.min.x, ref.min.x, 1e-4);
        NEAR(tb.min.y, ref.min.y, 1e-4);
        NEAR(tb.min.z, ref.min.z, 1e-4);
        NEAR(tb.max.x, ref.max.x, 1e-4);
        NEAR(tb.max.y, ref.max.y, 1e-4);
        NEAR(tb.max.z, ref.max.z, 1e-4);
    }
    { /* planes */
        tmPlane pl = tmPlaneFromPointNormal(tmV3(0, 2, 0), tmV3(0, 5, 0));
        tmSphere above = {{0, 5, 0}, 1}, across = {{0, 2.5f, 0}, 1}, below = {{0, -1, 0}, 1};
        tmAabb ab = {{-1, 3, -1}, {1, 4, 1}}, ac = {{-1, 1, -1}, {1, 3, 1}}, be = {{-1, 0, -1}, {1, 1, 1}};
        tmPlane odd;
        odd.normal = tmV3(0, 2, 0);
        odd.d = -4.0f;
        odd = tmPlaneNormalize(odd);
        NEAR(tmPlaneDistance(pl, tmV3(7, 3, 1)), 1.0, 1e-6);
        NEAR(odd.d, -2.0, 1e-6);
        NEAR(odd.normal.y, 1.0, 1e-6);
        CHECK(tmPlaneClassifySphere(pl, above) == TM_INSIDE &&
              tmPlaneClassifySphere(pl, across) == TM_INTERSECTS &&
              tmPlaneClassifySphere(pl, below) == TM_OUTSIDE);
        CHECK(tmPlaneClassifyAabb(pl, ab) == TM_INSIDE && tmPlaneClassifyAabb(pl, ac) == TM_INTERSECTS &&
              tmPlaneClassifyAabb(pl, be) == TM_OUTSIDE);
    }
    { /* rays */
        tmAabb b = {{-1, -1, -1}, {1, 1, 1}};
        float t0, t1, t;
        tmRay in = {{0, 0, 0}, {0, 0, 1}}, hit = {{0, 0, -5}, {0, 0, 1}}, behind = {{0, 0, 5}, {0, 0, 1}},
              para = {{0, 3, -5}, {0, 0, 1}}, graze = {{1, 0, -5}, {0, 0, 1}};
        CHECK(tmRayAabb(in, b, &t0, &t1) && t0 == 0.0f && t1 == 1.0f);
        CHECK(tmRayAabb(hit, b, &t0, &t1) && t0 == 4.0f && t1 == 6.0f);
        CHECK(!tmRayAabb(behind, b, &t0, &t1));
        CHECK(!tmRayAabb(para, b, &t0, &t1));
        CHECK(tmRayAabb(graze, b, &t0, &t1)); /* on the face counts as a hit */
        {
            tmSphere s = {{0, 0, 0}, 1};
            CHECK(tmRaySphere(hit, s, &t) && t == 4.0f);
            CHECK(tmRaySphere(in, s, &t) && t == 1.0f); /* from the inside: the exit */
            CHECK(!tmRaySphere(behind, s, &t) && !tmRaySphere(para, s, &t));
            {
                tmRay on = {{0, 0, -1}, {0, 0, 1}};
                CHECK(tmRaySphere(on, s, &t) && t == 0.0f); /* starting on the surface hits there */
            }
        }
        {
            tmVec3 a = {0, 0, 0}, bb = {1, 0, 0}, c = {0, 1, 0};
            float u, v;
            tmRay down = {{0.25f, 0.25f, 2}, {0, 0, -1}}, up = {{0.25f, 0.25f, -2}, {0, 0, 1}},
                  miss = {{2, 2, 2}, {0, 0, -1}}, flat = {{0, 0, 1}, {1, 0, 0}},
                  away = {{0.25f, 0.25f, 2}, {0, 0, 1}};
            CHECK(tmRayTriangle(down, a, bb, c, &t, &u, &v) && t == 2.0f && u == 0.25f && v == 0.25f);
            CHECK(tmRayTriangle(up, a, bb, c, &t, &u, &v) && t == 2.0f); /* both faces */
            CHECK(!tmRayTriangle(miss, a, bb, c, &t, &u, &v) && !tmRayTriangle(flat, a, bb, c, &t, &u, &v) &&
                  !tmRayTriangle(away, a, bb, c, &t, &u, &v));
        }
    }
    for (i = 0; i < 300; ++i) { /* random rays against sampling */
        tmAabb b;
        tmRay r;
        tmSphere s;
        float t0, t1, t;
        int hit, sh;
        b.min = rvec(-3, 0);
        b.max = tmV3Add(b.min, rvec(0.2f, 3));
        s.center = rvec(-3, 3);
        s.radius = frand(0.2f, 2.0f);
        r.origin = rvec(-6, 6);
        r.dir = tmV3Normalize(rvec(-1, 1));
        hit = tmRayAabb(r, b, &t0, &t1);
        sh = tmRaySphere(r, s, &t);
        if (hit) {
            tmVec3 p = tmV3Add(r.origin, tmV3Scale(r.dir, t0)),
                   q = tmV3Add(r.origin, tmV3Scale(r.dir, t0 + (t1 - t0) * 0.5f));
            CHECK(t0 >= 0.0f && t1 >= t0);
            tmAabb grown;
            grown.min = tmV3Sub(b.min, tmV3(1e-3f, 1e-3f, 1e-3f));
            grown.max = tmV3Add(b.max, tmV3(1e-3f, 1e-3f, 1e-3f));
            CHECK(tmAabbContainsPoint(grown, p));
            CHECK(tmAabbContainsPoint(b, q));
        }
        if (sh) {
            tmVec3 p = tmV3Add(r.origin, tmV3Scale(r.dir, t));
            NEAR(tmV3Length(tmV3Sub(p, s.center)), s.radius, 1e-3);
        }
        for (k = 0; k < 400; ++k) {
            tmVec3 p = tmV3Add(r.origin, tmV3Scale(r.dir, (float)k * 0.05f));
            if (!hit)
                CHECK(!in_box_shrunk(b, p, 1e-3f)); /* a ray that missed has no sample strictly inside */
            if (tmV3Length(tmV3Sub(p, s.center)) < s.radius - 1e-3f)
                CHECK(sh); /* a sample inside the sphere means the ray hit it */
        }
    }
    for (i = 0; i < 200; ++i) { /* triangle hits reconstruct */
        tmVec3 a = rvec(-2, 2), b = rvec(-2, 2), c = rvec(-2, 2);
        tmRay r;
        float t, u, v;
        r.origin = rvec(-4, 4);
        r.dir = tmV3Normalize(tmV3Sub(tmV3Scale(tmV3Add(tmV3Add(a, b), c), 1.0f / 3.0f), r.origin));
        if (tmRayTriangle(r, a, b, c, &t, &u, &v)) {
            tmVec3 p = tmV3Add(r.origin, tmV3Scale(r.dir, t));
            tmVec3 q = tmV3Add(a, tmV3Add(tmV3Scale(tmV3Sub(b, a), u), tmV3Scale(tmV3Sub(c, a), v)));
            NEAR(p.x, q.x, 2e-3);
            NEAR(p.y, q.y, 2e-3);
            NEAR(p.z, q.z, 2e-3);
            CHECK(u >= 0 && v >= 0 && u + v <= 1.0f);
        }
    }
}

static void test_alloc(void) {
    static unsigned char buf[1024];
    unsigned char* p;
    tmLinear a;
    tmPool pool;
    size_t aligns[4] = {1, 8, 16, 64}, i, n;
    void* blocks[64];
    tmAllocator al;

    tmLinearInit(&a, buf + 1, 512); /* a deliberately odd start */
    for (i = 0; i < 4; ++i) {
        p = (unsigned char*)tmLinearAlloc(&a, 5, aligns[i]);
        CHECK(p != NULL && ((uintptr_t)p % aligns[i]) == 0);
        memset(p, (int)(i + 1), 5);
    }
    CHECK(tmLinearAlloc(&a, 1, 3) == NULL && tmLinearAlloc(&a, 1, 0) == NULL); /* not a power of two */
    CHECK(tmLinearAlloc(&a, (size_t)-1, 1) == NULL &&
          tmLinearAlloc(&a, (size_t)-1 - 3, 64) == NULL); /* no overflow into success */
    CHECK(tmLinearAlloc(&a, 513, 1) == NULL);
    {
        size_t mark = tmLinearMark(&a), used = tmLinearUsed(&a);
        CHECK(tmLinearAlloc(&a, 100, 4) != NULL && tmLinearUsed(&a) > used);
        CHECK(tmLinearRewind(&a, mark) && tmLinearUsed(&a) == used);
        CHECK(!tmLinearRewind(&a, used + 5) && tmLinearUsed(&a) == used);
    }
    tmLinearReset(&a);
    CHECK(tmLinearUsed(&a) == 0);
    CHECK(tmLinearAlloc(&a, 512 - 1, 1) != NULL); /* from the odd start, the whole capacity is usable */
    CHECK(tmLinearAlloc(&a, 512, 1) == NULL);
    tmLinearInit(&a, NULL, 100);
    CHECK(tmLinearAlloc(&a, 1, 1) == NULL);
    al = tmLinearAllocator(&a);
    tmLinearInit(&a, buf, 64);
    CHECK(al.alloc(al.user, 32, 8) != NULL);
    al.free(al.user, buf, 32); /* a no-op, not a crash */
    CHECK(al.alloc(al.user, 64, 8) == NULL);

    /* pool */
    n = tmPoolInit(&pool, buf + 1, sizeof buf - 1, 24, 16);
    CHECK(n > 0 && n <= (sizeof buf - 1) / 32);
    CHECK(n <= 64);
    for (i = 0; i < n; ++i) {
        size_t j;
        blocks[i] = tmPoolAlloc(&pool);
        CHECK(blocks[i] != NULL && ((uintptr_t)blocks[i] % 16) == 0);
        for (j = 0; j < i; ++j)
            CHECK(blocks[j] != blocks[i]);
        memset(blocks[i], 0xAB, 24);
    }
    CHECK(tmPoolAlloc(&pool) == NULL && pool.used == n);
    CHECK(!tmPoolFree(&pool, (unsigned char*)blocks[n - 1] + pool.stride)); /* one block past the end */
    CHECK(!tmPoolFree(&pool, NULL) && !tmPoolFree(&pool, buf) &&
          !tmPoolFree(&pool, (unsigned char*)blocks[0] + 1) &&
          !tmPoolFree(&pool, (unsigned char*)blocks[0] + 16));
    CHECK(pool.used == n);
    for (i = 0; i < n; ++i)
        CHECK(tmPoolFree(&pool, blocks[i]));
    CHECK(pool.used == 0 && !tmPoolFree(&pool, blocks[0])); /* nothing is allocated: refused */
    for (i = 0; i < n; ++i)
        CHECK(tmPoolAlloc(&pool) != NULL); /* all blocks came back */
    CHECK(tmPoolInit(&pool, buf, 8, 24, 16) == 0 &&
          tmPoolAlloc(&pool) == NULL); /* too small: an empty pool */
    CHECK(tmPoolInit(&pool, buf, sizeof buf, 0, 16) == 0 && tmPoolInit(&pool, buf, sizeof buf, 8, 3) == 0 &&
          tmPoolInit(&pool, NULL, 100, 8, 8) == 0);
    CHECK(tmPoolInit(&pool, buf, sizeof buf, (size_t)-1, 8) == 0);
    CHECK(tmPoolInit(&pool, buf, sizeof buf, 1, 1) >
          0); /* a tiny block is widened to hold the free-list link */
    CHECK(pool.stride >= sizeof(void*));
    al = tmPoolAllocator(&pool);
    CHECK(al.alloc(al.user, 1, 1) != NULL && al.alloc(al.user, pool.blockSize + 1, 1) == NULL &&
          al.alloc(al.user, 1, 1024) == NULL);
}

int main(void) {
    test_vec();
    test_mat();
    test_projection();
    test_quat();
    test_frustum();
    test_geometry();
    test_alloc();
    printf("tmath %d.%d.%d (ABI %d): %d checks, %d failed\n", TMATH_VERSION_MAJOR, TMATH_VERSION_MINOR,
           TMATH_VERSION_PATCH, TMATH_ABI_VERSION, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
