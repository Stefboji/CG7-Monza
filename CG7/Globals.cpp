// CG7 Monza - the global state of the program (declared extern in Monza.h)
#include "Monza.h"

TrackData gTrack;
// grass verge / painted run-off strip of the track mesh
// ------------------------------------------------------------------------------------
// Window / GL objects
// ------------------------------------------------------------------------------------
SDL_Window* gWindow = NULL;
SDL_GLContext gContext;
int gWidth = 1280, gHeight = 720;
Shader gTerrainShader, gTrackShader, gObjectShader, gHudShader, gSkyShader, gDebrisShader;
GLuint gSkyVAO = 0;
GLuint gFenceVAO = 0, gFenceVBO = 0;
int gFenceCount = 0;
// catch fence (wire mesh shader)
std::vector<float> gBarrierOff[2];
// per track point: barrier distance on the right [0] / left [1] side, 0 = none
// ray tracing (CG9): boxes of the static scenery, baked shadow map, car boxes for per-pixel shadow rays
std::vector<OBB> gOccluders;
bool gRecordOccluders = false;
GLuint gShadowTex = 0;
std::vector<unsigned char> gShadowCPU;
std::vector<glm::mat4> gOccInv;
GLuint gTerrainVAO, gTerrainVBO, gTerrainEBO;
GLuint heightTexID = 0, diffuseTexID = 0;
int xRes = 384, zRes = 384;
// terrain grid vertices per axis (CG7 plane)
GLuint gTrackVAO, gTrackVBO, gTrackEBO;
int gTrackIndexCount = 0;
GLuint gCubeVAO, gCubeVBO;
GLuint gCylVAO, gCylVBO;
int gCylCount = 0;
// unit cylinder (radius 1, height 1 along y) for the rims
// Blender models (exported to OBJ by tools/export_blender_models.py)
PartModel gCarModel, gTyreModel;
bool gUseBlenderCar = true;
PartModel gWheelModel;
// SC20 wheel (tyre, rim, brake disc, caliper)
glm::mat4 gWheelFix(1.0f);
// wheel OBJ -> radius 1, centred, axle along z, outboard +z
float gWheelWidthUnit = 1.0f;
bool gShowDrs = true;
glm::mat4 gTyreFix(1.0f);
// tyre OBJ -> unit radius ring centred at the origin, axle along y
GLuint gSceneryVAO, gSceneryVBO;
int gSceneryVertexCount = 0;
GLuint gQuadVAO, gQuadVBO;
GLuint gMapVAO, gMapVBO;
int gMapCount = 0;
glm::vec2 gMapCenter;
float gMapScale = 1;
// CPU copy of the heightmap (for placing objects and ray casting)
std::vector<unsigned char> gHeightCPU;
int gHW = 0, gHH = 0;
CamMode gCamMode = CAM_CHASE;
Camera camera(glm::vec3(0.0f, 300.0f, 900.0f));
glm::vec3 gEye, gTarget;
// used by the scripted cameras
glm::vec3 gChaseEye(0), gChaseLook(0);
bool gChaseInit = false;
float gOrbitAngle = 0.0f, gOrbitRadius = 1900.0f;
float gFov = 50.0f;
bool gRightDown = false;
float deltaTime = 0.0f;
bool gPaused = false, gWireframe = false;
int gOverlay = 0;
glm::vec3 gChaseDir(0, 0, -1);
float gFovSmooth = 50.0f;
// top-down camera: stays above the car and turns with it (the car always points up the screen)
float gTopHeight = 45.0f;
// mouse wheel changes it
glm::vec3 gTopDir(0, 0, -1), gTopFocus(0);
bool gTopInit = false;
CarState gNorris;
// replay of the fastest lap (ghost synced to your lap time)
CarState gPlayer;
// you
bool gCamOnNorris = false;
std::vector<Driver> gDrivers;
// sorted by lap time (qualifying order)
int gRef = 0;
// the driver you race against (delta, sectors, the main ghost)
int gCamDriver = -1;
// N: which rival the cameras follow
bool gMenuOpen = false;
// M: drivers menu
int gMenuSel = 0;
glm::vec3 gPlayerLivery(0.08f, 0.2f, 0.7f), gPlayerLivery2(0.95f);
GLuint gTextVAO = 0, gTextVBO = 0;
float gAutoLatOffset = 0.0f;
std::vector<DebrisParticle> gDebris;
GLuint gDebrisVAO = 0, gDebrisVBO = 0;
int gDebrisLapClearCount = 0;
// lap count at the last clean-up (debris is swept every 3 laps)
float gDebrisAcc[4] = { 0, 0, 0, 0 };
PlayerPhysics gPhys;
// lap timing against Norris
bool gLapRunning = false;
// the timer starts when you cross the start/finish line
float gLapClock = 0;
// your lap time = Norris replay time
float gLastLap = 0, gBestLap = 0;
int gLapCount = 0;
bool gCheckpoint = false;
// passed the far side of the circuit this lap
float gDelta = 0;
// your time - Norris's time at the same lap distance
bool gAutopilot = false;
// --autoshot / --simlap: the program drives
// your sector splits / speed trap this lap
float gMySplit[2] = { 0, 0 };
int gMySector = 0;
// timing lines passed this lap
float gMySectorTimes[3] = { 0, 0, 0 };
// last completed sectors
float gMyTrap = 0;
float gDrsDetect[2] = { 0, 0 };
// DRS detection lines (lap distance)
// ---- pit lane (infield side of the main straight, as at Monza) ----
float gInfieldSide = 1.0f;
// stationary time of the stop
float gPitEntry = 0;
// lap distance where the pit lane leaves the track (pit coordinate u = 0)
float gPitLength = 960.0f;
float gPitLimit0 = 190.0f, gPitLimit1 = 790.0f;
// speed limit lines (u)
float gPitBox0 = 330.0f;
// first garage box (u) - without race data
// pit lane measured from the race data (data/race/pitlane.txt): lateral offset every 5 m + team boxes
std::vector<float> gPitProfile;
std::vector<PitBox> gPitBoxes;
int gMyBox = 0;
GameMode gMode = MODE_QUALI, gMenuMode = MODE_QUALI;
RacePhase gRacePhase = RACE_LIGHTS;
std::vector<RaceCar> gRaceCars;
// grid order
float gRaceTime = 0.0f;
// s since lights out (negative = start procedure)
float gLightsHold = 0.5f;
int gRaceTotalLaps = 53, gRaceLaps = 5, gRaceSlot = -1;
// slot: -1 = back of the grid, else take that driver's place
float gFlagTime = 1e9f;
// chequered flag (leader completes gRaceLaps)
bool gPlayerFinished = false;
float gPlayerFinishTime = 0.0f;
int gPlayerFinishLaps = 0, gPrevLapCount = 0;
float gPlayerRaceDist = 0.0f;
std::vector<float> gPlayerCp;
// your race distance checkpoints (every 100 m): time
float gTimeScale = 1.0f;
TyreSet gTyres;
int gStartCompound = TYRE_MEDIUM, gNextCompound = TYRE_HARD;
float gTyreWearMul = 1.0f;
// --tyretest makes them wear faster
float gTyreFront = 1.0f, gTyreRear = 1.0f, gTyreAvg = 1.0f;
// grip factors this step
int gPunctures = 0, gPitStops = 0;
float gSimClock = 0.0f;
std::vector<TelSample> gTel;
std::vector<LapRecord> gLapRecords;
bool gLapPitted = false, gLapFlat = false;
int gRecLapCount = 0;
float gRecTimer = 0.0f;
// report: python script in the background, then the images in an overlay
std::atomic<int> gReportState{ 0 };
// 0 idle, 1 running, 2 finished, 3 failed
std::vector<GLuint> gReportTex;
std::vector<glm::ivec2> gReportSize;
std::vector<std::string> gReportTitle;
int gReportView = -1;
// image shown, -1 = viewer closed
std::string gReportDir;
std::vector<ResultRow> gResults;
PitState gPitState = PIT_NONE;
float gPitTimer = 0, gPitU = 0, gPitStartU = 0, gPitLat0 = 0, gLastStop = 0;
float gCrewBlend = 0;
// 0 = crew waits at the garage, 1 = crew around the car
bool gPitLimiter = false;
bool gAutoPit = false;
// --pittest: the autopilot drives into the pits
GLuint gPitVAO = 0, gPitVBO = 0, gPitEBO = 0;
int gPitIndexCount = 0;
float gMapRot = 0.0f;
// minimap rotation: main straight horizontal at the bottom, like the F1 map
glm::vec3 gLightDir = glm::normalize(glm::vec3(0.55f, 0.62f, 0.45f));
// afternoon sun, ~38 deg high
glm::vec3 gLightColor(1.0f, 0.97f, 0.9f);
glm::vec3 gSkyColor(0.74f, 0.81f, 0.90f);
// horizon colour of sky.frag (fog)
float gFogDensity = 1.0f / 4500.0f;
glm::mat4 gView, gProj;
int gShotCounter = 0;
bool gRequestShot = false;
float gTyreWidthUnit = 1.0f;

// weather and time of day
int gWeather = WX_DRY;
float gTimeOfDay = 15.0f;
bool gTimeLapse = false;
float gRain = 0.0f, gCloud = 0.15f;
float gRainTarget = 0.0f, gCloudTarget = 0.15f;
float gWetness = 0.0f;
float gSunHeight = 0.62f;
glm::vec3 gAmbientTint(1.0f), gSkyZenith(0.28f, 0.50f, 0.85f);
float gVariableTimer = 0.0f;
