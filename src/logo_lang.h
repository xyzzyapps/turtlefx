#ifndef LOGO_LANG_H
#define LOGO_LANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ============================================================================
 *  TurtleFX — Modern Logo Dialect + Shader-Backed Scene IR
 * ============================================================================ */

#define LOGO_MAX_IDENT      64
#define LOGO_MAX_ERR        256
#define LOGO_MAX_ARGS       16
#define LOGO_MAX_LIST       64
#define LOGO_MAX_PARAMS     12
#define LOGO_MAX_VARS       256
#define LOGO_MAX_PROCS      64
#define LOGO_MAX_STACK      64
#define LOGO_MAX_TURTLE_STK 64
#define LOGO_MAX_FILL_PTS   128
#define LOGO_MAX_PROFILE_PTS 64

#define LOGO_MAX_ACTOR_DEFS   32
#define LOGO_MAX_ACTOR_FIELDS 12
#define LOGO_MAX_ACTORS_LIVE  256
#define LOGO_MAX_MSG_ARGS     6
#define LOGO_MAX_MESSAGES     256

#define SCENE_MAX_2D_PRIMS     1024
#define SCENE_MAX_3D_PRIMS     512
#define SCENE_MAX_POLY_PTS     1024
#define SCENE_MAX_MAT_TEXTURES 8
#define LOGO_MAX_BAKED_MESHES  16
#define LOGO_MAX_LOFT_SECTIONS 24
#define SCENE_MAX_SPRITES      128
#define SCENE_MAX_MODELS       64
#define SCENE_MAX_TEXTS        128
#define LOGO_MAX_BUFFERS       8
#define MESH_BVH_MAX_NODES     31
#define SCENE_MAX_DEBUG_MSGS   32
#define SCENE_MAX_DEBUG_PROBES 32

/* Parse-time interned IDs for O(1) VM dispatch */
typedef enum {
    BVAR_NONE = 0,
    BVAR_TIME, BVAR_DT, BVAR_PI, BVAR_WIDTH, BVAR_HEIGHT,
    BVAR_TRUE, BVAR_FALSE,
    BVAR_X, BVAR_Y, BVAR_Z, BVAR_HEADING, BVAR_SELF
} BuiltinVarId;

typedef enum {
    BFN_NONE = 0,
    BFN_SIN, BFN_COS, BFN_TAN, BFN_ASIN, BFN_ACOS, BFN_ATAN,
    BFN_ATAN2, BFN_DATAN2, BFN_DSIN, BFN_DCOS, BFN_RAD, BFN_DEG,
    BFN_ABS, BFN_SIGN, BFN_ROUND, BFN_MOD, BFN_SQRT, BFN_FLOOR, BFN_CEIL, BFN_FRACT,
    BFN_MIN, BFN_MAX, BFN_CLAMP, BFN_SMOOTHSTEP, BFN_POW, BFN_LERP,
    BFN_HSL, BFN_RGB,
    BFN_LEN, BFN_STR, BFN_FMT,
    BFN_VDOT, BFN_VCROSS, BFN_VNORM, BFN_VLEN,
    BFN_NOISE, BFN_FBM,
    BFN_KEY, BFN_KEY_PRESSED,
    BFN_MOUSE_X, BFN_MOUSE_Y, BFN_MOUSE_POS, BFN_MOUSE_RAW,
    BFN_MOUSE_WHEEL, BFN_MOUSE_DOWN, BFN_MOUSE_PRESSED, BFN_MOUSE_RAY, BFN_CAM_POS,
    BFN_RAND, BFN_FIND_NEAREST, BFN_COUNT_ACTORS, BFN_DISTANCE,
    BFN_ACTOR_X, BFN_ACTOR_Y, BFN_ACTOR_Z,
    BFN_SCENE_DIST, BFN_SCENE_NORMAL, BFN_SCENE_HIT,
    BFN_RAYCAST, BFN_RAYCAST_HIT, BFN_MESH_RAYCAST
} BuiltinFnId;

