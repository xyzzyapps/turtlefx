#include "logo_lang.h"
#include "sdf_cpu.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const float DEG2RAD_F = (float)(M_PI / 180.0);

static void vm_error(LogoVM *vm, int line, const char *fmt, ...) {
    if (vm->has_error) return;
    vm->has_error = true;
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(vm->error, sizeof(vm->error), "Runtime (line %d): %.200s", line, msg);
}

static bool seq(const char *a, const char *b) {
    return strcmp(a, b) == 0;
}

/* ============================================================================
 *  Defaults & Math Helpers
 * ============================================================================ */

void logo_scene_defaults(SceneIR *s) {
    memset(s, 0, sizeof(*s));
    s->mode = RENDER_MODE_2D;
    s->retro_w = 320;
    s->retro_h = 180;
    s->palette = PALETTE_NONE;

    s->clear_r = 0.05f;
    s->clear_g = 0.06f;
    s->clear_b = 0.09f;

    s->cam2d_zoom = 1.0f;

    s->sky_top[0] = 0.06f; s->sky_top[1] = 0.09f; s->sky_top[2] = 0.16f;
    s->sky_bot[0] = 0.12f; s->sky_bot[1] = 0.11f; s->sky_bot[2] = 0.29f;
    s->sky_gradient = true;

    s->cam_pos[0] = 0.0f; s->cam_pos[1] = 4.0f; s->cam_pos[2] = 10.0f;
    s->cam_look[0] = 0.0f; s->cam_look[1] = 1.5f; s->cam_look[2] = 0.0f;
    s->cam_fov = 48.0f;

    s->light_dir[0] = -0.45f; s->light_dir[1] = -0.82f; s->light_dir[2] = -0.35f;
    s->light_color[0] = 1.0f; s->light_color[1] = 0.94f; s->light_color[2] = 0.85f;
    s->light_shadows = true;

    s->fog_near = 8.0f;
    s->fog_far = 24.0f;
}

static void turtle_reset(TurtleState *t) {
    memset(t, 0, sizeof(*t));
    t->heading = 0.0f;
    /* 3D default frame: forward = +Z, up = +Y, right = +X */
    t->fx = 0.0f; t->fy = 0.0f; t->fz = 1.0f;
    t->ux = 0.0f; t->uy = 1.0f; t->uz = 0.0f;
    t->rx = 1.0f; t->ry = 0.0f; t->rz = 0.0f;

    t->pen_down = true;
    t->color[0] = 1.0f; t->color[1] = 1.0f; t->color[2] = 1.0f; t->color[3] = 1.0f;
    t->pen_width = 2.0f;
    t->glow = 0.0f;
    t->blend = LOGO_BLEND_ALPHA;

    t->mat_type = MAT3D_MATTE;
    t->mat_param = 0.0f;
    t->metallic = 0.0f;
    t->tex_slot = -1;
    t->tex_scale = 1.0f;
    t->emissive = 0.0f;
    t->mat_custom_id = 0.0f;
    t->mat_p0 = 0.0f;
    t->mat_p1 = 0.0f;
    t->smooth_k = 0.0f;
    t->op_type = OP3D_UNION;
    t->twist_k = 0.0f;
    t->bend_k = 0.0f;
    t->rep_x = 0.0f; t->rep_y = 0.0f; t->rep_z = 0.0f;
    t->rep_cx = 0.0f; t->rep_cy = 0.0f; t->rep_cz = 0.0f;
    t->rep_radial = 0.0f;
    t->radial_r = 0.0f;
    t->dom_mirror = 0;
    t->scale_x = 1.0f; t->scale_y = 1.0f; t->scale_z = 1.0f;
    t->anchor = ANCHOR_CENTER;
    t->tag = 1;
}

static void vec3_norm(float *x, float *y, float *z) {
    float len = sqrtf((*x) * (*x) + (*y) * (*y) + (*z) * (*z));
    if (len > 1e-6f) {
        *x /= len;
        *y /= len;
        *z /= len;
    }
}

static void vec3_cross(float ax, float ay, float az,
                       float bx, float by, float bz,
                       float *ox, float *oy, float *oz) {
    *ox = ay * bz - az * by;
    *oy = az * bx - ax * bz;
    *oz = ax * by - ay * bx;
}

/* Rodrigues rotation of (vx,vy,vz) around unit axis (ax,ay,az) by rad */
static void vec3_rotate_axis(float *vx, float *vy, float *vz,
                             float ax, float ay, float az, float rad) {
    float c = cosf(rad);
    float s = sinf(rad);
    float dot = (*vx) * ax + (*vy) * ay + (*vz) * az;
    float cx, cy, cz;
    vec3_cross(ax, ay, az, *vx, *vy, *vz, &cx, &cy, &cz);
    float nx = (*vx) * c + cx * s + ax * dot * (1.0f - c);
    float ny = (*vy) * c + cy * s + ay * dot * (1.0f - c);
    float nz = (*vz) * c + cz * s + az * dot * (1.0f - c);
    *vx = nx; *vy = ny; *vz = nz;
}

static void turtle_reortho(TurtleState *t) {
    vec3_norm(&t->fx, &t->fy, &t->fz);
    /* Right-handed basis: right = cross(up, fwd), up = cross(fwd, right) */
    vec3_cross(t->ux, t->uy, t->uz, t->fx, t->fy, t->fz, &t->rx, &t->ry, &t->rz);
    vec3_norm(&t->rx, &t->ry, &t->rz);
    vec3_cross(t->fx, t->fy, t->fz, t->rx, t->ry, t->rz, &t->ux, &t->uy, &t->uz);
    vec3_norm(&t->ux, &t->uy, &t->uz);
}

static void hsl_to_rgb(float h, float s, float l, float *r, float *g, float *b) {
    h = fmodf(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    if (s > 1.0f) s *= 0.01f;
    if (l > 1.0f) l *= 0.01f;
    if (s < 0.0f) s = 0.0f;
    if (s > 1.0f) s = 1.0f;
    if (l < 0.0f) l = 0.0f;
    if (l > 1.0f) l = 1.0f;

    float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = l - c * 0.5f;
    float r1 = 0, g1 = 0, b1 = 0;
    if (h < 60)       { r1 = c; g1 = x; b1 = 0; }
    else if (h < 120) { r1 = x; g1 = c; b1 = 0; }
    else if (h < 180) { r1 = 0; g1 = c; b1 = x; }
    else if (h < 240) { r1 = 0; g1 = x; b1 = c; }
    else if (h < 300) { r1 = x; g1 = 0; b1 = c; }
    else              { r1 = c; g1 = 0; b1 = x; }
    *r = r1 + m; *g = g1 + m; *b = b1 + m;
}

static LogoVal make_num(double v) {
    LogoVal r;
    memset(&r, 0, sizeof(r));
    r.type = VAL_NUM;
    r.num = v;
    return r;
}

static LogoVal make_color(float r, float g, float b, float a) {
    LogoVal v;
    memset(&v, 0, sizeof(v));
    v.type = VAL_COLOR;
    v.vec[0] = r; v.vec[1] = g; v.vec[2] = b; v.vec[3] = a;
    return v;
}

static LogoVal make_sym(const char *s) {
    LogoVal v;
    memset(&v, 0, sizeof(v));
    v.type = VAL_SYM;
    snprintf(v.str, sizeof(v.str), "%s", s);
    return v;
}

static double val_as_num(LogoVal v) {
    return (v.type == VAL_NUM) ? v.num : 0.0;
}

static const char *val_cstr(const LogoVal *v) {
    return v->long_str ? v->long_str : v->str;
}

static LogoVal make_arena_str(LogoVM *vm, const char *txt) {
    LogoVal v;
    memset(&v, 0, sizeof(v));
    v.type = VAL_STR;
    if (!txt) txt = "";
    snprintf(v.str, sizeof(v.str), "%s", txt);
    size_t len = strlen(txt);
    if (len >= sizeof(v.str) - 1) {
        int need = (int)len + 1;
        if (vm && vm->str_arena_pos + need <= (int)sizeof(vm->str_arena)) {
            char *dst = vm->str_arena + vm->str_arena_pos;
            memcpy(dst, txt, (size_t)need);
            vm->str_arena_pos += need;
            v.long_str = dst;
        }
    }
    return v;
}

static void format_val_to_buf(const LogoVal *v, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (v->type == VAL_STR || v->type == VAL_SYM) {
        snprintf(buf, cap, "%s", val_cstr(v));
    } else if (v->type == VAL_NUM) {
        double n = v->num;
        if (fabs(n - floor(n + 0.5)) < 1e-9 && fabs(n) < 1e15) {
            snprintf(buf, cap, "%.0f", fabs(n) < 1e-12 ? 0.0 : n);
        } else {
            snprintf(buf, cap, "%.6g", n);
        }
    } else if (v->type == VAL_VEC3) {
        size_t pos = 0;
        pos += (size_t)snprintf(buf + pos, cap - pos, "[");
        for (int i = 0; i < v->list_len && pos + 8 < cap; i++) {
            pos += (size_t)snprintf(buf + pos, cap - pos, "%s%.4g", (i > 0) ? ", " : "", v->vec[i]);
        }
        if (pos + 2 < cap) snprintf(buf + pos, cap - pos, "]");
    } else if (v->type == VAL_COLOR) {
        snprintf(buf, cap, "#%02x%02x%02x",
                 (int)(fminf(fmaxf(v->vec[0], 0.0f), 1.0f) * 255.0f + 0.5f),
                 (int)(fminf(fmaxf(v->vec[1], 0.0f), 1.0f) * 255.0f + 0.5f),
                 (int)(fminf(fmaxf(v->vec[2], 0.0f), 1.0f) * 255.0f + 0.5f));
    } else {
        buf[0] = '\0';
    }
}

static bool val_truthy(LogoVal v) {
    if (v.type == VAL_NUM) return fabs(v.num) > 1e-9;
    if (v.type == VAL_SYM) return !seq(v.str, "off") && !seq(v.str, "false") && !seq(v.str, "none");
    if (v.type == VAL_STR) return val_cstr(&v)[0] != '\0';
    return true;
}

static PaletteKind parse_palette_sym(const char *name) {
    if (seq(name, "pico8"))   return PALETTE_PICO8;
    if (seq(name, "gameboy") || seq(name, "gb")) return PALETTE_GAMEBOY;
    if (seq(name, "cga"))     return PALETTE_CGA;
    if (seq(name, "sunset"))  return PALETTE_SUNSET;
    return PALETTE_NONE;
}

static int parse_anchor_sym(const char *name, int fallback) {
    if (!name || !name[0]) return fallback;
    if (seq(name, "bottom") || seq(name, "ground") || seq(name, "base")) return ANCHOR_BOTTOM;
    if (seq(name, "top")) return ANCHOR_TOP;
    if (seq(name, "center") || seq(name, "middle")) return ANCHOR_CENTER;
    return fallback;
}

static void apply_anchor_offset(Prim3D *p, int anchor, float half_h) {
    if (anchor == ANCHOR_BOTTOM) {
        p->px += p->ux * half_h;
        p->py += p->uy * half_h;
        p->pz += p->uz * half_h;
    } else if (anchor == ANCHOR_TOP) {
        p->px -= p->ux * half_h;
        p->py -= p->uy * half_h;
        p->pz -= p->uz * half_h;
    }
}

static void profile_push_pt(LogoVM *vm, float x, float y) {
    if (vm->prof_count > 0) {
        float dx = x - vm->prof_x[vm->prof_count - 1];
        float dy = y - vm->prof_y[vm->prof_count - 1];
        if (dx * dx + dy * dy < 1e-8f) return;
    }
    if (vm->prof_count < LOGO_MAX_PROFILE_PTS) {
        vm->prof_x[vm->prof_count] = x;
        vm->prof_y[vm->prof_count] = y;
        vm->prof_count++;
    }
}

static int register_mat_texture(LogoVM *vm, const char *txt) {
    if (!txt || !txt[0]) return -1;
    bool is_inline = (strchr(txt, '\n') != NULL);
    for (int i = 0; i < vm->scene.mat_texture_count; i++) {
        const MatTextureDesc *d = &vm->scene.mat_textures[i];
        if (is_inline) {
            if (d->inline_art && (d->inline_art == txt || strcmp(d->inline_art, txt) == 0)) return i;
        } else {
            if (!d->inline_art && strcmp(d->path, txt) == 0) return i;
        }
    }
    if (vm->scene.mat_texture_count >= SCENE_MAX_MAT_TEXTURES) return -1;
    int slot = vm->scene.mat_texture_count++;
    MatTextureDesc *d = &vm->scene.mat_textures[slot];
    memset(d, 0, sizeof(*d));
    if (is_inline) {
        d->inline_art = txt;
    } else {
        snprintf(d->path, sizeof(d->path), "%s", txt);
    }
    return slot;
}

static uint64_t fnv1a_bytes(const void *data, size_t len, uint64_t seed) {
    uint64_t h = seed;
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static BakedMeshAsset *find_baked_mesh(LogoVM *vm, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < vm->baked_meshes.count; i++) {
        if (strcmp(vm->baked_meshes.items[i].name, name) == 0) {
            return &vm->baked_meshes.items[i];
        }
    }
    return NULL;
}

static void free_baked_mesh_asset(BakedMeshAsset *a) {
    free(a->positions); a->positions = NULL;
    free(a->normals);   a->normals = NULL;
    free(a->colors);    a->colors = NULL;
    free(a->indices);   a->indices = NULL;
    a->vert_count = 0;
    a->tri_count = 0;
}

void logo_vm_free(LogoVM *vm) {
    if (!vm) return;
    for (int i = 0; i < vm->baked_meshes.count; i++) {
        free_baked_mesh_asset(&vm->baked_meshes.items[i]);
    }
    vm->baked_meshes.count = 0;
    for (int i = 0; i < vm->buffers.count; i++) {
        free(vm->buffers.items[i].scene);
        vm->buffers.items[i].scene = NULL;
    }
    vm->buffers.count = 0;
    free(vm->scratch_scene);
    vm->scratch_scene = NULL;
    vm->scratch_in_use = false;
}

/* ============================================================================
 *  Variables & Actor Helpers
 * ============================================================================ */

static int find_actor_def(LogoVM *vm, const char *name) {
    for (int i = 0; i < vm->actor_def_count; i++) {
        if (seq(vm->actor_defs[i]->as.actor_def_stmt.name, name)) return i;
    }
    return -1;
}

static int find_actor_by_handle(LogoVM *vm, uint32_t handle) {
    if (handle == 0) return -1;
    for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
        if (vm->actors[i].alive && !vm->actors[i].pending_despawn && vm->actors[i].handle == handle) {
            return i;
        }
    }
    return -1;
}

static Stmt *find_actor_handler(Stmt *def, const char *msg_name) {
    for (int i = 0; i < def->as.actor_def_stmt.handlers.count; i++) {
        Stmt *h = def->as.actor_def_stmt.handlers.items[i];
        if (h->kind == STMT_ON_MSG && seq(h->as.on_msg_stmt.msg_name, msg_name)) return h;
    }
    return NULL;
}

static LogoVar *find_var(LogoVM *vm, const char *name) {
    int base = (vm->call_depth > 0) ? vm->frame_base[vm->call_depth - 1] : 0;
    for (int i = vm->local_count - 1; i >= base; i--) {
        if (seq(vm->locals[i].name, name)) return &vm->locals[i];
    }
    if (vm->current_actor >= 0) {
        ActorInstance *a = &vm->actors[vm->current_actor];
        for (int i = 0; i < a->field_count; i++) {
            if (seq(a->fields[i].name, name)) return &a->fields[i];
        }
    }
    if (vm->spawner_actor >= 0) {
        ActorInstance *sp = &vm->actors[vm->spawner_actor];
        for (int i = 0; i < sp->field_count; i++) {
            if (seq(sp->fields[i].name, name)) return &sp->fields[i];
        }
    }
    for (int i = vm->global_count - 1; i >= 0; i--) {
        if (seq(vm->globals[i].name, name)) return &vm->globals[i];
    }
    return NULL;
}

static void declare_var(LogoVM *vm, const char *name, LogoVal val, bool force_local) {
    if (force_local || vm->call_depth > 0) {
        int base = (vm->call_depth > 0) ? vm->frame_base[vm->call_depth - 1] : 0;
        for (int i = vm->local_count - 1; i >= base; i--) {
            if (seq(vm->locals[i].name, name)) {
                vm->locals[i].val = val;
                return;
            }
        }
        if (vm->local_count < LOGO_MAX_VARS) {
            strcpy(vm->locals[vm->local_count].name, name);
            vm->locals[vm->local_count].val = val;
            vm->local_count++;
        }
    } else {
        for (int i = 0; i < vm->global_count; i++) {
            if (seq(vm->globals[i].name, name)) {
                vm->globals[i].val = val;
                return;
            }
        }
        if (vm->global_count < LOGO_MAX_VARS) {
            strcpy(vm->globals[vm->global_count].name, name);
            vm->globals[vm->global_count].val = val;
            vm->global_count++;
        }
    }
}

/* ============================================================================
 *  2D / 3D Primitive Emission + Ear-Clipping Polygon Triangulator
 * ============================================================================ */

static void stamp_current_actor(const LogoVM *vm, int *out_id, char out_name[24]) {
    if (vm->current_actor >= 0 && vm->current_actor < LOGO_MAX_ACTORS_LIVE) {
        const ActorInstance *act = &vm->actors[vm->current_actor];
        *out_id = (int)act->handle;
        const char *nm = vm->actor_defs[act->def_index]->as.actor_def_stmt.name;
        snprintf(out_name, 24, "%.23s", nm);
    } else {
        *out_id = 0;
        out_name[0] = '\0';
    }
}

static void emit_prim2d(LogoVM *vm, Prim2D p) {
    if (vm->scene.prim2d_count < SCENE_MAX_2D_PRIMS) {
        if (p.op_type == 0) {
            p.op_type  = vm->turtle.op_type;
            p.smooth_k = vm->turtle.smooth_k;
        }
        p.rep_x      = vm->turtle.rep_x;
        p.rep_y      = vm->turtle.rep_y;
        p.rep_cx     = vm->turtle.rep_cx;
        p.rep_cy     = vm->turtle.rep_cy;
        p.rep_radial = vm->turtle.rep_radial;
        p.radial_r   = vm->turtle.radial_r;
        p.dom_flags  = vm->turtle.dom_mirror;
        p.scale_x    = vm->turtle.scale_x;
        p.scale_y    = vm->turtle.scale_y;
        p.tag        = vm->turtle.tag;
        p.draw_seq = vm->scene.total_draw_ops++;
        stamp_current_actor(vm, &p.actor_id, p.actor_name);
        vm->scene.prims2d[vm->scene.prim2d_count++] = p;
    }
}

static void emit_prim2d_ctrl(LogoVM *vm, Prim2D p, int seq_id) {
    if (vm->scene.prim2d_count < SCENE_MAX_2D_PRIMS) {
        p.draw_seq = seq_id;
        stamp_current_actor(vm, &p.actor_id, p.actor_name);
        vm->scene.prims2d[vm->scene.prim2d_count++] = p;
    }
}

static void fill_prim3d_from_turtle(const LogoVM *vm, Prim3D *p) {
    p->px = vm->turtle.x;  p->py = vm->turtle.y;  p->pz = vm->turtle.z;
    p->fx = vm->turtle.fx; p->fy = vm->turtle.fy; p->fz = vm->turtle.fz;
    p->ux = vm->turtle.ux; p->uy = vm->turtle.uy; p->uz = vm->turtle.uz;
    p->r = vm->turtle.color[0];
    p->g = vm->turtle.color[1];
    p->b = vm->turtle.color[2];
    p->mat_type  = vm->turtle.mat_type;
    p->mat_param = vm->turtle.mat_param;
    p->metallic  = vm->turtle.metallic;
    p->tex_slot  = (float)vm->turtle.tex_slot;
    p->tex_scale = vm->turtle.tex_scale;
    p->emissive  = vm->turtle.emissive;
    p->mat_p0    = vm->turtle.mat_p0;
    p->mat_p1    = vm->turtle.mat_p1;
    p->smooth_k  = vm->turtle.smooth_k;
    p->op_type   = vm->turtle.op_type;
    p->twist_k   = vm->turtle.twist_k;
    p->bend_k    = vm->turtle.bend_k;
    p->rep_x     = vm->turtle.rep_x;
    p->rep_y     = vm->turtle.rep_y;
    p->rep_z     = vm->turtle.rep_z;
    p->rep_cx    = vm->turtle.rep_cx;
    p->rep_cy    = vm->turtle.rep_cy;
    p->rep_cz    = vm->turtle.rep_cz;
    p->rep_radial= vm->turtle.rep_radial;
    p->radial_r  = vm->turtle.radial_r;
    p->dom_flags = (float)vm->turtle.dom_mirror;
    p->scale_x   = vm->turtle.scale_x;
    p->scale_y   = vm->turtle.scale_y;
    p->scale_z   = vm->turtle.scale_z;
    p->tag       = vm->turtle.tag;
}

static void record_debug_probe(LogoVM *vm, int kind,
                               float ox, float oy, float oz,
                               float hx, float hy, float hz,
                               float nx, float ny, float nz,
                               bool hit, int tag) {
    if (vm->scene.debug_probe_count >= SCENE_MAX_DEBUG_PROBES) return;
    DebugProbeEvent *ev = &vm->scene.debug_probes[vm->scene.debug_probe_count++];
    ev->kind = kind;
    ev->ox = ox; ev->oy = oy; ev->oz = oz;
    ev->hx = hx; ev->hy = hy; ev->hz = hz;
    ev->nx = nx; ev->ny = ny; ev->nz = nz;
    ev->hit = hit;
    ev->tag = tag;
}

/* Arc-length resample a closed 2D polygon to exactly out_n vertices */
static void resample_poly_2d(const float *ix, const float *iy, int in_n,
                             float *ox, float *oy, int out_n) {
    if (in_n <= 0 || out_n <= 0) return;
    if (in_n == out_n) {
        memcpy(ox, ix, (size_t)in_n * sizeof(float));
        memcpy(oy, iy, (size_t)in_n * sizeof(float));
        return;
    }
    float cum[LOGO_MAX_PROFILE_PTS + 1];
    cum[0] = 0.0f;
    for (int i = 0; i < in_n; i++) {
        int j = (i + 1) % in_n;
        float dx = ix[j] - ix[i], dy = iy[j] - iy[i];
        cum[i + 1] = cum[i] + sqrtf(dx * dx + dy * dy);
    }
    float total = cum[in_n];
    if (total < 1e-6f) {
        for (int k = 0; k < out_n; k++) { ox[k] = ix[0]; oy[k] = iy[0]; }
        return;
    }
    for (int k = 0; k < out_n; k++) {
        float target = ((float)k / (float)out_n) * total;
        int seg = 0;
        while (seg + 1 < in_n && cum[seg + 1] < target) seg++;
        float seg_len = cum[seg + 1] - cum[seg];
        float t = (seg_len > 1e-6f) ? ((target - cum[seg]) / seg_len) : 0.0f;
        int next = (seg + 1) % in_n;
        ox[k] = ix[seg] + (ix[next] - ix[seg]) * t;
        oy[k] = iy[seg] + (iy[next] - iy[seg]) * t;
    }
}

/* Cyclically shift ring B to minimize total squared distance to ring A (twist-free loft) */
static void align_ring_2d(const float *ax, const float *ay, float *bx, float *by, int n) {
    if (n <= 1) return;
    int best_shift = 0;
    float best_cost = 1e30f;
    for (int sh = 0; sh < n; sh++) {
        float cost = 0.0f;
        for (int i = 0; i < n; i++) {
            int j = (i + sh) % n;
            float dx = ax[i] - bx[j], dy = ay[i] - by[j];
            cost += dx * dx + dy * dy;
        }
        if (cost < best_cost) { best_cost = cost; best_shift = sh; }
    }
    if (best_shift > 0) {
        float tx[LOGO_MAX_PROFILE_PTS], ty[LOGO_MAX_PROFILE_PTS];
        for (int i = 0; i < n; i++) {
            int j = (i + best_shift) % n;
            tx[i] = bx[j]; ty[i] = by[j];
        }
        memcpy(bx, tx, (size_t)n * sizeof(float));
        memcpy(by, ty, (size_t)n * sizeof(float));
    }
}

static void emit_prim3d(LogoVM *vm, Prim3D p) {
    if (vm->scene.prim3d_count < SCENE_MAX_3D_PRIMS) {
        p.draw_seq = vm->scene.total_draw_ops++;
        stamp_current_actor(vm, &p.actor_id, p.actor_name);
        vm->scene.prims3d[vm->scene.prim3d_count++] = p;
    }
}

static void emit_prim3d_ctrl(LogoVM *vm, Prim3D p, int seq_id) {
    if (vm->scene.prim3d_count < SCENE_MAX_3D_PRIMS) {
        p.draw_seq = seq_id;
        stamp_current_actor(vm, &p.actor_id, p.actor_name);
        vm->scene.prims3d[vm->scene.prim3d_count++] = p;
    }
}

