#include "logo_lang.h"
#include "renderer.h"
#include "sdf_cpu.h"

#include <ctype.h>
#include <math.h>
#include <raylib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define WASM_EXPORT
#endif

static bool g_input_enabled = true;

static const char *BUILTIN_EXAMPLES[] = {
    "examples/01_retro_arcade.logo",
    "examples/02_neon_2d.logo",
    "examples/03_3d_crystal_tree.logo",
    "examples/04_retro_3d.logo",
    "examples/05_custom_shader.logo",
    "examples/06_actor_swarm.logo",
    "examples/07_hades_courtyard.logo",
    "examples/08_csg_dungeon.logo",
    "examples/09_advanced_operators.logo"
};
static const int NUM_EXAMPLES = 9;

/* Simple cached WAV sound bank + zero-asset procedural synth bank */
#define MAX_CACHED_SOUNDS 32
#define MAX_CACHED_SYNTHS 48
typedef struct {
    char path[256];
    Sound sound;
    bool loaded;
} CachedSound;

typedef struct {
    uint64_t key;
    Sound sound;
    bool loaded;
} CachedSynth;

static CachedSound g_sounds[MAX_CACHED_SOUNDS];
static int g_sound_count = 0;
static CachedSynth g_synths[MAX_CACHED_SYNTHS];
static int g_synth_count = 0;
static int g_synth_ring = 0;

static void host_play_sound(const char *path, float volume, float pitch) {
    if (!path || !path[0] || !IsAudioDeviceReady()) return;
    for (int i = 0; i < g_sound_count; i++) {
        if (strcmp(g_sounds[i].path, path) == 0) {
            if (g_sounds[i].loaded) {
                SetSoundVolume(g_sounds[i].sound, volume);
                SetSoundPitch(g_sounds[i].sound, pitch > 0.05f ? pitch : 1.0f);
                PlaySound(g_sounds[i].sound);
            }
            return;
        }
    }
    if (g_sound_count >= MAX_CACHED_SOUNDS) return;
    CachedSound *slot = &g_sounds[g_sound_count++];
    snprintf(slot->path, sizeof(slot->path), "%s", path);
    if (FileExists(path)) {
        slot->sound = LoadSound(path);
        slot->loaded = (slot->sound.frameCount > 0);
        if (slot->loaded) {
            SetSoundVolume(slot->sound, volume);
            SetSoundPitch(slot->sound, pitch > 0.05f ? pitch : 1.0f);
            PlaySound(slot->sound);
        }
    }
}

static void host_play_synth(int wave, float freq, float slide, float dur, float vol, float duty) {
    if (!IsAudioDeviceReady()) return;
    if (wave < 0) wave = 0;
    if (wave > 4) wave = 4;
    freq = fminf(fmaxf(freq, 20.0f), 12000.0f);
    slide = fminf(fmaxf(slide, -8000.0f), 8000.0f);
    dur = fminf(fmaxf(dur, 0.015f), 2.5f);
    vol = fminf(fmaxf(vol, 0.0f), 1.0f);
    duty = fminf(fmaxf(duty, 0.05f), 0.95f);
    if (vol <= 0.001f) return;

    /* Quantize synthesis parameters into a 64-bit cache key (0 allocations on repeat triggers!) */
    uint64_t fq = (uint64_t)(int)(freq * 2.0f + 0.5f);
    uint64_t sq = (uint64_t)(int)((slide + 10000.0f) * 2.0f + 0.5f);
    uint64_t dq = (uint64_t)(int)(dur * 200.0f + 0.5f);
    uint64_t uq = (uint64_t)(int)(duty * 100.0f + 0.5f);
    uint64_t key = ((uint64_t)wave << 56) ^ (fq << 38) ^ (sq << 20) ^ (dq << 8) ^ uq;

    for (int i = 0; i < g_synth_count; i++) {
        if (g_synths[i].loaded && g_synths[i].key == key) {
            SetSoundVolume(g_synths[i].sound, vol);
            PlaySound(g_synths[i].sound);
            return;
        }
    }

    const int sample_rate = 44100;
    int frames = (int)(dur * (float)sample_rate);
    if (frames < 256) frames = 256;
    short *pcm = (short *)malloc((size_t)frames * sizeof(short));
    if (!pcm) return;

    float phase = 0.0f;
    uint32_t lfsr = 0xACE1u;
    float noise_acc = 0.0f;
    float noise_val = 0.5f;
    int attack_samples = sample_rate * 3 / 1000; /* 3 ms click-free attack */
    if (attack_samples < 1) attack_samples = 1;

    for (int i = 0; i < frames; i++) {
        float t_norm = (float)i / (float)frames;
        float cur_f = fmaxf(20.0f, freq + slide * t_norm);
        float dt_p = cur_f / (float)sample_rate;
        phase += dt_p;
        phase -= floorf(phase);

        float s = 0.0f;
        if (wave == 0) {
            s = sinf(phase * 6.2831853f);
        } else if (wave == 1) {
            s = (phase < duty) ? 0.82f : -0.82f;
        } else if (wave == 2) {
            s = 2.0f * phase - 1.0f;
        } else if (wave == 3) {
            s = 1.0f - 4.0f * fabsf(phase - 0.5f);
        } else {
            noise_acc += cur_f / 2400.0f;
            while (noise_acc >= 1.0f) {
                noise_acc -= 1.0f;
                uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1u;
                lfsr = (lfsr >> 1) | (bit << 15);
                noise_val = ((float)(lfsr & 0xFFFFu) / 32767.5f) - 1.0f;
            }
            s = noise_val;
        }

        float env = powf(fmaxf(1.0f - t_norm, 0.0f), 0.65f);
        if (i < attack_samples) env *= (float)i / (float)attack_samples;
        int iv = (int)(s * env * 28000.0f);
        if (iv >  32767) iv =  32767;
        if (iv < -32767) iv = -32767;
        pcm[i] = (short)iv;
    }

    Wave wv = {0};
    wv.frameCount = (unsigned int)frames;
    wv.sampleRate = (unsigned int)sample_rate;
    wv.sampleSize = 16;
    wv.channels   = 1;
    wv.data       = pcm;

    int slot_idx = 0;
    if (g_synth_count < MAX_CACHED_SYNTHS) {
        slot_idx = g_synth_count++;
    } else {
        slot_idx = g_synth_ring;
        g_synth_ring = (g_synth_ring + 1) % MAX_CACHED_SYNTHS;
        if (g_synths[slot_idx].loaded) {
            UnloadSound(g_synths[slot_idx].sound);
            g_synths[slot_idx].loaded = false;
        }
    }
    g_synths[slot_idx].sound = LoadSoundFromWave(wv);
    g_synths[slot_idx].key = key;
    g_synths[slot_idx].loaded = (g_synths[slot_idx].sound.frameCount > 0);
    UnloadWave(wv); /* Frees pcm */

    if (g_synths[slot_idx].loaded) {
        SetSoundVolume(g_synths[slot_idx].sound, vol);
        PlaySound(g_synths[slot_idx].sound);
    }
}

#ifndef __EMSCRIPTEN__
static void host_unload_sounds(void) {
    for (int i = 0; i < g_sound_count; i++) {
        if (g_sounds[i].loaded) UnloadSound(g_sounds[i].sound);
    }
    g_sound_count = 0;
    for (int i = 0; i < g_synth_count; i++) {
        if (g_synths[i].loaded) UnloadSound(g_synths[i].sound);
    }
    g_synth_count = 0;
}
#endif

static int map_key_name(const char *name) {
    if (!name) return 0;
    if (strcmp(name, "left") == 0  || strcmp(name, "a") == 0) return KEY_LEFT;
    if (strcmp(name, "right") == 0 || strcmp(name, "d") == 0) return KEY_RIGHT;
    if (strcmp(name, "up") == 0    || strcmp(name, "w") == 0) return KEY_UP;
    if (strcmp(name, "down") == 0  || strcmp(name, "s") == 0) return KEY_DOWN;
    if (strcmp(name, "space") == 0) return KEY_SPACE;
    if (strcmp(name, "enter") == 0) return KEY_ENTER;
    if (strcmp(name, "shift") == 0) return KEY_LEFT_SHIFT;
    if (strlen(name) == 1) {
        char c = (char)toupper((unsigned char)name[0]);
        if (c >= 'A' && c <= 'Z') return KEY_A + (c - 'A');
        if (c >= '0' && c <= '9') return KEY_ZERO + (c - '0');
    }
    return 0;
}

static bool host_is_key_down(const char *name) {
    if (!g_input_enabled) return false;
    int k = map_key_name(name);
    if (k == KEY_LEFT)  return IsKeyDown(KEY_LEFT)  || IsKeyDown(KEY_A);
    if (k == KEY_RIGHT) return IsKeyDown(KEY_RIGHT) || IsKeyDown(KEY_D);
    if (k == KEY_UP)    return IsKeyDown(KEY_UP)    || IsKeyDown(KEY_W);
    if (k == KEY_DOWN)  return IsKeyDown(KEY_DOWN)  || IsKeyDown(KEY_S);
    return k ? IsKeyDown(k) : false;
}

static bool host_is_key_pressed(const char *name) {
    if (!g_input_enabled) return false;
    int k = map_key_name(name);
    return k ? IsKeyPressed(k) : false;
}

static int map_mouse_btn(int button) {
    if (button == 1) return MOUSE_BUTTON_RIGHT;
    if (button == 2) return MOUSE_BUTTON_MIDDLE;
    return MOUSE_BUTTON_LEFT;
}

static bool host_is_mouse_down(int button) {
    if (!g_input_enabled) return false;
    return IsMouseButtonDown(map_mouse_btn(button));
}

static bool host_is_mouse_pressed(int button) {
    if (!g_input_enabled) return false;
    return IsMouseButtonPressed(map_mouse_btn(button));
}

static char *read_entire_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)len + 1);
    size_t n = fread(buf, 1, (size_t)len, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static time_t file_mtime(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) return st.st_mtime;
    return 0;
}

typedef struct {
    char path[512];
    time_t mtime;
    bool is_memory_script;
    LogoProgram *prog;
    LogoVM *vm;
    double elapsed;
    char load_err[LOGO_MAX_ERR];
} ScriptSession;

#ifndef __EMSCRIPTEN__
static void session_free(ScriptSession *sess) {
    if (sess->prog) { logo_program_free(sess->prog); sess->prog = NULL; }
    if (sess->vm)   { logo_vm_free(sess->vm); free(sess->vm); sess->vm = NULL; }
}
#endif

static bool session_load_source(ScriptSession *sess, const char *label, const char *src, LogoHostInput input) {
    if (sess->prog) {
        logo_program_free(sess->prog);
        sess->prog = NULL;
    }
    if (!sess->vm) sess->vm = (LogoVM *)calloc(1, sizeof(LogoVM));
    else { logo_vm_free(sess->vm); memset(sess->vm, 0, sizeof(LogoVM)); }
    sess->load_err[0] = '\0';
    snprintf(sess->path, sizeof(sess->path), "%s", label ? label : "editor.logo");
    sess->mtime = 0;
    sess->is_memory_script = true;
    sess->elapsed = 0.0;

    sess->prog = logo_parse(src ? src : "");
    if (sess->prog->has_error) {
        snprintf(sess->load_err, sizeof(sess->load_err), "%s", sess->prog->error);
        return false;
    }

    logo_vm_init(sess->vm, sess->prog);
    logo_vm_run_init(sess->vm, input);
    if (sess->vm->has_error) {
        snprintf(sess->load_err, sizeof(sess->load_err), "%s", sess->vm->error);
        return false;
    }
    return true;
}

static bool session_load(ScriptSession *sess, const char *path, LogoHostInput input) {
    if (sess->prog) {
        logo_program_free(sess->prog);
        sess->prog = NULL;
    }
    if (!sess->vm) sess->vm = (LogoVM *)calloc(1, sizeof(LogoVM));
    else { logo_vm_free(sess->vm); memset(sess->vm, 0, sizeof(LogoVM)); }
    sess->load_err[0] = '\0';
    strncpy(sess->path, path, sizeof(sess->path) - 1);
    sess->mtime = file_mtime(path);
    sess->is_memory_script = false;
    sess->elapsed = 0.0;

    char *src = read_entire_file(path);
    if (!src) {
        snprintf(sess->load_err, sizeof(sess->load_err), "Could not open script: %s", path);
        return false;
    }

    sess->prog = logo_parse(src);
    free(src);

    if (sess->prog->has_error) {
        snprintf(sess->load_err, sizeof(sess->load_err), "%s", sess->prog->error);
        return false;
    }

    logo_vm_init(sess->vm, sess->prog);
    logo_vm_run_init(sess->vm, input);
    if (sess->vm->has_error) {
        snprintf(sess->load_err, sizeof(sess->load_err), "%s", sess->vm->error);
        return false;
    }
    return true;
}

static const char *mode_name(RenderMode m) {
    switch (m) {
        case RENDER_MODE_RETRO: return "RETRO";
        case RENDER_MODE_2D:    return "2D";
        case RENDER_MODE_3D:    return "3D";
    }
    return "?";
}

/* ============================================================================
 *  Visual Slow-Motion Turtle Debugger (-debug / --debug / F5)
 * ============================================================================ */

#define DEBUG_MAX_MSG_TRAILS 32

typedef struct {
    DebugMsgEvent ev;
    double ttl;       /* Remaining real-time visibility (seconds) */
    double max_ttl;
} DebugMsgTrail;

typedef struct {
    bool enabled;
    bool paused;
    double sim_time;      /* Simulated clock (seconds) */
    double sim_scale;     /* Time scale multiplier (default 0.15x in -debug) */
    int sim_frame;        /* Simulated frame counter */
    double last_dt_sim;   /* Last simulated dt (seconds) */
    double last_dt_real;  /* Last real wall-clock dt (seconds) */
    double draw_step_f;   /* Fractional turtle primitive playback cursor */
    double draw_rate;     /* Base turtle draw ops/second at 1.0x draw speed */
    int total_msgs;       /* Cumulative delivered actor messages */
    DebugMsgTrail trails[DEBUG_MAX_MSG_TRAILS];
    int trail_count;
} DebugState;

typedef struct {
    bool valid;
    bool is_3d;
    float x, y, z;
    float angle_rad;
    int active_seq;
    int total_ops;
    int actor_id;
    char actor_tag[32];   /* "hero#1", "drone#7", or "world" */
    char label[96];
} DebugCursorInfo;

static void debug_reset_playback(DebugState *dbg) {
    dbg->sim_time = 0.0;
    dbg->sim_frame = 0;
    dbg->draw_step_f = 0.0;
    dbg->total_msgs = 0;
    dbg->trail_count = 0;
}

static void debug_record_frame_msgs(DebugState *dbg, const SceneIR *sc, double dt_real, bool new_vm_step) {
    /* Decay existing trails when not paused */
    if (!dbg->paused) {
        int dst = 0;
        for (int i = 0; i < dbg->trail_count; i++) {
            dbg->trails[i].ttl -= dt_real;
            if (dbg->trails[i].ttl > 0.0) {
                dbg->trails[dst++] = dbg->trails[i];
            }
        }
        dbg->trail_count = dst;
    }
    if (!new_vm_step) return;
    /* Append newly delivered actor messages from this VM step */
    if (sc->frame_msg_count > 0) {
        dbg->total_msgs += sc->frame_msg_count;
    }
    for (int i = 0; i < sc->debug_msg_count; i++) {
        if (dbg->trail_count < DEBUG_MAX_MSG_TRAILS) {
            dbg->trails[dbg->trail_count].ev = sc->debug_msgs[i];
            dbg->trails[dbg->trail_count].ttl = 0.90;
            dbg->trails[dbg->trail_count].max_ttl = 0.90;
            dbg->trail_count++;
        } else {
            memmove(&dbg->trails[0], &dbg->trails[1], (DEBUG_MAX_MSG_TRAILS - 1) * sizeof(DebugMsgTrail));
            dbg->trails[DEBUG_MAX_MSG_TRAILS - 1].ev = sc->debug_msgs[i];
            dbg->trails[DEBUG_MAX_MSG_TRAILS - 1].ttl = 0.90;
            dbg->trails[DEBUG_MAX_MSG_TRAILS - 1].max_ttl = 0.90;
        }
    }
}

