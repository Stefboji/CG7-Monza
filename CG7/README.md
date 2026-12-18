# CG7 – Monza F1 circuit in OpenGL 3.3 from telemetry

Interactive OpenGL 3.3 core application (SDL2 + GLEW + GLM + Assimp) that renders the Monza
Formula 1 circuit from real timing/telemetry data – the fastest lap of the 2024 Italian GP
qualifying (Norris, 1:19.327) – loaded with the open source
[FastF1](https://github.com/theOehrly/Fast-F1) library (F1 live-timing feed: car position X/Y/Z,
speed, throttle, brake, gear, DRS). Free-fly camera, shader effects for kerbs, DRS zones and the
start/finish line, and the lap replayed by a Blender F1 car – a base for a driving simulator with
telemetry analysis.

| | |
|---|---|
| ![Race start](docs/screenshots/race_start.png) | ![Onboard](docs/screenshots/shot_drive_onboard.png) |
| ![Rain, TV camera](docs/screenshots/wx_rain_tv.png) | ![Sunset](docs/screenshots/wx_sunset.png) |
| ![Pit stop](docs/screenshots/pit_wheels_off.png) | ![Session report](docs/screenshots/race_report_1.png) |

Ideas for what to build next: [IMPROVEMENTS.md](IMPROVEMENTS.md).

## What is used from each lab
| Lab | Used for |
|-----|----------|
| CG2/CG3 | VAO/VBO/EBO, shader files, textures with stb_image |
| CG4 | `Camera.h` (free camera), Phong lighting (diffuse + specular) |
| CG5 | `DeCasteljau.h` – the TV camera flies on a cubic Bézier curve around the car |
| CG5.2/CG6 | Assimp model loading (`PartModel.h`), hierarchical transforms (car → wheel slot → steer → spin; DRS flap) |
| CG7 | heightmap terrain: CG7 plane drawn as triangle strips, height read in the vertex shader |

## Shader effects (track.frag)
- asphalt grain, white edge lines, red/white kerbs where the telemetry line bends
- chequered start/finish line at lap distance 0
- DRS zones from the telemetry DRS channel: white activation line, green band, green lane
  borders and animated chevrons pointing in the driving direction (Z toggles); green DRS boards
- overlays (O): speed heat map, throttle/brake of the fastest lap

## Data pipeline
`tools/export_monza.py` (FastF1) →
- `data/monza_track.txt` – centerline (every 4 m), lap time, speed, throttle, brake, gear,
  kerb flag/curvature, DRS flag, DRS zones (8–788 m and 3045–3825 m), the 11 corners
- `images/monza_height.png` – heightmap built from the track elevation (Z)
- `images/monza_color.png` – terrain colour (grass, run-off aprons, gravel traps)

Re-export (other year/session) – use a Python where pandas works (the default 3.15 crashes in pandas):
```
C:\Users\Stefan\f1-corner-analysis\.venv\Scripts\python.exe tools\export_monza.py 2024 Q
```
`tools/fastf1_cache` is FastF1's download cache (can be deleted).

## Car and wheels (Blender → OBJ → Assimp)
Assimp 3.0 cannot read modern .blend files, so `tools/export_blender_models.py` exports them to OBJ.
- **Body** `Documents/F1CAR.blend` → `models/f1car.obj`, one part per Blender object, coloured by
  name in code (no materials in the file). `Nose/Body.002` (upper rear-wing flap) pivots open
  when the telemetry says DRS is open.
- **Wheels** `Downloads/free-wheels-lamborghini-sc20-sdc/source/SC20 RIMS.blend` →
  `models/sc20/sc20_wheel.obj` + `.mtl` (colours from the materials, textures: carbon, logo,
  tyre sidewall). Four instances: 0.72 m diameter, 0.30 m wide front / 0.40 m rear, mirrored on
  the left side. Tyre, rim, disc and centre lock spin; the brake caliper and its logo stay fixed.
  Front wheels steer with atan(wheelbase × track curvature).
  Two textures of that file (`335.jpg`, `blinn97_baseColor.png`) are not on this PC – those
  materials use their base colour.