static float tri_area2(float ax, float ay, float bx, float by, float cx, float cy) {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static bool point_in_tri(float px, float py,
                         float ax, float ay, float bx, float by, float cx, float cy) {
    float d1 = tri_area2(px, py, ax, ay, bx, by);
    float d2 = tri_area2(px, py, bx, by, cx, cy);
    float d3 = tri_area2(px, py, cx, cy, ax, ay);
    bool has_neg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    bool has_pos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(has_neg && has_pos);
}

static void flush_fill_polygon(LogoVM *vm) {
    int n = vm->fill_count;
    if (n >= 3) {
        float dx = vm->fill_x[n - 1] - vm->fill_x[0];
        float dy = vm->fill_y[n - 1] - vm->fill_y[0];
        if (dx * dx + dy * dy < 1e-4f) n--;
    }
    if (n < 3) return;

    int idx[LOGO_MAX_FILL_PTS];
    float signed_area = 0.0f;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        signed_area += vm->fill_x[i] * vm->fill_y[j] - vm->fill_x[j] * vm->fill_y[i];
    }
    /* Ensure CCW winding */
    for (int i = 0; i < n; i++) {
        idx[i] = (signed_area >= 0.0f) ? i : (n - 1 - i);
    }

    int rem = n;
    int guard = 0;
    while (rem > 3 && guard++ < n * n) {
        bool clipped = false;
        for (int i = 0; i < rem; i++) {
            int i0 = idx[(i + rem - 1) % rem];
            int i1 = idx[i];
            int i2 = idx[(i + 1) % rem];
            float ax = vm->fill_x[i0], ay = vm->fill_y[i0];
            float bx = vm->fill_x[i1], by = vm->fill_y[i1];
            float cx = vm->fill_x[i2], cy = vm->fill_y[i2];
            if (tri_area2(ax, ay, bx, by, cx, cy) <= 1e-5f) continue;

            bool contains = false;
            for (int k = 0; k < rem; k++) {
                int ik = idx[k];
                if (ik == i0 || ik == i1 || ik == i2) continue;
                if (point_in_tri(vm->fill_x[ik], vm->fill_y[ik], ax, ay, bx, by, cx, cy)) {
                    contains = true;
                    break;
                }
            }
            if (!contains) {
                Prim2D p = {0};
                p.type = PRIM2D_TRIANGLE;
                p.x0 = ax; p.y0 = ay;
                p.x1 = bx; p.y1 = by;
                p.x2 = cx; p.y2 = cy;
                p.r = vm->turtle.color[0];
                p.g = vm->turtle.color[1];
                p.b = vm->turtle.color[2];
                p.a = vm->turtle.color[3];
                p.glow = vm->turtle.glow;
                p.blend = vm->turtle.blend;
                emit_prim2d(vm, p);

                for (int m = i; m < rem - 1; m++) idx[m] = idx[m + 1];
                rem--;
                clipped = true;
                break;
            }
        }
        if (!clipped) break;
    }
    if (rem == 3) {
        Prim2D p = {0};
        p.type = PRIM2D_TRIANGLE;
        p.x0 = vm->fill_x[idx[0]]; p.y0 = vm->fill_y[idx[0]];
        p.x1 = vm->fill_x[idx[1]]; p.y1 = vm->fill_y[idx[1]];
        p.x2 = vm->fill_x[idx[2]]; p.y2 = vm->fill_y[idx[2]];
        p.r = vm->turtle.color[0];
        p.g = vm->turtle.color[1];
        p.b = vm->turtle.color[2];
        p.a = vm->turtle.color[3];
        p.glow = vm->turtle.glow;
        p.blend = vm->turtle.blend;
        emit_prim2d(vm, p);
    }
}

/* ============================================================================
 *  Expression Evaluation
 * ============================================================================ */

static LogoVal eval_expr(LogoVM *vm, Expr *e);
static void exec_list(LogoVM *vm, StmtList *list);

static Stmt *find_proc(LogoVM *vm, const char *name) {
    for (int i = 0; i < vm->proc_count; i++) {
        if (seq(vm->procs[i]->as.proc_stmt.name, name)) return vm->procs[i];
    }
    return NULL;
}

static void compute_mouse_world(const LogoVM *vm, float *out_x, float *out_y) {
    float vw = (vm->input.view_w > 0) ? (float)vm->input.view_w : 960.0f;
    float vh = (vm->input.view_h > 0) ? (float)vm->input.view_h : 540.0f;
    float u = vm->input.mouse_x / vw;
    float v = vm->input.mouse_y / vh;
    if (vm->scene.mode == RENDER_MODE_RETRO) {
        float rw = (float)(vm->scene.retro_w > 0 ? vm->scene.retro_w : 320);
        float rh = (float)(vm->scene.retro_h > 0 ? vm->scene.retro_h : 180);
        float spx = u * rw - rw * 0.5f;
        float spy = v * rh - rh * 0.5f;
        float zoom = fmaxf(vm->scene.cam2d_zoom, 0.05f);
        float qx = spx / zoom;
        float qy = spy / zoom;
        float r = vm->scene.cam2d_rot * DEG2RAD_F;
        float cs = cosf(r), sn = sinf(r);
        float cx = vm->scene.cam2d_has_pos ? vm->scene.cam2d_x : (rw * 0.5f);
        float cy = vm->scene.cam2d_has_pos ? vm->scene.cam2d_y : (rh * 0.5f);
        *out_x = cx + qx * cs - qy * sn;
        *out_y = cy + qx * sn + qy * cs;
    } else if (vm->scene.mode == RENDER_MODE_2D) {
        float spx = (u - 0.5f) * vw;
        float spy = (0.5f - v) * vh;
        float zoom = fmaxf(vm->scene.cam2d_zoom, 0.05f);
        float qx = spx / zoom;
        float qy = spy / zoom;
        float r = vm->scene.cam2d_rot * DEG2RAD_F;
        float cs = cosf(r), sn = sinf(r);
        *out_x = vm->scene.cam2d_x + qx * cs + qy * sn;
        *out_y = vm->scene.cam2d_y - qx * sn + qy * cs;
    } else {
        *out_x = vm->input.mouse_x;
        *out_y = vm->input.mouse_y;
    }
}

static int parse_mouse_btn(LogoVal v) {
    if (v.type == VAL_STR || v.type == VAL_SYM) {
        const char *s = val_cstr(&v);
        if (seq(s, "right") || seq(s, "rmb")) return 1;
        if (seq(s, "middle") || seq(s, "mmb")) return 2;
        return 0;
    }
    return (int)val_as_num(v);
}

static LogoVal eval_arg_named(LogoVM *vm, CallArg *args, int count,
                              const char *name, int pos_index, LogoVal fallback) {
    for (int i = 0; i < count; i++) {
        if (args[i].name[0] && seq(args[i].name, name)) {
            return eval_expr(vm, args[i].value);
        }
    }
    int pos = 0;
    for (int i = 0; i < count; i++) {
        if (!args[i].name[0]) {
            if (pos == pos_index) return eval_expr(vm, args[i].value);
            pos++;
        }
    }
    return fallback;
}

static bool has_arg(CallArg *args, int count, const char *name, int pos_index) {
    for (int i = 0; i < count; i++) {
        if (args[i].name[0] && seq(args[i].name, name)) return true;
    }
    int pos = 0;
    for (int i = 0; i < count; i++) {
        if (!args[i].name[0]) {
            if (pos == pos_index) return true;
            pos++;
        }
    }
    return false;
}