static void format_actor_tag(int actor_id, const char *actor_name, char out[32]) {
    if (actor_id > 0 && actor_name && actor_name[0]) {
        snprintf(out, 32, "%.18s#%d", actor_name, actor_id);
    } else {
        snprintf(out, 32, "world");
    }
}

static void build_debug_scene_slice(const SceneIR *full, SceneIR *out, double step_f, DebugCursorInfo *cur) {
    *out = *full;
    memset(cur, 0, sizeof(*cur));
    cur->total_ops = full->total_draw_ops;

    if (full->total_draw_ops <= 0) {
        snprintf(cur->label, sizeof(cur->label), "IDLE (0 draw ops)");
        return;
    }
    if (step_f >= (double)full->total_draw_ops) {
        cur->active_seq = full->total_draw_ops;
        snprintf(cur->label, sizeof(cur->label), "COMPLETE (Backspace to replay)");
        return;
    }

    if (step_f < 0.0) step_f = 0.0;
    int active_seq = (int)floor(step_f);
    float frac = (float)(step_f - floor(step_f));
    if (frac < 0.03f) frac = 0.03f;
    if (frac > 1.0f) frac = 1.0f;
    cur->active_seq = active_seq + 1;

    out->prim2d_count = 0;
    out->prim3d_count = 0;
    out->sprite_count = 0;
    out->model_count  = 0;
    out->text_count   = 0;

    int open_groups_2d = 0;
    for (int i = 0; i < full->prim2d_count; i++) {
        Prim2D p = full->prims2d[i];
        if (p.draw_seq > active_seq) continue;
        bool is_ctrl2d = (p.op_type == OP3D_GROUP_PUSH || p.op_type == OP3D_GROUP_POP || p.op_type == OP3D_SHELL);
        if (p.op_type == OP3D_GROUP_PUSH) { p.x1 = 0.0f; open_groups_2d++; }
        else if (p.op_type == OP3D_GROUP_POP && open_groups_2d > 0) open_groups_2d--;
        if (!is_ctrl2d && p.draw_seq == active_seq) {
            cur->valid = true;
            cur->is_3d = false;
            cur->actor_id = p.actor_id;
            format_actor_tag(p.actor_id, p.actor_name, cur->actor_tag);
            if (p.type == PRIM2D_SEGMENT) {
                float nx = p.x0 + (p.x1 - p.x0) * frac;
                float ny = p.y0 + (p.y1 - p.y0) * frac;
                cur->angle_rad = atan2f(p.y1 - p.y0, p.x1 - p.x0);
                p.x1 = nx;
                p.y1 = ny;
                cur->x = nx;
                cur->y = ny;
                snprintf(cur->label, sizeof(cur->label), "SEGMENT (%.0f,%.0f)->(%.0f,%.0f)", p.x0, p.y0, nx, ny);
            } else if (p.type == PRIM2D_CIRCLE) {
                p.radius *= (0.25f + 0.75f * frac);
                cur->x = p.x0; cur->y = p.y0;
                snprintf(cur->label, sizeof(cur->label), "DOT/CIRCLE r=%.1f @ (%.0f,%.0f)", p.radius, p.x0, p.y0);
            } else if (p.type == PRIM2D_RECT) {
                p.x2 *= (0.25f + 0.75f * frac);
                p.y2 *= (0.25f + 0.75f * frac);
                cur->x = p.x0; cur->y = p.y0;
                snprintf(cur->label, sizeof(cur->label), "RECT %.0fx%.0f @ (%.0f,%.0f)", p.x2 * 2.0f, p.y2 * 2.0f, p.x0, p.y0);
            } else if (p.type == PRIM2D_TRIANGLE) {
                float cx = (p.x0 + p.x1 + p.x2) / 3.0f;
                float cy = (p.y0 + p.y1 + p.y2) / 3.0f;
                float sc = 0.25f + 0.75f * frac;
                p.x0 = cx + (p.x0 - cx) * sc; p.y0 = cy + (p.y0 - cy) * sc;
                p.x1 = cx + (p.x1 - cx) * sc; p.y1 = cy + (p.y1 - cy) * sc;
                p.x2 = cx + (p.x2 - cx) * sc; p.y2 = cy + (p.y2 - cy) * sc;
                cur->x = cx; cur->y = cy;
                snprintf(cur->label, sizeof(cur->label), "FILL TRI @ (%.0f,%.0f)", cx, cy);
            }
        }
        out->prims2d[out->prim2d_count++] = p;
    }
    while (open_groups_2d > 0 && out->prim2d_count < SCENE_MAX_2D_PRIMS) {
        Prim2D pop_op = {0};
        pop_op.type = OP3D_UNION;
        pop_op.op_type = OP3D_GROUP_POP;
        out->prims2d[out->prim2d_count++] = pop_op;
        open_groups_2d--;
    }

    int open_groups_3d = 0;
    for (int i = 0; i < full->prim3d_count; i++) {
        Prim3D p = full->prims3d[i];
        if (p.draw_seq > active_seq) continue;
        bool is_ctrl = (p.op_type == OP3D_GROUP_PUSH || p.op_type == OP3D_GROUP_POP || p.op_type == OP3D_SHELL);
        if (p.op_type == OP3D_GROUP_PUSH) { p.p0 = 0.0f; open_groups_3d++; } /* Disable index jump while slicing */
        else if (p.op_type == OP3D_GROUP_POP && open_groups_3d > 0) open_groups_3d--;
        if (!is_ctrl && p.draw_seq == active_seq) {
            cur->valid = true;
            cur->is_3d = true;
            cur->actor_id = p.actor_id;
            format_actor_tag(p.actor_id, p.actor_name, cur->actor_tag);
            bool is_sub = (p.op_type == OP3D_CARVE || p.op_type == OP3D_SMOOTH_CARVE || p.op_type == OP3D_PAINT);
            float sc = is_sub ? 1.0f : (0.25f + 0.75f * frac);
            cur->x = p.px; cur->y = p.py; cur->z = p.pz;
            const char *op_tag = "";
            if (p.op_type == OP3D_CARVE)                 op_tag = "CARVE ";
            else if (p.op_type == OP3D_SMOOTH_UNION)     op_tag = "SMOOTH ";
            else if (p.op_type == OP3D_INTERSECT)        op_tag = "INTERSECT ";
            else if (p.op_type == OP3D_SMOOTH_CARVE)     op_tag = "SCARVE ";
            else if (p.op_type == OP3D_SMOOTH_INTERSECT) op_tag = "SINT ";
            else if (p.op_type == OP3D_PAINT)            op_tag = "PAINT ";
            if (p.type == PRIM3D_CAPSULE) {
                float len = p.p0 * (0.08f + 0.92f * frac);
                p.p0 = len;
                cur->x = p.px + p.fx * len;
                cur->y = p.py + p.fy * len;
                cur->z = p.pz + p.fz * len;
                snprintf(cur->label, sizeof(cur->label), "%sCAPSULE len=%.2f r=%.2f", op_tag, len, p.p1);
            } else if (p.type == PRIM3D_SPHERE) {
                p.p0 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sSPHERE r=%.2f", op_tag, p.p0);
            } else if (p.type == PRIM3D_BOX) {
                p.p0 *= sc; p.p1 *= sc; p.p2 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sBOX %.1fx%.1fx%.1f", op_tag, p.p0 * 2.0f, p.p1 * 2.0f, p.p2 * 2.0f);
            } else if (p.type == PRIM3D_CYLINDER) {
                p.p0 *= sc; p.p1 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sCYLINDER r=%.2f h=%.2f", op_tag, p.p0, p.p1 * 2.0f);
            } else if (p.type == PRIM3D_CONE) {
                p.p0 *= sc; p.p1 *= sc; p.p2 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sCONE r0=%.2f r1=%.2f h=%.2f", op_tag, p.p0, p.p2, p.p1);
            } else if (p.type == PRIM3D_TORUS) {
                p.p0 *= sc; p.p1 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sTORUS R=%.2f r=%.2f", op_tag, p.p0, p.p1);
            } else if (p.type == PRIM3D_PIPE) {
                p.p0 *= sc; p.p1 *= sc; p.p2 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sPIPE r=%.2f/%.2f h=%.2f", op_tag, p.p0, p.p1, p.p2 * 2.0f);
            } else if (p.type == PRIM3D_WEDGE) {
                p.p0 *= sc; p.p1 *= sc; p.p2 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sWEDGE %.1fx%.1fx%.1f", op_tag, p.p0 * 2.0f, p.p1 * 2.0f, p.p2 * 2.0f);
            } else if (p.type == PRIM3D_PRISM) {
                p.p0 *= sc; p.p1 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sPRISM %d-gon r=%.2f", op_tag, (int)(p.p2 + 0.5f), p.p0);
            } else if (p.type == PRIM3D_ROUND_CONE) {
                float len = p.p0 * (0.08f + 0.92f * frac);
                p.p0 = len;
                snprintf(cur->label, sizeof(cur->label), "%sRCONE len=%.2f r=%.2f->%.2f", op_tag, len, p.p1, p.p2);
            } else if (p.type == PRIM3D_EXTRUDE) {
                p.p0 *= sc;
                snprintf(cur->label, sizeof(cur->label), "%sEXTRUDE %dpts h=%.2f", op_tag, (int)(p.p2 + 0.5f), p.p0 * 2.0f);
            } else if (p.type == PRIM3D_REVOLVE) {
                snprintf(cur->label, sizeof(cur->label), "%sREVOLVE %dpts", op_tag, (int)(p.p2 + 0.5f));
            } else if (p.type == PRIM3D_PLANE) {
                snprintf(cur->label, sizeof(cur->label), "%sPLANE off=%.2f", op_tag, p.extra);
            } else if (p.type == PRIM3D_LOFT_SEG) {
                snprintf(cur->label, sizeof(cur->label), "%sLOFT %dpts len=%.2f", op_tag, (int)(p.p3 + 0.5f), p.p0);
            } else if (p.type == PRIM3D_CUSTOM_SDF) {
                snprintf(cur->label, sizeof(cur->label), "%sCUSTOM_SDF id=%d", op_tag, (int)(p.custom_id + 0.5f));
            }
        }
        out->prims3d[out->prim3d_count++] = p;
    }
    while (open_groups_3d > 0 && out->prim3d_count < SCENE_MAX_3D_PRIMS) {
        Prim3D pop_op = {0};
        pop_op.type = OP3D_UNION;
        pop_op.op_type = OP3D_GROUP_POP;
        out->prims3d[out->prim3d_count++] = pop_op;
        open_groups_3d--;
    }

    for (int i = 0; i < full->model_count; i++) {
        PrimModel md = full->models[i];
        if (md.draw_seq > active_seq) continue;
        if (md.draw_seq == active_seq) {
            md.scale *= (0.25f + 0.75f * frac);
            cur->valid = true;
            cur->is_3d = true;
            cur->actor_id = md.actor_id;
            format_actor_tag(md.actor_id, md.actor_name, cur->actor_tag);
            cur->x = md.px; cur->y = md.py; cur->z = md.pz;
            const char *base = strrchr(md.path, '/');
            snprintf(cur->label, sizeof(cur->label), "MODEL %.40s", base ? (base + 1) : md.path);
        }
        out->models[out->model_count++] = md;
    }

    for (int i = 0; i < full->sprite_count; i++) {
        PrimSprite sp = full->sprites[i];
        if (sp.draw_seq > active_seq) continue;
        if (sp.draw_seq == active_seq) {
            sp.size *= (0.25f + 0.75f * frac);
            cur->valid = true;
            cur->is_3d = (full->mode == RENDER_MODE_3D);
            cur->actor_id = sp.actor_id;
            format_actor_tag(sp.actor_id, sp.actor_name, cur->actor_tag);
            cur->x = sp.x; cur->y = sp.y; cur->z = sp.z;
            if (sp.inline_art) snprintf(cur->label, sizeof(cur->label), "SPRITE [inline pixel art]");
            else {
                const char *base = strrchr(sp.path, '/');
                snprintf(cur->label, sizeof(cur->label), "SPRITE %.40s", base ? (base + 1) : sp.path);
            }
        }
        out->sprites[out->sprite_count++] = sp;
    }

    for (int i = 0; i < full->text_count; i++) {
        PrimText pt = full->texts[i];
        if (pt.draw_seq > active_seq) continue;
        if (pt.draw_seq == active_seq) {
            cur->valid = true;
            cur->is_3d = (!pt.screen_space && full->mode == RENDER_MODE_3D);
            cur->actor_id = pt.actor_id;
            format_actor_tag(pt.actor_id, pt.actor_name, cur->actor_tag);
            cur->x = pt.x; cur->y = pt.y; cur->z = pt.z;
            snprintf(cur->label, sizeof(cur->label), "TEXT \"%.48s\"", pt.text);
        }
        out->texts[out->text_count++] = pt;
    }
}

static bool debug_project_point(const SceneIR *full, float x, float y, float z,
                                int view_w, int view_h, float *out_sx, float *out_sy) {
    if (full->mode == RENDER_MODE_3D) {
        Camera3D cam = {0};
        cam.position   = (Vector3){full->cam_pos[0], full->cam_pos[1], full->cam_pos[2]};
        cam.target     = (Vector3){full->cam_look[0], full->cam_look[1], full->cam_look[2]};
        cam.up         = (Vector3){0.0f, 1.0f, 0.0f};
        cam.fovy       = full->cam_fov;
        cam.projection = CAMERA_PERSPECTIVE;
        Vector2 sp = GetWorldToScreenEx((Vector3){x, y, z}, cam, view_w, view_h);
        *out_sx = sp.x;
        *out_sy = sp.y;
        return (sp.x >= -60 && sp.x <= view_w + 60 && sp.y >= -60 && sp.y <= view_h + 60);
    } else if (full->mode == RENDER_MODE_RETRO) {
        float rw = (float)(full->retro_w > 0 ? full->retro_w : 320);
        float rh = (float)(full->retro_h > 0 ? full->retro_h : 180);
        float zoom = fmaxf(full->cam2d_zoom, 0.05f);
        float r = full->cam2d_rot * DEG2RAD;
        float cs = cosf(r), sn = sinf(r);
        float cx = full->cam2d_has_pos ? full->cam2d_x : (rw * 0.5f);
        float cy = full->cam2d_has_pos ? full->cam2d_y : (rh * 0.5f);
        float dx = x - cx, dy = y - cy;
        float qx =  dx * cs + dy * sn;
        float qy = -dx * sn + dy * cs;
        *out_sx = ((rw * 0.5f + qx * zoom) / rw) * (float)view_w;
        *out_sy = ((rh * 0.5f + qy * zoom) / rh) * (float)view_h;
        return true;
    } else {
        float zoom = fmaxf(full->cam2d_zoom, 0.05f);
        float r = full->cam2d_rot * DEG2RAD;
        float cs = cosf(r), sn = sinf(r);
        float dx = x - full->cam2d_x, dy = y - full->cam2d_y;
        float qx = dx * cs - dy * sn;
        float qy = dx * sn + dy * cs;
        *out_sx = (float)view_w * 0.5f + qx * zoom;
        *out_sy = (float)view_h * 0.5f - qy * zoom;
        return true;
    }
}