typedef enum {
    BCMD_NONE = 0,
    BCMD_FD, BCMD_BK, BCMD_RT, BCMD_LT, BCMD_PITCH, BCMD_DOWN, BCMD_ROLL,
    BCMD_PU, BCMD_PD, BCMD_HOME, BCMD_LOOK_AT, BCMD_PT, BCMD_ANCHOR,
    BCMD_ALIGN_UP, BCMD_ORIENT,
    BCMD_COLOR, BCMD_PEN_WIDTH, BCMD_GLOW, BCMD_BLEND, BCMD_MATERIAL,
    BCMD_DOT, BCMD_RECT, BCMD_TEXT, BCMD_SPRITE, BCMD_MODEL, BCMD_PRIM3D,
    BCMD_MODE, BCMD_PALETTE, BCMD_FX, BCMD_SDF_SHADER, BCMD_MAT_SHADER,
    BCMD_PLAY, BCMD_SYNTH, BCMD_CLEAR, BCMD_SKY, BCMD_LIGHT, BCMD_CAMERA,
    BCMD_EXPORT_MESH
} BuiltinCmdId;

/* ----------------------------------------------------------------------------
 *  Rendering Modes, Palettes, Primitives, FX
 * ---------------------------------------------------------------------------- */

typedef enum {
    RENDER_MODE_2D = 0,
    RENDER_MODE_RETRO = 1,
    RENDER_MODE_3D = 2
} RenderMode;

typedef enum {
    PALETTE_NONE = 0,
    PALETTE_PICO8 = 1,
    PALETTE_GAMEBOY = 2,
    PALETTE_CGA = 3,
    PALETTE_SUNSET = 4
} PaletteKind;

typedef enum {
    PRIM2D_SEGMENT = 1,
    PRIM2D_CIRCLE = 2,
    PRIM2D_RECT = 3,
    PRIM2D_TRIANGLE = 4
} Prim2DType;

typedef enum {
    LOGO_BLEND_ALPHA = 0,
    LOGO_BLEND_ADD = 1
} LogoBlendMode;

typedef enum {
    PRIM3D_SPHERE = 1,
    PRIM3D_CAPSULE = 2,
    PRIM3D_BOX = 3,
    PRIM3D_CYLINDER = 4,
    PRIM3D_CONE = 5,        /* p0=r0 (bottom), p1=height, p2=r1 (top, 0=pointed) */
    PRIM3D_TORUS = 6,
    PRIM3D_PIPE = 7,        /* p0=r_out, p1=r_in, p2=half_height */
    PRIM3D_WEDGE = 8,       /* p0=hx, p1=hy, p2=hz (slopes up along +Z) */
    PRIM3D_PRISM = 9,       /* p0=radius, p1=half_height, p2=sides */
    PRIM3D_ROUND_CONE = 10, /* p0=length (along fwd), p1=r0, p2=r1 */
    PRIM3D_EXTRUDE = 11,    /* p0=half_height, p1=poly_start, p2=poly_count */
    PRIM3D_REVOLVE = 12,    /* p0=radial_offset, p1=poly_start, p2=poly_count */
    PRIM3D_PLANE = 13,      /* p0=nx, p1=ny, p2=nz (local normal), extra=offset */
    PRIM3D_LOFT_SEG = 14,   /* p0=length (along fwd), p1=polyA_start, p2=polyB_start, p3=poly_count */
    PRIM3D_CUSTOM_SDF = 15  /* p0..p3=user params, custom_id=shape id for userSDF() */
} Prim3DType;

typedef enum {
    MAT3D_MATTE = 0,
    MAT3D_GLOSSY = 1,
    MAT3D_EMISSIVE = 2,
    MAT3D_STONE = 3,
    MAT3D_TILES = 4,
    MAT3D_SURFACE = 5,      /* General PBR-lite surface: rough, metallic, emissive, triplanar texture */
    MAT3D_CUSTOM = 6        /* Inline GLSL material_shader userMaterial() */
} Mat3DType;

typedef enum {
    OP3D_UNION = 0,
    OP3D_SMOOTH_UNION = 1,
    OP3D_CARVE = 2,
    OP3D_INTERSECT = 3,
    OP3D_SMOOTH_CARVE = 4,
    OP3D_SMOOTH_INTERSECT = 5,
    OP3D_GROUP_PUSH = 6,
    OP3D_GROUP_POP = 7,
    OP3D_SHELL = 8,
    OP3D_PAINT = 9,         /* Geometry-preserving material/color override volume */
    OP3D_BVH_SKIP = 10      /* Internal GPU-only union BVH bounding sphere skip (0 stack) */
} Op3DType;

