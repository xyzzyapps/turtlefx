#ifndef RENDERER_H
#define RENDERER_H

#include "logo_lang.h"
#include <raylib.h>
#include <time.h>

#define RENDERER_MAX_CACHED_TEXTURES 64
#define RENDERER_MAX_CACHED_MODELS   48
#define MAT_ATLAS_TILE               128
#define MAT_ATLAS_COLS               4
#define MAT_ATLAS_ROWS               2

typedef struct {
    char path[256];
    uint64_t inline_hash;
    Texture2D tex;
    bool loaded;
} CachedTexture;

typedef struct {
    char path[256];
    Model model;
    bool loaded;
    bool is_baked;
    uint32_t baked_version;
} CachedModel;

typedef struct {
    Shader sh_2d;
    Shader sh_3d;
    Shader sh_bloom_extract;
    Shader sh_blur;
    Shader sh_post;
    Shader sh_billboard;
    Shader sh_model;
    Shader sh_shadow;

    /* Optional dynamically spliced 3D raymarcher (`sdf_shader` / `material_shader`) */
    Shader sh_3d_custom;
    uint64_t custom_3d_hash;

    /* Optional hot-reloaded user custom fragment shader (file or inline multiline GLSL) */
    Shader sh_custom;
    char custom_path[256];
    time_t custom_mtime;
    uint64_t custom_code_hash;
    bool custom_is_inline;
    double custom_check_t;

    /* Cached sprites (.png + inline ASCII pixel art) and 3D models (.obj / .glb) */
    CachedTexture tex_cache[RENDERER_MAX_CACHED_TEXTURES];
    int tex_cache_count;
    CachedModel model_cache[RENDERER_MAX_CACHED_MODELS];
    int model_cache_count;

    /* 1x1 white quad texture for triggering fullscreen fragment shaders */
    Texture2D white_tex;

    /* GPU primitive data textures (RGBA32F, POINT filtered) */
    Texture2D prim2d_tex;   /* 4 x SCENE_MAX_2D_PRIMS (1 cache line per 2D prim) */
    Texture2D prim3d_tex;   /* 16 x 1024 (rows 0-767 prims+BVH, 768-831 poly_pts, 832-895 lights) */
    float *prim2d_buf;
    float *prim3d_buf;

    /* 3D triplanar material texture atlas (512x256 = 4x2 tiles of 128x128) */
    Texture2D mat_atlas;
    uint64_t mat_atlas_hashes[SCENE_MAX_MAT_TEXTURES];

    /* Shared directional shadow map (1024x1024 RGBA8 24-bit depth-packed) */
    RenderTexture2D shadow_rt;

    /* Offscreen render targets */
    RenderTexture2D prepass_rt;
    int prepass_w, prepass_h;

    RenderTexture2D scene_rt;
    int scene_rt_w, scene_rt_h;

    RenderTexture2D post_rt;
    int post_rt_w, post_rt_h;

    RenderTexture2D bloom_a;
    RenderTexture2D bloom_b;
    int bloom_w, bloom_h;
} LogoRenderer;

void renderer_init(LogoRenderer *r);
void renderer_shutdown(LogoRenderer *r);
void renderer_draw(LogoRenderer *r, const SceneIR *scene, int screen_w, int screen_h, double time_sec);
void renderer_draw_to(LogoRenderer *r, const SceneIR *scene, int w, int h, double time_sec, const RenderTexture2D *target);

#endif /* RENDERER_H */