static void draw_debug_overlays(const SceneIR *full, const DebugState *dbg,
                                const DebugCursorInfo *cur, int view_w, int view_h) {
    /* 0A. Solid [...] Automatic Bounding-Sphere Wireframes (3D BVH culling volumes) */
    int bvh_count = 0;
    if (full->mode == RENDER_MODE_3D) {
        float cfx = full->cam_look[0] - full->cam_pos[0];
        float cfz = full->cam_look[2] - full->cam_pos[2];
        float crx = -cfz, cry = 0.0f, crz = cfx;
        float crl = sqrtf(crx * crx + crz * crz);
        if (crl > 1e-5f) { crx /= crl; crz /= crl; }
        else             { crx = 1.0f; crz = 0.0f; }

        for (int i = 0; i < full->prim3d_count; i++) {
            const Prim3D *p = &full->prims3d[i];
            if (p->op_type != OP3D_GROUP_PUSH || p->p0 <= 0.01f) continue;
            bvh_count++;
            float cx = 0, cy = 0, ex = 0, ey = 0;
            if (!debug_project_point(full, p->px, p->py, p->pz, view_w, view_h, &cx, &cy)) continue;
            debug_project_point(full, p->px + crx * p->p0, p->py + cry * p->p0, p->pz + crz * p->p0,
                                view_w, view_h, &ex, &ey);
            float sr = sqrtf((ex - cx) * (ex - cx) + (ey - cy) * (ey - cy));
            if (sr < 6.0f || sr > (float)view_w * 0.9f) continue;
            Color bcol = (Color){250, 204, 21, 135};
            DrawCircleLines((int)cx, (int)cy, sr, bcol);
            DrawCircleLines((int)cx, (int)cy, sr * 0.985f, (Color){250, 204, 21, 60});
            DrawLine((int)cx - 5, (int)cy, (int)cx + 5, (int)cy, bcol);
            DrawLine((int)cx, (int)cy - 5, (int)cx, (int)cy + 5, bcol);
            char btag[32];
            snprintf(btag, sizeof(btag), "BVH r=%.1f", p->p0);
            int btw = MeasureText(btag, 10) + 8;
            int bty = (int)(cy - sr) - 14;
            if (bty < 72) bty = (int)cy - 14;
            DrawRectangle((int)cx - btw / 2, bty, btw, 13, (Color){14, 16, 22, 195});
            DrawText(btag, (int)cx - btw / 2 + 4, bty + 2, 10, (Color){250, 204, 21, 230});
        }
    }

    /* 0B. Live Raycast / Mesh-Raycast / Scene-Hit Query Probes */
    for (int i = 0; i < full->debug_probe_count; i++) {
        const DebugProbeEvent *pr = &full->debug_probes[i];
        float ox = 0, oy = 0, hx = 0, hy = 0;
        bool ok_o = debug_project_point(full, pr->ox, pr->oy, pr->oz, view_w, view_h, &ox, &oy);
        bool ok_h = debug_project_point(full, pr->hx, pr->hy, pr->hz, view_w, view_h, &hx, &hy);
        if (!ok_o && !ok_h) continue;

        if (pr->kind == 1) {
            /* Point probe (scene_hit) */
            Color pcol = pr->hit ? (Color){251, 191, 36, 240} : (Color){148, 163, 184, 180};
            DrawPolyLines((Vector2){ox, oy}, 4, 7.0f, 0.0f, pcol);
            DrawCircle((int)ox, (int)oy, 2.5f, pcol);
            if (pr->hit) {
                float nx = 0, ny = 0;
                if (debug_project_point(full, pr->ox + pr->nx * 0.65f, pr->oy + pr->ny * 0.65f, pr->oz + pr->nz * 0.65f,
                                        view_w, view_h, &nx, &ny)) {
                    DrawLineEx((Vector2){ox, oy}, (Vector2){nx, ny}, 2.0f, (Color){253, 224, 71, 240});
                }
            }
        } else {
            /* Ray probe (0 = SDF raycast, 2 = mesh_raycast) */
            Color rcol = (pr->kind == 2)
                ? (pr->hit ? (Color){244, 114, 182, 240} : (Color){168, 85, 247, 130})
                : (pr->hit ? (Color){56, 189, 248, 240}  : (Color){148, 163, 184, 130});
            DrawLineEx((Vector2){ox, oy}, (Vector2){hx, hy}, 2.2f, rcol);
            DrawCircle((int)ox, (int)oy, 3.5f, rcol);
            if (pr->hit) {
                DrawCircle((int)hx, (int)hy, 4.5f, WHITE);
                DrawCircleLines((int)hx, (int)hy, 8.0f, rcol);
                float nx = 0, ny = 0;
                if (debug_project_point(full, pr->hx + pr->nx * 0.70f, pr->hy + pr->ny * 0.70f, pr->hz + pr->nz * 0.70f,
                                        view_w, view_h, &nx, &ny)) {
                    DrawLineEx((Vector2){hx, hy}, (Vector2){nx, ny}, 2.2f, (Color){253, 224, 71, 245});
                    DrawCircle((int)nx, (int)ny, 2.5f, (Color){253, 224, 71, 245});
                }
                char ptag[40];
                if (pr->kind == 2) snprintf(ptag, sizeof(ptag), "MESH HIT");
                else               snprintf(ptag, sizeof(ptag), "SDF HIT tag=%d", pr->tag);
                int ptw = MeasureText(ptag, 10) + 10;
                DrawRectangle((int)hx + 10, (int)hy - 16, ptw, 15, (Color){12, 14, 20, 220});
                DrawRectangleLines((int)hx + 10, (int)hy - 16, ptw, 15, rcol);
                DrawText(ptag, (int)hx + 15, (int)hy - 14, 10, rcol);
            }
        }
    }

    /* 0. Actor Message-Passing Beams (send / broadcast arrows!) */
    for (int i = 0; i < dbg->trail_count; i++) {
        const DebugMsgTrail *tr = &dbg->trails[i];
        float a_frac = (tr->max_ttl > 0.0) ? (float)(tr->ttl / tr->max_ttl) : 1.0f;
        if (a_frac < 0.0f) a_frac = 0.0f;
        if (a_frac > 1.0f) a_frac = 1.0f;
        unsigned char alpha = (unsigned char)(a_frac * 235.0f);

        float y_lift = (full->mode == RENDER_MODE_3D) ? 0.95f : 0.0f;
        float x0, y0, x1, y1;
        bool ok0 = debug_project_point(full, tr->ev.sx, tr->ev.sy + y_lift, tr->ev.sz, view_w, view_h, &x0, &y0);
        bool ok1 = debug_project_point(full, tr->ev.tx, tr->ev.ty + y_lift, tr->ev.tz, view_w, view_h, &x1, &y1);
        if (!ok0 || !ok1) continue;

        Color beam = tr->ev.is_broadcast ? (Color){56, 189, 248, alpha} : (Color){242, 184, 75, alpha};
        DrawLineEx((Vector2){x0, y0}, (Vector2){x1, y1}, 2.0f, beam);
        DrawCircle((int)x0, (int)y0, 3.5f, beam);
        DrawCircleLines((int)x1, (int)y1, 7.0f, beam);

        /* Arrowhead pointing toward receiver */
        float dx = x1 - x0, dy = y1 - y0;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > 14.0f) {
            float ux = dx / d, uy = dy / d;
            float ax = x1 - ux * 9.0f, ay = y1 - uy * 9.0f;
            DrawLineEx((Vector2){x1, y1}, (Vector2){ax - uy * 5.0f, ay + ux * 5.0f}, 2.0f, beam);
            DrawLineEx((Vector2){x1, y1}, (Vector2){ax + uy * 5.0f, ay - ux * 5.0f}, 2.0f, beam);
        }

        /* Compact message pill at midpoint */
        float mx = (x0 + x1) * 0.5f;
        float my = (y0 + y1) * 0.5f - 10.0f;
        char mtag[48];
        snprintf(mtag, sizeof(mtag), "%s()", tr->ev.msg_name);
        int tw = MeasureText(mtag, 11) + 10;
        DrawRectangle((int)mx - tw / 2, (int)my - 7, tw, 15, (Color){12, 14, 20, (unsigned char)(a_frac * 215.0f)});
        DrawRectangleLines((int)mx - tw / 2, (int)my - 7, tw, 15, beam);
        DrawText(mtag, (int)mx - tw / 2 + 5, (int)my - 5, 11, beam);
    }

    /* 1. Live Turtle Position Marker / Reticle on the Canvas */
    if (cur->valid) {
        float sx = 0.0f, sy = 0.0f;
        bool on_screen = debug_project_point(full, cur->x, cur->y, cur->z, view_w, view_h, &sx, &sy);
        if (on_screen) {
            Color accent = (cur->actor_id > 0) ? (Color){56, 189, 248, 255} : (Color){46, 230, 138, 255};
            DrawCircleLines((int)sx, (int)sy, 11.0f, accent);
            DrawCircle((int)sx, (int)sy, 3.5f, (Color){255, 240, 180, 255});
            DrawLine((int)sx - 16, (int)sy, (int)sx - 6, (int)sy, accent);
            DrawLine((int)sx + 6,  (int)sy, (int)sx + 16, (int)sy, accent);
            DrawLine((int)sx, (int)sy - 16, (int)sx, (int)sy - 6, accent);
            DrawLine((int)sx, (int)sy + 6,  (int)sx, (int)sy + 16, accent);

            char tag[64];
            if (cur->actor_id > 0) snprintf(tag, sizeof(tag), "#%d %s", cur->active_seq, cur->actor_tag);
            else                   snprintf(tag, sizeof(tag), "#%d", cur->active_seq);
            int tw = MeasureText(tag, 12) + 12;
            DrawRectangle((int)sx + 14, (int)sy - 18, tw, 18, (Color){10, 12, 18, 220});
            DrawRectangleLines((int)sx + 14, (int)sy - 18, tw, 18, accent);
            DrawText(tag, (int)sx + 20, (int)sy - 15, 12, accent);
        }
    }

    /* 2. Bottom-Right Simulated Clock, Actor Telemetry & Step Inspector Panel */
    int pw = 480;
    int ph = 172;
    int px = view_w - pw - 14;
    int py = view_h - ph - 14;
    if (px < 12) px = 12;
    if (py < 74) py = 74;

    DrawRectangle(px, py, pw, ph, (Color){12, 13, 18, 232});
    DrawRectangleLines(px, py, pw, ph, (Color){46, 230, 138, 210});

    /* Header row + live state pill */
    DrawText("TURTLE DEBUGGER", px + 14, py + 11, 14, (Color){46, 230, 138, 255});
    Color pill_col = dbg->paused ? (Color){242, 184, 75, 255} : (Color){46, 230, 138, 255};
    char status_txt[48];
    if (dbg->paused) snprintf(status_txt, sizeof(status_txt), "PAUSED");
    else             snprintf(status_txt, sizeof(status_txt), "SLOW %.2fx", dbg->sim_scale);
    DrawRectangle(px + 162, py + 9, 96, 18, (Color){24, 28, 36, 255});
    DrawRectangleLines(px + 162, py + 9, 96, 18, pill_col);
    DrawText(status_txt, px + 170, py + 12, 12, pill_col);

    /* Digital Simulated Clock */
    int mins = (int)(dbg->sim_time / 60.0);
    double secs = fmod(dbg->sim_time, 60.0);
    char clk_line[96];
    snprintf(clk_line, sizeof(clk_line), "SIM %02d:%06.3fs  |  FRAME #%d", mins, secs, dbg->sim_frame);
    DrawText(clk_line, px + 14, py + 33, 15, (Color){240, 244, 250, 255});

    char dt_line[96];
    snprintf(dt_line, sizeof(dt_line), "dt_sim: %.2fms   (wall: %.1fms)   rate: %.1f ops/s",
             dbg->last_dt_sim * 1000.0, dbg->last_dt_real * 1000.0, dbg->draw_rate);
    DrawText(dt_line, px + 14, py + 53, 12, (Color){155, 170, 195, 255});

    /* Actor, Mailbox & Query Telemetry Row */
    char act_line[112];
    if (full->debug_probe_count > 0 || bvh_count > 0) {
        snprintf(act_line, sizeof(act_line), "ACTORS:%d  MSGS:%d  |  PROBES:%d  BVH:%d",
                 full->live_actor_count, full->frame_msg_count, full->debug_probe_count, bvh_count);
    } else {
        snprintf(act_line, sizeof(act_line), "ACTORS: %d alive   |   MSGS: %d/frame (%d total)",
                 full->live_actor_count, full->frame_msg_count, dbg->total_msgs);
    }
    Color act_col = (full->frame_msg_count > 0 || dbg->trail_count > 0)
        ? (Color){242, 184, 75, 255}
        : (Color){138, 180, 248, 255};
    DrawText(act_line, px + 14, py + 72, 12, act_col);

    /* Turtle step counter + actor owner + progress bar */
    int shown = cur->active_seq;
    int total = cur->total_ops;
    char step_line[128];
    if (cur->actor_tag[0]) {
        snprintf(step_line, sizeof(step_line), "STEP %d/%d [%s] %.34s", shown, total, cur->actor_tag, cur->label);
    } else {
        snprintf(step_line, sizeof(step_line), "STEP %d/%d  |  %.42s", shown, total, cur->label);
    }
    DrawText(step_line, px + 14, py + 92, 12, (Color){226, 234, 245, 255});

    int bar_x = px + 14, bar_y = py + 112, bar_w = 348, bar_h = 10;
    DrawRectangle(bar_x, bar_y, bar_w, bar_h, (Color){26, 30, 40, 255});
    float prog = (total > 0) ? (float)fmin(dbg->draw_step_f / (double)total, 1.0) : 1.0f;
    DrawRectangle(bar_x, bar_y, (int)(bar_w * prog), bar_h, (Color){46, 230, 138, 235});
    DrawRectangleLines(bar_x, bar_y, bar_w, bar_h, (Color){70, 88, 110, 200});

    /* Controls legend */
    DrawText("[Tab] Pause  [,/.] Step Op  [N] +1 Frame", px + 14, py + 131, 11, (Color){145, 160, 185, 255});
    DrawText("[-/+] Speed  [Bksp] Replay  [F5] Exit Debug", px + 14, py + 147, 11, (Color){145, 160, 185, 255});

    /* Analog Simulated Clock Dial (Right Side of Panel) */
    float cx = (float)(px + pw - 56);
    float cy = (float)(py + 72);
    float r  = 40.0f;
    DrawCircle((int)cx, (int)cy, r, (Color){18, 20, 28, 255});
    DrawCircleLines((int)cx, (int)cy, r, (Color){95, 115, 140, 220});
    DrawCircleLines((int)cx, (int)cy, r - 2.0f, (Color){46, 230, 138, 110});

    for (int t = 0; t < 12; t++) {
        float a = ((float)t / 12.0f) * 6.2831853f - 1.5707963f;
        float r0 = (t % 3 == 0) ? (r - 9.0f) : (r - 5.0f);
        DrawLineEx((Vector2){cx + cosf(a) * r0, cy + sinf(a) * r0},
                   (Vector2){cx + cosf(a) * (r - 2.0f), cy + sinf(a) * (r - 2.0f)},
                   (t % 3 == 0) ? 2.0f : 1.0f, (Color){140, 155, 180, 220});
    }

    /* Emerald 60-second hand + Amber 1-second sweep sub-hand */
    float sec_a = (float)(fmod(dbg->sim_time, 60.0) / 60.0) * 6.2831853f - 1.5707963f;
    float sub_a = (float)(fmod(dbg->sim_time, 1.0)) * 6.2831853f - 1.5707963f;
    DrawLineEx((Vector2){cx, cy}, (Vector2){cx + cosf(sec_a) * (r - 12.0f), cy + sinf(sec_a) * (r - 12.0f)},
               2.4f, (Color){46, 230, 138, 255});
    DrawLineEx((Vector2){cx, cy}, (Vector2){cx + cosf(sub_a) * (r - 7.0f), cy + sinf(sub_a) * (r - 7.0f)},
               1.5f, (Color){242, 184, 75, 255});
    DrawCircle((int)cx, (int)cy, 3.5f, WHITE);
    DrawText("SIM CLK", (int)cx - 24, (int)cy + 46, 11, (Color){155, 175, 200, 255});
}

#ifndef __EMSCRIPTEN__
static bool test_space_down(const char *name) {
    return name && strcmp(name, "space") == 0;
}

static bool test_left_down(const char *name) {
    return name && strcmp(name, "left") == 0;
}