typedef enum {
    ANCHOR_CENTER = 0,
    ANCHOR_BOTTOM = 1,
    ANCHOR_TOP = 2
} Anchor3D;

typedef struct {
    int type;       /* Prim2DType */
    float x0, y0;
    float x1, y1;
    float x2, y2;   /* Triangle 3rd vertex, rect (halfW, halfH), or GROUP_PUSH jumpEnd */
    float radius;   /* Segment half-width, circle radius, or rect angle (rad) */
    float round_r;  /* Rounded rect corner bevel radius */
    float r, g, b, a;
    float glow;
    int blend;      /* BlendModeKind */
    float smooth_k; /* 2D CSG smooth/paint blend radius */
    int op_type;    /* Op3DType (0=normal/union, 1..10=2D CSG ops & group push/pop) */
    /* General 2D domain(...) coordinate-space operator fields */
    float rep_x, rep_y;
    float rep_cx, rep_cy;
    float rep_radial;
    float radial_r;
    int dom_flags;  /* bit0=mirror X, bit1=mirror Y, bit3=flip handedness */
    float scale_x, scale_y;
    int tag;        /* User-defined collision/query bitmask (default 1, 0=skip) */
    int draw_seq;   /* Monotonic turtle draw order within frame (for -debug) */
    int actor_id;   /* 0 = world/top-level, >0 = ActorInstance.handle */
    char actor_name[24];
} Prim2D;

typedef struct {
    int type;       /* Prim3DType */
    float px, py, pz;
    float fx, fy, fz; /* Forward axis (unit) */
    float ux, uy, uz; /* Up axis (unit) */
    float p0, p1, p2; /* Dimensions */
    float r, g, b;
    int mat_type;   /* Mat3DType */
    float mat_param;/* Glossiness or emissive strength */
    float smooth_k;
    int op_type;    /* Op3DType */
    float round_r;  /* Bevel/rounding radius (r5.x) */
    float twist_k;  /* Local Y-axis twist radians/unit (r5.y) */
    float bend_k;   /* Local X/Y bend curvature (r5.z) */
    float extra;    /* Extra op parameter, e.g. plane offset (r5.w) */
    float metallic; /* General surface metallic [0..1] (r6.x) */
    float tex_slot; /* Material atlas slot [0..7], or -1 for untextured (r6.y) */
    float tex_scale;/* Triplanar texture scale (r6.z) */
    float emissive; /* Surface self-illumination strength (r6.w) */
    /* General domain(...) coordinate-space operator fields (r7..r10) */
    float rep_x, rep_y, rep_z;       /* Repetition spacing (r7.xyz) */
    float rep_radial;                /* Radial sector count around local Y (r7.w) */
    float rep_cx, rep_cy, rep_cz;    /* Finite repeat counts; 0=infinite (r8.xyz) */
    float dom_flags;                 /* Mirror bitmask: bit0=X, bit1=Y, bit2=Z (r8.w) */
    float scale_x, scale_y, scale_z; /* Non-uniform domain scale, default 1,1,1 (r9.xyz) */
    float p3;                        /* 4th param (loft count / custom_sdf p3) (r9.w) */
    float radial_r;                  /* Radial ring radius offset (r10.x) */
    float custom_id;                 /* Custom SDF or custom material ID (r10.y) */
    float mat_p0, mat_p1;            /* Extra material_shader params (r10.zw) */
    int tag;        /* User-defined collision/query bitmask (default 1, 0=skip) */
    int draw_seq;   /* Monotonic turtle draw order within frame (for -debug) */
    int actor_id;
    char actor_name[24];
} Prim3D;

typedef struct {
    char path[256];
    const char *inline_art; /* non-NULL for inline """...""" ASCII pixel-art sprites */
    float x, y, z;
    float size;
    float rotation;
    int cols, rows, frame;
    bool flip_x;
    float r, g, b, a;
    int draw_seq;   /* Monotonic turtle draw order within frame (for -debug) */
    int actor_id;
    char actor_name[24];
} PrimSprite;

