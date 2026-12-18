# Ideas for improving CG7 Monza

Ideas grouped by area, roughly from "most value for the effort" to "big projects".
File references point to where the change would go.

## Quick wins

- **Puncture threshold mismatch.** The comment above `WearTyres` (`Physics.cpp`) says a tyre can
  puncture below 10 %, but the code checks `cond < 0.05f`. Pick one and make them agree.
- **Text drawing allocates every call.** `DrawText` (`Hud.cpp`) builds a new `std::vector` and
  calls `glBufferData` for every string, every frame. Batch all HUD text into one buffer per
  frame (one upload and one draw call), or cache static strings.
- **Rain buffer is rebuilt every frame.** `DrawRain` (`Weather.cpp`) re-uploads up to 12 000
  lines with `GL_STREAM_DRAW`. Upload the drops once and move them in the vertex shader
  (position = start + fall · time, wrapped with `mod` around the camera box). This removes the
  CPU loop and the upload.
- **Lowercase and missing glyphs.** The 5×7 font only has capitals, and unknown characters draw
  as blanks. Add lowercase letters and a visible "?" fallback, or switch to a font atlas texture
  (stb_truetype, one textured quad per character).
- **Linear glyph lookup.** `Glyph()` searches the font table one entry at a time. A 128-entry
  lookup table indexed by the character is simpler and faster.
- **Hard-coded Python path.** `data/python.txt` holds an absolute path to one machine's venv.
  Fall back to `py -3` / `python` automatically and show a clear message in the HUD when
  FastF1 is not installed.
- **Old report folders pile up.** Every report adds an `output/session_<date>` folder that is
  never deleted. Keep the last N (for example 10).

## Physics and driving feel

- **Per-wheel grip.** Grip is averaged per axle (`TyreFactors`), so a worn left side feels the
  same as a worn right side. Using the four tyres separately (or at least left/right per axle)
  would make the car pull towards the worn side and react differently in left and right turns,
  which matters a lot at Monza (mostly right-handers).
- **Tyre temperature.** Add a temperature per tyre: heats up with sliding and load, cools on
  straights and in rain. Grip peaks in a temperature window. This gives a real out-lap and makes
  the intermediates overheating on a dry track a physical effect instead of a wear multiplier.
- **Oversteer.** Today only understeer is modelled (the front grip limit). A simple rear grip
  limit with a yaw-rate term would allow power oversteer out of slow corners and snaps on worn
  rears, instead of the sine-wave wobble.
- **Real gearbox and engine.** Gears come from a speed table. A torque curve, RPM and shift
  points (auto or paddles) would make the HUD gear honest and allow engine braking per gear.
- **Collision shapes.** Cars are a point with a buffer around the centre (walls: 1.1 m, cars:
  5.4 × 1.95 m box). Use the car's oriented box (4 corners) against the wall polyline and
  box-vs-box (SAT) against other cars, so hitting with the nose or a corner behaves differently.
- **Damage.** A hard wall hit could break the front wing (less front grip, more drag) and force
  a pit stop for a new nose.
- **Analog input.** Add gamepad / wheel support through `SDL_GameController` (triggers for
  throttle and brake, stick for steering). Keyboard ramping can stay as the fallback.
- **Fixed timestep with interpolation.** Physics runs in ~240 Hz sub-steps of the frame time.
  A true fixed-step accumulator (constant `h`, render interpolation between the last two
  states) makes the simulation identical on 60 Hz and 144 Hz monitors and replays exact.

## Other cars and racing

- **Cars that react.** The real drivers are replays and drive through your line. A simple AI
  layer could follow the recorded line but brake / move aside when you are alongside, which
  makes overtaking and defending possible.
- **Slipstream.** Less drag when you are within ~1 s behind another car on a straight (and the
  replay cars already give the positions needed).
- **Blue flags, penalties, track limits.** Count lap times as deleted when all four wheels are
  off at the same corner, like the real rules.
- **Ghost of your own best lap.** Record your fastest lap (already sampled in `gTel`) and replay
  it as a ghost next to the FastF1 drivers.
- **Other tracks and seasons.** `export_monza.py` already takes a year and session. Generalising
  it (and the pit lane / barrier offsets) to any circuit FastF1 has would turn the project into
  a multi-track sim.

## Graphics

- **Dynamic shadows for cars.** The static shadows are ray traced and re-baked when the sun
  moves. Cars could use a small shadow map (or cascaded shadow maps) that follows the camera.
- **Wet road reflections.** Screen-space reflections or a planar reflection pass for standing
  water, instead of only the sky / sun / livery approximation in `track.frag`.
- **Spray behind cars in the rain.** Reuse the debris particle system (`Debris.cpp`) for water
  spray from the rear tyres, scaled by speed and wetness. Very visible effect for little code.
- **Rain on the camera.** Droplets on the onboard / TV camera lens (a screen-space pass).
- **HDR and tone mapping.** Render to a floating-point framebuffer, add bloom on the sun and
  brake lights, and tone map. Sunsets and night would look much better.
- **Instancing.** Grandstand spectators, trees and rain can use instanced draws instead of
  per-object or per-frame vertex rebuilding.

## Code structure

- **Fewer globals.** Most state lives in globals declared in `Monza.h` (`gPlayer`, `gPhys`,
  `gTyres`, `gRain`...). Grouping them into a few structs (`World`, `Race`, `Weather`, `Hud`) and
  passing them explicitly would make the code easier to test and reuse.
- **Split `Monza.h`.** One header declares everything. Per-module headers (`Physics.h`,
  `Weather.h`, `Hud.h`...) would cut rebuild times and make dependencies visible.
- **CMake build.** The project only builds with Visual Studio + NuGet packages. A CMake file
  (with vcpkg for SDL2, GLEW, GLM, Assimp) would build on any machine and in CI.
- **Unit tests for the pure functions.** `WetGrip`, `TyreGrip`, `CompoundWearFactor`,
  `SunDirection`, `GhostTimeAtDist` and the lap timing are pure and easy to test. The existing
  `--simlap` mode could become an automated regression test (lap time and tyre wear within a
  tolerance).
- **Remove the backup file.** `backup/SDL_OGL_Monza_single_file.cpp` is the old single-file
  version; git history now keeps old versions.
- **Settings file.** Physics constants (grip, drag, wear rates, weather timings) are scattered
  as literals. A small config file loaded at startup would allow tuning without recompiling.

## Python / data pipeline

- **Data format.** The C++ side parses custom text files line by line. A single binary or JSON
  file per session, with a version number, would be faster to load and safer to change.
- **Live report without Python.** Simple graphs (speed trace, lap times) could be drawn directly
  with the HUD code, keeping Python only for the full FastF1 comparison.
- **Pin the Python dependencies.** Add a `requirements.txt` (fastf1, pandas, numpy, scipy,
  matplotlib, pillow) and note the Python version that works with pandas.
