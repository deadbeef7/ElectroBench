
# ElectroBench

**PS : For the Android, PSVITA and PSP versions check here : [ports repo](https://github.com/deadbeef7/ElectroBench-ports)** or the **[ports branch](https://github.com/deadbeef7/ElectroBench/tree/ports)**

ElectroBench is a 60+45+45 second long three-scene benchmark specifically designed to run on old and modern PCs.
All three scenes use OpenGL 3.3 core, GLSL 3.30, and C++, and make for compilation. It is designed to be a replacement for glmark (even though it is great and I used it before) and maybe 3DMark.

It ships **one** executable that contains **all three** scenes:

All three scenes present at **1280x720 fullscreen**. Pass `--windowed` to run in a window instead;
fullscreen is suppressed automatically whenever `--screenshot` or `--width` is given, so the
headless capture pipeline can still pin the framebuffer exactly.

| Scene | Renderer | Contents |
|---|---|---|
| **Scene 1 — Armory of the Abyss** | OpenGL 3.3 core, GLSL 3.30 | **264 MP5s** suspended in a double-helix **helical conveyor core** inside a towering brutalist concrete shaft, the two strands counter-rotating around a **central volumetric light beam**; five horizontal **laser-scanner rings** act as dynamic exploded-assembly gates where every weapon smoothly separates into its **five mesh parts** (Parts 1–4 + Mag) and snaps back together, exposing the hidden internal faces, all 264 guns drawn with **instanced draws** (five per-part batches) and full PBR from each part's **six maps** (base colour, normal, metallic, height/parallax, AO, roughness), shadow-mapped key light, a **flooded mirror basin** of rippling, rain-speckled water over wet black concrete with a real half-resolution **planar reflection** of the entire ascending spiral, amber gallery reveal strips, HDR bloom and a three-phase camera (reflection sweep, helix ascent, macro inspection & drop) |
| **Scene 2** | OpenGL 3.3 core, pixel-shader workloads | An ocean at dusk (3DMark2001 SE "Pixel Shader" benchmark recreation): a **Phillips-spectrum wave set** with deep-water dispersion, ray-marched **screen-space sea reflections**, advected whitecap trails and a cloud deck with second-order light transport |
| **Scene 3** | OpenGL 3.3 core, analytic shaders | A utility corridor that runs from a **blue afternoon sky with a yellow sun and wind-blown cumulus** down to a **low sun on the horizon** (it sinks along a turning arc but never sets, so the shadows swing round their casters) while the sky turns **orange** and the clouds drift, all under a **physically-based atmosphere** (Rayleigh + Mie, limb-darkened sun disc, billowy cumulus): fat **spun-concrete** pole shafts with band clamps, long double-sided crossarms, full-width telecom racks, **pole-mounted transformer banks**, cutout banks, switch cans, cable junction boxes, yellow-black striped base and guy-wire guards, PVC riser ducts and number plates, wrapped in a **dense web of 26 thin slack telecom cables per bay** plus **cross spans strung straight over the street**, loose half-abandoned spans, **service drops to every house in reach** and **hanging slack coils and fibre closures**, a **second street crossing the corridor** with its own kerbs, concrete poles, houses and conductors tied back into the main lines, two lattice cell masts for scale, a **damp asphalt road with cast concrete kerbs that mirrors the sunset**, gabled houses with closed gables, tiled roofs with soffits, fascia and bargeboards, mullioned windows, panelled front doors, chimneys and concrete plinths, slab footways, gutters and downpipes on every house, broadleaf garden and skyline trees with forked trunks, lumpy leaf crowns and mulch mounds, clipped hedges rooted in soil strips, wheelie bins and vending cabinets on concrete pads, wheel tracks, cracks, tar patches and standing water in the asphalt, manholes, storm drains and weeds along the gutter, **per-pixel procedural relief** on the concrete, asphalt, timber and roofing, houses with lit windows, an auto-dolly that **pans down each arm of the junction** before carrying on, and everything uses custom 2x SSAA (4 samples per pixel; `ELECTROBENCH_MSAA=4` selects hardware MSAA instead), plus a bilinear 2x2 PCF contact-hardening shadow filter that stays smooth even with MSAA off |

# System requirements : 

CPU : Any single core CPU @ 500 MHz or more.

RAM : 256MB+ (not rly tested)

GPU : Any GPU with OpenGL 3.3 core support (2010 onwards).

OS : Any.


# Screenshots

Scene 1, the Armory of the Abyss: the low reflection sweep skims just above the flooded basin, looking up into the ascending double helix of MP5s.

![Scene 1 — reflection sweep](docs/screenshots/abyss_sweep.png)

Helix ascent: spiralling up through the rotating weapons as they separate inside the exploded-assembly laser gates.

![Scene 1 — helix ascent](docs/screenshots/abyss_ascent.png)

Macro inspection: tracking a single disassembled receiver through the scanner ring (Parts 1–4 and the magazine drifting apart).

![Scene 1 — macro inspection](docs/screenshots/abyss_macro.png)

The end of the show: back at the flooded mirror basin, with the fallen weapons, their small splashes and the amber galleries reflected in the rain-speckled water.

![Scene 1 — flooded mirror basin](docs/screenshots/abyss_basin.png)

The ocean scene with the falling chrome balls:

![ElectroBench scene 2](docs/screenshots/ps14_dusk_t20.png)

Scene 3 in the afternoon: blue sky, yellow sun and clouds over the corridor:

![ElectroBench scene 3, afternoon](docs/screenshots/lain_lines.png)

The sun low over the corridor, the shadows swung round with it:

![ElectroBench scene 3, sun low over the corridor](docs/screenshots/lain_lines_sunset.png)

As the sun stays low, the whole sky turns orange and the clouds drift:

![ElectroBench scene 3, orange afterglow](docs/screenshots/lain_lines_afterglow.png)

# Scores

- Toshiba P200 with overclocked ATI GPU (650 MHz core, 560 MHz memory):

<img width="1440" height="900" alt="electrobench-results" src="https://github.com/user-attachments/assets/6cdb7981-75a5-4746-aea3-8e02773341fc" />

- Lenovo ThinkCentre G-something with Intel HD 4400:

<img width="1280" height="1024" alt="electrobench-results" src="https://github.com/user-attachments/assets/ca79c720-89cf-49a3-8b3e-4184553446b7" />

- HP EliteOne 800 with Intel HD 4600:

<img width="1920" height="1080" alt="electrobench-results" src="https://github.com/user-attachments/assets/318b4489-30ea-4d46-a449-60757dec76ea" />

- HP ProBook 800 G6 with Intel UHD 620

<img width="1366" height="768" alt="electrobench-results" src="https://github.com/user-attachments/assets/6508a599-ee5f-4f37-a96a-cb8258e29a54" />

# How to build ?

Dependencies : `make`, `g++`, SDL2, GLEW, GLU (+ dev headers). On Debian/Ubuntu that is
`libsdl2-dev libglew-dev libglu1-mesa-dev`; on Windows use MSYS2 (`pacman -S mingw-w64-x86_64-{gcc,SDL2,glew} make`, not mingw64-make, just `make`); on macOS `brew install sdl2 glew` (you may need `brew install make` for a GNU make).

```sh
make            # builds the single ElectroBench binary (all three scenes linked in)
make run        # builds it and runs it
```

The one binary lands in `build/` :

```sh
./build/ElectroBench          # Linux / macOS
./build/ElectroBench.exe      # Windows (MSYS2)
```

## Static build

Pass `STATIC=1` to link everything statically (`-static -static-libgcc -static-libstdc++` + static
dependency archives) (the app won't run outside of MSYS unless you build it statically):

```sh
make STATIC=1            # -> build/ElectroBench-static(.exe)
```

This requires the **static archives** of every dependency (e.g. MSYS2's `mingw-w64-x86_64-SDL2` ships
`libSDL2.a` already; on Linux you need the `.a` variants of SDL2/GLEW/GLU installed). On Windows the
static build also defines `GLEW_STATIC` and uses the static GLEW archive, so its link line is
`-static-libgcc -static-libstdc++ -lopengl32 -lglu32 -lSDL2main -lSDL2 -mwindows` (plus the
`pkg-config --static` dependency flags) — no DLLs are needed next to the exe. The static build keeps
its objects under `build/static/`, separate from the normal DLL-linked objects.

# Scene 1 — Armory of the Abyss (264 MP5s)

Renders **264 MP5s** (two strands of 132) suspended in a massive double helix that ascends a 64 m
dark **brutalist concrete shaft** around a central volumetric light beam, on **OpenGL 3.3 core**.
The guns are the only model assets in the scene: the MP5's five parts (Part 1-4 and Mag) each use
their own six maps for what they are, base colour (sRGB), tangent-space normal, metallic, height
(parallax), ambient occlusion and roughness. The MP5 A2 model is CC BY 4.0 by Gintoki1234; see
`assets/MP5_CREDITS.txt` for the attribution and the changes made for this project.

- **The Helical Conveyor Core** — 264 weapons rise at 0.42 m/s on two counter-rotating helical
  strands (5 windings, opposite rotation direction and handedness) while the whole core turns
  around the central beam. The shaft wall is real geometry: twelve deep pilasters and a gallery
  ledge every eight metres, board-formed concrete with pours, tie holes, water streaks, damp lower
  courses and warm amber reveal strips tucked under each gallery in the recessed panels.
- **Dynamic Exploded-Assembly Zones** — five horizontal laser-scanner rings (10, 22, 33.75, 46
  and 56 m) are the gates. A weapon approaching a ring eases open (full separation within 0.45 m,
  snapping back over the next 0.90 m), each of its five parts sliding apart — stock back, barrel
  group forward, fore-end up, magazine down — with a slight twist, then closing again. All 264
  guns are still five instanced draws: the per-part shift/yaw is a uniform on each part batch and
  the explosion factor is a per-instance attribute that the shadow pass shares, so the separated
  parts cast separated shadows.
- **The Flooded Mirror Basin** — the floor at the foot of the shaft is a shallow film of
  rain-pocked water over wet black concrete, with slab joints, puddles, concentric rain-impact
  rings on a jittered grid, wind chop and glints. A half-resolution **planar reflection pass**
  (mirrored about the water plane, drawn with the exploded guns, beam core and scanner rings)
  is sampled through the rippled normal with a Fresnel mix, so grazing views go near-perfect mirror
  and the whole ascending spiral, the beam and the amber galleries appear upside down in the basin.
- **The 60 s script** — 0:00–0:15 *Reflection Sweep*: eye 14 cm above the water, skimming the
  basin at 78° FOV while turning 103° and looking up at the low helix. 0:15–0:40 *Helix Ascent*:
  spirals upward through the core and the weapon rings as they explode in the gates. 0:40–0:52
  *Macro Inspection*: pulls into a close tracking shot of one disassembled receiver inside the
  middle gate. 0:52–1:00 *Drop*: pulls out, tips down and plunges back to the basin, ending low
  over the water again.

Every frame is lit, shadowed, reflected and graded by hand-written GLSL 3.30 with HDR bloom, ACES
tone mapping and custom 2x SSAA (4 samples per pixel; `ELECTROBENCH_MSAA=4` selects hardware MSAA instead).

Controls : `ESC` quits. 

# Scene 2

**Scene 2** lives in the same ElectroBench binary and is written in **OpenGL 3.3 core**.
It pushes a heavy, realistic ocean workload, high-resolution environment reflections, a dense displaced ocean mesh, and a real volumetric
light-transport model for the clouds. It is heavy **on purpose**: the goal is to push old and new
hardware alike, so low single-digit FPS on a low-end machine means the workload is doing its job.

Controls : the fly-over camera is automatic from launch; `ESC` quits.

# Scene 3

**Scene 3** lives in the same ElectroBench binary and is also **OpenGL 3.3 core**. The
utility corridor: a blue afternoon sky that lowers to a golden sun on the horizon and an orange afterglow, two lines of steel poles
marching to the horizon, and a wall of wires. The sun sinks along a rotating arc, so the shadows turn
with it, and the clouds drift across the changing sky.

- `--screenshot FILE --shot-time S` writes a frame straight out of the
  framebuffer, before the buffer swap. This is what the committed screenshots in
  `docs/screenshots/` were made with, they generate PPM files.
- `--screenshot FILE --shot-times 6,20,38` writes several frames in one run.

`--timings` prints a live per-second timing line while each scene runs, and every
scene prints its frame-time statistics and GPU timer totals at the end.

Headless visual-test flags (used to verify the render output in CI-like environments):

```sh
./build/ElectroBench --og-only   --screenshot /tmp/shot.ppm --shot-time 3
./build/ElectroBench --scene-only --width 960 --screenshot /tmp/shot.ppm --shot-times 6,20,38
./build/ElectroBench --pole-only  --width 960 --screenshot /tmp/shot.ppm --shot-times 2,9
```

# How the score is calculated ?

All scenes use the same formula, computed from the **average FPS over the whole run**:

```
score = fps² × 2
```

The binary prints `Time / Average FPS / Score` at the end of each scene, followed by
the **frame-time statistics** for that scene:

```
Frame timing (scene 1): 3612 frames | average 60.2 FPS (16.61 ms) | 1% low 41.3 FPS | p99 28.4 ms | p99.9 33.1 ms
GPU timing (scene 1): average 12.40 ms/frame, CPU submit 4.21 ms/frame
```

Average FPS hides stutter, so the **1% low** (the FPS a slow frame delivers) and the
p99/p99.9 frame times are reported alongside it. The GPU figures come from
`GL_TIME_ELAPSED` timer queries wrapped around the frame; comparing them with the
wall-clock frame time shows whether a scene is CPU- or GPU-bound. Drivers without
timer queries simply omit the GPU line.

# The results screen

When all scenes have finished, the benchmark shows a results card: the average score,
a **bar per scene** scaled to the fastest one, each scene's score and average FPS, and
a one-line explanation of the formula. Press `S` to write the card to
`electrobench-results.png` (useful for sharing a run), or `ESC` to exit.

`--results-only --width 1280 --height 720 --screenshot FILE` renders the card once
with sample scores and writes it to FILE without running the scenes or waiting for a
key press - the layout check that the card's geometry is verified with.

```sh
Benchmark Results - Time : 45.0s, Average FPS : 12.4, Score : 308
```

# One executable, three scenes

Scene selection flags: `--og-only` runs just the Armory of the Abyss,
`--scene-only` runs just the ocean scene,
`--pole-only` runs just the power-line scene.

# Windows (MSYS2)

On Windows the easiest route is [MSYS2](https://www.msys2.org/), which provides gcc, cmake and prebuilt SDL2/GLEW/GLU packages. The single binary builds and runs unmodified.

**1. Install MSYS2** from [msys2.org](https://www.msys2.org/) to the default `C:\msys64`.

**2. Clone the repo then run:**

```sh
pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-{make,SDL2,glew} make
make
```
(press enter to the first question then press "y" then enter) 

All three scenes are linked into that one binary: `src/scene1.cxx`, `src/scene2.cxx` and
`src/scene3.cxx` are scene modules (they have no `main()` of their own) that `src/main.cxx` hands the
same SDL session to. For
the static build, prefer
`make STATIC=1`: it passes `-DGLEW_STATIC`, uses `pkg-config --static`, and keeps the static object
files separate from the normal build. If invoking `g++` directly, use the same define and static
GLEW archive consistently; do not compile with the DLL-import GLEW header and then link
`libglew32.a`.

# Contributions

Contributions are welcome, just post a PR / issue.

# Donating

Send me in my email or post an issue : ayoubprogramming96@outlook.com
