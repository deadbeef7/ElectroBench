
# ElectroBench

**PS : For the Android, PSVITA and PSP versions check here : [ports repo](https://github.com/deadbeef7/ElectroBench-ports)** or the **[ports branch](https://github.com/deadbeef7/ElectroBench/tree/ports)**

ElectroBench is a 60+45+45+45 second long four-scene benchmark specifically designed to run on old and modern PCs.
All four scenes use OpenGL 3.3 core, GLSL 3.30, and C++, and make for compilation. It is designed to be a replacement for glmark (even though it is great and I used it before) and maybe 3DMark.

It ships **one** executable that contains **all four** scenes:

All four scenes present at **1280x720 fullscreen**. Pass `--windowed` to run in a window instead;
fullscreen is suppressed automatically whenever `--screenshot` or `--width` is given, so the
headless capture pipeline can still pin the framebuffer exactly.

Each scene starts with a **5-second loading card** (scene number, scene name and a progress bar)
in the scene's own GL 3.3 window. The card compiles the scene shaders, loads the assets and draws
one hidden warm-up frame before the run starts, and it cannot be skipped with a key. Automated
capture runs (`--screenshot` or `--shot-times`) skip the loading card and warm-up.

| Scene | Renderer | Contents |
|---|---|---|
| **Scene 1 — Armory of the Abyss** | OpenGL 3.3 core, GLSL 3.30 | **264 MP5s** suspended in a double-helix **helical conveyor core** inside a towering brutalist concrete shaft. |
| **Scene 2** | OpenGL 3.3 core, pixel-shader workloads | An ocean at dusk (3DMark2001 SE "Pixel Shader" benchmark recreation): a **big rolling sea swell** with tall dark waves and breaking whitecaps, built from a **Phillips-spectrum wave set** with deep-water dispersion, ray-marched **screen-space sea reflections**, and a cloud deck with second-order light transport |
| **Scene 3** | OpenGL 3.3 core, analytic shaders | A utility corridor with **mixed Japanese utility poles** (spun concrete, steel tube, timber and H-frame pairs), pole transformers, switchgear and a dense wire web, that runs from a **blue afternoon sky with a yellow sun and wind-blown cumulus** down to a **low sun on the horizon** (it sinks along a turning arc but never sets, so the shadows swing round their casters) while the sky turns **orange** and the clouds drift, all under a **physically-based atmosphere** (Rayleigh + Mie, limb-darkened sun disc, billowy cumulus). |
| **Scene 4 — Cliffhanger** | OpenGL 3.3 core, heavy effects | A snowy mountain airbase in a blizzard, rendered for photorealism: a ray-marched storm cloud deck captured for image-based lighting, snow with sastrugi relief and glitter, two arched steel hangars clad in 1,300 destructible corrugated sheets over standing steel frames that an impulse-based rigid-body solver tears into random chunks of sheets and beams and hurls across the snow, utility poles with catenary wires along the runway, artillery explosions whose fireballs roll into soot columns, a needle-cut-out pine forest, bokeh snowflakes through a thin-lens depth of field, 16x supersampling, a volumetric blizzard with light shafts, dynamic explosion lights and a 4096 sun shadow map with soft shadows. |

All four scenes render through one post pipeline: 4x supersampling (16 samples per pixel), a thin-lens
depth of field focused on each scene's subject, a little sharpening and lens dirt, ACES tone mapping and
a mild grade. `ELECTROBENCH_SSAA=N` and `ELECTROBENCH_NOFX=1` (lens effects off) apply to every scene.

# Pause menu and screenshots

During a run, `ESC` or `Space` opens the pause menu:

| Key | Action |
|---|---|
| `ESC` / `Space` | Open the pause menu; in the menu, resume |
| `Up` / `Down` (or `W` / `S`), `Enter` | Pick Resume, Restart or Quit |
| `F12` | Save the current frame as `electrobench-capture-YYYY-MM-DD_HH-MM-SS.png` |
| `S` (results card) | Save the results card as `electrobench-results-YYYY-MM-DD_HH-MM-SS.png` |

`Resume` continues the run, `Restart` starts the scene clock, statistics and GPU timer from zero, and `Quit` exits. While the menu is open the scene clock stops and the GPU timer is skipped, so paused time does not count in the score. Losing window focus opens the same menu, except in automated capture runs with `--screenshot` or `--shot-times` (there the benchmark keeps running so a capture cannot stall).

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

The end of the show: back at the flooded mirror basin. The fallen weapons lie half sunk at the water line, their splash rings merge in a wide band, and the amber galleries mirror in the rain-pocked water. Rain falls through the shaft the whole time, and the beam lights the drops that pass near it.

![Scene 1 — flooded mirror basin](docs/screenshots/abyss_basin.png)

The ocean scene with the falling chrome balls:

![ElectroBench scene 2](docs/screenshots/ps14_dusk_t20.png)

Scene 3 in the afternoon: blue sky, yellow sun and clouds over the corridor:

![ElectroBench scene 3, afternoon](docs/screenshots/lain_lines.png)

The sun low over the corridor, the shadows swung round with it:

![ElectroBench scene 3, sun low over the corridor](docs/screenshots/lain_lines_sunset.png)

As the sun stays low, the whole sky turns orange and the clouds drift:

![ElectroBench scene 3, orange afterglow](docs/screenshots/lain_lines_afterglow.png)

# How to build ?

Dependencies : `make`, `g++`, SDL2, GLEW, GLU (+ dev headers). On Debian/Ubuntu that is
`libsdl2-dev libglew-dev libglu1-mesa-dev`; on Windows use MSYS2 (`pacman -S mingw-w64-x86_64-{gcc,SDL2,glew} make`, not mingw64-make, just `make`); on macOS `brew install sdl2 glew` (you may need `brew install make` for a GNU make).

```sh
make            # builds the single ElectroBench binary (all four scenes linked in)
make run        # builds it and runs it
```

The one binary lands in `build/` :

```sh
./build/ElectroBench          # Linux / macOS
./build/ElectroBench.exe      # Windows (MSYS2)
```

The binary is self-contained: `tools/embed_assets.cxx` packs every shader and asset into
it at build time (`build/embedded_assets/`), so `ElectroBench` runs without the `shaders/`
and `assets/` folders. A copy on disk still wins when one exists (the current folder,
then the executable's folder), so shader and asset edits need no rebuild.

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
The static script (`static-build-x86-mingw32.sh`) packs the shaders and assets into the
exe the same way as the Makefile.

## AppImage (Linux)

```sh
make appimage            # -> dist/ElectroBench-x86_64.AppImage
```

`packaging/build-appimage.sh` builds the binary, copies it with the needed shared
libraries (SDL2, GLEW, ...) into an AppDir with `AppRun`, the `.desktop` file and the
icon, and runs `appimagetool` (downloaded to `~/.cache/electrobench/` on first use and
extracted, so FUSE is not needed). Shaders and assets are already inside the binary,
so the AppImage is one self-contained file. `SKIP_BUILD=1` packages an already-built
`build/ElectroBench`.

## Windows portable ZIP

```sh
./packaging/build-windows.sh   # or: make windows-zip  (in an MSYS2 MinGW shell)
```

`packaging/build-windows.sh` builds `build/ElectroBench.exe`, copies it with the needed
MinGW DLLs (SDL2, GLEW, ...) and `LICENSE.txt` into `dist/ElectroBench-windows-<arch>/`,
and zips it to `dist/ElectroBench-windows-<arch>.zip` (`x64` or `x86`). Shaders and
assets are already inside the exe, so the folder runs on a PC without MSYS2 and without
`shaders/` or `assets/`. `SKIP_BUILD=1` packages an already-built exe; `STATIC=1` builds
`make STATIC=1` and zips the static `ElectroBench-static.exe` with no DLLs at all.
The GitHub Actions workflow `.github/workflows/windows.yml` builds this ZIP and uploads
it as an artifact on every push and pull request.

# Scene 1 — Armory of the Abyss (264 MP5s)

Renders **264 MP5s** (two strands of 132) suspended in a massive double helix that ascends a 64 m
dark **brutalist concrete shaft** around a central volumetric light beam, on **OpenGL 3.3 core**.
The guns are the only model assets in the scene: the MP5's five parts (Part 1-4 and Mag) each use
their own six maps for what they are, base colour (sRGB), tangent-space normal, metallic, height
(parallax), ambient occlusion and roughness. The MP5 A2 model is CC BY 4.0 by Gintoki1234; see
`assets/MP5_CREDITS.txt` for the attribution and the changes made for this project.

Every frame is lit, shadowed, reflected and graded by hand-written GLSL 3.30 with HDR bloom, ACES
tone mapping and custom 2x SSAA (4 samples per pixel; `ELECTROBENCH_MSAA=4` selects hardware MSAA instead).

Controls : `ESC` or `Space` opens the pause menu; `F12` saves a screenshot; on the results card `ESC` quits. 

# Scene 2

**Scene 2** lives in the same ElectroBench binary and is written in **OpenGL 3.3 core**.
It pushes a heavy, realistic ocean workload: a big rolling sea swell with tall dark waves and whitecaps, high-resolution
environment reflections, a dense displaced ocean mesh, and a real volumetric light-transport model for the clouds. It is heavy **on purpose**: the goal is to push old and new
hardware alike, so low single-digit FPS on a low-end machine means the workload is doing its job.

Materials: the dusk sky is a physically-based gradient under a broken cloud deck — a deep blue-violet zenith over a warm
rose-orange horizon band that the clouds are lit from below by — and the sea takes its colour from it honestly: dark teal water
with light scattering through the thin crests, a Fresnel reflection of the sky at the wave normal with the golden horizon light
on the steep faces, golden glitter along the sun's path and whitecaps on the sharpest crests. The chrome spheres trace their
reflection against the analytic wave field, the other spheres and the sky cubemap; the sea they mirror is smeared as a real
polished ball would see the small facets, so their lower halves read as water.

Controls : the fly-over camera is automatic from launch; `ESC` or `Space` opens the pause menu; `F12` saves a screenshot.

# Scene 3

**Scene 3** lives in the same ElectroBench binary and is also **OpenGL 3.3 core**. The
utility corridor: a blue afternoon sky that lowers to a golden sun on the horizon and an orange afterglow, two lines of Japanese
utility poles marching to the horizon, and a wall of sagging, tangled wires that cross at odd angles. The poles come in several models (spun-concrete, galvanised steel
tube, timber and H-frame pairs) and copy two Japanese pole layouts from photos: one long top arm toward the road with three pin
insulators and round rod brackets on the far side, with two dark barrel transformers hugging the shaft just under the comm cluster;
or a stack of long level bars all on the road side with rows of pin insulators, three light ribbed transformers hung tilted and
stepping down away from the shaft, and a small dark can low on the far side.
Materials and street detail: the asphalt is dry and matte with polished wheel tracks, tar patches, hairline cracks and grime in
the gutter, and only puddles at the kerb mirror the sky; the boundary walls are concrete block (39 x 19 cm blocks in half-bond
courses with recessed mortar joints, a tone per block, rain streaks and a damp, grimy foot) under a cap and concrete
footings; cast-iron manhole covers sit in the lanes and grated inlets in the gutters; every surface is lit by a GGX sun with
soft shadows and the sky's own cubemap.
Both layouts carry a two-level comm cluster (channel bars, spool insulators, splice boxes, loops of spare cable) and cable
conduits down the shaft, plus fibre splice closures, slack cable coils, LED street lights, guy wires with
porcelain strain insulators, number and warning plates, and yellow-and-black guard sleeves. Every surface is shaded with
procedural physically-based materials: spun concrete with casting seams, rain streaks, lime bloom and moss; enamel transformer
cans with chipped paint and rust bleed; galvanised steel with zinc spangle, white rust and oxide; glazed porcelain insulators;
creosoted timber; wet asphalt, slab paving, clay roof tiles and painted weatherboard. The sun sinks along a rotating arc, so the
shadows turn with it, and the clouds drift across the changing sky.

Controls : `ESC` or `Space` opens the pause menu; `F12` saves a screenshot.

# Scene 4 — Cliffhanger

**Scene 4** is the MW2 "Cliffhanger" tribute, written in **OpenGL 3.3 core**. The camera drops into a
snowy mountain airbase in a heavy blizzard, sweeps past a fuel depot, hangars, control tower, radar
station and a pine forest. Explosions fire white-hot flashes, rolling fireballs, dark grey smoke
columns, snow kick-up, embers, debris and expanding shock fronts; smoke grenades lay billowing grey
clouds that drift with the wind. The scene is built for **photorealism first and frame rate second**:
every technique below is turned up as far as the fixed-function-free GL 3.3 pipeline allows.

## Scene 4 screenshots

The airbase from above: two arched steel hangars under the storm deck, the control tower, the fuel
depot and the pine forest on the valley wall.

![Scene 4 — the airbase](docs/screenshots/cliffhanger_t2.png)

Over Hangar B's roof: snow holding on the corrugated cladding, the steel frame underneath, the fuel
tanks, and flakes near the lens dissolved into bokeh discs.

![Scene 4 — over the hangar roof](docs/screenshots/cliffhanger_t8.png)

A blast inside Hangar A has torn the sheets off the section it reached; the rest of the cladding and
the frame stand.

![Scene 4 — blast inside the left hangar](docs/screenshots/cliffhanger_t16.png)

The fireball of that blast, seen through the opened roof:

![Scene 4 — fireball in the left hangar](docs/screenshots/cliffhanger_t17.png)

An artillery impact by the fuel depot: a soft condensation cloud at the blast front, debris, drifting grey smoke.

![Scene 4 — artillery impact](docs/screenshots/cliffhanger_t21.png)

The huge blast levels Hangar B: a fireball twenty metres across fills the frame.

![Scene 4 — the huge blast](docs/screenshots/cliffhanger_t25.3.png)

Its soot column rolling up through the snow:

![Scene 4 — smoke column](docs/screenshots/cliffhanger_t27.png)

What the huge blast left of Hangar B: standing columns, ribs and sheet chunks scattered over the snow, the soot column rolling away:

![Scene 4 — gutted hangar](docs/screenshots/cliffhanger_t28.png)

A later strike on the runway hurls crates and barriers through the snow:

![Scene 4 — strike on the runway](docs/screenshots/cliffhanger_t34.png)

Down the runway in the blizzard:

![Scene 4 — down the runway](docs/screenshots/cliffhanger_t39.png)

## How scene 4 is rendered

**Lighting.** The storm sky is a ray-marched broken stratocumulus deck (a slab between 760 m and
1500 m, twenty view steps with a three-step light march, Henyey-Greenstein phase, powder effect),
two ranges of distant peaks and the snow haze, rendered once per frame into a display-sized texture
that every supersampled sky pixel reads. Every quarter of a second the same shader is captured into
two cubemaps: one with the ranges and the snow field below the horizon, one sky-only. The first gives
**image-based lighting** — diffuse through nine spherical-harmonic coefficients projected on the CPU
from the read-back faces, specular through the mip chain with roughness picking the level — so
shadowed snow is filled with the cold bounce of the snowfield instead of a flat ambient colour. The
second drives **aerial perspective**: the haze between the camera and a surface, the blizzard fog and
the smoke all take the colour of the sky in the viewing direction, brighter toward the sun. The sun
disc's texel in that capture tells the CPU how much of the sun the deck lets through, and the direct
sunlight follows it as the clouds drift. A 4096 shadow map with percentage-closer soft shadows (a
32-tap blocker search sets the penumbra, a rotated 32-tap Vogel disk filters it), baked ground contact
shadows and up to 12 dynamic lights complete the picture.

**Materials.** Cook-Torrance throughout (Burley diffuse, GGX specular with energy compensation,
split-sum environment BRDF). Every surface carries metric face coordinates, so corrugation pitch,
board-form seams, planks and needle sprays are laid out in real units: snow with parallax sastrugi
relief, wind drifts and a glitter facet field; painted corrugated steel with rust bleed and frost;
dark steel with zinc spangle and white rust; board-formed concrete with tie holes and efflorescence;
glazing that mirrors the sky; timber crates; rubber; pine bark; rolled tank steel with rivet rows; wet
tarmac with slush and standing water.

**Geometry.** A 0.6 m terrain grid over the airbase (growing coarser to the ranges) displaced in the
vertex shader with wind sastrugi; two arched steel hangars whose cladding is some 1,300 individual
corrugated sheets, each one a destructible panel with its own rest orientation, tint and small
imperfections, laid round the arch over a steel frame of ribs, purlins and columns; utility poles
(creosoted timber, two crossarms of pin insulators, transformer cans, a street lamp on every other
pole) with catenary wires strung along both sides of the runway; instanced
pines built from bark limbs and needle-spray cards cut out in the shader (a twig with side twigs and
needles, alpha-tested against sixteen supersamples per pixel).

**Wreckage.** Every blast tears the cladding into random chunks — pieces of one to a dozen sheets
welded to a sliver of purlin, grown from random seed sheets over their neighbours so no two blasts
leave the same debris — and hands each chunk, each steel rib and purlin of the levelled hangar and
each splinter of debris to a small impulse-based rigid-body solver. Bodies have box inertia, gravity
and quadratic air drag (a sheet flutters down far slower than a beam); the corners of every body are
tested against the snow and each contact gets a normal impulse, a friction impulse and a positional
correction, so pieces tumble, bounce, slide and come to rest leaning on the snow. The simulation is
deterministic and advanced to the requested time, so a frame captured at any moment sees the same
wreckage. The pressure wave itself shows the way it does in cold humid air: a brief, soft
condensation cloud behind the front rather than a drawn ring.

**Camera.** The scene renders at **4x supersampling (16 samples per pixel)**, filtered down with a
tent filter. A thin-lens **depth of field** follows the camera's look-at point: distant ridges stay
legible while flakes within a few metres of the lens open into **bokeh discs** as wide as their circle
of confusion; the discs scatter the sky and sun, so they glow white instead of reading as grey spots. Fast
pans and blast shake add a smooth nine-tap **motion blur** along the camera velocity. Bloom, lens ghosts and **lens dirt** (procedural smudges catching the glare), ACES filmic
tone mapping, an unsharp mask, a cool-lifted grade with slightly reduced saturation, lateral chromatic
aberration, vignette, grain and dither finish the frame.

**Effects.** Explosion fireballs shade a blackbody emission ramp and stay incandescent for over half a
second before the soot column rolls out of them; smoke is lit by the captured sky and snow bounce
through the same spherical harmonics as the surfaces, samples the sun shadow map so plumes in a
building's or ridge's shadow lose direct sun, and fades softly against the scene depth. The
ray-marched blizzard pass takes 56 exponentially spaced steps through three advected noise fields,
samples the sun shadow map for volumetric light shafts and scatters explosion light. 56,000 snow
streaks are generated on the GPU, each flake lit by the sky hue and warmed toward the sun. Game-style screen-space techniques run on the resolved
HDR frame (ray-marched ambient occlusion and faint screen-space reflections on wet tarmac), followed by
heat haze over each fire.

The scenes honour a few environment variables: `ELECTROBENCH_SSAA=N` (linear supersampling factor,
default 4; `1` for a quick look without supersampling), `ELECTROBENCH_SKYHALF=1` (scene 4 ray-marches
the storm sky at half resolution), `ELECTROBENCH_NOFX=1` (depth of field, lens dirt, grade and
sharpening off), `ELECTROBENCH_DEBUG_ENV=1` (scene 4 prints the sky capture's sun visibility and
irradiance figures) and `ELECTROBENCH_DEBUG_BODIES=1` (scene 4 prints the pose of the first loose
steel members).

Controls : `ESC` or `Space` opens the pause menu; `F12` saves a screenshot.

# Screenshots and capture flags

- `--screenshot FILE --shot-time S` writes a frame straight out of the
  framebuffer, before the buffer swap. This is what the committed screenshots in
  `docs/screenshots/` were made with, they generate PPM files.
- `--screenshot FILE --shot-times 6,20,38` writes several frames in one run.
  Scene 1 replaces `%` (or `%d`) in FILE with the shot index, e.g. `shot_%.ppm`
  writes `shot_0.ppm`, `shot_1.ppm`, and so on.
- Automated capture runs (`--screenshot` or `--shot-times`) do not open the pause
  menu when the window loses focus, so unattended runs cannot stall.

`--timings` prints a live per-second timing line while each scene runs, and every
scene prints its frame-time statistics and GPU timer totals at the end.

Headless visual-test flags (used to verify the render output in CI-like environments):

```sh
./build/ElectroBench --og-only   --screenshot /tmp/shot.ppm --shot-time 3
./build/ElectroBench --scene-only --width 960 --screenshot /tmp/shot.ppm --shot-times 6,20,38
./build/ElectroBench --pole-only  --width 960 --screenshot /tmp/shot.ppm --shot-times 2,9
./build/ElectroBench --cliff-only --width 960 --screenshot /tmp/shot.ppm --shot-times 8,16,34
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

# Hardware info, history and JSON

On start ElectroBench prints the CPU name, thread count, RAM and OS
(`Hardware: CPU ... (8 threads) | RAM 16.0 GB | OS ...`). Each scene prints the GPU
renderer, vendor and driver version as soon as its OpenGL context is up
(`GPU: ... | ... | ...`) and the values are stored for the JSON export.

Every finished run (all scenes, a subset, or a single-scene run) is appended to a history file in
the per-user data folder (`~/.local/share/deadbeef7/ElectroBench/history.tsv` on Linux,
`%APPDATA%\deadbeef7\ElectroBench\history.tsv` on Windows; the console prints the
path). The new run is compared with the previous run of the same mode and resolution,
and the change is printed in the console and shown on the results card:

```
History: previous scene 3 run 22 on 2026-12-24 10:04 -> now 21 (-4.1%)
History: saved to /home/user/.local/share/deadbeef7/ElectroBench/history.tsv
```

`--history` prints the saved history and exits: the best run per mode and resolution,
then the latest runs. A subset run is saved as its own mode (`scenes 1,3`), while a
single-scene run uses `scene1`, `scene2`, `scene3` or `scene4`.

`--json FILE` writes the finished run to FILE as JSON: version, timestamp, mode,
average score, resolution, hardware (CPU, threads, RAM, OS, GPU renderer/vendor/driver),
per-scene score/FPS/frame time statistics (1% low, p99, p99.9, GPU ms) and the
previous-run score with the percent change.

# The results screen

All text in ElectroBench uses the anti-aliased **Michroma Regular** font: the results card,
the loading cards and each scene's HUD, pause menu and per-scene results screen. Michroma
is a squared, wide display face in the style of the Bank Gothic and ITC Conduit lettering
of Call of Duty: Modern Warfare 2 (2009) (SIL Open Font License 1.1; the license ships in
`assets/fonts/Michroma-OFL.txt`, the baked glyph atlas is `assets/fonts/mw2_card.png`).

When all scenes have finished, the benchmark shows a results card: the average score,
a **bar per scene** scaled to the fastest one, each scene's score and average FPS, the
change from the previous run (`vs last run: +5.2%`), and a one-line explanation of the
formula. Below the bars is a **frame-time graph per scene** (frame time over the run,
colored like its bar, with the average as a white line and a 0..3x-average scale so
hitches show). Press `S` to write the card to `electrobench-results-YYYY-MM-DD_HH-MM-SS.png` in the
working folder (useful for sharing a run), or `ESC` to exit.

`--results-only --width 1280 --height 720 --screenshot FILE` renders the card once
with sample scores and writes it to FILE without running the scenes or waiting for a
key press - the layout check that the card's geometry is verified with. Without
`--screenshot FILE`, the card is written to a dated file named
`electrobench-results-YYYY-MM-DD_HH-MM-SS.png`.

```sh
Benchmark Results - Time : 45.0s, Average FPS : 12.4, Score : 308
```

# One executable, four scenes

Scene selection flags: `--og-only` runs just the Armory of the Abyss,
`--scene-only` runs just the ocean scene,
`--pole-only` runs just the power-line scene,
`--cliff-only` runs just Cliffhanger,
`--scenes LIST` runs any subset, for example `--scenes 1,3` or `--scenes 2` for the
ocean alone. A bad list exits with an error.

Run `ElectroBench --help` (or `-h`) to print every option, environment variable,
control and example. On Windows the `-mwindows` builds attach to the calling cmd
console, so their console output shows in cmd as well.

# Windows (MSYS2)

On Windows the easiest route is [MSYS2](https://www.msys2.org/), which provides gcc, cmake and prebuilt SDL2/GLEW/GLU packages. The single binary builds and runs unmodified.

**1. Install MSYS2** from [msys2.org](https://www.msys2.org/) to the default `C:\msys64`.

**2. Clone the repo then run:**

```sh
pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-{make,SDL2,glew} make
make
```
(press enter to the first question then press "y" then enter) 

All four scenes are linked into that one binary: `src/scene1.cxx`, `src/scene2.cxx`,
`src/scene3.cxx` and `src/scene4.cxx` are scene modules (they have no `main()` of their own) that
`src/main.cxx` hands the same SDL session to. For
the static build, prefer
`make STATIC=1`: it passes `-DGLEW_STATIC`, uses `pkg-config --static`, and keeps the static object
files separate from the normal build. If invoking `g++` directly, use the same define and static
GLEW archive consistently; do not compile with the DLL-import GLEW header and then link
`libglew32.a`.

# Contributions

Contributions are welcome, just post a PR / issue.

# Donating

Send me in my email or post an issue : ayoubprogramming96@outlook.com