static LogoVal eval_expr(LogoVM *vm, Expr *e) {
    if (!e || vm->has_error) return make_num(0);

    switch (e->kind) {
        case EXPR_NUM:
            return make_num(e->as.num);

        case EXPR_COLOR:
            return make_color(e->as.color[0], e->as.color[1], e->as.color[2], e->as.color[3]);

        case EXPR_STR: {
            LogoVal v = {0};
            v.type = VAL_STR;
            snprintf(v.str, sizeof(v.str), "%s", e->as.str.small);
            v.long_str = e->as.str.heap;
            return v;
        }

        case EXPR_LIST: {
            LogoVal v = {0};
            v.type = VAL_VEC3;
            v.list_len = e->as.list.count < LOGO_MAX_LIST ? e->as.list.count : LOGO_MAX_LIST;
            for (int i = 0; i < v.list_len; i++) {
                v.vec[i] = (float)val_as_num(eval_expr(vm, e->as.list.items[i]));
            }
            return v;
        }

        case EXPR_INDEX: {
            LogoVar *var = find_var(vm, e->as.index.name);
            int idx = (int)val_as_num(eval_expr(vm, e->as.index.index));
            if (!var) {
                vm_error(vm, e->line, "Unknown list variable '%s'", e->as.index.name);
                return make_num(0);
            }
            if (idx < 0 || idx >= LOGO_MAX_LIST) {
                vm_error(vm, e->line, "List index %d out of bounds for '%s'", idx, e->as.index.name);
                return make_num(0);
            }
            return make_num((double)var->val.vec[idx]);
        }

        case EXPR_IDENT: {
            const char *id = e->as.ident_ex.ident;
            switch (e->as.ident_ex.bvar_id) {
                case BVAR_TIME:   return make_num(vm->time);
                case BVAR_DT:     return make_num(vm->dt);
                case BVAR_PI:     return make_num(M_PI);
                case BVAR_WIDTH:  return make_num(vm->scene.mode == RENDER_MODE_RETRO ? vm->scene.retro_w : vm->input.view_w);
                case BVAR_HEIGHT: return make_num(vm->scene.mode == RENDER_MODE_RETRO ? vm->scene.retro_h : vm->input.view_h);
                case BVAR_TRUE:   return make_num(1.0);
                case BVAR_FALSE:  return make_num(0.0);
                case BVAR_X:
                case BVAR_Y:
                case BVAR_Z:
                case BVAR_HEADING:
                case BVAR_SELF:
                    if (vm->current_actor >= 0) {
                        /* Let active procedure locals shadow actor turtle fields */
                        if (vm->call_depth > 0) {
                            int base = vm->frame_base[vm->call_depth - 1];
                            for (int i = vm->local_count - 1; i >= base; i--) {
                                if (seq(vm->locals[i].name, id)) return vm->locals[i].val;
                            }
                        }
                        if (e->as.ident_ex.bvar_id == BVAR_X)       return make_num((double)vm->turtle.x);
                        if (e->as.ident_ex.bvar_id == BVAR_Y)       return make_num((double)vm->turtle.y);
                        if (e->as.ident_ex.bvar_id == BVAR_Z)       return make_num((double)vm->turtle.z);
                        if (e->as.ident_ex.bvar_id == BVAR_HEADING) return make_num((double)vm->turtle.heading);
                        return make_num((double)vm->actors[vm->current_actor].handle);
                    }
                    break;
                default:
                    break;
            }

            LogoVar *var = find_var(vm, id);
            if (var) return var->val;

            /* Treat unknown bare identifiers as symbolic atoms (e.g. pico8, bayer, add, 2d, 3d) */
            return make_sym(id);
        }

        case EXPR_UNARY: {
            LogoVal o = eval_expr(vm, e->as.unary.operand);
            if (e->as.unary.op == OP_NEG) {
                if (o.type == VAL_VEC3) {
                    for (int i = 0; i < o.list_len; i++) o.vec[i] = -o.vec[i];
                    return o;
                }
                return make_num(-val_as_num(o));
            }
            if (e->as.unary.op == OP_NOT) return make_num(val_truthy(o) ? 0.0 : 1.0);
            return make_num(0);
        }

        case EXPR_BINARY: {
            OpKind op = e->as.binary.op;
            if (op == OP_AND) {
                LogoVal l = eval_expr(vm, e->as.binary.left);
                if (!val_truthy(l)) return make_num(0.0);
                return make_num(val_truthy(eval_expr(vm, e->as.binary.right)) ? 1.0 : 0.0);
            }
            if (op == OP_OR) {
                LogoVal l = eval_expr(vm, e->as.binary.left);
                if (val_truthy(l)) return make_num(1.0);
                return make_num(val_truthy(eval_expr(vm, e->as.binary.right)) ? 1.0 : 0.0);
            }

            LogoVal lv = eval_expr(vm, e->as.binary.left);
            LogoVal rv = eval_expr(vm, e->as.binary.right);

            /* String concatenation with '+' */
            if (op == OP_ADD && (lv.type == VAL_STR || rv.type == VAL_STR)) {
                char lb[512], rb[512], out[1024];
                format_val_to_buf(&lv, lb, sizeof(lb));
                format_val_to_buf(&rv, rb, sizeof(rb));
                snprintf(out, sizeof(out), "%s%s", lb, rb);
                return make_arena_str(vm, out);
            }

            /* Proper string, symbol, vector, and color equality / inequality */
            if (op == OP_EQ || op == OP_NEQ) {
                bool eq = false;
                bool l_text = (lv.type == VAL_STR || lv.type == VAL_SYM);
                bool r_text = (rv.type == VAL_STR || rv.type == VAL_SYM);
                if (l_text || r_text) {
                    eq = (l_text && r_text && strcmp(val_cstr(&lv), val_cstr(&rv)) == 0);
                } else if (lv.type == VAL_VEC3 && rv.type == VAL_VEC3) {
                    eq = (lv.list_len == rv.list_len);
                    for (int i = 0; eq && i < lv.list_len; i++) {
                        if (fabsf(lv.vec[i] - rv.vec[i]) >= 1e-5f) eq = false;
                    }
                } else if (lv.type == VAL_COLOR && rv.type == VAL_COLOR) {
                    eq = true;
                    for (int i = 0; i < 4; i++) {
                        if (fabsf(lv.vec[i] - rv.vec[i]) >= 1e-4f) { eq = false; break; }
                    }
                } else if (lv.type == VAL_NUM && rv.type == VAL_NUM) {
                    eq = (fabs(lv.num - rv.num) < 1e-6);
                } else {
                    eq = false;
                }
                return make_num((op == OP_EQ) ? (eq ? 1.0 : 0.0) : (eq ? 0.0 : 1.0));
            }

            /* Component-wise vector / scalar arithmetic */
            if ((lv.type == VAL_VEC3 || rv.type == VAL_VEC3) &&
                (op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV)) {
                LogoVal out = {0};
                out.type = VAL_VEC3;
                int n = (lv.type == VAL_VEC3 && rv.type == VAL_VEC3)
                    ? (lv.list_len < rv.list_len ? lv.list_len : rv.list_len)
                    : (lv.type == VAL_VEC3 ? lv.list_len : rv.list_len);
                out.list_len = n;
                float ls = (float)val_as_num(lv), rs = (float)val_as_num(rv);
                for (int i = 0; i < n; i++) {
                    float a = (lv.type == VAL_VEC3) ? lv.vec[i] : ls;
                    float b = (rv.type == VAL_VEC3) ? rv.vec[i] : rs;
                    if (op == OP_ADD)      out.vec[i] = a + b;
                    else if (op == OP_SUB) out.vec[i] = a - b;
                    else if (op == OP_MUL) out.vec[i] = a * b;
                    else                   out.vec[i] = (fabsf(b) > 1e-9f) ? (a / b) : 0.0f;
                }
                return out;
            }

            double l = val_as_num(lv);
            double r = val_as_num(rv);
            switch (op) {
                case OP_ADD: return make_num(l + r);
                case OP_SUB: return make_num(l - r);
                case OP_MUL: return make_num(l * r);
                case OP_DIV: return make_num(fabs(r) > 1e-9 ? l / r : 0.0);
                case OP_MOD: {
                    if (fabs(r) <= 1e-9) return make_num(0.0);
                    double m = fmod(l, r);
                    if (m < 0.0) m += fabs(r);
                    return make_num(m);
                }
                case OP_LT:  return make_num(l < r ? 1.0 : 0.0);
                case OP_LTE: return make_num(l <= r ? 1.0 : 0.0);
                case OP_GT:  return make_num(l > r ? 1.0 : 0.0);
                case OP_GTE: return make_num(l >= r ? 1.0 : 0.0);
                default:     return make_num(0.0);
            }
        }

        case EXPR_CALL: {
            const char *fn = e->as.call.name;
            CallArg *args = e->as.call.args;
            int ac = e->as.call.arg_count;

            switch (e->as.call.fn_id) {
                case BFN_SIN:   return make_num(sin(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_COS:   return make_num(cos(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_TAN:   return make_num(tan(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_ASIN:  return make_num(asin(fmin(1.0, fmax(-1.0, val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))))));
                case BFN_ACOS:  return make_num(acos(fmin(1.0, fmax(-1.0, val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))))));
                case BFN_ATAN:  return make_num(atan(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_ATAN2: {
                    double y = val_as_num(eval_arg_named(vm, args, ac, "y", 0, make_num(0)));
                    double x = val_as_num(eval_arg_named(vm, args, ac, "x", 1, make_num(1)));
                    return make_num(atan2(y, x));
                }
                case BFN_DATAN2: {
                    double y = val_as_num(eval_arg_named(vm, args, ac, "y", 0, make_num(0)));
                    double x = val_as_num(eval_arg_named(vm, args, ac, "x", 1, make_num(1)));
                    return make_num(atan2(y, x) * 180.0 / M_PI);
                }
                case BFN_DSIN:  return make_num(sin(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))) * M_PI / 180.0));
                case BFN_DCOS:  return make_num(cos(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))) * M_PI / 180.0));
                case BFN_RAD:   return make_num(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))) * M_PI / 180.0);
                case BFN_DEG:   return make_num(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))) * 180.0 / M_PI);
                case BFN_ABS:   return make_num(fabs(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_SIGN: {
                    double x = val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)));
                    return make_num(x > 1e-12 ? 1.0 : (x < -1e-12 ? -1.0 : 0.0));
                }
                case BFN_ROUND: return make_num(floor(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))) + 0.5));
                case BFN_MOD: {
                    double a = val_as_num(eval_arg_named(vm, args, ac, "a", 0, make_num(0)));
                    double b = val_as_num(eval_arg_named(vm, args, ac, "b", 1, make_num(1)));
                    if (fabs(b) <= 1e-9) return make_num(0.0);
                    double m = fmod(a, b);
                    if (m < 0.0) m += fabs(b);
                    return make_num(m);
                }
                case BFN_SQRT:  return make_num(sqrt(fmax(0.0, val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0))))));
                case BFN_FLOOR: return make_num(floor(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_CEIL:  return make_num(ceil(val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)))));
                case BFN_FRACT: {
                    double x = val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)));
                    return make_num(x - floor(x));
                }
                case BFN_MIN: {
                    double a = val_as_num(eval_arg_named(vm, args, ac, "a", 0, make_num(0)));
                    double b = val_as_num(eval_arg_named(vm, args, ac, "b", 1, make_num(0)));
                    return make_num(a < b ? a : b);
                }
                case BFN_MAX: {
                    double a = val_as_num(eval_arg_named(vm, args, ac, "a", 0, make_num(0)));
                    double b = val_as_num(eval_arg_named(vm, args, ac, "b", 1, make_num(0)));
                    return make_num(a > b ? a : b);
                }
                case BFN_CLAMP: {
                    double x  = val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)));
                    double lo = val_as_num(eval_arg_named(vm, args, ac, "min", 1, make_num(0)));
                    double hi = val_as_num(eval_arg_named(vm, args, ac, "max", 2, make_num(1)));
                    if (x < lo) x = lo;
                    if (x > hi) x = hi;
                    return make_num(x);
                }
                case BFN_SMOOTHSTEP: {
                    double e0 = val_as_num(eval_arg_named(vm, args, ac, "edge0", 0, make_num(0)));
                    double e1 = val_as_num(eval_arg_named(vm, args, ac, "edge1", 1, make_num(1)));
                    double x  = val_as_num(eval_arg_named(vm, args, ac, "x", 2, make_num(0.5)));
                    double denom = e1 - e0;
                    double t = (fabs(denom) > 1e-9) ? ((x - e0) / denom) : (x >= e1 ? 1.0 : 0.0);
                    if (t < 0.0) t = 0.0;
                    if (t > 1.0) t = 1.0;
                    return make_num(t * t * (3.0 - 2.0 * t));
                }
                case BFN_POW: {
                    double a = val_as_num(eval_arg_named(vm, args, ac, "a", 0, make_num(0)));
                    double b = val_as_num(eval_arg_named(vm, args, ac, "b", 1, make_num(1)));
                    return make_num(pow(a, b));
                }
                case BFN_LERP: {
                    LogoVal va = eval_arg_named(vm, args, ac, "a", 0, make_num(0));
                    LogoVal vb = eval_arg_named(vm, args, ac, "b", 1, make_num(1));
                    double t   = val_as_num(eval_arg_named(vm, args, ac, "t", 2, make_num(0.5)));
                    if (va.type == VAL_VEC3 && vb.type == VAL_VEC3) {
                        LogoVal out = {0};
                        out.type = VAL_VEC3;
                        out.list_len = va.list_len < vb.list_len ? va.list_len : vb.list_len;
                        for (int i = 0; i < out.list_len; i++) {
                            out.vec[i] = va.vec[i] + (vb.vec[i] - va.vec[i]) * (float)t;
                        }
                        return out;
                    }
                    double a = val_as_num(va), b = val_as_num(vb);
                    return make_num(a + (b - a) * t);
                }
                case BFN_HSL: {
                    float h = (float)val_as_num(eval_arg_named(vm, args, ac, "h", 0, make_num(0)));
                    float s = (float)val_as_num(eval_arg_named(vm, args, ac, "s", 1, make_num(100)));
                    float l = (float)val_as_num(eval_arg_named(vm, args, ac, "l", 2, make_num(50)));
                    float r, g, b;
                    hsl_to_rgb(h, s, l, &r, &g, &b);
                    return make_color(r, g, b, 1.0f);
                }
                case BFN_RGB: {
                    float r = (float)val_as_num(eval_arg_named(vm, args, ac, "r", 0, make_num(1)));
                    float g = (float)val_as_num(eval_arg_named(vm, args, ac, "g", 1, make_num(1)));
                    float b = (float)val_as_num(eval_arg_named(vm, args, ac, "b", 2, make_num(1)));
                    float al = (float)val_as_num(eval_arg_named(vm, args, ac, "a", 3, make_num(1)));
                    if (r > 1.0f || g > 1.0f || b > 1.0f) {
                        r /= 255.0f; g /= 255.0f; b /= 255.0f;
                        if (al > 1.0f) al /= 255.0f;
                    }
                    return make_color(r, g, b, al);
                }
                case BFN_LEN: {
                    LogoVal v = eval_arg_named(vm, args, ac, "v", 0, make_num(0));
                    if (v.type == VAL_VEC3) return make_num((double)v.list_len);
                    if (v.type == VAL_STR || v.type == VAL_SYM) return make_num((double)strlen(val_cstr(&v)));
                    if (v.type == VAL_COLOR) return make_num(4.0);
                    return make_num(0.0);
                }
                case BFN_STR: {
                    LogoVal v = eval_arg_named(vm, args, ac, "v", 0, make_num(0));
                    char buf[512];
                    format_val_to_buf(&v, buf, sizeof(buf));
                    return make_arena_str(vm, buf);
                }
                case BFN_FMT: {
                    double x = val_as_num(eval_arg_named(vm, args, ac, "x", 0, make_num(0)));
                    int dec = (int)val_as_num(eval_arg_named(vm, args, ac, "decimals", 1, make_num(2)));
                    if (dec < 0) dec = 0;
                    if (dec > 8) dec = 8;
                    char buf[128];
                    snprintf(buf, sizeof(buf), "%.*f", dec, x);
                    return make_arena_str(vm, buf);
                }
                case BFN_VDOT: {
                    LogoVal a = eval_arg_named(vm, args, ac, "a", 0, make_num(0));
                    LogoVal b = eval_arg_named(vm, args, ac, "b", 1, make_num(0));
                    int n = a.list_len < b.list_len ? a.list_len : b.list_len;
                    double sum = 0.0;
                    for (int i = 0; i < n; i++) sum += (double)a.vec[i] * (double)b.vec[i];
                    return make_num(sum);
                }
                case BFN_VCROSS: {
                    LogoVal a = eval_arg_named(vm, args, ac, "a", 0, make_num(0));
                    LogoVal b = eval_arg_named(vm, args, ac, "b", 1, make_num(0));
                    LogoVal out = {0};
                    out.type = VAL_VEC3;
                    out.list_len = 3;
                    out.vec[0] = a.vec[1] * b.vec[2] - a.vec[2] * b.vec[1];
                    out.vec[1] = a.vec[2] * b.vec[0] - a.vec[0] * b.vec[2];
                    out.vec[2] = a.vec[0] * b.vec[1] - a.vec[1] * b.vec[0];
                    return out;
                }
                case BFN_VNORM: {
                    LogoVal a = eval_arg_named(vm, args, ac, "v", 0, make_num(0));
                    LogoVal out = {0};
                    out.type = VAL_VEC3;
                    out.list_len = a.list_len > 0 ? a.list_len : 3;
                    double s2 = 0.0;
                    for (int i = 0; i < out.list_len; i++) s2 += (double)a.vec[i] * (double)a.vec[i];
                    float inv = (s2 > 1e-12) ? (float)(1.0 / sqrt(s2)) : 0.0f;
                    for (int i = 0; i < out.list_len; i++) out.vec[i] = a.vec[i] * inv;
                    return out;
                }
                case BFN_VLEN: {
                    LogoVal a = eval_arg_named(vm, args, ac, "v", 0, make_num(0));
                    double s2 = 0.0;
                    for (int i = 0; i < a.list_len; i++) s2 += (double)a.vec[i] * (double)a.vec[i];
                    return make_num(sqrt(s2));
                }
                case BFN_NOISE: {
                    LogoVal a0 = eval_arg_named(vm, args, ac, "pos", 0, make_num(0));
                    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                    if (a0.type == VAL_VEC3) {
                        nx = a0.vec[0];
                        ny = (a0.list_len >= 2) ? a0.vec[1] : 0.0f;
                        nz = (a0.list_len >= 3) ? a0.vec[2] : 0.0f;
                    } else {
                        nx = (float)val_as_num(a0);
                        ny = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(0)));
                        nz = (float)val_as_num(eval_arg_named(vm, args, ac, "z", 2, make_num(0)));
                    }
                    return make_num((double)sdf_vnoise3(nx, ny, nz));
                }
                case BFN_FBM: {
                    LogoVal a0 = eval_arg_named(vm, args, ac, "pos", 0, make_num(0));
                    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                    int oct = (int)val_as_num(eval_arg_named(vm, args, ac, "octaves", -1, make_num(4)));
                    if (a0.type == VAL_VEC3) {
                        nx = a0.vec[0];
                        ny = (a0.list_len >= 2) ? a0.vec[1] : 0.0f;
                        nz = (a0.list_len >= 3) ? a0.vec[2] : 0.0f;
                        if (!has_arg(args, ac, "octaves", -1) && has_arg(args, ac, "", 1)) {
                            oct = (int)val_as_num(eval_arg_named(vm, args, ac, "octaves", 1, make_num(4)));
                        }
                    } else {
                        nx = (float)val_as_num(a0);
                        ny = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(0)));
                        nz = (float)val_as_num(eval_arg_named(vm, args, ac, "z", 2, make_num(0)));
                        if (!has_arg(args, ac, "octaves", -1) && has_arg(args, ac, "", 3)) {
                            oct = (int)val_as_num(eval_arg_named(vm, args, ac, "octaves", 3, make_num(4)));
                        }
                    }
                    return make_num((double)sdf_fbm3(nx, ny, nz, oct));
                }
                case BFN_KEY: {
                    LogoVal k = eval_arg_named(vm, args, ac, "name", 0, make_sym(""));
                    bool down = vm->input.is_key_down ? vm->input.is_key_down(val_cstr(&k)) : false;
                    return make_num(down ? 1.0 : 0.0);
                }
                case BFN_KEY_PRESSED: {
                    LogoVal k = eval_arg_named(vm, args, ac, "name", 0, make_sym(""));
                    bool pressed = vm->input.is_key_pressed ? vm->input.is_key_pressed(val_cstr(&k)) : false;
                    return make_num(pressed ? 1.0 : 0.0);
                }
                case BFN_MOUSE_X: {
                    float mx, my;
                    compute_mouse_world(vm, &mx, &my);
                    return make_num((double)mx);
                }
                case BFN_MOUSE_Y: {
                    float mx, my;
                    compute_mouse_world(vm, &mx, &my);
                    return make_num((double)my);
                }
                case BFN_MOUSE_POS: {
                    float mx, my;
                    compute_mouse_world(vm, &mx, &my);
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 2;
                    v.vec[0] = mx; v.vec[1] = my;
                    return v;
                }
                case BFN_MOUSE_RAW: {
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 2;
                    v.vec[0] = vm->input.mouse_x;
                    v.vec[1] = vm->input.mouse_y;
                    return v;
                }
                case BFN_MOUSE_WHEEL:
                    return make_num((double)vm->input.mouse_wheel);
                case BFN_MOUSE_DOWN: {
                    int btn = parse_mouse_btn(eval_arg_named(vm, args, ac, "button", 0, make_num(0)));
                    bool down = vm->input.is_mouse_down ? vm->input.is_mouse_down(btn) : false;
                    return make_num(down ? 1.0 : 0.0);
                }
                case BFN_MOUSE_PRESSED: {
                    int btn = parse_mouse_btn(eval_arg_named(vm, args, ac, "button", 0, make_num(0)));
                    bool pr = vm->input.is_mouse_pressed ? vm->input.is_mouse_pressed(btn) : false;
                    return make_num(pr ? 1.0 : 0.0);
                }
                case BFN_CAM_POS: {
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    if (vm->scene.mode == RENDER_MODE_3D) {
                        v.list_len = 3;
                        v.vec[0] = vm->scene.cam_pos[0];
                        v.vec[1] = vm->scene.cam_pos[1];
                        v.vec[2] = vm->scene.cam_pos[2];
                    } else {
                        v.list_len = 2;
                        v.vec[0] = vm->scene.cam2d_x;
                        v.vec[1] = vm->scene.cam2d_y;
                    }
                    return v;
                }
                case BFN_MOUSE_RAY: {
                    float vw = (vm->input.view_w > 0) ? (float)vm->input.view_w : 960.0f;
                    float vh = (vm->input.view_h > 0) ? (float)vm->input.view_h : 540.0f;
                    float ndc_x = (vm->input.mouse_x / vw) * 2.0f - 1.0f;
                    float ndc_y = 1.0f - (vm->input.mouse_y / vh) * 2.0f;
                    ndc_x *= vw / fmaxf(vh, 1.0f);
                    float cwx = vm->scene.cam_look[0] - vm->scene.cam_pos[0];
                    float cwy = vm->scene.cam_look[1] - vm->scene.cam_pos[1];
                    float cwz = vm->scene.cam_look[2] - vm->scene.cam_pos[2];
                    vec3_norm(&cwx, &cwy, &cwz);
                    float upx = 0.0f, upy = 1.0f, upz = 0.0f;
                    if (fabsf(cwy) > 0.999f) { upy = 0.0f; upz = 1.0f; }
                    float cux, cuy, cuz;
                    vec3_cross(cwx, cwy, cwz, upx, upy, upz, &cux, &cuy, &cuz);
                    vec3_norm(&cux, &cuy, &cuz);
                    float cvx, cvy, cvz;
                    vec3_cross(cux, cuy, cuz, cwx, cwy, cwz, &cvx, &cvy, &cvz);
                    float fov_rad = fmaxf(vm->scene.cam_fov, 5.0f) * DEG2RAD_F;
                    float fl = 1.0f / tanf(fov_rad * 0.5f);
                    float rdx = ndc_x * cux + ndc_y * cvx + fl * cwx;
                    float rdy = ndc_x * cuy + ndc_y * cvy + fl * cwy;
                    float rdz = ndc_x * cuz + ndc_y * cvz + fl * cwz;
                    vec3_norm(&rdx, &rdy, &rdz);
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 3;
                    v.vec[0] = rdx; v.vec[1] = rdy; v.vec[2] = rdz;
                    return v;
                }
                case BFN_RAND: {
                    vm->rng_state = vm->rng_state * 1664525u + 1013904223u;
                    return make_num((double)(vm->rng_state >> 8) / (double)(1u << 24));
                }
                case BFN_FIND_NEAREST: {
                    LogoVal sym = eval_arg_named(vm, args, ac, "actor", 0, make_sym(""));
                    double max_r = val_as_num(eval_arg_named(vm, args, ac, "radius", 1, make_num(1e9)));
                    int def_idx = find_actor_def(vm, sym.str);
                    if (def_idx < 0) return make_num(0);
                    double best_d2 = max_r * max_r;
                    uint32_t best_h = 0;
                    bool is3d = (vm->scene.mode == RENDER_MODE_3D);
                    for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
                        if (i == vm->current_actor) continue;
                        ActorInstance *a = &vm->actors[i];
                        if (!a->alive || a->pending_despawn || a->def_index != def_idx) continue;
                        double dx = (double)a->turtle.x - (double)vm->turtle.x;
                        double dy = (double)a->turtle.y - (double)vm->turtle.y;
                        double dz = is3d ? ((double)a->turtle.z - (double)vm->turtle.z) : 0.0;
                        double d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 <= best_d2) {
                            best_d2 = d2;
                            best_h = a->handle;
                        }
                    }
                    return make_num((double)best_h);
                }
                case BFN_COUNT_ACTORS: {
                    int def_idx = -2;
                    if (ac >= 1) {
                        LogoVal sym = eval_arg_named(vm, args, ac, "actor", 0, make_sym(""));
                        def_idx = find_actor_def(vm, sym.str);
                        if (def_idx < 0) return make_num(0);
                    }
                    int cnt = 0;
                    for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
                        ActorInstance *a = &vm->actors[i];
                        if (!a->alive || a->pending_despawn) continue;
                        if (def_idx == -2 || a->def_index == def_idx) cnt++;
                    }
                    return make_num((double)cnt);
                }
                case BFN_DISTANCE: {
                    uint32_t h = (uint32_t)val_as_num(eval_arg_named(vm, args, ac, "target", 0, make_num(0)));
                    int idx = find_actor_by_handle(vm, h);
                    if (idx < 0) return make_num(1e9);
                    ActorInstance *a = &vm->actors[idx];
                    double dx = (double)a->turtle.x - (double)vm->turtle.x;
                    double dy = (double)a->turtle.y - (double)vm->turtle.y;
                    double dz = (vm->scene.mode == RENDER_MODE_3D) ? ((double)a->turtle.z - (double)vm->turtle.z) : 0.0;
                    return make_num(sqrt(dx * dx + dy * dy + dz * dz));
                }
                case BFN_ACTOR_X:
                case BFN_ACTOR_Y:
                case BFN_ACTOR_Z: {
                    uint32_t h = (uint32_t)val_as_num(eval_arg_named(vm, args, ac, "target", 0, make_num(0)));
                    int idx = find_actor_by_handle(vm, h);
                    if (idx < 0) return make_num(0);
                    if (e->as.call.fn_id == BFN_ACTOR_X) return make_num((double)vm->actors[idx].turtle.x);
                    if (e->as.call.fn_id == BFN_ACTOR_Y) return make_num((double)vm->actors[idx].turtle.y);
                    return make_num((double)vm->actors[idx].turtle.z);
                }
                case BFN_SCENE_DIST: {
                    int mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", -1, make_num(-1)));
                    LogoVal a0 = eval_arg_named(vm, args, ac, "pos", 0, make_num(0));
                    if (vm->scene.mode != RENDER_MODE_3D) {
                        float px, py;
                        if (a0.type == VAL_VEC3 && a0.list_len >= 2) {
                            px = a0.vec[0]; py = a0.vec[1];
                            if (!has_arg(args, ac, "mask", -1) && has_arg(args, ac, "", 1)) {
                                mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", 1, make_num(-1)));
                            }
                        } else {
                            px = has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x;
                            py = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        }
                        return make_num((double)sdf_scene2d_dist_masked(&vm->scene, px, py, mask));
                    }
                    float px, py, pz;
                    if (a0.type == VAL_VEC3 && a0.list_len >= 3) {
                        px = a0.vec[0]; py = a0.vec[1]; pz = a0.vec[2];
                        if (!has_arg(args, ac, "mask", -1) && has_arg(args, ac, "", 1)) {
                            mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", 1, make_num(-1)));
                        }
                    } else {
                        px = has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x;
                        py = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        pz = (float)val_as_num(eval_arg_named(vm, args, ac, "z", 2, make_num(vm->turtle.z)));
                    }
                    return make_num((double)sdf_scene_dist_masked(&vm->scene, px, py, pz, mask));
                }
                case BFN_SCENE_NORMAL: {
                    int mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", -1, make_num(-1)));
                    LogoVal a0 = eval_arg_named(vm, args, ac, "pos", 0, make_num(0));
                    if (vm->scene.mode != RENDER_MODE_3D) {
                        float px = (a0.type == VAL_VEC3 && a0.list_len >= 2) ? a0.vec[0]
                            : (has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x);
                        float py = (a0.type == VAL_VEC3 && a0.list_len >= 2) ? a0.vec[1]
                            : (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        float nx = 0.0f, ny = 1.0f;
                        sdf_scene2d_normal_masked(&vm->scene, px, py, mask, &nx, &ny);
                        LogoVal v = {0};
                        v.type = VAL_VEC3;
                        v.list_len = 3;
                        v.vec[0] = nx; v.vec[1] = ny; v.vec[2] = 0.0f;
                        return v;
                    }
                    float px, py, pz;
                    if (a0.type == VAL_VEC3 && a0.list_len >= 3) {
                        px = a0.vec[0]; py = a0.vec[1]; pz = a0.vec[2];
                    } else {
                        px = has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x;
                        py = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        pz = (float)val_as_num(eval_arg_named(vm, args, ac, "z", 2, make_num(vm->turtle.z)));
                    }
                    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
                    sdf_scene_normal_masked(&vm->scene, px, py, pz, mask, &nx, &ny, &nz);
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 3;
                    v.vec[0] = nx; v.vec[1] = ny; v.vec[2] = nz;
                    return v;
                }
                case BFN_SCENE_HIT: {
                    int mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", -1, make_num(-1)));
                    LogoVal a0 = eval_arg_named(vm, args, ac, "pos", 0, make_num(0));
                    if (vm->scene.mode != RENDER_MODE_3D) {
                        float px = (a0.type == VAL_VEC3 && a0.list_len >= 2) ? a0.vec[0]
                            : (has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x);
                        float py = (a0.type == VAL_VEC3 && a0.list_len >= 2) ? a0.vec[1]
                            : (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        SdfQueryResult q = sdf_scene2d_query(&vm->scene, px, py, mask);
                        record_debug_probe(vm, 1, px, py, 0.0f, px, py, 0.0f, q.nx, q.ny, 0.0f, q.dist < 1.0f, q.tag);
                        LogoVal v = {0};
                        v.type = VAL_VEC3;
                        v.list_len = 6;
                        v.vec[0] = q.dist;
                        v.vec[1] = q.nx; v.vec[2] = q.ny; v.vec[3] = 0.0f;
                        v.vec[4] = (float)q.tag;
                        v.vec[5] = (float)q.actor_id;
                        return v;
                    }
                    float px, py, pz;
                    if (a0.type == VAL_VEC3 && a0.list_len >= 3) {
                        px = a0.vec[0]; py = a0.vec[1]; pz = a0.vec[2];
                    } else {
                        px = has_arg(args, ac, "x", 0) ? (float)val_as_num(a0) : vm->turtle.x;
                        py = (float)val_as_num(eval_arg_named(vm, args, ac, "y", 1, make_num(vm->turtle.y)));
                        pz = (float)val_as_num(eval_arg_named(vm, args, ac, "z", 2, make_num(vm->turtle.z)));
                    }
                    SdfQueryResult q = sdf_scene_query(&vm->scene, px, py, pz, mask);
                    record_debug_probe(vm, 1, px, py, pz, px, py, pz, q.nx, q.ny, q.nz, q.dist < 0.5f, q.tag);
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 6;
                    v.vec[0] = q.dist;
                    v.vec[1] = q.nx; v.vec[2] = q.ny; v.vec[3] = q.nz;
                    v.vec[4] = (float)q.tag;
                    v.vec[5] = (float)q.actor_id;
                    return v;
                }
                case BFN_RAYCAST:
                case BFN_RAYCAST_HIT: {
                    int mask = (int)val_as_num(eval_arg_named(vm, args, ac, "mask", -1, make_num(-1)));
                    LogoVal o0 = eval_arg_named(vm, args, ac, "origin", 0, make_num(0));
                    if (vm->scene.mode != RENDER_MODE_3D) {
                        float rad = vm->turtle.heading * DEG2RAD_F;
                        float ox = vm->turtle.x, oy = vm->turtle.y;
                        float dx = sinf(rad);
                        float dy = (vm->scene.mode == RENDER_MODE_RETRO) ? -cosf(rad) : cosf(rad);
                        float max_d = 1000.0f;
                        if (o0.type == VAL_VEC3 && o0.list_len >= 2) {
                            ox = o0.vec[0]; oy = o0.vec[1];
                            LogoVal d0 = eval_arg_named(vm, args, ac, "dir", 1, make_num(0));
                            if (d0.type == VAL_VEC3 && d0.list_len >= 2) { dx = d0.vec[0]; dy = d0.vec[1]; }
                            max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 2, make_num(1000.0)));
                        } else if (ac >= 4) {
                            ox = (float)val_as_num(o0);
                            oy = (float)val_as_num(eval_arg_named(vm, args, ac, "oy", 1, make_num(0)));
                            dx = (float)val_as_num(eval_arg_named(vm, args, ac, "dx", 2, make_num(0)));
                            dy = (float)val_as_num(eval_arg_named(vm, args, ac, "dy", 3, make_num(1)));
                            max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 4, make_num(1000.0)));
                        } else if (ac == 1 && o0.type == VAL_NUM) {
                            max_d = (float)o0.num;
                        }
                        float hit_t = -1.0f, hit_p2[2] = {0, 0}, hit_n2[2] = {0, 1};
                        int hit_tag = 0, hit_actor = 0;
                        bool hit = sdf_scene2d_raycast_masked(&vm->scene, ox, oy, dx, dy, max_d, mask,
                                                              &hit_t, hit_p2, hit_n2, &hit_tag, &hit_actor);
                        float dl = sqrtf(dx * dx + dy * dy);
                        float end_x = hit ? hit_p2[0] : (ox + (dl > 1e-6f ? dx / dl : 0.0f) * fminf(max_d, 120.0f));
                        float end_y = hit ? hit_p2[1] : (oy + (dl > 1e-6f ? dy / dl : 0.0f) * fminf(max_d, 120.0f));
                        record_debug_probe(vm, 0, ox, oy, 0.0f, end_x, end_y, 0.0f,
                                           hit_n2[0], hit_n2[1], 0.0f, hit, hit_tag);
                        if (e->as.call.fn_id == BFN_RAYCAST) {
                            return make_num(hit ? (double)hit_t : -1.0);
                        }
                        LogoVal v = {0};
                        v.type = VAL_VEC3;
                        v.list_len = 9;
                        v.vec[0] = hit ? hit_p2[0] : 0.0f;
                        v.vec[1] = hit ? hit_p2[1] : 0.0f;
                        v.vec[2] = 0.0f;
                        v.vec[3] = hit ? hit_t     : -1.0f;
                        v.vec[4] = hit ? hit_n2[0] : 0.0f;
                        v.vec[5] = hit ? hit_n2[1] : 1.0f;
                        v.vec[6] = 0.0f;
                        v.vec[7] = hit ? (float)hit_tag   : 0.0f;
                        v.vec[8] = hit ? (float)hit_actor : 0.0f;
                        return v;
                    }
                    float ox = vm->turtle.x, oy = vm->turtle.y, oz = vm->turtle.z;
                    float dx = vm->turtle.fx, dy = vm->turtle.fy, dz = vm->turtle.fz;
                    float max_d = 45.0f;
                    if (o0.type == VAL_VEC3 && o0.list_len >= 3) {
                        ox = o0.vec[0]; oy = o0.vec[1]; oz = o0.vec[2];
                        LogoVal d0 = eval_arg_named(vm, args, ac, "dir", 1, make_num(0));
                        if (d0.type == VAL_VEC3 && d0.list_len >= 3) {
                            dx = d0.vec[0]; dy = d0.vec[1]; dz = d0.vec[2];
                        }
                        max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 2, make_num(45.0)));
                    } else if (ac >= 6) {
                        ox = (float)val_as_num(o0);
                        oy = (float)val_as_num(eval_arg_named(vm, args, ac, "oy", 1, make_num(0)));
                        oz = (float)val_as_num(eval_arg_named(vm, args, ac, "oz", 2, make_num(0)));
                        dx = (float)val_as_num(eval_arg_named(vm, args, ac, "dx", 3, make_num(0)));
                        dy = (float)val_as_num(eval_arg_named(vm, args, ac, "dy", 4, make_num(0)));
                        dz = (float)val_as_num(eval_arg_named(vm, args, ac, "dz", 5, make_num(1)));
                        max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 6, make_num(45.0)));
                    }
                    float hit_t = -1.0f;
                    float hit_p[3] = {0, 0, 0}, hit_n[3] = {0, 1, 0};
                    int hit_tag = 0, hit_actor = 0;
                    bool hit = sdf_scene_raycast_masked(&vm->scene, ox, oy, oz, dx, dy, dz, max_d, mask,
                                                        &hit_t, hit_p, hit_n, &hit_tag, &hit_actor);
                    float dl = sqrtf(dx * dx + dy * dy + dz * dz);
                    float end_x = hit ? hit_p[0] : (ox + (dl > 1e-6f ? dx / dl : 0.0f) * fminf(max_d, 6.0f));
                    float end_y = hit ? hit_p[1] : (oy + (dl > 1e-6f ? dy / dl : 0.0f) * fminf(max_d, 6.0f));
                    float end_z = hit ? hit_p[2] : (oz + (dl > 1e-6f ? dz / dl : 0.0f) * fminf(max_d, 6.0f));
                    record_debug_probe(vm, 0, ox, oy, oz, end_x, end_y, end_z,
                                       hit_n[0], hit_n[1], hit_n[2], hit, hit_tag);
                    if (e->as.call.fn_id == BFN_RAYCAST) {
                        return make_num(hit ? (double)hit_t : -1.0);
                    }
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 9;
                    v.vec[0] = hit ? hit_p[0] : 0.0f;
                    v.vec[1] = hit ? hit_p[1] : 0.0f;
                    v.vec[2] = hit ? hit_p[2] : 0.0f;
                    v.vec[3] = hit ? hit_t    : -1.0f;
                    v.vec[4] = hit ? hit_n[0] : 0.0f;
                    v.vec[5] = hit ? hit_n[1] : 1.0f;
                    v.vec[6] = hit ? hit_n[2] : 0.0f;
                    v.vec[7] = hit ? (float)hit_tag   : 0.0f;
                    v.vec[8] = hit ? (float)hit_actor : 0.0f;
                    return v;
                }
                case BFN_MESH_RAYCAST: {
                    LogoVal a0 = eval_arg_named(vm, args, ac, "name", 0, eval_arg_named(vm, args, ac, "origin", 0, make_num(0)));
                    bool named_mode = (a0.type == VAL_STR || a0.type == VAL_SYM);
                    float ox = vm->turtle.x, oy = vm->turtle.y, oz = vm->turtle.z;
                    float dx = vm->turtle.fx, dy = vm->turtle.fy, dz = vm->turtle.fz;
                    float max_d = 45.0f;
                    float hit_t = -1.0f, hit_p[3] = {0, 0, 0}, hit_n[3] = {0, 1, 0};
                    int midx = -1, mact = 0;
                    bool hit = false;
                    if (named_mode) {
                        LogoVal ov = eval_arg_named(vm, args, ac, "origin", 1, make_num(0));
                        LogoVal dv = eval_arg_named(vm, args, ac, "dir", 2, make_num(0));
                        if (ov.type == VAL_VEC3 && ov.list_len >= 3) { ox = ov.vec[0]; oy = ov.vec[1]; oz = ov.vec[2]; }
                        if (dv.type == VAL_VEC3 && dv.list_len >= 3) { dx = dv.vec[0]; dy = dv.vec[1]; dz = dv.vec[2]; }
                        max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 3, make_num(45.0)));
                        LogoVal pv = eval_arg_named(vm, args, ac, "pos", -1, make_num(0));
                        const float *opt_p = (pv.type == VAL_VEC3 && pv.list_len >= 3) ? pv.vec : NULL;
                        float sc = (float)val_as_num(eval_arg_named(vm, args, ac, "scale", -1, make_num(1.0)));
                        hit = sdf_mesh_raycast_named(&vm->scene, val_cstr(&a0), ox, oy, oz, dx, dy, dz,
                                                     max_d, opt_p, sc, &hit_t, hit_p, hit_n);
                    } else {
                        if (a0.type == VAL_VEC3 && a0.list_len >= 3) { ox = a0.vec[0]; oy = a0.vec[1]; oz = a0.vec[2]; }
                        LogoVal dv = eval_arg_named(vm, args, ac, "dir", 1, make_num(0));
                        if (dv.type == VAL_VEC3 && dv.list_len >= 3) { dx = dv.vec[0]; dy = dv.vec[1]; dz = dv.vec[2]; }
                        max_d = (float)val_as_num(eval_arg_named(vm, args, ac, "max_dist", 2, make_num(45.0)));
                        hit = sdf_mesh_raycast_scene(&vm->scene, ox, oy, oz, dx, dy, dz,
                                                     max_d, &hit_t, hit_p, hit_n, &midx, &mact);
                    }
                    float dl = sqrtf(dx * dx + dy * dy + dz * dz);
                    float end_x = hit ? hit_p[0] : (ox + (dl > 1e-6f ? dx / dl : 0.0f) * fminf(max_d, 6.0f));
                    float end_y = hit ? hit_p[1] : (oy + (dl > 1e-6f ? dy / dl : 0.0f) * fminf(max_d, 6.0f));
                    float end_z = hit ? hit_p[2] : (oz + (dl > 1e-6f ? dz / dl : 0.0f) * fminf(max_d, 6.0f));
                    record_debug_probe(vm, 2, ox, oy, oz, end_x, end_y, end_z,
                                       hit_n[0], hit_n[1], hit_n[2], hit, hit ? (midx + 1) : 0);
                    LogoVal v = {0};
                    v.type = VAL_VEC3;
                    v.list_len = 9;
                    v.vec[0] = hit ? hit_p[0] : 0.0f;
                    v.vec[1] = hit ? hit_p[1] : 0.0f;
                    v.vec[2] = hit ? hit_p[2] : 0.0f;
                    v.vec[3] = hit ? hit_t    : -1.0f;
                    v.vec[4] = hit ? hit_n[0] : 0.0f;
                    v.vec[5] = hit ? hit_n[1] : 1.0f;
                    v.vec[6] = hit ? hit_n[2] : 0.0f;
                    v.vec[7] = hit ? (float)midx : -1.0f;
                    v.vec[8] = hit ? (float)mact : 0.0f;
                    return v;
                }
                default: {
                    /* User-defined procedure call inside expression (`return expr`) */
                    Stmt *proc = find_proc(vm, fn);
                    if (proc) {
                        if (vm->call_depth >= LOGO_MAX_STACK - 1) {
                            vm_error(vm, e->line, "Recursion depth limit reached in '%s'", fn);
                            return make_num(0);
                        }
                        LogoVal evaled[LOGO_MAX_PARAMS];
                        int pc = proc->as.proc_stmt.param_count;
                        for (int i = 0; i < pc; i++) {
                            evaled[i] = eval_arg_named(vm, args, ac, proc->as.proc_stmt.params[i], i, make_num(0));
                        }
                        int saved_locals = vm->local_count;
                        bool saved_stopping = vm->stopping;
                        LogoVal saved_ret = vm->return_val;
                        vm->stopping = false;
                        vm->return_val = make_num(0);
                        vm->frame_base[vm->call_depth++] = saved_locals;
                        for (int i = 0; i < pc; i++) {
                            declare_var(vm, proc->as.proc_stmt.params[i], evaled[i], true);
                        }
                        exec_list(vm, &proc->as.proc_stmt.body);
                        LogoVal res = vm->return_val;
                        vm->call_depth--;
                        vm->local_count = saved_locals;
                        vm->stopping = saved_stopping;
                        vm->return_val = saved_ret;
                        return res;
                    }
                    vm_error(vm, e->line, "Unknown function '%s'", fn);
                    return make_num(0);
                }
            }
        }
    }
    return make_num(0);
}