typedef struct {
    char path[256];
    float px, py, pz;
    float fx, fy, fz;
    float ux, uy, uz;
    float scale;
    float r, g, b, a;
    bool wireframe;
    bool mirror_x;
    int draw_seq;   /* Monotonic turtle draw order within frame (for -debug) */
    int actor_id;
    char actor_name[24];
} PrimModel;

typedef struct {
    char text[128];
    float x, y, z;
    float size;
    float r, g, b, a;
    int align;          /* 0 = left, 1 = center, 2 = right */
    bool screen_space;  /* true = HUD pixel coords; false = world/turtle coords */
    int draw_seq;
    int actor_id;
    char actor_name[24];
} PrimText;

typedef struct {
    float bmin[3];
    float bmax[3];
    int left;       /* -1 for leaf */
    int right;      /* -1 for leaf */
    int tri_start;
    int tri_count;
} MeshBvhNode;

typedef struct {
    char path[256];
    const char *inline_art;
} MatTextureDesc;

typedef struct {
    char name[64];
    uint64_t content_hash;
    uint32_t version;
    float *positions;       /* 3 floats per vertex */
    float *normals;         /* 3 floats per vertex */
    unsigned char *colors;  /* 4 bytes RGBA per vertex */
    int *indices;           /* 3 ints per triangle (reordered in-place for BVH leaves) */
    int vert_count;
    int tri_count;
    float bmin[3];
    float bmax[3];
    MeshBvhNode bvh_nodes[MESH_BVH_MAX_NODES];
    int bvh_node_count;
} BakedMeshAsset;

typedef struct {
    BakedMeshAsset items[LOGO_MAX_BAKED_MESHES];
    int count;
} BakedMeshBank;

typedef struct SceneIR SceneIR;

typedef struct {
    char name[64];
    int width;
    int height;
    bool clear;
    bool rendered_this_frame;
    uint32_t version;
    SceneIR *scene;
} BufferPass;

typedef struct {
    BufferPass items[LOGO_MAX_BUFFERS];
    int count;
} BufferBank;

typedef struct {
    int kind; /* 0 = raycast, 1 = scene_hit point probe, 2 = mesh_raycast */
    float ox, oy, oz;
    float hx, hy, hz;
    float nx, ny, nz;
    bool hit;
    int tag;
} DebugProbeEvent;

typedef struct {
    float sx, sy, sz;
    float tx, ty, tz;
    char sender_name[24];
    int sender_id;
    char target_name[24];
    int target_id;
    char msg_name[24];
    bool is_broadcast;
} DebugMsgEvent;

struct SceneIR {
    RenderMode mode;
    int retro_w, retro_h;
    bool retro_fx_enabled;
    bool retro_dither;
    PaletteKind palette;
    float res_scale;        /* 0.0 = default; >0 = 3D/2D resolution scale factor */
    int custom_res_w, custom_res_h;

    float clear_r, clear_g, clear_b;
    float sky_top[3];
    float sky_bot[3];
    bool sky_gradient;

    /* 2D / Retro Camera */
    float cam2d_x, cam2d_y;
    float cam2d_zoom;
    float cam2d_rot;        /* degrees */
    bool cam2d_has_pos;

    /* Post-FX */
    bool crt_enabled;
    float crt_scanlines;
    float crt_curve;

    bool bloom_enabled;
    float bloom_strength;
    float bloom_radius;

    float vignette;

    bool fog_enabled;
    float fog_color[3];
    float fog_near;
    float fog_far;

    /* Optional user-authored GLSL 330 fragment shader (file path OR inline multiline source) */
    bool custom_shader_enabled;
    char custom_shader_path[256];
    const char *custom_shader_code;
    char custom_shader_tex[64]; /* Optional named buffer bound to uChannel1 */
    float custom_params[4];

    /* Optional inline GLSL hooks spliced into 3D raymarcher (`sdf_shader` & `material_shader`) */
    const char *sdf_shader_code;
    const char *mat_shader_code;

    /* Optional CPU custom SDF callback (`to user_sdf(x, y, z, p0, p1, p2, p3, id)`) */
    float (*eval_custom_sdf)(void *ud, float x, float y, float z,
                             float p0, float p1, float p2, float p3, int id);
    void *custom_sdf_ud;