static int g_test_synth_calls = 0;
static int g_test_synth_wave = -1;
static float g_test_synth_freq = 0.0f;
static void test_synth_spy(int w, float f, float sl, float du, float vo, float dt) {
    (void)sl; (void)du; (void)vo; (void)dt;
    g_test_synth_calls++;
    g_test_synth_wave = w;
    g_test_synth_freq = f;
}

/* Headless verification mode: --verify [optional script path] */
static int run_verify_mode(int argc, char **argv) {
    LogoHostInput dummy = {0};
    dummy.view_w = 1280;
    dummy.view_h = 720;

    int failures = 0;
    int count = (argc > 2) ? (argc - 2) : NUM_EXAMPLES;

    for (int i = 0; i < count; i++) {
        const char *path = (argc > 2) ? argv[i + 2] : BUILTIN_EXAMPLES[i];
        ScriptSession sess = {0};
        bool ok = session_load(&sess, path, dummy);
        if (ok) {
            /* If verifying 01_retro_arcade.logo, simulate holding Space for 90 frames
               and verify laser fire actually destroys enemies! */
            if (strstr(path, "01_retro_arcade.logo") != NULL) {
                LogoHostInput sim = dummy;
                sim.is_key_down = test_space_down;
                double t = 0.0;
                for (int f = 0; f < 90 && !sess.vm->has_error; f++) {
                    t += 0.016;
                    logo_vm_run_frame(sess.vm, t, 0.016, sim);
                }
                double kills = 0.0;
                for (int g = 0; g < sess.vm->global_count; g++) {
                    if (strcmp(sess.vm->globals[g].name, "kills") == 0) {
                        kills = sess.vm->globals[g].val.num;
                    }
                }
                printf("       -> Simulated Spacebar combat check: kills=%.0f\n", kills);
                if (kills < 1.0) {
                    snprintf(sess.load_err, sizeof(sess.load_err), "Expected >= 1 enemy kill during combat simulation");
                    ok = false;
                }
            } else if (strstr(path, "06_actor_swarm.logo") != NULL) {
                double t = 0.0;
                for (int f = 0; f < 140 && !sess.vm->has_error; f++) {
                    t += 0.016;
                    logo_vm_run_frame(sess.vm, t, 0.016, dummy);
                }
                double kills = 0.0;
                for (int g = 0; g < sess.vm->global_count; g++) {
                    if (strcmp(sess.vm->globals[g].name, "kills") == 0) kills = sess.vm->globals[g].val.num;
                }
                printf("       -> Actor Model swarm check: kills=%.0f\n", kills);
                if (kills < 1.0) {
                    snprintf(sess.load_err, sizeof(sess.load_err), "Expected >= 1 drone kill via Actor message passing");
                    ok = false;
                }
            } else if (strstr(path, "07_hades_courtyard.logo") != NULL) {
                LogoHostInput sim = dummy;
                sim.is_key_down = test_space_down;
                double t = 0.0;
                for (int f = 0; f < 60 && !sess.vm->has_error; f++) {
                    t += 0.016;
                    logo_vm_run_frame(sess.vm, t, 0.016, sim);
                }
                double hits = 0.0;
                for (int g = 0; g < sess.vm->global_count; g++) {
                    if (strcmp(sess.vm->globals[g].name, "total_hits") == 0) hits = sess.vm->globals[g].val.num;
                }
                printf("       -> Hades courtyard combat check: total_hits=%.0f (prims3D=%d)\n",
                       hits, sess.vm->scene.prim3d_count);
                if (hits < 1.0) {
                    snprintf(sess.load_err, sizeof(sess.load_err), "Expected >= 1 hit on Skelly in Hades courtyard");
                    ok = false;
                }
            } else if (strstr(path, "08_csg_dungeon.logo") != NULL) {
                double t = 0.0;
                for (int f = 0; f < 30 && !sess.vm->has_error; f++) {
                    t += 0.016;
                    logo_vm_run_frame(sess.vm, t, 0.016, dummy);
                }
                double orb_y = 0.0, beam_t = -1.0;
                for (int g = 0; g < sess.vm->global_count; g++) {
                    if (strcmp(sess.vm->globals[g].name, "py") == 0) orb_y = sess.vm->globals[g].val.num;
                    if (strcmp(sess.vm->globals[g].name, "beam_t") == 0) beam_t = sess.vm->globals[g].val.num;
                }
                printf("       -> CSG dungeon physics check: orb_y=%.3f beam_t=%.3f (prims3D=%d, polyPts=%d)\n",
                       orb_y, beam_t, sess.vm->scene.prim3d_count, sess.vm->scene.poly_pt_count);
                if (fabs(orb_y - 0.36) > 0.05 || beam_t <= 0.1 || beam_t > 5.0) {
                    snprintf(sess.load_err, sizeof(sess.load_err),
                             "CSG dungeon physics mismatch: orb_y=%.3f (exp ~0.36), beam_t=%.3f", orb_y, beam_t);
                    ok = false;
                }
            } else if (strstr(path, "09_advanced_operators.logo") != NULL) {
                logo_vm_run_frame(sess.vm, 1.5, 0.016, dummy);
                double tm = -1.0, ts = -1.0;
                for (int g = 0; g < sess.vm->global_count; g++) {
                    if (strcmp(sess.vm->globals[g].name, "probe_t_mesh") == 0) tm = sess.vm->globals[g].val.num;
                    if (strcmp(sess.vm->globals[g].name, "probe_t_sdf") == 0)  ts = sess.vm->globals[g].val.num;
                }
                printf("       -> Advanced operators check: mesh_raycast=%.3f sdf_raycast=%.3f probes=%d baked=%d\n",
                       tm, ts, sess.vm->scene.debug_probe_count, sess.vm->baked_meshes.count);
                if (tm <= 0.5 || tm > 4.0 || ts <= 0.5 || ts > 4.0 || sess.vm->scene.debug_probe_count < 2) {
                    snprintf(sess.load_err, sizeof(sess.load_err),
                             "Advanced operators mismatch: mesh_t=%.3f sdf_t=%.3f probes=%d",
                             tm, ts, sess.vm->scene.debug_probe_count);
                    ok = false;
                }
            } else {
                logo_vm_run_frame(sess.vm, 1.0, 0.016, dummy);
            }
            if (sess.vm->has_error) ok = false;
        }
        if (ok) {
            const SceneIR *s = &sess.vm->scene;
            printf("[PASS] %-34s | mode=%-5s | 2D=%3d | 3D=%3d | bloom=%d crt=%d retro=%d pal=%d\n",
                   path, mode_name(s->mode), s->prim2d_count, s->prim3d_count,
                   s->bloom_enabled, s->crt_enabled, s->retro_fx_enabled, (int)s->palette);
        } else {
            const char *err = sess.load_err[0] ? sess.load_err : (sess.vm ? sess.vm->error : "Load failed");
            printf("[FAIL] %-34s | %s\n", path, err);
            failures++;
        }
        session_free(&sess);
    }

    /* Phase 1 + Phase 2 Unit Verification Suite (CSG, Primitives, Queries, Surface Nets) */
    if (argc == 2) {
        const char *csg_test =
            "mode 3d\n"
            "; Floor at y in [-1, 0]\n"
            "at 0 0 0 [ box(20, 1, 20, anchor: top) ]\n"
            "; Scoped solid with carve reaching y=-0.5 -> must NOT cut floor!\n"
            "solid [\n"
            "  at 0 0 0 [ box(4, 2, 2, anchor: bottom) ]\n"
            "  carve [ at 0 0 0 [ box(2, 2, 3) ] ]\n"
            "]\n"
            "; Hard intersect at x=6: box(2) & sphere(1.2)\n"
            "at 6 1 0 [\n"
            "  solid [ box(2, 2, 2) intersect [ sphere(1.2) ] ]\n"
            "]\n"
            "; Pure shell + plane slice at x=-6: open-top hollow box (y in [0, 1.75])\n"
            "at -6 0 0 [\n"
            "  solid [\n"
            "    shell 0.2 [ box(2, 2, 2, anchor: bottom) ]\n"
            "    intersect [ plane([0, 1, 0], offset: 1.75) ]\n"
            "  ]\n"
            "]\n"
            "; Visual-only (tag 0) + tagged target (tag 2) + paint volume\n"
            "tag 0 [ at 0 0.5 2 [ sphere(0.4) ] ]\n"
            "tag 2 [\n"
            "  at 0 0.5 -3 [\n"
            "    solid [\n"
            "      material surface(#2244ff, rough: 0.4)\n"
            "      sphere(0.6)\n"
            "      paint(blend: 0.05) [\n"
            "        material surface(#ff2200, rough: 0.3)\n"
            "        box(2, 2, 2)\n"
            "      ]\n"
            "    ]\n"
            "  ]\n"
            "]\n"
            "; Orient & align_up test: place box tilted along normal (0, 1, 1)\n"
            "at 10 0 0 [ align_up(0, 1, 1)  box(1, 0.2, 1) ]\n"
            "; Unified mesh asset operator + export\n"
            "mesh(\"test_prop\", res: 24) [\n"
            "  solid [\n"
            "    material surface(#ffaa22, rough: 0.3, metallic: 0.5)\n"
            "    box(1.6, 1.6, 1.6, round: 0.1)\n"
            "    carve [ sphere(1.0) ]\n"
            "    paint [ material surface(#22ddff)  box(2, 0.4, 2) ]\n"
            "  ]\n"
            "]\n"
            "export_mesh(\"test_prop\", \"build/verify_baked.obj\")\n"
            "; Pipe at (0,0,6): outer=1.0, inner=0.5, h=2.0 anchor bottom\n"
            "at 0 0 6 [ pipe(1.0, 0.5, 2.0, anchor: bottom) ]\n"
            "; Wedge at (6,0,6): w=2, h=2, d=2 anchor bottom\n"
            "at 6 0 6 [ wedge(2, 2, 2, anchor: bottom) ]\n"
            "; Hex prism at (-6,0,6): sides=6, r=1, h=2 anchor bottom\n"
            "at -6 0 6 [ prism(6, 1.0, 2.0, anchor: bottom) ]\n"
            "; Extruded square at (0,0,-6) & revolved cylinder at (6,0,-6)\n"
            "at 0 0 -6 [\n"
            "  extrude(2.0, anchor: bottom) [ pt(-1,-1) pt(1,-1) pt(1,1) pt(-1,1) ]\n"
            "]\n"
            "at 6 0 -6 [\n"
            "  revolve(anchor: bottom) [ pt(0,0) pt(1,0) pt(1,2) pt(0,2) ]\n"
            "]\n"
            "let d_floor   = scene_dist(0, -0.25, 0)\n"
            "let d_hole    = scene_dist(0, 0.5, 0)\n"
            "let d_wall    = scene_dist(1.5, 0.5, 0)\n"
            "let d_int_in  = scene_dist(6, 1, 0)\n"
            "let d_int_out = scene_dist(6.95, 1.95, 0.95)\n"
            "let d_sh_in   = scene_dist(-6, 1.0, 0)\n"
            "let d_sh_wall = scene_dist(-5.1, 1.0, 0)\n"
            "let d_sh_top  = scene_dist(-6, 1.95, 0)\n"
            "let d_pipe_in = scene_dist(0, 1.0, 6)\n"
            "let d_pipe_w  = scene_dist(0.75, 1.0, 6)\n"
            "let d_wdg_lo  = scene_dist(6, 1.6, 5.2)\n"
            "let d_wdg_hi  = scene_dist(6, 1.5, 6.8)\n"
            "let d_prism   = scene_dist(-6, 1.0, 6)\n"
            "let d_ext     = scene_dist(0, 1.0, -6)\n"
            "let d_rev     = scene_dist(6.5, 1.0, -6)\n"
            "let d_vis_ign = scene_dist(0, 0.5, 2)\n"
            "let d_vis_all = scene_dist(0, 0.5, 2, mask: 0)\n"
            "let ray_t     = raycast([0, 0.5, 3], [0, 0, -1], max_dist: 10, mask: 1)\n"
            "let rhit2     = raycast_hit([0, 0.5, 3], [0, 0, -1], max_dist: 10, mask: 2)\n"
            "let n_tilt    = scene_normal(10, 0.2, 0.2)\n"
            "let n_floor   = scene_normal(0, 0.05, 3)\n";

        ScriptSession ts = {0};
        bool unit_ok = session_load_source(&ts, "phase1_phase2_unit.logo", csg_test, dummy);
        if (unit_ok) {
            double gv[18] = {0};
            const char *gn[18] = {
                "d_floor", "d_hole", "d_wall", "d_int_in", "d_int_out",
                "d_sh_in", "d_sh_wall", "d_sh_top", "d_pipe_in", "d_pipe_w",
                "d_wdg_lo", "d_wdg_hi", "d_prism", "d_ext", "d_rev",
                "ray_t", "d_vis_ign", "d_vis_all"
            };
            float ny_floor = 0.0f, rhit2_t = -1.0f, rhit2_tag = 0.0f, nt_y = 0.0f, nt_z = 0.0f;
            for (int g = 0; g < ts.vm->global_count; g++) {
                for (int k = 0; k < 18; k++) {
                    if (strcmp(ts.vm->globals[g].name, gn[k]) == 0) gv[k] = ts.vm->globals[g].val.num;
                }
                if (strcmp(ts.vm->globals[g].name, "n_floor") == 0) ny_floor = ts.vm->globals[g].val.vec[1];
                if (strcmp(ts.vm->globals[g].name, "rhit2") == 0) {
                    rhit2_t = ts.vm->globals[g].val.vec[3];
                    rhit2_tag = ts.vm->globals[g].val.vec[7];
                }
                if (strcmp(ts.vm->globals[g].name, "n_tilt") == 0) {
                    nt_y = ts.vm->globals[g].val.vec[1];
                    nt_z = ts.vm->globals[g].val.vec[2];
                }
            }
            bool baked_ok = (ts.vm->baked_meshes.count == 1 &&
                             ts.vm->baked_meshes.items[0].vert_count > 100 &&
                             ts.vm->baked_meshes.items[0].colors != NULL &&
                             FileExists("build/verify_baked.obj"));
            /* Verify paint changed surface color on tag-2 sphere without altering geometry */
            SdfQueryResult pq = sdf_scene_query(&ts.vm->scene, 0.0f, 0.5f, -2.4f, 2);
            bool paint_ok = (fabsf(pq.dist) < 0.02f && pq.r > 0.85f && pq.b < 0.15f && pq.tag == 2);

            bool checks =
                (gv[0] < -0.1)  && /* floor intact below scoped carve! */
                (gv[1] >  0.4)  && /* doorway carved open */
                (gv[2] < -0.2)  && /* archway side wall solid */
                (gv[3] < -0.5)  && /* intersect center inside */
                (gv[4] >  0.1)  && /* box corner trimmed by sphere intersect */
                (gv[5] >  0.5)  && /* shell interior hollow */
                (gv[6] < -0.02) && /* shell side wall solid */
                (gv[7] >  0.15) && /* plane sliced open shell top */
                (gv[8] >  0.4)  && /* pipe bore hollow */
                (gv[9] < -0.1)  && /* pipe wall solid */
                (gv[10] > 0.1)  && /* above wedge slope */
                (gv[11] < -0.05)&& /* inside wedge high end */
                (gv[12] < -0.5) && /* prism inside */
                (gv[13] < -0.5) && /* extrude inside */
                (gv[14] < -0.2) && /* revolve inside */
                (gv[15] > 7.5 && gv[15] < 8.5) && /* mask=1 ray skips tag 0 & tag 2, hits extruded box at t~8! */
                (gv[16] > 0.3)  && /* tag 0 visual-only sphere skipped by default mask=-1 */
                (gv[17] < -0.3) && /* tag 0 sphere visible when mask=0 */
                (rhit2_t > 5.2 && rhit2_t < 5.6 && rhit2_tag == 2.0f) && /* mask=2 hits tag 2 sphere at z=-2.4 (t=5.4) */
                (nt_y > 0.65f && nt_z > 0.65f) && /* align_up tilted box normal ~(0, 0.707, 0.707) */
                (ny_floor > 0.95f) && baked_ok && paint_ok;

            if (!checks) {
                printf("[FAIL] Orthogonal operator unit checks failed: floor=%.2f hole=%.2f sh_top=%.2f ray=%.2f vis=(%.2f,%.2f) rhit2=(%.2f,tag=%.0f) tilt=(%.2f,%.2f) baked=%d paint=%d\n",
                       gv[0], gv[1], gv[7], gv[15], gv[16], gv[17], rhit2_t, rhit2_tag, nt_y, nt_z, baked_ok, paint_ok);
                failures++;
            } else {
                printf("[PASS] Orthogonal Operators & Queries   | solid, plane, tag/mask, paint, align_up, mesh(\"test_prop\" v=%d), raycast(t=%.2f)\n",
                       ts.vm->baked_meshes.items[0].vert_count, gv[15]);
            }
        } else {
            printf("[FAIL] Phase 1+2 SDF unit script: %s\n", ts.load_err);
            failures++;
        }
        session_free(&ts);

        /* Surface Nets Mesher Winding & Export Verification */
        const char *mesh_test =
            "mode 3d\n"
            "solid [\n"
            "  sphere(1.2)\n"
            "  carve [ cylinder(radius: 0.45, height: 3.0) ]\n"
            "]\n";
        ScriptSession ms = {0};
        if (session_load_source(&ms, "mesh_unit.logo", mesh_test, dummy)) {
            float bmin[3], bmax[3];
            sdf_scene_bounds(&ms.vm->scene, bmin, bmax, 0.35f);
            SdfMesh mesh = sdf_mesh_extract(&ms.vm->scene, bmin, bmax, 28);
            int outward_ok = 0;
            for (int t = 0; t < mesh.tri_count; t++) {
                int i0 = mesh.indices[t * 3 + 0];
                int i1 = mesh.indices[t * 3 + 1];
                int i2 = mesh.indices[t * 3 + 2];
                const float *p0 = &mesh.positions[i0 * 3];
                const float *p1 = &mesh.positions[i1 * 3];
                const float *p2 = &mesh.positions[i2 * 3];
                float ux = p1[0] - p0[0], uy = p1[1] - p0[1], uz = p1[2] - p0[2];
                float vx = p2[0] - p0[0], vy = p2[1] - p0[1], vz = p2[2] - p0[2];
                float fnx = uy * vz - uz * vy;
                float fny = uz * vx - ux * vz;
                float fnz = ux * vy - uy * vx;
                float cx = (p0[0] + p1[0] + p2[0]) / 3.0f;
                float cy = (p0[1] + p1[1] + p2[1]) / 3.0f;
                float cz = (p0[2] + p1[2] + p2[2]) / 3.0f;
                float snx, sny, snz;
                sdf_scene_normal(&ms.vm->scene, cx, cy, cz, &snx, &sny, &snz);
                if (fnx * snx + fny * sny + fnz * snz > 0.0f) outward_ok++;
            }
            float ratio = (mesh.tri_count > 0) ? ((float)outward_ok / (float)mesh.tri_count) : 0.0f;
            int ev = 0, et = 0;
            bool obj_ok = sdf_export_mesh(&ms.vm->scene, "build/verify_mesh.obj", 28, NULL, NULL, &ev, &et);
            bool stl_ok = sdf_export_mesh(&ms.vm->scene, "build/verify_mesh.stl", 28, NULL, NULL, NULL, NULL);
            bool glb_ok = sdf_export_mesh(&ms.vm->scene, "build/verify_mesh.glb", 28, NULL, NULL, NULL, NULL);
            bool glb_hdr_ok = false;
            if (glb_ok) {
                FILE *gf = fopen("build/verify_mesh.glb", "rb");
                if (gf) {
                    uint32_t gh[3] = {0};
                    if (fread(gh, sizeof(uint32_t), 3, gf) == 3 && gh[0] == 0x46546C67u && gh[1] == 2u && gh[2] > 64u) {
                        glb_hdr_ok = true;
                    }
                    fclose(gf);
                }
            }
            if (mesh.vert_count > 100 && mesh.tri_count > 200 && ratio > 0.98f && obj_ok && stl_ok && glb_hdr_ok) {
                printf("[PASS] Phase 2 Surface Nets Mesher      | verts=%d tris=%d outward=%.1f%% (.obj/.stl/.glb exported)\n",
                       mesh.vert_count, mesh.tri_count, ratio * 100.0f);
            } else {
                printf("[FAIL] Phase 2 Surface Nets Mesher      | verts=%d tris=%d outward=%.1f%% obj=%d stl=%d glb=%d\n",
                       mesh.vert_count, mesh.tri_count, ratio * 100.0f, obj_ok, stl_ok, glb_hdr_ok);
                failures++;
            }
            sdf_mesh_free(&mesh);
        } else {
            printf("[FAIL] Phase 2 mesh unit script: %s\n", ms.load_err);
            failures++;
        }
        session_free(&ms);

        /* 7 New Orthogonal Operators Unit Suite: domain, loft, mesh_raycast, 2D CSG */
        const char *adv_test =
            "mode 3d\n"
            "; 1. Finite repeat domain (3 spheres along X at -3, 0, +3 in 1 prim slot)\n"
            "at 0 0 0 [ domain(repeat: [3, 0, 0], count: [3, 0, 0]) [ sphere(0.5) ] ]\n"
            "; 2. Radial repeat domain (6 spheres around Y at radius 2.0 centered at z=8)\n"
            "at 0 0 8 [ domain(radial: 6, radius: 2.0) [ sphere(0.4) ] ]\n"
            "; 3. Non-uniform scale domain at x=10 (stretched sphere [2, 1, 0.5])\n"
            "at 10 0 0 [ domain(scale: [2, 1, 0.5]) [ sphere(1.0) ] ]\n"
            "; 4. Mirror domain at z=-8 (box at local x=+2 mirrored to x=-2)\n"
            "at 0 0 -8 [ domain(mirror: \"x\") [ box(1.0, 1.0, 1.0) ] ]\n"
            "; 5. Loft square -> small hexagon along +Z from (0,5,0) to (0,5,2)\n"
            "at 0 5 0 [\n"
            "  loft [\n"
            "    section [ pt(-1,-1) pt(1,-1) pt(1,1) pt(-1,1) ]\n"
            "    fd 2.0\n"
            "    section [ pt(0.5,0) pt(0.25,0.433) pt(-0.25,0.433) pt(-0.5,0) pt(-0.25,-0.433) pt(0.25,-0.433) ]\n"
            "  ]\n"
            "]\n"
            "; 6. Baked mesh + external .obj + exported .glb raycast tests\n"
            "mesh(\"unit_cube\", res: 20) [ box(2, 2, 2) ]\n"
            "at 0 0 0 [ model(\"unit_cube\", scale: 1.0) ]\n"
            "let d_rep0   = scene_dist(0, 0, 0)\n"
            "let d_rep1   = scene_dist(3, 0, 0)\n"
            "let d_rep_gap= scene_dist(1.5, 0, 0)\n"
            "let d_rep_end= scene_dist(-6.0, 0, 0)\n"
            "let d_rad0   = scene_dist(2.0, 0, 8.0)\n"
            "let d_rad60  = scene_dist(1.0, 0, 8.0 + 1.732)\n"
            "let d_sc_in  = scene_dist(11.7, 0, 0)\n"
            "let d_sc_out = scene_dist(10.0, 0, 0.8)\n"
            "let d_loft_a = scene_dist(0.75, 5.0, 0.2)\n"
            "let d_loft_b = scene_dist(0.75, 5.0, 1.9)\n"
            "let d_loft_c = scene_dist(0.0, 5.0, 1.0)\n"
            "let mh_baked = mesh_raycast([0, 0, 5], [0, 0, -1], max_dist: 10)\n"
            "let mh_obj   = mesh_raycast(\"examples/models/gothic_pillar.obj\", [0, 1.0, 4], [0, 0, -1], max_dist: 10)\n"
            "let mh_glb   = mesh_raycast(\"build/verify_mesh.glb\", [0, 0, 5], [0, 0, -1], max_dist: 10)\n";

        ScriptSession as = {0};
        if (session_load_source(&as, "advanced_ops_unit.logo", adv_test, dummy)) {
            double av[11] = {0};
            const char *an[11] = {
                "d_rep0", "d_rep1", "d_rep_gap", "d_rep_end", "d_rad0", "d_rad60",
                "d_sc_in", "d_sc_out", "d_loft_a", "d_loft_b", "d_loft_c"
            };
            float t_baked = -1, t_obj = -1, t_glb = -1;
            for (int g = 0; g < as.vm->global_count; g++) {
                for (int k = 0; k < 11; k++) {
                    if (strcmp(as.vm->globals[g].name, an[k]) == 0) av[k] = as.vm->globals[g].val.num;
                }
                if (strcmp(as.vm->globals[g].name, "mh_baked") == 0) t_baked = as.vm->globals[g].val.vec[3];
                if (strcmp(as.vm->globals[g].name, "mh_obj") == 0)   t_obj   = as.vm->globals[g].val.vec[3];
                if (strcmp(as.vm->globals[g].name, "mh_glb") == 0)   t_glb   = as.vm->globals[g].val.vec[3];
            }
            bool ok_adv =
                (av[0] < -0.4 && av[1] < -0.4 && av[2] > 0.8 && av[3] > 2.0) &&
                (av[4] < -0.3 && av[5] < -0.3) &&
                (av[6] < -0.05 && av[7] > 0.1) &&
                (av[8] < -0.05 && av[9] > 0.1 && av[10] < -0.3) &&
                (t_baked > 3.7f && t_baked < 4.3f) &&
                (t_obj > 0.5f && t_obj < 6.0f) &&
                (t_glb > 3.4f && t_glb < 4.4f);
            if (ok_adv) {
                printf("[PASS] Domain, Loft & Mesh Raycast      | repeat/radial/scale/loft exact; mesh_raycast(baked=%.2f, obj=%.2f, glb=%.2f)\n",
                       t_baked, t_obj, t_glb);
            } else {
                printf("[FAIL] Domain, Loft & Mesh Raycast      | rep=(%.2f,%.2f,%.2f,%.2f) rad=(%.2f,%.2f) sc=(%.2f,%.2f) loft=(%.2f,%.2f,%.2f) mhit=(%.2f,%.2f,%.2f)\n",
                       av[0], av[1], av[2], av[3], av[4], av[5], av[6], av[7], av[8], av[9], av[10], t_baked, t_obj, t_glb);
                failures++;
            }
        } else {
            printf("[FAIL] Advanced ops unit script: %s\n", as.load_err);
            failures++;
        }
        session_free(&as);

        /* 2D CSG Operators Unit Check */
        const char *csg2d_test =
            "mode 2d\n"
            "solid [\n"
            "  color #38bdf8  circle(70)\n"
            "  smooth 18 [ at 60 0 [ circle(45) ] ]\n"
            "  carve [ circle(28) ]\n"
            "  paint(blend: 6) [ color #f472b6  rect(180, 26) ]\n"
            "]\n";
        ScriptSession c2 = {0};
        if (session_load_source(&c2, "csg2d_unit.logo", csg2d_test, dummy)) {
            int n_push = 0, n_pop = 0, n_carve = 0, n_smooth = 0, n_paint = 0;
            for (int i = 0; i < c2.vm->scene.prim2d_count; i++) {
                int op = c2.vm->scene.prims2d[i].op_type;
                if (op == OP3D_GROUP_PUSH) n_push++;
                else if (op == OP3D_GROUP_POP) n_pop++;
                else if (op == OP3D_CARVE) n_carve++;
                else if (op == OP3D_SMOOTH_UNION) n_smooth++;
                else if (op == OP3D_PAINT) n_paint++;
            }
            if (n_push == 1 && n_pop == 1 && n_carve == 1 && n_smooth == 1 && n_paint == 1) {
                printf("[PASS] 2D CSG Operators                 | solid/smooth/carve/paint emitted (%d 2D ops)\n",
                       c2.vm->scene.prim2d_count);
            } else {
                printf("[FAIL] 2D CSG Operators                 | push=%d pop=%d carve=%d smooth=%d paint=%d\n",
                       n_push, n_pop, n_carve, n_smooth, n_paint);
                failures++;
            }
        } else {
            printf("[FAIL] 2D CSG unit script: %s\n", c2.load_err);
            failures++;
        }
        session_free(&c2);

        /* Audit Completeness & New Operators Suite:
         * - String/symbol == & !=, string '+', escapes, long single-line strings
         * - User function calls (`return expr`), vector arithmetic, vdot/vcross/vnorm/vlen/smoothstep/noise/fbm
         * - CPU/GPU `to user_sdf(...)` parity on `custom_sdf`
         * - 3D `mirror` exact handedness reflection on asymmetric extrude & baked mesh
         * - 2D `camera`, `rect(round:)`, 2D `domain`, 2D `scene_dist`/`raycast_hit`, mouse unprojection, `text`, `synth`, `buffer`
         */
        {
            g_test_synth_calls = 0;
            g_test_synth_wave = -1;
            g_test_synth_freq = 0.0f;
            LogoHostInput tin = dummy;
            tin.view_w = 1000;
            tin.view_h = 500;
            tin.mouse_x = 750.0f;
            tin.mouse_y = 125.0f;
            tin.play_synth = test_synth_spy;

            const char *lang_and_3d_test =
                "mode 3d\n"
                "camera(pos: [0, 0, 10], look: [0, 0, 0], fov: 60)\n"
                "to sq_add(a, b)\n"
                "  return a * a + b\n"
                "end\n"
                "to user_sdf(x, y, z, p0, p1, p2, p3, id)\n"
                "  if id == 7 [\n"
                "    return vlen([x, y, z]) - p0\n"
                "  ]\n"
                "  return 100\n"
                "end\n"
                "; 1. String/symbol equality, concat, escapes, long strings\n"
                "let eq_diff = (\"attack\" == \"idle\")\n"
                "let eq_same = (\"attack\" == \"attack\")\n"
                "let ne_sym  = (idle != attack)\n"
                "let cat_ok  = ((\"HP: \" + 100) == \"HP: 100\")\n"
                "let esc_len = len(\"a\\nb\\t\\\"\")\n"
                "let long_s  = \"0123456789012345678901234567890123456789012345678901234567890123456789_tail\"\n"
                "let long_ok = (len(long_s) == 75 and long_s == (\"0123456789012345678901234567890123456789012345678901234567890123456789\" + \"_tail\"))\n"
                "; 2. User fn expression + vector/math/noise built-ins\n"
                "let fn_res  = sq_add(3, 4)\n"
                "let vec_op  = ([1, 2, 3] + [4, 5, 6] * 2 == [9, 12, 15])\n"
                "let dot_res = vdot([1, 2, 3], [4, 5, 6])\n"
                "let crs_ok  = (vcross([1, 0, 0], [0, 1, 0]) == [0, 0, 1])\n"
                "let vln_res = vlen([3, 4, 0])\n"
                "let sm_res  = smoothstep(0, 10, 5)\n"
                "let mod_res = mod(-3, 10)\n"
                "let fmt_ok  = (fmt(3.14159, 2) == \"3.14\")\n"
                "let n_val   = noise(1.3, 2.7, -0.5)\n"
                "let f_val   = fbm([1.3, 2.7, -0.5], octaves: 4)\n"
                "; 3. Custom SDF CPU callback parity\n"
                "at 0 10 0 [ custom_sdf(7, 1.5) ]\n"
                "let cs_d_in  = scene_dist(0, 10, 0.5)\n"
                "let cs_d_out = scene_dist(0, 10, 2.5)\n"
                "; 4. 3D mirror true handedness reflection on asymmetric L-extrude & baked mesh\n"
                "; Asymmetric profile at x=+3: extends to local x in [0..2] (world x in [3..5]), NOT [-2..0]!\n"
                "; True mirror across X=0 must reflect world x=[3..5] to world x=[-5..-3] (NOT [-3..-1] from 180-deg rotation!)\n"
                "mirror(\"x\") [\n"
                "  at 3 0 0 [\n"
                "    extrude(1.0) [ pt(0, -0.5) pt(2.0, -0.5) pt(2.0, 0.5) pt(0, 0.5) ]\n"
                "  ]\n"
                "]\n"
                "mesh(\"asym_l\", res: 24) [\n"
                "  at 1.0 0 0 [ box(2.0, 1.0, 1.0) ]\n"
                "]\n"
                "mirror(\"x\") [\n"
                "  at 3 4 0 [ model(\"asym_l\", scale: 1.0) ]\n"
                "]\n"
                "let mir_orig_in  = scene_dist(4.2, 0, 0)\n"
                "let mir_refl_in  = scene_dist(-4.2, 0, 0)\n"
                "let mir_rot_bug  = scene_dist(-1.8, 0, 0)\n"
                "let mir_mesh_hit = mesh_raycast([-4.2, 4.0, 4.0], [0, 0, -1], max_dist: 10)\n"
                "let mir_mesh_bug = mesh_raycast([-1.8, 4.0, 4.0], [0, 0, -1], max_dist: 10)\n"
                "let mray = mouse_ray()\n"
                "let cpos = cam_pos()\n"
                "synth(saw, 660, slide: -220, dur: 0.12, vol: 0.4)\n";

            ScriptSession ls = {0};
            if (session_load_source(&ls, "audit_3d_unit.logo", lang_and_3d_test, tin)) {
                double eq_diff = 1, eq_same = 0, ne_sym = 0, cat_ok = 0, esc_len = 0, long_ok = 0;
                double fn_res = 0, vec_op = 0, dot_res = 0, crs_ok = 0, vln_res = 0, sm_res = 0, mod_res = 0, fmt_ok = 0;
                double n_val = -1, f_val = -1, cs_d_in = 1, cs_d_out = -1;
                double mir_orig_in = 1, mir_refl_in = 1, mir_rot_bug = -1;
                float mhit_t = -1.0f, mbug_t = 1.0f, mray_z = 0.0f, cpos_z = 0.0f;
                for (int g = 0; g < ls.vm->global_count; g++) {
                    const char *nm = ls.vm->globals[g].name;
                    LogoVal v = ls.vm->globals[g].val;
                    if (strcmp(nm, "eq_diff") == 0) eq_diff = v.num;
                    else if (strcmp(nm, "eq_same") == 0) eq_same = v.num;
                    else if (strcmp(nm, "ne_sym") == 0)  ne_sym = v.num;
                    else if (strcmp(nm, "cat_ok") == 0)  cat_ok = v.num;
                    else if (strcmp(nm, "esc_len") == 0) esc_len = v.num;
                    else if (strcmp(nm, "long_ok") == 0) long_ok = v.num;
                    else if (strcmp(nm, "fn_res") == 0)  fn_res = v.num;
                    else if (strcmp(nm, "vec_op") == 0)  vec_op = v.num;
                    else if (strcmp(nm, "dot_res") == 0) dot_res = v.num;
                    else if (strcmp(nm, "crs_ok") == 0)  crs_ok = v.num;
                    else if (strcmp(nm, "vln_res") == 0) vln_res = v.num;
                    else if (strcmp(nm, "sm_res") == 0)  sm_res = v.num;
                    else if (strcmp(nm, "mod_res") == 0) mod_res = v.num;
                    else if (strcmp(nm, "fmt_ok") == 0)  fmt_ok = v.num;
                    else if (strcmp(nm, "n_val") == 0)   n_val = v.num;
                    else if (strcmp(nm, "f_val") == 0)   f_val = v.num;
                    else if (strcmp(nm, "cs_d_in") == 0) cs_d_in = v.num;
                    else if (strcmp(nm, "cs_d_out") == 0) cs_d_out = v.num;
                    else if (strcmp(nm, "mir_orig_in") == 0) mir_orig_in = v.num;
                    else if (strcmp(nm, "mir_refl_in") == 0) mir_refl_in = v.num;
                    else if (strcmp(nm, "mir_rot_bug") == 0) mir_rot_bug = v.num;
                    else if (strcmp(nm, "mir_mesh_hit") == 0) mhit_t = v.vec[3];
                    else if (strcmp(nm, "mir_mesh_bug") == 0) mbug_t = v.vec[3];
                    else if (strcmp(nm, "mray") == 0) mray_z = v.vec[2];
                    else if (strcmp(nm, "cpos") == 0) cpos_z = v.vec[2];
                }
                bool lang_ok = (eq_diff == 0.0 && eq_same == 1.0 && ne_sym == 1.0 && cat_ok == 1.0 &&
                                esc_len == 5.0 && long_ok == 1.0 && fn_res == 13.0 && vec_op == 1.0 &&
                                dot_res == 32.0 && crs_ok == 1.0 && fabs(vln_res - 5.0) < 1e-5 &&
                                fabs(sm_res - 0.5) < 1e-5 && mod_res == 7.0 && fmt_ok == 1.0 &&
                                n_val >= 0.0 && n_val <= 1.0 && f_val >= 0.0 && f_val <= 1.0);
                bool cs_ok   = (fabs(cs_d_in - (-1.0)) < 0.02 && fabs(cs_d_out - 1.0) < 0.02);
                bool mir_ok  = (mir_orig_in < -0.3 && mir_refl_in < -0.3 && mir_rot_bug > 0.9 &&
                                mhit_t > 3.2f && mhit_t < 4.0f && mbug_t < 0.0f);
                bool io_ok   = (mray_z < -0.7f && fabsf(cpos_z - 10.0f) < 1e-4f &&
                                g_test_synth_calls == 1 && g_test_synth_wave == 2 && fabsf(g_test_synth_freq - 660.0f) < 0.5f);
                if (lang_ok && cs_ok && mir_ok && io_ok) {
                    printf("[PASS] Language, Mirror & UserSDF Suite | str ==/+/esc, return expr, vec/noise, user_sdf, 3D mirror(t=%.2f), synth\n",
                           mhit_t);
                } else {
                    printf("[FAIL] Language, Mirror & UserSDF Suite | lang=%d cs=%d(%.2f,%.2f) mir=%d(%.2f,%.2f,%.2f,m=%.2f/%.2f) io=%d\n",
                           lang_ok, cs_ok, cs_d_in, cs_d_out, mir_ok, mir_orig_in, mir_refl_in, mir_rot_bug, mhit_t, mbug_t, io_ok);
                    failures++;
                }
            } else {
                printf("[FAIL] Audit 3D unit script: %s\n", ls.load_err);
                failures++;
            }
            session_free(&ls);

            /* 2D Camera, Rounded Rect, 2D Domain, 2D Queries, Text & Offscreen Buffer Suite */
            const char *suite_2d =
                "mode 2d\n"
                "camera(pos: [100, 50], zoom: 2.0, rot: 0)\n"
                "buffer(\"minimap\", 128, 128, clear: true) [\n"
                "  clear #102030\n"
                "  color #38bdf8  circle(32)\n"
                "  text(\"MAP\", size: 12, align: center)\n"
                "]\n"
                "at 0 0 [ tag 4 [ rect(80, 60, round: 15) ] ]\n"
                "at 200 0 [ domain(repeat: [40, 0], count: [3, 0]) [ circle(10) ] ]\n"
                "at 0 120 [ sprite(\"minimap\", size: 64)  text(\"SCORE: \" + 42, size: 20, align: center) ]\n"
                "let mx = mouse_x()\n"
                "let my = mouse_y()\n"
                "let d_corner_out = scene_dist(39, 29)\n"
                "let d_center_in  = scene_dist(0, 0)\n"
                "let d_dom_rep    = scene_dist(240, 0)\n"
                "let r2_hit       = raycast_hit([-120, 0], [1, 0], 300, mask: 4)\n";

            ScriptSession s2d = {0};
            if (session_load_source(&s2d, "audit_2d_unit.logo", suite_2d, tin)) {
                double mx = 0, my = 0, d_out = -1, d_in = 1, d_rep = 1;
                float r2_t = -1.0f, r2_nx = 0.0f, r2_tag = 0.0f;
                for (int g = 0; g < s2d.vm->global_count; g++) {
                    const char *nm = s2d.vm->globals[g].name;
                    LogoVal v = s2d.vm->globals[g].val;
                    if (strcmp(nm, "mx") == 0) mx = v.num;
                    else if (strcmp(nm, "my") == 0) my = v.num;
                    else if (strcmp(nm, "d_corner_out") == 0) d_out = v.num;
                    else if (strcmp(nm, "d_center_in") == 0)  d_in = v.num;
                    else if (strcmp(nm, "d_dom_rep") == 0)    d_rep = v.num;
                    else if (strcmp(nm, "r2_hit") == 0) {
                        r2_t = v.vec[3]; r2_nx = v.vec[4]; r2_tag = v.vec[7];
                    }
                }
                /* view=(1000,500), mouse=(750,125) -> sp=(+250,+125), zoom=2 -> q=(+125,+62.5) + cam(100,50) = (225, 112.5)! */
                bool cam_ok = (fabs(mx - 225.0) < 0.05 && fabs(my - 112.5) < 0.05);
                /* 80x60 rect (half 40x30) with round:15 has rounded corner outside at (39, 29) (dist > 4.0) while sharp rect would be inside (-1)! */
                bool sdf2d_ok = (d_out > 4.0 && d_in < -25.0 && d_rep < -8.0 &&
                                 fabsf(r2_t - 80.0f) < 0.5f && r2_nx < -0.95f && r2_tag == 4.0f);
                bool buf_txt_ok = (s2d.vm->buffers.count == 1 &&
                                   s2d.vm->buffers.items[0].rendered_this_frame &&
                                   s2d.vm->buffers.items[0].scene != NULL &&
                                   s2d.vm->buffers.items[0].scene->text_count == 1 &&
                                   s2d.vm->scene.text_count == 1 &&
                                   strcmp(s2d.vm->scene.texts[0].text, "SCORE: 42") == 0);
                if (cam_ok && sdf2d_ok && buf_txt_ok) {
                    printf("[PASS] 2D Cam/Domain/Queries/Buf/Text   | cam_mouse=(%.0f,%.1f), round_rect, 2D ray(t=%.1f), buffer(\"minimap\"), text\n",
                           mx, my, r2_t);
                } else {
                    printf("[FAIL] 2D Cam/Domain/Queries/Buf/Text   | cam=%d(%.1f,%.1f) sdf2d=%d(%.2f,%.2f,%.2f,t=%.2f) buf_txt=%d\n",
                           cam_ok, mx, my, sdf2d_ok, d_out, d_in, d_rep, r2_t, buf_txt_ok);
                    failures++;
                }
            } else {
                printf("[FAIL] Audit 2D unit script: %s\n", s2d.load_err);
                failures++;
            }
            session_free(&s2d);
        }
    }

    return failures == 0 ? 0 : 1;
}

