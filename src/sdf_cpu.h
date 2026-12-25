#ifndef SDF_CPU_H
#define SDF_CPU_H

#include "logo_lang.h"
#include <stdbool.h>

typedef struct {
    float dist;
    float nx, ny, nz;
    float r, g, b;
    int tag;
    int actor_id;
} SdfQueryResult;

/* Exact CPU mirror of FRAG_SCENE_3D mapScene(p) with bitmask tag filtering.
 * mask == 0 matches all primitives; otherwise matches (prim.tag & mask) != 0. */
float sdf_scene_dist_masked(const SceneIR *s, float x, float y, float z, int mask);
float sdf_scene_dist(const SceneIR *s, float x, float y, float z);

void  sdf_scene_normal_masked(const SceneIR *s, float x, float y, float z, int mask,
                              float *nx, float *ny, float *nz);
void  sdf_scene_normal(const SceneIR *s, float x, float y, float z,
                       float *nx, float *ny, float *nz);

/* Full SDF query returning distance, normal, color, winning tag, and actor_id */
SdfQueryResult sdf_scene_query(const SceneIR *s, float x, float y, float z, int mask);

/* Sphere-tracing raycast against masked 3D SDF scene. Returns true on hit. */
bool  sdf_scene_raycast_masked(const SceneIR *s,
                               float ox, float oy, float oz,
                               float dx, float dy, float dz,
                               float max_dist, int mask,
                               float *out_t,
                               float out_hit[3],
                               float out_nor[3],
                               int *out_tag,
                               int *out_actor);

bool  sdf_scene_raycast(const SceneIR *s,
                        float ox, float oy, float oz,
                        float dx, float dy, float dz,
                        float max_dist,
                        float *out_t,
                        float out_hit[3],
                        float out_nor[3]);

/* Conservative world-space AABB enclosing all 3D SDF primitives in the scene */
void  sdf_scene_bounds(const SceneIR *s, float out_min[3], float out_max[3], float padding);

/* Tight world-space AABB & origin-centered bounding radius for a single Prim3D.
 * Returns false if the primitive is unbounded (plane, custom_sdf, infinite repeat). */
bool  sdf_prim3d_aabb(const SceneIR *s, const Prim3D *pr,
                      float out_min[3], float out_max[3], float *out_origin_r);

/* Bounding sphere for Prim3D slice [start, end). Returns false if unbounded (e.g. unioned plane). */
bool  sdf_group_bounding_sphere(const SceneIR *s, int start, int end,
                                float *cx, float *cy, float *cz, float *radius);

/* Surface Nets triangle mesh extracted from the 3D SDF (normals + baked vertex colors) */
typedef struct {
    float *positions;      /* 3 floats per vertex */
    float *normals;        /* 3 floats per vertex */
    unsigned char *colors; /* 4 bytes RGBA per vertex */
    int   *indices;        /* 3 ints per triangle */
    int    vert_count;
    int    tri_count;
} SdfMesh;

SdfMesh sdf_mesh_extract(const SceneIR *s, const float bmin[3], const float bmax[3], int res);
void    sdf_mesh_free(SdfMesh *m);

/* Export mesh buffers or live SceneIR to Wavefront .obj, binary .stl, or glTF 2.0 binary .glb */
bool    sdf_export_mesh_data(const SdfMesh *m, const char *path);
bool    sdf_export_mesh(const SceneIR *s, const char *path, int res,
                        const float *opt_min, const float *opt_max,
                        int *out_verts, int *out_tris);

/* Exact Moller-Trumbore ray-triangle queries against baked `mesh "id"` & `.obj` models */
bool    sdf_mesh_raycast_named(const SceneIR *s, const char *name_or_path,
                               float ox, float oy, float oz,
                               float dx, float dy, float dz,
                               float max_dist,
                               const float opt_pos[3], float scale,
                               float *out_t, float out_hit[3], float out_nor[3]);

bool    sdf_mesh_raycast_scene(const SceneIR *s,
                               float ox, float oy, float oz,
                               float dx, float dy, float dz,
                               float max_dist,
                               float *out_t, float out_hit[3], float out_nor[3],
                               int *out_model_idx, int *out_actor);

/* Build in-place 31-node spatial BVH + tight AABB over an indexed triangle mesh */
void    sdf_build_mesh_bvh(const float *positions, int *indices,
                           int vert_count, int tri_count,
                           float out_bmin[3], float out_bmax[3],
                           MeshBvhNode out_nodes[MESH_BVH_MAX_NODES],
                           int *out_node_count);

/* Exact 2D CPU SDF Queries (matching FRAG_SCENE_2D: CSG, round_r, domain, tags) */
float          sdf_scene2d_dist_masked(const SceneIR *s, float x, float y, int mask);
void           sdf_scene2d_normal_masked(const SceneIR *s, float x, float y, int mask,
                                         float *nx, float *ny);
SdfQueryResult sdf_scene2d_query(const SceneIR *s, float x, float y, int mask);
bool           sdf_scene2d_raycast_masked(const SceneIR *s,
                                          float ox, float oy,
                                          float dx, float dy,
                                          float max_dist, int mask,
                                          float *out_t,
                                          float out_hit[2],
                                          float out_nor[2],
                                          int *out_tag,
                                          int *out_actor);
bool           sdf_group2d_bounding_box(const SceneIR *s, int start, int end,
                                        float *cx, float *cy, float *hx, float *hy);

/* Deterministic 3D value noise & FBM (exact CPU mirror of shader vnoise3 / fbm3) */
float   sdf_vnoise3(float x, float y, float z);
float   sdf_fbm3(float x, float y, float z, int octaves);

#endif /* SDF_CPU_H */
