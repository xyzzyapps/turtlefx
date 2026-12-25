#include "renderer.h"
#include "sdf_cpu.h"
#include "shaders.h"

#include <math.h>
#include <raymath.h>
#include <rlgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#ifndef GL_COMPLETION_STATUS_KHR
#define GL_COMPLETION_STATUS_KHR 0x91B1
#endif
#endif

static uint64_t fnv1a_bytes_r(const void *data, size_t len, uint64_t seed) {
    uint64_t h = seed;
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void cache_locs_2d(Shader sh, Locs2D *l) {
    l->uPrims         = GetShaderLocation(sh, "uPrims");
    l->uPrimCount     = GetShaderLocation(sh, "uPrimCount");
    l->uResolution    = GetShaderLocation(sh, "uResolution");
    l->uClearColor    = GetShaderLocation(sh, "uClearColor");
    l->uIsRetro       = GetShaderLocation(sh, "uIsRetro");
    l->uTransparentBg = GetShaderLocation(sh, "uTransparentBg");
    l->uCam2D         = GetShaderLocation(sh, "uCam2D");
}

static void cache_locs_3d(Shader sh, Locs3D *l) {
    l->uPrims         = GetShaderLocation(sh, "uPrims");
    l->uMatAtlas      = GetShaderLocation(sh, "uMatAtlas");
    l->uShadowMap     = GetShaderLocation(sh, "uShadowMap");
    l->uPrepassTex    = GetShaderLocation(sh, "uPrepassTex");
    l->uPrimCount     = GetShaderLocation(sh, "uPrimCount");
    l->uEmissiveCount = GetShaderLocation(sh, "uEmissiveCount");
    l->uHasBounds     = GetShaderLocation(sh, "uHasBounds");
    l->uBoundsMin     = GetShaderLocation(sh, "uBoundsMin");
    l->uBoundsMax     = GetShaderLocation(sh, "uBoundsMax");
    l->uResolution    = GetShaderLocation(sh, "uResolution");
    l->uTime          = GetShaderLocation(sh, "uTime");
    l->uCamPos        = GetShaderLocation(sh, "uCamPos");
    l->uCamLook       = GetShaderLocation(sh, "uCamLook");
    l->uCamFov        = GetShaderLocation(sh, "uCamFov");
    l->uViewProj      = GetShaderLocation(sh, "uViewProj");
    l->uLightVP       = GetShaderLocation(sh, "uLightVP");
    l->uHasShadowMap  = GetShaderLocation(sh, "uHasShadowMap");
    l->uShadowTexel   = GetShaderLocation(sh, "uShadowTexel");
    l->uSkyTop        = GetShaderLocation(sh, "uSkyTop");
    l->uSkyBot        = GetShaderLocation(sh, "uSkyBot");
    l->uLightDir      = GetShaderLocation(sh, "uLightDir");
    l->uLightColor    = GetShaderLocation(sh, "uLightColor");
    l->uShadows       = GetShaderLocation(sh, "uShadows");
    l->uFogEnabled    = GetShaderLocation(sh, "uFogEnabled");
    l->uFogColor      = GetShaderLocation(sh, "uFogColor");
    l->uFogNear       = GetShaderLocation(sh, "uFogNear");
    l->uFogFar        = GetShaderLocation(sh, "uFogFar");
    l->uPrepass       = GetShaderLocation(sh, "uPrepass");
    l->uUsePrepass    = GetShaderLocation(sh, "uUsePrepass");
    l->uPrepassSize   = GetShaderLocation(sh, "uPrepassSize");
}

static void cache_locs_post(Shader sh, LocsPost *l) {
    l->uOutRes        = GetShaderLocation(sh, "uOutRes");
    l->uRetroRes      = GetShaderLocation(sh, "uRetroRes");
    l->uBloomEnabled  = GetShaderLocation(sh, "uBloomEnabled");
    l->uBloomStrength = GetShaderLocation(sh, "uBloomStrength");
    l->uCrtEnabled    = GetShaderLocation(sh, "uCrtEnabled");
    l->uCrtScanlines  = GetShaderLocation(sh, "uCrtScanlines");
    l->uCrtCurve      = GetShaderLocation(sh, "uCrtCurve");
    l->uVignette      = GetShaderLocation(sh, "uVignette");
    l->uPalette       = GetShaderLocation(sh, "uPalette");
    l->uDither        = GetShaderLocation(sh, "uDither");
    l->uBloomTex      = GetShaderLocation(sh, "uBloomTex");
}

static void cache_locs_model(Shader sh, LocsModel *l) {
    l->uLightDir     = GetShaderLocation(sh, "uLightDir");
    l->uLightColor   = GetShaderLocation(sh, "uLightColor");
    l->uSkyTop       = GetShaderLocation(sh, "uSkyTop");
    l->uSkyBot       = GetShaderLocation(sh, "uSkyBot");
    l->uCamPos       = GetShaderLocation(sh, "uCamPos");
    l->uLightVP      = GetShaderLocation(sh, "uLightVP");
    l->uHasShadowMap = GetShaderLocation(sh, "uHasShadowMap");
    l->uShadowTexel  = GetShaderLocation(sh, "uShadowTexel");
    l->uShadows      = GetShaderLocation(sh, "uShadows");
    l->uFogEnabled   = GetShaderLocation(sh, "uFogEnabled");
    l->uFogColor     = GetShaderLocation(sh, "uFogColor");
    l->uFogNear      = GetShaderLocation(sh, "uFogNear");
    l->uFogFar       = GetShaderLocation(sh, "uFogFar");
    l->uShadowMap    = GetShaderLocation(sh, "uShadowMap");
}

static void cache_locs_custom(Shader sh, LocsCustom *l) {
    l->uResolution = GetShaderLocation(sh, "uResolution");
    l->uTime       = GetShaderLocation(sh, "uTime");
    l->uParams     = GetShaderLocation(sh, "uParams");
    l->uChannel1   = GetShaderLocation(sh, "uChannel1");
}

static time_t shader_file_mtime(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) return st.st_mtime;
    return 0;
}