- `models/f1tyre.obj` (F1Tyre.blend) is the fallback when the SC20 wheel is missing.

Re-export:
```
set B="C:\Program Files\Blender Foundation\Blender 5.2\blender.exe"
%B% -b "%USERPROFILE%\OneDrive - Technical University of Sofia, FDIBA\Documents\F1CAR.blend" --python tools\export_blender_models.py -- car  "%CD%\models\f1car.obj"
%B% -b "%USERPROFILE%\Downloads\free-wheels-lamborghini-sc20-sdc\source\SC20 RIMS.blend" --python tools\export_blender_models.py -- wheel "%CD%\models\sc20\sc20_wheel.obj"
python tools\prepare_textures.py "%USERPROFILE%\Downloads\free-wheels-lamborghini-sc20-sdc\textures"
```

## Driving against Norris
You drive the blue car with W A S D; Norris's fastest lap (papaya) is a time-trial ghost that
starts when you cross the start/finish line and runs on your lap clock. You start standing
250 m before the line (five red lights on the HUD until you cross it).

Car model: power-limited thrust (~950 W/kg) with traction cap, aero drag (less with DRS open in
the DRS zones at full throttle), braking up to ~5 g, speed-dependent grip (~2 g slow, ~4-5 g fast),
speed-sensitive keyboard steering with understeer/scrub at the limit, slower on the grass/gravel,
kerb vibration, body pitch/roll. Physics runs in ~240 Hz sub-steps with a high-resolution timer;
Norris moves on a Catmull-Rom spline through the telemetry; the chase camera swings in smoothly
and its field of view grows with speed.

HUD: gear lights, speed (orange tick = Norris), throttle, brake, DRS light, off-track light,
lap progress (orange tick = Norris), delta bar (green = you are faster, red = slower, full = 2 s),
minimap with both cars. The window title shows lap time, delta, gap, speeds, last/best lap.

## Track realism and ray tracing (CG9)
- Track 13 m wide, aggregate asphalt, rubbered-in racing line, brake marks in Norris's braking
  zones, concrete strips, ridged red/white kerbs, green painted run-off at the corners, grass
  verges, 20-slot starting grid, double armco barriers on posts with a 3.5 m catch fence
  (wire-mesh shader). Your car hits the barriers (speed scrub, turns along the wall).
- Cars at real size: 5.63 m long, 2.0 m wide (front tyres 305 mm, rear 405 mm, 720 mm diameter).
- Ray tracing as in the CG9 lab (`Raytracer::shade`: shadow ray -> `anyIntersection`, reflection ray):
  - `RayTrace.h`: static sun shadows of ~6800 boxes (trees, grandstands, pit building, gantry,
    boards, barrier posts) ray traced on the CPU at startup into a 2048x2048 shadow map
    (2D grid acceleration, ~2.5 s in Debug)
  - per pixel in `track.frag` / `terrain.frag`: shadow rays against the two cars (9 boxes each,
    4 rays to the sun disc = soft edges) and upward rays for contact shadow under the cars
  - `object.frag`: reflection ray on the car paint, hits the ground plane or the sky (Fresnel)
  - `sky.frag`: one primary ray per pixel (CG9 `Camera::primaryRay`) -> sky gradient, sun, clouds

## Where the data comes from
1. FastF1 downloads the official F1 live-timing archive of the session (the same feed as the
   F1 timing app): lap times from the timing loops, car telemetry (speed, RPM, gear, throttle,
   brake, DRS, ~4 Hz) and car position (X/Y/Z in 1/10 m, ~4 Hz).
2. `session.laps.pick_fastest()` -> Norris's 1:19.327; `lap.get_telemetry()` merges the position
   and car data of that lap on one time axis.
3. `export_monza.py` resamples the lap every 4 m, smooths it, closes the loop and writes
   x/y/z, distance, time, speed, throttle, brake, gear, DRS and curvature for every point.
   Corners come from `session.get_circuit_info()`.
