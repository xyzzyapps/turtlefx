# TurtleFX — Orthogonal Operator Roadmap (TODO)

Design principle: **prefer small, general, composable operators over hardcoded presets.**
Instead of baking in fixed game physics controllers, fixed collision layer names, fixed material enums, or fixed architectural macros, every engine addition should expose a reusable primitive or operator that Logo scripts can combine freely.

---

## Implemented Core Operators (Reference)

- **3D & 2D CSG & Volume Operators:** `solid [...]` (scoped CSG stack with automatic 3D GPU bounding-sphere skip), `carve`, `intersect`, `smooth`, `smooth_carve`, `smooth_intersect`, `shell`, `paint [...]` (geometry-preserving material/color volume), `plane(normal, offset)` (arbitrary half-space slicing). Both `mode 3d` and `mode 2d` / `mode retro` support scoped `solid` / `shell` CSG.
- **Primitives, Profiles & Lofts:** `sphere`, `capsule`, `box`, `cylinder`, `cone` (frustum), `torus`, `pipe`, `wedge`, `prism`, `round_cone`, `extrude [...]`, `revolve [...]`, `loft [ section [...] ... ]` (smooth multi-profile 3D interpolation across turtle frames) + `round:` beveling.
- **Coordinate-Space & Transform Operators:** `domain(repeat:, count:, radial:, radius:, scale:, mirror:, twist:, bend:) [...]` (1 GPU primitive slot for finite/infinite repetition, radial arrays, non-uniform scaling, mirroring, twist, and bend), `at`, `offset`, `branch`, `orient(fwd, up)`, `align_up(nx, ny, nz)`, `anchor`, `mirror`, `grid`, `polar`, `twist`, `bend`.
- **Materials & Inline GLSL Hooks:** General PBR `material surface(rough:, metallic:, emissive:, texture:, scale:)` + triplanar `material texture(...)` (`.png` files and inline `"""..."""` ASCII pixel art), plus inline `sdf_shader """..."""` (`custom_sdf(...)`) and `material_shader """..."""` (`material custom(...)`) spliced directly into the 3D raymarcher.
- **Unified Queries & Tagging:** `tag(bits) [...]` (user-defined bitmasks) + filtered `scene_dist`, `scene_normal`, `scene_hit`, `raycast`, `raycast_hit` on SDFs AND exact Möller–Trumbore `mesh_raycast` against baked `mesh("id")` / `.obj` / `.glb` assets.
- **Unified Mesh Assets, Shared Shadows & Export:** `mesh("id", res:) [...]` (Surface Nets with normals & vertex colors) → instanced via `model("id")` with a shared `1024×1024` directional shadow map across SDFs & models, and exported via `export_mesh(...)` / `--export` to `.obj`, `.stl`, and binary glTF 2.0 `.glb`. Primitive budget: `512` 3D primitives & `1024` profile vertices per frame.
- **Visual Slow-Mo Debugger (`-debug` / `F5`):** Live turtle step-through, simulated clock, actor message arrows, `solid [...]` bounding-sphere wireframes (`BVH`), and live `raycast` / `scene_hit` / `mesh_raycast` probe beams & hit normals.

---

## Future Optional Enhancements

- [ ] **Optional `manifoldc` Exact Polygonal CSG Backend for `mesh("id") [...]`**
  - Behind a CMake flag (`-DTURTLEFX_WITH_MANIFOLD=ON`, native + Emscripten WASM), add an exact sharp-edge polygonal CSG evaluator for `mesh("id", backend: manifold) [...]` supporting watertight `union`, `carve`, `intersect`, `extrude`, `revolve`, `hull`, `slice`, and `trim_by_plane` using the exact same Logo syntax and `model("id")` / `export_mesh` pipeline.
- [ ] **Configurable 3D Raymarch Resolution Scale**
  - Allow scripts to trade sharpness vs. framerate dynamically (e.g., `mode 3d(scale: 1.0)` or dynamic resolution scaling).