/* ============================================================================
 *  Statement Execution
 * ============================================================================ */

static void push_turtle(LogoVM *vm) {
    if (vm->turtle_sp < LOGO_MAX_TURTLE_STK) {
        vm->turtle_stack[vm->turtle_sp++] = vm->turtle;
    }
}

static void pop_turtle(LogoVM *vm) {
    if (vm->turtle_sp > 0) {
        vm->turtle = vm->turtle_stack[--vm->turtle_sp];
    }
}

static void turtle_forward(LogoVM *vm, float dist) {
    if (vm->recording_profile) {
        if (vm->prof_count == 0) {
            profile_push_pt(vm, vm->prof_tx, vm->prof_ty);
        }
        float rad = vm->prof_heading * DEG2RAD_F;
        vm->prof_tx += sinf(rad) * dist;
        vm->prof_ty += cosf(rad) * dist;
        profile_push_pt(vm, vm->prof_tx, vm->prof_ty);
        return;
    }

    if (vm->scene.mode == RENDER_MODE_3D) {
        vm->turtle.x += vm->turtle.fx * dist;
        vm->turtle.y += vm->turtle.fy * dist;
        vm->turtle.z += vm->turtle.fz * dist;
        return;
    }

    /* 2D & Retro: heading 0 = up (+Y in 2D centered coords, -Y in retro top-left coords) */
    float rad = vm->turtle.heading * DEG2RAD_F;
    float dx = sinf(rad) * dist;
    float dy = (vm->scene.mode == RENDER_MODE_RETRO) ? (-cosf(rad) * dist) : (cosf(rad) * dist);
    float nx = vm->turtle.x + dx;
    float ny = vm->turtle.y + dy;

    if (vm->recording_fill) {
        if (vm->fill_count < LOGO_MAX_FILL_PTS) {
            vm->fill_x[vm->fill_count] = nx;
            vm->fill_y[vm->fill_count] = ny;
            vm->fill_count++;
        }
    } else if (vm->turtle.pen_down) {
        Prim2D p = {0};
        p.type = PRIM2D_SEGMENT;
        p.x0 = vm->turtle.x; p.y0 = vm->turtle.y;
        p.x1 = nx;           p.y1 = ny;
        p.radius = vm->turtle.pen_width * 0.5f;
        p.r = vm->turtle.color[0];
        p.g = vm->turtle.color[1];
        p.b = vm->turtle.color[2];
        p.a = vm->turtle.color[3];
        p.glow = vm->turtle.glow;
        p.blend = vm->turtle.blend;
        emit_prim2d(vm, p);
    }

    vm->turtle.x = nx;
    vm->turtle.y = ny;
}

static BufferPass *find_or_create_buffer(LogoVM *vm, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < vm->buffers.count; i++) {
        if (strcmp(vm->buffers.items[i].name, name) == 0) {
            return &vm->buffers.items[i];
        }
    }
    if (vm->buffers.count >= LOGO_MAX_BUFFERS) return NULL;
    BufferPass *bp = &vm->buffers.items[vm->buffers.count++];
    memset(bp, 0, sizeof(*bp));
    snprintf(bp->name, sizeof(bp->name), "%s", name);
    bp->clear = true;
    return bp;
}

static void exec_fx_call(LogoVM *vm, Expr *fx_expr) {
    if (!fx_expr) return;
    if (fx_expr->kind == EXPR_CALL) {
        const char *fn = fx_expr->as.call.name;
        CallArg *a = fx_expr->as.call.args;
        int ac = fx_expr->as.call.arg_count;
        if (seq(fn, "crt")) {
            vm->scene.crt_enabled = true;
            vm->scene.crt_scanlines = (float)val_as_num(eval_arg_named(vm, a, ac, "scanlines", 0, make_num(0.35)));
            vm->scene.crt_curve     = (float)val_as_num(eval_arg_named(vm, a, ac, "curve", 1, make_num(0.12)));
        } else if (seq(fn, "bloom")) {
            vm->scene.bloom_enabled  = true;
            vm->scene.bloom_strength = (float)val_as_num(eval_arg_named(vm, a, ac, "strength", 0, make_num(0.6)));
            vm->scene.bloom_radius   = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 1, make_num(10.0)));
        } else if (seq(fn, "vignette")) {
            vm->scene.vignette = (float)val_as_num(eval_arg_named(vm, a, ac, "strength", 0, make_num(0.3)));
        } else if (seq(fn, "resolution") || seq(fn, "scale")) {
            if (has_arg(a, ac, "w", -1) || has_arg(a, ac, "h", 1)) {
                int cw = (int)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(640)));
                int ch = (int)val_as_num(eval_arg_named(vm, a, ac, "h", 1, make_num(360)));
                vm->scene.custom_res_w = cw < 32 ? 32 : (cw > 3840 ? 3840 : cw);
                vm->scene.custom_res_h = ch < 32 ? 32 : (ch > 2160 ? 2160 : ch);
                vm->scene.res_scale = 0.0f;
            } else {
                float sc = (float)val_as_num(eval_arg_named(vm, a, ac, "scale", 0, make_num(1.0)));
                vm->scene.res_scale = fminf(fmaxf(sc, 0.125f), 2.0f);
                vm->scene.custom_res_w = 0;
                vm->scene.custom_res_h = 0;
            }
        } else if (seq(fn, "retro")) {
            vm->scene.retro_fx_enabled = true;
            vm->scene.retro_w = (int)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(320)));
            vm->scene.retro_h = (int)val_as_num(eval_arg_named(vm, a, ac, "h", 1, make_num(180)));
            if (vm->scene.retro_w < 64) vm->scene.retro_w = 64;
            if (vm->scene.retro_h < 36) vm->scene.retro_h = 36;
            LogoVal d = eval_arg_named(vm, a, ac, "dither", 2, make_sym("bayer"));
            vm->scene.retro_dither = val_truthy(d);
            LogoVal pal = eval_arg_named(vm, a, ac, "palette", 3, make_sym("none"));
            if (pal.type == VAL_SYM || pal.type == VAL_STR) {
                vm->scene.palette = parse_palette_sym(pal.str);
            }
        } else if (seq(fn, "fog")) {
            vm->scene.fog_enabled = true;
            LogoVal col = eval_arg_named(vm, a, ac, "color", 0, make_color(0.06f, 0.22f, 0.06f, 1.0f));
            vm->scene.fog_color[0] = col.vec[0];
            vm->scene.fog_color[1] = col.vec[1];
            vm->scene.fog_color[2] = col.vec[2];
            vm->scene.fog_near = (float)val_as_num(eval_arg_named(vm, a, ac, "near", 1, make_num(6.0)));
            vm->scene.fog_far  = (float)val_as_num(eval_arg_named(vm, a, ac, "far", 2, make_num(18.0)));
        } else if (seq(fn, "shader")) {
            LogoVal src = eval_arg_named(vm, a, ac, "path", 0,
                          eval_arg_named(vm, a, ac, "code", 0, make_sym("")));
            const char *txt = src.long_str ? src.long_str : src.str;
            if (txt[0]) {
                vm->scene.custom_shader_enabled = true;
                bool is_inline = (strchr(txt, '\n') != NULL) || (strncmp(txt, "#version", 8) == 0);
                if (is_inline) {
                    vm->scene.custom_shader_code = txt;
                    vm->scene.custom_shader_path[0] = '\0';
                } else {
                    vm->scene.custom_shader_code = NULL;
                    snprintf(vm->scene.custom_shader_path, sizeof(vm->scene.custom_shader_path), "%s", txt);
                }
                vm->scene.custom_params[0] = (float)val_as_num(eval_arg_named(vm, a, ac, "p0", 1,
                    eval_arg_named(vm, a, ac, "amount", 1, eval_arg_named(vm, a, ac, "strength", 1, make_num(0.0)))));
                vm->scene.custom_params[1] = (float)val_as_num(eval_arg_named(vm, a, ac, "p1", 2,
                    eval_arg_named(vm, a, ac, "speed", 2, make_num(1.0))));
                vm->scene.custom_params[2] = (float)val_as_num(eval_arg_named(vm, a, ac, "p2", 3,
                    eval_arg_named(vm, a, ac, "scale", 3, make_num(1.0))));
                vm->scene.custom_params[3] = (float)val_as_num(eval_arg_named(vm, a, ac, "p3", 4,
                    eval_arg_named(vm, a, ac, "mix", 4, make_num(1.0))));
                LogoVal tv = eval_arg_named(vm, a, ac, "tex", -1,
                             eval_arg_named(vm, a, ac, "buffer", -1, make_sym("")));
                snprintf(vm->scene.custom_shader_tex, sizeof(vm->scene.custom_shader_tex), "%s", val_cstr(&tv));
            }
        }
    }
}

