#include "sdf_cpu.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ============================================================================
 *  Exact CPU Mirror of FRAG_SCENE_3D (src/shaders.h) + Tag Filtering + Color
 * ============================================================================ */

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float mixf(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline float signf_nz(float x) {
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

static inline float glsl_modf(float x, float y) {
    return x - y * floorf(x / y);
}

static inline float len2f(float x, float y) {
    return sqrtf(x * x + y * y);
}

static inline float len3f(float x, float y, float z) {
    return sqrtf(x * x + y * y + z * z);
}

static float sd_box3(float px, float py, float pz, float bx, float by, float bz) {
    float qx = fabsf(px) - bx;
    float qy = fabsf(py) - by;
    float qz = fabsf(pz) - bz;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float oz = qz > 0.0f ? qz : 0.0f;
    float m = fmaxf(qx, fmaxf(qy, qz));
    return len3f(ox, oy, oz) + (m < 0.0f ? m : 0.0f);
}

static float sd_cylinder_y(float px, float py, float pz, float r, float hh) {
    float dx = len2f(px, pz) - r;
    float dy = fabsf(py) - hh;
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float m = fmaxf(dx, dy);
    return (m < 0.0f ? m : 0.0f) + len2f(ox, oy);
}

static float sd_capped_cone_y(float px, float py, float pz, float r1, float r2, float h) {
    float hh = h * 0.5f;
    float qx = len2f(px, pz);
    float qy = py;
    float k1x = r2, k1y = hh;
    float k2x = r2 - r1, k2y = 2.0f * hh;
    float rsel = (qy < 0.0f) ? r1 : r2;
    float cax = qx - (qx < rsel ? qx : rsel);
    float cay = fabsf(qy) - hh;
    float k2d = k2x * k2x + k2y * k2y;
    float t = clampf(((k1x - qx) * k2x + (k1y - qy) * k2y) / (k2d > 1e-6f ? k2d : 1e-6f), 0.0f, 1.0f);
    float cbx = qx - k1x + k2x * t;
    float cby = qy - k1y + k2y * t;
    float s = (cbx < 0.0f && cay < 0.0f) ? -1.0f : 1.0f;
    float da = cax * cax + cay * cay;
    float db = cbx * cbx + cby * cby;
    return s * sqrtf(da < db ? da : db);
}

static float sd_torus_y(float px, float py, float pz, float major_r, float minor_r) {
    float qx = len2f(px, pz) - major_r;
    return len2f(qx, py) - minor_r;
}

static float sd_pipe_y(float px, float py, float pz, float r_out, float r_in, float hh) {
    float r_mid = 0.5f * (r_out + r_in);
    float r_half = fmaxf(0.5f * (r_out - r_in), 0.001f);
    float dx = fabsf(len2f(px, pz) - r_mid) - r_half;
    float dy = fabsf(py) - hh;
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float m = fmaxf(dx, dy);
    return (m < 0.0f ? m : 0.0f) + len2f(ox, oy);
}

static float sd_triangle_2d(float px, float py,
                            float x0, float y0, float x1, float y1, float x2, float y2) {
    float e0x = x1 - x0, e0y = y1 - y0;
    float e1x = x2 - x1, e1y = y2 - y1;
    float e2x = x0 - x2, e2y = y0 - y2;
    float v0x = px - x0, v0y = py - y0;
    float v1x = px - x1, v1y = py - y1;
    float v2x = px - x2, v2y = py - y2;

    float d0 = e0x * e0x + e0y * e0y;
    float t0 = clampf((v0x * e0x + v0y * e0y) / (d0 > 1e-6f ? d0 : 1e-6f), 0.0f, 1.0f);
    float pq0x = v0x - e0x * t0, pq0y = v0y - e0y * t0;

    float d1 = e1x * e1x + e1y * e1y;
    float t1 = clampf((v1x * e1x + v1y * e1y) / (d1 > 1e-6f ? d1 : 1e-6f), 0.0f, 1.0f);
    float pq1x = v1x - e1x * t1, pq1y = v1y - e1y * t1;

    float d2 = e2x * e2x + e2y * e2y;
    float t2 = clampf((v2x * e2x + v2y * e2y) / (d2 > 1e-6f ? d2 : 1e-6f), 0.0f, 1.0f);
    float pq2x = v2x - e2x * t2, pq2y = v2y - e2y * t2;

    float s = signf_nz(e0x * e2y - e0y * e2x);
    float a0 = pq0x * pq0x + pq0y * pq0y;
    float b0 = s * (v0x * e0y - v0y * e0x);
    float a1 = pq1x * pq1x + pq1y * pq1y;
    float b1 = s * (v1x * e1y - v1y * e1x);
    float a2 = pq2x * pq2x + pq2y * pq2y;
    float b2 = s * (v2x * e2y - v2y * e2x);

    float min_a = fminf(a0, fminf(a1, a2));
    float min_b = fminf(b0, fminf(b1, b2));
    return -sqrtf(min_a) * signf_nz(min_b);
}

static float sd_wedge(float px, float py, float pz, float hx, float hy, float hz) {
    float d2 = sd_triangle_2d(pz, py, -hz, -hy, hz, -hy, hz, hy);
    float wx = d2;
    float wy = fabsf(px) - hx;
    float ox = wx > 0.0f ? wx : 0.0f;
    float oy = wy > 0.0f ? wy : 0.0f;
    float m = fmaxf(wx, wy);
    return (m < 0.0f ? m : 0.0f) + len2f(ox, oy);
}

static float sd_prism_y(float px, float py, float pz, float r, float hh, float sides) {
    float n = sides > 3.0f ? sides : 3.0f;
    float an = (float)M_PI / n;
    float he = r * cosf(an);
    float edge_h = r * sinf(an);
    float rlen = len2f(px, pz);
    float bn = (rlen > 1e-6f) ? (glsl_modf(atan2f(pz, px) + an, 2.0f * an) - an) : 0.0f;
    float qx = rlen * cosf(bn) - he;
    float qy = rlen * fabsf(sinf(bn));
    float d2 = (qx < 0.0f) ? qx : len2f(qx, fmaxf(qy - edge_h, 0.0f));
    float wx = d2;
    float wy = fabsf(py) - hh;
    float ox = wx > 0.0f ? wx : 0.0f;
    float oy = wy > 0.0f ? wy : 0.0f;
    float m = fmaxf(wx, wy);
    return (m < 0.0f ? m : 0.0f) + len2f(ox, oy);
}

static float sd_round_cone_z(float px, float py, float pz, float len, float r1, float r2) {
    if (fabsf(r1 - r2) >= len) {
        return fminf(len3f(px, py, pz) - r1, len3f(px, py, pz - len) - r2);
    }
    float b = (r1 - r2) / fmaxf(len, 1e-5f);
    float a = sqrtf(fmaxf(1.0f - b * b, 0.0f));
    float z = pz;
    float x = len2f(px, py);
    float k = x * (-b) + z * a;
    if (k < 0.0f) return len2f(x, z) - r1;
    if (k > a * len) return len2f(x, z - len) - r2;
    return (x * a + z * b) - r1;
}

static float sd_polygon_2d(const SceneIR *s, float px, float py, int start, int count) {
    if (count < 3 || start < 0 || start + count > SCENE_MAX_POLY_PTS) return 1e5f;
    if (count > LOGO_MAX_PROFILE_PTS) count = LOGO_MAX_PROFILE_PTS;

    float v0x = s->poly_pts[start * 2 + 0];
    float v0y = s->poly_pts[start * 2 + 1];
    float d = (px - v0x) * (px - v0x) + (py - v0y) * (py - v0y);
    float sign = 1.0f;
    float prev_x = s->poly_pts[(start + count - 1) * 2 + 0];
    float prev_y = s->poly_pts[(start + count - 1) * 2 + 1];

    for (int i = 0; i < count; i++) {
        float curr_x = s->poly_pts[(start + i) * 2 + 0];
        float curr_y = s->poly_pts[(start + i) * 2 + 1];
        float ex = prev_x - curr_x;
        float ey = prev_y - curr_y;
        float wx = px - curr_x;
        float wy = py - curr_y;
        float ee = ex * ex + ey * ey;
        float t = clampf((wx * ex + wy * ey) / (ee > 1e-6f ? ee : 1e-6f), 0.0f, 1.0f);
        float bx = wx - ex * t;
        float by = wy - ey * t;
        float dd = bx * bx + by * by;
        if (dd < d) d = dd;

        bool c0 = (py >= curr_y);
        bool c1 = (py < prev_y);
        bool c2 = (ex * wy > ey * wx);
        if ((c0 && c1 && c2) || (!c0 && !c1 && !c2)) {
            sign = -sign;
        }
        prev_x = curr_x;
        prev_y = curr_y;
    }
    return sign * sqrtf(d);
}

static float sd_loft_poly_2d(const SceneIR *s, float px, float py,
                             int start_a, int start_b, int count, float u) {
    if (count < 3 || start_a < 0 || start_b < 0 ||
        start_a + count > SCENE_MAX_POLY_PTS || start_b + count > SCENE_MAX_POLY_PTS) {
        return 1e5f;
    }
    if (count > 24) count = 24;

    float v0x = mixf(s->poly_pts[start_a * 2 + 0], s->poly_pts[start_b * 2 + 0], u);
    float v0y = mixf(s->poly_pts[start_a * 2 + 1], s->poly_pts[start_b * 2 + 1], u);
    float d = (px - v0x) * (px - v0x) + (py - v0y) * (py - v0y);
    float sign = 1.0f;
    int last = count - 1;
    float prev_x = mixf(s->poly_pts[(start_a + last) * 2 + 0], s->poly_pts[(start_b + last) * 2 + 0], u);
    float prev_y = mixf(s->poly_pts[(start_a + last) * 2 + 1], s->poly_pts[(start_b + last) * 2 + 1], u);

    for (int i = 0; i < count; i++) {
        float curr_x = mixf(s->poly_pts[(start_a + i) * 2 + 0], s->poly_pts[(start_b + i) * 2 + 0], u);
        float curr_y = mixf(s->poly_pts[(start_a + i) * 2 + 1], s->poly_pts[(start_b + i) * 2 + 1], u);
        float ex = prev_x - curr_x;
        float ey = prev_y - curr_y;
        float wx = px - curr_x;
        float wy = py - curr_y;
        float ee = ex * ex + ey * ey;
        float t = clampf((wx * ex + wy * ey) / (ee > 1e-6f ? ee : 1e-6f), 0.0f, 1.0f);
        float bx = wx - ex * t;
        float by = wy - ey * t;
        float dd = bx * bx + by * by;
        if (dd < d) d = dd;

        bool c0 = (py >= curr_y);
        bool c1 = (py < prev_y);
        bool c2 = (ex * wy > ey * wx);
        if ((c0 && c1 && c2) || (!c0 && !c1 && !c2)) {
            sign = -sign;
        }
        prev_x = curr_x;
        prev_y = curr_y;
    }
    return sign * sqrtf(d);
}

static inline float repeat_axis(float p, float spacing, float count) {
    if (spacing <= 0.001f) return p;
    if (count < 0.5f) {
        return p - spacing * floorf(p / spacing + 0.5f);
    }
    float half = 0.5f * (count - 1.0f);
    float k = clampf(floorf(p / spacing + half + 0.5f), 0.0f, count - 1.0f);
    return p - (k - half) * spacing;
}

typedef struct {
    float d;
    float r, g, b;
    int tag;
    int actor_id;
} CpuHit;

static CpuHit make_empty_hit(void) {
    CpuHit h = {1e5f, 1.0f, 1.0f, 1.0f, 0, 0};
    return h;
}

static CpuHit combine_hit(CpuHit a, CpuHit b, int op, float k) {
    if (op == OP3D_CARVE) {
        if (a.d >= 1e4f) return a;
        if (-b.d > a.d) a.d = -b.d;
        return a;
    } else if (op == OP3D_INTERSECT) {
        if (a.d >= 1e4f) return b;
        return (b.d > a.d) ? b : a;
    } else if (op == OP3D_SMOOTH_CARVE) {
        if (a.d >= 1e4f) return a;
        float kk = k > 1e-4f ? k : 1e-4f;
        float h = clampf(0.5f - 0.5f * (a.d + b.d) / kk, 0.0f, 1.0f);
        a.d = mixf(a.d, -b.d, h) + k * h * (1.0f - h);
        return a;
    } else if (op == OP3D_SMOOTH_INTERSECT) {
        if (a.d >= 1e4f) return b;
        float kk = k > 1e-4f ? k : 1e-4f;
        float h = clampf(0.5f - 0.5f * (b.d - a.d) / kk, 0.0f, 1.0f);
        float sd = mixf(b.d, a.d, h) + k * h * (1.0f - h);
        a.r = mixf(b.r, a.r, h);
        a.g = mixf(b.g, a.g, h);
        a.b = mixf(b.b, a.b, h);
        if (h < 0.5f) { a.tag = b.tag; a.actor_id = b.actor_id; }
        a.d = sd;
        return a;
    } else if (op == OP3D_PAINT) {
        if (a.d >= 1e4f) return a;
        float w = (k > 0.001f) ? (1.0f - smoothstepf(-k, k, b.d)) : ((b.d <= 0.0f) ? 1.0f : 0.0f);
        a.r = mixf(a.r, b.r, w);
        a.g = mixf(a.g, b.g, w);
        a.b = mixf(a.b, b.b, w);
        return a;
    } else if (op == OP3D_SMOOTH_UNION && k > 0.001f && a.d < 1e4f) {
        float kk = k > 1e-4f ? k : 1e-4f;
        float h = clampf(0.5f + 0.5f * (b.d - a.d) / kk, 0.0f, 1.0f);
        float sd = mixf(b.d, a.d, h) - k * h * (1.0f - h);
        a.r = mixf(b.r, a.r, h);
        a.g = mixf(b.g, a.g, h);
        a.b = mixf(b.b, a.b, h);
        if (h < 0.5f) { a.tag = b.tag; a.actor_id = b.actor_id; }
        a.d = sd;
        return a;
    } else {
        return (b.d < a.d) ? b : a;
    }
}

static CpuHit sdf_eval_scene_ex(const SceneIR *s, float px, float py, float pz,
                                int mask, bool want_color, const float *opt_origin_r) {
    CpuHit res = make_empty_hit();
    if (!s || s->prim3d_count <= 0) return res;

    CpuHit stk[8];
    int sp = 0;

    for (int i = 0; i < s->prim3d_count; i++) {
        const Prim3D *pr = &s->prims3d[i];
        int op = pr->op_type;

        if (op == OP3D_GROUP_PUSH) {
            if (res.d < 1e4f && (pr->type == OP3D_UNION || pr->type == OP3D_SMOOTH_UNION) &&
                pr->p0 > 0.0f &&
                len3f(px - pr->px, py - pr->py, pz - pr->pz) - pr->p0 > res.d + pr->smooth_k) {
                i = (int)(pr->p1 + 0.5f);
                continue;
            }
            if (sp < 8) {
                stk[sp++] = res;
                res = make_empty_hit();
            }
            continue;
        }
        if (op == OP3D_GROUP_POP) {
            if (sp > 0) {
                CpuHit parent = stk[--sp];
                if (res.d < 1e4f) res = combine_hit(parent, res, pr->type, pr->smooth_k);
                else res = parent;
            }
            continue;
        }
        if (op == OP3D_SHELL) {
            if (res.d < 1e4f) {
                float half_t = fmaxf(pr->p0 * 0.5f, 0.001f);
                res.d = fabsf(res.d + half_t) - half_t;
            }
            continue;
        }
        if (op == OP3D_PAINT && !want_color) {
            continue;
        }
        if (mask != 0 && (pr->tag & mask) == 0) {
            continue;
        }

        if (opt_origin_r && opt_origin_r[i] > 0.0f) {
            float dB = len3f(px - pr->px, py - pr->py, pz - pr->pz) - opt_origin_r[i] - pr->smooth_k;
            if (op == OP3D_UNION || op == OP3D_SMOOTH_UNION) {
                if (res.d < 1e4f && dB > res.d) continue;
            } else if ((op == OP3D_CARVE || op == OP3D_SMOOTH_CARVE) && res.d >= 0.0f) {
                if (dB > 0.0f) continue;
            } else if (op == OP3D_PAINT) {
                if (dB > 0.0f) continue;
            }
        }

        /* Right = cross(up, fwd) */
        float rx = pr->uy * pr->fz - pr->uz * pr->fy;
        float ry = pr->uz * pr->fx - pr->ux * pr->fz;
        float rz = pr->ux * pr->fy - pr->uy * pr->fx;

        float qx = px - pr->px;
        float qy = py - pr->py;
        float qz = pz - pr->pz;

        float lpx = qx * rx + qy * ry + qz * rz;
        float lpy = qx * pr->ux + qy * pr->uy + qz * pr->uz;
        float lpz = qx * pr->fx + qy * pr->fy + qz * pr->fz;

        /* General domain(...) coordinate-space operator (exact GPU mirror + mirror handedness bit 8) */
        int mf = (int)(pr->dom_flags + 0.5f);
        if (mf & 8) lpx = -lpx;
        if (mf & 1) lpx = fabsf(lpx);
        if (mf & 2) lpy = fabsf(lpy);
        if (mf & 4) lpz = fabsf(lpz);

        if (pr->rep_radial >= 2.0f) {
            float an = (float)(2.0 * M_PI) / pr->rep_radial;
            float rlen = len2f(lpx, lpz);
            float ang = (rlen > 1e-6f) ? atan2f(lpz, lpx) : 0.0f;
            float bn = glsl_modf(ang + 0.5f * an, an) - 0.5f * an;
            lpx = rlen * cosf(bn) - pr->radial_r;
            lpz = rlen * sinf(bn);
        }

        lpx = repeat_axis(lpx, pr->rep_x, pr->rep_cx);
        lpy = repeat_axis(lpy, pr->rep_y, pr->rep_cy);
        lpz = repeat_axis(lpz, pr->rep_z, pr->rep_cz);

        bool deformed = false;
        if (fabsf(pr->twist_k) > 0.001f) {
            float ct = cosf(pr->twist_k * lpy), st = sinf(pr->twist_k * lpy);
            float nx = ct * lpx + st * lpz;
            float nz = -st * lpx + ct * lpz;
            lpx = nx; lpz = nz;
            deformed = true;
        }
        if (fabsf(pr->bend_k) > 0.001f) {
            float cb = cosf(pr->bend_k * lpx), sb = sinf(pr->bend_k * lpx);
            float nx = cb * lpx + sb * lpy;
            float ny = -sb * lpx + cb * lpy;
            lpx = nx; lpy = ny;
            deformed = true;
        }

        float sx = (pr->scale_x > 0.001f) ? pr->scale_x : 1.0f;
        float sy = (pr->scale_y > 0.001f) ? pr->scale_y : 1.0f;
        float sz = (pr->scale_z > 0.001f) ? pr->scale_z : 1.0f;
        float min_s = fminf(sx, fminf(sy, sz));
        lpx /= sx; lpy /= sy; lpz /= sz;

        float d = 1e5f;
        switch (pr->type) {
            case PRIM3D_SPHERE:
                d = len3f(lpx, lpy, lpz) - pr->p0;
                break;
            case PRIM3D_CAPSULE: {
                float h = clampf(lpz, 0.0f, pr->p0);
                d = len3f(lpx, lpy, lpz - h) - pr->p1;
                break;
            }
            case PRIM3D_BOX:
                d = sd_box3(lpx, lpy, lpz, pr->p0, pr->p1, pr->p2) - pr->round_r;
                break;
            case PRIM3D_CYLINDER:
                d = sd_cylinder_y(lpx, lpy, lpz, pr->p0, pr->p1) - pr->round_r;
                break;
            case PRIM3D_CONE:
                d = sd_capped_cone_y(lpx, lpy, lpz, pr->p0, pr->p2, pr->p1) - pr->round_r;
                break;
            case PRIM3D_TORUS:
                d = sd_torus_y(lpx, lpy, lpz, pr->p0, pr->p1);
                break;
            case PRIM3D_PIPE:
                d = sd_pipe_y(lpx, lpy, lpz, pr->p0, pr->p1, pr->p2) - pr->round_r;
                break;
            case PRIM3D_WEDGE:
                d = sd_wedge(lpx, lpy, lpz, pr->p0, pr->p1, pr->p2) - pr->round_r;
                break;
            case PRIM3D_PRISM:
                d = sd_prism_y(lpx, lpy, lpz, pr->p0, pr->p1, pr->p2) - pr->round_r;
                break;
            case PRIM3D_ROUND_CONE:
                d = sd_round_cone_z(lpx, lpy, lpz, pr->p0, pr->p1, pr->p2);
                break;
            case PRIM3D_EXTRUDE: {
                int pstart = (int)(pr->p1 + 0.5f);
                int pcount = (int)(pr->p2 + 0.5f);
                float d2 = sd_polygon_2d(s, lpx, lpz, pstart, pcount);
                float wx = d2;
                float wy = fabsf(lpy) - pr->p0;
                float ox = wx > 0.0f ? wx : 0.0f;
                float oy = wy > 0.0f ? wy : 0.0f;
                float m = fmaxf(wx, wy);
                d = (m < 0.0f ? m : 0.0f) + len2f(ox, oy) - pr->round_r;
                break;
            }
            case PRIM3D_REVOLVE: {
                int pstart = (int)(pr->p1 + 0.5f);
                int pcount = (int)(pr->p2 + 0.5f);
                float rq_x = len2f(lpx, lpz) - pr->p0;
                d = sd_polygon_2d(s, rq_x, lpy, pstart, pcount) - pr->round_r;
                break;
            }
            case PRIM3D_PLANE:
                d = (lpx * pr->p0 + lpy * pr->p1 + lpz * pr->p2) - pr->extra;
                break;
            case PRIM3D_LOFT_SEG: {
                float len = fmaxf(pr->p0, 1e-4f);
                float u = clampf(lpz / len, 0.0f, 1.0f);
                int start_a = (int)(pr->p1 + 0.5f);
                int start_b = (int)(pr->p2 + 0.5f);
                int cnt     = (int)(pr->p3 + 0.5f);
                float d2 = sd_loft_poly_2d(s, lpx, lpy, start_a, start_b, cnt, u);
                float dz = fabsf(lpz - len * 0.5f) - len * 0.5f;
                float ox = d2 > 0.0f ? d2 : 0.0f;
                float oy = dz > 0.0f ? dz : 0.0f;
                float m = fmaxf(d2, dz);
                d = ((m < 0.0f ? m : 0.0f) + len2f(ox, oy) - pr->round_r) * 0.75f;
                break;
            }
            case PRIM3D_CUSTOM_SDF:
                if (s->eval_custom_sdf) {
                    d = s->eval_custom_sdf(s->custom_sdf_ud, lpx, lpy, lpz,
                                           pr->p0, pr->p1, pr->p2, pr->p3,
                                           (int)(pr->custom_id + 0.5f)) - pr->round_r;
                } else {
                    d = len3f(lpx, lpy, lpz) - fmaxf(pr->p0, 0.5f) - pr->round_r;
                }
                break;
            default:
                break;
        }
        d *= min_s;
        if (deformed) d *= 0.65f;

        CpuHit prim = {d, pr->r, pr->g, pr->b, pr->tag, pr->actor_id};
        res = combine_hit(res, prim, op, pr->smooth_k);
    }

    while (sp > 0) {
        CpuHit parent = stk[--sp];
        if (res.d < 1e4f) res = combine_hit(parent, res, OP3D_UNION, 0.0f);
        else res = parent;
    }
    return res;
}

static CpuHit sdf_eval_scene(const SceneIR *s, float px, float py, float pz, int mask, bool want_color) {
    return sdf_eval_scene_ex(s, px, py, pz, mask, want_color, NULL);
}

float sdf_scene_dist_masked(const SceneIR *s, float x, float y, float z, int mask) {
    return sdf_eval_scene(s, x, y, z, mask, false).d;
}

float sdf_scene_dist(const SceneIR *s, float x, float y, float z) {
    return sdf_eval_scene(s, x, y, z, -1, false).d;
}

void sdf_scene_normal_masked(const SceneIR *s, float x, float y, float z, int mask,
                             float *nx, float *ny, float *nz) {
    const float e = 0.0025f;
    float d0 = sdf_scene_dist_masked(s, x + e, y - e, z - e, mask);
    float d1 = sdf_scene_dist_masked(s, x - e, y - e, z + e, mask);
    float d2 = sdf_scene_dist_masked(s, x - e, y + e, z - e, mask);
    float d3 = sdf_scene_dist_masked(s, x + e, y + e, z + e, mask);
    float gx = d0 - d1 - d2 + d3;
    float gy = -d0 - d1 + d2 + d3;
    float gz = -d0 + d1 - d2 + d3;
    float len = len3f(gx, gy, gz);
    if (len > 1e-6f) {
        *nx = gx / len;
        *ny = gy / len;
        *nz = gz / len;
    } else {
        *nx = 0.0f; *ny = 1.0f; *nz = 0.0f;
    }
}

void sdf_scene_normal(const SceneIR *s, float x, float y, float z,
                      float *nx, float *ny, float *nz) {
    sdf_scene_normal_masked(s, x, y, z, -1, nx, ny, nz);
}

SdfQueryResult sdf_scene_query(const SceneIR *s, float x, float y, float z, int mask) {
    CpuHit h = sdf_eval_scene(s, x, y, z, mask, true);
    SdfQueryResult q;
    q.dist = h.d;
    q.r = h.r; q.g = h.g; q.b = h.b;
    q.tag = h.tag;
    q.actor_id = h.actor_id;
    sdf_scene_normal_masked(s, x, y, z, mask, &q.nx, &q.ny, &q.nz);
    return q;
}

bool sdf_scene_raycast_masked(const SceneIR *s,
                              float ox, float oy, float oz,
                              float dx, float dy, float dz,
                              float max_dist, int mask,
                              float *out_t,
                              float out_hit[3],
                              float out_nor[3],
                              int *out_tag,
                              int *out_actor) {
    float dlen = len3f(dx, dy, dz);
    if (dlen < 1e-6f || !s || s->prim3d_count <= 0) return false;
    dx /= dlen; dy /= dlen; dz /= dlen;
    if (max_dist <= 0.0f) max_dist = 45.0f;

    float origin_r[SCENE_MAX_3D_PRIMS];
    int n = s->prim3d_count < SCENE_MAX_3D_PRIMS ? s->prim3d_count : SCENE_MAX_3D_PRIMS;
    for (int i = 0; i < n; i++) {
        float orad = 0.0f;
        origin_r[i] = sdf_prim3d_aabb(s, &s->prims3d[i], NULL, NULL, &orad) ? orad : 0.0f;
    }

    float t = 0.0f;
    for (int i = 0; i < 128; i++) {
        float px = ox + dx * t;
        float py = oy + dy * t;
        float pz = oz + dz * t;
        CpuHit h = sdf_eval_scene_ex(s, px, py, pz, mask, false, origin_r);
        if (h.d < 0.002f) {
            if (out_t) *out_t = t;
            if (out_hit) { out_hit[0] = px; out_hit[1] = py; out_hit[2] = pz; }
            if (out_nor) sdf_scene_normal_masked(s, px, py, pz, mask, &out_nor[0], &out_nor[1], &out_nor[2]);
            if (out_tag) *out_tag = h.tag;
            if (out_actor) *out_actor = h.actor_id;
            return true;
        }
        t += h.d;
        if (t > max_dist) break;
    }
    return false;
}

bool sdf_scene_raycast(const SceneIR *s,
                       float ox, float oy, float oz,
                       float dx, float dy, float dz,
                       float max_dist,
                       float *out_t,
                       float out_hit[3],
                       float out_nor[3]) {
    return sdf_scene_raycast_masked(s, ox, oy, oz, dx, dy, dz, max_dist, -1,
                                    out_t, out_hit, out_nor, NULL, NULL);
}

/* ============================================================================
 *  Conservative Scene AABB & Group Bounding Sphere
 * ============================================================================ */

static float prim3d_bound_radius(const SceneIR *s, const Prim3D *pr) {
    float rad = 1.0f;
    switch (pr->type) {
        case PRIM3D_SPHERE:
            rad = pr->p0;
            break;
        case PRIM3D_CAPSULE:
            rad = pr->p0 + pr->p1;
            break;
        case PRIM3D_BOX:
        case PRIM3D_WEDGE:
            rad = len3f(pr->p0, pr->p1, pr->p2) + pr->round_r;
            break;
        case PRIM3D_CYLINDER:
        case PRIM3D_PRISM:
            rad = len2f(pr->p0, pr->p1) + pr->round_r;
            break;
        case PRIM3D_CONE:
            rad = len2f(fmaxf(pr->p0, pr->p2), pr->p1 * 0.5f) + pr->round_r;
            break;
        case PRIM3D_TORUS:
            rad = pr->p0 + pr->p1;
            break;
        case PRIM3D_PIPE:
            rad = len2f(pr->p0, pr->p2) + pr->round_r;
            break;
        case PRIM3D_ROUND_CONE:
            rad = pr->p0 + fmaxf(pr->p1, pr->p2);
            break;
        case PRIM3D_EXTRUDE:
        case PRIM3D_REVOLVE: {
            int pstart = (int)(pr->p1 + 0.5f);
            int pcount = (int)(pr->p2 + 0.5f);
            float max_p = 0.5f;
            for (int k = 0; k < pcount && pstart + k < SCENE_MAX_POLY_PTS; k++) {
                float vx = s->poly_pts[(pstart + k) * 2 + 0];
                float vy = s->poly_pts[(pstart + k) * 2 + 1];
                float l = len2f(vx, vy);
                if (l > max_p) max_p = l;
            }
            rad = max_p + fabsf(pr->p0) + pr->round_r;
            break;
        }
        case PRIM3D_LOFT_SEG: {
            int sa = (int)(pr->p1 + 0.5f);
            int sb = (int)(pr->p2 + 0.5f);
            int cnt = (int)(pr->p3 + 0.5f);
            float max_p = 0.5f;
            for (int k = 0; k < cnt; k++) {
                if (sa + k < SCENE_MAX_POLY_PTS) {
                    float l = len2f(s->poly_pts[(sa + k) * 2 + 0], s->poly_pts[(sa + k) * 2 + 1]);
                    if (l > max_p) max_p = l;
                }
                if (sb + k < SCENE_MAX_POLY_PTS) {
                    float l = len2f(s->poly_pts[(sb + k) * 2 + 0], s->poly_pts[(sb + k) * 2 + 1]);
                    if (l > max_p) max_p = l;
                }
            }
            rad = len2f(max_p, pr->p0) + pr->round_r;
            break;
        }
        case PRIM3D_CUSTOM_SDF:
            rad = fmaxf(pr->p0, 1.0f) + pr->round_r;
            break;
        default:
            break;
    }
    float sx = (pr->scale_x > 0.001f) ? pr->scale_x : 1.0f;
    float sy = (pr->scale_y > 0.001f) ? pr->scale_y : 1.0f;
    float sz = (pr->scale_z > 0.001f) ? pr->scale_z : 1.0f;
    rad *= fmaxf(sx, fmaxf(sy, sz));
    if (fabsf(pr->twist_k) > 0.001f || fabsf(pr->bend_k) > 0.001f) {
        rad *= 1.35f;
    }
    if (pr->rep_radial >= 2.0f) {
        rad += fabsf(pr->radial_r);
    }
    float ex = (pr->rep_x > 0.001f) ? ((pr->rep_cx >= 1.0f) ? 0.5f * (pr->rep_cx - 1.0f) * pr->rep_x : 6.0f) : 0.0f;
    float ey = (pr->rep_y > 0.001f) ? ((pr->rep_cy >= 1.0f) ? 0.5f * (pr->rep_cy - 1.0f) * pr->rep_y : 6.0f) : 0.0f;
    float ez = (pr->rep_z > 0.001f) ? ((pr->rep_cz >= 1.0f) ? 0.5f * (pr->rep_cz - 1.0f) * pr->rep_z : 6.0f) : 0.0f;
    rad += len3f(ex, ey, ez);
    rad += pr->smooth_k;
    return rad;
}

bool sdf_prim3d_aabb(const SceneIR *s, const Prim3D *pr,
                     float out_min[3], float out_max[3], float *out_origin_r) {
    if (!pr || pr->op_type >= OP3D_GROUP_PUSH) return false;
    if (pr->type == PRIM3D_PLANE) return false;
    if (pr->type == PRIM3D_CUSTOM_SDF && pr->extra <= 0.001f) return false;
    if ((pr->rep_x > 0.001f && pr->rep_cx < 0.5f) ||
        (pr->rep_y > 0.001f && pr->rep_cy < 0.5f) ||
        (pr->rep_z > 0.001f && pr->rep_cz < 0.5f)) {
        return false;
    }

    float lcx = 0.0f, lcy = 0.0f, lcz = 0.0f;
    float hx = 0.5f, hy = 0.5f, hz = 0.5f;
    float rr = fmaxf(pr->round_r, 0.0f);

    switch (pr->type) {
        case PRIM3D_SPHERE:
            hx = hy = hz = fmaxf(pr->p0, 0.0f);
            break;
        case PRIM3D_CAPSULE:
            lcz = 0.5f * pr->p0;
            hx = hy = fmaxf(pr->p1, 0.0f);
            hz = 0.5f * fabsf(pr->p0) + fmaxf(pr->p1, 0.0f);
            break;
        case PRIM3D_BOX:
        case PRIM3D_WEDGE:
            hx = fabsf(pr->p0) + rr;
            hy = fabsf(pr->p1) + rr;
            hz = fabsf(pr->p2) + rr;
            break;
        case PRIM3D_CYLINDER:
        case PRIM3D_PRISM:
            hx = hz = fabsf(pr->p0) + rr;
            hy = fabsf(pr->p1) + rr;
            break;
        case PRIM3D_CONE: {
            float rm = fmaxf(fabsf(pr->p0), fabsf(pr->p2)) + rr;
            hx = hz = rm;
            hy = 0.5f * fabsf(pr->p1) + rr;
            break;
        }
        case PRIM3D_TORUS:
            hx = hz = fabsf(pr->p0) + fabsf(pr->p1);
            hy = fabsf(pr->p1);
            break;
        case PRIM3D_PIPE:
            hx = hz = fabsf(pr->p0) + rr;
            hy = fabsf(pr->p2) + rr;
            break;
        case PRIM3D_ROUND_CONE: {
            float rm = fmaxf(fabsf(pr->p1), fabsf(pr->p2));
            lcz = 0.5f * pr->p0;
            hx = hy = rm;
            hz = 0.5f * fabsf(pr->p0) + rm;
            break;
        }
        case PRIM3D_EXTRUDE: {
            int pstart = (int)(pr->p1 + 0.5f);
            int pcount = (int)(pr->p2 + 0.5f);
            float mx = 0.1f, mz = 0.1f;
            if (s) {
                for (int k = 0; k < pcount && pstart + k < SCENE_MAX_POLY_PTS; k++) {
                    float vx = fabsf(s->poly_pts[(pstart + k) * 2 + 0]);
                    float vz = fabsf(s->poly_pts[(pstart + k) * 2 + 1]);
                    if (vx > mx) mx = vx;
                    if (vz > mz) mz = vz;
                }
            }
            hx = mx + rr;
            hy = fabsf(pr->p0) + rr;
            hz = mz + rr;
            break;
        }
        case PRIM3D_REVOLVE: {
            int pstart = (int)(pr->p1 + 0.5f);
            int pcount = (int)(pr->p2 + 0.5f);
            float mr = 0.1f, my = 0.1f;
            if (s) {
                for (int k = 0; k < pcount && pstart + k < SCENE_MAX_POLY_PTS; k++) {
                    float vr = fabsf(s->poly_pts[(pstart + k) * 2 + 0] + pr->p0);
                    float vy = fabsf(s->poly_pts[(pstart + k) * 2 + 1]);
                    if (vr > mr) mr = vr;
                    if (vy > my) my = vy;
                }
            }
            hx = hz = mr + rr;
            hy = my + rr;
            break;
        }
        case PRIM3D_LOFT_SEG: {
            int sa = (int)(pr->p1 + 0.5f);
            int sb = (int)(pr->p2 + 0.5f);
            int cnt = (int)(pr->p3 + 0.5f);
            float mx = 0.1f, my = 0.1f;
            if (s) {
                for (int k = 0; k < cnt; k++) {
                    if (sa + k < SCENE_MAX_POLY_PTS) {
                        float vx = fabsf(s->poly_pts[(sa + k) * 2 + 0]);
                        float vy = fabsf(s->poly_pts[(sa + k) * 2 + 1]);
                        if (vx > mx) mx = vx;
                        if (vy > my) my = vy;
                    }
                    if (sb + k < SCENE_MAX_POLY_PTS) {
                        float vx = fabsf(s->poly_pts[(sb + k) * 2 + 0]);
                        float vy = fabsf(s->poly_pts[(sb + k) * 2 + 1]);
                        if (vx > mx) mx = vx;
                        if (vy > my) my = vy;
                    }
                }
            }
            lcz = 0.5f * pr->p0;
            hx = mx + rr;
            hy = my + rr;
            hz = 0.5f * fabsf(pr->p0) + rr;
            break;
        }
        case PRIM3D_CUSTOM_SDF:
            hx = hy = hz = pr->extra + rr;
            break;
        default:
            return false;
    }

    /* Forward domain transforms matching FRAG_SCENE_3D (inverse order of query transform) */
    float sx = (pr->scale_x > 0.001f) ? pr->scale_x : 1.0f;
    float sy = (pr->scale_y > 0.001f) ? pr->scale_y : 1.0f;
    float sz = (pr->scale_z > 0.001f) ? pr->scale_z : 1.0f;
    lcx *= sx; lcy *= sy; lcz *= sz;
    hx *= sx;  hy *= sy;  hz *= sz;

    if (fabsf(pr->bend_k) > 0.001f) {
        float rxy = len2f(fabsf(lcx) + hx, fabsf(lcy) + hy) * 1.15f;
        lcx = 0.0f; lcy = 0.0f;
        hx = rxy; hy = rxy;
    }
    if (fabsf(pr->twist_k) > 0.001f) {
        float rxz = len2f(fabsf(lcx) + hx, fabsf(lcz) + hz) * 1.15f;
        lcx = 0.0f; lcz = 0.0f;
        hx = rxz; hz = rxz;
    }
    if (pr->rep_x > 0.001f && pr->rep_cx >= 1.0f) hx += 0.5f * (pr->rep_cx - 1.0f) * pr->rep_x;
    if (pr->rep_y > 0.001f && pr->rep_cy >= 1.0f) hy += 0.5f * (pr->rep_cy - 1.0f) * pr->rep_y;
    if (pr->rep_z > 0.001f && pr->rep_cz >= 1.0f) hz += 0.5f * (pr->rep_cz - 1.0f) * pr->rep_z;

    if (pr->rep_radial >= 2.0f) {
        float rrad = len2f(fabsf(lcx) + hx + fabsf(pr->radial_r), fabsf(lcz) + hz);
        lcx = 0.0f; lcz = 0.0f;
        hx = rrad; hz = rrad;
    }

    int mf = (int)(pr->dom_flags + 0.5f);
    if (mf & 1) { hx += fabsf(lcx); lcx = 0.0f; }
    if (mf & 2) { hy += fabsf(lcy); lcy = 0.0f; }
    if (mf & 4) { hz += fabsf(lcz); lcz = 0.0f; }

    /* Local orthonormal basis: right = cross(up, fwd), matching FRAG_SCENE_3D */
    float fx = pr->fx, fy = pr->fy, fz = pr->fz;
    float ux = pr->ux, uy = pr->uy, uz = pr->uz;
    float rx = uy * fz - uz * fy;
    float ry = uz * fx - ux * fz;
    float rz = ux * fy - uy * fx;
    if (rx * rx + ry * ry + rz * rz < 1e-6f) {
        rx = 1.0f; ry = 0.0f; rz = 0.0f;
        ux = 0.0f; uy = 1.0f; uz = 0.0f;
        fx = 0.0f; fy = 0.0f; fz = 1.0f;
    }

    float pad = 0.04f;
    float wcx = pr->px + rx * lcx + ux * lcy + fx * lcz;
    float wcy = pr->py + ry * lcx + uy * lcy + fy * lcz;
    float wcz = pr->pz + rz * lcx + uz * lcy + fz * lcz;
    float whx = fabsf(rx) * hx + fabsf(ux) * hy + fabsf(fx) * hz + pad;
    float why = fabsf(ry) * hx + fabsf(uy) * hy + fabsf(fy) * hz + pad;
    float whz = fabsf(rz) * hx + fabsf(uz) * hy + fabsf(fz) * hz + pad;

    if (out_min) { out_min[0] = wcx - whx; out_min[1] = wcy - why; out_min[2] = wcz - whz; }
    if (out_max) { out_max[0] = wcx + whx; out_max[1] = wcy + why; out_max[2] = wcz + whz; }
    if (out_origin_r) {
        *out_origin_r = len3f(fabsf(lcx) + hx, fabsf(lcy) + hy, fabsf(lcz) + hz) + pad;
    }
    return true;
}

bool sdf_group_bounding_sphere(const SceneIR *s, int start, int end,
                               float *cx, float *cy, float *cz, float *radius) {
    if (!s || start < 0 || end <= start || end > s->prim3d_count) return false;
    float bmin[3] = { 1e9f,  1e9f,  1e9f};
    float bmax[3] = {-1e9f, -1e9f, -1e9f};
    bool any = false;

    for (int i = start; i < end; i++) {
        const Prim3D *pr = &s->prims3d[i];
        if (pr->op_type >= OP3D_GROUP_PUSH ||
            pr->op_type == OP3D_CARVE || pr->op_type == OP3D_SMOOTH_CARVE ||
            pr->op_type == OP3D_PAINT) {
            continue;
        }
        if (pr->type == PRIM3D_PLANE) {
            /* Intersection with a plane shrinks the solid; union with a plane is unbounded! */
            if (pr->op_type == OP3D_INTERSECT || pr->op_type == OP3D_SMOOTH_INTERSECT) continue;
            return false;
        }
        float pmin[3], pmax[3];
        if (!sdf_prim3d_aabb(s, pr, pmin, pmax, NULL)) return false;
        float kpad = (pr->op_type == OP3D_SMOOTH_UNION) ? fmaxf(pr->smooth_k, 0.0f) : 0.0f;
        for (int a = 0; a < 3; a++) {
            if (pmin[a] - kpad < bmin[a]) bmin[a] = pmin[a] - kpad;
            if (pmax[a] + kpad > bmax[a]) bmax[a] = pmax[a] + kpad;
        }
        any = true;
    }
    if (!any) return false;
    *cx = 0.5f * (bmin[0] + bmax[0]);
    *cy = 0.5f * (bmin[1] + bmax[1]);
    *cz = 0.5f * (bmin[2] + bmax[2]);
    *radius = 0.5f * len3f(bmax[0] - bmin[0], bmax[1] - bmin[1], bmax[2] - bmin[2]) + 0.06f;
    return true;
}

void sdf_scene_bounds(const SceneIR *s, float out_min[3], float out_max[3], float padding) {
    float bmin[3] = { 1e9f,  1e9f,  1e9f};
    float bmax[3] = {-1e9f, -1e9f, -1e9f};
    bool any = false;

    if (s) {
        for (int i = 0; i < s->prim3d_count; i++) {
            const Prim3D *pr = &s->prims3d[i];
            if (pr->op_type >= OP3D_GROUP_PUSH ||
                pr->op_type == OP3D_CARVE || pr->op_type == OP3D_SMOOTH_CARVE ||
                pr->op_type == OP3D_PAINT || pr->type == PRIM3D_PLANE) {
                continue;
            }
            float pmin[3], pmax[3];
            if (sdf_prim3d_aabb(s, pr, pmin, pmax, NULL)) {
                float kpad = (pr->op_type == OP3D_SMOOTH_UNION) ? fmaxf(pr->smooth_k, 0.0f) : 0.0f;
                for (int a = 0; a < 3; a++) {
                    if (pmin[a] - kpad < bmin[a]) bmin[a] = pmin[a] - kpad;
                    if (pmax[a] + kpad > bmax[a]) bmax[a] = pmax[a] + kpad;
                }
                any = true;
            } else {
                float rad = prim3d_bound_radius(s, pr);
                if (pr->px - rad < bmin[0]) bmin[0] = pr->px - rad;
                if (pr->py - rad < bmin[1]) bmin[1] = pr->py - rad;
                if (pr->pz - rad < bmin[2]) bmin[2] = pr->pz - rad;
                if (pr->px + rad > bmax[0]) bmax[0] = pr->px + rad;
                if (pr->py + rad > bmax[1]) bmax[1] = pr->py + rad;
                if (pr->pz + rad > bmax[2]) bmax[2] = pr->pz + rad;
                any = true;
            }
        }
    }

    if (!any) {
        bmin[0] = bmin[1] = bmin[2] = -2.0f;
        bmax[0] = bmax[1] = bmax[2] =  2.0f;
    }
    for (int k = 0; k < 3; k++) {
        out_min[k] = bmin[k] - padding;
        out_max[k] = bmax[k] + padding;
    }
}

/* ============================================================================
 *  Surface Nets Isosurface Mesher (Watertight, Outward CCW + Vertex Colors)
 * ============================================================================ */

static const int CUBE_EDGES[12][2] = {
    {0, 1}, {2, 3}, {4, 5}, {6, 7}, /* X edges */
    {0, 2}, {1, 3}, {4, 6}, {5, 7}, /* Y edges */
    {0, 4}, {1, 5}, {2, 6}, {3, 7}  /* Z edges */
};

typedef struct {
    int *data;
    int count;
    int cap;
} IntVec;

static void intvec_push3(IntVec *v, int a, int b, int c) {
    if (v->count + 3 > v->cap) {
        v->cap = (v->cap == 0) ? 1024 : (v->cap * 2);
        v->data = (int *)realloc(v->data, (size_t)v->cap * sizeof(int));
    }
    v->data[v->count++] = a;
    v->data[v->count++] = b;
    v->data[v->count++] = c;
}

static void emit_quad(IntVec *tris, int v0, int v1, int v2, int v3, bool flip) {
    if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return;
    if (!flip) {
        intvec_push3(tris, v0, v1, v2);
        intvec_push3(tris, v0, v2, v3);
    } else {
        intvec_push3(tris, v0, v2, v1);
        intvec_push3(tris, v0, v3, v2);
    }
}

SdfMesh sdf_mesh_extract(const SceneIR *s, const float bmin[3], const float bmax[3], int res) {
    SdfMesh mesh;
    memset(&mesh, 0, sizeof(mesh));
    if (!s || s->prim3d_count <= 0) return mesh;

    if (res < 8) res = 8;
    if (res > 128) res = 128;

    int npts = res + 1;
    size_t grid_n = (size_t)npts * (size_t)npts * (size_t)npts;
    size_t cell_n = (size_t)res * (size_t)res * (size_t)res;

    float *vals = (float *)malloc(grid_n * sizeof(float));
    int *cell_vert = (int *)malloc(cell_n * sizeof(int));
    if (!vals || !cell_vert) {
        free(vals);
        free(cell_vert);
        return mesh;
    }

    float dx = (bmax[0] - bmin[0]) / (float)res;
    float dy = (bmax[1] - bmin[1]) / (float)res;
    float dz = (bmax[2] - bmin[2]) / (float)res;

    float origin_r[SCENE_MAX_3D_PRIMS];
    int pcount = s->prim3d_count < SCENE_MAX_3D_PRIMS ? s->prim3d_count : SCENE_MAX_3D_PRIMS;
    bool can_coarse_skip = true;
    for (int i = 0; i < pcount; i++) {
        float orad = 0.0f;
        origin_r[i] = sdf_prim3d_aabb(s, &s->prims3d[i], NULL, NULL, &orad) ? orad : 0.0f;
        /* Custom SDFs can have non-Lipschitz gradients (>1), so evaluate full grid if present */
        if (s->prims3d[i].type == PRIM3D_CUSTOM_SDF) can_coarse_skip = false;
    }

    /* 1. Coarse-to-fine 4x4x4 narrow-band SDF sampling on (res+1)^3 grid */
    for (size_t gi = 0; gi < grid_n; gi++) vals[gi] = 1e30f;

    if (can_coarse_skip && res >= 16) {
        float blk_half_diag = 0.5f * len3f(4.0f * dx, 4.0f * dy, 4.0f * dz) * 1.25f + 1e-3f;
        for (int bz = 0; bz < npts; bz += 4) {
            int ez = (bz + 4 < npts) ? (bz + 4) : (npts - 1);
            float cz_w = bmin[2] + 0.5f * (float)(bz + ez) * dz;
            for (int by = 0; by < npts; by += 4) {
                int ey = (by + 4 < npts) ? (by + 4) : (npts - 1);
                float cy_w = bmin[1] + 0.5f * (float)(by + ey) * dy;
                for (int bx = 0; bx < npts; bx += 4) {
                    int ex = (bx + 4 < npts) ? (bx + 4) : (npts - 1);
                    float cx_w = bmin[0] + 0.5f * (float)(bx + ex) * dx;
                    float dc = sdf_eval_scene_ex(s, cx_w, cy_w, cz_w, 0, false, origin_r).d;
                    if (fabsf(dc) > blk_half_diag) {
                        for (int iz = bz; iz <= ez; iz++) {
                            for (int iy = by; iy <= ey; iy++) {
                                size_t row = ((size_t)iz * (size_t)npts + (size_t)iy) * (size_t)npts;
                                for (int ix = bx; ix <= ex; ix++) {
                                    if (vals[row + (size_t)ix] > 1e29f) vals[row + (size_t)ix] = dc;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    for (int iz = 0; iz < npts; iz++) {
        float z = bmin[2] + (float)iz * dz;
        for (int iy = 0; iy < npts; iy++) {
            float y = bmin[1] + (float)iy * dy;
            size_t row = ((size_t)iz * (size_t)npts + (size_t)iy) * (size_t)npts;
            for (int ix = 0; ix < npts; ix++) {
                if (vals[row + (size_t)ix] <= 1e29f) continue;
                float x = bmin[0] + (float)ix * dx;
                vals[row + (size_t)ix] = sdf_eval_scene_ex(s, x, y, z, 0, false, origin_r).d;
            }
        }
    }

    /* 2. Generate one dual vertex per sign-changing cell */
    int vcap = 1024;
    float *vpos = (float *)malloc((size_t)vcap * 3 * sizeof(float));
    float *vnor = (float *)malloc((size_t)vcap * 3 * sizeof(float));
    unsigned char *vcol = (unsigned char *)malloc((size_t)vcap * 4);
    int vcnt = 0;

    for (int cz = 0; cz < res; cz++) {
        for (int cy = 0; cy < res; cy++) {
            for (int cx = 0; cx < res; cx++) {
                size_t cidx = ((size_t)cz * (size_t)res + (size_t)cy) * (size_t)res + (size_t)cx;
                float cval[8];
                int neg_mask = 0;
                for (int c = 0; c < 8; c++) {
                    int ox = (c & 1);
                    int oy = (c >> 1) & 1;
                    int oz = (c >> 2) & 1;
                    size_t pidx = ((size_t)(cz + oz) * (size_t)npts + (size_t)(cy + oy)) * (size_t)npts + (size_t)(cx + ox);
                    cval[c] = vals[pidx];
                    if (cval[c] < 0.0f) neg_mask |= (1 << c);
                }

                if (neg_mask == 0 || neg_mask == 255) {
                    cell_vert[cidx] = -1;
                    continue;
                }

                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                int ecnt = 0;
                for (int e = 0; e < 12; e++) {
                    int a = CUBE_EDGES[e][0];
                    int b = CUBE_EDGES[e][1];
                    float da = cval[a];
                    float db = cval[b];
                    if ((da < 0.0f) == (db < 0.0f)) continue;
                    float denom = da - db;
                    float t = (fabsf(denom) > 1e-8f) ? clampf(da / denom, 0.0f, 1.0f) : 0.5f;
                    float ax = (float)(a & 1),        bx = (float)(b & 1);
                    float ay = (float)((a >> 1) & 1), by = (float)((b >> 1) & 1);
                    float az = (float)((a >> 2) & 1), bz = (float)((b >> 2) & 1);
                    sx += ax + (bx - ax) * t;
                    sy += ay + (by - ay) * t;
                    sz += az + (bz - az) * t;
                    ecnt++;
                }

                float lx = (ecnt > 0) ? (sx / (float)ecnt) : 0.5f;
                float ly = (ecnt > 0) ? (sy / (float)ecnt) : 0.5f;
                float lz = (ecnt > 0) ? (sz / (float)ecnt) : 0.5f;

                float vx = bmin[0] + ((float)cx + lx) * dx;
                float vy = bmin[1] + ((float)cy + ly) * dy;
                float vz = bmin[2] + ((float)cz + lz) * dz;

                /* Project dual vertex onto true SDF iso-surface (clamped to cell bounds) */
                float cmin_x = bmin[0] + (float)cx * dx, cmax_x = cmin_x + dx;
                float cmin_y = bmin[1] + (float)cy * dy, cmax_y = cmin_y + dy;
                float cmin_z = bmin[2] + (float)cz * dz, cmax_z = cmin_z + dz;
                for (int it = 0; it < 2; it++) {
                    float d0 = sdf_scene_dist_masked(s, vx, vy, vz, 0);
                    if (fabsf(d0) < 1e-4f) break;
                    float nx, ny, nz;
                    sdf_scene_normal_masked(s, vx, vy, vz, 0, &nx, &ny, &nz);
                    vx = clampf(vx - d0 * nx, cmin_x, cmax_x);
                    vy = clampf(vy - d0 * ny, cmin_y, cmax_y);
                    vz = clampf(vz - d0 * nz, cmin_z, cmax_z);
                }

                float nx, ny, nz;
                sdf_scene_normal_masked(s, vx, vy, vz, 0, &nx, &ny, &nz);
                CpuHit col_h = sdf_eval_scene(s, vx, vy, vz, 0, true);

                if (vcnt >= vcap) {
                    vcap *= 2;
                    vpos = (float *)realloc(vpos, (size_t)vcap * 3 * sizeof(float));
                    vnor = (float *)realloc(vnor, (size_t)vcap * 3 * sizeof(float));
                    vcol = (unsigned char *)realloc(vcol, (size_t)vcap * 4);
                }
                vpos[vcnt * 3 + 0] = vx;
                vpos[vcnt * 3 + 1] = vy;
                vpos[vcnt * 3 + 2] = vz;
                vnor[vcnt * 3 + 0] = nx;
                vnor[vcnt * 3 + 1] = ny;
                vnor[vcnt * 3 + 2] = nz;
                vcol[vcnt * 4 + 0] = (unsigned char)(clampf(col_h.r, 0.0f, 1.0f) * 255.0f);
                vcol[vcnt * 4 + 1] = (unsigned char)(clampf(col_h.g, 0.0f, 1.0f) * 255.0f);
                vcol[vcnt * 4 + 2] = (unsigned char)(clampf(col_h.b, 0.0f, 1.0f) * 255.0f);
                vcol[vcnt * 4 + 3] = 255;
                cell_vert[cidx] = vcnt++;
            }
        }
    }

    /* 3. Emit outward CCW quads across every sign-changing interior grid edge */
    IntVec tris = {0};

    for (int iz = 1; iz < res; iz++) {
        for (int iy = 1; iy < res; iy++) {
            for (int ix = 0; ix < res; ix++) {
                float d0 = vals[((size_t)iz * (size_t)npts + (size_t)iy) * (size_t)npts + (size_t)ix];
                float d1 = vals[((size_t)iz * (size_t)npts + (size_t)iy) * (size_t)npts + (size_t)(ix + 1)];
                if ((d0 < 0.0f) == (d1 < 0.0f)) continue;
                int v00 = cell_vert[((size_t)(iz - 1) * (size_t)res + (size_t)(iy - 1)) * (size_t)res + (size_t)ix];
                int v10 = cell_vert[((size_t)(iz - 1) * (size_t)res + (size_t)iy)       * (size_t)res + (size_t)ix];
                int v11 = cell_vert[((size_t)iz       * (size_t)res + (size_t)iy)       * (size_t)res + (size_t)ix];
                int v01 = cell_vert[((size_t)iz       * (size_t)res + (size_t)(iy - 1)) * (size_t)res + (size_t)ix];
                emit_quad(&tris, v00, v10, v11, v01, !(d0 < 0.0f));
            }
        }
    }

    for (int iz = 1; iz < res; iz++) {
        for (int iy = 0; iy < res; iy++) {
            for (int ix = 1; ix < res; ix++) {
                float d0 = vals[((size_t)iz * (size_t)npts + (size_t)iy)       * (size_t)npts + (size_t)ix];
                float d1 = vals[((size_t)iz * (size_t)npts + (size_t)(iy + 1)) * (size_t)npts + (size_t)ix];
                if ((d0 < 0.0f) == (d1 < 0.0f)) continue;
                int v00 = cell_vert[((size_t)(iz - 1) * (size_t)res + (size_t)iy) * (size_t)res + (size_t)(ix - 1)];
                int v01 = cell_vert[((size_t)iz       * (size_t)res + (size_t)iy) * (size_t)res + (size_t)(ix - 1)];
                int v11 = cell_vert[((size_t)iz       * (size_t)res + (size_t)iy) * (size_t)res + (size_t)ix];
                int v10 = cell_vert[((size_t)(iz - 1) * (size_t)res + (size_t)iy) * (size_t)res + (size_t)ix];
                emit_quad(&tris, v00, v01, v11, v10, !(d0 < 0.0f));
            }
        }
    }

    for (int iz = 0; iz < res; iz++) {
        for (int iy = 1; iy < res; iy++) {
            for (int ix = 1; ix < res; ix++) {
                float d0 = vals[((size_t)iz       * (size_t)npts + (size_t)iy) * (size_t)npts + (size_t)ix];
                float d1 = vals[((size_t)(iz + 1) * (size_t)npts + (size_t)iy) * (size_t)npts + (size_t)ix];
                if ((d0 < 0.0f) == (d1 < 0.0f)) continue;
                int v00 = cell_vert[((size_t)iz * (size_t)res + (size_t)(iy - 1)) * (size_t)res + (size_t)(ix - 1)];
                int v10 = cell_vert[((size_t)iz * (size_t)res + (size_t)(iy - 1)) * (size_t)res + (size_t)ix];
                int v11 = cell_vert[((size_t)iz * (size_t)res + (size_t)iy)       * (size_t)res + (size_t)ix];
                int v01 = cell_vert[((size_t)iz * (size_t)res + (size_t)iy)       * (size_t)res + (size_t)(ix - 1)];
                emit_quad(&tris, v00, v10, v11, v01, !(d0 < 0.0f));
            }
        }
    }

    free(vals);
    free(cell_vert);

    mesh.positions  = vpos;
    mesh.normals    = vnor;
    mesh.colors     = vcol;
    mesh.indices    = tris.data;
    mesh.vert_count = vcnt;
    mesh.tri_count  = tris.count / 3;
    return mesh;
}

void sdf_mesh_free(SdfMesh *m) {
    if (!m) return;
    free(m->positions);
    free(m->normals);
    free(m->colors);
    free(m->indices);
    memset(m, 0, sizeof(*m));
}

/* ============================================================================
 *  Mesh Exporters (Wavefront .OBJ & Binary .STL)
 * ============================================================================ */

static bool ends_with_ci(const char *str, const char *suffix) {
    size_t sl = strlen(str), sufl = strlen(suffix);
    if (sl < sufl) return false;
    const char *p = str + (sl - sufl);
    for (size_t i = 0; i < sufl; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)suffix[i])) return false;
    }
    return true;
}

static bool write_mesh_obj(const SdfMesh *m, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "# Exported by TurtleFX Surface Nets SDF Mesher\n");
    fprintf(f, "# Vertices: %d  Triangles: %d\n", m->vert_count, m->tri_count);
    for (int i = 0; i < m->vert_count; i++) {
        fprintf(f, "v %.6f %.6f %.6f\n",
                m->positions[i * 3 + 0], m->positions[i * 3 + 1], m->positions[i * 3 + 2]);
    }
    for (int i = 0; i < m->vert_count; i++) {
        fprintf(f, "vn %.6f %.6f %.6f\n",
                m->normals[i * 3 + 0], m->normals[i * 3 + 1], m->normals[i * 3 + 2]);
    }
    for (int i = 0; i < m->tri_count; i++) {
        int a = m->indices[i * 3 + 0] + 1;
        int b = m->indices[i * 3 + 1] + 1;
        int c = m->indices[i * 3 + 2] + 1;
        fprintf(f, "f %d//%d %d//%d %d//%d\n", a, a, b, b, c, c);
    }
    fclose(f);
    return true;
}

static bool write_mesh_stl(const SdfMesh *m, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    char hdr[80];
    memset(hdr, 0, sizeof(hdr));
    snprintf(hdr, sizeof(hdr), "TurtleFX Surface Nets Binary STL");
    fwrite(hdr, 1, 80, f);

    uint32_t tc = (uint32_t)m->tri_count;
    fwrite(&tc, sizeof(uint32_t), 1, f);

    uint16_t attr = 0;
    for (int i = 0; i < m->tri_count; i++) {
        int ia = m->indices[i * 3 + 0];
        int ib = m->indices[i * 3 + 1];
        int ic = m->indices[i * 3 + 2];
        const float *pa = &m->positions[ia * 3];
        const float *pb = &m->positions[ib * 3];
        const float *pc = &m->positions[ic * 3];

        float ux = pb[0] - pa[0], uy = pb[1] - pa[1], uz = pb[2] - pa[2];
        float vx = pc[0] - pa[0], vy = pc[1] - pa[1], vz = pc[2] - pa[2];
        float fn[3] = {
            uy * vz - uz * vy,
            uz * vx - ux * vz,
            ux * vy - uy * vx
        };
        float fl = len3f(fn[0], fn[1], fn[2]);
        if (fl > 1e-8f) { fn[0] /= fl; fn[1] /= fl; fn[2] /= fl; }
        else            { fn[0] = 0.0f; fn[1] = 1.0f; fn[2] = 0.0f; }

        fwrite(fn, sizeof(float), 3, f);
        fwrite(pa, sizeof(float), 3, f);
        fwrite(pb, sizeof(float), 3, f);
        fwrite(pc, sizeof(float), 3, f);
        fwrite(&attr, sizeof(uint16_t), 1, f);
    }
    fclose(f);
    return true;
}

static bool write_mesh_glb(const SdfMesh *m, const char *path) {
    if (!m || !path || m->vert_count <= 0 || m->tri_count <= 0) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    int vc = m->vert_count;
    int ic = m->tri_count * 3;
    bool use_u16 = (vc <= 65535);

    float pmin[3] = { 1e30f,  1e30f,  1e30f};
    float pmax[3] = {-1e30f, -1e30f, -1e30f};
    for (int i = 0; i < vc; i++) {
        for (int k = 0; k < 3; k++) {
            float v = m->positions[i * 3 + k];
            if (v < pmin[k]) pmin[k] = v;
            if (v > pmax[k]) pmax[k] = v;
        }
    }

    uint32_t pos_bytes = (uint32_t)vc * 12u;
    uint32_t nor_bytes = (uint32_t)vc * 12u;
    uint32_t col_bytes = (uint32_t)vc * 4u;
    uint32_t idx_bytes = (uint32_t)ic * (use_u16 ? 2u : 4u);

    uint32_t pos_off = 0u;
    uint32_t nor_off = pos_off + pos_bytes;
    uint32_t col_off = nor_off + nor_bytes;
    uint32_t idx_off = col_off + col_bytes;
    uint32_t bin_raw = idx_off + idx_bytes;
    uint32_t bin_pad = (4u - (bin_raw & 3u)) & 3u;
    uint32_t bin_len = bin_raw + bin_pad;

    char json[2048];
    int jlen = snprintf(json, sizeof(json),
        "{\"asset\":{\"version\":\"2.0\",\"generator\":\"TurtleFX Surface Nets\"},"
        "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
        "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorFactor\":[1,1,1,1],"
        "\"metallicFactor\":0.05,\"roughnessFactor\":0.55},\"doubleSided\":false}],"
        "\"meshes\":[{\"name\":\"TurtleFXMesh\",\"primitives\":[{\"attributes\":"
        "{\"POSITION\":0,\"NORMAL\":1,\"COLOR_0\":2},\"indices\":3,\"material\":0}]}],"
        "\"buffers\":[{\"byteLength\":%u}],"
        "\"bufferViews\":["
        "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962},"
        "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962},"
        "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962},"
        "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34963}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\","
        "\"min\":[%.6f,%.6f,%.6f],\"max\":[%.6f,%.6f,%.6f]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"componentType\":5121,\"normalized\":true,\"count\":%d,\"type\":\"VEC4\"},"
        "{\"bufferView\":3,\"componentType\":%d,\"count\":%d,\"type\":\"SCALAR\"}]}",
        bin_len,
        pos_off, pos_bytes,
        nor_off, nor_bytes,
        col_off, col_bytes,
        idx_off, idx_bytes,
        vc, pmin[0], pmin[1], pmin[2], pmax[0], pmax[1], pmax[2],
        vc,
        vc,
        use_u16 ? 5123 : 5125, ic);
    if (jlen <= 0 || jlen >= (int)sizeof(json)) { fclose(f); return false; }

    uint32_t json_raw = (uint32_t)jlen;
    uint32_t json_pad = (4u - (json_raw & 3u)) & 3u;
    uint32_t json_len = json_raw + json_pad;
    uint32_t total_len = 12u + 8u + json_len + 8u + bin_len;

    uint32_t hdr[3] = { 0x46546C67u, 2u, total_len };
    fwrite(hdr, sizeof(uint32_t), 3, f);

    uint32_t jhdr[2] = { json_len, 0x4E4F534Au };
    fwrite(jhdr, sizeof(uint32_t), 2, f);
    fwrite(json, 1, json_raw, f);
    for (uint32_t p = 0; p < json_pad; p++) fputc(' ', f);

    uint32_t bhdr[2] = { bin_len, 0x004E4942u };
    fwrite(bhdr, sizeof(uint32_t), 2, f);
    fwrite(m->positions, sizeof(float), (size_t)vc * 3, f);
    fwrite(m->normals,   sizeof(float), (size_t)vc * 3, f);
    if (m->colors) {
        fwrite(m->colors, 1, (size_t)vc * 4, f);
    } else {
        unsigned char white[4] = {255, 255, 255, 255};
        for (int i = 0; i < vc; i++) fwrite(white, 1, 4, f);
    }
    if (use_u16) {
        for (int i = 0; i < ic; i++) {
            uint16_t idx16 = (uint16_t)m->indices[i];
            fwrite(&idx16, sizeof(uint16_t), 1, f);
        }
    } else {
        for (int i = 0; i < ic; i++) {
            uint32_t idx32 = (uint32_t)m->indices[i];
            fwrite(&idx32, sizeof(uint32_t), 1, f);
        }
    }
    for (uint32_t p = 0; p < bin_pad; p++) fputc(0, f);

    fclose(f);
    return true;
}

bool sdf_export_mesh_data(const SdfMesh *m, const char *path) {
    if (!m || !path || !path[0] || m->vert_count <= 0 || m->tri_count <= 0) return false;
    if (ends_with_ci(path, ".glb")) return write_mesh_glb(m, path);
    if (ends_with_ci(path, ".stl")) return write_mesh_stl(m, path);
    return write_mesh_obj(m, path);
}

/* ============================================================================
 *  Unified CPU Triangle Mesh Cache (.OBJ / .GLB) & Exact Moller-Trumbore Raycast
 * ============================================================================ */

#define CPU_MESH_CACHE_MAX 16

typedef struct {
    char path[256];
    bool tried;
    bool loaded;
    float *positions;
    int *indices;
    int vert_count;
    int tri_count;
    float bmin[3];
    float bmax[3];
    MeshBvhNode bvh_nodes[MESH_BVH_MAX_NODES];
    int bvh_node_count;
} CpuCachedMesh;

static CpuCachedMesh g_cpu_meshes[CPU_MESH_CACHE_MAX];
static int g_cpu_mesh_count = 0;

static void build_bvh_rec(const float *positions, int *indices, int vert_count,
                          int tri_start, int tri_count, int depth,
                          MeshBvhNode *nodes, int *node_count) {
    int nid = (*node_count)++;
    MeshBvhNode *nd = &nodes[nid];
    nd->bmin[0] = nd->bmin[1] = nd->bmin[2] =  1e30f;
    nd->bmax[0] = nd->bmax[1] = nd->bmax[2] = -1e30f;
    nd->left = -1;
    nd->right = -1;
    nd->tri_start = tri_start;
    nd->tri_count = tri_count;

    float cmin[3] = { 1e30f,  1e30f,  1e30f};
    float cmax[3] = {-1e30f, -1e30f, -1e30f};
    for (int t = 0; t < tri_count; t++) {
        int ti = tri_start + t;
        int i0 = indices[ti * 3 + 0], i1 = indices[ti * 3 + 1], i2 = indices[ti * 3 + 2];
        if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vert_count || i1 >= vert_count || i2 >= vert_count) continue;
        const float *v0 = &positions[i0 * 3];
        const float *v1 = &positions[i1 * 3];
        const float *v2 = &positions[i2 * 3];
        for (int a = 0; a < 3; a++) {
            float mn = fminf(v0[a], fminf(v1[a], v2[a]));
            float mx = fmaxf(v0[a], fmaxf(v1[a], v2[a]));
            float cn = (v0[a] + v1[a] + v2[a]) * (1.0f / 3.0f);
            if (mn < nd->bmin[a]) nd->bmin[a] = mn;
            if (mx > nd->bmax[a]) nd->bmax[a] = mx;
            if (cn < cmin[a]) cmin[a] = cn;
            if (cn > cmax[a]) cmax[a] = cn;
        }
    }

    if (depth >= 4 || tri_count <= 24 || (*node_count + 2) > MESH_BVH_MAX_NODES) {
        return;
    }

    float ex = cmax[0] - cmin[0], ey = cmax[1] - cmin[1], ez = cmax[2] - cmin[2];
    int ax = (ex >= ey && ex >= ez) ? 0 : ((ey >= ez) ? 1 : 2);
    if (cmax[ax] - cmin[ax] < 1e-5f) return;
    float split = 0.5f * (cmin[ax] + cmax[ax]);

    /* In-place Hoare partition of triangle index triples around centroid midpoint */
    int l = tri_start, r = tri_start + tri_count - 1;
    while (l <= r) {
        int i0 = indices[l * 3 + 0], i1 = indices[l * 3 + 1], i2 = indices[l * 3 + 2];
        float cl = (positions[i0 * 3 + ax] + positions[i1 * 3 + ax] + positions[i2 * 3 + ax]) * (1.0f / 3.0f);
        if (cl < split) {
            l++;
        } else {
            for (int k = 0; k < 3; k++) {
                int tmp = indices[l * 3 + k];
                indices[l * 3 + k] = indices[r * 3 + k];
                indices[r * 3 + k] = tmp;
            }
            r--;
        }
    }

    int left_cnt = l - tri_start;
    if (left_cnt <= 0 || left_cnt >= tri_count) {
        left_cnt = tri_count / 2;
    }

    nd->left = *node_count;
    build_bvh_rec(positions, indices, vert_count, tri_start, left_cnt, depth + 1, nodes, node_count);
    nd->right = *node_count;
    build_bvh_rec(positions, indices, vert_count, tri_start + left_cnt, tri_count - left_cnt, depth + 1, nodes, node_count);
}

void sdf_build_mesh_bvh(const float *positions, int *indices,
                        int vert_count, int tri_count,
                        float out_bmin[3], float out_bmax[3],
                        MeshBvhNode out_nodes[MESH_BVH_MAX_NODES],
                        int *out_node_count) {
    *out_node_count = 0;
    if (!positions || !indices || vert_count <= 0 || tri_count <= 0) {
        out_bmin[0] = out_bmin[1] = out_bmin[2] = 0.0f;
        out_bmax[0] = out_bmax[1] = out_bmax[2] = 0.0f;
        return;
    }
    build_bvh_rec(positions, indices, vert_count, 0, tri_count, 0, out_nodes, out_node_count);
    for (int a = 0; a < 3; a++) {
        out_bmin[a] = out_nodes[0].bmin[a];
        out_bmax[a] = out_nodes[0].bmax[a];
    }
}

static bool load_cpu_obj(const char *path, CpuCachedMesh *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    int vcap = 256, vcnt = 0;
    float *verts = (float *)malloc((size_t)vcap * 3 * sizeof(float));
    IntVec idx = {0};
    char line[512];

    while (fgets(line, sizeof(line), f)) {
        if (line[0] == 'v' && (line[1] == ' ' || line[1] == '\t')) {
            float x = 0, y = 0, z = 0;
            if (sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) {
                if (vcnt >= vcap) {
                    vcap *= 2;
                    verts = (float *)realloc(verts, (size_t)vcap * 3 * sizeof(float));
                }
                verts[vcnt * 3 + 0] = x;
                verts[vcnt * 3 + 1] = y;
                verts[vcnt * 3 + 2] = z;
                vcnt++;
            }
        } else if (line[0] == 'f' && (line[1] == ' ' || line[1] == '\t')) {
            int poly[32];
            int pcnt = 0;
            char *p = line + 2;
            while (*p && pcnt < 32) {
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '\0' || *p == '\r' || *p == '\n') break;
                char *endp = p;
                long vi = strtol(p, &endp, 10);
                if (endp != p) {
                    int resolved = (vi > 0) ? (int)(vi - 1) : (vcnt + (int)vi);
                    if (resolved >= 0 && resolved < vcnt) poly[pcnt++] = resolved;
                }
                while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
            }
            for (int k = 1; k + 1 < pcnt; k++) {
                intvec_push3(&idx, poly[0], poly[k], poly[k + 1]);
            }
        }
    }
    fclose(f);

    if (vcnt <= 0 || idx.count < 3) {
        free(verts);
        free(idx.data);
        return false;
    }
    out->positions  = verts;
    out->indices    = idx.data;
    out->vert_count = vcnt;
    out->tri_count  = idx.count / 3;
    sdf_build_mesh_bvh(out->positions, out->indices, out->vert_count, out->tri_count,
                       out->bmin, out->bmax, out->bvh_nodes, &out->bvh_node_count);
    return true;
}

static bool json_find_int_in_obj(const char *obj, const char *end, const char *key, int *out_val) {
    size_t klen = strlen(key);
    const char *p = obj;
    while (p < end) {
        const char *hit = strstr(p, key);
        if (!hit || hit >= end) return false;
        const char *q = hit + klen;
        while (q < end && (*q == ' ' || *q == '\t' || *q == ':')) q++;
        if (q < end && (*q == '-' || (*q >= '0' && *q <= '9'))) {
            *out_val = atoi(q);
            return true;
        }
        p = hit + 1;
    }
    return false;
}

static bool json_nth_array_obj(const char *json, const char *array_key, int target_idx,
                               const char **out_start, const char **out_end) {
    const char *k = strstr(json, array_key);
    if (!k) return false;
    const char *p = strchr(k, '[');
    if (!p) return false;
    p++;
    int depth = 0, idx = 0;
    const char *cur_start = NULL;
    while (*p) {
        if (*p == '{') {
            if (depth == 0) cur_start = p;
            depth++;
        } else if (*p == '}') {
            depth--;
            if (depth == 0 && cur_start) {
                if (idx == target_idx) {
                    *out_start = cur_start;
                    *out_end = p + 1;
                    return true;
                }
                idx++;
                cur_start = NULL;
            }
        } else if (*p == ']' && depth == 0) {
            break;
        }
        p++;
    }
    return false;
}

static bool load_cpu_glb(const char *path, CpuCachedMesh *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint32_t hdr[3] = {0};
    if (fread(hdr, sizeof(uint32_t), 3, f) != 3 || hdr[0] != 0x46546C67u || hdr[1] != 2u) {
        fclose(f);
        return false;
    }
    uint32_t jhdr[2] = {0};
    if (fread(jhdr, sizeof(uint32_t), 2, f) != 2 || jhdr[1] != 0x4E4F534Au || jhdr[0] > 4 * 1024 * 1024u) {
        fclose(f);
        return false;
    }
    char *json = (char *)malloc(jhdr[0] + 1u);
    if (!json || fread(json, 1, jhdr[0], f) != jhdr[0]) {
        free(json);
        fclose(f);
        return false;
    }
    json[jhdr[0]] = '\0';

    uint32_t bhdr[2] = {0};
    if (fread(bhdr, sizeof(uint32_t), 2, f) != 2 || bhdr[1] != 0x004E4942u || bhdr[0] > 64 * 1024 * 1024u) {
        free(json);
        fclose(f);
        return false;
    }
    unsigned char *bin = (unsigned char *)malloc(bhdr[0]);
    if (!bin || fread(bin, 1, bhdr[0], f) != bhdr[0]) {
        free(json);
        free(bin);
        fclose(f);
        return false;
    }
    fclose(f);

    int pos_acc = -1, idx_acc = -1;
    const char *p_pos = strstr(json, "\"POSITION\"");
    if (p_pos) json_find_int_in_obj(p_pos, p_pos + 32, "\"POSITION\"", &pos_acc);
    const char *p_idx = strstr(json, "\"indices\"");
    if (p_idx) json_find_int_in_obj(p_idx, p_idx + 32, "\"indices\"", &idx_acc);

    const char *a0s = NULL, *a0e = NULL, *a1s = NULL, *a1e = NULL;
    if (pos_acc < 0 || idx_acc < 0 ||
        !json_nth_array_obj(json, "\"accessors\"", pos_acc, &a0s, &a0e) ||
        !json_nth_array_obj(json, "\"accessors\"", idx_acc, &a1s, &a1e)) {
        free(json); free(bin);
        return false;
    }

    int pos_bv = -1, pos_cnt = 0, pos_aoff = 0;
    int idx_bv = -1, idx_cnt = 0, idx_aoff = 0, idx_ctype = 5123;
    json_find_int_in_obj(a0s, a0e, "\"bufferView\"", &pos_bv);
    json_find_int_in_obj(a0s, a0e, "\"count\"", &pos_cnt);
    json_find_int_in_obj(a0s, a0e, "\"byteOffset\"", &pos_aoff);
    json_find_int_in_obj(a1s, a1e, "\"bufferView\"", &idx_bv);
    json_find_int_in_obj(a1s, a1e, "\"count\"", &idx_cnt);
    json_find_int_in_obj(a1s, a1e, "\"byteOffset\"", &idx_aoff);
    json_find_int_in_obj(a1s, a1e, "\"componentType\"", &idx_ctype);

    const char *v0s = NULL, *v0e = NULL, *v1s = NULL, *v1e = NULL;
    if (pos_bv < 0 || idx_bv < 0 || pos_cnt <= 0 || idx_cnt < 3 ||
        !json_nth_array_obj(json, "\"bufferViews\"", pos_bv, &v0s, &v0e) ||
        !json_nth_array_obj(json, "\"bufferViews\"", idx_bv, &v1s, &v1e)) {
        free(json); free(bin);
        return false;
    }
    int pos_boff = 0, idx_boff = 0;
    json_find_int_in_obj(v0s, v0e, "\"byteOffset\"", &pos_boff);
    json_find_int_in_obj(v1s, v1e, "\"byteOffset\"", &idx_boff);

    uint32_t poff = (uint32_t)(pos_boff + pos_aoff);
    uint32_t ioff = (uint32_t)(idx_boff + idx_aoff);
    uint32_t isz  = (idx_ctype == 5125) ? 4u : ((idx_ctype == 5121) ? 1u : 2u);
    if (poff + (uint32_t)pos_cnt * 12u > bhdr[0] || ioff + (uint32_t)idx_cnt * isz > bhdr[0]) {
        free(json); free(bin);
        return false;
    }

    float *verts = (float *)malloc((size_t)pos_cnt * 3 * sizeof(float));
    int *indices = (int *)malloc((size_t)idx_cnt * sizeof(int));
    memcpy(verts, bin + poff, (size_t)pos_cnt * 3 * sizeof(float));
    for (int i = 0; i < idx_cnt; i++) {
        if (idx_ctype == 5125) {
            uint32_t v; memcpy(&v, bin + ioff + (size_t)i * 4, 4);
            indices[i] = (int)v;
        } else if (idx_ctype == 5121) {
            indices[i] = (int)bin[ioff + (size_t)i];
        } else {
            uint16_t v; memcpy(&v, bin + ioff + (size_t)i * 2, 2);
            indices[i] = (int)v;
        }
    }
    free(json);
    free(bin);

    out->positions  = verts;
    out->indices    = indices;
    out->vert_count = pos_cnt;
    out->tri_count  = idx_cnt / 3;
    sdf_build_mesh_bvh(out->positions, out->indices, out->vert_count, out->tri_count,
                       out->bmin, out->bmax, out->bvh_nodes, &out->bvh_node_count);
    return true;
}

static const CpuCachedMesh *get_cpu_file_mesh(const char *path) {
    if (!path || !path[0]) return NULL;
    for (int i = 0; i < g_cpu_mesh_count; i++) {
        if (strcmp(g_cpu_meshes[i].path, path) == 0) {
            return g_cpu_meshes[i].loaded ? &g_cpu_meshes[i] : NULL;
        }
    }
    if (g_cpu_mesh_count >= CPU_MESH_CACHE_MAX) return NULL;
    CpuCachedMesh *slot = &g_cpu_meshes[g_cpu_mesh_count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->path, sizeof(slot->path), "%s", path);
    slot->tried = true;
    if (ends_with_ci(path, ".glb")) slot->loaded = load_cpu_glb(path, slot);
    else                            slot->loaded = load_cpu_obj(path, slot);
    return slot->loaded ? slot : NULL;
}

static bool ray_aabb_hit(float ox, float oy, float oz,
                         float dx, float dy, float dz,
                         float max_t, const float bmin[3], const float bmax[3]) {
    float tmin = 0.0f, tmax = max_t;
    float o[3] = {ox, oy, oz};
    float d[3] = {dx, dy, dz};
    for (int k = 0; k < 3; k++) {
        if (fabsf(d[k]) < 1e-8f) {
            if (o[k] < bmin[k] || o[k] > bmax[k]) return false;
        } else {
            float inv = 1.0f / d[k];
            float t0 = (bmin[k] - o[k]) * inv;
            float t1 = (bmax[k] - o[k]) * inv;
            if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
            if (t0 > tmin) tmin = t0;
            if (t1 < tmax) tmax = t1;
            if (tmax < tmin) return false;
        }
    }
    return tmax >= 0.0f;
}

static void raycast_tri_range(const float *positions, const int *indices,
                              int vert_count, int tri_start, int tri_count,
                              float ox, float oy, float oz,
                              float dx, float dy, float dz,
                              float *best_t, bool *hit, float best_nor[3]) {
    for (int t_idx = 0; t_idx < tri_count; t_idx++) {
        int i = tri_start + t_idx;
        int i0 = indices[i * 3 + 0];
        int i1 = indices[i * 3 + 1];
        int i2 = indices[i * 3 + 2];
        if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vert_count || i1 >= vert_count || i2 >= vert_count) continue;
        const float *v0 = &positions[i0 * 3];
        const float *v1 = &positions[i1 * 3];
        const float *v2 = &positions[i2 * 3];

        float e1x = v1[0] - v0[0], e1y = v1[1] - v0[1], e1z = v1[2] - v0[2];
        float e2x = v2[0] - v0[0], e2y = v2[1] - v0[1], e2z = v2[2] - v0[2];
        float px = dy * e2z - dz * e2y;
        float py = dz * e2x - dx * e2z;
        float pz = dx * e2y - dy * e2x;
        float det = e1x * px + e1y * py + e1z * pz;
        if (fabsf(det) < 1e-8f) continue;

        float inv_det = 1.0f / det;
        float tx = ox - v0[0], ty = oy - v0[1], tz = oz - v0[2];
        float u = (tx * px + ty * py + tz * pz) * inv_det;
        if (u < 0.0f || u > 1.0f) continue;

        float qx = ty * e1z - tz * e1y;
        float qy = tz * e1x - tx * e1z;
        float qz = tx * e1y - ty * e1x;
        float v = (dx * qx + dy * qy + dz * qz) * inv_det;
        if (v < 0.0f || u + v > 1.0f) continue;

        float t = (e2x * qx + e2y * qy + e2z * qz) * inv_det;
        if (t > 1e-4f && t < *best_t) {
            *best_t = t;
            *hit = true;
            float nx = e1y * e2z - e1z * e2y;
            float ny = e1z * e2x - e1x * e2z;
            float nz = e1x * e2y - e1y * e2x;
            float nl = len3f(nx, ny, nz);
            if (nl > 1e-8f) { nx /= nl; ny /= nl; nz /= nl; }
            else            { nx = 0.0f; ny = 1.0f; nz = 0.0f; }
            if (nx * dx + ny * dy + nz * dz > 0.0f) { nx = -nx; ny = -ny; nz = -nz; }
            best_nor[0] = nx; best_nor[1] = ny; best_nor[2] = nz;
        }
    }
}

/* Exact Moller-Trumbore ray-triangle intersection accelerated by 31-node BVH */
static bool raycast_triangles_local(const float *positions, const int *indices,
                                    int vert_count, int tri_count,
                                    const float *opt_bmin, const float *opt_bmax,
                                    const MeshBvhNode *bvh_nodes, int bvh_node_count,
                                    float ox, float oy, float oz,
                                    float dx, float dy, float dz,
                                    float max_t, float *out_t, float out_nor[3]) {
    if (!positions || !indices || vert_count <= 0 || tri_count <= 0) return false;
    if (opt_bmin && opt_bmax && !ray_aabb_hit(ox, oy, oz, dx, dy, dz, max_t, opt_bmin, opt_bmax)) {
        return false;
    }
    float best_t = max_t;
    bool hit = false;
    float bnor[3] = {0.0f, 1.0f, 0.0f};

    if (bvh_nodes && bvh_node_count > 0) {
        int stack[MESH_BVH_MAX_NODES];
        int sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            int nid = stack[--sp];
            const MeshBvhNode *nd = &bvh_nodes[nid];
            if (!ray_aabb_hit(ox, oy, oz, dx, dy, dz, best_t, nd->bmin, nd->bmax)) continue;
            if (nd->left < 0) {
                raycast_tri_range(positions, indices, vert_count, nd->tri_start, nd->tri_count,
                                  ox, oy, oz, dx, dy, dz, &best_t, &hit, bnor);
            } else {
                if (nd->right >= 0 && sp < MESH_BVH_MAX_NODES) stack[sp++] = nd->right;
                if (sp < MESH_BVH_MAX_NODES) stack[sp++] = nd->left;
            }
        }
    } else {
        raycast_tri_range(positions, indices, vert_count, 0, tri_count,
                          ox, oy, oz, dx, dy, dz, &best_t, &hit, bnor);
    }

    if (hit) {
        *out_t = best_t;
        out_nor[0] = bnor[0]; out_nor[1] = bnor[1]; out_nor[2] = bnor[2];
    }
    return hit;
}

static bool resolve_mesh_buffers(const SceneIR *s, const char *name_or_path,
                                 const float **out_pos, const int **out_idx,
                                 int *out_vc, int *out_tc,
                                 const float **out_bmin, const float **out_bmax,
                                 const MeshBvhNode **out_bvh, int *out_bvh_cnt) {
    if (!name_or_path || !name_or_path[0]) return false;
    if (s && s->baked_meshes) {
        for (int b = 0; b < s->baked_meshes->count; b++) {
            const BakedMeshAsset *a = &s->baked_meshes->items[b];
            if (strcmp(a->name, name_or_path) == 0 && a->vert_count > 0 && a->tri_count > 0) {
                *out_pos = a->positions;
                *out_idx = a->indices;
                *out_vc  = a->vert_count;
                *out_tc  = a->tri_count;
                *out_bmin = a->bmin;
                *out_bmax = a->bmax;
                *out_bvh  = a->bvh_nodes;
                *out_bvh_cnt = a->bvh_node_count;
                return true;
            }
        }
    }
    const CpuCachedMesh *cm = get_cpu_file_mesh(name_or_path);
    if (cm) {
        *out_pos = cm->positions;
        *out_idx = cm->indices;
        *out_vc  = cm->vert_count;
        *out_tc  = cm->tri_count;
        *out_bmin = cm->bmin;
        *out_bmax = cm->bmax;
        *out_bvh  = cm->bvh_nodes;
        *out_bvh_cnt = cm->bvh_node_count;
        return true;
    }
    return false;
}

bool sdf_mesh_raycast_named(const SceneIR *s, const char *name_or_path,
                            float ox, float oy, float oz,
                            float dx, float dy, float dz,
                            float max_dist,
                            const float opt_pos[3], float scale,
                            float *out_t, float out_hit[3], float out_nor[3]) {
    float dlen = len3f(dx, dy, dz);
    if (dlen < 1e-6f) return false;
    dx /= dlen; dy /= dlen; dz /= dlen;
    if (max_dist <= 0.0f) max_dist = 45.0f;
    if (scale <= 1e-5f) scale = 1.0f;

    const float *pos = NULL, *bmin = NULL, *bmax = NULL;
    const int *idx = NULL;
    const MeshBvhNode *bvh = NULL;
    int vc = 0, tc = 0, bvh_cnt = 0;
    if (!resolve_mesh_buffers(s, name_or_path, &pos, &idx, &vc, &tc, &bmin, &bmax, &bvh, &bvh_cnt)) {
        return false;
    }

    float px = opt_pos ? opt_pos[0] : 0.0f;
    float py = opt_pos ? opt_pos[1] : 0.0f;
    float pz = opt_pos ? opt_pos[2] : 0.0f;
    float lox = (ox - px) / scale;
    float loy = (oy - py) / scale;
    float loz = (oz - pz) / scale;
    float local_t = 0.0f, lnor[3] = {0, 1, 0};
    if (!raycast_triangles_local(pos, idx, vc, tc, bmin, bmax, bvh, bvh_cnt,
                                 lox, loy, loz, dx, dy, dz,
                                 max_dist / scale, &local_t, lnor)) {
        return false;
    }

    float wt = local_t * scale;
    if (out_t) *out_t = wt;
    if (out_hit) {
        out_hit[0] = ox + dx * wt;
        out_hit[1] = oy + dy * wt;
        out_hit[2] = oz + dz * wt;
    }
    if (out_nor) {
        out_nor[0] = lnor[0];
        out_nor[1] = lnor[1];
        out_nor[2] = lnor[2];
    }
    return true;
}

bool sdf_mesh_raycast_scene(const SceneIR *s,
                            float ox, float oy, float oz,
                            float dx, float dy, float dz,
                            float max_dist,
                            float *out_t, float out_hit[3], float out_nor[3],
                            int *out_model_idx, int *out_actor) {
    float dlen = len3f(dx, dy, dz);
    if (dlen < 1e-6f || !s || s->model_count <= 0) return false;
    dx /= dlen; dy /= dlen; dz /= dlen;
    if (max_dist <= 0.0f) max_dist = 45.0f;

    float best_t = max_dist;
    bool hit = false;
    float best_nor[3] = {0, 1, 0};
    int best_idx = -1, best_actor = 0;

    for (int i = 0; i < s->model_count; i++) {
        const PrimModel *md = &s->models[i];
        float sc = (md->scale > 1e-5f) ? md->scale : 1.0f;
        const float *pos = NULL, *bmin = NULL, *bmax = NULL;
        const int *idx = NULL;
        const MeshBvhNode *bvh = NULL;
        int vc = 0, tc = 0, bvh_cnt = 0;
        if (!resolve_mesh_buffers(s, md->path, &pos, &idx, &vc, &tc, &bmin, &bmax, &bvh, &bvh_cnt)) continue;

        /* Orthonormal basis matching renderer.c: rgt = normalize(cross(up, fwd)), negated when mirror_x */
        float rx = md->uy * md->fz - md->uz * md->fy;
        float ry = md->uz * md->fx - md->ux * md->fz;
        float rz = md->ux * md->fy - md->uy * md->fx;
        float rl = len3f(rx, ry, rz);
        if (rl > 1e-6f) { rx /= rl; ry /= rl; rz /= rl; }
        else            { rx = 1.0f; ry = 0.0f; rz = 0.0f; }
        if (md->mirror_x) { rx = -rx; ry = -ry; rz = -rz; }

        float qx = ox - md->px, qy = oy - md->py, qz = oz - md->pz;
        float lox = (qx * rx + qy * ry + qz * rz) / sc;
        float loy = (qx * md->ux + qy * md->uy + qz * md->uz) / sc;
        float loz = (qx * md->fx + qy * md->fy + qz * md->fz) / sc;
        float ldx = dx * rx + dy * ry + dz * rz;
        float ldy = dx * md->ux + dy * md->uy + dz * md->uz;
        float ldz = dx * md->fx + dy * md->fy + dz * md->fz;

        float local_t = 0.0f, lnor[3] = {0, 1, 0};
        if (raycast_triangles_local(pos, idx, vc, tc, bmin, bmax, bvh, bvh_cnt,
                                    lox, loy, loz, ldx, ldy, ldz,
                                    best_t / sc, &local_t, lnor)) {
            float wt = local_t * sc;
            if (wt < best_t) {
                best_t = wt;
                hit = true;
                float wnx = rx * lnor[0] + md->ux * lnor[1] + md->fx * lnor[2];
                float wny = ry * lnor[0] + md->uy * lnor[1] + md->fy * lnor[2];
                float wnz = rz * lnor[0] + md->uz * lnor[1] + md->fz * lnor[2];
                float wnl = len3f(wnx, wny, wnz);
                if (wnl > 1e-6f) { wnx /= wnl; wny /= wnl; wnz /= wnl; }
                best_nor[0] = wnx; best_nor[1] = wny; best_nor[2] = wnz;
                best_idx = i;
                best_actor = md->actor_id;
            }
        }
    }

    if (hit) {
        if (out_t) *out_t = best_t;
        if (out_hit) {
            out_hit[0] = ox + dx * best_t;
            out_hit[1] = oy + dy * best_t;
            out_hit[2] = oz + dz * best_t;
        }
        if (out_nor) {
            out_nor[0] = best_nor[0];
            out_nor[1] = best_nor[1];
            out_nor[2] = best_nor[2];
        }
        if (out_model_idx) *out_model_idx = best_idx;
        if (out_actor) *out_actor = best_actor;
    }
    return hit;
}

bool sdf_export_mesh(const SceneIR *s, const char *path, int res,
                     const float *opt_min, const float *opt_max,
                     int *out_verts, int *out_tris) {
    if (!s || !path || !path[0]) return false;
    float bmin[3], bmax[3];
    if (opt_min && opt_max) {
        memcpy(bmin, opt_min, 3 * sizeof(float));
        memcpy(bmax, opt_max, 3 * sizeof(float));
    } else {
        sdf_scene_bounds(s, bmin, bmax, 0.35f);
    }

    SdfMesh m = sdf_mesh_extract(s, bmin, bmax, res > 0 ? res : 48);
    if (out_verts) *out_verts = m.vert_count;
    if (out_tris)  *out_tris  = m.tri_count;
    if (m.vert_count <= 0 || m.tri_count <= 0) {
        sdf_mesh_free(&m);
        return false;
    }

    bool ok = sdf_export_mesh_data(&m, path);
    sdf_mesh_free(&m);
    return ok;
}

/* ============================================================================
 *  Exact 2D CPU SDF Evaluator & Queries (matching FRAG_SCENE_2D + 2D Domain)
 * ============================================================================ */

static float sd_segment_2d(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = (denom > 1e-6f) ? clampf((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    return len2f(pax - bax * h, pay - bay * h);
}

static float sd_box_2d(float px, float py, float bx, float by) {
    float dx = fabsf(px) - bx;
    float dy = fabsf(py) - by;
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float m = fmaxf(dx, dy);
    return len2f(ox, oy) + (m < 0.0f ? m : 0.0f);
}

static void transform_2d_domain(const Prim2D *pr, float px, float py, float cx, float cy,
                                float *out_x, float *out_y, float *out_min_sc) {
    float lx = px - cx;
    float ly = py - cy;
    if (pr->dom_flags & 8) lx = -lx;
    if (pr->dom_flags & 1) lx = fabsf(lx);
    if (pr->dom_flags & 2) ly = fabsf(ly);
    if (pr->rep_radial >= 2.0f) {
        float an = (float)(2.0 * M_PI) / pr->rep_radial;
        float rlen = len2f(lx, ly);
        float ang = (rlen > 1e-6f) ? atan2f(ly, lx) : 0.0f;
        float bn = glsl_modf(ang + 0.5f * an, an) - 0.5f * an;
        lx = rlen * cosf(bn) - pr->radial_r;
        ly = rlen * sinf(bn);
    }
    lx = repeat_axis(lx, pr->rep_x, pr->rep_cx);
    ly = repeat_axis(ly, pr->rep_y, pr->rep_cy);
    float sx = (pr->scale_x > 0.001f) ? pr->scale_x : 1.0f;
    float sy = (pr->scale_y > 0.001f) ? pr->scale_y : 1.0f;
    *out_x = cx + lx / sx;
    *out_y = cy + ly / sy;
    *out_min_sc = fminf(sx, sy);
}

static bool prim2d_aabb(const Prim2D *pr, float *cx, float *cy, float *hx, float *hy) {
    if (!pr || pr->op_type >= OP3D_GROUP_PUSH) return false;
    if ((pr->rep_x > 0.001f && pr->rep_cx < 0.5f) ||
        (pr->rep_y > 0.001f && pr->rep_cy < 0.5f)) {
        return false;
    }
    float minx = 0, maxx = 0, miny = 0, maxy = 0;
    if (pr->type == PRIM2D_SEGMENT) {
        minx = fminf(pr->x0, pr->x1) - pr->radius;
        maxx = fmaxf(pr->x0, pr->x1) + pr->radius;
        miny = fminf(pr->y0, pr->y1) - pr->radius;
        maxy = fmaxf(pr->y0, pr->y1) + pr->radius;
    } else if (pr->type == PRIM2D_CIRCLE) {
        minx = pr->x0 - pr->radius; maxx = pr->x0 + pr->radius;
        miny = pr->y0 - pr->radius; maxy = pr->y0 + pr->radius;
    } else if (pr->type == PRIM2D_RECT) {
        float cs = fabsf(cosf(pr->radius)), sn = fabsf(sinf(pr->radius));
        float rx = cs * pr->x2 + sn * pr->y2 + pr->round_r;
        float ry = sn * pr->x2 + cs * pr->y2 + pr->round_r;
        minx = pr->x0 - rx; maxx = pr->x0 + rx;
        miny = pr->y0 - ry; maxy = pr->y0 + ry;
    } else if (pr->type == PRIM2D_TRIANGLE) {
        minx = fminf(pr->x0, fminf(pr->x1, pr->x2));
        maxx = fmaxf(pr->x0, fmaxf(pr->x1, pr->x2));
        miny = fminf(pr->y0, fminf(pr->y1, pr->y2));
        maxy = fmaxf(pr->y0, fmaxf(pr->y1, pr->y2));
    } else {
        return false;
    }

    float ocx = 0.5f * (minx + maxx);
    float ocy = 0.5f * (miny + maxy);
    float ohx = 0.5f * (maxx - minx);
    float ohy = 0.5f * (maxy - miny);

    float sx = (pr->scale_x > 0.001f) ? pr->scale_x : 1.0f;
    float sy = (pr->scale_y > 0.001f) ? pr->scale_y : 1.0f;
    ohx *= sx; ohy *= sy;

    if (pr->rep_x > 0.001f && pr->rep_cx >= 1.0f) ohx += 0.5f * (pr->rep_cx - 1.0f) * pr->rep_x;
    if (pr->rep_y > 0.001f && pr->rep_cy >= 1.0f) ohy += 0.5f * (pr->rep_cy - 1.0f) * pr->rep_y;
    if (pr->rep_radial >= 2.0f) {
        float rr = len2f(ohx + fabsf(pr->radial_r), ohy);
        ohx = rr; ohy = rr;
    }
    if (pr->dom_flags & 1) { ohx += fabsf(ocx); ocx = 0.0f; }
    if (pr->dom_flags & 2) { ohy += fabsf(ocy); ocy = 0.0f; }

    float glow_pad = (pr->glow > 0.01f) ? ((3.0f + pr->glow * 18.0f) * 5.2f) : 2.0f;
    *cx = ocx;
    *cy = ocy;
    *hx = ohx + glow_pad + pr->smooth_k;
    *hy = ohy + glow_pad + pr->smooth_k;
    return true;
}

bool sdf_group2d_bounding_box(const SceneIR *s, int start, int end,
                              float *cx, float *cy, float *hx, float *hy) {
    if (!s || start < 0 || end <= start || end > s->prim2d_count) return false;
    float bminx = 1e9f, bminy = 1e9f, bmaxx = -1e9f, bmaxy = -1e9f;
    bool any = false;
    for (int i = start; i < end; i++) {
        const Prim2D *pr = &s->prims2d[i];
        if (pr->op_type >= OP3D_GROUP_PUSH ||
            pr->op_type == OP3D_CARVE || pr->op_type == OP3D_SMOOTH_CARVE ||
            pr->op_type == OP3D_PAINT) {
            continue;
        }
        float pcx, pcy, phx, phy;
        if (!prim2d_aabb(pr, &pcx, &pcy, &phx, &phy)) return false;
        if (pcx - phx < bminx) bminx = pcx - phx;
        if (pcy - phy < bminy) bminy = pcy - phy;
        if (pcx + phx > bmaxx) bmaxx = pcx + phx;
        if (pcy + phy > bmaxy) bmaxy = pcy + phy;
        any = true;
    }
    if (!any) return false;
    *cx = 0.5f * (bminx + bmaxx);
    *cy = 0.5f * (bminy + bmaxy);
    *hx = 0.5f * (bmaxx - bminx) + 2.0f;
    *hy = 0.5f * (bmaxy - bminy) + 2.0f;
    return true;
}

static CpuHit sdf_eval_scene2d(const SceneIR *s, float px, float py, int mask, bool want_color) {
    CpuHit res = make_empty_hit();
    if (!s || s->prim2d_count <= 0) return res;

    CpuHit stk[4];
    int sp = 0;

    for (int i = 0; i < s->prim2d_count; i++) {
        const Prim2D *pr = &s->prims2d[i];
        int op = pr->op_type;

        if (op == OP3D_GROUP_PUSH) {
            if (sp < 4) {
                stk[sp++] = res;
                res = make_empty_hit();
            }
            continue;
        }
        if (op == OP3D_SHELL) {
            if (sp > 0 && res.d < 1e4f) {
                float half_t = fmaxf(pr->radius * 0.5f, 0.25f);
                res.d = fabsf(res.d + half_t) - half_t;
            }
            continue;
        }
        if (op == OP3D_GROUP_POP) {
            if (sp > 0) {
                CpuHit parent = stk[--sp];
                if (res.d < 1e4f) res = combine_hit(parent, res, pr->type, pr->smooth_k);
                else res = parent;
            }
            continue;
        }
        if (op == OP3D_PAINT && !want_color) continue;
        if (mask != 0 && (pr->tag & mask) == 0) continue;

        float cx = pr->x0, cy = pr->y0;
        if (pr->type == PRIM2D_SEGMENT) {
            cx = 0.5f * (pr->x0 + pr->x1);
            cy = 0.5f * (pr->y0 + pr->y1);
        } else if (pr->type == PRIM2D_TRIANGLE) {
            cx = (pr->x0 + pr->x1 + pr->x2) * (1.0f / 3.0f);
            cy = (pr->y0 + pr->y1 + pr->y2) * (1.0f / 3.0f);
        }
        bool has_dom = (pr->dom_flags != 0 || pr->rep_radial >= 2.0f ||
                        pr->rep_x > 0.001f || pr->rep_y > 0.001f ||
                        (pr->scale_x > 0.001f && fabsf(pr->scale_x - 1.0f) > 1e-3f) ||
                        (pr->scale_y > 0.001f && fabsf(pr->scale_y - 1.0f) > 1e-3f));
        float qx = px, qy = py, min_sc = 1.0f;
        if (has_dom) {
            float ocx = (pr->dom_flags & 3) ? 0.0f : cx;
            float ocy = (pr->dom_flags & 3) ? 0.0f : cy;
            transform_2d_domain(pr, px, py, ocx, ocy, &qx, &qy, &min_sc);
        }

        float d = 1e5f;
        if (pr->type == PRIM2D_SEGMENT) {
            d = sd_segment_2d(qx, qy, pr->x0, pr->y0, pr->x1, pr->y1) - pr->radius;
        } else if (pr->type == PRIM2D_CIRCLE) {
            d = len2f(qx - pr->x0, qy - pr->y0) - pr->radius;
        } else if (pr->type == PRIM2D_RECT) {
            float rx = qx - pr->x0, ry = qy - pr->y0;
            float cs = cosf(pr->radius), sn = sinf(pr->radius);
            float lx = rx * cs - ry * sn;
            float ly = rx * sn + ry * cs;
            d = sd_box_2d(lx, ly, fmaxf(pr->x2 - pr->round_r, 0.001f), fmaxf(pr->y2 - pr->round_r, 0.001f)) - pr->round_r;
        } else if (pr->type == PRIM2D_TRIANGLE) {
            d = sd_triangle_2d(qx, qy, pr->x0, pr->y0, pr->x1, pr->y1, pr->x2, pr->y2);
        }
        d *= min_sc;

        CpuHit prim = {d, pr->r, pr->g, pr->b, pr->tag, pr->actor_id};
        res = combine_hit(res, prim, op, pr->smooth_k);
    }

    while (sp > 0) {
        CpuHit parent = stk[--sp];
        if (res.d < 1e4f) res = combine_hit(parent, res, OP3D_UNION, 0.0f);
        else res = parent;
    }
    return res;
}

float sdf_scene2d_dist_masked(const SceneIR *s, float x, float y, int mask) {
    return sdf_eval_scene2d(s, x, y, mask, false).d;
}

void sdf_scene2d_normal_masked(const SceneIR *s, float x, float y, int mask,
                               float *nx, float *ny) {
    const float e = 0.05f;
    float gx = sdf_scene2d_dist_masked(s, x + e, y, mask) - sdf_scene2d_dist_masked(s, x - e, y, mask);
    float gy = sdf_scene2d_dist_masked(s, x, y + e, mask) - sdf_scene2d_dist_masked(s, x, y - e, mask);
    float l = len2f(gx, gy);
    if (l > 1e-6f) { *nx = gx / l; *ny = gy / l; }
    else           { *nx = 0.0f;   *ny = 1.0f; }
}

SdfQueryResult sdf_scene2d_query(const SceneIR *s, float x, float y, int mask) {
    CpuHit h = sdf_eval_scene2d(s, x, y, mask, true);
    SdfQueryResult q = {0};
    q.dist = h.d;
    q.r = h.r; q.g = h.g; q.b = h.b;
    q.tag = h.tag;
    q.actor_id = h.actor_id;
    sdf_scene2d_normal_masked(s, x, y, mask, &q.nx, &q.ny);
    q.nz = 0.0f;
    return q;
}

bool sdf_scene2d_raycast_masked(const SceneIR *s,
                                float ox, float oy,
                                float dx, float dy,
                                float max_dist, int mask,
                                float *out_t,
                                float out_hit[2],
                                float out_nor[2],
                                int *out_tag,
                                int *out_actor) {
    float dl = len2f(dx, dy);
    if (dl < 1e-6f || !s || s->prim2d_count <= 0) return false;
    dx /= dl; dy /= dl;
    if (max_dist <= 0.0f) max_dist = 2000.0f;

    float t = 0.0f;
    for (int i = 0; i < 128; i++) {
        float px = ox + dx * t;
        float py = oy + dy * t;
        CpuHit h = sdf_eval_scene2d(s, px, py, mask, false);
        if (h.d < 0.05f) {
            if (out_t) *out_t = t;
            if (out_hit) { out_hit[0] = px; out_hit[1] = py; }
            if (out_nor) sdf_scene2d_normal_masked(s, px, py, mask, &out_nor[0], &out_nor[1]);
            if (out_tag) *out_tag = h.tag;
            if (out_actor) *out_actor = h.actor_id;
            return true;
        }
        t += h.d;
        if (t > max_dist) break;
    }
    return false;
}

/* ============================================================================
 *  Deterministic 3D Value Noise & FBM (Exact Mirror of Shader vnoise3 / fbm3)
 * ============================================================================ */

static float hash31_cpu(float px, float py, float pz) {
    float x = px * 0.1031f; x -= floorf(x);
    float y = py * 0.1031f; y -= floorf(y);
    float z = pz * 0.1031f; z -= floorf(z);
    float d = x * (y + 33.33f) + y * (z + 33.33f) + z * (x + 33.33f);
    x += d; y += d; z += d;
    float r = (x + y) * z;
    return r - floorf(r);
}

float sdf_vnoise3(float x, float y, float z) {
    float ix = floorf(x), iy = floorf(y), iz = floorf(z);
    float fx = x - ix, fy = y - iy, fz = z - iz;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    fz = fz * fz * (3.0f - 2.0f * fz);
    float n000 = hash31_cpu(ix,        iy,        iz);
    float n100 = hash31_cpu(ix + 1.0f, iy,        iz);
    float n010 = hash31_cpu(ix,        iy + 1.0f, iz);
    float n110 = hash31_cpu(ix + 1.0f, iy + 1.0f, iz);
    float n001 = hash31_cpu(ix,        iy,        iz + 1.0f);
    float n101 = hash31_cpu(ix + 1.0f, iy,        iz + 1.0f);
    float n011 = hash31_cpu(ix,        iy + 1.0f, iz + 1.0f);
    float n111 = hash31_cpu(ix + 1.0f, iy + 1.0f, iz + 1.0f);
    float nz0 = mixf(mixf(n000, n100, fx), mixf(n010, n110, fx), fy);
    float nz1 = mixf(mixf(n001, n101, fx), mixf(n011, n111, fx), fy);
    return mixf(nz0, nz1, fz);
}

float sdf_fbm3(float x, float y, float z, int octaves) {
    if (octaves < 1) octaves = 1;
    if (octaves > 8) octaves = 8;
    float v = 0.0f, a = 0.55f;
    for (int k = 0; k < octaves; k++) {
        v += a * sdf_vnoise3(x, y, z);
        x = x * 2.13f + 7.1f;
        y = y * 2.13f + 7.1f;
        z = z * 2.13f + 7.1f;
        a *= 0.52f;
    }
    return v;
}
