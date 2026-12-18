# Integration Guide: Adding Improved Track to CG7

## Files Added
- `TrackImproved.h` / `TrackImproved.cpp` — smooth track generation
- `shaders/track_improved.frag` — PBR track shader

## Step 1: Copy Files
Place `TrackImproved.h/.cpp` in `CG7/CG7/` and `track_improved.frag` in `CG7/CG7/shaders/`

## Step 2: Modify SDL_OGL_Monza.cpp

### Add includes (near top):
```cpp
#include "TrackImproved.h"
```

### Add global variables (after existing track globals):
```cpp
// Improved track
GLuint gTrackVAO_Imp = 0, gTrackVBO_Imp = 0, gTrackEBO_Imp = 0;
int gTrackIndexCount_Imp = 0;
Shader gTrackShader_Imp;
bool gUseImprovedTrack = true;
```

### In `initGL()`, replace track building:
```cpp
// OLD: BuildTrackMesh();
// NEW: Build improved track mesh

// Extract control points from loaded track data
std::vector<glm::vec3> controlPts;
std::vector<float> controlDists, controlSpeedN, controlPedal;
std::vector<int> controlCurb;
controlPts.reserve(gTrack.pts.size());
controlDists.reserve(gTrack.pts.size());
controlSpeedN.reserve(gTrack.pts.size());
controlPedal.reserve(gTrack.pts.size());
controlCurb.reserve(gTrack.pts.size());

for (auto& p : gTrack.pts) {
    controlPts.push_back(p.pos);
    controlDists.push_back(p.dist);
    float speedN = (p.speed - gTrack.minSpeed) / (gTrack.maxSpeed - gTrack.minSpeed);
    controlSpeedN.push_back(speedN);
    float pedal = (p.brake > 0.5f) ? -1.0f : p.throttle / 100.0f;
    controlPedal.push_back(pedal);
    controlCurb.push_back(p.curb);
}

// Convert corners
std::vector<CornerInfo> corners;
for (auto& c : gTrack.corners) {
    corners.push_back({c.number, c.letter, c.index, 
                       100.0f, 0.0f, false}); // radius/banking filled by generator
}

// Build improved mesh (1200 samples = very smooth)
BuildTrackMeshImproved(controlPts, controlDists, controlSpeedN, controlPedal, controlCurb,
                       gTrack.length, corners, 1200,
                       gTrackVAO_Imp, gTrackVBO_Imp, gTrackEBO_Imp, gTrackIndexCount_Imp);

// Load improved shader
gTrackShader_Imp.Load("./shaders/track_improved.vert", "./shaders/track_improved.frag");
```

### Create `track_improved.vert` (simple passthrough):
```glsl
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUV;
layout(location=3) in vec3 aAux;

out vec3 FragPos;
out vec3 Normal;
out vec2 uv;
out vec3 aux;

uniform mat4 view;
uniform mat4 proj;
uniform mat4 model;

void main() {
    vec4 worldPos = model * vec4(aPos, 1.0);
    FragPos = worldPos.xyz;
    Normal = mat3(model) * aNormal;
    uv = aUV;
    aux = aAux;
    gl_Position = proj * view * worldPos;
}
```

### In `render()`, replace track drawing:
```cpp
// OLD track draw
// gTrackShader.use(); ... glBindVertexArray(gTrackVAO); glDrawElements(...)

// NEW:
if (gUseImprovedTrack)
{
    gTrackShader_Imp.use();
    gTrackShader_Imp.setMat4("view", gView);
    gTrackShader_Imp.setMat4("proj", gProj);
    gTrackShader_Imp.setMat4("model", glm::mat4(1.0f));
    SetCommonLighting(gTrackShader_Imp);
    
    gTrackShader_Imp.setFloat("halfWidth", BASE_HALF_W);
    gTrackShader_Imp.setFloat("kerbWidth", BASE_KERB_W);
    gTrackShader_Imp.setInt("overlayMode", gOverlay);
    gTrackShader_Imp.setBool("showDrs", gShowDrs);
    gTrackShader_Imp.setFloat("time", SDL_GetTicks() / 1000.0f);
    gTrackShader_Imp.setFloat("trackLength", gTrack.length);
    gTrackShader_Imp.setInt("drsCount", (int)std::min<size_t>(gTrack.drsZones.size(), 4));
    for (size_t z = 0; z < gTrack.drsZones.size() && z < 4; z++)
        gTrackShader_Imp.setVec2("drsZones[" + std::to_string(z) + "]", gTrack.drsZones[z]);
    
    glBindVertexArray(gTrackVAO_Imp);
    glDrawElements(GL_TRIANGLES, gTrackIndexCount_Imp, GL_UNSIGNED_INT, 0);
}
else
{
    // Original track code unchanged
}
```

### Add toggle key in `HandleKeyDown`:
```cpp
case SDLK_T:
    gUseImprovedTrack = !gUseImprovedTrack;
    printf("Track mode: %s\n", gUseImprovedTrack ? "Improved (Catmull-Rom)" : "Original");
    break;
```

## Step 3: Update CMakeLists.txt / VCXPROJ
Add `TrackImproved.cpp` to sources.

### For CMake:
```cmake
add_executable(CG7
    SDL_OGL_Monza.cpp
    TrackImproved.cpp
    Shader.cpp
    Camera.cpp
    PartModel.cpp
    ...
)
```

### For Visual Studio:
Right-click Source Files → Add → Existing Item → Select `TrackImproved.cpp`

## Step 4: Build & Run
1. Build project
2. Run — press **T** to toggle between original and improved track
3. Improved track features:
   - ✅ Smooth Catmull-Rom centerline (no sharp angles)
   - ✅ Proper banking in corners (up to 12°)
   - ✅ Variable track width (wider in corners)
   - ✅ No twisting (parallel transport frames)
   - ✅ PBR asphalt with rubber line, marbles, grain
   - ✅ Animated kerb chevrons
   - ✅ Sand traps at tight corners
   - ✅ DRS zone green chevrons

## Troubleshooting
| Issue | Fix |
|-------|-----|
| Shader compilation error | Check `track_improved.vert` exists in shaders/ |
| Track looks same | Press **T** to enable improved track |
| Black track | Check `SetCommonLighting` is called for improved shader |
| Crash on startup | Ensure `BuildTrackMeshImproved` called AFTER `LoadTrack` |
| White texture | Check `trackLength` uniform is passed |

## Performance
- 1200 samples × 6 columns = ~7200 vertices (vs original ~n×6)
- Single draw call, same as original
- Runs at same FPS on modern GPUs