static void exec_cmd(LogoVM *vm, Stmt *s) {
    const char *cmd = s->as.cmd_stmt.name;
    CallArg *a = s->as.cmd_stmt.args;
    int ac = s->as.cmd_stmt.arg_count;

    switch (s->as.cmd_stmt.cmd_id) {
        /* ---- Mode & Global Render Config ---- */
        case BCMD_MODE: {
            if (ac >= 1 && a[0].value->kind == EXPR_CALL) {
                const char *mname = a[0].value->as.call.name;
                CallArg *ma = a[0].value->as.call.args;
                int mac = a[0].value->as.call.arg_count;
                if (seq(mname, "retro")) {
                    vm->scene.mode = RENDER_MODE_RETRO;
                    vm->scene.retro_fx_enabled = true;
                    vm->scene.retro_w = (int)val_as_num(eval_arg_named(vm, ma, mac, "w", 0, make_num(320)));
                    vm->scene.retro_h = (int)val_as_num(eval_arg_named(vm, ma, mac, "h", 1, make_num(180)));
                    vm->scene.retro_dither = false;
                } else {
                    vm->scene.mode = seq(mname, "3d") ? RENDER_MODE_3D : RENDER_MODE_2D;
                    if (has_arg(ma, mac, "w", -1) || has_arg(ma, mac, "h", 1)) {
                        int cw = (int)val_as_num(eval_arg_named(vm, ma, mac, "w", 0, make_num(640)));
                        int ch = (int)val_as_num(eval_arg_named(vm, ma, mac, "h", 1, make_num(360)));
                        vm->scene.custom_res_w = cw < 32 ? 32 : cw;
                        vm->scene.custom_res_h = ch < 32 ? 32 : ch;
                        vm->scene.res_scale = 0.0f;
                    } else if (mac >= 1) {
                        float sc = (float)val_as_num(eval_arg_named(vm, ma, mac, "scale", 0, make_num(1.0)));
                        vm->scene.res_scale = fminf(fmaxf(sc, 0.125f), 2.0f);
                    }
                }
            } else if (ac >= 1) {
                LogoVal v = eval_expr(vm, a[0].value);
                if (seq(v.str, "retro")) {
                    vm->scene.mode = RENDER_MODE_RETRO;
                    vm->scene.retro_fx_enabled = true;
                } else if (seq(v.str, "3d")) {
                    vm->scene.mode = RENDER_MODE_3D;
                } else {
                    vm->scene.mode = RENDER_MODE_2D;
                }
            }
            return;
        }

        case BCMD_PALETTE: {
            LogoVal v = eval_arg_named(vm, a, ac, "name", 0, make_sym("none"));
            vm->scene.palette = parse_palette_sym(v.str);
            return;
        }

        case BCMD_FX:
            if (ac >= 1) exec_fx_call(vm, a[0].value);
            return;

        case BCMD_SDF_SHADER: {
            LogoVal src = eval_arg_named(vm, a, ac, "code", 0, make_sym(""));
            const char *txt = src.long_str ? src.long_str : src.str;
            vm->scene.sdf_shader_code = (txt && txt[0]) ? txt : NULL;
            return;
        }

        case BCMD_MAT_SHADER: {
            LogoVal src = eval_arg_named(vm, a, ac, "code", 0, make_sym(""));
            const char *txt = src.long_str ? src.long_str : src.str;
            vm->scene.mat_shader_code = (txt && txt[0]) ? txt : NULL;
            return;
        }

        case BCMD_PLAY: {
            LogoVal path = eval_arg_named(vm, a, ac, "path", 0, make_sym(""));
            float vol   = (float)val_as_num(eval_arg_named(vm, a, ac, "volume", 1, make_num(1.0)));
            float pitch = (float)val_as_num(eval_arg_named(vm, a, ac, "pitch", 2, make_num(1.0)));
            const char *ps = val_cstr(&path);
            if (ps[0] && vm->input.play_sound) {
                vm->input.play_sound(ps, vol, pitch);
            }
            return;
        }

        case BCMD_SYNTH: {
            int wave = 1; /* 0=sine, 1=square, 2=saw, 3=triangle, 4=noise */
            float freq = 440.0f, slide = 0.0f, dur = 0.15f, vol = 0.45f, duty = 0.5f;
            int pos_off = 0;
            if (has_arg(a, ac, "wave", -1)) {
                LogoVal wv = eval_arg_named(vm, a, ac, "wave", -1, make_sym("square"));
                const char *ws = val_cstr(&wv);
                if (seq(ws, "sine") || seq(ws, "sin")) wave = 0;
                else if (seq(ws, "saw") || seq(ws, "sawtooth")) wave = 2;
                else if (seq(ws, "triangle") || seq(ws, "tri")) wave = 3;
                else if (seq(ws, "noise")) wave = 4;
                else wave = 1;
            } else if (has_arg(a, ac, "", 0)) {
                LogoVal a0 = eval_arg_named(vm, a, ac, "", 0, make_num(440.0));
                if (a0.type == VAL_SYM || a0.type == VAL_STR) {
                    const char *ws = val_cstr(&a0);
                    if (seq(ws, "sine") || seq(ws, "sin")) wave = 0;
                    else if (seq(ws, "saw") || seq(ws, "sawtooth")) wave = 2;
                    else if (seq(ws, "triangle") || seq(ws, "tri")) wave = 3;
                    else if (seq(ws, "noise")) wave = 4;
                    else wave = 1;
                    pos_off = 1;
                } else {
                    freq = (float)val_as_num(a0);
                    pos_off = -1;
                }
            }
            if (has_arg(a, ac, "freq", -1)) {
                freq = (float)val_as_num(eval_arg_named(vm, a, ac, "freq", -1, make_num(440.0)));
            } else if (pos_off == 1 && has_arg(a, ac, "", 1)) {
                freq = (float)val_as_num(eval_arg_named(vm, a, ac, "", 1, make_num(440.0)));
            }
            int dur_pos = (pos_off == 1) ? 2 : 1;
            int vol_pos = (pos_off == 1) ? 3 : 2;
            dur   = (float)val_as_num(eval_arg_named(vm, a, ac, "dur", dur_pos, make_num(0.15)));
            vol   = (float)val_as_num(eval_arg_named(vm, a, ac, "vol", vol_pos,
                        eval_arg_named(vm, a, ac, "volume", -1, make_num(0.45))));
            slide = (float)val_as_num(eval_arg_named(vm, a, ac, "slide", -1, make_num(0.0)));
            duty  = (float)val_as_num(eval_arg_named(vm, a, ac, "duty", -1, make_num(0.5)));
            if (vm->input.play_synth) {
                vm->input.play_synth(wave, freq, slide, dur, vol, duty);
            }
            return;
        }

        case BCMD_CLEAR: {
            LogoVal c = eval_arg_named(vm, a, ac, "color", 0, make_color(0, 0, 0, 1));
            vm->scene.clear_r = c.vec[0];
            vm->scene.clear_g = c.vec[1];
            vm->scene.clear_b = c.vec[2];
            return;
        }

        case BCMD_SKY: {
            if (ac >= 1 && a[0].value->kind == EXPR_CALL && seq(a[0].value->as.call.name, "gradient")) {
                CallArg *ga = a[0].value->as.call.args;
                int gac = a[0].value->as.call.arg_count;
                LogoVal top = eval_arg_named(vm, ga, gac, "top", 0, make_color(0.06f, 0.09f, 0.16f, 1.0f));
                LogoVal bot = eval_arg_named(vm, ga, gac, "bottom", 1, make_color(0.12f, 0.11f, 0.29f, 1.0f));
                vm->scene.sky_gradient = true;
                memcpy(vm->scene.sky_top, top.vec, 3 * sizeof(float));
                memcpy(vm->scene.sky_bot, bot.vec, 3 * sizeof(float));
            } else if (ac >= 1) {
                LogoVal c = eval_expr(vm, a[0].value);
                vm->scene.sky_gradient = false;
                memcpy(vm->scene.sky_top, c.vec, 3 * sizeof(float));
                memcpy(vm->scene.sky_bot, c.vec, 3 * sizeof(float));
            }
            return;
        }

        case BCMD_LIGHT: {
            if (ac >= 1 && a[0].value->kind == EXPR_CALL) {
                CallArg *la = a[0].value->as.call.args;
                int lac = a[0].value->as.call.arg_count;
                LogoVal dir = eval_arg_named(vm, la, lac, "dir", 0, (LogoVal){.type=VAL_VEC3, .vec={-1,-2,-1,0}});
                LogoVal col = eval_arg_named(vm, la, lac, "color", 1, make_color(1, 0.94f, 0.85f, 1));
                LogoVal sh  = eval_arg_named(vm, la, lac, "shadows", 2, make_sym("soft"));
                vm->scene.light_dir[0] = dir.vec[0];
                vm->scene.light_dir[1] = dir.vec[1];
                vm->scene.light_dir[2] = dir.vec[2];
                vec3_norm(&vm->scene.light_dir[0], &vm->scene.light_dir[1], &vm->scene.light_dir[2]);
                memcpy(vm->scene.light_color, col.vec, 3 * sizeof(float));
                vm->scene.light_shadows = val_truthy(sh);
            }
            return;
        }

        case BCMD_CAMERA: {
            if (vm->scene.mode != RENDER_MODE_3D) {
                if (has_arg(a, ac, "pos", -1)) {
                    LogoVal pv = eval_arg_named(vm, a, ac, "pos", -1, make_num(0));
                    if (pv.type == VAL_VEC3 && pv.list_len >= 2) {
                        vm->scene.cam2d_x = pv.vec[0];
                        vm->scene.cam2d_y = pv.vec[1];
                        vm->scene.cam2d_has_pos = true;
                    }
                } else if (has_arg(a, ac, "x", 0)) {
                    LogoVal a0 = eval_arg_named(vm, a, ac, "x", 0, make_num(0));
                    if (a0.type == VAL_VEC3 && a0.list_len >= 2) {
                        vm->scene.cam2d_x = a0.vec[0];
                        vm->scene.cam2d_y = a0.vec[1];
                        vm->scene.cam2d_has_pos = true;
                        if (has_arg(a, ac, "zoom", 1))
                            vm->scene.cam2d_zoom = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "zoom", 1, make_num(1.0))), 0.05f);
                        if (has_arg(a, ac, "rot", 2))
                            vm->scene.cam2d_rot = (float)val_as_num(eval_arg_named(vm, a, ac, "rot", 2, make_num(0.0)));
                        return;
                    } else if (has_arg(a, ac, "y", 1)) {
                        vm->scene.cam2d_x = (float)val_as_num(a0);
                        vm->scene.cam2d_y = (float)val_as_num(eval_arg_named(vm, a, ac, "y", 1, make_num(0)));
                        vm->scene.cam2d_has_pos = true;
                        if (has_arg(a, ac, "zoom", 2))
                            vm->scene.cam2d_zoom = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "zoom", 2, make_num(1.0))), 0.05f);
                        if (has_arg(a, ac, "rot", 3))
                            vm->scene.cam2d_rot = (float)val_as_num(eval_arg_named(vm, a, ac, "rot", 3, make_num(0.0)));
                        return;
                    }
                }
                if (has_arg(a, ac, "zoom", -1)) {
                    vm->scene.cam2d_zoom = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "zoom", -1, make_num(1.0))), 0.05f);
                }
                if (has_arg(a, ac, "rot", -1)) {
                    vm->scene.cam2d_rot = (float)val_as_num(eval_arg_named(vm, a, ac, "rot", -1, make_num(0.0)));
                }
                return;
            }
            LogoVal pos  = eval_arg_named(vm, a, ac, "pos", 0, (LogoVal){.type=VAL_VEC3, .vec={0,4,10,0}});
            LogoVal look = eval_arg_named(vm, a, ac, "look", 1, (LogoVal){.type=VAL_VEC3, .vec={0,1.5f,0,0}});
            float fov    = (float)val_as_num(eval_arg_named(vm, a, ac, "fov", 2, make_num(48.0)));
            memcpy(vm->scene.cam_pos, pos.vec, 3 * sizeof(float));
            memcpy(vm->scene.cam_look, look.vec, 3 * sizeof(float));
            vm->scene.cam_fov = fov;
            return;
        }

        /* ---- Turtle Movement & Orientation ---- */
        case BCMD_FD: {
            float d = (float)val_as_num(eval_arg_named(vm, a, ac, "dist", 0, make_num(0)));
            turtle_forward(vm, d);
            return;
        }
        case BCMD_BK: {
            float d = (float)val_as_num(eval_arg_named(vm, a, ac, "dist", 0, make_num(0)));
            turtle_forward(vm, -d);
            return;
        }
        case BCMD_RT: {
            float deg = (float)val_as_num(eval_arg_named(vm, a, ac, "deg", 0, make_num(0)));
            if (vm->recording_profile) {
                vm->prof_heading += deg;
                return;
            }
            vm->turtle.heading += deg;
            if (vm->scene.mode == RENDER_MODE_3D) {
                float rad = -deg * DEG2RAD_F;
                vec3_rotate_axis(&vm->turtle.fx, &vm->turtle.fy, &vm->turtle.fz,
                                 vm->turtle.ux, vm->turtle.uy, vm->turtle.uz, rad);
                turtle_reortho(&vm->turtle);
            }
            return;
        }
        case BCMD_LT: {
            float deg = (float)val_as_num(eval_arg_named(vm, a, ac, "deg", 0, make_num(0)));
            if (vm->recording_profile) {
                vm->prof_heading -= deg;
                return;
            }
            vm->turtle.heading -= deg;
            if (vm->scene.mode == RENDER_MODE_3D) {
                float rad = deg * DEG2RAD_F;
                vec3_rotate_axis(&vm->turtle.fx, &vm->turtle.fy, &vm->turtle.fz,
                                 vm->turtle.ux, vm->turtle.uy, vm->turtle.uz, rad);
                turtle_reortho(&vm->turtle);
            }
            return;
        }
        case BCMD_PT: {
            float px = (float)val_as_num(eval_arg_named(vm, a, ac, "x", 0, make_num(0)));
            float py = (float)val_as_num(eval_arg_named(vm, a, ac, "y", 1, make_num(0)));
            if (vm->recording_profile) {
                vm->prof_tx = px;
                vm->prof_ty = py;
                profile_push_pt(vm, px, py);
            } else if (vm->recording_fill) {
                vm->turtle.x = px;
                vm->turtle.y = py;
                if (vm->fill_count < LOGO_MAX_FILL_PTS) {
                    vm->fill_x[vm->fill_count] = px;
                    vm->fill_y[vm->fill_count] = py;
                    vm->fill_count++;
                }
            }
            return;
        }
        case BCMD_ANCHOR: {
            LogoVal v = eval_arg_named(vm, a, ac, "mode", 0, make_sym("center"));
            vm->turtle.anchor = parse_anchor_sym(v.str, ANCHOR_CENTER);
            return;
        }
        case BCMD_EXPORT_MESH: {
            LogoVal a0 = eval_arg_named(vm, a, ac, "name", 0, eval_arg_named(vm, a, ac, "path", 0, make_sym("")));
            LogoVal a1 = eval_arg_named(vm, a, ac, "path", 1, make_sym(""));
            const char *s0 = val_cstr(&a0);
            const char *s1 = val_cstr(&a1);
            BakedMeshAsset *baked = s0[0] ? find_baked_mesh(vm, s0) : NULL;
            if (baked && s1[0]) {
                SdfMesh m = {
                    .positions = baked->positions,
                    .normals = baked->normals,
                    .colors = baked->colors,
                    .indices = baked->indices,
                    .vert_count = baked->vert_count,
                    .tri_count = baked->tri_count
                };
                sdf_export_mesh_data(&m, s1);
                return;
            }
            int res = (int)val_as_num(eval_arg_named(vm, a, ac, "res", 1, make_num(48)));
            LogoVal vmin = eval_arg_named(vm, a, ac, "min", 2, make_num(0));
            LogoVal vmax = eval_arg_named(vm, a, ac, "max", 3, make_num(0));
            const float *pmin = (vmin.type == VAL_VEC3 && vmin.list_len >= 3) ? vmin.vec : NULL;
            const float *pmax = (vmax.type == VAL_VEC3 && vmax.list_len >= 3) ? vmax.vec : NULL;
            if (s0[0]) {
                sdf_export_mesh(&vm->scene, s0, res, pmin, pmax, NULL, NULL);
            }
            return;
        }
        case BCMD_ALIGN_UP: {
            float nx, ny, nz;
            LogoVal v0 = eval_arg_named(vm, a, ac, "normal", 0, make_num(0));
            if (v0.type == VAL_VEC3 && v0.list_len >= 3) {
                nx = v0.vec[0]; ny = v0.vec[1]; nz = v0.vec[2];
            } else {
                nx = (float)val_as_num(eval_arg_named(vm, a, ac, "x", 0, make_num(0)));
                ny = (float)val_as_num(eval_arg_named(vm, a, ac, "y", 1, make_num(1)));
                nz = (float)val_as_num(eval_arg_named(vm, a, ac, "z", 2, make_num(0)));
            }
            float len = sqrtf(nx * nx + ny * ny + nz * nz);
            if (len > 1e-6f) {
                nx /= len; ny /= len; nz /= len;
                float dot = vm->turtle.fx * nx + vm->turtle.fy * ny + vm->turtle.fz * nz;
                float fx = vm->turtle.fx - dot * nx;
                float fy = vm->turtle.fy - dot * ny;
                float fz = vm->turtle.fz - dot * nz;
                if (fx * fx + fy * fy + fz * fz < 1e-5f) {
                    if (fabsf(ny) < 0.9f) { fx = 0.0f; fy = 1.0f; fz = 0.0f; }
                    else                  { fx = 0.0f; fy = 0.0f; fz = 1.0f; }
                    dot = fx * nx + fy * ny + fz * nz;
                    fx -= dot * nx; fy -= dot * ny; fz -= dot * nz;
                }
                vm->turtle.ux = nx; vm->turtle.uy = ny; vm->turtle.uz = nz;
                vm->turtle.fx = fx; vm->turtle.fy = fy; vm->turtle.fz = fz;
                turtle_reortho(&vm->turtle);
            }
            return;
        }
        case BCMD_ORIENT: {
            LogoVal fv = eval_arg_named(vm, a, ac, "fwd", 0, (LogoVal){.type=VAL_VEC3, .list_len=3, .vec={0,0,1,0}});
            LogoVal uv = eval_arg_named(vm, a, ac, "up",  1, (LogoVal){.type=VAL_VEC3, .list_len=3, .vec={0,1,0,0}});
            if (fv.type == VAL_VEC3 && fv.list_len >= 3) {
                float fl = sqrtf(fv.vec[0]*fv.vec[0] + fv.vec[1]*fv.vec[1] + fv.vec[2]*fv.vec[2]);
                if (fl > 1e-6f) {
                    vm->turtle.fx = fv.vec[0] / fl;
                    vm->turtle.fy = fv.vec[1] / fl;
                    vm->turtle.fz = fv.vec[2] / fl;
                }
            }
            if (uv.type == VAL_VEC3 && uv.list_len >= 3) {
                float ul = sqrtf(uv.vec[0]*uv.vec[0] + uv.vec[1]*uv.vec[1] + uv.vec[2]*uv.vec[2]);
                if (ul > 1e-6f) {
                    vm->turtle.ux = uv.vec[0] / ul;
                    vm->turtle.uy = uv.vec[1] / ul;
                    vm->turtle.uz = uv.vec[2] / ul;
                }
            }
            if (fabsf(vm->turtle.fx * vm->turtle.ux + vm->turtle.fy * vm->turtle.uy + vm->turtle.fz * vm->turtle.uz) > 0.99f) {
                if (fabsf(vm->turtle.fy) < 0.9f) { vm->turtle.ux = 0; vm->turtle.uy = 1; vm->turtle.uz = 0; }
                else                              { vm->turtle.ux = 0; vm->turtle.uy = 0; vm->turtle.uz = 1; }
            }
            turtle_reortho(&vm->turtle);
            return;
        }
        case BCMD_PITCH: {
            float deg = (float)val_as_num(eval_arg_named(vm, a, ac, "deg", 0, make_num(0)));
            float rad = -deg * DEG2RAD_F;
            vec3_rotate_axis(&vm->turtle.fx, &vm->turtle.fy, &vm->turtle.fz,
                             vm->turtle.rx, vm->turtle.ry, vm->turtle.rz, rad);
            vec3_rotate_axis(&vm->turtle.ux, &vm->turtle.uy, &vm->turtle.uz,
                             vm->turtle.rx, vm->turtle.ry, vm->turtle.rz, rad);
            turtle_reortho(&vm->turtle);
            return;
        }
        case BCMD_DOWN: {
            float deg = (float)val_as_num(eval_arg_named(vm, a, ac, "deg", 0, make_num(0)));
            float rad = deg * DEG2RAD_F;
            vec3_rotate_axis(&vm->turtle.fx, &vm->turtle.fy, &vm->turtle.fz,
                             vm->turtle.rx, vm->turtle.ry, vm->turtle.rz, rad);
            vec3_rotate_axis(&vm->turtle.ux, &vm->turtle.uy, &vm->turtle.uz,
                             vm->turtle.rx, vm->turtle.ry, vm->turtle.rz, rad);
            turtle_reortho(&vm->turtle);
            return;
        }
        case BCMD_ROLL: {
            float deg = (float)val_as_num(eval_arg_named(vm, a, ac, "deg", 0, make_num(0)));
            float rad = deg * DEG2RAD_F;
            vec3_rotate_axis(&vm->turtle.ux, &vm->turtle.uy, &vm->turtle.uz,
                             vm->turtle.fx, vm->turtle.fy, vm->turtle.fz, rad);
            turtle_reortho(&vm->turtle);
            return;
        }
        case BCMD_PU: vm->turtle.pen_down = false; return;
        case BCMD_PD: vm->turtle.pen_down = true;  return;
        case BCMD_HOME:
            vm->turtle.x = vm->turtle.y = vm->turtle.z = 0.0f;
            vm->turtle.heading = 0.0f;
            vm->turtle.fx = 0; vm->turtle.fy = 0; vm->turtle.fz = 1;
            vm->turtle.ux = 0; vm->turtle.uy = 1; vm->turtle.uz = 0;
            vm->turtle.rx = 1; vm->turtle.ry = 0; vm->turtle.rz = 0;
            return;
        case BCMD_LOOK_AT: {
            uint32_t h = (uint32_t)val_as_num(eval_arg_named(vm, a, ac, "target", 0, make_num(0)));
            int idx = find_actor_by_handle(vm, h);
            if (idx < 0) return;
            float dx = vm->actors[idx].turtle.x - vm->turtle.x;
            float dy = vm->actors[idx].turtle.y - vm->turtle.y;
            float dz = vm->actors[idx].turtle.z - vm->turtle.z;
            if (vm->scene.mode == RENDER_MODE_3D) {
                if (dx * dx + dy * dy + dz * dz > 1e-6f) {
                    vm->turtle.fx = dx; vm->turtle.fy = dy; vm->turtle.fz = dz;
                    vm->turtle.ux = 0.0f; vm->turtle.uy = 1.0f; vm->turtle.uz = 0.0f;
                    if (fabsf(dy) > 0.99f * sqrtf(dx * dx + dy * dy + dz * dz)) {
                        vm->turtle.uy = 0.0f; vm->turtle.uz = 1.0f;
                    }
                    turtle_reortho(&vm->turtle);
                }
            } else if (vm->scene.mode == RENDER_MODE_RETRO) {
                vm->turtle.heading = atan2f(dx, -dy) * (float)(180.0 / M_PI);
            } else {
                vm->turtle.heading = atan2f(dx, dy) * (float)(180.0 / M_PI);
            }
            return;
        }

        /* ---- Style & Material ---- */
        case BCMD_COLOR: {
            LogoVal c = eval_arg_named(vm, a, ac, "c", 0, make_color(1, 1, 1, 1));
            memcpy(vm->turtle.color, c.vec, 4 * sizeof(float));
            return;
        }
        case BCMD_PEN_WIDTH:
            vm->turtle.pen_width = (float)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(2.0)));
            return;
        case BCMD_GLOW:
            vm->turtle.glow = (float)val_as_num(eval_arg_named(vm, a, ac, "g", 0, make_num(0.0)));
            return;
        case BCMD_BLEND: {
            LogoVal b = eval_arg_named(vm, a, ac, "mode", 0, make_sym("alpha"));
            vm->turtle.blend = seq(b.str, "add") ? LOGO_BLEND_ADD : LOGO_BLEND_ALPHA;
            return;
        }
        case BCMD_MATERIAL: {
            if (ac >= 1 && a[0].value->kind == EXPR_CALL) {
                const char *mn = a[0].value->as.call.name;
                CallArg *ma = a[0].value->as.call.args;
                int mac = a[0].value->as.call.arg_count;
                vm->turtle.metallic = 0.0f;
                vm->turtle.tex_slot = -1;
                vm->turtle.tex_scale = 1.0f;
                vm->turtle.emissive = 0.0f;
                vm->turtle.mat_p0 = 0.0f;
                vm->turtle.mat_p1 = 0.0f;

                if (seq(mn, "surface")) {
                    LogoVal col = eval_arg_named(vm, ma, mac, "color", 0, make_color(1, 1, 1, 1));
                    memcpy(vm->turtle.color, col.vec, 4 * sizeof(float));
                    vm->turtle.mat_type  = MAT3D_SURFACE;
                    vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "rough", 1, make_num(0.5)));
                    vm->turtle.metallic  = (float)val_as_num(eval_arg_named(vm, ma, mac, "metallic", 2, make_num(0.0)));
                    vm->turtle.emissive  = (float)val_as_num(eval_arg_named(vm, ma, mac, "emissive", 3, make_num(0.0)));
                    LogoVal tex = eval_arg_named(vm, ma, mac, "texture", -1, make_sym(""));
                    const char *txt = tex.long_str ? tex.long_str : tex.str;
                    if (txt[0]) vm->turtle.tex_slot = register_mat_texture(vm, txt);
                    vm->turtle.tex_scale = (float)val_as_num(eval_arg_named(vm, ma, mac, "scale", -1, make_num(1.0)));
                } else if (seq(mn, "texture")) {
                    LogoVal tex = eval_arg_named(vm, ma, mac, "src", 0,
                                      eval_arg_named(vm, ma, mac, "path", 0, make_sym("")));
                    const char *txt = tex.long_str ? tex.long_str : tex.str;
                    vm->turtle.tex_slot = register_mat_texture(vm, txt);
                    vm->turtle.tex_scale = (float)val_as_num(eval_arg_named(vm, ma, mac, "scale", 1, make_num(1.0)));
                    LogoVal tint = eval_arg_named(vm, ma, mac, "tint", 2,
                                       eval_arg_named(vm, ma, mac, "color", 2, make_color(1, 1, 1, 1)));
                    memcpy(vm->turtle.color, tint.vec, 4 * sizeof(float));
                    vm->turtle.mat_type  = MAT3D_SURFACE;
                    vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "rough", -1, make_num(0.55)));
                    vm->turtle.metallic  = (float)val_as_num(eval_arg_named(vm, ma, mac, "metallic", -1, make_num(0.0)));
                    vm->turtle.emissive  = (float)val_as_num(eval_arg_named(vm, ma, mac, "emissive", -1, make_num(0.0)));
                } else if (seq(mn, "custom")) {
                    vm->turtle.mat_type  = MAT3D_CUSTOM;
                    vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "id", 0, make_num(0.0)));
                    LogoVal col = eval_arg_named(vm, ma, mac, "color", 1, make_color(1, 1, 1, 1));
                    memcpy(vm->turtle.color, col.vec, 4 * sizeof(float));
                    vm->turtle.mat_p0   = (float)val_as_num(eval_arg_named(vm, ma, mac, "p0", 2, make_num(0.0)));
                    vm->turtle.mat_p1   = (float)val_as_num(eval_arg_named(vm, ma, mac, "p1", 3, make_num(0.0)));
                    vm->turtle.metallic = (float)val_as_num(eval_arg_named(vm, ma, mac, "p2", 4, make_num(0.0)));
                    vm->turtle.emissive = (float)val_as_num(eval_arg_named(vm, ma, mac, "p3", 5, make_num(0.0)));
                } else {
                    LogoVal col = eval_arg_named(vm, ma, mac, "color", 0, make_color(1, 1, 1, 1));
                    memcpy(vm->turtle.color, col.vec, 4 * sizeof(float));
                    if (seq(mn, "emissive")) {
                        vm->turtle.mat_type = MAT3D_EMISSIVE;
                        vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "strength", 1, make_num(2.0)));
                    } else if (seq(mn, "glossy")) {
                        vm->turtle.mat_type = MAT3D_GLOSSY;
                        vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "rough", 1, make_num(0.25)));
                    } else if (seq(mn, "stone")) {
                        vm->turtle.mat_type = MAT3D_STONE;
                        vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "rough", 1, make_num(0.5)));
                    } else if (seq(mn, "tiles")) {
                        vm->turtle.mat_type = MAT3D_TILES;
                        vm->turtle.mat_param = (float)val_as_num(eval_arg_named(vm, ma, mac, "size", 1, make_num(1.6)));
                    } else {
                        vm->turtle.mat_type = MAT3D_MATTE;
                        vm->turtle.mat_param = 0.0f;
                    }
                }
            }
            return;
        }

        /* ---- 2D / Retro Primitives & On-Canvas Text ---- */
        case BCMD_DOT: {
            float r = (float)val_as_num(eval_arg_named(vm, a, ac, "r", 0, make_num(2.0)));
            Prim2D p = {0};
            p.type = PRIM2D_CIRCLE;
            p.x0 = vm->turtle.x; p.y0 = vm->turtle.y;
            p.radius = r;
            p.r = vm->turtle.color[0]; p.g = vm->turtle.color[1];
            p.b = vm->turtle.color[2]; p.a = vm->turtle.color[3];
            p.glow = vm->turtle.glow;
            p.blend = vm->turtle.blend;
            emit_prim2d(vm, p);
            return;
        }
        case BCMD_RECT: {
            float w = (float)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(10.0)));
            float h = (float)val_as_num(eval_arg_named(vm, a, ac, "h", 1, make_num(10.0)));
            float rr = (float)val_as_num(eval_arg_named(vm, a, ac, "round", 2,
                           eval_arg_named(vm, a, ac, "bevel", -1, make_num(0.0))));
            Prim2D p = {0};
            p.type = PRIM2D_RECT;
            p.x0 = vm->turtle.x; p.y0 = vm->turtle.y;
            p.x2 = fmaxf(w * 0.5f, 0.001f);
            p.y2 = fmaxf(h * 0.5f, 0.001f);
            p.round_r = fminf(fmaxf(rr, 0.0f), fminf(p.x2, p.y2) * 0.98f);
            p.radius = vm->turtle.heading * DEG2RAD_F;
            p.r = vm->turtle.color[0]; p.g = vm->turtle.color[1];
            p.b = vm->turtle.color[2]; p.a = vm->turtle.color[3];
            p.glow = vm->turtle.glow;
            p.blend = vm->turtle.blend;
            emit_prim2d(vm, p);
            return;
        }
        case BCMD_TEXT: {
            if (vm->scene.text_count < SCENE_MAX_TEXTS) {
                LogoVal tv = eval_arg_named(vm, a, ac, "text", 0,
                             eval_arg_named(vm, a, ac, "str", 0, make_sym("")));
                PrimText pt;
                memset(&pt, 0, sizeof(pt));
                format_val_to_buf(&tv, pt.text, sizeof(pt.text));
                if (pt.text[0]) {
                    double def_sz = (vm->scene.mode == RENDER_MODE_RETRO) ? 10.0 : 18.0;
                    pt.size = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "size", 1, make_num(def_sz))), 4.0f);
                    LogoVal al = eval_arg_named(vm, a, ac, "align", 2, make_sym("left"));
                    const char *as = val_cstr(&al);
                    if (seq(as, "center") || seq(as, "middle")) pt.align = 1;
                    else if (seq(as, "right")) pt.align = 2;
                    else pt.align = 0;
                    pt.screen_space = val_truthy(eval_arg_named(vm, a, ac, "screen", 3,
                                                 eval_arg_named(vm, a, ac, "hud", -1, make_num(0))));
                    pt.x = vm->turtle.x;
                    pt.y = vm->turtle.y;
                    pt.z = vm->turtle.z;
                    pt.r = vm->turtle.color[0];
                    pt.g = vm->turtle.color[1];
                    pt.b = vm->turtle.color[2];
                    pt.a = vm->turtle.color[3];
                    pt.draw_seq = vm->scene.total_draw_ops++;
                    stamp_current_actor(vm, &pt.actor_id, pt.actor_name);
                    vm->scene.texts[vm->scene.text_count++] = pt;
                }
            }
            return;
        }

        /* ---- Sprites ---- */
        case BCMD_SPRITE: {
            if (vm->scene.sprite_count < SCENE_MAX_SPRITES) {
                LogoVal src = eval_arg_named(vm, a, ac, "path", 0, eval_arg_named(vm, a, ac, "art", 0, make_sym("")));
                const char *txt = src.long_str ? src.long_str : src.str;
                if (txt[0]) {
                    PrimSprite sp;
                    memset(&sp, 0, sizeof(sp));
                    bool is_inline = (strchr(txt, '\n') != NULL);
                    if (is_inline) {
                        sp.inline_art = txt;
                    } else {
                        snprintf(sp.path, sizeof(sp.path), "%s", txt);
                    }
                    sp.x = vm->turtle.x;
                    sp.y = vm->turtle.y;
                    sp.z = vm->turtle.z;
                    double def_size = (vm->scene.mode == RENDER_MODE_3D) ? 1.8 : 32.0;
                    sp.size     = (float)val_as_num(eval_arg_named(vm, a, ac, "size", 1, make_num(def_size)));
                    sp.cols     = (int)val_as_num(eval_arg_named(vm, a, ac, "cols", 2, make_num(1)));
                    sp.rows     = (int)val_as_num(eval_arg_named(vm, a, ac, "rows", 3, make_num(1)));
                    sp.frame    = (int)val_as_num(eval_arg_named(vm, a, ac, "frame", 4, make_num(0)));
                    sp.flip_x   = val_truthy(eval_arg_named(vm, a, ac, "flip_x", 5, make_num(0)));
                    sp.rotation = vm->turtle.heading;
                    if (sp.cols < 1) sp.cols = 1;
                    if (sp.rows < 1) sp.rows = 1;
                    LogoVal tint = eval_arg_named(vm, a, ac, "tint", 6, make_color(1.0f, 1.0f, 1.0f, 1.0f));
                    if (tint.type == VAL_COLOR) {
                        sp.r = tint.vec[0]; sp.g = tint.vec[1]; sp.b = tint.vec[2]; sp.a = tint.vec[3];
                    } else {
                        sp.r = sp.g = sp.b = sp.a = 1.0f;
                    }
                    sp.draw_seq = vm->scene.total_draw_ops++;
                    stamp_current_actor(vm, &sp.actor_id, sp.actor_name);
                    vm->scene.sprites[vm->scene.sprite_count++] = sp;
                }
            }
            return;
        }

        /* ---- 3D Models ---- */
        case BCMD_MODEL: {
            if (vm->scene.model_count < SCENE_MAX_MODELS) {
                LogoVal src = eval_arg_named(vm, a, ac, "path", 0, make_sym(""));
                const char *ps = val_cstr(&src);
                if (ps[0]) {
                    PrimModel md;
                    memset(&md, 0, sizeof(md));
                    snprintf(md.path, sizeof(md.path), "%s", ps);
                    md.px = vm->turtle.x;  md.py = vm->turtle.y;  md.pz = vm->turtle.z;
                    md.fx = vm->turtle.fx; md.fy = vm->turtle.fy; md.fz = vm->turtle.fz;
                    md.ux = vm->turtle.ux; md.uy = vm->turtle.uy; md.uz = vm->turtle.uz;
                    md.scale = (float)val_as_num(eval_arg_named(vm, a, ac, "scale", 1, make_num(1.0)));
                    md.wireframe = val_truthy(eval_arg_named(vm, a, ac, "wireframe", 2, make_num(0)));
                    LogoVal tint = eval_arg_named(vm, a, ac, "tint", 3, make_sym(""));
                    if (tint.type == VAL_COLOR) {
                        md.r = tint.vec[0]; md.g = tint.vec[1]; md.b = tint.vec[2]; md.a = tint.vec[3];
                    } else {
                        md.r = vm->turtle.color[0]; md.g = vm->turtle.color[1];
                        md.b = vm->turtle.color[2]; md.a = vm->turtle.color[3];
                    }
                    md.draw_seq = vm->scene.total_draw_ops++;
                    stamp_current_actor(vm, &md.actor_id, md.actor_name);
                    vm->scene.models[vm->scene.model_count++] = md;
                }
            }
            return;
        }

        case BCMD_PRIM3D:
            break;

        default:
            break;
    }

    /* ---- 3D SDF Primitives ---- */
    if (s->as.cmd_stmt.cmd_id == BCMD_PRIM3D) {
        Prim3D p = {0};
        fill_prim3d_from_turtle(vm, &p);

        float round_r = (float)val_as_num(eval_arg_named(vm, a, ac, "round", -1,
                            eval_arg_named(vm, a, ac, "bevel", -1, make_num(0.0))));
        if (round_r < 0.0f) round_r = 0.0f;
        LogoVal anc_v = eval_arg_named(vm, a, ac, "anchor", -1, make_sym(""));
        int anchor = parse_anchor_sym(anc_v.str, vm->turtle.anchor);
        float anchor_hh = 0.0f;

        if (seq(cmd, "sphere")) {
            p.type = PRIM3D_SPHERE;
            p.p0 = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 0, make_num(1.0)));
            anchor_hh = p.p0;
        } else if (seq(cmd, "capsule")) {
            p.type = PRIM3D_CAPSULE;
            p.p0 = (float)val_as_num(eval_arg_named(vm, a, ac, "length", 0, make_num(1.0)));
            p.p1 = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 1, make_num(0.25)));
        } else if (seq(cmd, "box")) {
            p.type = PRIM3D_BOX;
            float hx = (float)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(1.0))) * 0.5f;
            float hy = (float)val_as_num(eval_arg_named(vm, a, ac, "h", 1, make_num(1.0))) * 0.5f;
            float hz = (float)val_as_num(eval_arg_named(vm, a, ac, "d", 2, make_num(1.0))) * 0.5f;
            anchor_hh = hy;
            float max_r = fminf(hx, fminf(hy, hz)) * 0.95f;
            float rr = fminf(round_r, fmaxf(max_r, 0.0f));
            p.p0 = fmaxf(hx - rr, 0.002f);
            p.p1 = fmaxf(hy - rr, 0.002f);
            p.p2 = fmaxf(hz - rr, 0.002f);
            p.round_r = rr;
        } else if (seq(cmd, "cylinder")) {
            p.type = PRIM3D_CYLINDER;
            float rad = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 0, make_num(1.0)));
            float hh  = (float)val_as_num(eval_arg_named(vm, a, ac, "height", 1, make_num(1.0))) * 0.5f;
            anchor_hh = hh;
            float rr = fminf(round_r, fmaxf(fminf(rad, hh) * 0.95f, 0.0f));
            p.p0 = fmaxf(rad - rr, 0.002f);
            p.p1 = fmaxf(hh - rr, 0.002f);
            p.round_r = rr;
        } else if (seq(cmd, "cone")) {
            p.type = PRIM3D_CONE;
            int pos_cnt = 0;
            for (int i = 0; i < ac; i++) if (!a[i].name[0]) pos_cnt++;
            bool is_frustum = (pos_cnt >= 3) || has_arg(a, ac, "r1", -1) || has_arg(a, ac, "top", -1);
            float r0, r1, h;
            if (is_frustum) {
                r0 = (float)val_as_num(eval_arg_named(vm, a, ac, "r0", 0,
                         eval_arg_named(vm, a, ac, "radius", 0, make_num(1.0))));
                r1 = (float)val_as_num(eval_arg_named(vm, a, ac, "r1", 1,
                         eval_arg_named(vm, a, ac, "top", 1, make_num(0.0))));
                h  = (float)val_as_num(eval_arg_named(vm, a, ac, "height", 2,
                         eval_arg_named(vm, a, ac, "h", 2, make_num(2.0))));
            } else {
                r0 = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 0,
                         eval_arg_named(vm, a, ac, "r0", 0, make_num(1.0))));
                h  = (float)val_as_num(eval_arg_named(vm, a, ac, "height", 1,
                         eval_arg_named(vm, a, ac, "h", 1, make_num(2.0))));
                r1 = 0.0f;
            }
            p.p0 = fmaxf(r0, 0.001f);
            p.p1 = fmaxf(h, 0.002f);
            p.p2 = fmaxf(r1, 0.0f);
            p.round_r = round_r;
            anchor_hh = p.p1 * 0.5f + round_r;
        } else if (seq(cmd, "torus")) {
            p.type = PRIM3D_TORUS;
            p.p0 = (float)val_as_num(eval_arg_named(vm, a, ac, "major", 0, make_num(1.0)));
            p.p1 = (float)val_as_num(eval_arg_named(vm, a, ac, "minor", 1, make_num(0.25)));
            anchor_hh = p.p1;
        } else if (seq(cmd, "pipe")) {
            p.type = PRIM3D_PIPE;
            float r_out = (float)val_as_num(eval_arg_named(vm, a, ac, "outer", 0,
                              eval_arg_named(vm, a, ac, "r_out", 0, make_num(1.0))));
            float r_in  = (float)val_as_num(eval_arg_named(vm, a, ac, "inner", 1,
                              eval_arg_named(vm, a, ac, "r_in", 1, make_num(0.6))));
            float hh    = (float)val_as_num(eval_arg_named(vm, a, ac, "height", 2,
                              eval_arg_named(vm, a, ac, "h", 2, make_num(2.0)))) * 0.5f;
            if (r_out < 0.02f) r_out = 0.02f;
            if (r_in < 0.0f) r_in = 0.0f;
            if (r_in > r_out - 0.01f) r_in = r_out - 0.01f;
            anchor_hh = hh;
            float wall_half = (r_out - r_in) * 0.5f;
            float rr = fminf(round_r, fmaxf(fminf(wall_half, hh) * 0.95f, 0.0f));
            p.p0 = fmaxf(r_out - rr, 0.005f);
            p.p1 = fminf(r_in + rr, p.p0 - 0.002f);
            p.p2 = fmaxf(hh - rr, 0.002f);
            p.round_r = rr;
        } else if (seq(cmd, "wedge")) {
            p.type = PRIM3D_WEDGE;
            float hx = (float)val_as_num(eval_arg_named(vm, a, ac, "w", 0, make_num(2.0))) * 0.5f;
            float hy = (float)val_as_num(eval_arg_named(vm, a, ac, "h", 1, make_num(1.0))) * 0.5f;
            float hz = (float)val_as_num(eval_arg_named(vm, a, ac, "d", 2, make_num(2.0))) * 0.5f;
            p.p0 = fmaxf(hx, 0.002f);
            p.p1 = fmaxf(hy, 0.002f);
            p.p2 = fmaxf(hz, 0.002f);
            p.round_r = round_r;
            anchor_hh = p.p1 + round_r;
        } else if (seq(cmd, "prism")) {
            p.type = PRIM3D_PRISM;
            float sides = (float)val_as_num(eval_arg_named(vm, a, ac, "sides", 0, make_num(6.0)));
            float rad   = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 1, make_num(1.0)));
            float hh    = (float)val_as_num(eval_arg_named(vm, a, ac, "height", 2, make_num(2.0))) * 0.5f;
            if (sides < 3.0f) sides = 3.0f;
            anchor_hh = hh;
            float rr = fminf(round_r, fmaxf(fminf(rad * 0.7f, hh) * 0.95f, 0.0f));
            p.p0 = fmaxf(rad - rr, 0.002f);
            p.p1 = fmaxf(hh - rr, 0.002f);
            p.p2 = floorf(sides + 0.5f);
            p.round_r = rr;
        } else if (seq(cmd, "round_cone")) {
            p.type = PRIM3D_ROUND_CONE;
            p.p0 = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "length", 0, make_num(1.5))), 0.002f);
            p.p1 = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "r0", 1, make_num(0.4))), 0.002f);
            p.p2 = fmaxf((float)val_as_num(eval_arg_named(vm, a, ac, "r1", 2, make_num(0.15))), 0.002f);
        } else if (seq(cmd, "plane")) {
            p.type = PRIM3D_PLANE;
            float nx = 0.0f, ny = 1.0f, nz = 0.0f;
            float off = (float)val_as_num(eval_arg_named(vm, a, ac, "offset", 1, make_num(0.0)));
            LogoVal nv = eval_arg_named(vm, a, ac, "normal", 0, make_num(0));
            if (nv.type == VAL_VEC3 && nv.list_len >= 3) {
                nx = nv.vec[0]; ny = nv.vec[1]; nz = nv.vec[2];
            } else if (ac >= 3 && !has_arg(a, ac, "offset", -1)) {
                nx = (float)val_as_num(eval_arg_named(vm, a, ac, "nx", 0, make_num(0)));
                ny = (float)val_as_num(eval_arg_named(vm, a, ac, "ny", 1, make_num(1)));
                nz = (float)val_as_num(eval_arg_named(vm, a, ac, "nz", 2, make_num(0)));
                off = (float)val_as_num(eval_arg_named(vm, a, ac, "offset", 3, make_num(0.0)));
            }
            vec3_norm(&nx, &ny, &nz);
            p.p0 = nx; p.p1 = ny; p.p2 = nz;
            p.extra = off;
            anchor_hh = 0.0f;
        } else if (seq(cmd, "custom_sdf")) {
            p.type = PRIM3D_CUSTOM_SDF;
            p.custom_id = (float)val_as_num(eval_arg_named(vm, a, ac, "id", 0, make_num(1)));
            p.p0 = (float)val_as_num(eval_arg_named(vm, a, ac, "p0", 1, make_num(1.0)));
            p.p1 = (float)val_as_num(eval_arg_named(vm, a, ac, "p1", 2, make_num(0.0)));
            p.p2 = (float)val_as_num(eval_arg_named(vm, a, ac, "p2", 3, make_num(0.0)));
            p.p3 = (float)val_as_num(eval_arg_named(vm, a, ac, "p3", 4, make_num(0.0)));
            p.extra = (float)val_as_num(eval_arg_named(vm, a, ac, "bound", -1, make_num(0.0)));
            p.round_r = round_r;
            anchor_hh = p.p0;
        }

        apply_anchor_offset(&p, anchor, anchor_hh);
        emit_prim3d(vm, p);
        return;
    }

    /* ---- User-defined Procedure Call ---- */
    Stmt *proc = find_proc(vm, cmd);
    if (proc) {
        if (vm->call_depth >= LOGO_MAX_STACK - 1) {
            vm_error(vm, s->line, "Recursion depth limit reached in '%s'", cmd);
            return;
        }
        /* Evaluate args in caller scope before pushing frame */
        LogoVal evaled[LOGO_MAX_PARAMS];
        int pc = proc->as.proc_stmt.param_count;
        for (int i = 0; i < pc; i++) {
            evaled[i] = eval_arg_named(vm, a, ac, proc->as.proc_stmt.params[i], i, make_num(0));
        }

        int saved_locals = vm->local_count;
        bool saved_stopping = vm->stopping;
        LogoVal saved_ret = vm->return_val;
        vm->stopping = false;
        vm->return_val = make_num(0);
        vm->frame_base[vm->call_depth++] = saved_locals;
        for (int i = 0; i < pc; i++) {
            declare_var(vm, proc->as.proc_stmt.params[i], evaled[i], true);
        }
        exec_list(vm, &proc->as.proc_stmt.body);
        vm->call_depth--;
        vm->local_count = saved_locals;
        vm->stopping = saved_stopping;
        vm->return_val = saved_ret;
        return;
    }

    vm_error(vm, s->line, "Unknown command or procedure '%s'", cmd);
}