4. The track ribbon is built around this line (Norris's actual path), 13 m wide; kerbs where the
   curvature is high, DRS zones where his DRS flap was open; the heightmap from the elevation.
5. In the program Norris is replayed by his time stamps (Catmull-Rom between the points).
   Limits: ~4 Hz samples (~23 m apart at 330 km/h), position accuracy ~1-2 m, and the real
   track edges, kerbs and barriers are not in the data (they are estimated).

## Matching the official map and photos
- Tricolore kerbs (red / white / green / white), painted run-off at the corners (green, white
  line, red band like the Parabolica exit), blue advertising boards on the wide corner barriers
- Grandstands with crowds (mostly red) along the main straight, at the Rettifilo (T1/T2) and the
  Parabolica (T11); yellow start bridge with the start lights
- Official timing from FastF1: sector lines at 1895 m / 3705 m (Norris 26.492 / 26.579 / 26.256 s),
  speed trap (346 km/h); DRS detection lines before T7 and in the Parabolica
- Minimap oriented and coloured like the F1 map: sector 1 red, 2 blue, 3 yellow, DRS zones and
  detection points green, speed trap magenta, pit lane grey
- HUD: sector boxes (green = faster than Norris, yellow = slower), speed trap in the title

## Pit lane and pit stop
- Pit lane on the infield side of the main straight: entry after the Parabolica, exit before T1,
  pit wall, 10 garages (yours has the blue frame and the yellow box on the lane)
- 80 km/h limiter between the white speed limit lines (blue light on the HUD)
- Drive into the pit lane and towards your yellow box: the crew takes the car, stops it in the box,
  jacks it up and changes all four wheels (2.3 s, yellow progress bar), the release light turns
  green and the car is driven back to the lane, then you have control again
- 17 crew members (wheel guns, tyre off / tyre on, jacks, stabilisers, release man)
- `CG7.exe --pittest` – the autopilot drives into the pits and saves screenshots of the stop

## Drivers menu, rivals and suspension
- `export_monza.py` also writes every driver's fastest lap of the session to `data/drivers/`
  (20 drivers for 2024 Monza qualifying: line, speed, throttle, brake, gear, DRS, sectors,
  speed trap, team colour). Another year / session: `export_monza.py 2023 Q`.
- **M** (or Tab) opens the drivers menu: Up/Down select, Space show / hide that driver's ghost,
  R race against this driver (delta bar, sector colours, speed trap compare with their lap),
  L take their team's livery for your car, A show all, H hide all, M / Esc close.
- Ghosts in their team colours with name labels; **N** puts the cameras on you / each rival.
- Timing tower (top left): order of everybody at your position on the lap, gaps in seconds.
- Suspension: every wheel samples the surface under it (track, kerbs, verge, pit lane, terrain);
  the body follows the ground (pitch, 75 % of the roll), each wheel drops up to 14 cm into dips
  or compresses on bumps so it keeps touching the ground. Kerbs rattle, the grass is uneven.
  The cars sit on the ground (no gap under the tyres).

## Debris off the track
- Every wheel checks the surface under it: on grass / the verge the tyres throw grass clumps and
  dirt, in the gravel traps stones, on the kerbs a little dust; dust clouds drift behind the car.
  More with speed and throttle, mostly from the rear tyres.
- Particles fly with gravity and drag, bounce, land on the surface they came from and lie there
  ~10 s (gravel dragged onto the track stays on it for a while); max. 4000 pieces.
- Drawn as instanced billboards (`shaders/debris.vert/.frag`), dust see-through without depth writes.
- The marshals sweep everything away every 3 laps; Backspace (restart) clears it too.

## Race mode (the real 2024 Italian GP)
- Data: `export_monza.py` also exports the race of the same weekend to `data/race/` when it is in
  the FastF1 cache (F1's timing archive needs an F1 TV login, see below): every car's position
  (~4 Hz) and car data for the whole race, each lap's end time / position / tyre / pit in-out,
  grid and result, plus the real pit lane path and each team's box measured from where the cars
  drove and stood. The pit lane and garages in the program follow that data.
- **M** menu, top rows: SESSION (qualifying time trial / race), RACE LAPS 1-53 (Left/Right,
  Shift = 5 laps), GRID SLOT (back of the grid, or take a real driver's place - his car is then
  removed), START. Backspace restarts the session, Enter after the finish races again.
- Start: five red lights, then all 20 cars replay their real race (Catmull-Rom between samples),
  including their real pit stops through the pit lane. You can't drive through them (push-out).
- The chequered flag falls when the leader (a real car or you) completes the chosen laps; every
  car finishes when it next crosses the line; the classification uses the real laps of the others.
- HUD: start lights, LAP x/N, your position, timing tower (gaps from 100 m checkpoints, +n LAP,
  tyre compound, PIT), result table.
- Getting the race data: in an interactive terminal run
  `python -c "import fastf1; fastf1.Cache.enable_cache(r'<CG7>\tools\fastf1_cache'); fastf1.get_session(2024, 'Monza', 'R').load()"`
  and sign in with an F1 TV account when asked, then `export_monza.py` again.
- `CG7.exe --racetest`: 1 lap race from the back of the grid, autopilot, 3x speed, screenshots.

## Tyres: wear, grip, punctures
- Compounds soft / medium / hard (start tyre in the M menu, **T** in the car = tyre for the next stop).
- Every tyre wears with distance, more under load (outside tyres in corners, fronts under braking,
  rears under power) and when sliding (scrub, wheelspin, locking), on kerbs and grass.
  Medium: ~2.6 %/lap driven hard -> grip starts to fall after ~18 laps, gone after ~37
  (soft ~11 / ~23, hard ~27 / ~50).
- Worn tyres: less grip, weaker brakes and traction, slower steering, a nervous rear.
- Below 5 % tread a tyre can puncture: it drags, pulls the car to its side, the corner drops
  and the tyre is drawn squashed. A pit stop fits a new set. HUD: 4 tyres with % and compound.

## Weather, time of day and wet tyres (Weather.cpp)
Set in the menu (instant) or in the car: **K** cycles the weather (dry, cloudy, light rain, heavy rain, variable), **[ ]** move the clock 1 h, **U** time-lapse (120x).
- **Time of day:** the sun's position is computed for Monza (45.6 N) in early September (solar noon about 13:23 CEST). It sets the light direction and colour (warm and low at sunset, moonlight at night), the sky gradient, the ambient tint and the stars. The ray traced shadow map (CG9 shadow rays, 2048²) is baked again on a worker thread whenever the sun moves more than 1.5°.
- **Weather:** clouds and rain move toward their targets over about 30 s. *Variable* picks a new weather every 1–3 minutes. Fog gets thicker in heavy rain.
- **Water on the track:** heavy rain makes standing water in about 25 s, and a dry track takes a few minutes in the sun. The water makes the asphalt darker and leaves puddles. The racing line dries first, and drops make ripples. Reflection rays off the water show the sky, the sun and the cars (their ray-tracing boxes). The tyres throw spray and the grass gets darker.
- **Tyres:** `T` also offers **INTERMEDIATE** (green) and **WET** (blue). Grip depends on compound and wetness (`WetGrip`):

| Lap (autopilot, `--wetlap`) | dry | damp (0.45) | standing water |
|---|---|---|---|
| soft | **88.5 s** | 107.4 s | 153.7 s |
| medium | 89.0 s | 109.9 s | 157.0 s |
| hard | 93.5 s | 112.7 s | 160.5 s |
| intermediate | 97.4 s | **99.9 s** | 118.4 s |
| wet | 102.4 s | 103.7 s | **107.6 s** |

  Slicks aquaplane at high speed in standing water. Inters and wets wear several times faster on a dry track because they overheat, while slicks wear less in the wet. Wet grass has very little grip. The weather panel next to the tyres shows the clock, the weather and how wet the track is, with marks at the slick→inter and inter→wet crossovers. A hint appears when you are on the wrong tyres.
- The rivals replay their real (dry) laps, so they are not slowed by the rain.
- `CG7.exe --wetlap` prints the table above, and `CG7.exe --weathertest` saves `wx_*.bmp` screenshots (noon, sunset, night, cloudy, heavy and light rain).

## Session report (key I)
- Writes `data/session/` (your telemetry 20 x per second, laps, tyres, result) and runs
  `tools/session_report.py` in the background with the Python in `data/python.txt` (the FastF1 venv).
- Images like `f1-corner-analysis/compare.py`, with YOU as a driver: speed trace, corner deltas,
  qualifying order with your best lap / race classification, lap times vs the real race, tyre wear.
  Shown in the program (Left/Right, I/Esc), saved in `output/session_<date>/` and `output/latest/`.
- `CG7.exe --tyretest`: tyres wear 40x, puncture, pit, 2 laps, report.

## Source files
The program used to be one file; it is now split by topic. All modules include `Monza.h`.
| File | What it holds |
|---|---|
| `Monza.h` | shared types, constants, `extern` global state, all function prototypes |
| `Globals.cpp` | the global variables, defined once |
| `main.cpp` | `main`, window/GL setup, loading, main loop, test modes, screenshots |
| `Track.cpp` | track data, terrain, track ribbon, scenery, barriers, baked shadows, lap helpers, `SurfaceHeight` |
| `PitLane.cpp` | pit lane geometry, automatic pit stop, animation, crew |
| `Drivers.cpp` | qualifying ghosts of all drivers, Catmull-Rom replay |
| `Race.cpp` | race replay, start, positions, classification |
| `Physics.cpp` | input, autopilot, car physics, tyres, suspension |
| `CarRender.cpp` | Blender car, wheels, liveries, ray-traced shadow boxes |
| `Debris.cpp` | grass / gravel / dust particles |
| `Hud.cpp` | bitmap font, HUD, minimap, menu, timing towers |
| `Report.cpp` | session report (runs `tools/session_report.py`) |
| `Render.cpp` | cameras and the 3D frame |
| `Input.cpp` | keyboard, mouse, title, help |
| `Weather.cpp` | weather, wet track, time of day (sun, sky, re-baked shadows), rain drops, wet tyre grip |

The original single file is kept in `backup/SDL_OGL_Monza_single_file.cpp` (not compiled).

## Run
Build `CG7.sln` (Debug x64) and run from Visual Studio (working directory = `CG7/CG7`).
The NuGet packages (SDL2, GLEW, GLM, Assimp) are not in the repository: Visual Studio restores
them from `packages.config` on the first build. For the session report, put the path of a Python
that has FastF1 installed in `data/python.txt` (one line; not in the repository).
- `CG7.exe --autoshot` – an autopilot drives, every camera is visited and screenshots are saved
- `CG7.exe --simlap` – the autopilot drives one lap without rendering and prints the lap time
  (about 88.9 s at 90 % of Norris's speeds; Norris 79.3 s)

## Controls
| Key | Action |
|-----|--------|
| W / S | throttle / brake (hold S when stopped = reverse) |
| A / D | steer left / right |
| R | back onto the track at the nearest point |
| Backspace | restart from the grid |
| C | cycle the driving cameras: chase → first person → top-down (follows your car, turns with it) |
| 1 / 2 / 3 / 4 / 5 / 6 / 7 | free / chase / first person / overview orbit / TV (Bézier) / orbit around the car / top-down |
| N | cameras on you / the rivals |
| M / Tab | drivers menu |
| arrows, PgUp/PgDn, Shift, right mouse drag | free camera move / up-down / faster / look |
| mouse wheel | zoom (overview: distance, top-down: height) |
| Space | pause |
| O | track overlay: none / speed heat map / throttle-brake (Norris's lap) |
| Z | DRS zones on/off |
| B | Blender car ↔ simple box car |
| F | wireframe |
| P | screenshot (`screenshot_NN.bmp`) |
| T | tyre for the next pit stop: soft / medium / hard / intermediate / wet |
| K | weather: dry / cloudy / light rain / heavy rain / variable (changes gradually) |
| [ / ] | time of day −1 h / +1 h |
| U | time-lapse on/off |
| H, Esc | help, quit |

The original lab code is kept in `SDL_OGL_Heightmap.cpp` (not compiled).
