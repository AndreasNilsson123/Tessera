/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright 2026 Tessera contributors */
/* Bounding volumes, planes, rays, frustums and the tests between them. Included by tmath.h. */
#ifndef TM_GEOM_H
#define TM_GEOM_H

typedef struct tmAabb {
    tmVec3 min, max;
} tmAabb;
typedef struct tmSphere {
    tmVec3 center;
    float radius;
} tmSphere;
typedef struct tmPlane {
    tmVec3 normal;
    float d;
} tmPlane;
typedef struct tmRay {
    tmVec3 origin, dir;
} tmRay;
/** Six planes with normals pointing inwards, in this order. DEPTH0 is the plane of clip depth 0 (the near
 * plane, or the far plane with TM_PROJ_REVERSE_Z) and DEPTH1 the plane of depth 1. With an infinite far plane
 * the plane of depth 1 is (0, 0, 0, d > 0), which every point is in front of. */
typedef struct tmFrustum {
    tmPlane planes[6];
} tmFrustum;
enum { TM_PLANE_LEFT, TM_PLANE_RIGHT, TM_PLANE_BOTTOM, TM_PLANE_TOP, TM_PLANE_DEPTH0, TM_PLANE_DEPTH1 };

/** Result of classifying a volume against a plane or frustum. */
enum { TM_OUTSIDE = -1, TM_INTERSECTS = 0, TM_INSIDE = 1 };

/* ---- boxes ---- */
/** A box that contains nothing: expanding it by a point gives that point. */
TM_INLINE tmAabb tmAabbEmpty(void) {
    tmAabb b;
    b.min = tmV3(FLT_MAX, FLT_MAX, FLT_MAX);
    b.max = tmV3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    return b;
}
TM_INLINE tmAabb tmAabbExpand(tmAabb b, tmVec3 p) {
    b.min = tmV3Min(b.min, p);
    b.max = tmV3Max(b.max, p);
    return b;
}
TM_INLINE tmAabb tmAabbMerge(tmAabb a, tmAabb b) {
    a.min = tmV3Min(a.min, b.min);
    a.max = tmV3Max(a.max, b.max);
    return a;
}
TM_INLINE tmVec3 tmAabbCenter(tmAabb b) {
    return tmV3Scale(tmV3Add(b.min, b.max), 0.5f);
}
TM_INLINE tmVec3 tmAabbExtents(tmAabb b) {
    return tmV3Scale(tmV3Sub(b.max, b.min), 0.5f);
}
TM_INLINE int tmAabbContainsPoint(tmAabb b, tmVec3 p) {
    return p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y && p.z >= b.min.z &&
           p.z <= b.max.z;
}
/** Touching boxes overlap. */
TM_INLINE int tmAabbOverlap(tmAabb a, tmAabb b) {
    return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y &&
           a.min.z <= b.max.z && a.max.z >= b.min.z;
}
TM_INLINE int tmSphereAabbOverlap(tmSphere s, tmAabb b) {
    tmVec3 c = tmV3Max(b.min, tmV3Min(s.center, b.max)); /* the point of the box nearest the centre */
    return tmV3LengthSq(tmV3Sub(c, s.center)) <= s.radius * s.radius;
}
/** The box that contains b after the affine matrix m (exact for a box moved by that matrix; Arvo's method).
 */
TM_INLINE tmAabb tmAabbTransform(tmAabb b, const tmMat4* m) {
    float lo[3], hi[3], mn[3], mx[3];
    int i, j;
    lo[0] = b.min.x;
    lo[1] = b.min.y;
    lo[2] = b.min.z;
    hi[0] = b.max.x;
    hi[1] = b.max.y;
    hi[2] = b.max.z;
    for (i = 0; i < 3; ++i) {
        mn[i] = mx[i] = m->m[12 + i];
        for (j = 0; j < 3; ++j) {
            float e = m->m[j * 4 + i];
            mn[i] += fminf(e * lo[j], e * hi[j]);
            mx[i] += fmaxf(e * lo[j], e * hi[j]);
        }
    }
    {
        tmAabb r;
        r.min = tmV3(mn[0], mn[1], mn[2]);
        r.max = tmV3(mx[0], mx[1], mx[2]);
        return r;
    }
}