    /* 3D Camera & Light */
    float cam_pos[3];
    float cam_look[3];
    float cam_fov;

    float light_dir[3];
    float light_color[3];
    bool light_shadows;

    /* Emitted primitives for current frame */
    Prim2D prims2d[SCENE_MAX_2D_PRIMS];
    int prim2d_count;

    Prim3D prims3d[SCENE_MAX_3D_PRIMS];
    int prim3d_count;

    float poly_pts[SCENE_MAX_POLY_PTS * 2]; /* (x, y) pairs for 3D extrude/revolve profiles */
    int poly_pt_count;

    MatTextureDesc mat_textures[SCENE_MAX_MAT_TEXTURES];
    int mat_texture_count;

    const BakedMeshBank *baked_meshes; /* Owned by LogoVM */
    const BufferBank *buffers;         /* Owned by LogoVM */

    PrimSprite sprites[SCENE_MAX_SPRITES];
    int sprite_count;

    PrimModel models[SCENE_MAX_MODELS];
    int model_count;

    PrimText texts[SCENE_MAX_TEXTS];
    int text_count;

    int total_draw_ops; /* Total ordered draw commands emitted this frame */

    /* Actor & query debug telemetry (populated every frame for -debug inspector) */
    int live_actor_count;
    int frame_msg_count;
    DebugMsgEvent debug_msgs[SCENE_MAX_DEBUG_MSGS];
    int debug_msg_count;
    DebugProbeEvent debug_probes[SCENE_MAX_DEBUG_PROBES];
    int debug_probe_count;
};

/* ----------------------------------------------------------------------------
 *  Runtime Values
 * ---------------------------------------------------------------------------- */

typedef enum {
    VAL_NUM = 0,
    VAL_COLOR,
    VAL_VEC3,
    VAL_STR,
    VAL_SYM
} ValType;

typedef struct {
    ValType type;
    double num;
    float vec[LOGO_MAX_LIST]; /* COLOR (rgba), VEC3 (xyz), or numeric list */
    int list_len;
    char str[64];
    const char *long_str;     /* Non-NULL for multiline / long string literals owned by AST */
} LogoVal;

/* ----------------------------------------------------------------------------
 *  AST Types
 * ---------------------------------------------------------------------------- */

typedef enum {
    EXPR_NUM,
    EXPR_COLOR,
    EXPR_STR,
    EXPR_IDENT,
    EXPR_LIST,
    EXPR_INDEX,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL
} ExprKind;

typedef enum {
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_EQ, OP_NEQ, OP_LT, OP_LTE, OP_GT, OP_GTE,
    OP_AND, OP_OR,
    OP_NEG, OP_NOT
} OpKind;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
    char name[LOGO_MAX_IDENT]; /* empty if positional */
    Expr *value;
} CallArg;

struct Expr {
    ExprKind kind;
    int line;
    union {
        double num;
        float color[4];
        struct {
            char small[64];
            char *heap; /* non-NULL for multiline """...""" strings */
        } str;
        struct {
            char ident[LOGO_MAX_IDENT];
            int bvar_id; /* BuiltinVarId */
        } ident_ex;
        struct {
            Expr **items;
            int count;
        } list;
        struct {
            char name[LOGO_MAX_IDENT];
            Expr *index;
        } index;
        struct {
            OpKind op;
            Expr *operand;
        } unary;
        struct {
            OpKind op;
            Expr *left;
            Expr *right;
        } binary;
        struct {
            char name[LOGO_MAX_IDENT];
            int fn_id;   /* BuiltinFnId */
            CallArg *args;
            int arg_count;
        } call;
    } as;
};

typedef struct {
    Stmt **items;
    int count;
    int cap;
} StmtList;

