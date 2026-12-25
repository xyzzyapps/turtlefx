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
#define GPU_PRIM2D_TEX_W             8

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
    char name[64];
    RenderTexture2D rt;
    int w, h;
    bool initialized;
    uint32_t last_version;
} NamedGpuBuffer;

/* Cached uniform location tables (0 GetShaderLocation calls per frame) */
typedef struct {
    int uPrims, uPrimCount, uResolution, uClearColor, uIsRetro, uTransparentBg, uCam2D;
} Locs2D;

typedef struct {
    int uPrims, uMatAtlas, uShadowMap, uPrepassTex;
    int uPrimCount, uEmissiveCount, uHasBounds, uBoundsMin, uBoundsMax;
    int uResolution, uTime, uCamPos, uCamLook, uCamFov, uViewProj, uLightVP;
    int uHasShadowMap, uShadowTexel, uSkyTop, uSkyBot, uLightDir, uLightColor;
    int uShadows, uFogEnabled, uFogColor, uFogNear, uFogFar;
    int uPrepass, uUsePrepass, uPrepassSize;
} Locs3D;

typedef struct {
    int uDir;
} LocsBlur;

typedef struct {
    int uOutRes, uRetroRes, uBloomEnabled, uBloomStrength;
    int uCrtEnabled, uCrtScanlines, uCrtCurve, uVignette, uPalette, uDither, uBloomTex;
} LocsPost;

typedef struct {
    int uLightDir, uLightColor, uSkyTop, uSkyBot, uCamPos, uLightVP;
    int uHasShadowMap, uShadowTexel, uShadows, uFogEnabled, uFogColor, uFogNear, uFogFar, uShadowMap;
} LocsModel;

typedef struct {
    int uLightVP;
} LocsShadow;

typedef struct {
    int uResolution, uTime, uParams, uChannel1;
} LocsCustom;

typedef struct {
    Shader sh_2d;
    Shader sh_3d;
    Shader sh_bloom_extract;
    Shader sh_blur;
    Shader sh_post;
    Shader sh_billboard;
    Shader sh_model;
    Shader sh_shadow;

    Locs2D locs_2d;
    Locs3D locs_3d;
    LocsBlur locs_blur;
    LocsPost locs_post;
    LocsModel locs_model;
    LocsShadow locs_shadow;

    /* Optional dynamically spliced 3D raymarcher (`sdf_shader` / `material_shader`) */
    Shader sh_3d_custom;
    Locs3D locs_3d_custom;
    uint64_t custom_3d_hash;
    bool custom_3d_ready;

    /* Optional hot-reloaded user custom fragment shader (file or inline multiline GLSL) */
    Shader sh_custom;
    LocsCustom locs_custom;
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

    /* Named offscreen render-to-texture FBOs (`buffer("id") [...]`) */
    NamedGpuBuffer named_buffers[LOGO_MAX_BUFFERS];
    bool in_buffer_pass;
    bool transparent_bg;

    /* 1x1 white quad texture for triggering fullscreen fragment shaders */
    Texture2D white_tex;

    /* GPU primitive data textures (RGBA32F, POINT filtered) */
    Texture2D prim2d_tex;   /* 8 x SCENE_MAX_2D_PRIMS (cols 0..3 hot, cols 4..6 lazy 2D domain/round) */
    Texture2D prim3d_tex;   /* 16 x 1024 (rows 0-767 prims+BVH, 768-831 poly_pts, 832-895 lights) */
    float *prim2d_buf;
    float *prim3d_buf;

    /* 3D triplanar material texture atlas (512x256 = 4x2 tiles of 128x128) */
    Texture2D mat_atlas;
    uint64_t mat_atlas_hashes[SCENE_MAX_MAT_TEXTURES];

    /* Shared directional shadow map (1024x1024 RGBA8 24-bit depth-packed) + static dirty hash */
    RenderTexture2D shadow_rt;
    uint64_t shadow_map_hash;
    bool shadow_map_valid;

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