/* ---- planes ---- */
TM_INLINE tmPlane tmPlaneFromPointNormal(tmVec3 point, tmVec3 normal) {
    tmPlane p;
    p.normal = tmV3Normalize(normal);
    p.d = -tmV3Dot(p.normal, point);
    return p;
}
/** Signed distance of p from the plane (positive on the side the normal points to), if the normal has
 * length 1. */
TM_INLINE float tmPlaneDistance(tmPlane pl, tmVec3 p) {
    return tmV3Dot(pl.normal, p) + pl.d;
}
/** Scales the plane so its normal has length 1. A plane with no normal (see tmFrustum) is left as it is. */
TM_INLINE tmPlane tmPlaneNormalize(tmPlane p) {
    float l = tmV3Length(p.normal);
    if (l > 0.0f) {
        p.normal = tmV3Scale(p.normal, 1.0f / l);
        p.d /= l;
    }
    return p;
}
/** TM_INSIDE: wholly on the positive side; TM_OUTSIDE: wholly on the negative side; else TM_INTERSECTS. The
 * plane must be normalised. */
TM_INLINE int tmPlaneClassifySphere(tmPlane pl, tmSphere s) {
    float d = tmPlaneDistance(pl, s.center);
    return d > s.radius ? TM_INSIDE : (d < -s.radius ? TM_OUTSIDE : TM_INTERSECTS);
}
TM_INLINE int tmPlaneClassifyAabb(tmPlane pl, tmAabb b) {
    tmVec3 e = tmAabbExtents(b);
    float r = e.x * fabsf(pl.normal.x) + e.y * fabsf(pl.normal.y) + e.z * fabsf(pl.normal.z);
    float d = tmPlaneDistance(pl, tmAabbCenter(b));
    return d > r ? TM_INSIDE : (d < -r ? TM_OUTSIDE : TM_INTERSECTS);
}

/* ---- frustum ---- */
/** The planes of the view volume of a view-projection matrix (Gribb and Hartmann). `flags` are the TM_PROJ_*
 * flags the projection was built with; only TM_PROJ_CLIP_NEG_ONE matters here, because the planes follow from
 * the matrix whichever way depth runs. */
TM_INLINE tmFrustum tmFrustumFromMatrix(const tmMat4* vp, unsigned flags) {
    tmFrustum f;
    int i;
    /* row r of the matrix is (m[r], m[4 + r], m[8 + r], m[12 + r]) */
    float row[4][4];
    for (i = 0; i < 4; ++i) {
        row[0][i] = vp->m[i * 4];
        row[1][i] = vp->m[i * 4 + 1];
        row[2][i] = vp->m[i * 4 + 2];
        row[3][i] = vp->m[i * 4 + 3];
    }
    for (i = 0; i < 6; ++i) {
        float p[4];
        int k;
        for (k = 0; k < 4; ++k) {
            switch (i) {
            case TM_PLANE_LEFT:
                p[k] = row[3][k] + row[0][k];
                break;
            case TM_PLANE_RIGHT:
                p[k] = row[3][k] - row[0][k];
                break;
            case TM_PLANE_BOTTOM:
                p[k] = row[3][k] + row[1][k];
                break;
            case TM_PLANE_TOP:
                p[k] = row[3][k] - row[1][k];
                break;
            case TM_PLANE_DEPTH0:
                p[k] = (flags & TM_PROJ_CLIP_NEG_ONE) ? row[3][k] + row[2][k] : row[2][k];
                break;
            default:
                p[k] = row[3][k] - row[2][k];
                break;
            }
        }
        f.planes[i].normal = tmV3(p[0], p[1], p[2]);
        f.planes[i].d = p[3];
        f.planes[i] = tmPlaneNormalize(f.planes[i]);
    }
    return f;
}
/** TM_OUTSIDE if the sphere is wholly outside one plane; TM_INSIDE if wholly inside all; else TM_INTERSECTS.
 * Conservative: near a corner it may say TM_INTERSECTS for a sphere that is just outside, never TM_OUTSIDE
 * for one that is partly inside. */
TM_INLINE int tmFrustumClassifySphere(const tmFrustum* f, tmSphere s) {
    int i, result = TM_INSIDE;
    for (i = 0; i < 6; ++i) {
        int c = tmPlaneClassifySphere(f->planes[i], s);
        if (c == TM_OUTSIDE)
            return TM_OUTSIDE;
        if (c == TM_INTERSECTS)
            result = TM_INTERSECTS;
    }
    return result;
}
TM_INLINE int tmFrustumClassifyAabb(const tmFrustum* f, tmAabb b) {
    int i, result = TM_INSIDE;
    for (i = 0; i < 6; ++i) {
        int c = tmPlaneClassifyAabb(f->planes[i], b);
        if (c == TM_OUTSIDE)
            return TM_OUTSIDE;
        if (c == TM_INTERSECTS)
            result = TM_INTERSECTS;
    }
    return result;
}