typedef enum {
    STMT_LET,
    STMT_ASSIGN,
    STMT_INDEX_ASSIGN,
    STMT_IF,
    STMT_REPEAT,
    STMT_WHILE,
    STMT_PROC,
    STMT_ON_FRAME,
    STMT_ACTOR_DEF,
    STMT_ON_MSG,
    STMT_SPAWN,
    STMT_DESPAWN,
    STMT_SEND,
    STMT_STOP,
    STMT_CMD,
    STMT_BLOCK_CMD /* branch [...], at x y [...], fill [...], smooth k [...], carve [...] */
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    union {
        struct {
            char name[LOGO_MAX_IDENT];
            Expr *init;
        } let_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            OpKind compound_op; /* OP_EQ = plain '=', else += -= *= /= */
            Expr *value;
        } assign_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            Expr *index;
            OpKind compound_op;
            Expr *value;
        } index_assign_stmt;
        struct {
            Expr *cond;
            StmtList then_branch;
            StmtList else_branch;
        } if_stmt;
        struct {
            Expr *count;
            char iter_var[LOGO_MAX_IDENT]; /* empty if no 'with i' */
            StmtList body;
        } repeat_stmt;
        struct {
            Expr *cond;
            StmtList body;
        } while_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            char params[LOGO_MAX_PARAMS][LOGO_MAX_IDENT];
            int param_count;
            StmtList body;
        } proc_stmt;
        struct {
            char dt_param[LOGO_MAX_IDENT];
            StmtList body;
        } on_frame_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            StmtList fields;
            StmtList handlers;
        } actor_def_stmt;
        struct {
            char msg_name[LOGO_MAX_IDENT];
            char params[LOGO_MAX_PARAMS][LOGO_MAX_IDENT];
            int param_count;
            StmtList body;
        } on_msg_stmt;
        struct {
            Expr *count; /* NULL means 1 */
            char actor_name[LOGO_MAX_IDENT];
            bool at_here;
            char iter_var[LOGO_MAX_IDENT];
            StmtList init_body;
        } spawn_stmt;
        struct {
            bool is_broadcast;
            Expr *target; /* handle expr for send, actor type sym for broadcast */
            char msg_name[LOGO_MAX_IDENT];
            CallArg *args;
            int arg_count;
        } send_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            int cmd_id;  /* BuiltinCmdId */
            CallArg *args;
            int arg_count;
        } cmd_stmt;
        struct {
            char name[LOGO_MAX_IDENT];
            CallArg *args;
            int arg_count;
            StmtList body;
        } block_cmd_stmt;
        Expr *ret_expr;  /* Optional return value for STMT_STOP / `return expr` */
    } as;
};

typedef struct {
    StmtList top_level;
    char error[LOGO_MAX_ERR];
    bool has_error;
} LogoProgram;

/* ----------------------------------------------------------------------------
 *  Host Input Callback Interface (decouples VM from raylib for unit testing)
 * ---------------------------------------------------------------------------- */

typedef struct {
    bool (*is_key_down)(const char *key_name);
    bool (*is_key_pressed)(const char *key_name);
    bool (*is_mouse_down)(int button);
    bool (*is_mouse_pressed)(int button);
    void (*play_sound)(const char *path, float volume, float pitch);
    void (*play_synth)(int wave, float freq, float slide, float dur, float vol, float duty);
    float mouse_x;
    float mouse_y;
    float mouse_wheel;
    int view_w;
    int view_h;
} LogoHostInput;

/* ----------------------------------------------------------------------------
 *  VM State
 * ---------------------------------------------------------------------------- */

typedef struct {
    char name[LOGO_MAX_IDENT];
    LogoVal val;
} LogoVar;

typedef struct {
    /* 2D/3D shared position & color/material */
    float x, y, z;
    float heading; /* 2D heading in degrees (0 = up / +Y in 2D, 0 = up in retro) */

    /* 3D orthonormal frame */
    float fx, fy, fz; /* forward */
    float ux, uy, uz; /* up */
    float rx, ry, rz; /* right */

    bool pen_down;
    float color[4];
    float pen_width;
    float glow;
    int blend;

    int mat_type;
    float mat_param;
    float metallic;
    int tex_slot;
    float tex_scale;
    float emissive;
    float mat_custom_id;
    float mat_p0, mat_p1;
    float smooth_k;
    int op_type;
    float twist_k;
    float bend_k;
    /* General domain(...) state */
    float rep_x, rep_y, rep_z;
    float rep_cx, rep_cy, rep_cz;
    float rep_radial;
    float radial_r;
    int dom_mirror;
    float scale_x, scale_y, scale_z;
    int anchor; /* Anchor3D */
    int tag;    /* User-defined collision/query bitmask (default 1) */
} TurtleState;