/* Headless CLI Surface Nets Mesh Export: --export <script.logo> <out.obj|out.stl> [--res N] */
static int run_export_mode(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "Usage: turtlefx --export <script.logo> <out.obj|out.stl> [--res N]\n");
        return 1;
    }
    const char *script_path = argv[2];
    const char *out_path    = argv[3];
    int res = 48;
    for (int i = 4; i < argc; i++) {
        if ((strcmp(argv[i], "--res") == 0 || strcmp(argv[i], "-res") == 0) && i + 1 < argc) {
            res = atoi(argv[++i]);
        }
    }
    LogoHostInput dummy = {0};
    dummy.view_w = 1280;
    dummy.view_h = 720;
    ScriptSession sess = {0};
    if (!session_load(&sess, script_path, dummy)) {
        fprintf(stderr, "[EXPORT ERROR] %s\n", sess.load_err);
        session_free(&sess);
        return 1;
    }
    logo_vm_run_frame(sess.vm, 0.0, 0.016, dummy);
    int verts = 0, tris = 0;
    bool ok = sdf_export_mesh(&sess.vm->scene, out_path, res, NULL, NULL, &verts, &tris);
    session_free(&sess);
    if (!ok) {
        fprintf(stderr, "[EXPORT ERROR] Failed to extract/write mesh to %s\n", out_path);
        return 1;
    }
    printf("[EXPORT] %s -> %s (res=%d, verts=%d, tris=%d)\n", script_path, out_path, res, verts, tris);
    return 0;
}