/* ---- rays ---- (the direction need not be a unit vector; t is in units of it) */
#ifdef _MSC_VER
#pragma warning(push)
/* C4723 (potential divide by 0): every division below is guarded; MSVC's optimiser still reports it when a
 * caller passes constant arguments that make a guard fire. */
#pragma warning(disable : 4723)
#endif
/** Nearest hit with t >= 0 against a sphere. Returns 1 and *t, or 0. A ray that starts inside hits where it
 * leaves. */
TM_INLINE int tmRaySphere(tmRay r, tmSphere s, float* t) {
    tmVec3 oc = tmV3Sub(r.origin, s.center);
    float a = tmV3Dot(r.dir, r.dir), b = tmV3Dot(oc, r.dir), c = tmV3Dot(oc, oc) - s.radius * s.radius, disc,
          sq, t0, t1;
    if (!(a > 0.0f))
        return 0;
    disc = b * b - a * c;
    if (disc < 0.0f)
        return 0;
    sq = sqrtf(disc);
    t0 = (-b - sq) / a;
    t1 = (-b + sq) / a;
    if (t0 >= 0.0f) {
        *t = t0;
        return 1;
    }
    if (t1 >= 0.0f) {
        *t = t1;
        return 1;
    }
    return 0;
}
/** Slab test. Returns 1 when the ray meets the box at some t >= 0, with the entry (clamped to 0 when the
 * origin is inside) and exit. */
TM_INLINE int tmRayAabb(tmRay r, tmAabb b, float* tEnter, float* tExit) {
    float o[3], d[3], lo[3], hi[3], t0 = 0.0f, t1 = FLT_MAX;
    int i;
    o[0] = r.origin.x;
    o[1] = r.origin.y;
    o[2] = r.origin.z;
    d[0] = r.dir.x;
    d[1] = r.dir.y;
    d[2] = r.dir.z;
    lo[0] = b.min.x;
    lo[1] = b.min.y;
    lo[2] = b.min.z;
    hi[0] = b.max.x;
    hi[1] = b.max.y;
    hi[2] = b.max.z;
    for (i = 0; i < 3; ++i) {
        if (d[i] == 0.0f) {
            if (o[i] < lo[i] || o[i] > hi[i])
                return 0;
        } else {
            float a = (lo[i] - o[i]) / d[i], c = (hi[i] - o[i]) / d[i], tn = fminf(a, c), tf = fmaxf(a, c);
            if (tn > t0)
                t0 = tn;
            if (tf < t1)
                t1 = tf;
            if (t0 > t1)
                return 0;
        }
    }
    *tEnter = t0;
    *tExit = t1;
    return 1;
}
/** Moller-Trumbore, both faces. Returns 1 with t >= 0 and barycentric u, v (the hit is a + u(b - a) + v(c -
 * a)), or 0. */
TM_INLINE int tmRayTriangle(tmRay r, tmVec3 a, tmVec3 b, tmVec3 c, float* t, float* u, float* v) {
    tmVec3 e1 = tmV3Sub(b, a), e2 = tmV3Sub(c, a), p = tmV3Cross(r.dir, e2), q, s;
    float det = tmV3Dot(e1, p), inv, uu, vv, tt;
    if (fabsf(det) < 1e-12f)
        return 0; /* parallel to the triangle's plane, or degenerate */
    inv = 1.0f / det;
    s = tmV3Sub(r.origin, a);
    uu = tmV3Dot(s, p) * inv;
    if (uu < 0.0f || uu > 1.0f)
        return 0;
    q = tmV3Cross(s, e1);
    vv = tmV3Dot(r.dir, q) * inv;
    if (vv < 0.0f || uu + vv > 1.0f)
        return 0;
    tt = tmV3Dot(e2, q) * inv;
    if (tt < 0.0f)
        return 0;
    *t = tt;
    *u = uu;
    *v = vv;
    return 1;
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#endif /* TM_GEOM_H */