typedef struct {
    bool alive;
    bool pending_despawn;
    uint32_t handle;
    int def_index;
    TurtleState turtle;
    LogoVar fields[LOGO_MAX_ACTOR_FIELDS];
    int field_count;
} ActorInstance;

typedef struct {
    bool is_broadcast;
    uint32_t target_handle;
    int target_def;
    char msg_name[LOGO_MAX_IDENT];
    LogoVal args[LOGO_MAX_MSG_ARGS];
    int arg_count;
    /* Sender info for -debug message visualization */
    float sender_x, sender_y, sender_z;
    uint32_t sender_handle;
    char sender_name[24];
} ActorMessage;

typedef struct {
    LogoProgram *prog;
    Stmt *procs[LOGO_MAX_PROCS];
    int proc_count;
    Stmt *on_frame;

    /* Actor definitions, live pool, and message mailbox */
    Stmt *actor_defs[LOGO_MAX_ACTOR_DEFS];
    int actor_def_count;
    ActorInstance actors[LOGO_MAX_ACTORS_LIVE];
    uint32_t next_actor_handle;
    int current_actor; /* -1 when running global code */
    int spawner_actor; /* -1 unless inside spawn [...] init block */
    ActorMessage msg_queue[LOGO_MAX_MESSAGES];
    int msg_count;

    /* Global variables (persist across frames!) */
    LogoVar globals[LOGO_MAX_VARS];
    int global_count;

    /* Local variable stack for procedures & repeat iterators */
    LogoVar locals[LOGO_MAX_VARS];
    int local_count;
    int frame_base[LOGO_MAX_STACK];
    int call_depth;
    bool stopping;
    LogoVal return_val;
    Stmt *user_sdf_proc;

    /* Zero-malloc scratch buffers & per-frame string arena */
    ActorMessage msg_batch[LOGO_MAX_MESSAGES];
    SceneIR *scratch_scene;
    bool scratch_in_use;
    BufferBank buffers;
    char str_arena[8192];
    int str_arena_pos;

    /* Turtle state + stack */
    TurtleState turtle;
    TurtleState turtle_stack[LOGO_MAX_TURTLE_STK];
    int turtle_sp;

    /* Active fill polygon recording */
    bool recording_fill;
    float fill_x[LOGO_MAX_FILL_PTS];
    float fill_y[LOGO_MAX_FILL_PTS];
    int fill_count;

    /* Active 2D profile recording for 3D extrude / revolve / loft section */
    bool recording_profile;
    float prof_x[LOGO_MAX_PROFILE_PTS];
    float prof_y[LOGO_MAX_PROFILE_PTS];
    int prof_count;
    float prof_tx, prof_ty, prof_heading;

    /* Active loft recording (`loft [ section [...] ... ]`) */
    bool recording_loft;
    int loft_count;
    float loft_pos[LOGO_MAX_LOFT_SECTIONS][3];
    float loft_fwd[LOGO_MAX_LOFT_SECTIONS][3];
    float loft_up[LOGO_MAX_LOFT_SECTIONS][3];
    float loft_pts_x[LOGO_MAX_LOFT_SECTIONS][LOGO_MAX_PROFILE_PTS];
    float loft_pts_y[LOGO_MAX_LOFT_SECTIONS][LOGO_MAX_PROFILE_PTS];
    int loft_pt_counts[LOGO_MAX_LOFT_SECTIONS];

    /* Frame timing */
    double time;
    double dt;
    LogoHostInput input;

    /* Persistent mode/FX settings configured at init */
    SceneIR base_scene;
    SceneIR scene;
    BakedMeshBank baked_meshes;

    char error[LOGO_MAX_ERR];
    bool has_error;
    uint32_t rng_state;
} LogoVM;

/* Parser API */
LogoProgram *logo_parse(const char *source);
void logo_program_free(LogoProgram *prog);

/* VM API */
void logo_vm_init(LogoVM *vm, LogoProgram *prog);
void logo_vm_free(LogoVM *vm);
void logo_vm_run_init(LogoVM *vm, LogoHostInput input);
void logo_vm_run_frame(LogoVM *vm, double time, double dt, LogoHostInput input);

/* Helper */
void logo_scene_defaults(SceneIR *s);

#endif /* LOGO_LANG_H */
