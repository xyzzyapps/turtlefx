#include "renderer.h"
#include "shaders.h"

#include <math.h>
#include <raymath.h>
#include <rlgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

static Shader ensure_3d_shader(LogoRenderer *r, const SceneIR *s) {
    bool has_sdf = (s->sdf_shader_code && s->sdf_shader_code[0]);
    bool has_mat = (s->mat_shader_code && s->mat_shader_code[0]);
    if (!has_sdf && !has_mat) return r->sh_3d;

    uint64_t h = 14695981039346656037ULL;
    if (has_sdf) h ^= fnv1a_hash(s->sdf_shader_code);
    h *= 1099511628211ULL;
    if (has_mat) h ^= fnv1a_hash(s->mat_shader_code);

    if (r->sh_3d_custom.id != 0 && r->custom_3d_hash == h) {
        return IsShaderValid(r->sh_3d_custom) ? r->sh_3d_custom : r->sh_3d;
    }

    if (r->sh_3d_custom.id != 0) {
        UnloadShader(r->sh_3d_custom);
        r->sh_3d_custom = (Shader){0};
    }
    r->custom_3d_hash = h;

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
    return IsShaderValid(r->sh_3d_custom) ? r->sh_3d_custom : r->sh_3d;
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

static void update_mat_atlas(LogoRenderer *r, const SceneIR *s) {
    int cnt = s->mat_texture_count;
    if (cnt > SCENE_MAX_MAT_TEXTURES) cnt = SCENE_MAX_MAT_TEXTURES;
    for (int i = 0; i < cnt; i++) {
        const MatTextureDesc *d = &s->mat_textures[i];
        const char *key = (d->inline_art && d->inline_art[0]) ? d->inline_art : d->path;
        if (!key || !key[0]) continue;
        uint64_t h = fnv1a_hash(key);
        if (r->mat_atlas_hashes[i] == h) continue;

        Image img = {0};
        if (d->inline_art && d->inline_art[0]) {
            img = rasterize_inline_image(d->inline_art);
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

static Texture2D get_sprite_texture(LogoRenderer *r, const PrimSprite *sp) {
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

    Image white = GenImageColor(1, 1, WHITE);
    r->white_tex = LoadTextureFromImage(white);
    UnloadImage(white);

    r->prim2d_tex = make_float_data_tex(SCENE_MAX_2D_PRIMS, 4);
    r->prim3d_tex = make_float_data_tex(SCENE_MAX_3D_PRIMS, 12);
    r->prim2d_buf = (float *)calloc((size_t)SCENE_MAX_2D_PRIMS * 4 * 4, sizeof(float));
    r->prim3d_buf = (float *)calloc((size_t)SCENE_MAX_3D_PRIMS * 12 * 4, sizeof(float));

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
    UnloadTexture(r->white_tex);
    UnloadTexture(r->prim2d_tex);
    UnloadTexture(r->prim3d_tex);
    UnloadTexture(r->mat_atlas);
    if (r->shadow_rt.id != 0) UnloadRenderTexture(r->shadow_rt);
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
    int stride = SCENE_MAX_2D_PRIMS * 4;
    for (int i = 0; i < n; i++) {
        const Prim2D *p = &s->prims2d[i];
        float *row0 = r->prim2d_buf + 0 * stride + i * 4;
        float *row1 = r->prim2d_buf + 1 * stride + i * 4;
        float *row2 = r->prim2d_buf + 2 * stride + i * 4;
        float *row3 = r->prim2d_buf + 3 * stride + i * 4;

        row0[0] = (float)p->type; row0[1] = p->x0; row0[2] = p->y0; row0[3] = p->x1;
        row1[0] = p->y1;          row1[1] = p->x2; row1[2] = p->y2; row1[3] = p->radius;
        row2[0] = p->r;           row2[1] = p->g;  row2[2] = p->b;  row2[3] = p->a;
        row3[0] = p->glow;        row3[1] = (float)p->blend; row3[2] = p->smooth_k; row3[3] = (float)p->op_type;
    }
    if (n > 0) UpdateTexture(r->prim2d_tex, r->prim2d_buf);
}

static int upload_prims3d(LogoRenderer *r, const SceneIR *s) {
    int n = s->prim3d_count;
    int stride = SCENE_MAX_3D_PRIMS * 4;
    int has_emissive = 0;
    for (int i = 0; i < n; i++) {
        const Prim3D *p = &s->prims3d[i];
        float *row0  = r->prim3d_buf +  0 * stride + i * 4;
        float *row1  = r->prim3d_buf +  1 * stride + i * 4;
        float *row2  = r->prim3d_buf +  2 * stride + i * 4;
        float *row3  = r->prim3d_buf +  3 * stride + i * 4;
        float *row4  = r->prim3d_buf +  4 * stride + i * 4;
        float *row5  = r->prim3d_buf +  5 * stride + i * 4;
        float *row6  = r->prim3d_buf +  6 * stride + i * 4;
        float *row7  = r->prim3d_buf +  7 * stride + i * 4;
        float *row8  = r->prim3d_buf +  8 * stride + i * 4;
        float *row9  = r->prim3d_buf +  9 * stride + i * 4;
        float *row10 = r->prim3d_buf + 10 * stride + i * 4;

        float sx = (p->scale_x > 0.001f) ? p->scale_x : 1.0f;
        float sy = (p->scale_y > 0.001f) ? p->scale_y : 1.0f;
        float sz = (p->scale_z > 0.001f) ? p->scale_z : 1.0f;
        bool has_dom = (p->op_type < OP3D_GROUP_PUSH) &&
                       (p->dom_flags > 0.5f || p->rep_radial >= 2.0f ||
                        p->rep_x > 0.001f || p->rep_y > 0.001f || p->rep_z > 0.001f ||
                        fabsf(sx - 1.0f) > 1e-3f || fabsf(sy - 1.0f) > 1e-3f || fabsf(sz - 1.0f) > 1e-3f);
        if (p->op_type < OP3D_GROUP_PUSH && p->op_type != OP3D_CARVE && p->op_type != OP3D_SMOOTH_CARVE) {
            if (p->mat_type == MAT3D_EMISSIVE || (p->mat_type == MAT3D_SURFACE && p->emissive > 0.4f)) {
                has_emissive = 1;
            }
        }

        row0[0]  = (float)p->type; row0[1]  = p->px; row0[2]  = p->py; row0[3]  = p->pz;
        row1[0]  = p->fx;          row1[1]  = p->fy; row1[2]  = p->fz; row1[3]  = p->p0;
        row2[0]  = p->ux;          row2[1]  = p->uy; row2[2]  = p->uz; row2[3]  = p->p1;
        row3[0]  = p->r;           row3[1]  = p->g;  row3[2]  = p->b;  row3[3]  = p->p2;
        row4[0]  = (float)p->mat_type;
        row4[1]  = p->mat_param;
        row4[2]  = p->smooth_k;
        row4[3]  = (float)(p->op_type + (has_dom ? 16 : 0));
        row5[0]  = p->round_r;
        row5[1]  = p->twist_k;
        row5[2]  = p->bend_k;
        row5[3]  = p->extra;
        row6[0]  = p->metallic;
        row6[1]  = p->tex_slot;
        row6[2]  = p->tex_scale;
        row6[3]  = p->emissive;
        row7[0]  = p->rep_x;
        row7[1]  = p->rep_y;
        row7[2]  = p->rep_z;
        row7[3]  = p->rep_radial;
        row8[0]  = p->rep_cx;
        row8[1]  = p->rep_cy;
        row8[2]  = p->rep_cz;
        row8[3]  = p->dom_flags;
        row9[0]  = sx;
        row9[1]  = sy;
        row9[2]  = sz;
        row9[3]  = p->p3;
        row10[0] = p->radial_r;
        row10[1] = p->custom_id;
        row10[2] = p->mat_p0;
        row10[3] = p->mat_p1;
    }
    /* Row 11 stores up to SCENE_MAX_POLY_PTS (1024) 2D profile vertices (2 pts per RGBA texel) */
    int pcnt = s->poly_pt_count;
    if (pcnt > SCENE_MAX_POLY_PTS) pcnt = SCENE_MAX_POLY_PTS;
    if (pcnt > 0) {
        float *row11 = r->prim3d_buf + 11 * stride;
        for (int k = 0; k < pcnt; k++) {
            row11[k * 2 + 0] = s->poly_pts[k * 2 + 0];
            row11[k * 2 + 1] = s->poly_pts[k * 2 + 1];
        }
    }
    if (n > 0) UpdateTexture(r->prim3d_tex, r->prim3d_buf);
    return has_emissive;
}

void renderer_draw(LogoRenderer *r, const SceneIR *s, int screen_w, int screen_h, double time_sec) {
    renderer_draw_to(r, s, screen_w, screen_h, time_sec, NULL);
}

void renderer_draw_to(LogoRenderer *r, const SceneIR *s, int screen_w, int screen_h, double time_sec, const RenderTexture2D *target) {
    /* Decide internal render target resolution */
    int target_w = screen_w;
    int target_h = screen_h;
    bool pixel_art = false;

    if (s->mode == RENDER_MODE_RETRO || s->retro_fx_enabled) {
        target_w = s->retro_w;
        target_h = s->retro_h;
        pixel_art = true;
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
    ensure_bloom_rts(r, screen_w, screen_h);

    /* ---- Pass 1: Render Scene via Hidden 2D/Retro or 3D SDF Shader ---- */
    if (s->mode == RENDER_MODE_3D) {
        int has_emissive = upload_prims3d(r, s);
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

        /* Pass 1A: Shared Directional Shadow Map for baked mesh / .obj / .glb models */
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

            Camera3D lcam = {0};
            lcam.position = lpos;
            lcam.target   = ltarget;
            lcam.up       = lup;
            lcam.fovy     = 32.0f;
            lcam.projection = CAMERA_ORTHOGRAPHIC;

            SetShaderValueMatrix(r->sh_shadow, GetShaderLocation(r->sh_shadow, "uLightVP"), matLightVP);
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
        }

        Shader sh3d = ensure_3d_shader(r, s);
        float time_f = (float)time_sec;
        float shadow_texel = (r->shadow_rt.texture.width > 0) ? (1.0f / (float)r->shadow_rt.texture.width) : (1.0f / 1024.0f);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uPrimCount"), &s->prim3d_count, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uHasEmissive"), &has_emissive, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uResolution"), res, SHADER_UNIFORM_VEC2);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uTime"), &time_f, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uCamPos"), s->cam_pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uCamLook"), s->cam_look, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uCamFov"), &s->cam_fov, SHADER_UNIFORM_FLOAT);
        SetShaderValueMatrix(sh3d, GetShaderLocation(sh3d, "uViewProj"), matVP);
        SetShaderValueMatrix(sh3d, GetShaderLocation(sh3d, "uLightVP"), matLightVP);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uHasShadowMap"), &has_shadow_map, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uShadowTexel"), &shadow_texel, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uSkyTop"), s->sky_top, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uSkyBot"), s->sky_bot, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uLightDir"), s->light_dir, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uLightColor"), s->light_color, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uShadows"), &shadows, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uFogEnabled"), &fog_en, SHADER_UNIFORM_INT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uFogColor"), s->fog_color, SHADER_UNIFORM_VEC3);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uFogNear"), &s->fog_near, SHADER_UNIFORM_FLOAT);
        SetShaderValue(sh3d, GetShaderLocation(sh3d, "uFogFar"), &s->fog_far, SHADER_UNIFORM_FLOAT);

        BeginTextureMode(r->scene_rt);
            ClearBackground(BLACK);
            rlEnableDepthTest();
            rlEnableDepthMask();
            BeginShaderMode(sh3d);
                int slot_prims  = 1;
                int slot_atlas  = 2;
                int slot_shadow = 3;
                rlActiveTextureSlot(slot_prims);
                rlEnableTexture(r->prim3d_tex.id);
                SetShaderValue(sh3d, GetShaderLocation(sh3d, "uPrims"), &slot_prims, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(slot_atlas);
                rlEnableTexture(r->mat_atlas.id);
                SetShaderValue(sh3d, GetShaderLocation(sh3d, "uMatAtlas"), &slot_atlas, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(slot_shadow);
                rlEnableTexture(has_shadow_map ? r->shadow_rt.texture.id : r->white_tex.id);
                SetShaderValue(sh3d, GetShaderLocation(sh3d, "uShadowMap"), &slot_shadow, SHADER_UNIFORM_INT);
                rlActiveTextureSlot(0);
                DrawTexturePro(r->white_tex,
                               (Rectangle){0, 0, 1, 1},
                               (Rectangle){0, 0, (float)target_w, (float)target_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
                rlDrawRenderBatchActive();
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
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uLightDir"), s->light_dir, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uLightColor"), s->light_color, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uSkyTop"), s->sky_top, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uSkyBot"), s->sky_bot, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uCamPos"), s->cam_pos, SHADER_UNIFORM_VEC3);
                SetShaderValueMatrix(r->sh_model, GetShaderLocation(r->sh_model, "uLightVP"), matLightVP);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uHasShadowMap"), &has_shadow_map, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uShadowTexel"), &shadow_texel, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uShadows"), &shadows, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uFogEnabled"), &fog_en, SHADER_UNIFORM_INT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uFogColor"), s->fog_color, SHADER_UNIFORM_VEC3);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uFogNear"), &s->fog_near, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uFogFar"), &s->fog_far, SHADER_UNIFORM_FLOAT);
                SetShaderValue(r->sh_model, GetShaderLocation(r->sh_model, "uShadowMap"), &slot_msh, SHADER_UNIFORM_INT);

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
                        if (md->wireframe) DrawModelWires(*m, pos, md->scale, tint);
                        else               DrawModel(*m, pos, md->scale, tint);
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
                            Texture2D tex = get_sprite_texture(r, sp);
                            if (tex.id == 0) continue;
                            float fw = (float)tex.width  / (float)sp->cols;
                            float fh = (float)tex.height / (float)sp->rows;
                            int total = sp->cols * sp->rows;
                            int fidx = ((sp->frame % total) + total) % total;
                            int col = fidx % sp->cols;
                            int row = fidx / sp->cols;
                            /* DrawBillboardPro maps U from src.x to src.x+src.width directly (no auto-flip),
                               so start at (col+1)*fw with width -fw to keep U strictly inside [0, 1] with CLAMP! */
                            Rectangle src = sp->flip_x
                                ? (Rectangle){ (col + 1) * fw, row * fh, -fw, fh }
                                : (Rectangle){ col * fw,       row * fh,  fw, fh };
                            float aspect_sp = (fh > 0.0f) ? (fw / fh) : 1.0f;
                            Vector2 bsize = {sp->size * aspect_sp, sp->size};
                            /* Anchor bottom-center of billboard on (x, y, z) so feet stand on floor! */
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
        EndTextureMode();
    } else {
        upload_prims2d(r, s);
        float res[2] = {(float)target_w, (float)target_h};
        float clr[3] = {s->clear_r, s->clear_g, s->clear_b};
        int is_retro = (s->mode == RENDER_MODE_RETRO) ? 1 : 0;

        SetShaderValue(r->sh_2d, GetShaderLocation(r->sh_2d, "uPrimCount"), &s->prim2d_count, SHADER_UNIFORM_INT);
        SetShaderValue(r->sh_2d, GetShaderLocation(r->sh_2d, "uResolution"), res, SHADER_UNIFORM_VEC2);
        SetShaderValue(r->sh_2d, GetShaderLocation(r->sh_2d, "uClearColor"), clr, SHADER_UNIFORM_VEC3);
        SetShaderValue(r->sh_2d, GetShaderLocation(r->sh_2d, "uIsRetro"), &is_retro, SHADER_UNIFORM_INT);

        BeginTextureMode(r->scene_rt);
            ClearBackground(BLACK);
            BeginShaderMode(r->sh_2d);
                SetShaderValueTexture(r->sh_2d, GetShaderLocation(r->sh_2d, "uPrims"), r->prim2d_tex);
                DrawTexturePro(r->white_tex,
                               (Rectangle){0, 0, 1, 1},
                               (Rectangle){0, 0, (float)target_w, (float)target_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();

            /* Draw 2D / Retro sprites right over SDF shapes */
            for (int i = 0; i < s->sprite_count; i++) {
                const PrimSprite *sp = &s->sprites[i];
                Texture2D tex = get_sprite_texture(r, sp);
                if (tex.id == 0) continue;
                float fw = (float)tex.width  / (float)sp->cols;
                float fh = (float)tex.height / (float)sp->rows;
                int total = sp->cols * sp->rows;
                int fidx = ((sp->frame % total) + total) % total;
                int col = fidx % sp->cols;
                int row = fidx / sp->cols;
                Rectangle src = { col * fw, row * fh, sp->flip_x ? -fw : fw, fh };
                float aspect_sp = (fh > 0.0f) ? (fw / fh) : 1.0f;
                float dw = sp->size * aspect_sp;
                float dh = sp->size;
                float sx = is_retro ? sp->x : (target_w * 0.5f + sp->x);
                float sy = is_retro ? sp->y : (target_h * 0.5f - sp->y);
                Rectangle dst = { sx, sy, dw, dh };
                Vector2 origin = { dw * 0.5f, dh * 0.5f };
                Color tint = {
                    (unsigned char)(fminf(fmaxf(sp->r, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->g, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->b, 0.0f), 1.0f) * 255.0f),
                    (unsigned char)(fminf(fmaxf(sp->a, 0.0f), 1.0f) * 255.0f)
                };
                DrawTexturePro(tex, src, dst, origin, sp->rotation, tint);
            }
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

        SetShaderValue(r->sh_blur, GetShaderLocation(r->sh_blur, "uDir"), dir_x, SHADER_UNIFORM_VEC2);
        BeginTextureMode(r->bloom_b);
            ClearBackground(BLACK);
            BeginShaderMode(r->sh_blur);
                DrawTexturePro(r->bloom_a.texture,
                               (Rectangle){0, 0, (float)r->bloom_w, -(float)r->bloom_h},
                               (Rectangle){0, 0, (float)r->bloom_w, (float)r->bloom_h},
                               (Vector2){0, 0}, 0.0f, WHITE);
            EndShaderMode();
        EndTextureMode();

        SetShaderValue(r->sh_blur, GetShaderLocation(r->sh_blur, "uDir"), dir_y, SHADER_UNIFORM_VEC2);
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

    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uOutRes"), out_res, SHADER_UNIFORM_VEC2);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uRetroRes"), retro_res, SHADER_UNIFORM_VEC2);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uBloomEnabled"), &bloom_en, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uBloomStrength"), &s->bloom_strength, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uCrtEnabled"), &crt_en, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uCrtScanlines"), &s->crt_scanlines, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uCrtCurve"), &s->crt_curve, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uVignette"), &s->vignette, SHADER_UNIFORM_FLOAT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uPalette"), &pal, SHADER_UNIFORM_INT);
    SetShaderValue(r->sh_post, GetShaderLocation(r->sh_post, "uDither"), &dither, SHADER_UNIFORM_INT);

    ensure_custom_shader(r, s, time_sec);
    bool use_custom = s->custom_shader_enabled && IsShaderValid(r->sh_custom);

    if (use_custom) {
        ensure_post_rt(r, screen_w, screen_h);
        BeginTextureMode(r->post_rt);
    } else if (target) {
        BeginTextureMode(*target);
    }
    BeginShaderMode(r->sh_post);
        SetShaderValueTexture(r->sh_post, GetShaderLocation(r->sh_post, "uBloomTex"), r->bloom_a.texture);
        DrawTexturePro(r->scene_rt.texture,
                       (Rectangle){0, 0, (float)target_w, -(float)target_h},
                       (Rectangle){0, 0, (float)screen_w, (float)screen_h},
                       (Vector2){0, 0}, 0.0f, WHITE);
    EndShaderMode();
    if (use_custom || target) EndTextureMode();

    /* ---- Pass 4: Optional User Custom Fragment Shader ---- */
    if (use_custom) {
        float t_f = (float)time_sec;
        SetShaderValue(r->sh_custom, GetShaderLocation(r->sh_custom, "uResolution"), out_res, SHADER_UNIFORM_VEC2);
        SetShaderValue(r->sh_custom, GetShaderLocation(r->sh_custom, "uTime"), &t_f, SHADER_UNIFORM_FLOAT);
        SetShaderValue(r->sh_custom, GetShaderLocation(r->sh_custom, "uParams"), s->custom_params, SHADER_UNIFORM_VEC4);

        if (target) BeginTextureMode(*target);
        BeginShaderMode(r->sh_custom);
            DrawTexturePro(r->post_rt.texture,
                           (Rectangle){0, 0, (float)screen_w, -(float)screen_h},
                           (Rectangle){0, 0, (float)screen_w, (float)screen_h},
                           (Vector2){0, 0}, 0.0f, WHITE);
        EndShaderMode();
        if (target) EndTextureMode();
    }
}