/* GPU shader compile & render smoke test: --render-test */
static int run_render_test(void) {
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(960, 540, "TurtleFX Render Test");

    LogoRenderer renderer;
    renderer_init(&renderer);

    bool shaders_ok = IsShaderValid(renderer.sh_2d) &&
                      IsShaderValid(renderer.sh_3d) &&
                      IsShaderValid(renderer.sh_shadow) &&
                      IsShaderValid(renderer.sh_model) &&
                      IsShaderValid(renderer.sh_bloom_extract) &&
                      IsShaderValid(renderer.sh_blur) &&
                      IsShaderValid(renderer.sh_post);
    printf("Shaders valid: 2D=%d 3D=%d Shadow=%d Model=%d BloomExtract=%d Blur=%d Post=%d\n",
           IsShaderValid(renderer.sh_2d), IsShaderValid(renderer.sh_3d),
           IsShaderValid(renderer.sh_shadow), IsShaderValid(renderer.sh_model),
           IsShaderValid(renderer.sh_bloom_extract), IsShaderValid(renderer.sh_blur),
           IsShaderValid(renderer.sh_post));

    LogoHostInput input = {0};
    input.view_w = 960;
    input.view_h = 540;

    RenderTexture2D out_rt = LoadRenderTexture(960, 540);
    int failures = shaders_ok ? 0 : 1;
    for (int i = 0; i < NUM_EXAMPLES; i++) {
        ScriptSession sess = {0};
        if (!session_load(&sess, BUILTIN_EXAMPLES[i], input)) {
            printf("[FAIL] %s: %s\n", BUILTIN_EXAMPLES[i], sess.load_err);
            failures++;
            continue;
        }
        if (strstr(BUILTIN_EXAMPLES[i], "06_actor_swarm.logo") != NULL) {
            /* Step 95 frames so lasers, drones, explosions & shockwaves are all mid-action! */
            double t = 0.0;
            for (int f = 0; f < 95; f++) {
                t += 0.016;
                logo_vm_run_frame(sess.vm, t, 0.016, input);
            }
        } else if (strstr(BUILTIN_EXAMPLES[i], "07_hades_courtyard.logo") != NULL) {
            /* Step 22 frames with Space held so Zagreus lands a mid-swing crimson slash on Skelly! */
            LogoHostInput sim = input;
            sim.is_key_down = test_space_down;
            double t = 0.0;
            for (int f = 0; f < 22; f++) {
                t += 0.016;
                logo_vm_run_frame(sess.vm, t, 0.016, sim);
            }
        } else {
            logo_vm_run_frame(sess.vm, 1.5, 0.016, input);
        }

        /* Render scene + post-FX (+ optional custom shader) into deterministic offscreen RT */
        renderer_draw_to(&renderer, &sess.vm->scene, 960, 540, 1.5, &out_rt);

        Image img = LoadImageFromTexture(out_rt.texture);
        ImageFlipVertical(&img);
        char out_path[128];
        snprintf(out_path, sizeof(out_path), "build/preview_%d.png", i + 1);
        ExportImage(img, out_path);
        UnloadImage(img);
        printf("[RENDERED] %s -> %s\n", BUILTIN_EXAMPLES[i], out_path);

        /* Also verify walking LEFT (flip_x=1 + zag_run) renders cleanly without vanishing! */
        if (strstr(BUILTIN_EXAMPLES[i], "07_hades_courtyard.logo") != NULL) {
            LogoHostInput simL = input;
            simL.is_key_down = test_left_down;
            double t = 0.40;
            for (int f = 0; f < 16; f++) {
                t += 0.016;
                logo_vm_run_frame(sess.vm, t, 0.016, simL);
            }
            renderer_draw_to(&renderer, &sess.vm->scene, 960, 540, t, &out_rt);
            Image imgL = LoadImageFromTexture(out_rt.texture);
            ImageFlipVertical(&imgL);
            ExportImage(imgL, "build/preview_7_left.png");
            UnloadImage(imgL);
            printf("[RENDERED] %s (walk left) -> build/preview_7_left.png\n", BUILTIN_EXAMPLES[i]);
        }
        if (strstr(BUILTIN_EXAMPLES[i], "09_advanced_operators.logo") != NULL) {
            if (!IsShaderValid(renderer.sh_3d_custom)) {
                printf("[FAIL] Inline sdf_shader/material_shader failed to compile in Example 9!\n");
                failures++;
            } else {
                printf("[PASS] Inline sdf_shader + material_shader compiled cleanly\n");
            }
        }
        session_free(&sess);
    }

    /* Verify exported .glb loads cleanly via raylib LoadModel (cgltf) */
    if (FileExists("build/verify_mesh.glb")) {
        Model gm = LoadModel("build/verify_mesh.glb");
        if (gm.meshCount > 0 && gm.meshes[0].vertexCount > 50 && gm.meshes[0].triangleCount > 50) {
            printf("[PASS] Exported GLB reload check (cgltf) -> verts=%d tris=%d\n",
                   gm.meshes[0].vertexCount, gm.meshes[0].triangleCount);
        } else {
            printf("[FAIL] Exported GLB failed LoadModel check!\n");
            failures++;
        }
        UnloadModel(gm);
    }

    /* Render dedicated 2D CSG showcase preview */
    {
        const char *csg2d_demo =
            "mode 2d\n"
            "clear #0b1020\n"
            "fx bloom(0.45, radius: 8)\n"
            "at -230 0 [\n"
            "  solid [\n"
            "    glow 0.55  color #38bdf8  circle(95)\n"
            "    smooth 32 [ at -105 0 [ color #a855f7  circle(74) ] ]\n"
            "    carve [ at -230 0 [ circle(38) ]  at -105 0 [ rect(42, 42) ] ]\n"
            "    paint(blend: 8) [ color #facc15  at -168 0 [ rect(320, 22) ] ]\n"
            "  ]\n"
            "]\n"
            "at 185 0 [\n"
            "  shell 14 [\n"
            "    glow 0.6  color #34d399  rect(170, 170)\n"
            "    intersect [ color #22d3ee  circle(108) ]\n"
            "  ]\n"
            "  solid [\n"
            "    glow 0.45  color #fb7185  circle(54)\n"
            "    smooth_carve 12 [ at 212 22 [ circle(40) ] ]\n"
            "  ]\n"
            "]\n";
        ScriptSession s2 = {0};
        if (session_load_source(&s2, "preview_2d_csg.logo", csg2d_demo, input)) {
            logo_vm_run_frame(s2.vm, 0.0, 0.016, input);
            renderer_draw_to(&renderer, &s2.vm->scene, 960, 540, 0.0, &out_rt);
            Image img2 = LoadImageFromTexture(out_rt.texture);
            ImageFlipVertical(&img2);
            ExportImage(img2, "build/preview_2d_csg.png");
            UnloadImage(img2);
            printf("[RENDERED] 2D CSG showcase -> build/preview_2d_csg.png\n");
            session_free(&s2);
        }

        /* GPU smoke test for offscreen `buffer(...)`, 2D `camera(...)`, `rect(round:)`, 2D `domain(...)`, and `text(...)` */
        const char *buf_gpu_demo =
            "mode 2d\n"
            "clear #0b1020\n"
            "camera(pos: [0, 0], zoom: 1.15, rot: 0)\n"
            "buffer(\"badge\", 128, 128) [\n"
            "  clear #172554\n"
            "  color #38bdf8  rect(96, 96, round: 20)\n"
            "  color #facc15  text(\"BUF\", size: 24, align: center)\n"
            "]\n"
            "at -180 0 [ domain(radial: 6, radius: 58) [ color #34d399  rect(26, 26, round: 7) ] ]\n"
            "at 140 0 [ sprite(\"badge\", size: 130) ]\n"
            "at 16 16 [ color #f8fafc  text(\"GPU BUFFER + 2D DOMAIN + TEXT\", size: 18, screen: true) ]\n";
        ScriptSession sb = {0};
        if (session_load_source(&sb, "preview_buf_2d.logo", buf_gpu_demo, input)) {
            logo_vm_run_frame(sb.vm, 0.0, 0.016, input);
            renderer_draw_to(&renderer, &sb.vm->scene, 960, 540, 0.0, &out_rt);
            Image imgb = LoadImageFromTexture(out_rt.texture);
            ImageFlipVertical(&imgb);
            ExportImage(imgb, "build/preview_buf_2d.png");
            UnloadImage(imgb);
            if (!renderer.named_buffers[0].initialized || renderer.named_buffers[0].rt.id == 0) {
                printf("[FAIL] Named GPU offscreen buffer FBO was not created!\n");
                failures++;
            } else {
                printf("[PASS] GPU Offscreen Buffer + 2D Camera/Domain/Text -> build/preview_buf_2d.png\n");
            }
            session_free(&sb);
        }
    }

    /* Also render visual -debug mode previews (2D mid-stroke + 3D mid-build) */
    {
        SceneIR *dbg_slice = (SceneIR *)malloc(sizeof(SceneIR));
        const char *dbg_scripts[2] = { BUILTIN_EXAMPLES[1], BUILTIN_EXAMPLES[2] };
        const char *dbg_outs[2]    = { "build/preview_debug_2d.png", "build/preview_debug_3d.png" };
        const double dbg_steps[2]  = { 33.55, 22.60 };
        for (int d = 0; d < 2; d++) {
            ScriptSession ds = {0};
            if (session_load(&ds, dbg_scripts[d], input)) {
                logo_vm_run_frame(ds.vm, 2.35, 0.0025, input);
                DebugState dst = {
                    .enabled = true, .paused = false,
                    .sim_time = 2.35, .sim_scale = 0.15, .sim_frame = 141,
                    .last_dt_sim = 0.0025, .last_dt_real = 0.0167,
                    .draw_step_f = dbg_steps[d], .draw_rate = 6.0
                };
                DebugCursorInfo cur = {0};
                build_debug_scene_slice(&ds.vm->scene, dbg_slice, dst.draw_step_f, &cur);
                renderer_draw_to(&renderer, dbg_slice, 960, 540, dst.sim_time, &out_rt);
                BeginTextureMode(out_rt);
                    draw_debug_overlays(&ds.vm->scene, &dst, &cur, 960, 540);
                EndTextureMode();
                Image dimg = LoadImageFromTexture(out_rt.texture);
                ImageFlipVertical(&dimg);
                ExportImage(dimg, dbg_outs[d]);
                UnloadImage(dimg);
                printf("[RENDERED] %s (-debug) -> %s\n", dbg_scripts[d], dbg_outs[d]);
                session_free(&ds);
            }
        }
        /* Also capture Actor-aware debug overlay on 07_hades_courtyard.logo mid-slash! */
        {
            ScriptSession ds = {0};
            if (session_load(&ds, BUILTIN_EXAMPLES[6], input)) {
                LogoHostInput sim = input;
                sim.is_key_down = test_space_down;
                DebugState dst = {
                    .enabled = true, .paused = false,
                    .sim_time = 0.0, .sim_scale = 0.15, .sim_frame = 0,
                    .last_dt_sim = 0.0025, .last_dt_real = 0.0167,
                    .draw_step_f = 36.55, .draw_rate = 6.0
                };
                for (int f = 0; f < 22; f++) {
                    dst.sim_time += 0.016;
                    dst.sim_frame++;
                    logo_vm_run_frame(ds.vm, dst.sim_time, 0.016, sim);
                    debug_record_frame_msgs(&dst, &ds.vm->scene, 0.016, true);
                }
                DebugCursorInfo cur = {0};
                build_debug_scene_slice(&ds.vm->scene, dbg_slice, dst.draw_step_f, &cur);
                renderer_draw_to(&renderer, dbg_slice, 960, 540, dst.sim_time, &out_rt);
                BeginTextureMode(out_rt);
                    draw_debug_overlays(&ds.vm->scene, &dst, &cur, 960, 540);
                EndTextureMode();
                Image dimg = LoadImageFromTexture(out_rt.texture);
                ImageFlipVertical(&dimg);
                ExportImage(dimg, "build/preview_debug_actors.png");
                UnloadImage(dimg);
                printf("[RENDERED] %s (-debug actors) -> build/preview_debug_actors.png\n", BUILTIN_EXAMPLES[6]);
                session_free(&ds);
            }
        }
        /* Also capture -debug query probes & BVH bounding spheres on 09_advanced_operators.logo! */
        {
            ScriptSession ds = {0};
            if (session_load(&ds, BUILTIN_EXAMPLES[8], input)) {
                logo_vm_run_frame(ds.vm, 1.5, 0.016, input);
                DebugState dst = {
                    .enabled = true, .paused = false,
                    .sim_time = 1.5, .sim_scale = 0.15, .sim_frame = 90,
                    .last_dt_sim = 0.0025, .last_dt_real = 0.0167,
                    .draw_step_f = (double)ds.vm->scene.total_draw_ops, .draw_rate = 6.0
                };
                DebugCursorInfo cur = {0};
                build_debug_scene_slice(&ds.vm->scene, dbg_slice, dst.draw_step_f, &cur);
                renderer_draw_to(&renderer, dbg_slice, 960, 540, dst.sim_time, &out_rt);
                BeginTextureMode(out_rt);
                    draw_debug_overlays(&ds.vm->scene, &dst, &cur, 960, 540);
                EndTextureMode();
                Image dimg = LoadImageFromTexture(out_rt.texture);
                ImageFlipVertical(&dimg);
                ExportImage(dimg, "build/preview_debug_probes.png");
                UnloadImage(dimg);
                printf("[RENDERED] %s (-debug probes+BVH) -> build/preview_debug_probes.png\n", BUILTIN_EXAMPLES[8]);
                session_free(&ds);
            }
        }
        free(dbg_slice);
    }

    UnloadRenderTexture(out_rt);

    renderer_shutdown(&renderer);
    CloseWindow();
    return failures == 0 ? 0 : 1;
}

