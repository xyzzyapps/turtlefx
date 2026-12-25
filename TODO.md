# TurtleFX — Orthogonal Operator Roadmap (TODO)

Design principle: **prefer small, general, composable operators over hardcoded presets.**
Instead of baking in fixed game physics controllers, fixed collision layer names, fixed material enums, or fixed architectural macros, every engine addition should expose a reusable primitive or operator that Logo scripts can combine freely.

---

## Implemented Core Operators (Reference)

- **3D & 2D CSG & Volume Operators:** `solid [...]` (scoped CSG stack with automatic 3D GPU bounding-sphere & 2D GPU AABB skip), `carve`, `intersect`, `smooth`, `smooth_carve`, `smooth_intersect`, `shell`, `paint [...]` (geometry-preserving material/color volume), `plane(normal, offset)` (arbitrary half-space slicing). Both `mode 3d` and `mode 2d` / `mode retro` support scoped `solid` / `shell` CSG.
- **Primitives, Profiles, Lofts & Text:** `dot`/`circle`, `rect(w, h, round:)`, `fill [...]`, `text(str, size:, align:, screen:)` (`label`), `sphere`, `capsule`, `box`, `cylinder`, `cone` (frustum), `torus`, `pipe`, `wedge`, `prism`, `round_cone`, `extrude [...]`, `revolve [...]`, `loft [ section [...] ... ]` (smooth multi-profile 3D interpolation across turtle frames) + `round:` beveling.
- **Coordinate-Space, Camera & Transform Operators:** `domain(repeat:, count:, radial:, radius:, scale:, mirror:, twist:, bend:) [...]` (1 GPU primitive slot across both 2D and 3D!), 2D & 3D `camera(...)` (`pos`, `zoom`, `rot` in 2D/Retro; `pos`, `look`, `fov` in 3D), `at`, `offset`, `branch`, `orient(fwd, up)`, `align_up(nx, ny, nz)`, `anchor`, `mirror` (exact handedness reflection across 2D, 3D SDFs, and 3D meshes), `grid`, `polar`, `twist`, `bend`.
- **Offscreen Render-to-Texture Buffers & Resolution Control:** `buffer("id", w, h, clear: true|false) [ ... ]` (renders isolated 2D/Retro/3D sub-scenes or persistent accumulation canvases, usable directly in `sprite("id")`, `material texture("id")`, and `fx shader(..., tex: "id")` via `uChannel1`), plus `fx resolution(scale: | w, h)` and `mode 3d(scale:)`.
- **Materials & Inline GLSL Hooks:** General PBR `material surface(rough:, metallic:, emissive:, texture:, scale:)` + triplanar `material texture(...)` (`.png` files, named `buffer`s, and inline `"""..."""` ASCII pixel art), plus inline `sdf_shader """..."""` (`custom_sdf(...)` with optional `to user_sdf(...)` CPU parity) and `material_shader """..."""` (`material custom(...)`) spliced directly into the 3D raymarcher (with non-blocking WebGL `KHR_parallel_shader_compile` polling).
- **Unified 2D/3D Queries, Math/Noise, Vectors & Input:** `tag(bits) [...]` (user-defined bitmasks) + filtered `scene_dist`, `scene_normal`, `scene_hit`, `raycast`, `raycast_hit` across **both 2D and 3D** SDFs, exact BVH-accelerated Möller–Trumbore `mesh_raycast` against baked `mesh("id")` / `.obj` / `.glb` assets, mode-matched `mouse_x()`, `mouse_y()`, `mouse_pos()`, `mouse_raw()`, `mouse_wheel()`, `mouse_down()`, `mouse_pressed()`, 3D `mouse_ray()` & `cam_pos()`, `return expr` user functions, string `+`/`==`, component-wise vector arithmetic, `vdot`, `vcross`, `vnorm`, `vlen`, `noise`, `fbm`, `smoothstep`, `len`, `str`, `fmt`.
- **Zero-Asset Procedural Audio & WAV Playback:** `synth(sine|square|saw|triangle|noise, freq, dur, vol, slide:, duty:)` (cached 44.1 kHz PCM synthesis on Desktop & WebAudio) + `play("file.wav", volume:, pitch:)`.
- **Unified Mesh Assets, Shared Shadows & Export:** `mesh("id", res:) [...]` (coarse-to-fine narrow-band Surface Nets with normals, vertex colors & in-place 31-node triangle BVH) → instanced via `model("id")` with a dirty-hash-cached `1024×1024` directional shadow map across SDFs & models, and exported via `export_mesh(...)` / `--export` to `.obj`, `.stl`, and binary glTF 2.0 `.glb`.
- **Visual Slow-Mo Debugger (`-debug` / `F5`):** Live turtle step-through, simulated clock, actor message arrows, `solid [...]` bounding-sphere wireframes (`BVH`), and live `raycast` / `scene_hit` / `mesh_raycast` probe beams & hit normals.

---

## Future Optional Enhancements

- [ ] **Optional `manifoldc` Exact Polygonal CSG Backend for `mesh("id") [...]`**
  - Behind a CMake flag (`-DTURTLEFX_WITH_MANIFOLD=ON`, native + Emscripten WASM), add an exact sharp-edge polygonal CSG evaluator for `mesh("id", backend: manifold) [...]` supporting watertight `union`, `carve`, `intersect`, `extrude`, `revolve`, `hull`, `slice`, and `trim_by_plane` using the exact same Logo syntax and `model("id")` / `export_mesh` pipeline.