static void ensure_post_rt(LogoRenderer *r, int w, int h) {
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (r->post_rt_w != w || r->post_rt_h != h) {
        if (r->post_rt.id != 0) UnloadRenderTexture(r->post_rt);
        r->post_rt = LoadRenderTexture(w, h);
        SetTextureFilter(r->post_rt.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(r->post_rt.texture, TEXTURE_WRAP_CLAMP);
        r->post_rt_w = w;
        r->post_rt_h = h;
    }
}

static uint64_t fnv1a_hash(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

#ifdef __EMSCRIPTEN__
/* Translate desktop GLSL 330 shaders cleanly to WebGL 2.0 (GLSL ES 3.00) */
static char *glsl_to_es3(const char *src) {
    if (!src) return NULL;
    const char *header =
        "#version 300 es\n"
        "precision highp float;\n"
        "precision highp int;\n"
        "precision highp sampler2D;\n";
    const char *body = src;
    while (*body == ' ' || *body == '\t' || *body == '\r' || *body == '\n') body++;
    if (strncmp(body, "#version", 8) == 0) {
        const char *nl = strchr(body, '\n');
        body = nl ? (nl + 1) : (body + strlen(body));
    }
    size_t hlen = strlen(header);
    size_t blen = strlen(body);
    char *out = (char *)malloc(hlen + blen + 1);
    if (!out) return NULL;
    memcpy(out, header, hlen);
    memcpy(out + hlen, body, blen + 1);
    return out;
}
#endif

static Shader load_shader_compat(const char *vs, const char *fs) {
#ifdef __EMSCRIPTEN__
    char *vs_es = glsl_to_es3(vs);
    char *fs_es = glsl_to_es3(fs);
    Shader sh = LoadShaderFromMemory(vs_es, fs_es);
    free(vs_es);
    free(fs_es);
    return sh;
#else
    return LoadShaderFromMemory(vs, fs);
#endif
}

static char *splice_glsl_section(const char *src, const char *begin_tag,
                                 const char *end_tag, const char *replacement) {
    if (!src) return NULL;
    const char *b = strstr(src, begin_tag);
    const char *e = b ? strstr(b, end_tag) : NULL;
    if (!b || !e || !replacement || !replacement[0]) {
        size_t len = strlen(src);
        char *cp = (char *)malloc(len + 1);
        if (cp) memcpy(cp, src, len + 1);
        return cp;
    }
    const char *after = e + strlen(end_tag);
    size_t pre_len  = (size_t)(b - src);
    size_t rep_len  = strlen(replacement);
    size_t post_len = strlen(after);
    char *out = (char *)malloc(pre_len + rep_len + post_len + 3);
    if (!out) return NULL;
    memcpy(out, src, pre_len);
    memcpy(out + pre_len, replacement, rep_len);
    out[pre_len + rep_len] = '\n';
    memcpy(out + pre_len + rep_len + 1, after, post_len + 1);
    return out;
}

static Shader ensure_3d_shader(LogoRenderer *r, const SceneIR *s, const Locs3D **out_locs) {
    bool has_sdf = (s->sdf_shader_code && s->sdf_shader_code[0]);
    bool has_mat = (s->mat_shader_code && s->mat_shader_code[0]);
    if (!has_sdf && !has_mat) {
        *out_locs = &r->locs_3d;
        return r->sh_3d;
    }

    uint64_t h = 14695981039346656037ULL;
    if (has_sdf) h ^= fnv1a_hash(s->sdf_shader_code);
    h *= 1099511628211ULL;
    if (has_mat) h ^= fnv1a_hash(s->mat_shader_code);

    if (r->sh_3d_custom.id == 0 || r->custom_3d_hash != h) {
        if (r->sh_3d_custom.id != 0) {
            UnloadShader(r->sh_3d_custom);
            r->sh_3d_custom = (Shader){0};
        }
        r->custom_3d_hash = h;
        r->custom_3d_ready = false;

        char *step1 = splice_glsl_section(FRAG_SCENE_3D, "/*__BEGIN_USER_SDF__*/",
                                          "/*__END_USER_SDF__*/",
                                          has_sdf ? s->sdf_shader_code : NULL);
        char *step2 = splice_glsl_section(step1 ? step1 : FRAG_SCENE_3D,
                                          "/*__BEGIN_USER_MAT__*/",
                                          "/*__END_USER_MAT__*/",
                                          has_mat ? s->mat_shader_code : NULL);
        free(step1);
        if (step2) {
            r->sh_3d_custom = load_shader_compat(NULL, step2);
            free(step2);
        }
    }

    if (r->sh_3d_custom.id != 0 && !r->custom_3d_ready) {
#ifdef __EMSCRIPTEN__
        GLint done = 1;
        glGetProgramiv(r->sh_3d_custom.id, GL_COMPLETION_STATUS_KHR, &done);
        while (glGetError() != GL_NO_ERROR) {}
        if (!done) {
            *out_locs = &r->locs_3d;
            return r->sh_3d;
        }
#endif
        if (IsShaderValid(r->sh_3d_custom)) {
            cache_locs_3d(r->sh_3d_custom, &r->locs_3d_custom);
            r->custom_3d_ready = true;
        }
    }

    if (r->custom_3d_ready && IsShaderValid(r->sh_3d_custom)) {
        *out_locs = &r->locs_3d_custom;
        return r->sh_3d_custom;
    }
    *out_locs = &r->locs_3d;
    return r->sh_3d;
}

static void ensure_custom_shader(LogoRenderer *r, const SceneIR *s, double time_sec) {
    if (!s->custom_shader_enabled) return;

    /* Case 1: Inline GLSL source passed via multiline """...""" string */
    if (s->custom_shader_code && s->custom_shader_code[0]) {
        uint64_t h = fnv1a_hash(s->custom_shader_code);
        if (r->custom_is_inline && r->custom_code_hash == h && r->sh_custom.id != 0) return;

        if (r->sh_custom.id != 0) {
            UnloadShader(r->sh_custom);
            r->sh_custom = (Shader){0};
        }
        r->custom_is_inline = true;
        r->custom_code_hash = h;
        r->custom_path[0] = '\0';
        r->sh_custom = load_shader_compat(NULL, s->custom_shader_code);
        if (IsShaderValid(r->sh_custom)) cache_locs_custom(r->sh_custom, &r->locs_custom);
        return;
    }

    /* Case 2: External .fs file path with automatic hot-reload */
    if (!s->custom_shader_path[0]) return;
    bool path_changed = r->custom_is_inline || strcmp(r->custom_path, s->custom_shader_path) != 0;
    bool check_reload = path_changed || (time_sec - r->custom_check_t >= 0.35) || (time_sec < r->custom_check_t);
    if (!check_reload) return;
    r->custom_check_t = time_sec;

    time_t mt = shader_file_mtime(s->custom_shader_path);
    if (!path_changed && mt == r->custom_mtime && r->sh_custom.id != 0) return;

    if (r->sh_custom.id != 0) {
        UnloadShader(r->sh_custom);
        r->sh_custom = (Shader){0};
    }
    r->custom_is_inline = false;
    r->custom_code_hash = 0;
    snprintf(r->custom_path, sizeof(r->custom_path), "%s", s->custom_shader_path);
    r->custom_mtime = mt;
    if (FileExists(s->custom_shader_path)) {
        char *txt = LoadFileText(s->custom_shader_path);
        if (txt) {
            r->sh_custom = load_shader_compat(NULL, txt);
            if (IsShaderValid(r->sh_custom)) cache_locs_custom(r->sh_custom, &r->locs_custom);
            UnloadFileText(txt);
        }
    }
}

static Texture2D make_float_data_tex(int w, int h) {
    Image img = {0};
    img.data = calloc((size_t)w * (size_t)h * 4, sizeof(float));
    img.width = w;
    img.height = h;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R32G32B32A32;
    Texture2D tex = LoadTextureFromImage(img);
    SetTextureFilter(tex, TEXTURE_FILTER_POINT);
    SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
    free(img.data);
    return tex;
}

static void ensure_scene_rt(LogoRenderer *r, int w, int h, bool pixel_filter) {
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (r->scene_rt_w != w || r->scene_rt_h != h) {
        if (r->scene_rt.id != 0) UnloadRenderTexture(r->scene_rt);
        r->scene_rt = LoadRenderTexture(w, h);
        r->scene_rt_w = w;
        r->scene_rt_h = h;
    }
    SetTextureFilter(r->scene_rt.texture, pixel_filter ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(r->scene_rt.texture, TEXTURE_WRAP_CLAMP);
}

static void ensure_prepass_rt(LogoRenderer *r, int w, int h) {
    if (w < 8) w = 8;
    if (h < 8) h = 8;
    if (r->prepass_w != w || r->prepass_h != h) {
        if (r->prepass_rt.id != 0) UnloadRenderTexture(r->prepass_rt);
        r->prepass_rt = LoadRenderTexture(w, h);
        SetTextureFilter(r->prepass_rt.texture, TEXTURE_FILTER_POINT);
        SetTextureWrap(r->prepass_rt.texture, TEXTURE_WRAP_CLAMP);
        r->prepass_w = w;
        r->prepass_h = h;
    }
}

static void ensure_bloom_rts(LogoRenderer *r, int w, int h) {
    int bw = w / 3;
    int bh = h / 3;
    if (bw < 64) bw = 64;
    if (bh < 36) bh = 36;
    if (r->bloom_w != bw || r->bloom_h != bh) {
        if (r->bloom_a.id != 0) UnloadRenderTexture(r->bloom_a);
        if (r->bloom_b.id != 0) UnloadRenderTexture(r->bloom_b);
        r->bloom_a = LoadRenderTexture(bw, bh);
        r->bloom_b = LoadRenderTexture(bw, bh);
        SetTextureFilter(r->bloom_a.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureFilter(r->bloom_b.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(r->bloom_a.texture, TEXTURE_WRAP_CLAMP);
        SetTextureWrap(r->bloom_b.texture, TEXTURE_WRAP_CLAMP);
        r->bloom_w = bw;
        r->bloom_h = bh;
    }
}

/* ---- Inline ASCII Pixel-Art Sprite Palette & Texture / Model Caches ---- */
static Color ascii_pixel_color(char c) {
    switch (c) {
        case 'K': return (Color){18, 12, 28, 255};
        case 'k': return (Color){36, 28, 52, 255};
        case 'W': return (Color){242, 234, 220, 255};
        case 'w': return (Color){188, 178, 166, 255};
        case 'S': return (Color){238, 186, 152, 255};
        case 's': return (Color){188, 132, 102, 255};
        case 'R': return (Color){224, 36, 56, 255};
        case 'r': return (Color){142, 22, 38, 255};
        case 'D': return (Color){96, 16, 30, 255};
        case 'O': return (Color){255, 118, 30, 255};
        case 'o': return (Color){196, 72, 20, 255};
        case 'Y': return (Color){255, 212, 58, 255};
        case 'y': return (Color){198, 146, 36, 255};
        case 'G': return (Color){46, 230, 138, 255};
        case 'g': return (Color){24, 150, 88, 255};
        case 'C': return (Color){56, 189, 248, 255};
        case 'c': return (Color){28, 116, 168, 255};
        case 'B': return (Color){46, 40, 64, 255};
        case 'b': return (Color){28, 24, 42, 255};
        case 'M': return (Color){154, 160, 180, 255};
        case 'm': return (Color){96, 100, 118, 255};
        case 'N': return (Color){118, 76, 46, 255};
        case 'n': return (Color){74, 46, 28, 255};
        case 'P': return (Color){158, 66, 234, 255};
        case 'p': return (Color){96, 36, 148, 255};
        default:  return (Color){0, 0, 0, 0};
    }
}

static Image rasterize_inline_image(const char *art) {
    /* First pass: measure bounding rows/cols (ignoring empty leading/trailing lines) */
    int max_w = 0, h = 0;
    const char *p = art;
    while (*p) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        int len = (int)(p - line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) len--;
        if (len > 0) {
            if (len > max_w) max_w = len;
            h++;
        }
        if (*p == '\n') p++;
    }
    if (max_w <= 0 || h <= 0) return (Image){0};

    Image img = GenImageColor(max_w, h, BLANK);
    int row = 0;
    p = art;
    while (*p && row < h) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        int len = (int)(p - line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) len--;
        if (len > 0) {
            for (int x = 0; x < len; x++) {
                Color c = ascii_pixel_color(line[x]);
                if (c.a > 0) ImageDrawPixel(&img, x, row, c);
            }
            row++;
        }
        if (*p == '\n') p++;
    }
    return img;
}

static Texture2D rasterize_inline_sprite(const char *art) {
    Image img = rasterize_inline_image(art);
    if (!img.data) return (Texture2D){0};
    Texture2D tex = LoadTextureFromImage(img);
    SetTextureFilter(tex, TEXTURE_FILTER_POINT);
    SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
    UnloadImage(img);
    return tex;
}

static const NamedGpuBuffer *find_named_gpu_buffer(const LogoRenderer *r, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < LOGO_MAX_BUFFERS; i++) {
        if (r->named_buffers[i].initialized && r->named_buffers[i].rt.id != 0 &&
            strcmp(r->named_buffers[i].name, name) == 0) {
            return &r->named_buffers[i];
        }
    }
    return NULL;
}

static void update_mat_atlas(LogoRenderer *r, const SceneIR *s) {
    int cnt = s->mat_texture_count;
    if (cnt > SCENE_MAX_MAT_TEXTURES) cnt = SCENE_MAX_MAT_TEXTURES;
    for (int i = 0; i < cnt; i++) {
        const MatTextureDesc *d = &s->mat_textures[i];
        const char *key = (d->inline_art && d->inline_art[0]) ? d->inline_art : d->path;
        if (!key || !key[0]) continue;
        const NamedGpuBuffer *nb = (!d->inline_art) ? find_named_gpu_buffer(r, d->path) : NULL;
        uint64_t h = fnv1a_hash(key);
        if (nb) h ^= ((uint64_t)nb->last_version * 1099511628211ULL);
        if (r->mat_atlas_hashes[i] == h) continue;

        Image img = {0};
        if (d->inline_art && d->inline_art[0]) {
            img = rasterize_inline_image(d->inline_art);
        } else if (nb) {
            img = LoadImageFromTexture(nb->rt.texture);
            if (img.data) ImageFlipVertical(&img);
        } else if (FileExists(d->path)) {
            img = LoadImage(d->path);
        }
        if (!img.data) {
            img = GenImageColor(MAT_ATLAS_TILE, MAT_ATLAS_TILE, WHITE);
        } else {
            ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            if (img.width != MAT_ATLAS_TILE || img.height != MAT_ATLAS_TILE) {
                ImageResizeNN(&img, MAT_ATLAS_TILE, MAT_ATLAS_TILE);
            }
        }
        int col = i % MAT_ATLAS_COLS;
        int row = i / MAT_ATLAS_COLS;
        Rectangle rec = {
            (float)(col * MAT_ATLAS_TILE),
            (float)(row * MAT_ATLAS_TILE),
            (float)MAT_ATLAS_TILE,
            (float)MAT_ATLAS_TILE
        };
        UpdateTextureRec(r->mat_atlas, rec, img.data);
        UnloadImage(img);
        r->mat_atlas_hashes[i] = h;
    }
}

static Texture2D get_sprite_texture(LogoRenderer *r, const PrimSprite *sp, bool *out_flip_v) {
    if (out_flip_v) *out_flip_v = false;
    if (sp->inline_art && sp->inline_art[0]) {
        uint64_t h = fnv1a_hash(sp->inline_art);
        for (int i = 0; i < r->tex_cache_count; i++) {
            if (r->tex_cache[i].inline_hash == h) return r->tex_cache[i].tex;
        }
        if (r->tex_cache_count >= RENDERER_MAX_CACHED_TEXTURES) return (Texture2D){0};
        CachedTexture *slot = &r->tex_cache[r->tex_cache_count++];
        memset(slot, 0, sizeof(*slot));
        slot->inline_hash = h;
        slot->tex = rasterize_inline_sprite(sp->inline_art);
        slot->loaded = (slot->tex.id != 0);
        return slot->tex;
    }
    if (!sp->path[0]) return (Texture2D){0};
    const NamedGpuBuffer *nb = find_named_gpu_buffer(r, sp->path);
    if (nb) {
        if (out_flip_v) *out_flip_v = true;
        return nb->rt.texture;
    }
    for (int i = 0; i < r->tex_cache_count; i++) {
        if (r->tex_cache[i].inline_hash == 0 && strcmp(r->tex_cache[i].path, sp->path) == 0) {
            return r->tex_cache[i].tex;
        }
    }
    if (r->tex_cache_count >= RENDERER_MAX_CACHED_TEXTURES) return (Texture2D){0};
    CachedTexture *slot = &r->tex_cache[r->tex_cache_count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->path, sizeof(slot->path), "%s", sp->path);
    if (FileExists(sp->path)) {
        slot->tex = LoadTexture(sp->path);
        SetTextureFilter(slot->tex, TEXTURE_FILTER_POINT);
        SetTextureWrap(slot->tex, TEXTURE_WRAP_CLAMP);
        slot->loaded = (slot->tex.id != 0);
    }
    return slot->tex;
}

static Model build_model_from_baked(const BakedMeshAsset *a, Shader sh_model) {
    Mesh mesh = {0};
    if (a->vert_count <= 65535) {
        mesh.vertexCount   = a->vert_count;
        mesh.triangleCount = a->tri_count;
        mesh.vertices  = (float *)MemAlloc((unsigned int)(a->vert_count * 3 * sizeof(float)));
        mesh.normals   = (float *)MemAlloc((unsigned int)(a->vert_count * 3 * sizeof(float)));
        mesh.texcoords = (float *)MemAlloc((unsigned int)(a->vert_count * 2 * sizeof(float)));
        mesh.colors    = (unsigned char *)MemAlloc((unsigned int)(a->vert_count * 4));
        mesh.indices   = (unsigned short *)MemAlloc((unsigned int)(a->tri_count * 3 * sizeof(unsigned short)));
        memcpy(mesh.vertices, a->positions, (size_t)a->vert_count * 3 * sizeof(float));
        memcpy(mesh.normals,  a->normals,   (size_t)a->vert_count * 3 * sizeof(float));
        memset(mesh.texcoords, 0, (size_t)a->vert_count * 2 * sizeof(float));
        if (a->colors) memcpy(mesh.colors, a->colors, (size_t)a->vert_count * 4);
        else           memset(mesh.colors, 255, (size_t)a->vert_count * 4);
        for (int i = 0; i < a->tri_count * 3; i++) {
            mesh.indices[i] = (unsigned short)a->indices[i];
        }
    } else {
        int vc = a->tri_count * 3;
        mesh.vertexCount   = vc;
        mesh.triangleCount = a->tri_count;
        mesh.vertices  = (float *)MemAlloc((unsigned int)(vc * 3 * sizeof(float)));
        mesh.normals   = (float *)MemAlloc((unsigned int)(vc * 3 * sizeof(float)));
        mesh.texcoords = (float *)MemAlloc((unsigned int)(vc * 2 * sizeof(float)));
        mesh.colors    = (unsigned char *)MemAlloc((unsigned int)(vc * 4));
        memset(mesh.texcoords, 0, (size_t)vc * 2 * sizeof(float));
        for (int i = 0; i < vc; i++) {
            int idx = a->indices[i];
            memcpy(&mesh.vertices[i * 3], &a->positions[idx * 3], 3 * sizeof(float));
            memcpy(&mesh.normals[i * 3],  &a->normals[idx * 3],   3 * sizeof(float));
            if (a->colors) memcpy(&mesh.colors[i * 4], &a->colors[idx * 4], 4);
            else { mesh.colors[i * 4 + 0] = 255; mesh.colors[i * 4 + 1] = 255; mesh.colors[i * 4 + 2] = 255; mesh.colors[i * 4 + 3] = 255; }
        }
    }
    UploadMesh(&mesh, false);
    Model mod = LoadModelFromMesh(mesh);
    for (int m = 0; m < mod.materialCount; m++) {
        mod.materials[m].shader = sh_model;
    }
    return mod;
}

static Model *get_cached_model(LogoRenderer *r, const SceneIR *s, const char *path) {
    if (!path || !path[0]) return NULL;

    /* 1. Check in-memory baked `mesh "id" [...]` assets first */
    if (s && s->baked_meshes) {
        for (int b = 0; b < s->baked_meshes->count; b++) {
            const BakedMeshAsset *asset = &s->baked_meshes->items[b];
            if (strcmp(asset->name, path) == 0 && asset->vert_count > 0 && asset->tri_count > 0) {
                CachedModel *slot = NULL;
                for (int i = 0; i < r->model_cache_count; i++) {
                    if (r->model_cache[i].is_baked && strcmp(r->model_cache[i].path, path) == 0) {
                        slot = &r->model_cache[i];
                        break;
                    }
                }
                if (!slot) {
                    if (r->model_cache_count >= RENDERER_MAX_CACHED_MODELS) return NULL;
                    slot = &r->model_cache[r->model_cache_count++];
                    memset(slot, 0, sizeof(*slot));
                    snprintf(slot->path, sizeof(slot->path), "%s", path);
                    slot->is_baked = true;
                }
                if (!slot->loaded || slot->baked_version != asset->version) {
                    if (slot->loaded) UnloadModel(slot->model);
                    slot->model = build_model_from_baked(asset, r->sh_model);
                    slot->loaded = (slot->model.meshCount > 0);
                    slot->baked_version = asset->version;
                }
                return slot->loaded ? &slot->model : NULL;
            }
        }
    }

    /* 2. External .obj / .glb file cache */
    for (int i = 0; i < r->model_cache_count; i++) {
        if (!r->model_cache[i].is_baked && strcmp(r->model_cache[i].path, path) == 0) {
            return r->model_cache[i].loaded ? &r->model_cache[i].model : NULL;
        }
    }
    if (r->model_cache_count >= RENDERER_MAX_CACHED_MODELS) return NULL;
    CachedModel *slot = &r->model_cache[r->model_cache_count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->path, sizeof(slot->path), "%s", path);
    if (FileExists(path)) {
        slot->model = LoadModel(path);
        slot->loaded = (slot->model.meshCount > 0);
        if (slot->loaded) {
            for (int m = 0; m < slot->model.materialCount; m++) {
                slot->model.materials[m].shader = r->sh_model;
            }
        }
    }
    return slot->loaded ? &slot->model : NULL;
}

void renderer_init(LogoRenderer *r) {
    memset(r, 0, sizeof(*r));
    r->sh_2d            = load_shader_compat(NULL, FRAG_SCENE_2D);
    r->sh_3d            = load_shader_compat(NULL, FRAG_SCENE_3D);
    r->sh_bloom_extract = load_shader_compat(NULL, FRAG_BLOOM_EXTRACT);
    r->sh_blur          = load_shader_compat(NULL, FRAG_BLUR);
    r->sh_post          = load_shader_compat(NULL, FRAG_POST);
    r->sh_billboard     = load_shader_compat(NULL, FRAG_BILLBOARD_CUTOUT);
    r->sh_model         = load_shader_compat(VERT_MODEL_LIT, FRAG_MODEL_LIT);
    r->sh_shadow        = load_shader_compat(VERT_SHADOW, FRAG_SHADOW);

    cache_locs_2d(r->sh_2d, &r->locs_2d);
    cache_locs_3d(r->sh_3d, &r->locs_3d);
    r->locs_blur.uDir = GetShaderLocation(r->sh_blur, "uDir");
    cache_locs_post(r->sh_post, &r->locs_post);
    cache_locs_model(r->sh_model, &r->locs_model);
    r->locs_shadow.uLightVP = GetShaderLocation(r->sh_shadow, "uLightVP");

    Image white = GenImageColor(1, 1, WHITE);
    r->white_tex = LoadTextureFromImage(white);
    UnloadImage(white);

    r->prim2d_tex = make_float_data_tex(GPU_PRIM2D_TEX_W, SCENE_MAX_2D_PRIMS);
    r->prim3d_tex = make_float_data_tex(16, 1024);
    r->prim2d_buf = (float *)calloc((size_t)SCENE_MAX_2D_PRIMS * GPU_PRIM2D_TEX_W * 4, sizeof(float));
    r->prim3d_buf = (float *)calloc((size_t)1024 * 16 * 4, sizeof(float));

    Image atlas_img = GenImageColor(MAT_ATLAS_COLS * MAT_ATLAS_TILE, MAT_ATLAS_ROWS * MAT_ATLAS_TILE, WHITE);
    r->mat_atlas = LoadTextureFromImage(atlas_img);
    SetTextureFilter(r->mat_atlas, TEXTURE_FILTER_POINT);
    SetTextureWrap(r->mat_atlas, TEXTURE_WRAP_CLAMP);
    UnloadImage(atlas_img);

#ifdef __EMSCRIPTEN__
    r->shadow_rt = LoadRenderTexture(512, 512);
#else
    r->shadow_rt = LoadRenderTexture(1024, 1024);
#endif
    SetTextureFilter(r->shadow_rt.texture, TEXTURE_FILTER_POINT);
    SetTextureWrap(r->shadow_rt.texture, TEXTURE_WRAP_CLAMP);
}

void renderer_shutdown(LogoRenderer *r) {
    UnloadShader(r->sh_2d);
    UnloadShader(r->sh_3d);
    UnloadShader(r->sh_bloom_extract);
    UnloadShader(r->sh_blur);
    UnloadShader(r->sh_post);
    UnloadShader(r->sh_billboard);
    UnloadShader(r->sh_model);
    UnloadShader(r->sh_shadow);
    if (r->sh_3d_custom.id != 0) UnloadShader(r->sh_3d_custom);
    if (r->sh_custom.id != 0) UnloadShader(r->sh_custom);
    for (int i = 0; i < r->tex_cache_count; i++) {
        if (r->tex_cache[i].loaded) UnloadTexture(r->tex_cache[i].tex);
    }
    for (int i = 0; i < r->model_cache_count; i++) {
        if (r->model_cache[i].loaded) UnloadModel(r->model_cache[i].model);
    }
    for (int i = 0; i < LOGO_MAX_BUFFERS; i++) {
        if (r->named_buffers[i].rt.id != 0) UnloadRenderTexture(r->named_buffers[i].rt);
    }
    UnloadTexture(r->white_tex);
    UnloadTexture(r->prim2d_tex);
    UnloadTexture(r->prim3d_tex);
    UnloadTexture(r->mat_atlas);
    if (r->shadow_rt.id != 0) UnloadRenderTexture(r->shadow_rt);
    if (r->prepass_rt.id != 0) UnloadRenderTexture(r->prepass_rt);
    if (r->scene_rt.id != 0) UnloadRenderTexture(r->scene_rt);
    if (r->post_rt.id != 0) UnloadRenderTexture(r->post_rt);
    if (r->bloom_a.id != 0) UnloadRenderTexture(r->bloom_a);
    if (r->bloom_b.id != 0) UnloadRenderTexture(r->bloom_b);
    free(r->prim2d_buf);
    free(r->prim3d_buf);
    memset(r, 0, sizeof(*r));
}

static void upload_prims2d(LogoRenderer *r, const SceneIR *s) {
    int n = s->prim2d_count;
    if (n > SCENE_MAX_2D_PRIMS) n = SCENE_MAX_2D_PRIMS;
    /* Row-per-primitive layout (8 x SCENE_MAX_2D_PRIMS): cols 0..3 hot 64B, cols 4..6 lazy domain/round */
    for (int i = 0; i < n; i++) {
        const Prim2D *p = &s->prims2d[i];
        float *row = r->prim2d_buf + (size_t)i * (GPU_PRIM2D_TEX_W * 4);
        float sx = (p->scale_x > 0.001f) ? p->scale_x : 1.0f;
        float sy = (p->scale_y > 0.001f) ? p->scale_y : 1.0f;
        bool has_dom = (p->op_type < OP3D_GROUP_PUSH) &&
                       (p->round_r > 1e-4f || p->dom_flags != 0 || p->rep_radial >= 2.0f ||
                        p->rep_x > 0.001f || p->rep_y > 0.001f ||
                        fabsf(sx - 1.0f) > 1e-3f || fabsf(sy - 1.0f) > 1e-3f);
        int op_flags = p->op_type + (has_dom ? 16 : 0);

        row[ 0] = (float)p->type; row[ 1] = p->x0; row[ 2] = p->y0; row[ 3] = p->x1;
        row[ 4] = p->y1;          row[ 5] = p->x2; row[ 6] = p->y2; row[ 7] = p->radius;
        row[ 8] = p->r;           row[ 9] = p->g;  row[10] = p->b;  row[11] = p->a;
        row[12] = p->glow;        row[13] = (float)p->blend; row[14] = p->smooth_k; row[15] = (float)op_flags;
        row[16] = p->round_r;     row[17] = p->rep_x;        row[18] = p->rep_y;    row[19] = p->rep_radial;
        row[20] = p->rep_cx;      row[21] = p->rep_cy;       row[22] = p->radial_r; row[23] = (float)p->dom_flags;
        row[24] = sx;             row[25] = sy;              row[26] = 0.0f;        row[27] = 0.0f;
        row[28] = 0.0f;           row[29] = 0.0f;            row[30] = 0.0f;        row[31] = 0.0f;
    }
    if (n > 0) {
        UpdateTextureRec(r->prim2d_tex, (Rectangle){0.0f, 0.0f, (float)GPU_PRIM2D_TEX_W, (float)n}, r->prim2d_buf);
    }
}

#define GPU_PRIM3D_TEX_W   16
#define GPU_MAX_3D_PRIMS   768
#define GPU_POLY_ROW_BASE  768
#define GPU_LIGHT_ROW_BASE 832
#define GPU_MAX_LIGHTS     512

typedef struct {
    int prim_count;
    int emissive_count;
    int has_bounds;
    float bmin[3];
    float bmax[3];
} GpuScene3DInfo;

typedef struct {
    int src_start;
    int src_end;       /* exclusive; single prim has src_end = src_start + 1; group has [push .. pop+1) */
    float bmin[3];
    float bmax[3];
    float cen[3];
    float rad;
    float origin_r;
    bool convex_self;
} BvhUnit;

static bool prim3d_is_convex_shape(int type) {
    return type == PRIM3D_SPHERE || type == PRIM3D_CAPSULE || type == PRIM3D_BOX ||
           type == PRIM3D_CYLINDER || type == PRIM3D_CONE || type == PRIM3D_WEDGE ||
           type == PRIM3D_PRISM || type == PRIM3D_ROUND_CONE;
}

static void write_gpu_prim3d_row(float *buf, int row, const Prim3D *p, float origin_r, bool convex_self) {
    float *base = buf + (size_t)row * GPU_PRIM3D_TEX_W * 4;
    float sx = (p->scale_x > 0.001f) ? p->scale_x : 1.0f;
    float sy = (p->scale_y > 0.001f) ? p->scale_y : 1.0f;
    float sz = (p->scale_z > 0.001f) ? p->scale_z : 1.0f;
    bool is_geom = (p->op_type < OP3D_GROUP_PUSH);
    int mf_bits = (int)(p->dom_flags + 0.5f);
    bool needs_flip = ((mf_bits & 8) != 0) &&
                      (p->type == PRIM3D_EXTRUDE || p->type == PRIM3D_LOFT_SEG ||
                       p->type == PRIM3D_PLANE || p->type == PRIM3D_CUSTOM_SDF ||
                       fabsf(p->twist_k) > 1e-3f || fabsf(p->bend_k) > 1e-3f ||
                       (mf_bits & 7) != 0 || p->rep_radial >= 2.0f);
    bool has_dom = is_geom &&
                   ((mf_bits & 7) != 0 || needs_flip || p->rep_radial >= 2.0f ||
                    p->rep_x > 0.001f || p->rep_y > 0.001f || p->rep_z > 0.001f ||
                    fabsf(sx - 1.0f) > 1e-3f || fabsf(sy - 1.0f) > 1e-3f || fabsf(sz - 1.0f) > 1e-3f);
    bool has_deform = is_geom &&
                      (fabsf(p->round_r) > 1e-4f || fabsf(p->twist_k) > 1e-3f ||
                       fabsf(p->bend_k) > 1e-3f || p->type == PRIM3D_PLANE);
    bool self_skip = convex_self && is_geom && (p->op_type == OP3D_UNION) &&
                     !has_dom && fabsf(p->twist_k) <= 1e-3f && fabsf(p->bend_k) <= 1e-3f &&
                     prim3d_is_convex_shape(p->type);
    int op_flags = p->op_type + (has_dom ? 16 : 0) + (has_deform ? 32 : 0) + (self_skip ? 64 : 0);

    /* Col 0..3 (bytes 0..63 = 1 GPU L1 cache line): hot geometry + bounds */
    base[ 0] = p->px; base[ 1] = p->py; base[ 2] = p->pz; base[ 3] = p->p0;
    base[ 4] = (float)p->type;
    base[ 5] = (float)op_flags;
    base[ 6] = p->smooth_k;
    base[ 7] = (p->op_type == OP3D_GROUP_PUSH || p->op_type == OP3D_BVH_SKIP) ? p->p1 : origin_r;
    base[ 8] = p->fx; base[ 9] = p->fy; base[10] = p->fz; base[11] = p->p1;
    base[12] = p->ux; base[13] = p->uy; base[14] = p->uz; base[15] = p->p2;

    /* Col 4..11: lazy-fetched color, deformation, material & domain params */
    base[16] = p->r;          base[17] = p->g;          base[18] = p->b;          base[19] = (float)p->mat_type;
    base[20] = p->round_r;    base[21] = p->twist_k;    base[22] = p->bend_k;     base[23] = p->extra;
    base[24] = p->metallic;   base[25] = p->tex_slot;   base[26] = p->tex_scale;  base[27] = p->emissive;
    base[28] = p->rep_x;      base[29] = p->rep_y;      base[30] = p->rep_z;      base[31] = p->rep_radial;
    base[32] = p->rep_cx;     base[33] = p->rep_cy;     base[34] = p->rep_cz;     base[35] = p->dom_flags;
    base[36] = sx;            base[37] = sy;            base[38] = sz;            base[39] = p->p3;
    base[40] = p->radial_r;   base[41] = p->custom_id;  base[42] = p->mat_p0;     base[43] = p->mat_p1;
    base[44] = p->mat_param;  base[45] = 0.0f;          base[46] = 0.0f;          base[47] = 0.0f;
}

static void emit_prim_slice_raw(float *buf, int *out_count, int max_out,
                                const SceneIR *s, int start, int end,
                                const float *orig_r_arr, const bool *convex_safe) {
    int open_push[8];
    bool open_has_bound[8];
    int depth = 0;
    for (int i = start; i < end && *out_count < max_out; i++) {
        const Prim3D *p = &s->prims3d[i];
        int row = (*out_count)++;
        if (p->op_type == OP3D_GROUP_PUSH) {
            write_gpu_prim3d_row(buf, row, p, 0.0f, false);
            if (depth < 8) {
                open_push[depth] = row;
                open_has_bound[depth] = (p->p0 > 0.001f);
            }
            depth++;
        } else if (p->op_type == OP3D_GROUP_POP) {
            write_gpu_prim3d_row(buf, row, p, 0.0f, false);
            if (depth > 0) {
                depth--;
                if (depth < 8 && open_has_bound[depth]) {
                    buf[(size_t)open_push[depth] * GPU_PRIM3D_TEX_W * 4 + 7] = (float)row;
                }
            }
        } else {
            write_gpu_prim3d_row(buf, row, p, orig_r_arr[i], convex_safe[i]);
        }
    }
}

static void emit_bvh_union_units(float *buf, int *out_count, int max_out,
                                 const SceneIR *s, BvhUnit *units, int start, int count,
                                 int levels_left, const float *orig_r_arr, const bool *convex_safe) {
    if (count <= 0) return;

    int total_rows = 0;
    float bmin[3] = { 1e9f,  1e9f,  1e9f};
    float bmax[3] = {-1e9f, -1e9f, -1e9f};
    float cmin[3] = { 1e9f,  1e9f,  1e9f};
    float cmax[3] = {-1e9f, -1e9f, -1e9f};
    for (int k = 0; k < count; k++) {
        const BvhUnit *u = &units[start + k];
        total_rows += (u->src_end - u->src_start);
        for (int a = 0; a < 3; a++) {
            if (u->bmin[a] < bmin[a]) bmin[a] = u->bmin[a];
            if (u->bmax[a] > bmax[a]) bmax[a] = u->bmax[a];
            if (u->cen[a]  < cmin[a]) cmin[a] = u->cen[a];
            if (u->cen[a]  > cmax[a]) cmax[a] = u->cen[a];
        }
    }

    /* Zero-stack OP3D_BVH_SKIP node: 1 row, no POP, unlimited tree depth! */
    bool wrap = (count >= 3 && levels_left > 0 && (*out_count + total_rows + 1) <= max_out);
    int skip_row = -1;
    if (wrap) {
        Prim3D skip_op = {0};
        skip_op.type = OP3D_UNION;
        skip_op.op_type = OP3D_BVH_SKIP;
        skip_op.px = 0.5f * (bmin[0] + bmax[0]);
        skip_op.py = 0.5f * (bmin[1] + bmax[1]);
        skip_op.pz = 0.5f * (bmin[2] + bmax[2]);
        float dx = bmax[0] - bmin[0], dy = bmax[1] - bmin[1], dz = bmax[2] - bmin[2];
        skip_op.p0 = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz) + 0.04f;
        skip_row = (*out_count)++;
        write_gpu_prim3d_row(buf, skip_row, &skip_op, 0.0f, false);
    }

    if (wrap && count > 4 && levels_left > 1 && (*out_count + total_rows + 4) <= max_out) {
        float ex = cmax[0] - cmin[0], ey = cmax[1] - cmin[1], ez = cmax[2] - cmin[2];
        int ax = (ex >= ey && ex >= ez) ? 0 : ((ey >= ez) ? 1 : 2);
        for (int i = 1; i < count; i++) {
            BvhUnit key = units[start + i];
            int j = i - 1;
            while (j >= 0 && units[start + j].cen[ax] > key.cen[ax]) {
                units[start + j + 1] = units[start + j];
                j--;
            }
            units[start + j + 1] = key;
        }
        int mid = count / 2;
        emit_bvh_union_units(buf, out_count, max_out, s, units, start, mid, levels_left - 1, orig_r_arr, convex_safe);
        emit_bvh_union_units(buf, out_count, max_out, s, units, start + mid, count - mid, levels_left - 1, orig_r_arr, convex_safe);
    } else {
        for (int k = 0; k < count; k++) {
            const BvhUnit *u = &units[start + k];
            emit_prim_slice_raw(buf, out_count, max_out, s, u->src_start, u->src_end, orig_r_arr, convex_safe);
        }
    }

    if (wrap && skip_row >= 0) {
        buf[(size_t)skip_row * GPU_PRIM3D_TEX_W * 4 + 7] = (float)(*out_count - 1);
    }
}

static GpuScene3DInfo upload_prims3d(LogoRenderer *r, const SceneIR *s) {
    GpuScene3DInfo info = {0};
    info.bmin[0] = info.bmin[1] = info.bmin[2] =  1e9f;
    info.bmax[0] = info.bmax[1] = info.bmax[2] = -1e9f;

    int n = s->prim3d_count;
    if (n > SCENE_MAX_3D_PRIMS) n = SCENE_MAX_3D_PRIMS;

    /* Pass 1: Precompute per-prim bounds, tight scene AABB, convex self-skip safety, and emissive lights */
    static BvhUnit bvh_scratch[SCENE_MAX_3D_PRIMS];
    static BvhUnit bvh_compact[SCENE_MAX_3D_PRIMS];
    static float orig_r_arr[SCENE_MAX_3D_PRIMS];
    static bool bounded_arr[SCENE_MAX_3D_PRIMS];
    static bool convex_safe[SCENE_MAX_3D_PRIMS];
    static float pmin_arr[SCENE_MAX_3D_PRIMS][3];
    static float pmax_arr[SCENE_MAX_3D_PRIMS][3];

    /* Backward pass: track whether a later CARVE / INTERSECT / SHELL modifies the same scope */
    bool scope_carved[16] = {false};
    int bdepth = 0;
    for (int i = n - 1; i >= 0; i--) {
        const Prim3D *p = &s->prims3d[i];
        convex_safe[i] = false;
        if (p->op_type == OP3D_GROUP_POP) {
            if (bdepth < 15) { bdepth++; scope_carved[bdepth] = false; }
        } else if (p->op_type == OP3D_GROUP_PUSH) {
            if (bdepth > 0) bdepth--;
        } else if (p->op_type == OP3D_CARVE || p->op_type == OP3D_SMOOTH_CARVE ||
                   p->op_type == OP3D_INTERSECT || p->op_type == OP3D_SMOOTH_INTERSECT ||
                   p->op_type == OP3D_SHELL) {
            scope_carved[bdepth] = true;
        } else {
            convex_safe[i] = !scope_carved[bdepth];
        }
    }

    bool all_bounded = true;
    bool any_solid = false;
    int em_count = 0;

    for (int i = 0; i < n; i++) {
        const Prim3D *p = &s->prims3d[i];
        orig_r_arr[i] = 0.0f;
        bounded_arr[i] = false;

        if (p->op_type >= OP3D_GROUP_PUSH) continue;

        float orad = 0.0f;
        bool fin = sdf_prim3d_aabb(s, p, pmin_arr[i], pmax_arr[i], &orad);
        bounded_arr[i] = fin;
        orig_r_arr[i] = fin ? orad : 0.0f;

        if (p->op_type != OP3D_CARVE && p->op_type != OP3D_SMOOTH_CARVE && p->op_type != OP3D_PAINT) {
            if (p->type == PRIM3D_PLANE) {
                if (p->op_type != OP3D_INTERSECT && p->op_type != OP3D_SMOOTH_INTERSECT) {
                    all_bounded = false;
                }
            } else if (!fin) {
                all_bounded = false;
            } else {
                float kpad = (p->op_type == OP3D_SMOOTH_UNION) ? fmaxf(p->smooth_k, 0.0f) : 0.0f;
                for (int a = 0; a < 3; a++) {
                    if (pmin_arr[i][a] - kpad < info.bmin[a]) info.bmin[a] = pmin_arr[i][a] - kpad;
                    if (pmax_arr[i][a] + kpad > info.bmax[a]) info.bmax[a] = pmax_arr[i][a] + kpad;
                }
                any_solid = true;
            }
        }

        if (p->op_type != OP3D_CARVE && p->op_type != OP3D_SMOOTH_CARVE) {
            float em_str = (p->mat_type == MAT3D_EMISSIVE)
                ? fmaxf(p->mat_param, 1.0f)
                : ((p->mat_type == MAT3D_SURFACE && p->emissive > 0.4f) ? p->emissive : 0.0f);
            if (em_str > 0.01f && em_count < GPU_MAX_LIGHTS) {
                int lrow = GPU_LIGHT_ROW_BASE + (em_count >> 3);
                int lcol = (em_count & 7) * 2;
                float *lp = r->prim3d_buf + ((size_t)lrow * GPU_PRIM3D_TEX_W + (size_t)lcol) * 4;
                lp[0] = p->px; lp[1] = p->py; lp[2] = p->pz; lp[3] = em_str;
                lp[4] = p->r;  lp[5] = p->g;  lp[6] = p->b;  lp[7] = 0.0f;
                em_count++;
            }
        }
    }

    if (all_bounded && any_solid) {
        info.has_bounds = 1;
        for (int a = 0; a < 3; a++) {
            info.bmin[a] -= 0.18f;
            info.bmax[a] += 0.18f;
        }
    } else if (n == 0) {
        info.has_bounds = 1;
        info.bmin[0] = info.bmin[1] = info.bmin[2] =  1.0f;
        info.bmax[0] = info.bmax[1] = info.bmax[2] = -1.0f;
    }

    /* Pass 2: Emit GPU primitive rows with zero-stack CPU BVH clustering over top-level UNION units
     * (clusters BOTH individual bounded OP3D_UNION primitives AND bounded solid[...] blocks!) */
    int out_count = 0;
    int group_depth = 0;
    int open_push_rows[8];
    bool open_push_has_bound[8];

    for (int i = 0; i < n && out_count < GPU_MAX_3D_PRIMS; i++) {
        const Prim3D *p = &s->prims3d[i];

        /* At depth 0, gather maximal contiguous run of bounded UNION units (single prims OR solid blocks) */
        if (group_depth == 0) {
            int j = i;
            int ucount = 0;
            while (j < n && ucount < SCENE_MAX_3D_PRIMS) {
                const Prim3D *q = &s->prims3d[j];
                if (q->op_type == OP3D_UNION && bounded_arr[j]) {
                    BvhUnit *u = &bvh_scratch[ucount++];
                    u->src_start = j;
                    u->src_end = j + 1;
                    u->origin_r = orig_r_arr[j];
                    u->convex_self = convex_safe[j];
                    for (int a = 0; a < 3; a++) {
                        u->bmin[a] = pmin_arr[j][a];
                        u->bmax[a] = pmax_arr[j][a];
                        u->cen[a]  = 0.5f * (pmin_arr[j][a] + pmax_arr[j][a]);
                    }
                    float dx = u->bmax[0] - u->bmin[0], dy = u->bmax[1] - u->bmin[1], dz = u->bmax[2] - u->bmin[2];
                    u->rad = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
                    j++;
                } else if (q->op_type == OP3D_GROUP_PUSH && q->type == OP3D_UNION && q->p0 > 0.001f) {
                    int pop_i = (int)(q->p1 + 0.5f);
                    if (pop_i <= j || pop_i >= n || s->prims3d[pop_i].op_type != OP3D_GROUP_POP) break;
                    /* Compute tight AABB of this solid block from its inner primitives */
                    float gmin[3] = { 1e9f,  1e9f,  1e9f};
                    float gmax[3] = {-1e9f, -1e9f, -1e9f};
                    bool gany = false;
                    for (int k = j + 1; k < pop_i; k++) {
                        if (bounded_arr[k] && s->prims3d[k].op_type != OP3D_CARVE &&
                            s->prims3d[k].op_type != OP3D_SMOOTH_CARVE && s->prims3d[k].op_type != OP3D_PAINT) {
                            for (int a = 0; a < 3; a++) {
                                if (pmin_arr[k][a] < gmin[a]) gmin[a] = pmin_arr[k][a];
                                if (pmax_arr[k][a] > gmax[a]) gmax[a] = pmax_arr[k][a];
                            }
                            gany = true;
                        }
                    }
                    BvhUnit *u = &bvh_scratch[ucount++];
                    u->src_start = j;
                    u->src_end = pop_i + 1;
                    u->origin_r = 0.0f;
                    u->convex_self = false;
                    if (gany) {
                        for (int a = 0; a < 3; a++) {
                            u->bmin[a] = gmin[a];
                            u->bmax[a] = gmax[a];
                            u->cen[a]  = 0.5f * (gmin[a] + gmax[a]);
                        }
                        float dx = gmax[0] - gmin[0], dy = gmax[1] - gmin[1], dz = gmax[2] - gmin[2];
                        u->rad = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
                    } else {
                        u->bmin[0] = q->px - q->p0; u->bmax[0] = q->px + q->p0;
                        u->bmin[1] = q->py - q->p0; u->bmax[1] = q->py + q->p0;
                        u->bmin[2] = q->pz - q->p0; u->bmax[2] = q->pz + q->p0;
                        u->cen[0] = q->px; u->cen[1] = q->py; u->cen[2] = q->pz;
                        u->rad = q->p0;
                    }
                    j = pop_i + 1;
                } else {
                    break;
                }
            }

            if (ucount >= 5) {
                /* Compute overall run radius; keep huge backdrop shapes (e.g. arena floor) first outside the BVH! */
                float rmin[3] = { 1e9f,  1e9f,  1e9f};
                float rmax[3] = {-1e9f, -1e9f, -1e9f};
                for (int k = 0; k < ucount; k++) {
                    for (int a = 0; a < 3; a++) {
                        if (bvh_scratch[k].bmin[a] < rmin[a]) rmin[a] = bvh_scratch[k].bmin[a];
                        if (bvh_scratch[k].bmax[a] > rmax[a]) rmax[a] = bvh_scratch[k].bmax[a];
                    }
                }
                float rdx = rmax[0] - rmin[0], rdy = rmax[1] - rmin[1], rdz = rmax[2] - rmin[2];
                float run_rad = 0.5f * sqrtf(rdx * rdx + rdy * rdy + rdz * rdz);

                int compact_cnt = 0;
                int remain_after = n - j;
                int budget = GPU_MAX_3D_PRIMS - remain_after;
                for (int k = 0; k < ucount; k++) {
                    if (bvh_scratch[k].rad > run_rad * 0.55f) {
                        emit_prim_slice_raw(r->prim3d_buf, &out_count, budget, s,
                                            bvh_scratch[k].src_start, bvh_scratch[k].src_end,
                                            orig_r_arr, convex_safe);
                    } else {
                        bvh_compact[compact_cnt++] = bvh_scratch[k];
                    }
                }
                if (compact_cnt > 0) {
                    emit_bvh_union_units(r->prim3d_buf, &out_count, budget, s,
                                         bvh_compact, 0, compact_cnt, 4, orig_r_arr, convex_safe);
                }
                i = j - 1;
                continue;
            }
        }

        if (p->op_type == OP3D_GROUP_PUSH) {
            int row = out_count++;
            write_gpu_prim3d_row(r->prim3d_buf, row, p, 0.0f, false);
            if (group_depth < 8) {
                open_push_rows[group_depth] = row;
                open_push_has_bound[group_depth] = (p->p0 > 0.001f);
            }
            group_depth++;
            continue;
        }
        if (p->op_type == OP3D_GROUP_POP) {
            int pop_row = out_count++;
            write_gpu_prim3d_row(r->prim3d_buf, pop_row, p, 0.0f, false);
            if (group_depth > 0) {
                group_depth--;
                if (group_depth < 8 && open_push_has_bound[group_depth]) {
                    r->prim3d_buf[(size_t)open_push_rows[group_depth] * GPU_PRIM3D_TEX_W * 4 + 7] = (float)pop_row;
                }
            }
            continue;
        }
        if (p->op_type == OP3D_SHELL) {
            write_gpu_prim3d_row(r->prim3d_buf, out_count++, p, 0.0f, false);
            continue;
        }

        write_gpu_prim3d_row(r->prim3d_buf, out_count++, p, orig_r_arr[i], convex_safe[i]);
    }

    /* Upload ONLY active primitive rows (e.g. 12KB instead of 256KB!) */
    if (out_count > 0) {
        UpdateTextureRec(r->prim3d_tex,
                         (Rectangle){0.0f, 0.0f, (float)GPU_PRIM3D_TEX_W, (float)out_count},
                         r->prim3d_buf);
    }

    /* Upload 2D profile vertices into rows GPU_POLY_ROW_BASE.. (32 vec2s per row) */
    int pcnt = s->poly_pt_count;
    if (pcnt > SCENE_MAX_POLY_PTS) pcnt = SCENE_MAX_POLY_PTS;
    if (pcnt > 0) {
        float *poly_base = r->prim3d_buf + (size_t)GPU_POLY_ROW_BASE * GPU_PRIM3D_TEX_W * 4;
        for (int k = 0; k < pcnt; k++) {
            poly_base[k * 2 + 0] = s->poly_pts[k * 2 + 0];
            poly_base[k * 2 + 1] = s->poly_pts[k * 2 + 1];
        }
        int poly_rows = (pcnt + 31) / 32;
        UpdateTextureRec(r->prim3d_tex,
                         (Rectangle){0.0f, (float)GPU_POLY_ROW_BASE, (float)GPU_PRIM3D_TEX_W, (float)poly_rows},
                         poly_base);
    }

    /* Upload compact emissive light table into rows GPU_LIGHT_ROW_BASE.. */
    if (em_count > 0) {
        int em_rows = (em_count + 7) / 8;
        float *light_base = r->prim3d_buf + (size_t)GPU_LIGHT_ROW_BASE * GPU_PRIM3D_TEX_W * 4;
        UpdateTextureRec(r->prim3d_tex,
                         (Rectangle){0.0f, (float)GPU_LIGHT_ROW_BASE, (float)GPU_PRIM3D_TEX_W, (float)em_rows},
                         light_base);
    }

    info.prim_count = out_count;
    info.emissive_count = em_count;
    return info;
}

static void project_2d_point(const SceneIR *s, int target_w, int target_h,
                             float wx, float wy, float *out_sx, float *out_sy) {
    float zoom = fmaxf(s->cam2d_zoom, 0.05f);
    float r = s->cam2d_rot * DEG2RAD;
    float cs = cosf(r), sn = sinf(r);
    if (s->mode == RENDER_MODE_RETRO) {
        float cx = s->cam2d_has_pos ? s->cam2d_x : ((float)target_w * 0.5f);
        float cy = s->cam2d_has_pos ? s->cam2d_y : ((float)target_h * 0.5f);
        float dx = wx - cx, dy = wy - cy;
        float qx =  dx * cs + dy * sn;
        float qy = -dx * sn + dy * cs;
        *out_sx = (float)target_w * 0.5f + qx * zoom;
        *out_sy = (float)target_h * 0.5f + qy * zoom;
    } else {
        float dx = wx - s->cam2d_x, dy = wy - s->cam2d_y;
        float qx = dx * cs - dy * sn;
        float qy = dx * sn + dy * cs;
        *out_sx = (float)target_w * 0.5f + qx * zoom;
        *out_sy = (float)target_h * 0.5f - qy * zoom;
    }
}

static void draw_scene_texts(const SceneIR *s, int target_w, int target_h,
                             int screen_w, int screen_h, const Camera3D *opt_cam) {
    if (s->text_count <= 0) return;
    float scale_x = (s->mode == RENDER_MODE_RETRO) ? 1.0f : ((float)target_w / fmaxf((float)screen_w, 1.0f));
    float scale_y = (s->mode == RENDER_MODE_RETRO) ? 1.0f : ((float)target_h / fmaxf((float)screen_h, 1.0f));
    float zoom = fmaxf(s->cam2d_zoom, 0.05f);

    for (int i = 0; i < s->text_count; i++) {
        const PrimText *pt = &s->texts[i];
        if (!pt->text[0]) continue;
        float sx = 0.0f, sy = 0.0f;
        float fsz = pt->size * scale_y;
        if (pt->screen_space) {
            sx = pt->x * scale_x;
            sy = pt->y * scale_y;
        } else if (s->mode == RENDER_MODE_3D && opt_cam) {
            Vector3 wp = {pt->x, pt->y, pt->z};
            Vector3 cfwd = Vector3Normalize(Vector3Subtract(opt_cam->target, opt_cam->position));
            if (Vector3DotProduct(Vector3Subtract(wp, opt_cam->position), cfwd) <= 0.05f) continue;
            Vector2 sp2 = GetWorldToScreenEx(wp, *opt_cam, target_w, target_h);
            sx = sp2.x;
            sy = sp2.y;
        } else {
            float wx = (s->mode == RENDER_MODE_2D) ? (pt->x * scale_x) : pt->x;
            float wy = (s->mode == RENDER_MODE_2D) ? (pt->y * scale_y) : pt->y;
            if (s->mode == RENDER_MODE_2D) {
                /* Keep world units exact and scale resulting screen offset */
                float raw_sx, raw_sy;
                project_2d_point(s, screen_w, screen_h, pt->x, pt->y, &raw_sx, &raw_sy);
                sx = raw_sx * scale_x;
                sy = raw_sy * scale_y;
            } else {
                project_2d_point(s, target_w, target_h, wx, wy, &sx, &sy);
            }
            fsz *= zoom;
        }

        int isz = (int)(fsz + 0.5f);
        if (isz < 6) isz = 6;
        int tw = MeasureText(pt->text, isz);
        if (pt->align == 1) sx -= (float)tw * 0.5f;
        else if (pt->align == 2) sx -= (float)tw;
        float draw_y = pt->screen_space ? sy : (sy - (float)isz * 0.5f);
        Color col = {
            (unsigned char)(fminf(fmaxf(pt->r, 0.0f), 1.0f) * 255.0f),
            (unsigned char)(fminf(fmaxf(pt->g, 0.0f), 1.0f) * 255.0f),
            (unsigned char)(fminf(fmaxf(pt->b, 0.0f), 1.0f) * 255.0f),
            (unsigned char)(fminf(fmaxf(pt->a, 0.0f), 1.0f) * 255.0f)
        };
        DrawText(pt->text, (int)(sx + 0.5f), (int)(draw_y + 0.5f), isz, col);
    }
}

void renderer_draw(LogoRenderer *r, const SceneIR *s, int screen_w, int screen_h, double time_sec) {
    renderer_draw_to(r, s, screen_w, screen_h, time_sec, NULL);
}

void renderer_draw_to(LogoRenderer *r, const SceneIR *s, int screen_w, int screen_h, double time_sec, const RenderTexture2D *target) {
    /* ---- Pass 0: Render Any Active Offscreen `buffer("id") [...]` FBOs First ---- */
    if (!r->in_buffer_pass && s->buffers) {
        r->in_buffer_pass = true;
        for (int i = 0; i < s->buffers->count && i < LOGO_MAX_BUFFERS; i++) {
            const BufferPass *bp = &s->buffers->items[i];
            if (bp->version == 0 || !bp->scene || !bp->name[0]) continue;
            NamedGpuBuffer *nb = &r->named_buffers[i];
            bool recreated = false;
            if (nb->rt.id == 0 || nb->w != bp->width || nb->h != bp->height || strcmp(nb->name, bp->name) != 0) {
                if (nb->rt.id != 0) UnloadRenderTexture(nb->rt);
                nb->rt = LoadRenderTexture(bp->width, bp->height);
                bool pix = (bp->scene->mode == RENDER_MODE_RETRO || bp->scene->retro_fx_enabled);
                SetTextureFilter(nb->rt.texture, pix ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
                SetTextureWrap(nb->rt.texture, TEXTURE_WRAP_CLAMP);
                nb->w = bp->width;
                nb->h = bp->height;
                snprintf(nb->name, sizeof(nb->name), "%s", bp->name);
                nb->initialized = false;
                nb->last_version = 0;
                recreated = true;
            }
            if (!recreated && nb->initialized && nb->last_version == bp->version) continue;
            if (recreated || !nb->initialized || bp->clear) {
                Color bgc = {
                    (unsigned char)(fminf(fmaxf(bp->scene->clear_r, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(bp->scene->clear_g, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(bp->scene->clear_b, 0.0f), 1.0f) * 255.0f),
                    255
                };
                BeginTextureMode(nb->rt);
                    ClearBackground(bgc);
                EndTextureMode();
                r->transparent_bg = false;
            } else {
                r->transparent_bg = true;
            }
            renderer_draw_to(r, bp->scene, bp->width, bp->height, time_sec, &nb->rt);
            nb->initialized = true;
            nb->last_version = bp->version;
            r->transparent_bg = false;
        }
        r->in_buffer_pass = false;
    }

    /* Decide internal render target resolution */
    int target_w = screen_w;
    int target_h = screen_h;
    bool pixel_art = false;

    if (s->mode == RENDER_MODE_RETRO || s->retro_fx_enabled) {
        target_w = s->retro_w;
        target_h = s->retro_h;
        pixel_art = true;
    } else if (s->custom_res_w > 0 && s->custom_res_h > 0) {
        target_w = s->custom_res_w;
        target_h = s->custom_res_h;
    } else if (s->res_scale > 0.01f) {
        target_w = (int)((float)screen_w * s->res_scale + 0.5f);
        target_h = (int)((float)screen_h * s->res_scale + 0.5f);
    } else if (s->mode == RENDER_MODE_3D) {
        /* Crisp 3D raymarching resolution (keeps 60+ FPS smoothly on integrated GPUs & WebGL 2.0) */
#ifdef __EMSCRIPTEN__
        target_w = (screen_w > 640) ? 640 : screen_w;
        target_h = (screen_h > 360) ? 360 : screen_h;
#else
        target_w = (screen_w > 960) ? 960 : screen_w;
        target_h = (screen_h > 540) ? 540 : screen_h;
#endif
    }

    ensure_scene_rt(r, target_w, target_h, pixel_art);
    if (s->bloom_enabled) ensure_bloom_rts(r, screen_w, screen_h);

    /* ---- Pass 1: Render Scene via Hidden 2D/Retro or 3D SDF Shader ---- */
    if (s->mode == RENDER_MODE_3D) {
        GpuScene3DInfo g3d = upload_prims3d(r, s);
        update_mat_atlas(r, s);
        float res[2] = {(float)target_w, (float)target_h};
        int shadows = s->light_shadows ? 1 : 0;
        int fog_en  = s->fog_enabled ? 1 : 0;

        Camera3D cam = {0};
        cam.position   = (Vector3){s->cam_pos[0], s->cam_pos[1], s->cam_pos[2]};
        cam.target     = (Vector3){s->cam_look[0], s->cam_look[1], s->cam_look[2]};
        cam.up         = (Vector3){0.0f, 1.0f, 0.0f};
        cam.fovy       = s->cam_fov;
        cam.projection = CAMERA_PERSPECTIVE;

        float aspect = (float)target_w / (float)(target_h > 0 ? target_h : 1);
        Matrix matView = MatrixLookAt(cam.position, cam.target, cam.up);
        Matrix matProj = MatrixPerspective(cam.fovy * DEG2RAD, aspect,
                                           (float)rlGetCullDistanceNear(),
                                           (float)rlGetCullDistanceFar());
        Matrix matVP   = MatrixMultiply(matView, matProj);

        /* Pass 1A: Shared Directional Shadow Map for baked mesh / .obj / .glb models (cached when static!) */
        int has_shadow_map = (s->light_shadows && s->model_count > 0 &&
                              IsShaderValid(r->sh_shadow) && r->shadow_rt.id != 0) ? 1 : 0;
        Matrix matLightVP = MatrixIdentity();
        if (has_shadow_map) {
            Vector3 ldir = Vector3Normalize((Vector3){-s->light_dir[0], -s->light_dir[1], -s->light_dir[2]});
            Vector3 ltarget = {s->cam_look[0], s->cam_look[1], s->cam_look[2]};
            Vector3 lpos = Vector3Add(ltarget, Vector3Scale(ldir, 28.0f));
            Vector3 lup = (fabsf(ldir.y) > 0.95f) ? (Vector3){0.0f, 0.0f, 1.0f} : (Vector3){0.0f, 1.0f, 0.0f};
            Matrix lView = MatrixLookAt(lpos, ltarget, lup);
            Matrix lProj = MatrixOrtho(-16.0, 16.0, -16.0, 16.0, 1.0, 64.0);
            matLightVP = MatrixMultiply(lView, lProj);

            uint64_t sh_hash = 14695981039346656037ULL;
            sh_hash = fnv1a_bytes_r(&matLightVP, sizeof(matLightVP), sh_hash);
            sh_hash = fnv1a_bytes_r(&s->model_count, sizeof(s->model_count), sh_hash);
            for (int i = 0; i < s->model_count; i++) {
                const PrimModel *md = &s->models[i];
                sh_hash = fnv1a_bytes_r(md->path, strlen(md->path) + 1, sh_hash);
                sh_hash = fnv1a_bytes_r(&md->px, 10 * sizeof(float), sh_hash);
                sh_hash = fnv1a_bytes_r(&md->wireframe, sizeof(bool), sh_hash);
                sh_hash = fnv1a_bytes_r(&md->mirror_x, sizeof(bool), sh_hash);
                if (s->baked_meshes) {
                    for (int b = 0; b < s->baked_meshes->count; b++) {
                        if (strcmp(s->baked_meshes->items[b].name, md->path) == 0) {
                            sh_hash = fnv1a_bytes_r(&s->baked_meshes->items[b].version, sizeof(uint32_t), sh_hash);
                            break;
                        }
                    }
                }
            }

            if (!r->shadow_map_valid || r->shadow_map_hash != sh_hash) {
                Camera3D lcam = {0};
                lcam.position = lpos;
                lcam.target   = ltarget;
                lcam.up       = lup;
                lcam.fovy     = 32.0f;
                lcam.projection = CAMERA_ORTHOGRAPHIC;

                SetShaderValueMatrix(r->sh_shadow, r->locs_shadow.uLightVP, matLightVP);
                BeginTextureMode(r->shadow_rt);
                    ClearBackground(WHITE);
                    rlEnableDepthTest();
                    rlEnableDepthMask();
                    rlDisableBackfaceCulling();
                    BeginMode3D(lcam);
                        for (int i = 0; i < s->model_count; i++) {
                            const PrimModel *md = &s->models[i];
                            if (md->wireframe) continue;
                            Model *m = get_cached_model(r, s, md->path);
                            if (!m) continue;
                            Vector3 up  = {md->ux, md->uy, md->uz};
                            Vector3 fwd = {md->fx, md->fy, md->fz};
                            Vector3 rgt = Vector3Normalize(Vector3CrossProduct(up, fwd));
                            if (md->mirror_x) rgt = Vector3Negate(rgt);
                            Matrix rot = {
                                rgt.x, up.x, fwd.x, 0.0f,
                                rgt.y, up.y, fwd.y, 0.0f,
                                rgt.z, up.z, fwd.z, 0.0f,
                                0.0f,  0.0f, 0.0f,  1.0f
                            };
                            m->transform = rot;
                            for (int mm = 0; mm < m->materialCount; mm++) m->materials[mm].shader = r->sh_shadow;
                            DrawModel(*m, (Vector3){md->px, md->py, md->pz}, md->scale, WHITE);
                            for (int mm = 0; mm < m->materialCount; mm++) m->materials[mm].shader = r->sh_model;
                        }
                        rlDrawRenderBatchActive();
                    EndMode3D();
                    rlEnableBackfaceCulling();
                    rlDisableDepthTest();
                EndTextureMode();
                r->shadow_map_hash = sh_hash;
                r->shadow_map_valid = true;
            }
        }

        const Locs3D *l3 = &r->locs_3d;
        Shader sh3d = ensure_3d_shader(r, s, &l3);
        float time_f = (float)time_sec;
        float shadow_texel = (r->shadow_rt.texture.width > 0) ? (1.0f / (float)r->shadow_rt.texture.width) : (1.0f / 1024.0f);
        SetShaderValue(sh3d, l3->uPrimCount, &g3d.prim_count, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uEmissiveCount, &g3d.emissive_count, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uHasBounds, &g3d.has_bounds, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uBoundsMin, g3d.bmin, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uBoundsMax, g3d.bmax, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uResolution, res, SHADER_UNIFORM_VEC2);
        SetShaderValue(sh3d, l3->uTime, &time_f, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, l3->uCamPos, s->cam_pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uCamLook, s->cam_look, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uCamFov, &s->cam_fov, SHADER_UNIFORM_FLOAT);
        SetShaderValueMatrix(sh3d, l3->uViewProj, matVP);
        SetShaderValueMatrix(sh3d, l3->uLightVP, matLightVP);
        SetShaderValue(sh3d, l3->uHasShadowMap, &has_shadow_map, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uShadowTexel, &shadow_texel, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, l3->uSkyTop, s->sky_top, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uSkyBot, s->sky_bot, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uLightDir, s->light_dir, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uLightColor, s->light_color, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uShadows, &shadows, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uFogEnabled, &fog_en, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uFogColor, s->fog_color, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, l3->uFogNear, &s->fog_near, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, l3->uFogFar, &s->fog_far, SHADER_UNIFORM_FLOAT);

        /* Pass 1B: Quarter-Res Conservative Cone Pre-Pass (16x fewer pixels -> seeds full-res t & culls sky!) */
        bool use_prepass = (target_w >= 320 && g3d.prim_count >= 4);
        int pre_w = (target_w + 3) / 4;
        int pre_h = (target_h + 3) / 4;
        float pre_sz[2] = {(float)pre_w, (float)pre_h};
        if (use_prepass) {
            ensure_prepass_rt(r, pre_w, pre_h);
            int is_pre = 1, no_use = 0;
            SetShaderValue(sh3d, l3->uPrepass, &is_pre, SHADER_UNIFORM_INT);
            SetShaderValue(sh3d, l3->uUsePrepass, &no_use, SHADER_UNIFORM_INT);
            SetShaderValue(sh3d, l3->uPrepassSize, pre_sz, SHADER_UNIFORM_VEC2);
            BeginTextureMode(r->prepass_rt);
                BeginShaderMode(sh3d);
                    int slot_prims = 1;
                    rlActiveTextureSlot(slot_prims);
                    rlEnableTexture(r->prim3d_tex.id);
                    SetShaderValue(sh3d, l3->uPrims, &slot_prims, SHADER_UNIFORM_INT);
                    rlActiveTextureSlot(0);
                    DrawTexturePro(r->white_tex,
                                   (Rectangle){0, 0, 1, 1},
                                   (Rectangle){0, 0, (float)pre_w, (float)pre_h},
                                   (Vector2){0, 0}, 0.0f, WHITE);
                    rlDrawRenderBatchActive();
                    rlActiveTextureSlot(slot_prims);
                    rlDisableTexture();
                    rlActiveTextureSlot(0);
                EndShaderMode();
            EndTextureMode();
        }

        int is_pre = 0;
        int do_use = use_prepass ? 1 : 0;
        SetShaderValue(sh3d, l3->uPrepass, &is_pre, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uUsePrepass, &do_use, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, l3->uPrepassSize, pre_sz, SHADER_UNIFORM_VEC2);

        BeginTextureMode(r->scene_rt);
            ClearBackground(BLACK);
            rlEnableDepthTest();
            rlEnableDepthMask();
            BeginShaderMode(sh3d);
                int slot_prims   = 1;
                int slot_atlas   = 2;
                int slot_shadow  = 3;
                int slot_prepass = 4;
                rlActiveTextureSlot(slot_prims);
                rlEnableTexture(r->prim3d_tex.id);
                SetShaderValue(sh3d, l3->uPrims, &slot_prims, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(slot_atlas);
                rlEnableTexture(r->mat_atlas.id);
                SetShaderValue(sh3d, l3->uMatAtlas, &slot_atlas, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(slot_shadow);
                rlEnableTexture(has_shadow_map ? r->shadow_rt.texture.id : r->white_tex.id);
                SetShaderValue(sh3d, l3->uShadowMap, &slot_shadow, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(slot_prepass);
                rlEnableTexture(use_prepass ? r->prepass_rt.texture.id : r->white_tex.id);
                SetShaderValue(sh3d, l3->uPrepassTex, &slot_prepass, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(0);
                DrawTexturePro(r->white_tex,
                               (Rectangle){0, 0, 1, 1},
                               (Rectangle){0, 0, (float)target_w, (float)target_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
                rlDrawRenderBatchActive();
                rlActiveTextureSlot(slot_prepass);
                rlDisableTexture();
                rlActiveTextureSlot(slot_shadow);
                rlDisableTexture();
                rlActiveTextureSlot(slot_atlas);
                rlDisableTexture();
                rlActiveTextureSlot(slot_prims);
                rlDisableTexture();
                rlActiveTextureSlot(0);
            EndShaderMode();

            /* Depth-composited raylib 3D pass: .obj/.glb/baked models + 2.5D billboard sprites! */
            if (s->model_count > 0 || s->sprite_count > 0) {
                int slot_msh = 4;
                SetShaderValue(r->sh_model, r->locs_model.uLightDir, s->light_dir, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, r->locs_model.uLightColor, s->light_color, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, r->locs_model.uSkyTop, s->sky_top, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, r->locs_model.uSkyBot, s->sky_bot, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, r->locs_model.uCamPos, s->cam_pos, SHADER_UNIFORM_VEC3);
                SetShaderValueMatrix(r->sh_model, r->locs_model.uLightVP, matLightVP);
                SetShaderValue(r->sh_model, r->locs_model.uHasShadowMap, &has_shadow_map, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, r->locs_model.uShadowTexel, &shadow_texel, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, r->locs_model.uShadows, &shadows, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, r->locs_model.uFogEnabled, &fog_en, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, r->locs_model.uFogColor, s->fog_color, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, r->locs_model.uFogNear, &s->fog_near, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, r->locs_model.uFogFar, &s->fog_far, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, r->locs_model.uShadowMap, &slot_msh, SHADER_UNIFORM_INT);

                rlActiveTextureSlot(slot_msh);
                rlEnableTexture(has_shadow_map ? r->shadow_rt.texture.id : r->white_tex.id);
                rlActiveTextureSlot(0);

                BeginMode3D(cam);
                    for (int i = 0; i < s->model_count; i++) {
                        const PrimModel *md = &s->models[i];
                        Model *m = get_cached_model(r, s, md->path);
                        if (!m) continue;
                        Vector3 up  = {md->ux, md->uy, md->uz};
                        Vector3 fwd = {md->fx, md->fy, md->fz};
                        Vector3 rgt = Vector3Normalize(Vector3CrossProduct(up, fwd));
                        if (md->mirror_x) rgt = Vector3Negate(rgt);
                        Matrix rot = {
                            rgt.x, up.x, fwd.x, 0.0f,
                            rgt.y, up.y, fwd.y, 0.0f,
                            rgt.z, up.z, fwd.z, 0.0f,
                            0.0f,  0.0f, 0.0f,  1.0f
                        };
                        m->transform = rot;
                        Color tint = {
                            (unsigned char)(fminf(fmaxf(md->r, 0.0f), 1.0f) * 255.0f),
                            (unsigned char)(fminf(fmaxf(md->g, 0.0f), 1.0f) * 255.0f),
                            (unsigned char)(fminf(fmaxf(md->b, 0.0f), 1.0f) * 255.0f),
                            (unsigned char)(fminf(fmaxf(md->a, 0.0f), 1.0f) * 255.0f)
                        };
                        Vector3 pos = {md->px, md->py, md->pz};
                        if (md->mirror_x) {
                            rlDrawRenderBatchActive();
                            rlDisableBackfaceCulling();
                        }
                        if (md->wireframe) DrawModelWires(*m, pos, md->scale, tint);
                        else               DrawModel(*m, pos, md->scale, tint);
                        if (md->mirror_x) {
                            rlDrawRenderBatchActive();
                            rlEnableBackfaceCulling();
                        }
                    }
                    rlDrawRenderBatchActive();
                    rlActiveTextureSlot(slot_msh);
                    rlDisableTexture();
                    rlActiveTextureSlot(0);

                    if (s->sprite_count > 0) {
                        rlDisableBackfaceCulling();
                        BeginShaderMode(r->sh_billboard);
                        for (int i = 0; i < s->sprite_count; i++) {
                            const PrimSprite *sp = &s->sprites[i];
                            bool flip_v = false;
                            Texture2D tex = get_sprite_texture(r, sp, &flip_v);
                            if (tex.id == 0) continue;
                            float fw = (float)tex.width  / (float)sp->cols;
                            float fh = (float)tex.height / (float)sp->rows;
                            int total = sp->cols * sp->rows;
                            int fidx = ((sp->frame % total) + total) % total;
                            int col = fidx % sp->cols;
                            int row = fidx / sp->cols;
                            float sx0 = sp->flip_x ? ((col + 1) * fw) : (col * fw);
                            float sw  = sp->flip_x ? -fw : fw;
                            float sy0 = flip_v ? ((row + 1) * fh) : (row * fh);
                            float sh  = flip_v ? -fh : fh;
                            Rectangle src = { sx0, sy0, sw, sh };
                            float aspect_sp = (fh > 0.0f) ? (fw / fh) : 1.0f;
                            Vector2 bsize = {sp->size * aspect_sp, sp->size};
                            Vector3 pos = {sp->x, sp->y + bsize.y * 0.5f, sp->z};
                            Vector2 origin = {bsize.x * 0.5f, bsize.y * 0.5f};
                            Color tint = {
                                (unsigned char)(fminf(fmaxf(sp->r, 0.0f), 1.0f) * 255.0f),
                                (unsigned char)(fminf(fmaxf(sp->g, 0.0f), 1.0f) * 255.0f),
                                (unsigned char)(fminf(fmaxf(sp->b, 0.0f), 1.0f) * 255.0f),
                                (unsigned char)(fminf(fmaxf(sp->a, 0.0f), 1.0f) * 255.0f)
                            };
                            DrawBillboardPro(cam, tex, src, pos, (Vector3){0, 1, 0}, bsize, origin, 0.0f, tint);
                        }
                        rlDrawRenderBatchActive();
                        EndShaderMode();
                        rlEnableBackfaceCulling();
                    }
                EndMode3D();
            }
            rlDisableDepthTest();
            draw_scene_texts(s, target_w, target_h, screen_w, screen_h, &cam);
        EndTextureMode();
    } else {
        upload_prims2d(r, s);
        float res[2] = {(float)target_w, (float)target_h};
        float clr[3] = {s->clear_r, s->clear_g, s->clear_b};
        int is_retro = (s->mode == RENDER_MODE_RETRO) ? 1 : 0;
        int trans_bg = r->transparent_bg ? 1 : 0;
        float zoom = fmaxf(s->cam2d_zoom, 0.05f);
        float cam_cx = (is_retro && !s->cam2d_has_pos) ? ((float)target_w * 0.5f) : s->cam2d_x;
        float cam_cy = (is_retro && !s->cam2d_has_pos) ? ((float)target_h * 0.5f) : s->cam2d_y;
        float cam2d_u[4] = {cam_cx, cam_cy, zoom, s->cam2d_rot * DEG2RAD};

        SetShaderValue(r->sh_2d, r->locs_2d.uPrimCount, &s->prim2d_count, SHADER_UNIFORM_INT);
        SetShaderValue(r->sh_2d, r->locs_2d.uResolution, res, SHADER_UNIFORM_VEC2);
        SetShaderValue(r->sh_2d, r->locs_2d.uClearColor, clr, SHADER_UNIFORM_VEC3);
        SetShaderValue(r->sh_2d, r->locs_2d.uIsRetro, &is_retro, SHADER_UNIFORM_INT);
        SetShaderValue(r->sh_2d, r->locs_2d.uTransparentBg, &trans_bg, SHADER_UNIFORM_INT);
        SetShaderValue(r->sh_2d, r->locs_2d.uCam2D, cam2d_u, SHADER_UNIFORM_VEC4);

        BeginTextureMode(r->scene_rt);
            ClearBackground(r->transparent_bg ? BLANK : BLACK);
            BeginShaderMode(r->sh_2d);
                SetShaderValueTexture(r->sh_2d, r->locs_2d.uPrims, r->prim2d_tex);
                DrawTexturePro(r->white_tex,
                               (Rectangle){0, 0, 1, 1},
                               (Rectangle){0, 0, (float)target_w, (float)target_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();

            /* Draw 2D / Retro sprites right over SDF shapes (honoring 2D camera!) */
            for (int i = 0; i < s->sprite_count; i++) {
                const PrimSprite *sp = &s->sprites[i];
                bool flip_v = false;
                Texture2D tex = get_sprite_texture(r, sp, &flip_v);
                if (tex.id == 0) continue;
                float fw = (float)tex.width  / (float)sp->cols;
                float fh = (float)tex.height / (float)sp->rows;
                int total = sp->cols * sp->rows;
                int fidx = ((sp->frame % total) + total) % total;
                int col = fidx % sp->cols;
                int row = fidx / sp->cols;
                Rectangle src = { col * fw, row * fh, sp->flip_x ? -fw : fw, flip_v ? -fh : fh };
                float aspect_sp = (fh > 0.0f) ? (fw / fh) : 1.0f;
                float dw = sp->size * aspect_sp * zoom;
                float dh = sp->size * zoom;
                float sx, sy;
                project_2d_point(s, target_w, target_h, sp->x, sp->y, &sx, &sy);
                Rectangle dst = { sx, sy, dw, dh };
                Vector2 origin = { dw * 0.5f, dh * 0.5f };
                Color tint = {
                    (unsigned char)(fminf(fmaxf(sp->r, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->g, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->b, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->a, 0.0f), 1.0f) * 255.0f)
                };
                DrawTexturePro(tex, src, dst, origin, sp->rotation - s->cam2d_rot, tint);
            }

            draw_scene_texts(s, target_w, target_h, screen_w, screen_h, NULL);
        EndTextureMode();
    }

    /* ---- Pass 2: Optional 2-Pass Separable Bloom ---- */
    if (s->bloom_enabled) {
        BeginTextureMode(r->bloom_a);
            ClearBackground(BLACK);
            BeginShaderMode(r->sh_bloom_extract);
                DrawTexturePro(r->scene_rt.texture,
                               (Rectangle){0, 0, (float)target_w, -(float)target_h},
                               (Rectangle){0, 0, (float)r->bloom_w, (float)r->bloom_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();
        EndTextureMode();

        float rad_scale = (s->bloom_radius > 0.1f) ? (s->bloom_radius / 8.0f) : 1.0f;
        float dir_x[2] = {rad_scale / (float)r->bloom_w, 0.0f};
        float dir_y[2] = {0.0f, rad_scale / (float)r->bloom_h};

        SetShaderValue(r->sh_blur, r->locs_blur.uDir, dir_x, SHADER_UNIFORM_VEC2);
        BeginTextureMode(r->bloom_b);
            ClearBackground(BLACK);
            BeginShaderMode(r->sh_blur);
                DrawTexturePro(r->bloom_a.texture,
                               (Rectangle){0, 0, (float)r->bloom_w, -(float)r->bloom_h},
                               (Rectangle){0, 0, (float)r->bloom_w, (float)r->bloom_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();
        EndTextureMode();

        SetShaderValue(r->sh_blur, r->locs_blur.uDir, dir_y, SHADER_UNIFORM_VEC2);
        BeginTextureMode(r->bloom_a);
            ClearBackground(BLACK);
            BeginShaderMode(r->sh_blur);
                DrawTexturePro(r->bloom_b.texture,
                               (Rectangle){0, 0, (float)r->bloom_w, -(float)r->bloom_h},
                               (Rectangle){0, 0, (float)r->bloom_w, (float)r->bloom_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();
        EndTextureMode();
    }

    /* ---- Pass 3: Unified Post-FX Composite to Screen ---- */
    float out_res[2]   = {(float)screen_w, (float)screen_h};
    float retro_res[2] = {(float)target_w, (float)target_h};
    int bloom_en = s->bloom_enabled ? 1 : 0;
    int crt_en   = s->crt_enabled ? 1 : 0;
    int pal      = (int)s->palette;
    int dither   = s->retro_dither ? 1 : 0;

    SetShaderValue(r->sh_post, r->locs_post.uOutRes, out_res, SHADER_UNIFORM_VEC2);
    SetShaderValue(r->sh_post, r->locs_post.uRetroRes, retro_res, SHADER_UNIFORM_VEC2);
    SetShaderValue(r->sh_post, r->locs_post.uBloomEnabled, &bloom_en, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, r->locs_post.uBloomStrength, &s->bloom_strength, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, r->locs_post.uCrtEnabled, &crt_en, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, r->locs_post.uCrtScanlines, &s->crt_scanlines, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, r->locs_post.uCrtCurve, &s->crt_curve, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, r->locs_post.uVignette, &s->vignette, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, r->locs_post.uPalette, &pal, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, r->locs_post.uDither, &dither, SHADER_UNIFORM_INT);

    ensure_custom_shader(r, s, time_sec);
    bool use_custom = s->custom_shader_enabled && IsShaderValid(r->sh_custom);

    if (use_custom) {
        ensure_post_rt(r, screen_w, screen_h);
        BeginTextureMode(r->post_rt);
    } else if (target) {
        BeginTextureMode(*target);
    }
    BeginShaderMode(r->sh_post);
        if (bloom_en && r->bloom_a.id != 0) {
            SetShaderValueTexture(r->sh_post, r->locs_post.uBloomTex, r->bloom_a.texture);
        } else {
            SetShaderValueTexture(r->sh_post, r->locs_post.uBloomTex, r->white_tex);
        }
        DrawTexturePro(r->scene_rt.texture,
                       (Rectangle){0, 0, (float)target_w, -(float)target_h},
                       (Rectangle){0, 0, (float)screen_w, (float)screen_h},
                       (Vector2){0, 0}, 0.0f, WHITE);
    EndShaderMode();
    if (use_custom || target) EndTextureMode();

    /* ---- Pass 4: Optional User Custom Fragment Shader ---- */
    if (use_custom) {
        float t_f = (float)time_sec;
        SetShaderValue(r->sh_custom, r->locs_custom.uResolution, out_res, SHADER_UNIFORM_VEC2);
        SetShaderValue(r->sh_custom, r->locs_custom.uTime, &t_f, SHADER_UNIFORM_FLOAT);
        SetShaderValue(r->sh_custom, r->locs_custom.uParams, s->custom_params, SHADER_UNIFORM_VEC4);

        const NamedGpuBuffer *ch1 = s->custom_shader_tex[0] ? find_named_gpu_buffer(r, s->custom_shader_tex) : NULL;
        if (target) BeginTextureMode(*target);
        BeginShaderMode(r->sh_custom);
            if (ch1 && r->locs_custom.uChannel1 >= 0) {
                SetShaderValueTexture(r->sh_custom, r->locs_custom.uChannel1, ch1->rt.texture);
            }
            DrawTexturePro(r->post_rt.texture,
                           (Rectangle){0, 0, (float)screen_w, -(float)screen_h},
                           (Rectangle){0, 0, (float)screen_w, (float)screen_h},
                           (Vector2){0, 0}, 0.0f, WHITE);
        EndShaderMode();
        if (target) EndTextureMode();
    }
}
