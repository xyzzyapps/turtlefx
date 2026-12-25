# TurtleFX — Modern Logo Shader Engine

> **Made with Gemini Neon** ✨  
> 🚀 **[Play Live WebAssembly Engine & Slow-Mo Debugger in Your Browser](https://xyzzyapps.github.io/turtlefx/)** · 📘 **[Complete Single-Page Language Reference](https://xyzzyapps.github.io/turtlefx/language.html)**

A lightweight **C11 + raylib 5.5** game renderer scripted in a **modern Logo dialect** whose entire OpenGL 3.3 GPU shader pipeline — **Retro Pixel**, **2D Vector SDF**, **3D SDF Raymarching**, and **Cross-Mode Post-FX** — is completely abstracted away from the user.

![TurtleFX Showcase](assets/screenshot.png)

| Scoped 3D CSG, Surface Nets Meshes & Shadows (`08_csg_dungeon.logo`) | `domain`, `loft`, Inline GLSL & `mesh_raycast` (`09_advanced_operators.logo`) |
|---|---|
| ![CSG Dungeon](docs/assets/csg_dungeon.png) | ![Advanced Operators](docs/assets/advanced_operators.png) |

![TurtleFX -debug BVH Bounding Spheres and Live Raycast Probes](docs/assets/debug_probes.png)

---

## Highlights

- **4 Rendering Styles, Zero GLSL Written by the User**
  1. **Retro Pixel (`mode retro(320, 180)`)** — Integer-snapped pixel turtle, ear-clipped concave polygon fills, indexed palettes (`pico8`, `gameboy`, `cga`, `sunset`), and CRT barrel/scanline shaders.
  2. **Modern 2D (`mode 2d`)** — Resolution-independent 2D Signed Distance Field strokes, shapes, and scoped 2D CSG (`solid`, `carve`, `intersect`, `smooth`, `smooth_carve`, `smooth_intersect`, `shell`, `paint`), exponential neon glow halos, additive blending, and 2-pass separable Gaussian bloom.
  3. **3D Raymarching, Orthogonal CSG, Inline GLSL Hooks, Surface Nets Meshes & 2.5D Sprites (`mode 3d`)** — Full 3D orthonormal turtle frame (`pitch`, `yaw`, `roll`, `orient`, `align_up`), up to 512 analytical 3D SDF primitives (`sphere`, `capsule`, `box`, `cylinder`, `cone` frustum, `torus`, `pipe`, `wedge`, `prism`, `round_cone`, `plane`, 2D→3D `extrude`, `revolve`, & multi-section `loft [ section [...] ... ]`, plus `round:` bevels), GPU `domain(repeat:, count:, radial:, radius:, scale:, mirror:, twist:, bend:)` coordinate-space transforms in 1 primitive slot, scoped CSG groups (`solid` with automatic GPU bounding-sphere culling, `carve`, `intersect`, `smooth`, `smooth_carve`, `smooth_intersect`, `shell`, `paint`), general PBR `surface` + triplanar `texture` materials (`.png` or inline `"""..."""` ASCII art), inline GLSL `sdf_shader` (`custom_sdf`) & `material_shader` (`material custom`) hooks, unified CPU SDF & triangle queries (`tag`, `scene_dist`, `scene_hit`, `raycast_hit`, `mesh_raycast`), Surface Nets `mesh("id") [...]` baking & `.obj`/`.stl`/`.glb` export, shared directional shadow mapping + soft SDF shadows, dynamic emissive bounce lights — depth-composited cleanly with native raylib **`.obj` / `.glb` 3D models** (`model(...)`) and **2.5D pixel-art billboard sprites** (`sprite(...)`).
  4. **Cross-Mode Post-FX** — Route any 2D or 3D Logo scene through `fx retro(...)`, 4×4 Bayer ordered dithering, distance fog, bloom, CRT curvature, and vignette in two lines of Logo.
- **Live Hot-Reloading** — Edit and save any `.logo` script while the engine is running to update the scene instantaneously with on-screen syntax/runtime error overlays.

---

## Build & Run

Requires **CMake 3.20+**, a C11 compiler (`gcc` / `clang` / MSVC), and **raylib 5.x**.

```powershell
cmake -B build -G Ninja
cmake --build build
.\build\turtlefx.exe
```

Run a specific `.logo` script, launch the **slow-motion visual turtle debugger** (`-debug`), export a 3D SDF scene to `.obj` / `.stl` / `.glb` (`--export`), or run the headless test suite:

```powershell
.\build\turtlefx.exe examples\09_advanced_operators.logo
.\build\turtlefx.exe -debug examples\09_advanced_operators.logo
.\build\turtlefx.exe -debug --speed 0.1 examples\07_hades_courtyard.logo
.\build\turtlefx.exe --export examples\09_advanced_operators.logo out.glb --res 48
.\build\turtlefx.exe --verify
```

---

## Controls

| Key | Action |
|---|---|
| `1` – `9` | Switch live between built-in examples (`Retro Arcade`, `Neon 2D`, `3D Crystal Tree`, `Retro 3D`, `Custom GLSL Shader`, `Actor Swarm`, `Hades Isometric 3D`, `CSG Dungeon`, `Advanced Operators`) |
| `WASD` / `Arrows` | Move / Orbit (`01_retro_arcade`, `06_actor_swarm`, `07_hades_courtyard` isometric, `08_csg_dungeon` SDF physics, `09_advanced_operators`) |
| `Space` / `Shift` / `E` | Fire / 3-Hit Sword Slash (`Space`), Fiery Dash (`Shift`), Bloodstone Cast (`E`) |
| `F5` (or `-debug` flag) | Toggle **Slow-Motion Turtle, Actor & Query Debugger** (live turtle reticle with actor owner tags, analog/digital simulated clock, `send`/`broadcast` message arrows, `solid [...]` BVH bounding spheres, and `raycast` / `mesh_raycast` / `scene_hit` probe beams & normals) |
| `Tab` · `,` / `.` · `N` · `-` / `+` · `Backspace` | In Debug Mode: Pause/Resume clock, step 1 turtle op back/forward, step +1 frame, adjust speed, replay frame from step 0 |
| `R` | Reload active `.logo` script manually (also auto hot-reloads on file save) |
| `H` | Toggle HUD overlay |
| `F12` / `P` | Save in-game screenshot (`screenshot_001.png`, ...) |

---

## Modern Logo Quick Reference

```logo
mode 3d
sky gradient(#0b1120, #312e81)
light sun(dir: [-1, -2, -1], color: #ffe8cc, shadows: soft)
fx bloom(strength: 0.55, radius: 10)

to tree(len, radius, depth)
  if depth == 0 [
    material emissive(#38bdf8, strength: 2.2)
    sphere(radius * 2.4)
    stop
  ]
  material matte(#6b4423)
  capsule(len, radius)
  fd len
  branch [ roll 15   pitch 28  tree(len * 0.72, radius * 0.72, depth - 1) ]
  branch [ roll 135  pitch 30  tree(len * 0.70, radius * 0.72, depth - 1) ]
  branch [ roll 255  pitch 26  tree(len * 0.68, radius * 0.72, depth - 1) ]
end
```

- **Modes & Shaders**: `mode retro(w, h) | 2d(scale:) | 3d(scale:)`, `palette pico8 | gameboy | cga | sunset`, `fx crt(...)`, `fx bloom(...)`, `fx retro(...)`, `fx fog(...)`, `fx vignette(...)`, `fx resolution(scale: | w, h)`, `fx shader("my.fs", amount: ..., speed: ..., tex: "buf")`, `buffer("id", w, h, clear: true|false) [ ... ]`
- **Actors & Messaging**: `actor name ... end`, `spawn [N] name [here] [with i] [...]`, `despawn`, `send target msg(...)`, `broadcast name msg(...)`, `find_nearest(name, radius: R)`, `count_actors(name)`, `look_at target`, `distance(target)`
- **Audio (WAV & Zero-Asset Synth)**: `play("examples/sfx/laser.wav", volume: 0.6, pitch: 1.0)`, `synth(sine|square|saw|triangle|noise, freq, dur, vol, slide:, duty:)` (alias `tone`)
- **2D / Retro Turtle, Camera, Text & 2D CSG**: `fd`, `bk`, `rt`, `lt`, `pu`, `pd`, `dot`, `circle`, `rect(w, h, round:)`, `text("str", size:, align: left|center|right, screen: true|false)` (`label`), `camera(pos: [x, y], zoom:, rot:)`, `domain(repeat:, count:, radial:, radius:, scale:, mirror:) [...]`, `fill [ ... ]`, `solid [...]`, `carve [...]`, `intersect [...]`, `smooth k [...]`, `smooth_carve k [...]`, `smooth_intersect k [...]`, `shell t [...]`, `paint(blend:) [...]`, `color`, `pen_width`, `glow`, `blend add | alpha`
- **3D Turtle, CSG, Profiles, Lofts, Domains, Inline GLSL & Assets**: `pitch`, `yaw`, `roll`, `orient(fwd, up)`, `align_up(nx, ny, nz)`, `anchor bottom|top|center`, `sphere`, `capsule`, `box`, `cylinder`, `cone(r0, r1, h)`, `torus`, `pipe`, `wedge`, `prism`, `round_cone`, `plane`, `extrude(h) [...]`, `revolve [...]`, `loft [ section [...] ... ]` (`pt(x, y)`), `custom_sdf(id, p0..p3, bound:)`, `round:`, `domain(repeat:, count:, radial:, radius:, scale:, mirror:, twist:, bend:) [...]`, `sdf_shader """..."""` (+ optional `to user_sdf(x,y,z,p0..p3,id)` CPU parity), `material_shader """..."""`, `material surface(...) | texture("file_or_buffer") | custom(id, color, p0..p3) | matte | glossy | emissive | stone | tiles(...)`, `solid [...]`, `smooth k [...]`, `carve [...]`, `intersect [...]`, `smooth_carve k [...]`, `smooth_intersect k [...]`, `shell t [...]`, `paint(blend:) [...]`, `twist k [...]`, `bend k [...]`, `mesh("id", res:) [...]`, `export_mesh("out.obj" | "out.stl" | "out.glb")`, `sprite("file_or_buffer", ...)`, `model(...)`, `light sun(...)`, `camera(...)`
- **2D & 3D SDF, Mesh, Input & Math/Noise Queries**: `tag(bits) [...]`, `scene_dist(pos, mask:)`, `scene_normal(pos, mask:)`, `scene_hit(pos, mask:)`, `raycast(origin, dir, max_dist:, mask:)`, `raycast_hit(...)` (auto-dispatches in both 2D and 3D!), `mesh_raycast([name_or_path,] origin, dir, max_dist:)`, `mouse_x()`, `mouse_y()`, `mouse_pos()`, `mouse_raw()`, `mouse_wheel()`, `mouse_down(btn)`, `mouse_pressed(btn)`, `mouse_ray()`, `cam_pos()`, `vdot`, `vcross`, `vnorm`, `vlen`, `noise`, `fbm`, `smoothstep`, `len`, `str`, `fmt`
- **Scoped Transforms & Patterns**: `branch [...]`, `at x y [z] [...]`, `offset x y [z] [...]`, `mirror x|y|z [...]`, `grid(nx, nz, dx, dz) [...]`, `polar(n, radius) [...]`
- **State, Strings, Vectors & Control Flow**: `let x = 0`, `let arr = [1, 2, 3]`, component-wise vector `+ - * /`, string `+` concat & `==`/`!=`, `"""multiline string"""`, `if ... [ ... ] else [ ... ]`, `repeat N with i [ ... ]`, `while ... [ ... ]`, `to name(...) ... return expr end`, `on frame(dt) ... end`

---

## Architecture

```text
 .logo Script ──► Lexer/Parser (AST) ──► Logo VM & 2D/3D Turtle ──► SceneIR ──► RGBA32F Data Textures ──► 5 GLSL 330 Shaders
```

- **`src/logo_parser.c`** — Lexer and recursive-descent AST parser supporting chained bare commands, `[ ... ]` scoped blocks, list indexing, and named shader parameters.
- **`src/logo_vm.c`** — Executes scripts each frame, maintains 2D/3D orthonormal turtle state, ear-clips concave `fill` polygons, builds scoped CSG bounding spheres, and emits flat `Prim2D` / `Prim3D` / baked `Mesh` buffers.
- **`src/sdf_cpu.c`** — Exact CPU SDF mirror powering tagged `scene_dist` / `scene_hit` / `raycast_hit`, exact Möller–Trumbore `mesh_raycast` (baked `mesh` + `.obj` + `.glb`), and the Surface Nets `.obj` / `.stl` / `.glb` / in-memory `mesh` extractor.
- **`src/renderer.c` & `src/shaders.h`** — Uploads up to 512 3D primitives & 1024 profile vertices via `RGBA32F` textures (`texelFetch`), splices inline `sdf_shader`/`material_shader` hooks, renders a shared `1024×1024` directional shadow map across models & SDFs, and manages all OpenGL 3.3 / WebGL 2.0 passes.

---

## Credits & Attribution

- **Author**: **Xyzzy Apps** ([@xyzzyapps](https://github.com/xyzzyapps) · `xyzzyapps@gmail.com`)
- **Built with**: Made with **Gemini Neon**

## License

Licensed under the **[PolyForm Noncommercial License 1.0.0](LICENSE)**.  
Copyright © 2026 Xyzzy Apps. Noncommercial use only — see [LICENSE](LICENSE) for full terms.