static void exec_block_cmd(LogoVM *vm, Stmt *s) {
    const char *cmd = s->as.block_cmd_stmt.name;
    CallArg *a = s->as.block_cmd_stmt.args;
    int ac = s->as.block_cmd_stmt.arg_count;

    if (seq(cmd, "branch") || seq(cmd, "save")) {
        push_turtle(vm);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "at")) {
        float x = (float)val_as_num(eval_arg_named(vm, a, ac, "x", 0, make_num(0)));
        float y = (float)val_as_num(eval_arg_named(vm, a, ac, "y", 1, make_num(0)));
        float z = (float)val_as_num(eval_arg_named(vm, a, ac, "z", 2, make_num(0)));
        push_turtle(vm);
        vm->turtle.x = x;
        vm->turtle.y = y;
        if (vm->scene.mode == RENDER_MODE_3D && has_arg(a, ac, "z", 2)) {
            vm->turtle.z = z;
        }
        vm->turtle.heading = 0.0f;
        vm->turtle.fx = 0; vm->turtle.fy = 0; vm->turtle.fz = 1;
        vm->turtle.ux = 0; vm->turtle.uy = 1; vm->turtle.uz = 0;
        vm->turtle.rx = 1; vm->turtle.ry = 0; vm->turtle.rz = 0;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "offset")) {
        float dx = (float)val_as_num(eval_arg_named(vm, a, ac, "x", 0, make_num(0)));
        float dy = (float)val_as_num(eval_arg_named(vm, a, ac, "y", 1, make_num(0)));
        float dz = (float)val_as_num(eval_arg_named(vm, a, ac, "z", 2, make_num(0)));
        push_turtle(vm);
        if (vm->scene.mode == RENDER_MODE_3D) {
            vm->turtle.x += dx; vm->turtle.y += dy; vm->turtle.z += dz;
        } else {
            float rad = vm->turtle.heading * DEG2RAD_F;
            float c = cosf(rad), sn = sinf(rad);
            if (vm->scene.mode == RENDER_MODE_RETRO) {
                vm->turtle.x += dx * c + dy * sn;
                vm->turtle.y += dx * sn - dy * c;
            } else {
                vm->turtle.x += dx * c + dy * sn;
                vm->turtle.y += -dx * sn + dy * c;
            }
        }
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "fill")) {
        push_turtle(vm);
        bool prev_rec = vm->recording_fill;
        vm->recording_fill = true;
        vm->fill_count = 1;
        vm->fill_x[0] = vm->turtle.x;
        vm->fill_y[0] = vm->turtle.y;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        flush_fill_polygon(vm);
        vm->recording_fill = prev_rec;
        vm->fill_count = 0;
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "smooth")) {
        float k = (float)val_as_num(eval_arg_named(vm, a, ac, "k", 0, make_num(0.5)));
        push_turtle(vm);
        vm->turtle.smooth_k = k;
        vm->turtle.op_type = OP3D_SMOOTH_UNION;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "carve")) {
        push_turtle(vm);
        vm->turtle.op_type = OP3D_CARVE;
        vm->turtle.smooth_k = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "intersect")) {
        push_turtle(vm);
        vm->turtle.op_type = OP3D_INTERSECT;
        vm->turtle.smooth_k = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "smooth_carve") || seq(cmd, "smooth_cut")) {
        float k = (float)val_as_num(eval_arg_named(vm, a, ac, "k", 0, make_num(0.3)));
        push_turtle(vm);
        vm->turtle.op_type = OP3D_SMOOTH_CARVE;
        vm->turtle.smooth_k = fmaxf(k, 0.001f);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "smooth_intersect")) {
        float k = (float)val_as_num(eval_arg_named(vm, a, ac, "k", 0, make_num(0.3)));
        push_turtle(vm);
        vm->turtle.op_type = OP3D_SMOOTH_INTERSECT;
        vm->turtle.smooth_k = fmaxf(k, 0.001f);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "solid")) {
        int outer_op = vm->turtle.op_type;
        float outer_k = vm->turtle.smooth_k;

        if (vm->scene.mode != RENDER_MODE_3D) {
            int push_idx = vm->scene.prim2d_count;
            Prim2D push_op = {0};
            push_op.type = outer_op;
            push_op.smooth_k = outer_k;
            push_op.op_type = OP3D_GROUP_PUSH;
            emit_prim2d_ctrl(vm, push_op, vm->scene.total_draw_ops);

            push_turtle(vm);
            vm->turtle.op_type = OP3D_UNION;
            vm->turtle.smooth_k = 0.0f;
            exec_list(vm, &s->as.block_cmd_stmt.body);
            pop_turtle(vm);

            if (vm->scene.prim2d_count <= push_idx + 1) {
                vm->scene.prim2d_count = push_idx;
            } else {
                int pop_idx = vm->scene.prim2d_count;
                Prim2D pop_op = {0};
                pop_op.type = outer_op;
                pop_op.smooth_k = outer_k;
                pop_op.op_type = OP3D_GROUP_POP;
                emit_prim2d_ctrl(vm, pop_op, vm->scene.total_draw_ops - 1);
                if (push_idx < vm->scene.prim2d_count && pop_idx < vm->scene.prim2d_count) {
                    float cx = 0, cy = 0, hx = 0, hy = 0;
                    if (sdf_group2d_bounding_box(&vm->scene, push_idx + 1, pop_idx, &cx, &cy, &hx, &hy)) {
                        vm->scene.prims2d[push_idx].x0 = cx;
                        vm->scene.prims2d[push_idx].y0 = cy;
                        vm->scene.prims2d[push_idx].x1 = hx;
                        vm->scene.prims2d[push_idx].y1 = hy;
                        vm->scene.prims2d[push_idx].x2 = (float)pop_idx;
                    }
                }
            }
            return;
        }

        int push_idx = vm->scene.prim3d_count;

        Prim3D push_op = {0};
        push_op.type = outer_op;
        push_op.smooth_k = outer_k;
        push_op.op_type = OP3D_GROUP_PUSH;
        emit_prim3d_ctrl(vm, push_op, vm->scene.total_draw_ops);

        push_turtle(vm);
        vm->turtle.op_type = OP3D_UNION;
        vm->turtle.smooth_k = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        if (vm->scene.prim3d_count <= push_idx + 1) {
            vm->scene.prim3d_count = push_idx; /* Empty solid block */
        } else {
            int pop_idx = vm->scene.prim3d_count;
            Prim3D pop_op = {0};
            pop_op.type = outer_op;
            pop_op.smooth_k = outer_k;
            pop_op.op_type = OP3D_GROUP_POP;
            emit_prim3d_ctrl(vm, pop_op, vm->scene.total_draw_ops - 1);

            /* Automatic tight bounding sphere for GPU early-out culling */
            if (push_idx < vm->scene.prim3d_count && pop_idx < vm->scene.prim3d_count) {
                float cx = 0, cy = 0, cz = 0, rad = 0;
                if (sdf_group_bounding_sphere(&vm->scene, push_idx + 1, pop_idx, &cx, &cy, &cz, &rad)) {
                    vm->scene.prims3d[push_idx].px = cx;
                    vm->scene.prims3d[push_idx].py = cy;
                    vm->scene.prims3d[push_idx].pz = cz;
                    vm->scene.prims3d[push_idx].p0 = rad;
                    vm->scene.prims3d[push_idx].p1 = (float)pop_idx;
                }
            }
        }
        return;
    }

    if (seq(cmd, "shell")) {
        float thickness = (float)val_as_num(eval_arg_named(vm, a, ac, "t", 0,
                              eval_arg_named(vm, a, ac, "thickness", 0, make_num(0.15))));
        if (thickness < 0.005f) thickness = 0.005f;

        int outer_op = vm->turtle.op_type;
        float outer_k = vm->turtle.smooth_k;

        if (vm->scene.mode != RENDER_MODE_3D) {
            int push_idx = vm->scene.prim2d_count;
            Prim2D push_op = {0};
            push_op.type = outer_op;
            push_op.smooth_k = outer_k;
            push_op.op_type = OP3D_GROUP_PUSH;
            emit_prim2d_ctrl(vm, push_op, vm->scene.total_draw_ops);

            push_turtle(vm);
            vm->turtle.op_type = OP3D_UNION;
            vm->turtle.smooth_k = 0.0f;
            exec_list(vm, &s->as.block_cmd_stmt.body);
            pop_turtle(vm);

            if (vm->scene.prim2d_count <= push_idx + 1) {
                vm->scene.prim2d_count = push_idx;
            } else {
                Prim2D sh_op = {0};
                sh_op.op_type = OP3D_SHELL;
                sh_op.radius = thickness;
                emit_prim2d_ctrl(vm, sh_op, vm->scene.total_draw_ops - 1);

                int pop_idx = vm->scene.prim2d_count;
                Prim2D pop_op = {0};
                pop_op.type = outer_op;
                pop_op.smooth_k = outer_k;
                pop_op.op_type = OP3D_GROUP_POP;
                emit_prim2d_ctrl(vm, pop_op, vm->scene.total_draw_ops - 1);
                if (push_idx < vm->scene.prim2d_count && pop_idx < vm->scene.prim2d_count) {
                    float cx = 0, cy = 0, hx = 0, hy = 0;
                    if (sdf_group2d_bounding_box(&vm->scene, push_idx + 1, pop_idx - 1, &cx, &cy, &hx, &hy)) {
                        vm->scene.prims2d[push_idx].x0 = cx;
                        vm->scene.prims2d[push_idx].y0 = cy;
                        vm->scene.prims2d[push_idx].x1 = hx + thickness;
                        vm->scene.prims2d[push_idx].y1 = hy + thickness;
                        vm->scene.prims2d[push_idx].x2 = (float)pop_idx;
                    }
                }
            }
            return;
        }

        int push_idx = vm->scene.prim3d_count;

        Prim3D push_op = {0};
        push_op.type = outer_op;
        push_op.smooth_k = outer_k;
        push_op.op_type = OP3D_GROUP_PUSH;
        emit_prim3d_ctrl(vm, push_op, vm->scene.total_draw_ops);

        push_turtle(vm);
        vm->turtle.op_type = OP3D_UNION;
        vm->turtle.smooth_k = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        if (vm->scene.prim3d_count <= push_idx + 1) {
            vm->scene.prim3d_count = push_idx;
        } else {
            Prim3D sh_op = {0};
            sh_op.op_type = OP3D_SHELL;
            sh_op.p0 = thickness;
            emit_prim3d_ctrl(vm, sh_op, vm->scene.total_draw_ops - 1);

            int pop_idx = vm->scene.prim3d_count;
            Prim3D pop_op = {0};
            pop_op.type = outer_op;
            pop_op.smooth_k = outer_k;
            pop_op.op_type = OP3D_GROUP_POP;
            emit_prim3d_ctrl(vm, pop_op, vm->scene.total_draw_ops - 1);

            if (push_idx < vm->scene.prim3d_count && pop_idx < vm->scene.prim3d_count) {
                float cx = 0, cy = 0, cz = 0, rad = 0;
                if (sdf_group_bounding_sphere(&vm->scene, push_idx + 1, pop_idx - 1, &cx, &cy, &cz, &rad)) {
                    vm->scene.prims3d[push_idx].px = cx;
                    vm->scene.prims3d[push_idx].py = cy;
                    vm->scene.prims3d[push_idx].pz = cz;
                    vm->scene.prims3d[push_idx].p0 = rad;
                    vm->scene.prims3d[push_idx].p1 = (float)pop_idx;
                }
            }
        }
        return;
    }

    if (seq(cmd, "tag")) {
        int bits = (int)val_as_num(eval_arg_named(vm, a, ac, "bits", 0, make_num(1)));
        push_turtle(vm);
        vm->turtle.tag = bits;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "paint")) {
        float blend = (float)val_as_num(eval_arg_named(vm, a, ac, "blend", 0, make_num(0.0)));
        if (blend < 0.0f) blend = 0.0f;
        push_turtle(vm);
        vm->turtle.op_type = OP3D_PAINT;
        vm->turtle.smooth_k = blend;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "mesh")) {
        LogoVal id_v = eval_arg_named(vm, a, ac, "name", 0, eval_arg_named(vm, a, ac, "id", 0, make_sym("")));
        int res = (int)val_as_num(eval_arg_named(vm, a, ac, "res", 1, make_num(36)));
        const char *id_str = val_cstr(&id_v);
        if (!id_str[0]) return;
        if (res < 8) res = 8;
        if (res > 96) res = 96;

        /* Evaluate block into an isolated local SceneIR at origin (zero-malloc reuse!) */
        bool used_scratch = false;
        SceneIR *saved_scene = NULL;
        if (!vm->scratch_in_use) {
            if (!vm->scratch_scene) vm->scratch_scene = (SceneIR *)malloc(sizeof(SceneIR));
            saved_scene = vm->scratch_scene;
            vm->scratch_in_use = true;
            used_scratch = true;
        } else {
            saved_scene = (SceneIR *)malloc(sizeof(SceneIR));
        }
        if (!saved_scene) {
            if (used_scratch) vm->scratch_in_use = false;
            return;
        }
        *saved_scene = vm->scene;

        vm->scene.mode = RENDER_MODE_3D;
        vm->scene.prim3d_count = 0;
        vm->scene.poly_pt_count = 0;
        vm->scene.prim2d_count = 0;
        vm->scene.sprite_count = 0;
        vm->scene.model_count = 0;
        vm->scene.text_count = 0;
        vm->scene.total_draw_ops = 0;

        push_turtle(vm);
        turtle_reset(&vm->turtle);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        /* Hash emitted prims + poly_pts + res so unchanged meshes bake only once */
        uint64_t h = 14695981039346656037ULL;
        h = fnv1a_bytes(&res, sizeof(res), h);
        h = fnv1a_bytes(&vm->scene.prim3d_count, sizeof(int), h);
        if (vm->scene.prim3d_count > 0) {
            h = fnv1a_bytes(vm->scene.prims3d, (size_t)vm->scene.prim3d_count * sizeof(Prim3D), h);
        }
        if (vm->scene.poly_pt_count > 0) {
            h = fnv1a_bytes(vm->scene.poly_pts, (size_t)vm->scene.poly_pt_count * 2 * sizeof(float), h);
        }

        BakedMeshAsset *slot = find_baked_mesh(vm, id_str);
        if (!slot && vm->baked_meshes.count < LOGO_MAX_BAKED_MESHES) {
            slot = &vm->baked_meshes.items[vm->baked_meshes.count++];
            memset(slot, 0, sizeof(*slot));
            snprintf(slot->name, sizeof(slot->name), "%s", id_str);
        }

        if (slot && vm->scene.prim3d_count > 0 && (slot->content_hash != h || slot->vert_count == 0)) {
            float bmin[3], bmax[3];
            sdf_scene_bounds(&vm->scene, bmin, bmax, 0.30f);
            SdfMesh m = sdf_mesh_extract(&vm->scene, bmin, bmax, res);
            if (m.vert_count > 0 && m.tri_count > 0) {
                free_baked_mesh_asset(slot);
                slot->positions  = m.positions;
                slot->normals    = m.normals;
                slot->colors     = m.colors;
                slot->indices    = m.indices;
                slot->vert_count = m.vert_count;
                slot->tri_count  = m.tri_count;
                sdf_build_mesh_bvh(slot->positions, slot->indices,
                                   slot->vert_count, slot->tri_count,
                                   slot->bmin, slot->bmax,
                                   slot->bvh_nodes, &slot->bvh_node_count);
                slot->content_hash = h;
                slot->version++;
            } else {
                sdf_mesh_free(&m);
            }
        }

        *(&vm->scene) = *saved_scene;
        if (used_scratch) vm->scratch_in_use = false;
        else free(saved_scene);
        vm->scene.baked_meshes = &vm->baked_meshes;
        vm->scene.buffers = &vm->buffers;
        return;
    }

    if (seq(cmd, "buffer")) {
        LogoVal id_v = eval_arg_named(vm, a, ac, "name", 0, eval_arg_named(vm, a, ac, "id", 0, make_sym("")));
        const char *id_str = val_cstr(&id_v);
        if (!id_str[0]) return;

        int def_w = (vm->scene.mode == RENDER_MODE_RETRO) ? vm->scene.retro_w : 256;
        int def_h = (vm->scene.mode == RENDER_MODE_RETRO) ? vm->scene.retro_h : 256;
        int bw = (int)val_as_num(eval_arg_named(vm, a, ac, "w", 1,
                     eval_arg_named(vm, a, ac, "width", -1, make_num(def_w))));
        int bh = (int)val_as_num(eval_arg_named(vm, a, ac, "h", 2,
                     eval_arg_named(vm, a, ac, "height", -1, make_num(has_arg(a, ac, "w", 1) ? bw : def_h))));
        if (bw < 16) bw = 16;
        if (bw > 2048) bw = 2048;
        if (bh < 16) bh = 16;
        if (bh > 2048) bh = 2048;
        bool bclear = val_truthy(eval_arg_named(vm, a, ac, "clear", 3, make_num(1)));

        BufferPass *bp = find_or_create_buffer(vm, id_str);
        if (!bp) return;
        if (!bp->scene) {
            bp->scene = (SceneIR *)calloc(1, sizeof(SceneIR));
            if (!bp->scene) return;
        }
        bp->width = bw;
        bp->height = bh;
        bp->clear = bclear;

        bool used_scratch = false;
        SceneIR *saved_scene = NULL;
        if (!vm->scratch_in_use) {
            if (!vm->scratch_scene) vm->scratch_scene = (SceneIR *)malloc(sizeof(SceneIR));
            saved_scene = vm->scratch_scene;
            vm->scratch_in_use = true;
            used_scratch = true;
        } else {
            saved_scene = (SceneIR *)malloc(sizeof(SceneIR));
        }
        if (!saved_scene) {
            if (used_scratch) vm->scratch_in_use = false;
            return;
        }
        *saved_scene = vm->scene;
        LogoHostInput saved_input = vm->input;

        logo_scene_defaults(&vm->scene);
        vm->scene.mode = (saved_scene->mode == RENDER_MODE_RETRO) ? RENDER_MODE_RETRO : RENDER_MODE_2D;
        vm->scene.retro_w = bw;
        vm->scene.retro_h = bh;
        vm->scene.custom_res_w = bw;
        vm->scene.custom_res_h = bh;
        vm->scene.baked_meshes = &vm->baked_meshes;
        vm->scene.buffers = &vm->buffers;
        vm->scene.eval_custom_sdf = saved_scene->eval_custom_sdf;
        vm->scene.custom_sdf_ud = saved_scene->custom_sdf_ud;
        vm->input.view_w = bw;
        vm->input.view_h = bh;

        push_turtle(vm);
        turtle_reset(&vm->turtle);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        static uint32_t s_global_buf_ver = 1;
        *bp->scene = vm->scene;
        bp->rendered_this_frame = true;
        bp->version = ++s_global_buf_ver;

        vm->input = saved_input;
        *(&vm->scene) = *saved_scene;
        if (used_scratch) vm->scratch_in_use = false;
        else free(saved_scene);
        vm->scene.baked_meshes = &vm->baked_meshes;
        vm->scene.buffers = &vm->buffers;
        return;
    }

    if (seq(cmd, "domain")) {
        push_turtle(vm);

        LogoVal rep_v = eval_arg_named(vm, a, ac, "repeat", -1, make_num(0));
        if (rep_v.type == VAL_VEC3 && rep_v.list_len >= 1) {
            vm->turtle.rep_x = fmaxf(rep_v.vec[0], 0.0f);
            vm->turtle.rep_y = (rep_v.list_len >= 2) ? fmaxf(rep_v.vec[1], 0.0f) : 0.0f;
            vm->turtle.rep_z = (rep_v.list_len >= 3) ? fmaxf(rep_v.vec[2], 0.0f) : 0.0f;
        } else if (has_arg(a, ac, "repeat", -1)) {
            float r = fmaxf((float)val_as_num(rep_v), 0.0f);
            vm->turtle.rep_x = r; vm->turtle.rep_y = r; vm->turtle.rep_z = r;
        }

        LogoVal cnt_v = eval_arg_named(vm, a, ac, "count", -1, make_num(0));
        if (cnt_v.type == VAL_VEC3 && cnt_v.list_len >= 1) {
            vm->turtle.rep_cx = fmaxf(floorf(cnt_v.vec[0] + 0.5f), 0.0f);
            vm->turtle.rep_cy = (cnt_v.list_len >= 2) ? fmaxf(floorf(cnt_v.vec[1] + 0.5f), 0.0f) : 0.0f;
            vm->turtle.rep_cz = (cnt_v.list_len >= 3) ? fmaxf(floorf(cnt_v.vec[2] + 0.5f), 0.0f) : 0.0f;
        } else if (has_arg(a, ac, "count", -1)) {
            float c = fmaxf(floorf((float)val_as_num(cnt_v) + 0.5f), 0.0f);
            vm->turtle.rep_cx = c; vm->turtle.rep_cy = c; vm->turtle.rep_cz = c;
        }

        if (has_arg(a, ac, "radial", -1)) {
            float rn = (float)val_as_num(eval_arg_named(vm, a, ac, "radial", -1, make_num(0)));
            vm->turtle.rep_radial = (rn >= 2.0f) ? floorf(rn + 0.5f) : 0.0f;
        }
        if (has_arg(a, ac, "radius", -1)) {
            vm->turtle.radial_r = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", -1, make_num(0)));
        }

        if (has_arg(a, ac, "mirror", -1)) {
            LogoVal mv = eval_arg_named(vm, a, ac, "mirror", -1, make_sym(""));
            if (mv.type == VAL_VEC3 && mv.list_len >= 2) {
                if (fabsf(mv.vec[0]) > 0.5f) vm->turtle.dom_mirror |= 1;
                if (fabsf(mv.vec[1]) > 0.5f) vm->turtle.dom_mirror |= 2;
                if (mv.list_len >= 3 && fabsf(mv.vec[2]) > 0.5f) vm->turtle.dom_mirror |= 4;
            } else if (mv.str[0]) {
                if (strchr(mv.str, 'x') || strchr(mv.str, 'X')) vm->turtle.dom_mirror |= 1;
                if (strchr(mv.str, 'y') || strchr(mv.str, 'Y')) vm->turtle.dom_mirror |= 2;
                if (strchr(mv.str, 'z') || strchr(mv.str, 'Z')) vm->turtle.dom_mirror |= 4;
            }
        }

        if (has_arg(a, ac, "scale", -1)) {
            LogoVal sv = eval_arg_named(vm, a, ac, "scale", -1, make_num(1.0));
            if (sv.type == VAL_VEC3 && sv.list_len >= 2) {
                vm->turtle.scale_x *= fmaxf(sv.vec[0], 0.01f);
                vm->turtle.scale_y *= fmaxf(sv.vec[1], 0.01f);
                if (sv.list_len >= 3) vm->turtle.scale_z *= fmaxf(sv.vec[2], 0.01f);
            } else {
                float sc = fmaxf((float)val_as_num(sv), 0.01f);
                vm->turtle.scale_x *= sc; vm->turtle.scale_y *= sc; vm->turtle.scale_z *= sc;
            }
        }

        if (has_arg(a, ac, "twist", -1)) {
            vm->turtle.twist_k += (float)val_as_num(eval_arg_named(vm, a, ac, "twist", -1, make_num(0)));
        }
        if (has_arg(a, ac, "bend", -1)) {
            vm->turtle.bend_k += (float)val_as_num(eval_arg_named(vm, a, ac, "bend", -1, make_num(0)));
        }

        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "section")) {
        if (!vm->recording_loft || vm->loft_count >= LOGO_MAX_LOFT_SECTIONS) return;

        bool prev_rec = vm->recording_profile;
        int prev_cnt  = vm->prof_count;
        float prev_tx = vm->prof_tx, prev_ty = vm->prof_ty, prev_hdg = vm->prof_heading;

        vm->recording_profile = true;
        vm->prof_count = 0;
        vm->prof_tx = 0.0f;
        vm->prof_ty = 0.0f;
        vm->prof_heading = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        vm->recording_profile = prev_rec;

        int n = vm->prof_count;
        if (n >= 3) {
            float dx = vm->prof_x[n - 1] - vm->prof_x[0];
            float dy = vm->prof_y[n - 1] - vm->prof_y[0];
            if (dx * dx + dy * dy < 1e-6f) n--;
        }
        if (n >= 3) {
            int idx = vm->loft_count++;
            vm->loft_pos[idx][0] = vm->turtle.x;
            vm->loft_pos[idx][1] = vm->turtle.y;
            vm->loft_pos[idx][2] = vm->turtle.z;
            vm->loft_fwd[idx][0] = vm->turtle.fx;
            vm->loft_fwd[idx][1] = vm->turtle.fy;
            vm->loft_fwd[idx][2] = vm->turtle.fz;
            vm->loft_up[idx][0]  = vm->turtle.ux;
            vm->loft_up[idx][1]  = vm->turtle.uy;
            vm->loft_up[idx][2]  = vm->turtle.uz;
            memcpy(vm->loft_pts_x[idx], vm->prof_x, (size_t)n * sizeof(float));
            memcpy(vm->loft_pts_y[idx], vm->prof_y, (size_t)n * sizeof(float));
            vm->loft_pt_counts[idx] = n;
        }

        vm->prof_count = prev_cnt;
        vm->prof_tx = prev_tx;
        vm->prof_ty = prev_ty;
        vm->prof_heading = prev_hdg;
        return;
    }

    if (seq(cmd, "loft")) {
        float round_r = (float)val_as_num(eval_arg_named(vm, a, ac, "round", -1,
                            eval_arg_named(vm, a, ac, "bevel", -1, make_num(0.0))));
        if (round_r < 0.0f) round_r = 0.0f;

        bool prev_loft = vm->recording_loft;
        int prev_cnt   = vm->loft_count;
        vm->recording_loft = true;
        vm->loft_count = 0;

        push_turtle(vm);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        vm->recording_loft = prev_loft;

        for (int k = 0; k + 1 < vm->loft_count; k++) {
            float dx = vm->loft_pos[k + 1][0] - vm->loft_pos[k][0];
            float dy = vm->loft_pos[k + 1][1] - vm->loft_pos[k][1];
            float dz = vm->loft_pos[k + 1][2] - vm->loft_pos[k][2];
            float seg_len = sqrtf(dx * dx + dy * dy + dz * dz);
            if (seg_len < 1e-4f) continue;

            float fx = dx / seg_len, fy = dy / seg_len, fz = dz / seg_len;
            /* Orthogonalize up0 against segment forward */
            float ux = vm->loft_up[k][0], uy = vm->loft_up[k][1], uz = vm->loft_up[k][2];
            float du = ux * fx + uy * fy + uz * fz;
            ux -= du * fx; uy -= du * fy; uz -= du * fz;
            if (ux * ux + uy * uy + uz * uz < 1e-5f) {
                if (fabsf(fy) < 0.9f) { ux = 0.0f; uy = 1.0f; uz = 0.0f; }
                else                  { ux = 1.0f; uy = 0.0f; uz = 0.0f; }
                du = ux * fx + uy * fy + uz * fz;
                ux -= du * fx; uy -= du * fy; uz -= du * fz;
            }
            vec3_norm(&ux, &uy, &uz);
            float rx, ry, rz;
            vec3_cross(ux, uy, uz, fx, fy, fz, &rx, &ry, &rz);
            vec3_norm(&rx, &ry, &rz);

            /* Relative roll between section k and section k+1 around fwd */
            float u1x = vm->loft_up[k + 1][0], u1y = vm->loft_up[k + 1][1], u1z = vm->loft_up[k + 1][2];
            float du1 = u1x * fx + u1y * fy + u1z * fz;
            u1x -= du1 * fx; u1y -= du1 * fy; u1z -= du1 * fz;
            float roll_ang = 0.0f;
            if (u1x * u1x + u1y * u1y + u1z * u1z > 1e-5f) {
                vec3_norm(&u1x, &u1y, &u1z);
                float ca = u1x * ux + u1y * uy + u1z * uz;
                float sa = u1x * rx + u1y * ry + u1z * rz;
                roll_ang = atan2f(sa, ca);
            }

            int nA = vm->loft_pt_counts[k];
            int nB = vm->loft_pt_counts[k + 1];
            int M = (nA == nB && nA <= 24) ? nA : ((nA > 12 || nB > 12) ? 24 : 12);
            if (vm->scene.poly_pt_count + 2 * M > SCENE_MAX_POLY_PTS) break;

            float ax[LOGO_MAX_PROFILE_PTS], ay[LOGO_MAX_PROFILE_PTS];
            float bx[LOGO_MAX_PROFILE_PTS], by[LOGO_MAX_PROFILE_PTS];
            resample_poly_2d(vm->loft_pts_x[k], vm->loft_pts_y[k], nA, ax, ay, M);
            resample_poly_2d(vm->loft_pts_x[k + 1], vm->loft_pts_y[k + 1], nB, bx, by, M);
            align_ring_2d(ax, ay, bx, by, M);

            /* Apply relative roll_ang onto ring B directly so shader stays exact & fast! */
            if (fabsf(roll_ang) > 1e-4f) {
                float cr = cosf(roll_ang), sr = sinf(roll_ang);
                for (int i = 0; i < M; i++) {
                    float tx = bx[i] * cr - by[i] * sr;
                    float ty = bx[i] * sr + by[i] * cr;
                    bx[i] = tx; by[i] = ty;
                }
            }

            int startA = vm->scene.poly_pt_count;
            for (int i = 0; i < M; i++) {
                vm->scene.poly_pts[(startA + i) * 2 + 0] = ax[i];
                vm->scene.poly_pts[(startA + i) * 2 + 1] = ay[i];
            }
            vm->scene.poly_pt_count += M;
            int startB = vm->scene.poly_pt_count;
            for (int i = 0; i < M; i++) {
                vm->scene.poly_pts[(startB + i) * 2 + 0] = bx[i];
                vm->scene.poly_pts[(startB + i) * 2 + 1] = by[i];
            }
            vm->scene.poly_pt_count += M;

            Prim3D p = {0};
            fill_prim3d_from_turtle(vm, &p);
            p.type = PRIM3D_LOFT_SEG;
            p.px = vm->loft_pos[k][0]; p.py = vm->loft_pos[k][1]; p.pz = vm->loft_pos[k][2];
            p.fx = fx; p.fy = fy; p.fz = fz;
            p.ux = ux; p.uy = uy; p.uz = uz;
            p.p0 = seg_len;
            p.p1 = (float)startA;
            p.p2 = (float)startB;
            p.p3 = (float)M;
            p.round_r = round_r;
            emit_prim3d(vm, p);
        }

        vm->loft_count = prev_cnt;
        return;
    }

    if (seq(cmd, "twist")) {
        float k = (float)val_as_num(eval_arg_named(vm, a, ac, "k", 0, make_num(0.6)));
        push_turtle(vm);
        vm->turtle.twist_k += k;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "bend")) {
        float k = (float)val_as_num(eval_arg_named(vm, a, ac, "k", 0, make_num(0.3)));
        push_turtle(vm);
        vm->turtle.bend_k += k;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);
        return;
    }

    if (seq(cmd, "mirror")) {
        LogoVal ax_v = eval_arg_named(vm, a, ac, "axis", 0, make_sym("x"));
        float off = (float)val_as_num(eval_arg_named(vm, a, ac, "offset", 1, make_num(0.0)));
        int axis = 0; /* 0=x, 1=y, 2=z */
        if (seq(ax_v.str, "y")) axis = 1;
        else if (seq(ax_v.str, "z")) axis = 2;

        int start_3d = vm->scene.prim3d_count;
        int start_2d = vm->scene.prim2d_count;
        int start_sp = vm->scene.sprite_count;
        int start_md = vm->scene.model_count;

        push_turtle(vm);
        exec_list(vm, &s->as.block_cmd_stmt.body);
        pop_turtle(vm);

        if (vm->scene.mode == RENDER_MODE_3D) {
            float nx = (axis == 0) ? vm->turtle.rx : ((axis == 1) ? vm->turtle.ux : vm->turtle.fx);
            float ny = (axis == 0) ? vm->turtle.ry : ((axis == 1) ? vm->turtle.uy : vm->turtle.fy);
            float nz = (axis == 0) ? vm->turtle.rz : ((axis == 1) ? vm->turtle.uz : vm->turtle.fz);
            float mx = vm->turtle.x + nx * off;
            float my = vm->turtle.y + ny * off;
            float mz = vm->turtle.z + nz * off;

            int end_3d = vm->scene.prim3d_count;
            int slice_len = end_3d - start_3d;
            bool fits = (end_3d + slice_len <= SCENE_MAX_3D_PRIMS);
            for (int i = start_3d; i < end_3d; i++) {
                Prim3D m = vm->scene.prims3d[i];
                if (m.op_type == OP3D_GROUP_PUSH) {
                    float dp = (m.px - mx) * nx + (m.py - my) * ny + (m.pz - mz) * nz;
                    m.px -= 2.0f * dp * nx;
                    m.py -= 2.0f * dp * ny;
                    m.pz -= 2.0f * dp * nz;
                    if (fits && m.p0 > 0.0f) m.p1 += (float)slice_len;
                    else m.p0 = 0.0f;
                    emit_prim3d_ctrl(vm, m, vm->scene.total_draw_ops);
                    continue;
                }
                if (m.op_type == OP3D_GROUP_POP || m.op_type == OP3D_SHELL) {
                    emit_prim3d_ctrl(vm, m, vm->scene.total_draw_ops - 1);
                    continue;
                }
                float dp = (m.px - mx) * nx + (m.py - my) * ny + (m.pz - mz) * nz;
                m.px -= 2.0f * dp * nx;
                m.py -= 2.0f * dp * ny;
                m.pz -= 2.0f * dp * nz;
                float df = m.fx * nx + m.fy * ny + m.fz * nz;
                m.fx -= 2.0f * df * nx;
                m.fy -= 2.0f * df * ny;
                m.fz -= 2.0f * df * nz;
                float du = m.ux * nx + m.uy * ny + m.uz * nz;
                m.ux -= 2.0f * du * nx;
                m.uy -= 2.0f * du * ny;
                m.uz -= 2.0f * du * nz;
                /* Toggle bit 8 (handedness flip) so cross(up, fwd) reflects local X instead of rotating 180 deg! */
                m.dom_flags = (float)(((int)(m.dom_flags + 0.5f)) ^ 8);
                emit_prim3d(vm, m);
            }
            int end_md = vm->scene.model_count;
            for (int i = start_md; i < end_md && vm->scene.model_count < SCENE_MAX_MODELS; i++) {
                PrimModel md = vm->scene.models[i];
                float dp = (md.px - mx) * nx + (md.py - my) * ny + (md.pz - mz) * nz;
                md.px -= 2.0f * dp * nx; md.py -= 2.0f * dp * ny; md.pz -= 2.0f * dp * nz;
                float df = md.fx * nx + md.fy * ny + md.fz * nz;
                md.fx -= 2.0f * df * nx; md.fy -= 2.0f * df * ny; md.fz -= 2.0f * df * nz;
                float du = md.ux * nx + md.uy * ny + md.uz * nz;
                md.ux -= 2.0f * du * nx; md.uy -= 2.0f * du * ny; md.uz -= 2.0f * du * nz;
                md.mirror_x = !md.mirror_x;
                md.draw_seq = vm->scene.total_draw_ops++;
                vm->scene.models[vm->scene.model_count++] = md;
            }
            int end_sp = vm->scene.sprite_count;
            for (int i = start_sp; i < end_sp && vm->scene.sprite_count < SCENE_MAX_SPRITES; i++) {
                PrimSprite sp = vm->scene.sprites[i];
                float dp = (sp.x - mx) * nx + (sp.y - my) * ny + (sp.z - mz) * nz;
                sp.x -= 2.0f * dp * nx; sp.y -= 2.0f * dp * ny; sp.z -= 2.0f * dp * nz;
                sp.flip_x = !sp.flip_x;
                sp.draw_seq = vm->scene.total_draw_ops++;
                vm->scene.sprites[vm->scene.sprite_count++] = sp;
            }
        } else {
            int end_2d = vm->scene.prim2d_count;
            float cx = vm->turtle.x + ((axis == 0) ? off : 0.0f);
            float cy = vm->turtle.y + ((axis == 1) ? off : 0.0f);
            for (int i = start_2d; i < end_2d; i++) {
                Prim2D m = vm->scene.prims2d[i];
                if (m.op_type == OP3D_GROUP_PUSH || m.op_type == OP3D_GROUP_POP || m.op_type == OP3D_SHELL) {
                    emit_prim2d_ctrl(vm, m, (m.op_type == OP3D_GROUP_PUSH) ? vm->scene.total_draw_ops : (vm->scene.total_draw_ops - 1));
                    continue;
                }
                if (axis == 0) {
                    m.x0 = 2.0f * cx - m.x0;
                    if (m.type == PRIM2D_SEGMENT || m.type == PRIM2D_TRIANGLE) m.x1 = 2.0f * cx - m.x1;
                    if (m.type == PRIM2D_TRIANGLE) m.x2 = 2.0f * cx - m.x2;
                    if (m.type == PRIM2D_RECT) m.radius = -m.radius;
                } else {
                    m.y0 = 2.0f * cy - m.y0;
                    if (m.type == PRIM2D_SEGMENT || m.type == PRIM2D_TRIANGLE) m.y1 = 2.0f * cy - m.y1;
                    if (m.type == PRIM2D_TRIANGLE) m.y2 = 2.0f * cy - m.y2;
                    if (m.type == PRIM2D_RECT) m.radius = -m.radius;
                }
                emit_prim2d_ctrl(vm, m, vm->scene.total_draw_ops++);
            }
        }
        return;
    }

    if (seq(cmd, "grid")) {
        int nx   = (int)val_as_num(eval_arg_named(vm, a, ac, "nx", 0, make_num(2)));
        int nz   = (int)val_as_num(eval_arg_named(vm, a, ac, "nz", 1,
                       eval_arg_named(vm, a, ac, "ny", 1, make_num(2))));
        float dx = (float)val_as_num(eval_arg_named(vm, a, ac, "dx", 2, make_num(2.0)));
        float dz = (float)val_as_num(eval_arg_named(vm, a, ac, "dz", 3,
                       eval_arg_named(vm, a, ac, "dy", 3, make_num(dx))));
        if (nx < 1) nx = 1;
        if (nz < 1) nz = 1;
        if (nx * nz > 256) { nx = 16; nz = 16; }

        TurtleState base = vm->turtle;
        for (int ix = 0; ix < nx && !vm->has_error && !vm->stopping; ix++) {
            float ox = ((float)ix - (float)(nx - 1) * 0.5f) * dx;
            for (int iz = 0; iz < nz && !vm->has_error && !vm->stopping; iz++) {
                float oz = ((float)iz - (float)(nz - 1) * 0.5f) * dz;
                push_turtle(vm);
                vm->turtle = base;
                if (vm->scene.mode == RENDER_MODE_3D) {
                    vm->turtle.x += base.rx * ox + base.fx * oz;
                    vm->turtle.y += base.ry * ox + base.fy * oz;
                    vm->turtle.z += base.rz * ox + base.fz * oz;
                } else {
                    vm->turtle.x += ox;
                    vm->turtle.y += oz;
                }
                exec_list(vm, &s->as.block_cmd_stmt.body);
                pop_turtle(vm);
            }
        }
        return;
    }

    if (seq(cmd, "polar")) {
        int n       = (int)val_as_num(eval_arg_named(vm, a, ac, "n", 0, make_num(6)));
        float rad   = (float)val_as_num(eval_arg_named(vm, a, ac, "radius", 1, make_num(3.0)));
        float start = (float)val_as_num(eval_arg_named(vm, a, ac, "start", 2, make_num(0.0)));
        if (n < 1) n = 1;
        if (n > 64) n = 64;

        TurtleState base = vm->turtle;
        for (int i = 0; i < n && !vm->has_error && !vm->stopping; i++) {
            float deg = start + (float)i * (360.0f / (float)n);
            push_turtle(vm);
            vm->turtle = base;
            if (vm->scene.mode == RENDER_MODE_3D) {
                float r_ang = -deg * DEG2RAD_F;
                vec3_rotate_axis(&vm->turtle.fx, &vm->turtle.fy, &vm->turtle.fz,
                                 vm->turtle.ux, vm->turtle.uy, vm->turtle.uz, r_ang);
                turtle_reortho(&vm->turtle);
                vm->turtle.x += vm->turtle.fx * rad;
                vm->turtle.y += vm->turtle.fy * rad;
                vm->turtle.z += vm->turtle.fz * rad;
            } else {
                float r_ang = (base.heading + deg) * DEG2RAD_F;
                vm->turtle.heading = base.heading + deg;
                vm->turtle.x += sinf(r_ang) * rad;
                vm->turtle.y += (vm->scene.mode == RENDER_MODE_RETRO ? -cosf(r_ang) : cosf(r_ang)) * rad;
            }
            exec_list(vm, &s->as.block_cmd_stmt.body);
            pop_turtle(vm);
        }
        return;
    }

    if (seq(cmd, "extrude") || seq(cmd, "revolve")) {
        bool is_extrude = seq(cmd, "extrude");
        float param0 = is_extrude
            ? (float)val_as_num(eval_arg_named(vm, a, ac, "height", 0,
                  eval_arg_named(vm, a, ac, "h", 0, make_num(1.0)))) * 0.5f
            : (float)val_as_num(eval_arg_named(vm, a, ac, "offset", 0, make_num(0.0)));
        float round_r = (float)val_as_num(eval_arg_named(vm, a, ac, "round", -1,
                            eval_arg_named(vm, a, ac, "bevel", -1, make_num(0.0))));
        if (round_r < 0.0f) round_r = 0.0f;
        LogoVal anc_v = eval_arg_named(vm, a, ac, "anchor", -1, make_sym(""));
        int anchor = parse_anchor_sym(anc_v.str, vm->turtle.anchor);

        bool prev_rec = vm->recording_profile;
        int prev_cnt  = vm->prof_count;
        float prev_tx = vm->prof_tx, prev_ty = vm->prof_ty, prev_hdg = vm->prof_heading;

        vm->recording_profile = true;
        vm->prof_count = 0;
        vm->prof_tx = 0.0f;
        vm->prof_ty = 0.0f;
        vm->prof_heading = 0.0f;
        exec_list(vm, &s->as.block_cmd_stmt.body);
        vm->recording_profile = prev_rec;

        int n = vm->prof_count;
        if (n >= 3) {
            float dx = vm->prof_x[n - 1] - vm->prof_x[0];
            float dy = vm->prof_y[n - 1] - vm->prof_y[0];
            if (dx * dx + dy * dy < 1e-6f) n--;
        }

        if (n >= 3 && vm->scene.poly_pt_count + n <= SCENE_MAX_POLY_PTS) {
            int start = vm->scene.poly_pt_count;
            float min_y = vm->prof_y[0], max_y = vm->prof_y[0];
            for (int i = 0; i < n; i++) {
                vm->scene.poly_pts[(start + i) * 2 + 0] = vm->prof_x[i];
                vm->scene.poly_pts[(start + i) * 2 + 1] = vm->prof_y[i];
                if (vm->prof_y[i] < min_y) min_y = vm->prof_y[i];
                if (vm->prof_y[i] > max_y) max_y = vm->prof_y[i];
            }
            vm->scene.poly_pt_count += n;

            Prim3D p = {0};
            fill_prim3d_from_turtle(vm, &p);
            p.type = is_extrude ? PRIM3D_EXTRUDE : PRIM3D_REVOLVE;
            p.p0 = is_extrude ? fmaxf(param0, 0.002f) : param0;
            p.p1 = (float)start;
            p.p2 = (float)n;
            p.round_r = round_r;

            if (is_extrude) {
                apply_anchor_offset(&p, anchor, p.p0 + round_r);
            } else {
                if (anchor == ANCHOR_BOTTOM) {
                    float shift = -(min_y - round_r);
                    p.px += p.ux * shift; p.py += p.uy * shift; p.pz += p.uz * shift;
                } else if (anchor == ANCHOR_TOP) {
                    float shift = -(max_y + round_r);
                    p.px += p.ux * shift; p.py += p.uy * shift; p.pz += p.uz * shift;
                }
            }
            emit_prim3d(vm, p);
        }

        vm->prof_count = prev_cnt;
        vm->prof_tx = prev_tx;
        vm->prof_ty = prev_ty;
        vm->prof_heading = prev_hdg;
        return;
    }
}