/* Autonomous demo input pilot for Example 1 during --make-media */
static double g_demo_time = 0.0;
static bool demo_autopilot_key(const char *name) {
    if (!name) return false;
    if (strcmp(name, "space") == 0) return true;
    double wave = sin(g_demo_time * 2.6);
    if (strcmp(name, "left") == 0)  return wave < -0.25;
    if (strcmp(name, "right") == 0) return wave >  0.25;
    return false;
}

/* Generates assets/screenshot.png (2x2 showcase) and build/demo_frames/frame_%04d.png */
static int run_make_media(void) {
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(1280, 720, "TurtleFX Media Generator");
    SetTraceLogLevel(LOG_WARNING);

    LogoRenderer renderer;
    renderer_init(&renderer);

    /* 1. Render 2x2 Showcase Screenshot (1280x720, 4x 640x360 quadrants) */
    const char *labels[4] = {
        "1. RETRO PIXEL  (PICO-8 + CRT + Combat)",
        "2. MODERN 2D  (SDF Vector + Bloom)",
        "3. 3D RAYMARCHING  (SDF + Carve + Smooth)",
        "4. RETRO 3D  (GameBoy Bayer Dither + Fog)"
    };
    RenderTexture2D quad_rt = LoadRenderTexture(640, 360);
    Image collage = GenImageColor(1280, 720, (Color){10, 12, 18, 255});

    for (int i = 0; i < 4; i++) {
        LogoHostInput in = {0};
        in.view_w = 640;
        in.view_h = 360;
        ScriptSession sess = {0};
        if (!session_load(&sess, BUILTIN_EXAMPLES[i], in)) continue;

        if (i == 0) {
            in.is_key_down = demo_autopilot_key;
            double t = 0.0;
            /* Step to the exact moment an enemy explodes into radial turtle shrapnel */
            for (int f = 0; f < 46; f++) {
                t += 1.0 / 60.0;
                g_demo_time = t;
                logo_vm_run_frame(sess.vm, t, 1.0 / 60.0, in);
            }
        } else {
            logo_vm_run_frame(sess.vm, 1.8, 1.0 / 60.0, in);
        }

        renderer_draw_to(&renderer, &sess.vm->scene, 640, 360, 1.8, &quad_rt);
        BeginTextureMode(quad_rt);
            DrawRectangle(10, 10, 336, 26, (Color){8, 10, 18, 215});
            DrawRectangleLines(10, 10, 336, 26, (Color){80, 105, 150, 200});
            DrawText(labels[i], 18, 17, 13, (Color){230, 240, 255, 255});
        EndTextureMode();

        Image qimg = LoadImageFromTexture(quad_rt.texture);
        ImageFlipVertical(&qimg);
        int ox = (i % 2) * 640;
        int oy = (i / 2) * 360;
        ImageDraw(&collage, qimg, (Rectangle){0, 0, 640, 360}, (Rectangle){(float)ox, (float)oy, 640, 360}, WHITE);
        UnloadImage(qimg);
        session_free(&sess);
    }
    ExportImage(collage, "assets/screenshot.png");
    UnloadImage(collage);
    UnloadRenderTexture(quad_rt);
    printf("[MEDIA] Saved showcase screenshot -> assets/screenshot.png\n");

    /* 2. Render 360 frames (12s @ 30fps, 1280x720) cycling through all 4 examples */
    RenderTexture2D vid_rt = LoadRenderTexture(1280, 720);
    const int seg_frames[4] = {120, 80, 85, 75}; /* total = 360 frames = 12.0s */
    int frame_idx = 0;

    for (int i = 0; i < 4; i++) {
        LogoHostInput in = {0};
        in.view_w = 1280;
        in.view_h = 720;
        if (i == 0) in.is_key_down = demo_autopilot_key;

        ScriptSession sess = {0};
        if (!session_load(&sess, BUILTIN_EXAMPLES[i], in)) continue;

        double t = 0.0;
        for (int f = 0; f < seg_frames[i]; f++) {
            for (int sub = 0; sub < 2; sub++) {
                t += 1.0 / 60.0;
                g_demo_time = t;
                logo_vm_run_frame(sess.vm, t, 1.0 / 60.0, in);
            }

            renderer_draw_to(&renderer, &sess.vm->scene, 1280, 720, t, &vid_rt);
            BeginTextureMode(vid_rt);
                const SceneIR *sc = &sess.vm->scene;
                int prims = (sc->mode == RENDER_MODE_3D) ? sc->prim3d_count : sc->prim2d_count;
                DrawRectangle(16, 16, 560, 36, (Color){8, 10, 18, 205});
                DrawRectangleLines(16, 16, 560, 36, (Color){75, 95, 140, 190});
                char hud[256];
                snprintf(hud, sizeof(hud), "TurtleFX  |  %.90s  |  Mode: %s  |  Prims: %d",
                         sess.path, mode_name(sc->mode), prims);
                DrawText(hud, 28, 26, 16, (Color){230, 240, 255, 255});
            EndTextureMode();

            Image vimg = LoadImageFromTexture(vid_rt.texture);
            ImageFlipVertical(&vimg);
            char fpath[128];
            snprintf(fpath, sizeof(fpath), "build/demo_frames/frame_%04d.png", frame_idx++);
            ExportImage(vimg, fpath);
            UnloadImage(vimg);
        }
        session_free(&sess);
    }

    UnloadRenderTexture(vid_rt);
    renderer_shutdown(&renderer);
    CloseWindow();
    printf("[MEDIA] Rendered %d video frames -> build/demo_frames/\n", frame_idx);
    return 0;
}
#endif /* !__EMSCRIPTEN__ */

/* ============================================================================
 *  Shared Interactive App State (Desktop Loop + Emscripten/WASM Main Loop)
 * ============================================================================ */

typedef struct {
    LogoRenderer renderer;
    LogoHostInput input;
    ScriptSession sess;
    SceneIR *debug_scene;
    DebugState dbg;
    DebugCursorInfo dbg_cur;
    bool show_hud;
    double watch_timer;
    int screenshot_seq;
    double screenshot_msg_timer;
    char screenshot_msg[128];
    bool first_debug_frame;
    bool pending_step_frame;
    bool initialized;
} AppState;