/* ============================================================================
 *  Actor Lifecycle, Spawning & Mailbox Execution
 * ============================================================================ */

static void run_actor_handler(LogoVM *vm, int slot, Stmt *handler, LogoVal *args, int arg_count) {
    if (!handler || slot < 0 || slot >= LOGO_MAX_ACTORS_LIVE) return;
    ActorInstance *act = &vm->actors[slot];
    if (!act->alive || act->pending_despawn) return;
    if (vm->call_depth >= LOGO_MAX_STACK - 1) return;

    int prev_actor = vm->current_actor;
    TurtleState prev_turtle = vm->turtle;
    int prev_turtle_sp = vm->turtle_sp;
    bool prev_stopping = vm->stopping;

    vm->current_actor = slot;
    vm->turtle = act->turtle;
    vm->stopping = false;

    int saved_locals = vm->local_count;
    vm->frame_base[vm->call_depth++] = saved_locals;
    int pc = handler->as.on_msg_stmt.param_count;
    for (int i = 0; i < pc; i++) {
        LogoVal v = (i < arg_count) ? args[i] : make_num(0);
        declare_var(vm, handler->as.on_msg_stmt.params[i], v, true);
    }

    exec_list(vm, &handler->as.on_msg_stmt.body);

    act->turtle = vm->turtle;
    vm->call_depth--;
    vm->local_count = saved_locals;
    vm->turtle_sp = prev_turtle_sp;
    vm->turtle = prev_turtle;
    vm->current_actor = prev_actor;
    vm->stopping = prev_stopping;
}

static void exec_spawn(LogoVM *vm, Stmt *s) {
    int def_idx = find_actor_def(vm, s->as.spawn_stmt.actor_name);
    if (def_idx < 0) {
        vm_error(vm, s->line, "Unknown actor type '%s'", s->as.spawn_stmt.actor_name);
        return;
    }
    Stmt *def = vm->actor_defs[def_idx];
    int count = s->as.spawn_stmt.count ? (int)val_as_num(eval_expr(vm, s->as.spawn_stmt.count)) : 1;
    if (count < 0) count = 0;
    if (count > LOGO_MAX_ACTORS_LIVE) count = LOGO_MAX_ACTORS_LIVE;

    /* Snapshot spawner's turtle state in case `here` is used */
    TurtleState spawner_turtle = vm->turtle;
    bool has_iter = s->as.spawn_stmt.iter_var[0] != '\0';

    for (int n = 0; n < count && !vm->has_error; n++) {
        int slot = -1;
        for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
            if (!vm->actors[i].alive) { slot = i; break; }
        }
        if (slot < 0) break; /* pool full */

        ActorInstance *act = &vm->actors[slot];
        memset(act, 0, sizeof(*act));
        act->alive = true;
        act->handle = ++vm->next_actor_handle;
        act->def_index = def_idx;
        turtle_reset(&act->turtle);
        if (s->as.spawn_stmt.at_here) {
            act->turtle.x = spawner_turtle.x;
            act->turtle.y = spawner_turtle.y;
            act->turtle.z = spawner_turtle.z;
            act->turtle.heading = spawner_turtle.heading;
            act->turtle.fx = spawner_turtle.fx; act->turtle.fy = spawner_turtle.fy; act->turtle.fz = spawner_turtle.fz;
            act->turtle.ux = spawner_turtle.ux; act->turtle.uy = spawner_turtle.uy; act->turtle.uz = spawner_turtle.uz;
            act->turtle.rx = spawner_turtle.rx; act->turtle.ry = spawner_turtle.ry; act->turtle.rz = spawner_turtle.rz;
        }

        /* Initialize default actor fields */
        int prev_actor = vm->current_actor;
        TurtleState prev_turtle = vm->turtle;
        bool prev_stopping = vm->stopping;

        vm->current_actor = slot;
        vm->turtle = act->turtle;
        vm->stopping = false;

        for (int f = 0; f < def->as.actor_def_stmt.fields.count; f++) {
            Stmt *fs = def->as.actor_def_stmt.fields.items[f];
            if (fs->kind == STMT_LET && act->field_count < LOGO_MAX_ACTOR_FIELDS) {
                LogoVal v = eval_expr(vm, fs->as.let_stmt.init);
                strcpy(act->fields[act->field_count].name, fs->as.let_stmt.name);
                act->fields[act->field_count].val = v;
                act->field_count++;
            }
        }

        /* Run optional spawn [ ... ] init block (can read spawner actor's fields!) */
        if (s->as.spawn_stmt.init_body.count > 0) {
            int prev_spawner = vm->spawner_actor;
            vm->spawner_actor = prev_actor;
            int saved_locals = vm->local_count;
            if (has_iter) declare_var(vm, s->as.spawn_stmt.iter_var, make_num((double)n), true);
            exec_list(vm, &s->as.spawn_stmt.init_body);
            vm->local_count = saved_locals;
            vm->spawner_actor = prev_spawner;
        }

        act->turtle = vm->turtle;
        vm->turtle = prev_turtle;
        vm->current_actor = prev_actor;
        vm->stopping = prev_stopping;

        /* Run optional `on spawn` handler on the new actor */
        Stmt *on_sp = find_actor_handler(def, "spawn");
        if (on_sp && !act->pending_despawn) {
            run_actor_handler(vm, slot, on_sp, NULL, 0);
        }
    }
}

static void exec_send(LogoVM *vm, Stmt *s) {
    if (vm->msg_count >= LOGO_MAX_MESSAGES) return;
    ActorMessage msg;
    memset(&msg, 0, sizeof(msg));
    msg.is_broadcast = s->as.send_stmt.is_broadcast;
    strcpy(msg.msg_name, s->as.send_stmt.msg_name);

    LogoVal tgt = eval_expr(vm, s->as.send_stmt.target);
    if (msg.is_broadcast) {
        msg.target_def = find_actor_def(vm, tgt.str);
        if (msg.target_def < 0) return;
    } else {
        msg.target_handle = (uint32_t)val_as_num(tgt);
        if (msg.target_handle == 0) return;
    }

    int ac = s->as.send_stmt.arg_count;
    if (ac > LOGO_MAX_MSG_ARGS) ac = LOGO_MAX_MSG_ARGS;
    msg.arg_count = ac;
    for (int i = 0; i < ac; i++) {
        msg.args[i] = eval_expr(vm, s->as.send_stmt.args[i].value);
    }
    msg.sender_x = vm->turtle.x;
    msg.sender_y = vm->turtle.y;
    msg.sender_z = vm->turtle.z;
    if (vm->current_actor >= 0 && vm->current_actor < LOGO_MAX_ACTORS_LIVE) {
        const ActorInstance *sa = &vm->actors[vm->current_actor];
        msg.sender_handle = sa->handle;
        snprintf(msg.sender_name, sizeof(msg.sender_name), "%.23s",
                 vm->actor_defs[sa->def_index]->as.actor_def_stmt.name);
    } else {
        msg.sender_handle = 0;
        snprintf(msg.sender_name, sizeof(msg.sender_name), "world");
    }
    vm->msg_queue[vm->msg_count++] = msg;
}

static void record_debug_msg(LogoVM *vm, const ActorMessage *msg, int target_slot) {
    vm->scene.frame_msg_count++;
    if (vm->scene.debug_msg_count >= SCENE_MAX_DEBUG_MSGS) return;
    const ActorInstance *ta = &vm->actors[target_slot];
    DebugMsgEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.sx = msg->sender_x; ev.sy = msg->sender_y; ev.sz = msg->sender_z;
    ev.tx = ta->turtle.x;  ev.ty = ta->turtle.y;  ev.tz = ta->turtle.z;
    ev.sender_id = (int)msg->sender_handle;
    snprintf(ev.sender_name, sizeof(ev.sender_name), "%.23s", msg->sender_name);
    ev.target_id = (int)ta->handle;
    snprintf(ev.target_name, sizeof(ev.target_name), "%.23s",
             vm->actor_defs[ta->def_index]->as.actor_def_stmt.name);
    snprintf(ev.msg_name, sizeof(ev.msg_name), "%.23s", msg->msg_name);
    ev.is_broadcast = msg->is_broadcast;
    vm->scene.debug_msgs[vm->scene.debug_msg_count++] = ev;
}

static void deliver_actor_messages(LogoVM *vm) {
    for (int wave = 0; wave < 4 && vm->msg_count > 0 && !vm->has_error; wave++) {
        int count = vm->msg_count;
        if (count > LOGO_MAX_MESSAGES) count = LOGO_MAX_MESSAGES;
        memcpy(vm->msg_batch, vm->msg_queue, (size_t)count * sizeof(ActorMessage));
        vm->msg_count = 0;

        for (int m = 0; m < count && !vm->has_error; m++) {
            ActorMessage *msg = &vm->msg_batch[m];
            if (msg->is_broadcast) {
                Stmt *def = vm->actor_defs[msg->target_def];
                Stmt *h = find_actor_handler(def, msg->msg_name);
                if (!h) continue;
                for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
                    if (vm->actors[i].alive && !vm->actors[i].pending_despawn &&
                        vm->actors[i].def_index == msg->target_def) {
                        record_debug_msg(vm, msg, i);
                        run_actor_handler(vm, i, h, msg->args, msg->arg_count);
                    }
                }
            } else {
                int slot = find_actor_by_handle(vm, msg->target_handle);
                if (slot < 0) continue;
                Stmt *def = vm->actor_defs[vm->actors[slot].def_index];
                Stmt *h = find_actor_handler(def, msg->msg_name);
                if (h) {
                    record_debug_msg(vm, msg, slot);
                    run_actor_handler(vm, slot, h, msg->args, msg->arg_count);
                }
            }
        }
    }
}

static void reap_despawned_actors(LogoVM *vm) {
    for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
        if (vm->actors[i].alive && vm->actors[i].pending_despawn) {
            vm->actors[i].alive = false;
            vm->actors[i].pending_despawn = false;
            vm->actors[i].handle = 0;
        }
    }
}

static void exec_stmt(LogoVM *vm, Stmt *s) {
    if (!s || vm->has_error || vm->stopping) return;

    switch (s->kind) {
        case STMT_PROC:
        case STMT_ON_FRAME:
        case STMT_ACTOR_DEF:
        case STMT_ON_MSG:
            /* Already registered during init */
            break;

        case STMT_SPAWN:
            exec_spawn(vm, s);
            break;

        case STMT_DESPAWN:
            if (vm->current_actor >= 0) {
                vm->actors[vm->current_actor].pending_despawn = true;
                vm->stopping = true;
            }
            break;

        case STMT_SEND:
            exec_send(vm, s);
            break;

        case STMT_LET: {
            LogoVal v = eval_expr(vm, s->as.let_stmt.init);
            declare_var(vm, s->as.let_stmt.name, v, false);
            break;
        }

        case STMT_ASSIGN: {
            LogoVal rhs = eval_expr(vm, s->as.assign_stmt.value);
            if (vm->current_actor >= 0) {
                float *tfield = NULL;
                if (seq(s->as.assign_stmt.name, "x"))            tfield = &vm->turtle.x;
                else if (seq(s->as.assign_stmt.name, "y"))       tfield = &vm->turtle.y;
                else if (seq(s->as.assign_stmt.name, "z"))       tfield = &vm->turtle.z;
                else if (seq(s->as.assign_stmt.name, "heading")) tfield = &vm->turtle.heading;
                if (tfield) {
                    double cur = (double)(*tfield);
                    double b = val_as_num(rhs);
                    switch (s->as.assign_stmt.compound_op) {
                        case OP_EQ:  cur = b; break;
                        case OP_ADD: cur += b; break;
                        case OP_SUB: cur -= b; break;
                        case OP_MUL: cur *= b; break;
                        case OP_DIV: cur = (fabs(b) > 1e-9) ? cur / b : 0.0; break;
                        default: break;
                    }
                    *tfield = (float)cur;
                    break;
                }
            }
            LogoVar *var = find_var(vm, s->as.assign_stmt.name);
            if (!var) {
                declare_var(vm, s->as.assign_stmt.name, rhs, false);
                break;
            }
            if (s->as.assign_stmt.compound_op == OP_EQ) {
                var->val = rhs;
            } else {
                double a = val_as_num(var->val);
                double b = val_as_num(rhs);
                switch (s->as.assign_stmt.compound_op) {
                    case OP_ADD: a += b; break;
                    case OP_SUB: a -= b; break;
                    case OP_MUL: a *= b; break;
                    case OP_DIV: a = (fabs(b) > 1e-9) ? a / b : 0.0; break;
                    default: break;
                }
                var->val = make_num(a);
            }
            break;
        }

        case STMT_INDEX_ASSIGN: {
            LogoVar *var = find_var(vm, s->as.index_assign_stmt.name);
            int idx = (int)val_as_num(eval_expr(vm, s->as.index_assign_stmt.index));
            double rhs = val_as_num(eval_expr(vm, s->as.index_assign_stmt.value));
            if (!var) {
                vm_error(vm, s->line, "Unknown list variable '%s'", s->as.index_assign_stmt.name);
                break;
            }
            if (idx < 0 || idx >= LOGO_MAX_LIST) {
                vm_error(vm, s->line, "List index %d out of bounds for '%s'", idx, s->as.index_assign_stmt.name);
                break;
            }
            double cur = (double)var->val.vec[idx];
            switch (s->as.index_assign_stmt.compound_op) {
                case OP_EQ:  cur = rhs; break;
                case OP_ADD: cur += rhs; break;
                case OP_SUB: cur -= rhs; break;
                case OP_MUL: cur *= rhs; break;
                case OP_DIV: cur = (fabs(rhs) > 1e-9) ? cur / rhs : 0.0; break;
                default: break;
            }
            var->val.vec[idx] = (float)cur;
            if (idx >= var->val.list_len) var->val.list_len = idx + 1;
            break;
        }

        case STMT_IF: {
            LogoVal c = eval_expr(vm, s->as.if_stmt.cond);
            if (val_truthy(c)) exec_list(vm, &s->as.if_stmt.then_branch);
            else if (s->as.if_stmt.else_branch.count > 0) exec_list(vm, &s->as.if_stmt.else_branch);
            break;
        }

        case STMT_REPEAT: {
            int n = (int)val_as_num(eval_expr(vm, s->as.repeat_stmt.count));
            if (n > 20000) n = 20000;
            bool has_iter = s->as.repeat_stmt.iter_var[0] != '\0';
            int saved_locals = vm->local_count;
            for (int i = 0; i < n && !vm->has_error && !vm->stopping; i++) {
                if (has_iter) declare_var(vm, s->as.repeat_stmt.iter_var, make_num((double)i), true);
                exec_list(vm, &s->as.repeat_stmt.body);
            }
            vm->local_count = saved_locals;
            break;
        }

        case STMT_WHILE: {
            int guard = 0;
            while (val_truthy(eval_expr(vm, s->as.while_stmt.cond)) &&
                   !vm->has_error && !vm->stopping && guard++ < 10000) {
                exec_list(vm, &s->as.while_stmt.body);
            }
            break;
        }

        case STMT_STOP:
            vm->return_val = s->as.ret_expr ? eval_expr(vm, s->as.ret_expr) : make_num(0);
            vm->stopping = true;
            break;

        case STMT_CMD:
            exec_cmd(vm, s);
            break;

        case STMT_BLOCK_CMD:
            exec_block_cmd(vm, s);
            break;
    }
}

static void exec_list(LogoVM *vm, StmtList *list) {
    for (int i = 0; i < list->count && !vm->has_error && !vm->stopping; i++) {
        exec_stmt(vm, list->items[i]);
    }
}

/* ============================================================================
 *  Public VM Lifecycle
 * ============================================================================ */

static float vm_eval_custom_sdf_cb(void *ud, float x, float y, float z,
                                   float p0, float p1, float p2, float p3, int id) {
    LogoVM *vm = (LogoVM *)ud;
    if (!vm || !vm->user_sdf_proc || vm->has_error) return 1e5f;
    if (vm->call_depth >= LOGO_MAX_STACK - 2) return 1e5f;

    Stmt *proc = vm->user_sdf_proc;
    double raw_args[8] = { x, y, z, p0, p1, p2, p3, (double)id };
    int pc = proc->as.proc_stmt.param_count;

    int saved_locals = vm->local_count;
    bool saved_stopping = vm->stopping;
    LogoVal saved_ret = vm->return_val;

    vm->stopping = false;
    vm->return_val = make_num(1e5);
    vm->frame_base[vm->call_depth++] = saved_locals;
    for (int i = 0; i < pc; i++) {
        double v = (i < 8) ? raw_args[i] : 0.0;
        declare_var(vm, proc->as.proc_stmt.params[i], make_num(v), true);
    }
    exec_list(vm, &proc->as.proc_stmt.body);
    float d = (float)val_as_num(vm->return_val);

    vm->call_depth--;
    vm->local_count = saved_locals;
    vm->stopping = saved_stopping;
    vm->return_val = saved_ret;
    return d;
}

void logo_vm_init(LogoVM *vm, LogoProgram *prog) {
    memset(vm, 0, sizeof(*vm));
    vm->prog = prog;
    vm->rng_state = 0x12345678u;
    vm->current_actor = -1;
    vm->spawner_actor = -1;
    logo_scene_defaults(&vm->base_scene);
    vm->base_scene.baked_meshes = &vm->baked_meshes;
    vm->base_scene.buffers = &vm->buffers;
    vm->scene = vm->base_scene;
    turtle_reset(&vm->turtle);

    if (!prog) return;
    for (int i = 0; i < prog->top_level.count; i++) {
        Stmt *s = prog->top_level.items[i];
        if (s->kind == STMT_PROC && vm->proc_count < LOGO_MAX_PROCS) {
            vm->procs[vm->proc_count++] = s;
        } else if (s->kind == STMT_ACTOR_DEF && vm->actor_def_count < LOGO_MAX_ACTOR_DEFS) {
            vm->actor_defs[vm->actor_def_count++] = s;
        } else if (s->kind == STMT_ON_FRAME) {
            vm->on_frame = s;
        }
    }
    vm->user_sdf_proc = find_proc(vm, "user_sdf");
    if (vm->user_sdf_proc) {
        vm->base_scene.eval_custom_sdf = vm_eval_custom_sdf_cb;
        vm->base_scene.custom_sdf_ud = vm;
        vm->scene.eval_custom_sdf = vm_eval_custom_sdf_cb;
        vm->scene.custom_sdf_ud = vm;
    }
}

void logo_vm_run_init(LogoVM *vm, LogoHostInput input) {
    if (!vm->prog || vm->prog->has_error) return;
    vm->input = input;
    vm->time = 0.0;
    vm->dt = 0.016;
    vm->current_actor = -1;
    vm->msg_count = 0;
    vm->str_arena_pos = 0;
    for (int i = 0; i < vm->buffers.count; i++) vm->buffers.items[i].rendered_this_frame = false;
    logo_scene_defaults(&vm->scene);
    vm->scene.baked_meshes = &vm->baked_meshes;
    vm->scene.buffers = &vm->buffers;
    if (vm->user_sdf_proc) {
        vm->scene.eval_custom_sdf = vm_eval_custom_sdf_cb;
        vm->scene.custom_sdf_ud = vm;
    }
    turtle_reset(&vm->turtle);
    vm->turtle_sp = 0;
    vm->call_depth = 0;
    vm->local_count = 0;
    vm->stopping = false;

    exec_list(vm, &vm->prog->top_level);
    deliver_actor_messages(vm);
    reap_despawned_actors(vm);
    vm->scene.baked_meshes = &vm->baked_meshes;
    vm->scene.buffers = &vm->buffers;
    vm->base_scene = vm->scene;
}

void logo_vm_run_frame(LogoVM *vm, double time, double dt, LogoHostInput input) {
    if (!vm->prog || vm->prog->has_error || vm->has_error) return;
    vm->time = time;
    vm->dt = dt;
    vm->input = input;
    vm->current_actor = -1;
    vm->str_arena_pos = 0;

    /* Reset per-frame scene primitives while keeping init-configured mode/FX/sky/light */
    vm->scene = vm->base_scene;
    vm->scene.baked_meshes = &vm->baked_meshes;
    vm->scene.buffers = &vm->buffers;
    if (vm->on_frame || vm->actor_def_count > 0) {
        vm->scene.prim2d_count = 0;
        vm->scene.prim3d_count = 0;
        vm->scene.poly_pt_count = 0;
        vm->scene.sprite_count = 0;
        vm->scene.model_count = 0;
        vm->scene.text_count = 0;
        vm->scene.total_draw_ops = 0;
        vm->scene.frame_msg_count = 0;
        vm->scene.debug_msg_count = 0;
        vm->scene.debug_probe_count = 0;
    }

    if (vm->on_frame) {
        turtle_reset(&vm->turtle);
        vm->turtle_sp = 0;
        vm->call_depth = 0;
        vm->local_count = 0;
        vm->stopping = false;

        vm->frame_base[vm->call_depth++] = 0;
        declare_var(vm, vm->on_frame->as.on_frame_stmt.dt_param, make_num(dt), true);
        exec_list(vm, &vm->on_frame->as.on_frame_stmt.body);
        vm->call_depth--;
        vm->local_count = 0;
    }

    if (vm->actor_def_count > 0 && !vm->has_error) {
        deliver_actor_messages(vm);

        /* Snapshot alive actors so newly spawned actors start cleanly next frame */
        bool run_slot[LOGO_MAX_ACTORS_LIVE];
        for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
            run_slot[i] = vm->actors[i].alive && !vm->actors[i].pending_despawn;
        }

        LogoVal dt_val = make_num(dt);
        for (int i = 0; i < LOGO_MAX_ACTORS_LIVE && !vm->has_error; i++) {
            if (!run_slot[i] || !vm->actors[i].alive || vm->actors[i].pending_despawn) continue;
            Stmt *def = vm->actor_defs[vm->actors[i].def_index];
            Stmt *fh = find_actor_handler(def, "frame");
            if (fh) run_actor_handler(vm, i, fh, &dt_val, 1);
        }

        deliver_actor_messages(vm);
        reap_despawned_actors(vm);
    }

    int alive_cnt = 0;
    for (int i = 0; i < LOGO_MAX_ACTORS_LIVE; i++) {
        if (vm->actors[i].alive && !vm->actors[i].pending_despawn) alive_cnt++;
    }
    vm->scene.live_actor_count = alive_cnt;
}