static AppState g_app;
static int g_pending_example = -1;
static int g_pending_debug = -1;

WASM_EXPORT void wasm_set_input_enabled(int enabled) {
    g_input_enabled = (enabled != 0);
}

WASM_EXPORT void wasm_load_example(int idx) {
    if (idx < 0 || idx >= NUM_EXAMPLES) return;
    if (!g_app.initialized) { g_pending_example = idx; return; }
    g_app.input.view_w = GetScreenWidth();
    g_app.input.view_h = GetScreenHeight();
    session_load(&g_app.sess, BUILTIN_EXAMPLES[idx], g_app.input);
    debug_reset_playback(&g_app.dbg);
    g_app.first_debug_frame = true;
}

WASM_EXPORT void wasm_run_code(const char *code) {
    if (!g_app.initialized || !code) return;
    g_app.input.view_w = GetScreenWidth();
    g_app.input.view_h = GetScreenHeight();
    session_load_source(&g_app.sess, "live_editor.logo", code, g_app.input);
    debug_reset_playback(&g_app.dbg);
    g_app.first_debug_frame = true;
}

WASM_EXPORT void wasm_set_debug(int enabled) {
    if (!g_app.initialized) { g_pending_debug = (enabled != 0) ? 1 : 0; return; }
    g_app.dbg.enabled = (enabled != 0);
    if (g_app.dbg.enabled) {
        g_app.dbg.paused = false;
        g_app.dbg.sim_time = g_app.sess.elapsed;
        g_app.dbg.draw_step_f = 0.0;
        g_app.first_debug_frame = true;
    }
}

WASM_EXPORT void wasm_debug_cmd(int cmd) {
    if (!g_app.initialized) return;
    if (!g_app.dbg.enabled) wasm_set_debug(1);
    switch (cmd) {
        case 0: g_app.dbg.paused = !g_app.dbg.paused; break;
        case 1: g_app.dbg.paused = true; g_app.dbg.draw_step_f = fmax(0.0, floor(g_app.dbg.draw_step_f) - 1.0); break;
        case 2: g_app.dbg.paused = true; g_app.dbg.draw_step_f = floor(g_app.dbg.draw_step_f) + 1.0; break;
        case 3: g_app.dbg.paused = true; g_app.pending_step_frame = true; break;
        case 4: g_app.dbg.sim_scale = fmax(g_app.dbg.sim_scale / 1.5, 0.02); g_app.dbg.draw_rate = fmax(g_app.dbg.draw_rate / 1.4, 0.5); break;
        case 5: g_app.dbg.sim_scale = fmin(g_app.dbg.sim_scale * 1.5, 2.0);  g_app.dbg.draw_rate = fmin(g_app.dbg.draw_rate * 1.4, 60.0); break;
        case 6: g_app.dbg.draw_step_f = 0.0; g_app.dbg.paused = false; break;
        default: break;
    }
}

WASM_EXPORT int wasm_get_debug_enabled(void) {
    return g_app.dbg.enabled ? 1 : 0;
}

WASM_EXPORT const char *wasm_get_error(void) {
    return g_app.sess.load_err;
}

static void update_draw_frame(void) {
    float dt_real = GetFrameTime();
    if (dt_real > 0.05f) dt_real = 0.05f;
    if (g_app.screenshot_msg_timer > 0.0) g_app.screenshot_msg_timer -= dt_real;

    g_app.input.view_w = GetScreenWidth();
    g_app.input.view_h = GetScreenHeight();
    g_app.input.mouse_x = (float)GetMouseX();
    g_app.input.mouse_y = (float)GetMouseY();
    g_app.input.mouse_wheel = g_input_enabled ? GetMouseWheelMove() : 0.0f;

    bool reloaded = false;
#ifndef __EMSCRIPTEN__
    bool want_screenshot = false;
#endif
    if (g_input_enabled) {
        if (IsKeyPressed(KEY_ONE))   { session_load(&g_app.sess, BUILTIN_EXAMPLES[0], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_TWO))   { session_load(&g_app.sess, BUILTIN_EXAMPLES[1], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_THREE)) { session_load(&g_app.sess, BUILTIN_EXAMPLES[2], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_FOUR))  { session_load(&g_app.sess, BUILTIN_EXAMPLES[3], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_FIVE))  { session_load(&g_app.sess, BUILTIN_EXAMPLES[4], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_SIX))   { session_load(&g_app.sess, BUILTIN_EXAMPLES[5], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_SEVEN)) { session_load(&g_app.sess, BUILTIN_EXAMPLES[6], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_EIGHT)) { session_load(&g_app.sess, BUILTIN_EXAMPLES[7], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_NINE))  { session_load(&g_app.sess, BUILTIN_EXAMPLES[8], g_app.input); reloaded = true; }
        if (IsKeyPressed(KEY_R) && !g_app.sess.is_memory_script) {
            session_load(&g_app.sess, g_app.sess.path, g_app.input);
            reloaded = true;
        }
        if (IsKeyPressed(KEY_H)) g_app.show_hud = !g_app.show_hud;
        if (IsKeyPressed(KEY_F5)) {
            wasm_set_debug(!g_app.dbg.enabled);
        }
#ifndef __EMSCRIPTEN__
        want_screenshot = IsKeyPressed(KEY_F12) || IsKeyPressed(KEY_P);
#endif
    }

#ifndef __EMSCRIPTEN__
    /* Hot-reload watched .logo file on save (desktop only) */
    if (!g_app.sess.is_memory_script) {
        g_app.watch_timer += dt_real;
        if (g_app.watch_timer >= 0.3) {
            g_app.watch_timer = 0.0;
            time_t mt = file_mtime(g_app.sess.path);
            if (mt != 0 && mt != g_app.sess.mtime) {
                session_load(&g_app.sess, g_app.sess.path, g_app.input);
                reloaded = true;
            }
        }
    }
#endif
    if (reloaded) {
        debug_reset_playback(&g_app.dbg);
        g_app.first_debug_frame = true;
    }

    /* Interactive Debug Mode Controls */
    bool step_one_frame = g_app.pending_step_frame;
    g_app.pending_step_frame = false;
    if (g_app.dbg.enabled && g_input_enabled) {
        if (IsKeyPressed(KEY_TAB))       wasm_debug_cmd(0);
        if (IsKeyPressed(KEY_BACKSPACE)) wasm_debug_cmd(6);
        if (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD) || IsKeyPressed(KEY_RIGHT_BRACKET)) wasm_debug_cmd(5);
        if (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT) || IsKeyPressed(KEY_LEFT_BRACKET)) wasm_debug_cmd(4);
        if (IsKeyPressed(KEY_PERIOD))    wasm_debug_cmd(2);
        if (IsKeyPressed(KEY_COMMA))     wasm_debug_cmd(1);
        if (IsKeyPressed(KEY_N))         { g_app.dbg.paused = true; step_one_frame = true; }
    }

    double run_dt = dt_real;
    bool should_step_vm = true;
    if (g_app.dbg.enabled) {
        g_app.dbg.last_dt_real = dt_real;
        if (step_one_frame) {
            run_dt = 1.0 / 60.0;
            g_app.dbg.sim_time += run_dt;
            g_app.dbg.sim_frame++;
            g_app.dbg.last_dt_sim = run_dt;
            g_app.sess.elapsed = g_app.dbg.sim_time;
        } else if (!g_app.dbg.paused) {
            run_dt = dt_real * g_app.dbg.sim_scale;
            g_app.dbg.sim_time += run_dt;
            g_app.dbg.sim_frame++;
            g_app.dbg.last_dt_sim = run_dt;
            g_app.sess.elapsed = g_app.dbg.sim_time;
            g_app.dbg.draw_step_f += dt_real * g_app.dbg.draw_rate;
        } else {
            g_app.dbg.last_dt_sim = 0.0;
            should_step_vm = g_app.first_debug_frame;
            run_dt = 0.0;
        }
        g_app.first_debug_frame = false;
    } else {
        g_app.sess.elapsed += dt_real;
        g_app.dbg.sim_time = g_app.sess.elapsed;
        g_app.dbg.sim_frame++;
    }

    bool has_err = (g_app.sess.load_err[0] != '\0') || !g_app.sess.vm || g_app.sess.vm->has_error;
    if (!has_err && should_step_vm) {
        logo_vm_run_frame(g_app.sess.vm, g_app.sess.elapsed, run_dt, g_app.input);
        if (g_app.sess.vm->has_error) {
            snprintf(g_app.sess.load_err, sizeof(g_app.sess.load_err), "%s", g_app.sess.vm->error);
            has_err = true;
        }
    }

    const SceneIR *scene_to_draw = NULL;
    if (!has_err) {
        if (g_app.dbg.enabled && g_app.debug_scene) {
            debug_record_frame_msgs(&g_app.dbg, &g_app.sess.vm->scene, dt_real, should_step_vm);
            if (g_app.dbg.draw_step_f > (double)g_app.sess.vm->scene.total_draw_ops) {
                g_app.dbg.draw_step_f = (double)g_app.sess.vm->scene.total_draw_ops;
            }
            build_debug_scene_slice(&g_app.sess.vm->scene, g_app.debug_scene, g_app.dbg.draw_step_f, &g_app.dbg_cur);
            scene_to_draw = g_app.debug_scene;
        } else {
            scene_to_draw = &g_app.sess.vm->scene;
        }
    }

    BeginDrawing();
        ClearBackground((Color){12, 14, 22, 255});

        if (!has_err && scene_to_draw) {
            renderer_draw(&g_app.renderer, scene_to_draw, g_app.input.view_w, g_app.input.view_h, g_app.sess.elapsed);
            if (g_app.dbg.enabled) {
                draw_debug_overlays(&g_app.sess.vm->scene, &g_app.dbg, &g_app.dbg_cur, g_app.input.view_w, g_app.input.view_h);
            }
        } else {
            DrawRectangle(40, 80, g_app.input.view_w - 80, 120, (Color){60, 16, 24, 230});
            DrawRectangleLines(40, 80, g_app.input.view_w - 80, 120, (Color){240, 80, 96, 255});
            DrawText("LOGO SCRIPT ERROR", 60, 98, 22, (Color){255, 130, 140, 255});
            DrawText(g_app.sess.load_err, 60, 132, 18, WHITE);
            DrawText("Fix the script and save to hot-reload (or press 1-9).", 60, 164, 15, LIGHTGRAY);
        }

        if (g_app.show_hud && g_app.sess.vm) {
            const SceneIR *sc = &g_app.sess.vm->scene;
            int prims = (sc->mode == RENDER_MODE_3D) ? sc->prim3d_count : sc->prim2d_count;
            int hud_w = (g_app.input.view_w - 24 < 1020) ? (g_app.input.view_w - 24) : 1020;
            DrawRectangle(12, 12, hud_w, 56, (Color){8, 10, 18, 195});
            DrawRectangleLines(12, 12, hud_w, 56, (Color){70, 90, 130, 180});

            char line1[256];
            snprintf(line1, sizeof(line1), "TurtleFX%s  |  %.110s  |  Mode: %s  |  Prims: %d  |  %d FPS",
                     g_app.dbg.enabled ? " [DEBUG]" : "", g_app.sess.path, mode_name(sc->mode), prims, GetFPS());
            DrawText(line1, 24, 20, 16, (Color){230, 240, 255, 255});
            DrawText("[1] Retro [2] 2D [3] 3D [4] Retro3D [5] Shader [6] Actors [7] Hades [8] CSG [9] Adv  [F5] Debug [R] Reload [H] HUD",
                     24, 44, 13, (Color){155, 175, 210, 255});
        }

        if (g_app.screenshot_msg_timer > 0.0) {
            DrawRectangle(12, 76, 320, 28, (Color){16, 48, 32, 220});
            DrawRectangleLines(12, 76, 320, 28, (Color){64, 220, 130, 255});
            DrawText(g_app.screenshot_msg, 22, 83, 14, (Color){180, 255, 210, 255});
        }
    EndDrawing();

#ifndef __EMSCRIPTEN__
    if (want_screenshot) {
        char spath[64];
        snprintf(spath, sizeof(spath), "screenshot_%03d.png", g_app.screenshot_seq++);
        TakeScreenshot(spath);
        snprintf(g_app.screenshot_msg, sizeof(g_app.screenshot_msg), "Saved %s", spath);
        g_app.screenshot_msg_timer = 2.5;
    }
#endif
}

int main(int argc, char **argv) {
#ifndef __EMSCRIPTEN__
    if (argc >= 2 && strcmp(argv[1], "--verify") == 0) {
        return run_verify_mode(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "--export") == 0) {
        return run_export_mode(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "--render-test") == 0) {
        return run_render_test();
    }
    if (argc >= 2 && strcmp(argv[1], "--make-media") == 0) {
        return run_make_media();
    }
#endif

    bool start_debug = false;
    double initial_sim_scale = 0.15;
#ifdef __EMSCRIPTEN__
    const char *initial_script = (g_pending_example >= 0 && g_pending_example < NUM_EXAMPLES)
        ? BUILTIN_EXAMPLES[g_pending_example]
        : BUILTIN_EXAMPLES[6];
    if (g_pending_debug >= 0) start_debug = (g_pending_debug != 0);
#else
    const char *initial_script = BUILTIN_EXAMPLES[0];
#endif
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-debug") == 0 || strcmp(argv[i], "--debug") == 0) {
            start_debug = true;
        } else if ((strcmp(argv[i], "--speed") == 0 || strcmp(argv[i], "-speed") == 0) && i + 1 < argc) {
            initial_sim_scale = atof(argv[++i]);
            if (initial_sim_scale < 0.01) initial_sim_scale = 0.01;
            if (initial_sim_scale > 4.0)  initial_sim_scale = 4.0;
        } else if (argv[i][0] != '-') {
            initial_script = argv[i];
        }
    }

    memset(&g_app, 0, sizeof(g_app));

#ifdef __EMSCRIPTEN__
    InitWindow(960, 540, "TurtleFX — WebAssembly Live Engine");
    g_app.show_hud = false;
#else
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1280, 720, start_debug
        ? "TurtleFX [DEBUG] — Slow Turtle & Simulated Clock"
        : "TurtleFX — Modern Logo Shader Engine (C + raylib)");
    g_app.show_hud = true;
#endif
    InitAudioDevice();
    SetTargetFPS(60);

    renderer_init(&g_app.renderer);

    g_app.input = (LogoHostInput){
        .is_key_down = host_is_key_down,
        .is_key_pressed = host_is_key_pressed,
        .is_mouse_down = host_is_mouse_down,
        .is_mouse_pressed = host_is_mouse_pressed,
        .play_sound = host_play_sound,
        .play_synth = host_play_synth,
        .mouse_x = 0,
        .mouse_y = 0,
        .mouse_wheel = 0,
        .view_w = GetScreenWidth(),
        .view_h = GetScreenHeight()
    };

    session_load(&g_app.sess, initial_script, g_app.input);

    g_app.debug_scene = (SceneIR *)malloc(sizeof(SceneIR));
    g_app.dbg = (DebugState){
        .enabled = start_debug,
        .paused = false,
        .sim_time = 0.0,
        .sim_scale = initial_sim_scale,
        .sim_frame = 0,
        .last_dt_sim = 0.0,
        .last_dt_real = 0.016,
        .draw_step_f = 0.0,
        .draw_rate = 6.0
    };
    g_app.screenshot_seq = 1;
    g_app.first_debug_frame = true;
    g_app.initialized = true;

#ifdef __EMSCRIPTEN__
    emscripten_set_main_loop(update_draw_frame, 0, 1);
#else
    while (!WindowShouldClose()) {
        update_draw_frame();
    }

    free(g_app.debug_scene);
    session_free(&g_app.sess);
    host_unload_sounds();
    renderer_shutdown(&g_app.renderer);
    CloseAudioDevice();
    CloseWindow();
#endif
    return 0;
}
