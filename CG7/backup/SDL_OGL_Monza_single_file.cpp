// CG7 - Monza circuit in OpenGL from FastF1 data
//
// Data: tools/export_monza.py uses the open source FastF1 library to load the fastest
// lap of the 2024 Italian GP qualifying (car position X/Y/Z + speed/throttle/brake/gear)
// and writes data/monza_track.txt plus a heightmap built from the track elevation.
//
// Uses the techniques of the previous labs:
//   CG2/CG3  - VAO/VBO/EBO, shaders, textures (stb_image)
//   CG4      - camera class, Phong lighting
//   CG5      - Bezier curves with de Casteljau (cinematic TV camera)
//   CG5.2/6  - Assimp models, hierarchical transforms (car -> wheel slot -> steer -> spin, DRS flap)
//   CG7      - heightmap terrain drawn with triangle strips (height read in the vertex shader)
//
// You drive a car with W A S D against Norris's fastest lap, replayed as a ghost that starts
// when you cross the start/finish line (classic time-trial ghost, synced to your lap time).
//
// Controls
//   W throttle  S brake / reverse  A D steer   R back onto the track   Backspace restart from the grid
//   1 free camera (arrows, PgUp/PgDn, right mouse look)  2 chase  3 onboard  4 overview
//   5 TV (Bezier)  6 orbit the car  7 top-down   C cycle chase / first person / top-down
//   N cameras follow you / Norris
//   Space pause, O telemetry overlay, Z DRS zones, F wireframe, P screenshot, H help, Esc quit

#include <GL\glew.h>

#include <SDL.h>
#include <SDL_opengl.h>
#include <stdio.h>
#include <gl\GLU.h>

#include <glm\glm.hpp>
#include <glm\gtc\matrix_transform.hpp>
#include <glm\gtc\type_ptr.hpp>
#include <glm\gtc\constants.hpp>

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <random>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <thread>
#include <atomic>
#include <ctime>
#include <direct.h>

#include "Shader.h"
#include "Camera.h"
#include "DeCasteljau.h"
#include "PartModel.h"
#include "RayTrace.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

// ------------------------------------------------------------------------------------
// Track data (from FastF1)
// ------------------------------------------------------------------------------------
struct TrackPoint
{
	glm::vec3 pos;      // OpenGL world (x, up, z) in meters
	float dist;         // lap distance (m)
	float time;         // lap time at this point (s)
	float speed;        // km/h
	float throttle;     // 0..100
	float brake;        // 0..1
	int gear;
	int curb;           // 1 = kerbs (track bends)
	float curv;         // signed curvature 1/m
	int drs = 0;        // 1 = DRS flap open (telemetry)
};

struct Corner
{
	int number;
	std::string letter;
	int index;          // nearest centerline point
};

struct TrackData
{
	std::string eventName = "Monza", session = "Q", driver = "?";
	int year = 0;
	float lapTime = 1, length = 1;
	float terMinX = -1000, terMinZ = -1000, terSize = 2000, hMin = 0, hMax = 1;
	std::vector<TrackPoint> pts;
	std::vector<Corner> corners;
	std::vector<glm::vec2> drsZones;   // lap distance from / to
	float sector[3] = { 0, 0, 0 };     // Norris's official sector times
	float sectorDist[2] = { 0, 0 };    // lap distance of the sector 1 / 2 timing lines
	float trapSpeed = 0, trapDist = 0; // official speed trap
	float minSpeed = 0, maxSpeed = 1;
} gTrack;

const float HALF_W = 6.5f;   // half track width (Monza is ~13 m wide)
const float KERB_W = 1.5f;
const float APRON_W = 4.0f;  // grass verge / painted run-off strip of the track mesh

// ------------------------------------------------------------------------------------
// Window / GL objects
// ------------------------------------------------------------------------------------
SDL_Window* gWindow = NULL;
SDL_GLContext gContext;
int gWidth = 1280, gHeight = 720;

Shader gTerrainShader, gTrackShader, gObjectShader, gHudShader, gSkyShader, gDebrisShader;
GLuint gSkyVAO = 0;
GLuint gFenceVAO = 0, gFenceVBO = 0; int gFenceCount = 0;   // catch fence (wire mesh shader)
std::vector<float> gBarrierOff[2];   // per track point: barrier distance on the right [0] / left [1] side, 0 = none

// ray tracing (CG9): boxes of the static scenery, baked shadow map, car boxes for per-pixel shadow rays
std::vector<OBB> gOccluders;
bool gRecordOccluders = false;
GLuint gShadowTex = 0;
std::vector<unsigned char> gShadowCPU;
const int SHADOW_RES = 2048;
std::vector<glm::mat4> gOccInv;

GLuint gTerrainVAO, gTerrainVBO, gTerrainEBO;
GLuint heightTexID = 0, diffuseTexID = 0;
int xRes = 384, zRes = 384;   // terrain grid vertices per axis (CG7 plane)

GLuint gTrackVAO, gTrackVBO, gTrackEBO; int gTrackIndexCount = 0;
GLuint gCubeVAO, gCubeVBO;
GLuint gCylVAO, gCylVBO; int gCylCount = 0;   // unit cylinder (radius 1, height 1 along y) for the rims

// Blender models (exported to OBJ by tools/export_blender_models.py)
PartModel gCarModel, gTyreModel;
bool gUseBlenderCar = true;
PartModel gWheelModel;          // SC20 wheel (tyre, rim, brake disc, caliper)
glm::mat4 gWheelFix(1.0f);      // wheel OBJ -> radius 1, centred, axle along z, outboard +z
float gWheelWidthUnit = 1.0f;
bool gShowDrs = true;
glm::mat4 gTyreFix(1.0f);   // tyre OBJ -> unit radius ring centred at the origin, axle along y
GLuint gSceneryVAO, gSceneryVBO; int gSceneryVertexCount = 0;
GLuint gQuadVAO, gQuadVBO;
GLuint gMapVAO, gMapVBO; int gMapCount = 0;
glm::vec2 gMapCenter; float gMapScale = 1;

// CPU copy of the heightmap (for placing objects and ray casting)
std::vector<unsigned char> gHeightCPU; int gHW = 0, gHH = 0;

// ------------------------------------------------------------------------------------
// Camera / state
// ------------------------------------------------------------------------------------
enum CamMode { CAM_FREE = 1, CAM_CHASE, CAM_ONBOARD, CAM_OVERVIEW, CAM_TV, CAM_CARORBIT, CAM_TOP };
CamMode gCamMode = CAM_CHASE;
Camera camera(glm::vec3(0.0f, 300.0f, 900.0f));
glm::vec3 gEye, gTarget;          // used by the scripted cameras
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
float gTopHeight = 45.0f;          // mouse wheel changes it
glm::vec3 gTopDir(0, 0, -1), gTopFocus(0);
bool gTopInit = false;

// ---- cars ----
struct CarState
{
	glm::vec3 pos = glm::vec3(0), fwd = glm::vec3(0, 0, -1);
	float speed = 0;           // km/h
	float throttle = 0;        // 0..100
	float brake = 0;           // 0..1
	int gear = 1;
	float dist = 0;            // lap distance (m)
	int index = 0;             // nearest centerline point
	bool drs = false;
	float flap = 0;            // DRS flap 0..1 (animated)
	float wheelAngle = 0;      // wheel spin (rad)
	float steer = 0;           // front wheel angle (rad), > 0 = left
	float pitch = 0, roll = 0; // body motion from the accelerations (rad)
	float longAcc = 0;         // m/s^2 (smoothed, for the body pitch)
	bool player = false;
	// pit stop animation
	float lift = 0;                    // car raised by the jacks (m)
	glm::vec2 wheelOff[4] = {};        // wheel moved by the crew: x = outwards, y = forwards (m)
	bool extraWheels = false;          // a second set of wheels in the crew's hands
	glm::vec2 extraOff = glm::vec2(0);
	// livery and suspension
	glm::vec3 livery = glm::vec3(1.0f, 0.5f, 0.0f), livery2 = glm::vec3(0.08f);
	std::string code;
	float gPitch = 0, gRoll = 0;       // body attitude from the ground under the 4 wheels (rad)
	float wheelDrop[4] = { 0, 0, 0, 0 };   // suspension travel: + = wheel hangs down to reach lower ground
	bool suspInit = false;
	bool flat[4] = { false, false, false, false };   // punctured tyre: drawn squashed, corner sits lower
};
CarState gNorris;              // replay of the fastest lap (ghost synced to your lap time)
CarState gPlayer;              // you
bool gCamOnNorris = false;     // N: the cameras follow a rival instead of you

// every driver's fastest lap of the session (FastF1), replayed as ghost cars
struct Driver
{
	std::string code, name, team;
	glm::vec3 color = glm::vec3(0.6f);
	float lapTime = 0, length = 1;
	float sector[3] = { 0, 0, 0 };
	float trap = 0;
	std::vector<TrackPoint> pts;
	bool active = false;       // shown as a ghost
	CarState car;
};
std::vector<Driver> gDrivers;   // sorted by lap time (qualifying order)
int gRef = 0;                   // the driver you race against (delta, sectors, the main ghost)
int gCamDriver = -1;            // N: which rival the cameras follow
bool gMenuOpen = false;         // M: drivers menu
int gMenuSel = 0;
glm::vec3 gPlayerLivery(0.08f, 0.2f, 0.7f), gPlayerLivery2(0.95f);
GLuint gTextVAO = 0, gTextVBO = 0;
float gAutoLatOffset = 0.0f;    // autopilot: drive off the racing line (suspension test)

// ------------------------------------------------------------------------------------
// Debris: grass, dirt and gravel thrown up by the tyres off the track, kerb dust, dust clouds
// (emitted / simulated in EmitDebris / UpdateDebris, drawn as instanced billboards)
// ------------------------------------------------------------------------------------
enum DebrisType { DEB_GRASS = 0, DEB_DIRT = 1, DEB_GRAVEL = 2, DEB_DUST = 3 };
struct DebrisParticle
{
	glm::vec3 pos, vel, color;
	float size = 0.1f, life = 1.0f, maxLife = 1.0f;
	float ground = 0.0f;       // surface height where it was thrown up (landing height)
	int type = DEB_GRASS;
	bool resting = false;      // landed: lies on the ground until it fades
};
std::vector<DebrisParticle> gDebris;
GLuint gDebrisVAO = 0, gDebrisVBO = 0;
int gDebrisLapClearCount = 0;  // lap count at the last clean-up (debris is swept every 3 laps)
float gDebrisAcc[4] = { 0, 0, 0, 0 };   // fractional particles per wheel
const size_t MAX_DEBRIS = 4000;
void EmitDebris(float dt);
void UpdateDebris(float dt);

// player vehicle model (simple F1-like point mass + bicycle steering)
struct PlayerPhysics
{
	float yaw = 0;             // heading, fwd = (cos yaw, 0, sin yaw)
	float v = 0;               // m/s along the heading (negative = reverse)
	float throttleIn = 0, brakeIn = 0, steerIn = 0;   // smoothed driver inputs
	float steer = 0;           // front wheel angle (rad)
	float y = 0;               // ride height (smoothed)
	float latAcc = 0, longAcc = 0;
	float lateral = 0;         // signed distance from the centerline (m, + = right)
	bool offTrack = false;
	bool reverse = false;
	float reverseTimer = 0;
	bool wallContact = false;
	bool pitSidePrev = false, pitSideValid = false;
} gPhys;

// lap timing against Norris
bool gLapRunning = false;      // the timer starts when you cross the start/finish line
float gLapClock = 0;           // your lap time = Norris replay time
float gLastLap = 0, gBestLap = 0;
int gLapCount = 0;
bool gCheckpoint = false;      // passed the far side of the circuit this lap
float gDelta = 0;              // your time - Norris's time at the same lap distance
bool gAutopilot = false;       // --autoshot / --simlap: the program drives

// your sector splits / speed trap this lap
float gMySplit[2] = { 0, 0 };
int gMySector = 0;             // timing lines passed this lap
float gMySectorTimes[3] = { 0, 0, 0 };   // last completed sectors
float gMyTrap = 0;
float gDrsDetect[2] = { 0, 0 };          // DRS detection lines (lap distance)

// ---- pit lane (infield side of the main straight, as at Monza) ----
float gInfieldSide = 1.0f;     // +1: the infield is on the right of the driving direction
const float PIT_OFF = 26.0f;   // lateral distance of the pit lane centre from the racing line
const float PIT_HALF = 4.5f;   // half width of the pit lane
const float PIT_RAMP = 160.0f; // length of the entry / exit roads
const float PIT_SPEED = 80.0f / 3.6f;
const float BOX_LAT = 1.6f;    // you stop 1.6 m from the lane centre, towards the garages
const float PIT_BOX_LEN = 14.0f;
const int PIT_BOXES = 10, MY_BOX = 4;
const float PIT_SERVICE_TIME = 2.3f;       // stationary time of the stop
float gPitEntry = 0;           // lap distance where the pit lane leaves the track (pit coordinate u = 0)
float gPitLength = 960.0f;
float gPitLimit0 = 190.0f, gPitLimit1 = 790.0f;   // speed limit lines (u)
float gPitBox0 = 330.0f;       // first garage box (u) - without race data
// pit lane measured from the race data (data/race/pitlane.txt): lateral offset every 5 m + team boxes
std::vector<float> gPitProfile;
const float PIT_PROFILE_STEP = 5.0f;
struct PitBox { std::string team; glm::vec3 color; float u, lat; };
std::vector<PitBox> gPitBoxes;
int gMyBox = 0;

// ---- race mode (the real 2024 race replayed, you start on the grid) ----
enum GameMode { MODE_QUALI, MODE_RACE };
GameMode gMode = MODE_QUALI, gMenuMode = MODE_QUALI;
enum RacePhase { RACE_LIGHTS, RACE_RUNNING, RACE_FINISHED };
RacePhase gRacePhase = RACE_LIGHTS;
struct RaceLap { float end; int pos; std::string compound; float pitIn, pitOut; };
struct RaceCar
{
	std::string code, name, team, status;
	glm::vec3 color = glm::vec3(0.6f);
	int grid = 20, finish = 0;
	std::vector<float> s;            // rows of 9: t, x, y, z, speed, throttle, brake, gear, drs
	std::vector<RaceLap> laps;
	CarState car;
	bool replaced = false;           // you took this driver's place
	bool gone = false;               // data ended (retired / after the finish)
	bool inPit = false;
	float raceDist = 0.0f;
	std::vector<float> cp;           // time at every 100 m of race distance
};
std::vector<RaceCar> gRaceCars;      // grid order
float gRaceTime = 0.0f;        // s since lights out (negative = start procedure)
float gLightsHold = 0.5f;
int gRaceTotalLaps = 53, gRaceLaps = 5, gRaceSlot = -1;   // slot: -1 = back of the grid, else take that driver's place
float gFlagTime = 1e9f;        // chequered flag (leader completes gRaceLaps)
bool gPlayerFinished = false;
float gPlayerFinishTime = 0.0f;
int gPlayerFinishLaps = 0, gPrevLapCount = 0;
float gPlayerRaceDist = 0.0f;
std::vector<float> gPlayerCp;  // your race distance checkpoints (every 100 m): time
float gTimeScale = 1.0f;       // --racetest runs faster than real time

// ---- your tyres: wear, grip loss, punctures (compounds as in F1: soft / medium / hard) ----
enum Compound { TYRE_SOFT = 0, TYRE_MEDIUM = 1, TYRE_HARD = 2 };
const char* kCompoundName[3] = { "SOFT", "MEDIUM", "HARD" };
const float kCompoundGrip[3] = { 1.05f, 1.00f, 0.95f };   // grip when new
const float kCompoundWear[3] = { 0.45f, 0.28f, 0.20f };   // % tread per km at normal load (medium ~ 25 laps of Monza)
struct TyreSet
{
	int compound = TYRE_MEDIUM;
	float cond[4] = { 1, 1, 1, 1 };     // 1 = new .. 0 = worn out (FR, FL, RR, RL)
	bool flat[4] = { false, false, false, false };
	float km = 0.0f;
};
TyreSet gTyres;
int gStartCompound = TYRE_MEDIUM, gNextCompound = TYRE_HARD;
float gTyreWearMul = 1.0f;     // --tyretest makes them wear faster
float gTyreFront = 1.0f, gTyreRear = 1.0f, gTyreAvg = 1.0f;   // grip factors this step
int gPunctures = 0, gPitStops = 0;
float gSimClock = 0.0f;

// ---- session recording for the report (key I) ----
struct TelSample { int lap; float dist, time, speed, throttle; bool brake; int gear; float cond; };
std::vector<TelSample> gTel;
struct LapRecord { int lap; float time; int compound; float cond; bool pitted; bool flat; };
std::vector<LapRecord> gLapRecords;
bool gLapPitted = false, gLapFlat = false;
int gRecLapCount = 0;
float gRecTimer = 0.0f;
// report: python script in the background, then the images in an overlay
std::atomic<int> gReportState{ 0 };   // 0 idle, 1 running, 2 finished, 3 failed
std::vector<GLuint> gReportTex;
std::vector<glm::ivec2> gReportSize;
std::vector<std::string> gReportTitle;
int gReportView = -1;          // image shown, -1 = viewer closed
std::string gReportDir;
struct ResultRow { std::string code; glm::vec3 color; int laps; float time; bool dnf; bool you; };
std::vector<ResultRow> gResults;
enum PitState { PIT_NONE, PIT_STOPPING, PIT_SERVICE, PIT_RELEASE };
PitState gPitState = PIT_NONE;
float gPitTimer = 0, gPitU = 0, gPitStartU = 0, gPitLat0 = 0, gLastStop = 0;
float gCrewBlend = 0;          // 0 = crew waits at the garage, 1 = crew around the car
bool gPitLimiter = false;
bool gAutoPit = false;         // --pittest: the autopilot drives into the pits
GLuint gPitVAO = 0, gPitVBO = 0, gPitEBO = 0; int gPitIndexCount = 0;
float gMapRot = 0.0f;          // minimap rotation: main straight horizontal at the bottom, like the F1 map

glm::vec3 gLightDir = glm::normalize(glm::vec3(0.55f, 0.62f, 0.45f));   // afternoon sun, ~38 deg high
glm::vec3 gLightColor(1.0f, 0.97f, 0.9f);
glm::vec3 gSkyColor(0.74f, 0.81f, 0.90f);   // horizon colour of sky.frag (fog)
float gFogDensity = 1.0f / 4500.0f;

// ------------------------------------------------------------------------------------
bool init();
bool initGL();
void render();
void close();
bool LoadTrack(const char* path);
bool LoadTexture(const char* filename, GLuint& texID, GLint wrap);
bool LoadHeightCPU(const char* filename);
float TerrainHeight(float x, float z);
GLuint CreatePlane(GLuint& VBO, GLuint& EBO);
void DrawPlane(GLuint id);
void BuildTrackMesh();
void BuildCube();
void BuildScenery();
void BuildHud();
void BakeStaticShadows();
float ShadowAt(float x, float z);
struct SV;
void BuildBarriers(std::vector<SV>& v);
void UpdateNorris(float dt);
bool LoadRace();
void StartRace();
void StartQuali();
void NewTyres(int compound);
void StartReport();
void LoadReportImages();
void UpdateRace(float dt);
void LoadPitLane();
float BoxLat();
bool LoadDrivers();
void SetReference(int i);
std::vector<const CarState*> VisibleCars();
float GhostTimeAtDist(const Driver& D, float d);
void UpdateSuspension(CarState& c, float dt, int hint);
float PitU(float dist);
float PitOffset(float u);
glm::vec3 PitLanePos(float u, float extraLat = 0.0f);
glm::vec3 PitLaneDir(float u);
float MyBoxU();
glm::vec3 TrackPosAtDist(float d);
int TrackIndexAtDist(float d);
void SetupPit();
void BuildPitLane();
void DrawPitCrew();
void StepPlayer(float h);
void ResetPlayer(float dist);
void ReadDriverInput(const Uint8* keys, float dt);
void SimulateLap();
void UpdateCamera(glm::mat4& view, glm::mat4& proj);
struct CarState;
void DrawCar(const CarState& c, float scale);
void DrawBlenderCar(const CarState& c, float scale, bool lowDetail = false);
void BuildCylinder();
void LoadBlenderModels();
void DrawBox(const glm::mat4& model, const glm::vec3& color);
void DrawHud();
void PrintHelp();
void UpdateTitle();

void HandleKeyDown(const SDL_KeyboardEvent& key);
void HandleMouseMotion(const SDL_MouseMotionEvent& motion);
void HandleMouseWheel(const SDL_MouseWheelEvent& wheel);
void HandleMouseButton(const SDL_MouseButtonEvent& button, bool down);

glm::mat4 gView, gProj;

// save the current back buffer as a BMP (key P, or --autoshot)
void SaveScreenshot(const char* path)
{
	std::vector<unsigned char> px(gWidth * gHeight * 3);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadBuffer(GL_BACK);
	glReadPixels(0, 0, gWidth, gHeight, GL_RGB, GL_UNSIGNED_BYTE, px.data());
	std::vector<unsigned char> flipped(px.size());
	for (int y = 0; y < gHeight; y++)
		memcpy(&flipped[y * gWidth * 3], &px[(gHeight - 1 - y) * gWidth * 3], gWidth * 3);
	SDL_Surface* s = SDL_CreateRGBSurfaceFrom(flipped.data(), gWidth, gHeight, 24, gWidth * 3,
		0x0000FF, 0x00FF00, 0xFF0000, 0);
	if (s)
	{
		SDL_SaveBMP(s, path);
		SDL_FreeSurface(s);
		printf("Saved %s\n", path);
	}
}
int gShotCounter = 0;
bool gRequestShot = false;
void ClearDebris()
{
	gDebris.clear();
	gDebrisLapClearCount = gLapCount;
}

// ------------------------------------------------------------------------------------
int main(int argc, char* args[])
{
	if (!LoadTrack("./data/monza_track.txt"))
	{
		printf("Could not load ./data/monza_track.txt - run tools/export_monza.py first (needs FastF1).\n");
		return 1;
	}
	LoadDrivers();
	LoadRace();
	bool autoshot = false, simlap = false, racetest = false, tyretest = false;
	for (int i = 1; i < argc; i++)
	{
		std::string a = args[i];
		if (a == "--autoshot") autoshot = true;
		if (a == "--simlap") simlap = true;
		if (a == "--pittest") gAutoPit = true;
		if (a == "--racetest") racetest = true;
		if (a == "--tyretest") tyretest = true;
	}
	if (!init())
		return 1;
	PrintHelp();
	ResetPlayer(gTrack.length - 250.0f);   // on the main straight, 250 m before the line
	UpdateNorris(0.0f);

	if (simlap)   // drive one lap with the autopilot without rendering (tests the car model)
	{
		SimulateLap();
		close();
		return 0;
	}

	// --autoshot: the autopilot drives, the cameras are switched and screenshots are saved
	gAutopilot = autoshot || gAutoPit || racetest || tyretest;
	if (tyretest)   // qualifying, tyres wear 12x faster: wear, puncture, then the report
	{
		gTimeScale = 3.0f;
		gTyreWearMul = 40.0f;
		gStartCompound = TYRE_SOFT;
		StartQuali();
	}
	if (racetest && !gRaceCars.empty())   // a 1 lap race from the back of the grid, 3x speed
	{
		gTimeScale = 3.0f;
		gRaceLaps = 1;
		gRaceSlot = -1;
		StartRace();
	}
	if (gAutoPit) ResetPlayer(gTrack.length - 1100.0f);   // before the Parabolica, then into the pits
	struct Shot { float at; CamMode cam; bool onNorris; const char* file; };
	Shot shots[] = {
		{ 1.0f,  CAM_CHASE,    false, "shot_menu.bmp" },
		{ 2.5f,  CAM_CHASE,    false, "shot_drive_start.bmp" },
		{ 9.5f,  CAM_CHASE,    false, "shot_drive_line.bmp" },
		{ 14.0f, CAM_ONBOARD,  false, "shot_drive_onboard.bmp" },
		{ 18.0f, CAM_TV,       false, "shot_drive_tv.bmp" },
		{ 22.0f, CAM_TOP,      false, "shot_drive_top.bmp" },
		{ 24.0f, CAM_CHASE,    false, "shot_debris_chase.bmp" },
		{ 25.5f, CAM_CARORBIT, false, "shot_offtrack.bmp" },
		{ 28.0f, CAM_CHASE,    true,  "shot_follow_norris.bmp" },
		{ 30.0f, CAM_OVERVIEW, false, "shot_drive_overview.bmp" },
		{ 34.0f, CAM_CARORBIT, false, "shot_drive_orbit.bmp" },
	};
	const int nShots = (int)(sizeof(shots) / sizeof(shots[0]));
	int nextShot = 0;
	float autoClock = 0;

	SDL_Event e;
	bool quit = false;
	float titleTimer = 0;
	// high resolution frame timer (SDL_GetTicks only has 1 ms steps -> visible judder)
	Uint64 freq = SDL_GetPerformanceFrequency(), last = SDL_GetPerformanceCounter();
	while (!quit)
	{
		Uint64 now = SDL_GetPerformanceCounter();
		deltaTime = (float)((double)(now - last) / (double)freq);
		last = now;
		if (deltaTime > 0.05f) deltaTime = 0.05f;

		while (SDL_PollEvent(&e) != 0)
		{
			switch (e.type)
			{
			case SDL_QUIT:
				quit = true;
				break;
			case SDL_KEYDOWN:
				if (e.key.keysym.sym == SDLK_ESCAPE && !gMenuOpen && gReportView < 0)
					quit = true;
				else
					HandleKeyDown(e.key);
				break;
			case SDL_MOUSEMOTION:
				HandleMouseMotion(e.motion);
				break;
			case SDL_MOUSEWHEEL:
				HandleMouseWheel(e.wheel);
				break;
			case SDL_MOUSEBUTTONDOWN:
				HandleMouseButton(e.button, true);
				break;
			case SDL_MOUSEBUTTONUP:
				HandleMouseButton(e.button, false);
				break;
			case SDL_WINDOWEVENT:
				if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
				{
					gWidth = e.window.data1;
					gHeight = e.window.data2;
					glViewport(0, 0, gWidth, gHeight);
				}
				break;
			}
		}

		const Uint8* keys = SDL_GetKeyboardState(NULL);
		// free camera: arrow keys (W A S D drive the car)
		if (gCamMode == CAM_FREE)
		{
			float boost = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 5.0f : 1.0f;
			camera.MovementSpeed = 60.0f * boost;
			if (keys[SDL_SCANCODE_UP]) camera.ProcessKeyboard(FORWARD, deltaTime);
			if (keys[SDL_SCANCODE_DOWN]) camera.ProcessKeyboard(BACKWARD, deltaTime);
			if (keys[SDL_SCANCODE_LEFT]) camera.ProcessKeyboard(LEFT, deltaTime);
			if (keys[SDL_SCANCODE_RIGHT]) camera.ProcessKeyboard(RIGHT, deltaTime);
			if (keys[SDL_SCANCODE_PAGEUP]) camera.Position.y += camera.MovementSpeed * deltaTime;
			if (keys[SDL_SCANCODE_PAGEDOWN]) camera.Position.y -= camera.MovementSpeed * deltaTime;
			float ground = TerrainHeight(camera.Position.x, camera.Position.z) + 1.0f;
			if (camera.Position.y < ground) camera.Position.y = ground;
		}

		if (!gPaused && !gMenuOpen)
		{
			float simDt = deltaTime * gTimeScale;
			bool onGrid = gMode == MODE_RACE && gRacePhase == RACE_LIGHTS;   // wait for the lights
			if (!onGrid)
			{
				ReadDriverInput(keys, simDt);
				// physics in small fixed-size sub steps (~240 Hz) for stable, smooth handling
				int steps = std::max(1, (int)std::ceil(simDt * 240.0f));
				float h = simDt / steps;
				for (int i = 0; i < steps; i++)
					StepPlayer(h);
			}
			if (gMode == MODE_RACE) UpdateRace(simDt);
			else UpdateNorris(simDt);
			// record your laps for the report (20 samples per second of race time)
			gRecTimer += simDt;
			if (gLapRunning && !onGrid && gRecTimer >= 0.05f)
			{
				gRecTimer = 0.0f;
				float cond = 0.25f * (gTyres.cond[0] + gTyres.cond[1] + gTyres.cond[2] + gTyres.cond[3]);
				gTel.push_back({ gLapCount + 1, gPlayer.dist, gLapClock, gPlayer.speed, gPlayer.throttle, gPlayer.brake > 0.5f, gPlayer.gear, cond });
			}
			if (gLapCount > gRecLapCount)
			{
				gRecLapCount = gLapCount;
				float cond = 0.25f * (gTyres.cond[0] + gTyres.cond[1] + gTyres.cond[2] + gTyres.cond[3]);
				gLapRecords.push_back({ gLapCount, gLastLap, gTyres.compound, cond, gLapPitted, gLapFlat });
				gLapPitted = false;
				gLapFlat = false;
			}
			EmitDebris(deltaTime);
			UpdateDebris(deltaTime);
			if (gLapCount - gDebrisLapClearCount >= 3)   // the marshals sweep the track every 3 laps
			{
				ClearDebris();
				printf("Debris swept after lap %d\n", gLapCount);
			}
		}

		if (autoshot)
		{
			autoClock += deltaTime;
			static bool setup = false;
			if (!setup)   // a few rivals on track, menu open for the first screenshot
			{
				for (auto& d : gDrivers)
					if (d.code == "LEC" || d.code == "PIA" || d.code == "VER" || d.code == "HAM") d.active = true;
				gMenuSel = 3;
				setup = true;
			}
			gMenuOpen = autoClock < 1.05f;
			gAutoLatOffset = (autoClock > 21.0f && autoClock < 27.0f) ? 8.4f : 0.0f;   // right wheels on the verge
			if (nextShot >= nShots)
				quit = true;
			else if (gCamMode != shots[nextShot].cam || gCamOnNorris != shots[nextShot].onNorris)
			{
				gCamMode = shots[nextShot].cam;
				gCamOnNorris = shots[nextShot].onNorris;
				gChaseInit = false;
			}
		}

		if (racetest)
		{
			static int rs = 0;
			static float resultsShown = 0.0f;
			struct RS { float t; CamMode cam; const char* file; };
			static const RS shots[] = { { -2.0f, CAM_CHASE, "race_lights.bmp" }, { 4.0f, CAM_CHASE, "race_start.bmp" },
				{ 10.0f, CAM_TV, "race_tv.bmp" }, { 40.0f, CAM_CHASE, "race_mid.bmp" } };
			if (rs < 4 && gRaceTime >= shots[rs].t) { gCamMode = shots[rs].cam; render(); SaveScreenshot(shots[rs].file); rs++; }
			if (gRacePhase == RACE_FINISHED)
			{
				resultsShown += deltaTime;
				static bool asked = false;
				if (resultsShown > 1.0f && !asked) { render(); SaveScreenshot("race_results.bmp"); StartReport(); asked = true; }
				static int shown = 0;
				if (gReportView >= 0 && shown < (int)gReportTex.size()) { gReportView = shown; render(); SaveScreenshot(("race_report_" + std::to_string(shown + 1) + ".bmp").c_str()); shown++; }
				if ((asked && gReportState == 3) || (shown > 0 && shown == (int)gReportTex.size())) quit = true;
			}
		}
		if (tyretest)
		{
			static int st = 0;
			static float flatT = -1.0f;
			float worst = std::min(std::min(gTyres.cond[0], gTyres.cond[1]), std::min(gTyres.cond[2], gTyres.cond[3]));
			if (st == 0 && worst < 0.5f) { gCamMode = CAM_CHASE; render(); SaveScreenshot("tyre_half.bmp"); st = 1; printf("  tyres at 50%% after %.2f km\n", gTyres.km); }
			if (gPunctures > 0 && flatT < 0.0f) { flatT = gSimClock; gTyreWearMul = 1.0f; gNextCompound = TYRE_HARD; }
			gAutoPit = flatT >= 0.0f && gPitStops == 0;   // after the puncture: box for new tyres
			static float statusT = 0.0f;
			statusT += deltaTime;
			if (statusT > 5.0f) { statusT = 0.0f; printf("  status: laps %d  dist %.0f  %.0f km/h  pit %d  stops %d  flats %d  report %d\n", gLapCount, gPlayer.dist, gPlayer.speed, (int)gPitState, gPitStops, gPunctures, (int)gReportState); }
			if (st == 1 && flatT >= 0.0f && gSimClock - flatT > 3.0f) { gCamMode = CAM_CARORBIT; render(); SaveScreenshot("tyre_flat.bmp"); st = 2; gCamMode = CAM_CHASE; }
			if (st == 2 && gLapCount >= 2) { StartReport(); st = 3; }
			static int shown = 0;
			if (st == 3 && gReportView >= 0 && shown < (int)gReportTex.size()) { gReportView = shown; render(); SaveScreenshot(("tyre_report_" + std::to_string(shown + 1) + ".bmp").c_str()); shown++; }
			if (st == 3 && (gReportState == 3 || (shown > 0 && shown == (int)gReportTex.size()))) quit = true;
		}
		if (gAutoPit)   // --pittest: screenshots of the pit stop, then quit
		{
			static int stage = 0;
			static float after = 0.0f;
			struct PS { int state; float t; CamMode cam; const char* file; };
			static const PS ps[] = {
				{ PIT_STOPPING, 0.0f, CAM_CHASE, "pit_entering.bmp" },
				{ PIT_SERVICE, 0.2f, CAM_CARORBIT, "pit_jacks.bmp" },
				{ PIT_SERVICE, 0.85f, CAM_CARORBIT, "pit_wheels_off.bmp" },
				{ PIT_SERVICE, 1.2f, CAM_CHASE, "pit_wheels_on.bmp" },
				{ PIT_SERVICE, 2.15f, CAM_CHASE, "pit_release.bmp" },
			};
			if (stage < 5)
			{
				gCamMode = ps[stage].cam;
				bool ready = (int)gPitState == ps[stage].state && (gPitState != PIT_SERVICE || gPitTimer >= ps[stage].t);
				if (gPitState == PIT_STOPPING && stage == 0) { static float w = 0; w += deltaTime; ready = w > 1.0f; }
				if (ready) { render(); SaveScreenshot(ps[stage].file); stage++; }
			}
			else if (gPitState == PIT_NONE) { after += deltaTime; gCamMode = CAM_CHASE; if (after > 4.0f) { render(); SaveScreenshot("pit_exit.bmp"); quit = true; } }
		}
		if (gReportState == 2 && gReportTex.empty()) LoadReportImages();
		render();
		if (autoshot && nextShot < nShots && autoClock >= shots[nextShot].at)
		{
			SaveScreenshot(shots[nextShot].file);
			printf("  t=%.1f s  dist %.0f m  %.0f km/h  lap clock %.2f  delta %+.2f  Norris %.0f km/h\n",
				autoClock, gPlayer.dist, gPlayer.speed, gLapClock, gDelta, gNorris.speed);
			nextShot++;
		}
		if (gRequestShot)
		{
			char name[64];
			snprintf(name, sizeof(name), "screenshot_%02d.bmp", gShotCounter++);
			SaveScreenshot(name);
			gRequestShot = false;
		}
		SDL_GL_SwapWindow(gWindow);

		titleTimer += deltaTime;
		if (titleTimer > 0.1f)
		{
			titleTimer = 0;
			UpdateTitle();
		}
	}

	close();
	return 0;
}

// ------------------------------------------------------------------------------------
// Loading
// ------------------------------------------------------------------------------------
bool LoadTrack(const char* path)
{
	std::ifstream f(path);
	if (!f)
		return false;

	std::string line;
	auto nextDataLine = [&](std::string& out) -> bool {
		while (std::getline(f, out))
			if (!out.empty() && out[0] != '#')
				return true;
		return false;
	};

	while (nextDataLine(line))
	{
		std::istringstream ss(line);
		std::string key;
		ss >> key;
		if (key == "EVENT")
			ss >> gTrack.eventName >> gTrack.year >> gTrack.session;
		else if (key == "LAP")
			ss >> gTrack.driver >> gTrack.lapTime >> gTrack.length;
		else if (key == "TERRAIN")
			ss >> gTrack.terMinX >> gTrack.terMinZ >> gTrack.terSize >> gTrack.hMin >> gTrack.hMax;
		else if (key == "POINTS")
		{
			int n = 0;
			ss >> n;
			for (int i = 0; i < n && nextDataLine(line); i++)
			{
				std::istringstream ps(line);
				TrackPoint p;
				ps >> p.pos.x >> p.pos.y >> p.pos.z >> p.dist >> p.time >> p.speed
				   >> p.throttle >> p.brake >> p.gear >> p.curb >> p.curv;
				if (!(ps >> p.drs)) p.drs = 0;   // older exports have no DRS column
				gTrack.pts.push_back(p);
			}
		}
		else if (key == "SECTORS")
			ss >> gTrack.sector[0] >> gTrack.sector[1] >> gTrack.sector[2] >> gTrack.sectorDist[0] >> gTrack.sectorDist[1];
		else if (key == "SPEEDTRAP")
			ss >> gTrack.trapSpeed >> gTrack.trapDist;
		else if (key == "DRS")
		{
			int n = 0;
			ss >> n;
			for (int i = 0; i < n && nextDataLine(line); i++)
			{
				std::istringstream zs(line);
				glm::vec2 z;
				zs >> z.x >> z.y;
				gTrack.drsZones.push_back(z);
			}
		}
		else if (key == "CORNERS")
		{
			int n = 0;
			ss >> n;
			for (int i = 0; i < n && nextDataLine(line); i++)
			{
				std::istringstream cs(line);
				Corner c;
				float x, z;
				cs >> c.number >> c.letter >> c.index >> x >> z;
				if (c.letter == "-") c.letter = "";
				gTrack.corners.push_back(c);
			}
		}
	}

	if (gTrack.pts.size() < 10)
		return false;

	gTrack.minSpeed = 1e9f; gTrack.maxSpeed = 0;
	for (auto& p : gTrack.pts)
	{
		gTrack.minSpeed = std::min(gTrack.minSpeed, p.speed);
		gTrack.maxSpeed = std::max(gTrack.maxSpeed, p.speed);
	}
	printf("Loaded %s %d %s: %zu points, %zu corners, fastest lap %s %.3f s, %.0f m\n",
		gTrack.eventName.c_str(), gTrack.year, gTrack.session.c_str(), gTrack.pts.size(),
		gTrack.corners.size(), gTrack.driver.c_str(), gTrack.lapTime, gTrack.length);
	return true;
}

static glm::vec3 SecondColour(const glm::vec3& c)
{
	float lum = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b;
	return lum > 0.45f ? glm::vec3(0.08f) : glm::vec3(0.93f);
}

// data/drivers/index.txt + one file per driver (written by tools/export_monza.py)
bool LoadDrivers()
{
	std::ifstream idx("./data/drivers/index.txt");
	std::string code;
	float lt;
	while (idx >> code >> lt)
	{
		std::ifstream f("./data/drivers/" + code + ".txt");
		if (!f) continue;
		Driver D;
		std::string line;
		while (std::getline(f, line))
		{
			if (line.empty() || line[0] == '#') continue;
			std::istringstream ss(line);
			std::string key;
			ss >> key;
			if (key == "DRIVER")
			{
				std::string hex;
				ss >> D.code >> D.name >> D.team >> hex >> D.lapTime >> D.length;
				for (auto& ch : D.name) if (ch == '_') ch = ' ';
				for (auto& ch : D.team) if (ch == '_') ch = ' ';
				unsigned long rgb = std::strtoul(hex.c_str(), nullptr, 16);
				D.color = glm::vec3(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f);
			}
			else if (key == "SECTORS")
				ss >> D.sector[0] >> D.sector[1] >> D.sector[2];
			else if (key == "SPEEDTRAP")
				ss >> D.trap;
			else if (key == "POINTS")
			{
				int n = 0;
				ss >> n;
				while ((int)D.pts.size() < n && std::getline(f, line))
				{
					if (line.empty() || line[0] == '#') continue;
					std::istringstream ps(line);
					TrackPoint q = {};
					ps >> q.pos.x >> q.pos.y >> q.pos.z >> q.dist >> q.time >> q.speed >> q.throttle >> q.brake >> q.gear >> q.drs;
					D.pts.push_back(q);
				}
			}
		}
		if (D.pts.size() > 10)
			gDrivers.push_back(D);
	}
	if (gDrivers.empty())   // no driver files: Norris from the track file
	{
		Driver D;
		D.code = gTrack.driver; D.name = gTrack.driver; D.team = "-";
		D.color = glm::vec3(1.0f, 0.5f, 0.0f);
		D.lapTime = gTrack.lapTime; D.length = gTrack.length;
		for (int k = 0; k < 3; k++) D.sector[k] = gTrack.sector[k];
		D.trap = gTrack.trapSpeed;
		D.pts = gTrack.pts;
		gDrivers.push_back(D);
	}
	int ref = 0;
	for (size_t i = 0; i < gDrivers.size(); i++)
		if (gDrivers[i].code == gTrack.driver) ref = (int)i;
	SetReference(ref);
	printf("Drivers: %zu laps loaded, racing against %s\n", gDrivers.size(), gDrivers[gRef].code.c_str());
	return true;
}

// the driver you race against: delta, sector colours and the speed trap compare with this lap
void SetReference(int i)
{
	gRef = i;
	Driver& D = gDrivers[i];
	gTrack.driver = D.code;
	gTrack.lapTime = D.lapTime;
	for (int k = 0; k < 3; k++) gTrack.sector[k] = D.sector[k];
	gTrack.trapSpeed = D.trap;
}

bool LoadTexture(const char* filename, GLuint& texID, GLint wrap)
{
	glGenTextures(1, &texID);
	glBindTexture(GL_TEXTURE_2D, texID);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	GLint width, height, channels;
	stbi_set_flip_vertically_on_load(true);
	unsigned char* img_data = stbi_load(filename, &width, &height, &channels, 0);
	if (!img_data)
	{
		printf("Failed to load texture %s\n", filename);
		return false;
	}
	GLenum format = GL_RGB;
	if (channels == 4) format = GL_RGBA;
	else if (channels == 1) format = GL_RED;   // single channel heightmap
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, format, GL_UNSIGNED_BYTE, img_data);
	glGenerateMipmap(GL_TEXTURE_2D);
	stbi_image_free(img_data);
	return true;
}

bool LoadHeightCPU(const char* filename)
{
	int ch;
	stbi_set_flip_vertically_on_load(true);
	unsigned char* d = stbi_load(filename, &gHW, &gHH, &ch, 1);
	if (!d)
		return false;
	gHeightCPU.assign(d, d + gHW * gHH);
	stbi_image_free(d);
	return true;
}

// bilinear sample of the heightmap at world (x, z), same mapping as terrain.vert
float TerrainHeight(float x, float z)
{
	if (gHeightCPU.empty())
		return 0.0f;
	float u = (x - gTrack.terMinX) / gTrack.terSize;
	float v = (z - gTrack.terMinZ) / gTrack.terSize;
	float fx = glm::clamp(u * gHW - 0.5f, 0.0f, (float)gHW - 1.001f);
	float fy = glm::clamp(v * gHH - 0.5f, 0.0f, (float)gHH - 1.001f);
	int x0 = (int)fx, y0 = (int)fy;
	float tx = fx - x0, ty = fy - y0;
	auto at = [&](int xx, int yy) { return gHeightCPU[yy * gHW + xx] / 255.0f; };
	float h = glm::mix(glm::mix(at(x0, y0), at(x0 + 1, y0), tx),
	                   glm::mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), tx), ty);
	return gTrack.hMin + h * (gTrack.hMax - gTrack.hMin);
}

// ------------------------------------------------------------------------------------
// Init
// ------------------------------------------------------------------------------------
bool init()
{
	if (SDL_Init(SDL_INIT_VIDEO) < 0)
	{
		printf("SDL could not initialize! SDL Error: %s\n", SDL_GetError());
		return false;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
	SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 4);

	gWindow = SDL_CreateWindow("CG7 - Monza (FastF1)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		gWidth, gHeight, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
	if (gWindow == NULL)
	{
		// retry without multisampling
		SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
		SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
		gWindow = SDL_CreateWindow("CG7 - Monza (FastF1)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
			gWidth, gHeight, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
	}
	if (gWindow == NULL)
	{
		printf("Window could not be created! SDL Error: %s\n", SDL_GetError());
		return false;
	}
	gContext = SDL_GL_CreateContext(gWindow);
	if (gContext == NULL)
	{
		printf("OpenGL context could not be created! SDL Error: %s\n", SDL_GetError());
		return false;
	}
	if (SDL_GL_SetSwapInterval(1) < 0)
		printf("Warning: Unable to set VSync! SDL Error: %s\n", SDL_GetError());

	if (!initGL())
	{
		printf("Unable to initialize OpenGL!\n");
		return false;
	}
	return true;
}

bool initGL()
{
	glewExperimental = GL_TRUE;
	glewInit();
	glGetError(); // glew may leave GL_INVALID_ENUM in core profile

	glClearColor(gSkyColor.r, gSkyColor.g, gSkyColor.b, 1.0f);
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_MULTISAMPLE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	gTerrainShader.Load("./shaders/terrain.vert", "./shaders/terrain.frag");
	gTrackShader.Load("./shaders/track.vert", "./shaders/track.frag");
	gObjectShader.Load("./shaders/object.vert", "./shaders/object.frag");
	gHudShader.Load("./shaders/hud.vert", "./shaders/hud.frag");
	gSkyShader.Load("./shaders/sky.vert", "./shaders/sky.frag");
	gDebrisShader.Load("./shaders/debris.vert", "./shaders/debris.frag");
	glGenVertexArrays(1, &gSkyVAO);

	if (!LoadTexture("./images/monza_height.png", heightTexID, GL_CLAMP_TO_EDGE))
		printf("Unable to load heightmap image!\n");
	if (!LoadTexture("./images/monza_color.png", diffuseTexID, GL_CLAMP_TO_EDGE))
		printf("Unable to load diffuse color image!\n");
	if (!LoadHeightCPU("./images/monza_height.png"))
		printf("Unable to load heightmap on the CPU!\n");

	gTerrainShader.use();
	gTerrainShader.setInt("heightmap", 0);
	gTerrainShader.setInt("diffuseMap", 1);
	gTerrainShader.setFloat("terrainMinX", gTrack.terMinX);
	gTerrainShader.setFloat("terrainMinZ", gTrack.terMinZ);
	gTerrainShader.setFloat("terrainSize", gTrack.terSize);
	gTerrainShader.setFloat("heightMin", gTrack.hMin);
	gTerrainShader.setFloat("heightMax", gTrack.hMax);

	gTerrainVAO = CreatePlane(gTerrainVBO, gTerrainEBO);
	SetupPit();
	BuildTrackMesh();
	BuildPitLane();
	BuildCube();
	BuildCylinder();
	LoadBlenderModels();
	BuildScenery();
	BakeStaticShadows();
	BuildHud();

	return glGetError() == GL_NO_ERROR;
}

void close()
{
	glDeleteProgram(gTerrainShader.ID);
	glDeleteProgram(gTrackShader.ID);
	glDeleteProgram(gObjectShader.ID);
	glDeleteProgram(gHudShader.ID);
	GLuint vaos[] = { gTerrainVAO, gTrackVAO, gCubeVAO, gSceneryVAO, gQuadVAO, gMapVAO };
	GLuint bufs[] = { gTerrainVBO, gTerrainEBO, gTrackVBO, gTrackEBO, gCubeVBO, gSceneryVBO, gQuadVBO, gMapVBO };
	glDeleteVertexArrays(6, vaos);
	glDeleteBuffers(8, bufs);
	glDeleteTextures(1, &heightTexID);
	glDeleteTextures(1, &diffuseTexID);
	glDeleteVertexArrays(1, &gCylVAO);
	glDeleteBuffers(1, &gCylVBO);
	gCarModel.Release();
	gTyreModel.Release();
	gWheelModel.Release();

	SDL_GL_DeleteContext(gContext);
	SDL_DestroyWindow(gWindow);
	gWindow = NULL;
	SDL_Quit();
}

// ------------------------------------------------------------------------------------
// Terrain: the CG7 plane, xRes x zRes vertices in [0;1], drawn as triangle strips
// ------------------------------------------------------------------------------------
GLuint CreatePlane(GLuint& VBO, GLuint& EBO)
{
	std::vector<float> vertices(xRes * zRes * 3);
	for (int z = 0; z < zRes; z++)
		for (int x = 0; x < xRes; x++)
		{
			int i = (z * xRes + x) * 3;
			vertices[i] = x / (float)(xRes - 1);
			vertices[i + 1] = 0.0f;
			vertices[i + 2] = z / (float)(zRes - 1);
		}

	std::vector<unsigned int> indices(xRes * 2 * (zRes - 1));
	for (int z = 0; z < zRes - 1; z++)
		for (int x = 0; x < xRes; x++)
		{
			int i = z * xRes * 2 + x * 2;
			indices[i] = z * xRes + x;
			indices[i + 1] = (z + 1) * xRes + x;
		}

	GLuint VAO;
	glGenVertexArrays(1, &VAO);
	glGenBuffers(1, &VBO);
	glGenBuffers(1, &EBO);
	glBindVertexArray(VAO);
	glBindBuffer(GL_ARRAY_BUFFER, VBO);
	glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, EBO);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int), indices.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glBindVertexArray(0);
	return VAO;
}

void DrawPlane(GLuint vaoID)
{
	glBindVertexArray(vaoID);
	for (int z = 0; z < zRes - 1; z++)
		glDrawElements(GL_TRIANGLE_STRIP, xRes * 2, GL_UNSIGNED_INT, (void*)(z * xRes * 2 * sizeof(unsigned int)));
	glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------
// Track ribbon: per centerline point a cross section of 6 vertices
//   apron | kerb | asphalt ... asphalt | kerb | apron
// ------------------------------------------------------------------------------------
glm::vec3 TrackTangent(int i)
{
	int n = (int)gTrack.pts.size();
	glm::vec3 a = gTrack.pts[(i - 1 + n) % n].pos;
	glm::vec3 b = gTrack.pts[(i + 1) % n].pos;
	return glm::normalize(b - a);
}

glm::vec3 TrackRight(const glm::vec3& tangent)
{
	glm::vec3 t(tangent.x, 0.0f, tangent.z);
	return glm::normalize(glm::cross(glm::normalize(t), glm::vec3(0, 1, 0)));
}

void BuildTrackMesh()
{
	struct TV { glm::vec3 p, n; glm::vec2 uv; glm::vec3 aux; };
	const int COLS = 6;
	float offs[COLS] = { -(HALF_W + KERB_W + APRON_W), -(HALF_W + KERB_W), -HALF_W, HALF_W, HALF_W + KERB_W, HALF_W + KERB_W + APRON_W };

	int n = (int)gTrack.pts.size();
	std::vector<TV> verts;
	verts.reserve((n + 1) * COLS);
	for (int k = 0; k <= n; k++)   // ring n duplicates ring 0 with distance = lap length
	{
		const TrackPoint& p = gTrack.pts[k % n];
		glm::vec3 t = TrackTangent(k % n);
		glm::vec3 r = TrackRight(t);
		glm::vec3 up = glm::normalize(glm::cross(r, t));
		float v = (k == n) ? gTrack.length : p.dist;
		float speedN = (p.speed - gTrack.minSpeed) / (gTrack.maxSpeed - gTrack.minSpeed);
		float pedal = (p.brake > 0.5f) ? -1.0f : p.throttle / 100.0f;
		float kerbLift = p.curb ? 0.10f : 0.05f;
		float lift[COLS] = { -0.9f, kerbLift, 0.05f, 0.05f, kerbLift, -0.9f };
		for (int c = 0; c < COLS; c++)
		{
			TV tv;
			tv.p = p.pos + r * offs[c] + glm::vec3(0, lift[c], 0);
			tv.n = up;
			tv.uv = glm::vec2(offs[c], v);
			tv.aux = glm::vec3((float)p.curb, speedN, pedal);
			verts.push_back(tv);
		}
	}

	std::vector<unsigned int> idx;
	for (int k = 0; k < n; k++)
		for (int c = 0; c < COLS - 1; c++)
		{
			unsigned int a = k * COLS + c, b = a + 1, c2 = (k + 1) * COLS + c, d = c2 + 1;
			idx.insert(idx.end(), { a, c2, b, b, c2, d });
		}
	gTrackIndexCount = (int)idx.size();

	glGenVertexArrays(1, &gTrackVAO);
	glGenBuffers(1, &gTrackVBO);
	glGenBuffers(1, &gTrackEBO);
	glBindVertexArray(gTrackVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gTrackVBO);
	glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(TV), verts.data(), GL_STATIC_DRAW);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gTrackEBO);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, p));
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, n));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, uv));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, aux));
	glEnableVertexAttribArray(3);
	glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------
// Unit cube (position + normal), color comes from the constant generic attribute 2
// ------------------------------------------------------------------------------------
static const float kCube[] = {
	// back
	-0.5f,-0.5f,-0.5f, 0,0,-1,  0.5f, 0.5f,-0.5f, 0,0,-1,  0.5f,-0.5f,-0.5f, 0,0,-1,
	 0.5f, 0.5f,-0.5f, 0,0,-1, -0.5f,-0.5f,-0.5f, 0,0,-1, -0.5f, 0.5f,-0.5f, 0,0,-1,
	// front
	-0.5f,-0.5f, 0.5f, 0,0,1,   0.5f,-0.5f, 0.5f, 0,0,1,   0.5f, 0.5f, 0.5f, 0,0,1,
	 0.5f, 0.5f, 0.5f, 0,0,1,  -0.5f, 0.5f, 0.5f, 0,0,1,  -0.5f,-0.5f, 0.5f, 0,0,1,
	// left
	-0.5f, 0.5f, 0.5f, -1,0,0, -0.5f, 0.5f,-0.5f, -1,0,0, -0.5f,-0.5f,-0.5f, -1,0,0,
	-0.5f,-0.5f,-0.5f, -1,0,0, -0.5f,-0.5f, 0.5f, -1,0,0, -0.5f, 0.5f, 0.5f, -1,0,0,
	// right
	 0.5f, 0.5f, 0.5f, 1,0,0,   0.5f,-0.5f,-0.5f, 1,0,0,   0.5f, 0.5f,-0.5f, 1,0,0,
	 0.5f,-0.5f,-0.5f, 1,0,0,   0.5f, 0.5f, 0.5f, 1,0,0,   0.5f,-0.5f, 0.5f, 1,0,0,
	// bottom
	-0.5f,-0.5f,-0.5f, 0,-1,0,  0.5f,-0.5f,-0.5f, 0,-1,0,  0.5f,-0.5f, 0.5f, 0,-1,0,
	 0.5f,-0.5f, 0.5f, 0,-1,0, -0.5f,-0.5f, 0.5f, 0,-1,0, -0.5f,-0.5f,-0.5f, 0,-1,0,
	// top
	-0.5f, 0.5f,-0.5f, 0,1,0,   0.5f, 0.5f, 0.5f, 0,1,0,   0.5f, 0.5f,-0.5f, 0,1,0,
	 0.5f, 0.5f, 0.5f, 0,1,0,  -0.5f, 0.5f,-0.5f, 0,1,0,  -0.5f, 0.5f, 0.5f, 0,1,0,
};

void BuildCube()
{
	glGenVertexArrays(1, &gCubeVAO);
	glGenBuffers(1, &gCubeVBO);
	glBindVertexArray(gCubeVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gCubeVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(kCube), kCube, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)(3 * sizeof(float)));
	glEnableVertexAttribArray(1);
	glDisableVertexAttribArray(2); // color = constant attribute set with glVertexAttrib3f
	glBindVertexArray(0);
}

void DrawBox(const glm::mat4& model, const glm::vec3& color)
{
	gObjectShader.setMat4("model", model);
	glVertexAttrib3f(2, color.r, color.g, color.b);
	glDrawArrays(GL_TRIANGLES, 0, 36);
}

// ------------------------------------------------------------------------------------
// Static scenery baked into one mesh: trees (Monza park), grandstands, pit building,
// start gantry and corner marker boards. One draw call.
// ------------------------------------------------------------------------------------
struct SV { glm::vec3 p, n, c; };

void AddBox(std::vector<SV>& out, const glm::vec3& center, const glm::vec3& right, const glm::vec3& up,
	const glm::vec3& fwd, const glm::vec3& size, const glm::vec3& color)
{
	if (gRecordOccluders)   // every scenery box is also an occluder for the shadow rays
	{
		OBB b;
		b.c = center;
		b.axis[0] = glm::normalize(right); b.axis[1] = glm::normalize(up); b.axis[2] = glm::normalize(fwd);
		b.half = size * 0.5f;
		gOccluders.push_back(b);
	}
	glm::mat3 basis(right, up, fwd);
	for (int i = 0; i < 36; i++)
	{
		glm::vec3 lp(kCube[i * 6], kCube[i * 6 + 1], kCube[i * 6 + 2]);
		glm::vec3 ln(kCube[i * 6 + 3], kCube[i * 6 + 4], kCube[i * 6 + 5]);
		SV v;
		v.p = center + basis * (lp * size);
		v.n = glm::normalize(basis * ln);
		v.c = color;
		out.push_back(v);
	}
}

float DistanceToTrack(const glm::vec3& p, int* nearest = nullptr)
{
	float best = 1e30f; int bi = 0;
	for (int i = 0; i < (int)gTrack.pts.size(); i++)
	{
		glm::vec2 d(gTrack.pts[i].pos.x - p.x, gTrack.pts[i].pos.z - p.z);
		float dd = glm::dot(d, d);
		if (dd < best) { best = dd; bi = i; }
	}
	if (nearest) *nearest = bi;
	return std::sqrt(best);
}

static float WrapDist0(float d)
{
	d = std::fmod(d, gTrack.length);
	return d < 0 ? d + gTrack.length : d;
}

void BuildScenery()
{
	gOccluders.clear();
	gRecordOccluders = true;
	std::vector<SV> v;
	const glm::vec3 UP(0, 1, 0), X(1, 0, 0), Z(0, 0, 1);
	std::mt19937 rng(42);
	std::uniform_real_distribution<float> U(0.0f, 1.0f);
	int n = (int)gTrack.pts.size();
	BuildBarriers(v);

	// --- start / finish: yellow bridge over the track with the start lights (as at Monza) ---
	{
		const TrackPoint& p = gTrack.pts[0];
		glm::vec3 t = TrackTangent(0), r = TrackRight(t);
		glm::vec3 tf = glm::normalize(glm::vec3(t.x, 0, t.z));
		glm::vec3 yellow(0.98f, 0.80f, 0.06f), dark(0.08f);
		float span = HALF_W + KERB_W + 3.0f;
		for (int sd = -1; sd <= 1; sd += 2)
			AddBox(v, p.pos + r * (sd * span) + UP * 5.5f, r, UP, tf, glm::vec3(1.6f, 11.0f, 2.8f), yellow);
		AddBox(v, p.pos + UP * 9.8f, r, UP, tf, glm::vec3(2 * span + 1.6f, 2.6f, 3.2f), yellow);
		AddBox(v, p.pos + UP * 11.5f, r, UP, tf, glm::vec3(2 * span + 1.6f, 0.8f, 3.6f), glm::vec3(0.92f));
		AddBox(v, p.pos + UP * 7.9f - tf * 1.7f, r, UP, tf, glm::vec3(5.2f, 1.1f, 0.3f), dark);
		for (int l = -2; l <= 2; l++)
			AddBox(v, p.pos + r * (l * 0.95f) + UP * 7.9f - tf * 1.9f, r, UP, tf, glm::vec3(0.55f, 0.55f, 0.1f), glm::vec3(0.9f, 0.05f, 0.05f));
	}

	// --- pit lane: pit wall, garages (yours with a blue frame), building with terrace ---
	std::vector<glm::vec4> keepOut;   // x, z, radius: no trees here
	for (float u = 0.0f; u <= gPitLength; u += 12.0f)
	{
		float off = PitOffset(u);
		glm::vec3 dir = PitLaneDir(u);
		glm::vec3 g = gInfieldSide * TrackRight(dir);   // towards the garages
		glm::vec3 lane = PitLanePos(u);
		keepOut.push_back(glm::vec4(lane.x, lane.z, 0, 30.0f));
		if (off > 15.0f)   // pit wall between the track and the pit lane
		{
			glm::vec3 w = PitLanePos(u, -PIT_HALF - 1.5f);
			AddBox(v, w + UP * 0.55f, g, UP, dir, glm::vec3(0.5f, 1.1f, 12.2f), glm::vec3(0.88f));
			AddBox(v, w + UP * 1.6f, g, UP, dir, glm::vec3(0.05f, 1.0f, 12.2f), glm::vec3(0.5f));   // fence on top
		}
	}
	// pit building along the boxes, a garage per team in its colour (yours in your livery)
	float garageFirst = gPitBoxes.front().u - 50.0f, garageLast = gPitBoxes.back().u + 50.0f;
	for (float u = garageFirst; u < garageLast; u += PIT_BOX_LEN)
	{
		float uc = u + 0.5f * PIT_BOX_LEN;
		glm::vec3 dir = PitLaneDir(uc);
		glm::vec3 g = gInfieldSide * TrackRight(dir);
		glm::vec3 front = PitLanePos(uc, PIT_HALF + 1.0f);
		glm::vec3 c = front + g * 8.0f;
		AddBox(v, c + UP * 4.5f, g, UP, dir, glm::vec3(16.0f, 9.0f, PIT_BOX_LEN + 0.05f), glm::vec3(0.86f, 0.86f, 0.88f));
		AddBox(v, c + UP * 9.3f - g * 0.5f, g, UP, dir, glm::vec3(17.0f, 0.5f, PIT_BOX_LEN + 0.05f), glm::vec3(0.95f));   // terrace roof
		AddBox(v, front + g * 0.05f + UP * 6.6f, g, UP, dir, glm::vec3(0.2f, 1.6f, PIT_BOX_LEN - 0.4f), glm::vec3(0.08f, 0.14f, 0.25f));   // glass
		keepOut.push_back(glm::vec4(c.x, c.z, 0, 24.0f));
	}
	for (size_t k = 0; k < gPitBoxes.size(); k++)
	{
		const PitBox& b = gPitBoxes[k];
		bool mine = (int)k == gMyBox;
		glm::vec3 dir = PitLaneDir(b.u);
		glm::vec3 g = gInfieldSide * TrackRight(dir);
		glm::vec3 front = PitLanePos(b.u, PIT_HALF + 1.0f);
		glm::vec3 frame = mine ? gPlayerLivery : b.color;
		AddBox(v, front + UP * 2.6f - g * 0.05f, g, UP, dir, glm::vec3(0.3f, 5.2f, 11.0f), frame);
		AddBox(v, front + g * 0.1f + UP * 2.4f, g, UP, dir, glm::vec3(0.25f, 4.6f, 10.2f), mine ? glm::vec3(0.55f) : glm::vec3(0.15f));   // open garage
		AddBox(v, front + UP * 5.6f - g * 0.08f, g, UP, dir, glm::vec3(0.1f, 0.6f, 10.0f), frame * 0.8f + glm::vec3(0.1f));   // team board
	}

	// --- grandstands with crowds: main straight (outside), Rettifilo (T1/T2), Parabolica (T11) ---
	auto barrierAt = [&](int i, float sideSign) {
		int idx = sideSign > 0 ? 0 : 1;
		float b = gBarrierOff[idx].empty() ? 0.0f : gBarrierOff[idx][i];
		return b > 0.0f ? b : HALF_W + KERB_W + 9.0f;
	};
	auto grandstand = [&](float d0, float d1, float sideSign, int tiers, bool roof) {
		float span = WrapDist0(d1 - d0);
		for (float a = 0.0f; a < span; a += 12.0f)
		{
			float d = WrapDist0(d0 + a);
			int i = TrackIndexAtDist(d);
			glm::vec3 t = TrackTangent(i), r = TrackRight(t);
			glm::vec3 tf = glm::normalize(glm::vec3(t.x, 0, t.z));
			glm::vec3 out = r * sideSign;
			glm::vec3 base = TrackPosAtDist(d) + out * (barrierAt(i, sideSign) + 5.0f);
			base.y = TerrainHeight(base.x, base.z);
			for (int k = 0; k < tiers; k++)
			{
				float h = 0.8f + k * 0.75f;
				AddBox(v, base + out * (k * 1.4f + 0.7f) + UP * (h * 0.5f), out, UP, tf, glm::vec3(1.4f, h, 12.3f), glm::vec3(1, 0, 1));
			}
			float H = 0.8f + tiers * 0.75f + 2.5f;
			AddBox(v, base + out * (tiers * 1.4f + 0.3f) + UP * (H * 0.5f), out, UP, tf, glm::vec3(0.6f, H, 12.3f), glm::vec3(0.75f));
			AddBox(v, base - out * 0.3f + UP * 0.6f, out, UP, tf, glm::vec3(0.3f, 1.2f, 12.3f), glm::vec3(0.75f, 0.08f, 0.06f));   // front wall
			if (roof)
			{
				AddBox(v, base + out * (tiers * 0.7f) + UP * (H + 1.0f), out, UP, tf, glm::vec3(tiers * 1.4f + 3.0f, 0.35f, 12.3f), glm::vec3(0.9f));
				AddBox(v, base + out * (tiers * 1.4f) + UP * (H * 0.5f + 0.5f), out, UP, tf, glm::vec3(0.4f, H + 1.0f, 0.4f), glm::vec3(0.6f));
			}
			keepOut.push_back(glm::vec4(base.x + out.x * tiers * 0.7f, base.z + out.z * tiers * 0.7f, 0, 6.0f + tiers * 1.4f));
		}
	};
	grandstand(gTrack.length - 420.0f, 260.0f, -gInfieldSide, 14, true);         // main straight
	for (auto& c : gTrack.corners)
	{
		int i = c.index;
		glm::vec3 r = TrackRight(TrackTangent(i));
		float turn = glm::dot(TrackTangent((i + 5) % n) - TrackTangent((i - 5 + n) % n), r);
		float outside = (turn > 0) ? -1.0f : 1.0f;
		float d = gTrack.pts[i].dist;
		if (c.number == 1) grandstand(d - 160.0f, d + 40.0f, outside, 10, false);   // Rettifilo
		if (c.number == 11) grandstand(d - 60.0f, d + 200.0f, outside, 12, true);   // Parabolica exit
	}

	// --- trees of the Monza park ---
	int trees = 0;
	for (int attempt = 0; attempt < 20000 && trees < 1400; attempt++)
	{
		glm::vec3 p(gTrack.terMinX + U(rng) * gTrack.terSize, 0, gTrack.terMinZ + U(rng) * gTrack.terSize);
		int ni;
		float d = DistanceToTrack(p, &ni);
		if (d < 45.0f || d > 600.0f) continue;
		if (gTrack.pts[ni].curb && d < 80.0f) continue;     // keep gravel traps clear
		bool blocked = false;
		for (auto& k : keepOut)
			if (glm::length(glm::vec2(p.x - k.x, p.z - k.y)) < k.w) { blocked = true; break; }
		if (blocked) continue;
		p.y = TerrainHeight(p.x, p.z);
		float s = 0.8f + 0.7f * U(rng);
		float shade = 0.8f + 0.4f * U(rng);
		glm::vec3 leaf = glm::vec3(0.13f, 0.32f, 0.10f) * shade;
		AddBox(v, p + glm::vec3(0, 2.5f * s, 0), X, UP, Z, glm::vec3(0.6f, 5.0f, 0.6f) * s, glm::vec3(0.30f, 0.20f, 0.12f));
		AddBox(v, p + glm::vec3(0, 7.0f * s, 0), X, UP, Z, glm::vec3(6.0f, 5.0f, 6.0f) * s, leaf);
		AddBox(v, p + glm::vec3(0, 10.5f * s, 0), X, UP, Z, glm::vec3(3.8f, 3.0f, 3.8f) * s, leaf * 1.1f);
		trees++;
	}

	// --- corner boards (outside of each corner) and braking marker boards ---
	for (auto& c : gTrack.corners)
	{
		int i = c.index;
		glm::vec3 t = TrackTangent(i), r = TrackRight(t);
		glm::vec3 tPrev = TrackTangent((i - 5 + n) % n), tNext = TrackTangent((i + 5) % n);
		float turn = glm::dot(tNext - tPrev, r);       // > 0 turning right
		glm::vec3 outside = (turn > 0) ? -r : r;
		glm::vec3 tf = glm::normalize(glm::vec3(t.x, 0, t.z));
		glm::vec3 base = gTrack.pts[i].pos + outside * (HALF_W + 16.0f);
		base.y = TerrainHeight(base.x, base.z);
		AddBox(v, base + glm::vec3(0, 2.0f, 0), outside, UP, tf, glm::vec3(0.3f, 4.0f, 0.3f), glm::vec3(0.3f));
		AddBox(v, base + glm::vec3(0, 4.8f, 0), outside, UP, tf, glm::vec3(0.3f, 2.2f, 4.0f), glm::vec3(0.95f, 0.8f, 0.05f));
		// number of black stripes = corner number (readable without text)
		for (int s = 0; s < c.number; s++)
		{
			float off = -1.6f + 3.2f * (s + 0.5f) / c.number;
			AddBox(v, base + glm::vec3(0, 4.8f, 0) + tf * off + outside * -0.17f, outside, UP, tf,
				glm::vec3(0.05f, 1.6f, std::min(0.25f, 2.6f / c.number)), glm::vec3(0.05f));
		}
	}
	// braking boards 150/100/50 m before every point where the driver starts braking
	for (int i = 0; i < n; i++)
	{
		const TrackPoint& p = gTrack.pts[i];
		const TrackPoint& prev = gTrack.pts[(i - 1 + n) % n];
		if (!(p.brake > 0.5f && prev.brake <= 0.5f)) continue;
		for (int b = 1; b <= 3; b++)
		{
			int j = (i - (int)(b * 50.0f / 4.0f) + n) % n;   // 4 m per sample
			glm::vec3 t = TrackTangent(j), r = TrackRight(t);
			glm::vec3 tf = glm::normalize(glm::vec3(t.x, 0, t.z));
			for (int side = -1; side <= 1; side += 2)
			{
				glm::vec3 base = gTrack.pts[j].pos + r * (side * (HALF_W + KERB_W + 3.0f));
				AddBox(v, base + glm::vec3(0, 1.0f, 0), r, UP, tf, glm::vec3(1.4f, 1.4f, 0.15f), glm::vec3(0.95f));
				for (int s = 0; s < b; s++)
					AddBox(v, base + glm::vec3(-0.0f, 0.55f + 0.35f * s + 0.2f, 0) - tf * 0.09f, r, UP, tf,
						glm::vec3(1.2f, 0.18f, 0.05f), glm::vec3(0.05f));
			}
		}
	}

	// DRS activation boards (green) on both sides at the start of every DRS zone
	for (auto& z : gTrack.drsZones)
	{
		int j = ((int)(z.x / 4.0f)) % n;
		glm::vec3 t = TrackTangent(j), r = TrackRight(t);
		glm::vec3 tf = glm::normalize(glm::vec3(t.x, 0, t.z));
		for (int side = -1; side <= 1; side += 2)
		{
			glm::vec3 base = gTrack.pts[j].pos + r * (side * (HALF_W + KERB_W + 4.0f));
			AddBox(v, base + glm::vec3(0, 1.5f, 0), r, UP, tf, glm::vec3(0.2f, 3.0f, 0.2f), glm::vec3(0.3f));
			AddBox(v, base + glm::vec3(0, 3.6f, 0), r, UP, tf, glm::vec3(2.6f, 1.4f, 0.15f), glm::vec3(0.05f, 0.75f, 0.25f));
			AddBox(v, base + glm::vec3(0, 3.6f, 0) - tf * 0.09f, r, UP, tf, glm::vec3(2.0f, 0.25f, 0.05f), glm::vec3(0.95f));
		}
	}

	gRecordOccluders = false;

	gSceneryVertexCount = (int)v.size();
	glGenVertexArrays(1, &gSceneryVAO);
	glGenBuffers(1, &gSceneryVBO);
	glBindVertexArray(gSceneryVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gSceneryVBO);
	glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(SV), v.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)offsetof(SV, p));
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)offsetof(SV, n));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(SV), (void*)offsetof(SV, c));
	glEnableVertexAttribArray(2);
	glBindVertexArray(0);
	printf("Scenery: %d trees, %d vertices\n", trees, gSceneryVertexCount);
}

// ------------------------------------------------------------------------------------
// Barriers: double armco rails on posts + 3.5 m catch fence. Close to the track on the straights,
// further out behind the gravel traps at the corners. Skipped where the barrier would end up on
// another part of the circuit and on the pit side of the main straight (pit wall there).
// ------------------------------------------------------------------------------------
static void AddQuad(std::vector<SV>& v, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
	const glm::vec3& n, const glm::vec3& col)
{
	SV q[6] = { { a, n, col }, { b, n, col }, { c, n, col }, { a, n, col }, { c, n, col }, { d, n, col } };
	v.insert(v.end(), q, q + 6);
}

void BuildBarriers(std::vector<SV>& v)
{
	const glm::vec3 UP(0, 1, 0);
	auto& P = gTrack.pts;
	int n = (int)P.size();
	// distance of the barrier from the centre: wide at the corners (gravel), close on the straights
	std::vector<float> off(n), tmp(n);
	for (int i = 0; i < n; i++)
	{
		bool corner = false;
		for (int k = -12; k <= 12 && !corner; k++) corner = P[(i + k + n) % n].curb != 0;
		off[i] = HALF_W + KERB_W + (corner ? 30.0f : 9.0f);
	}
	for (int pass = 0; pass < 3; pass++)   // smooth transitions
	{
		for (int i = 0; i < n; i++)
		{
			float s = 0.0f;
			for (int k = -8; k <= 8; k++) s += off[(i + k + n) % n];
			tmp[i] = s / 17.0f;
		}
		off.swap(tmp);
	}

	std::vector<float> fence;   // pos, normal, uv
	auto fenceVertex = [&](const glm::vec3& p, const glm::vec3& nn, float u, float vv) {
		fence.insert(fence.end(), { p.x, p.y, p.z, nn.x, nn.y, nn.z, u, vv });
	};
	glm::vec3 railCol(0.62f, 0.64f, 0.66f), postCol(0.35f, 0.36f, 0.37f);
	for (int sideIdx = 0; sideIdx < 2; sideIdx++)
	{
		float side = sideIdx == 0 ? 1.0f : -1.0f;
		gBarrierOff[sideIdx].assign(n, 0.0f);
		std::vector<glm::vec3> base(n);
		std::vector<bool> ok(n);
		for (int i = 0; i < n; i++)
		{
			glm::vec3 r = TrackRight(TrackTangent(i));
			glm::vec3 b = P[i].pos + r * (side * off[i]);
			b.y = TerrainHeight(b.x, b.z);
			base[i] = b;
			bool pitSide = side == gInfieldSide && WrapDist0(P[i].dist - gPitEntry + 60.0f) < gPitLength + 120.0f;
			ok[i] = !pitSide && DistanceToTrack(b) > off[i] * 0.85f;
			if (ok[i]) gBarrierOff[sideIdx][i] = off[i];
		}
		for (int i = 0; i < n; i++)
		{
			int j = (i + 1) % n;
			if (!ok[i] || !ok[j]) continue;
			glm::vec3 a = base[i], b = base[j];
			glm::vec3 toTrack = -side * TrackRight(TrackTangent(i));
			// two armco rails
			if (off[i] > 25.0f)   // wide corner sections: blue advertising boards + one rail (as at the Parabolica)
			{
				glm::vec3 pa = a + toTrack * 0.08f, pb = b + toTrack * 0.08f;
				AddQuad(v, pa + UP * 0.05f, pb + UP * 0.05f, pb + UP * 1.1f, pa + UP * 1.1f, toTrack, glm::vec3(0.05f, 0.12f, 0.42f));
				AddQuad(v, pa + UP * 0.5f + toTrack * 0.01f, pb + UP * 0.5f + toTrack * 0.01f, pb + UP * 0.62f + toTrack * 0.01f,
					pa + UP * 0.62f + toTrack * 0.01f, toTrack, glm::vec3(0.92f));
				AddQuad(v, a + UP * 1.15f, b + UP * 1.15f, b + UP * 1.45f, a + UP * 1.45f, toTrack, railCol);
			}
			else
				for (float h0 : { 0.45f, 0.80f })
					AddQuad(v, a + UP * h0, b + UP * h0, b + UP * (h0 + 0.3f), a + UP * (h0 + 0.3f), toTrack, railCol);
			if (i % 2 == 0)
				AddBox(v, a + UP * 0.55f - toTrack * 0.15f, TrackRight(TrackTangent(i)), UP, TrackTangent(i),
					glm::vec3(0.12f, 1.1f, 0.12f), postCol);
			// catch fence behind the rails (uv: metres along / metres up)
			glm::vec3 fa = a - toTrack * 0.4f, fb = b - toTrack * 0.4f;
			float u0 = P[i].dist, u1 = (j == 0) ? gTrack.length : P[j].dist;
			fenceVertex(fa + UP * 1.2f, toTrack, u0, 0.0f);
			fenceVertex(fb + UP * 1.2f, toTrack, u1, 0.0f);
			fenceVertex(fb + UP * 4.7f, toTrack, u1, 3.5f);
			fenceVertex(fa + UP * 1.2f, toTrack, u0, 0.0f);
			fenceVertex(fb + UP * 4.7f, toTrack, u1, 3.5f);
			fenceVertex(fa + UP * 4.7f, toTrack, u0, 3.5f);
			if (i % 3 == 0)
				AddBox(v, fa + UP * 2.45f, TrackRight(TrackTangent(i)), UP, TrackTangent(i),
					glm::vec3(0.1f, 4.9f, 0.1f), postCol);
		}
	}

	gFenceCount = (int)fence.size() / 8;
	glGenVertexArrays(1, &gFenceVAO);
	glGenBuffers(1, &gFenceVBO);
	glBindVertexArray(gFenceVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gFenceVBO);
	glBufferData(GL_ARRAY_BUFFER, fence.size() * sizeof(float), fence.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
	glEnableVertexAttribArray(1);
	glDisableVertexAttribArray(2);
	glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
	glEnableVertexAttribArray(3);
	glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------
// Static sun shadows, ray traced once at startup (RayTrace.h, CG9 shadow rays)
// ------------------------------------------------------------------------------------
void BakeStaticShadows()
{
	Uint64 t0 = SDL_GetPerformanceCounter();
	ShadowBaker baker;
	baker.Build(gOccluders, gTrack.terMinX, gTrack.terMinZ, gTrack.terSize);
	gShadowCPU = baker.BakeLightmap(SHADOW_RES, gTrack.terSize, gLightDir,
		[](float x, float z) { return TerrainHeight(x, z); });
	glGenTextures(1, &gShadowTex);
	glBindTexture(GL_TEXTURE_2D, gShadowTex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, SHADOW_RES, SHADOW_RES, 0, GL_RED, GL_UNSIGNED_BYTE, gShadowCPU.data());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	double secs = (double)(SDL_GetPerformanceCounter() - t0) / SDL_GetPerformanceFrequency();
	printf("Ray traced shadow map: %d boxes, %dx%d shadow rays in %.2f s\n", (int)gOccluders.size(), SHADOW_RES, SHADOW_RES, secs);
}

// sunlight at a ground position (0 = in the shadow of a tree / grandstand)
float ShadowAt(float x, float z)
{
	if (gShadowCPU.empty()) return 1.0f;
	float fx = glm::clamp((x - gTrack.terMinX) / gTrack.terSize * SHADOW_RES - 0.5f, 0.0f, SHADOW_RES - 1.001f);
	float fz = glm::clamp((z - gTrack.terMinZ) / gTrack.terSize * SHADOW_RES - 0.5f, 0.0f, SHADOW_RES - 1.001f);
	int x0 = (int)fx, z0 = (int)fz;
	float tx = fx - x0, tz = fz - z0;
	auto at = [&](int xx, int zz) { return gShadowCPU[zz * SHADOW_RES + xx] / 255.0f; };
	return glm::mix(glm::mix(at(x0, z0), at(x0 + 1, z0), tx), glm::mix(at(x0, z0 + 1), at(x0 + 1, z0 + 1), tx), tz);
}

// ------------------------------------------------------------------------------------
// HUD: unit quad + minimap line loop
// ------------------------------------------------------------------------------------
void BuildHud()
{
	float quad[] = { 0,0, 1,0, 1,1, 0,1 };
	glGenVertexArrays(1, &gQuadVAO);
	glGenBuffers(1, &gQuadVBO);
	glBindVertexArray(gQuadVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gQuadVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);

	// rotate the map so the main straight runs right -> left at the bottom (like the F1 track map)
	auto& P = gTrack.pts;
	int n = (int)P.size();
	glm::vec3 a = TrackPosAtDist(gTrack.length - 300.0f), b = TrackPosAtDist(300.0f);
	glm::vec2 dir(b.x - a.x, -(b.z - a.z));
	gMapRot = glm::pi<float>() - std::atan2(dir.y, dir.x);
	float cr = std::cos(gMapRot), sr = std::sin(gMapRot);
	auto rot = [&](const glm::vec3& w) { glm::vec2 q(w.x, -w.z); return glm::vec2(cr * q.x - sr * q.y, sr * q.x + cr * q.y); };
	glm::vec2 mn(1e9f), mx(-1e9f);
	for (auto& p : P) { glm::vec2 q = rot(p.pos); mn = glm::min(mn, q); mx = glm::max(mx, q); }
	gMapCenter = (mn + mx) * 0.5f;
	gMapScale = 1.0f / std::max(mx.x - mn.x, mx.y - mn.y);   // -> [-0.5;0.5]
	std::vector<float> line;
	for (int i = 0; i <= n; i++)   // closed: the first point again at the end
	{
		glm::vec2 q = (rot(P[i % n].pos) - gMapCenter) * gMapScale;
		line.push_back(q.x);
		line.push_back(q.y);
	}
	// pit lane polyline after the circuit
	for (float u = 0.0f; u <= gPitLength; u += 20.0f)
	{
		glm::vec2 q = (rot(PitLanePos(u)) - gMapCenter) * gMapScale;
		line.push_back(q.x);
		line.push_back(q.y);
	}
	gMapCount = n + 1;
	glGenVertexArrays(1, &gMapVAO);
	glGenBuffers(1, &gMapVBO);
	glBindVertexArray(gMapVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gMapVBO);
	glBufferData(GL_ARRAY_BUFFER, line.size() * sizeof(float), line.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glBindVertexArray(0);
}

void HudRect(float x, float y, float w, float h, const glm::vec4& color)
{
	glm::mat4 m = glm::translate(glm::mat4(1), glm::vec3(x, y, 0)) * glm::scale(glm::mat4(1), glm::vec3(w, h, 1));
	gHudShader.setMat4("model", m);
	gHudShader.setVec4("color", color);
	glBindVertexArray(gQuadVAO);
	glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
}

// ------------------------------------------------------------------------------------
// 5x7 bitmap font (no text library needed): every lit pixel is a small quad, one draw call per text
// ------------------------------------------------------------------------------------
static const unsigned char* Glyph(char ch)
{
	static const unsigned char blank[7] = { 0 };
	static const struct { char c; unsigned char rows[7]; } font[] = {
		{'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
		{'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
		{'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
		{'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
		{'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
		{'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
		{'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x11,0x19,0x15,0x13,0x11,0x11}},
		{'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
		{'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
		{'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
		{'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
		{'W',{0x11,0x11,0x11,0x15,0x15,0x15,0x0A}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
		{'Y',{0x11,0x11,0x11,0x0A,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
		{'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
		{'2',{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3',{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
		{'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
		{'6',{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
		{'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
		{':',{0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}}, {'.',{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
		{',',{0x00,0x00,0x00,0x00,0x0C,0x04,0x08}}, {'+',{0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
		{'-',{0x00,0x00,0x00,0x1F,0x00,0x00,0x00}}, {'[',{0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
		{']',{0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}}, {'/',{0x00,0x01,0x02,0x04,0x08,0x10,0x00}},
		{'(',{0x02,0x04,0x08,0x08,0x08,0x04,0x02}}, {')',{0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
		{'>',{0x08,0x04,0x02,0x01,0x02,0x04,0x08}}, {'<',{0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
		{'%',{0x18,0x19,0x02,0x04,0x08,0x13,0x03}}, {'_',{0x00,0x00,0x00,0x00,0x00,0x00,0x1F}},
		{'\'',{0x0C,0x04,0x08,0x00,0x00,0x00,0x00}}, {'*',{0x00,0x04,0x15,0x0E,0x15,0x04,0x00}},
		{'=',{0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}}, {'|',{0x04,0x04,0x04,0x04,0x04,0x04,0x04}},
		{'!',{0x04,0x04,0x04,0x04,0x04,0x00,0x04}}, {'?',{0x0E,0x11,0x01,0x02,0x04,0x00,0x04}},
		{'#',{0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}},
	};
	if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
	for (auto& g : font)
		if (g.c == ch) return g.rows;
	return blank;
}

// x, y = top left corner in pixels (HUD coordinates, y up). Returns the width.
float DrawText(float x, float y, float px, const std::string& text, const glm::vec4& color)
{
	if (gTextVAO == 0)
	{
		glGenVertexArrays(1, &gTextVAO);
		glGenBuffers(1, &gTextVBO);
		glBindVertexArray(gTextVAO);
		glBindBuffer(GL_ARRAY_BUFFER, gTextVBO);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
		glEnableVertexAttribArray(0);
	}
	std::vector<float> v;
	float cx = x;
	for (char ch : text)
	{
		const unsigned char* g = Glyph(ch);
		for (int row = 0; row < 7; row++)
			for (int col = 0; col < 5; col++)
				if (g[row] & (0x10 >> col))
				{
					float x0 = cx + col * px, y1 = y - row * px, x1 = x0 + px, y0 = y1 - px;
					v.insert(v.end(), { x0, y0, x1, y0, x1, y1, x0, y0, x1, y1, x0, y1 });
				}
		cx += 6 * px;
	}
	if (!v.empty())
	{
		gHudShader.setMat4("model", glm::mat4(1));
		gHudShader.setVec4("color", color);
		glBindVertexArray(gTextVAO);
		glBindBuffer(GL_ARRAY_BUFFER, gTextVBO);
		glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STREAM_DRAW);
		glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(v.size() / 2));
	}
	return cx - x;
}

static std::string FormatLap(float t);

// write your session (telemetry, laps, result) and run tools/session_report.py in the background
void StartReport()
{
	if (gReportState == 1) return;
	_mkdir("data");
	_mkdir("data\\session");
	{
		std::ofstream f("data/session/telemetry.csv");
		f << "lap,dist,time,speed,throttle,brake,gear,cond\n";
		for (auto& t : gTel)
			f << t.lap << "," << t.dist << "," << t.time << "," << t.speed << "," << t.throttle << "," << (t.brake ? 1 : 0) << "," << t.gear << "," << t.cond << "\n";
	}
	{
		std::ofstream f("data/session/laps.csv");
		f << "lap,time,compound,cond,pitted,flat\n";
		for (auto& l : gLapRecords)
			f << l.lap << "," << l.time << "," << kCompoundName[l.compound] << "," << l.cond << "," << (l.pitted ? 1 : 0) << "," << (l.flat ? 1 : 0) << "\n";
	}
	{
		std::ofstream f("data/session/summary.txt");
		char hex[16];
		snprintf(hex, sizeof(hex), "%02X%02X%02X", (int)(gPlayerLivery.r * 255), (int)(gPlayerLivery.g * 255), (int)(gPlayerLivery.b * 255));
		f << "MODE " << (gMode == MODE_RACE ? "R" : "Q") << "\nYEAR " << gTrack.year << "\nTRACKLEN " << gTrack.length
		  << "\nREF " << gDrivers[gRef].code << "\nLIVERY " << hex << "\nPITSTOPS " << gPitStops << "\nPUNCTURES " << gPunctures
		  << "\nSTARTTYRE " << kCompoundName[gStartCompound] << "\nGHOSTS";
		for (size_t k = 0; k < gDrivers.size(); k++)
			if (gDrivers[k].active && (int)k != gRef) f << " " << gDrivers[k].code;
		f << "\n";
		if (gMode == MODE_RACE)
		{
			f << "RACELAPS " << gRaceLaps << "\nGRIDSLOT " << (gRaceSlot >= 0 ? gRaceCars[gRaceSlot].code : "BACK") << "\n";
			for (size_t i = 0; i < gResults.size(); i++)
				f << "RESULT " << i + 1 << " " << gResults[i].code << " " << gResults[i].laps << " " << gResults[i].time << " "
				  << (gResults[i].dnf ? 1 : 0) << " " << (gResults[i].you ? 1 : 0) << "\n";
		}
	}
	// python: data/python.txt (e.g. the FastF1 venv), else "python" on the PATH
	std::string py = "python";
	{
		std::ifstream f("data/python.txt");
		std::string line;
		if (std::getline(f, line) && !line.empty()) py = line;
	}
	_mkdir("output");
	gReportDir = "OUTPUT/LATEST (AND OUTPUT/SESSION_<DATE>)";
	std::string cmd = "\"\"" + py + "\" tools\\session_report.py > output\\report_log.txt 2>&1\"";
	for (auto t : gReportTex) glDeleteTextures(1, &t);
	gReportTex.clear(); gReportSize.clear(); gReportTitle.clear();
	gReportView = -1;
	gReportState = 1;
	printf("Session report: %s\n", cmd.c_str());
	std::thread([cmd]() { gReportState = std::system(cmd.c_str()) == 0 ? 2 : 3; }).detach();
}

void LoadReportImages()
{
	std::ifstream list("output/latest/images.txt");
	std::string line;
	while (std::getline(list, line))
	{
		size_t bar = line.find('|');
		std::string file = line.substr(0, bar), title = bar == std::string::npos ? file : line.substr(bar + 1);
		int w, h, ch;
		stbi_set_flip_vertically_on_load(true);
		unsigned char* d = stbi_load(("output/latest/" + file).c_str(), &w, &h, &ch, 4);
		if (!d) continue;
		GLuint t;
		glGenTextures(1, &t);
		glBindTexture(GL_TEXTURE_2D, t);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
		glGenerateMipmap(GL_TEXTURE_2D);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		stbi_image_free(d);
		gReportTex.push_back(t);
		gReportSize.push_back(glm::ivec2(w, h));
		gReportTitle.push_back(title);
	}
	gReportView = gReportTex.empty() ? -1 : 0;
	if (gReportTex.empty()) gReportState = 3;
	printf("Session report: %zu images\n", gReportTex.size());
}

// tyres: 4 boxes coloured by wear, % left, compound, next set, flat warning
static void DrawTyreWidget()
{
	float x = 380.0f, y = 20.0f;
	HudRect(x - 8, y - 8, 150, 118, glm::vec4(0, 0, 0, 0.5f));
	const glm::vec4 compCol[3] = { glm::vec4(0.95f, 0.15f, 0.12f, 1), glm::vec4(1.0f, 0.85f, 0.1f, 1), glm::vec4(0.95f, 0.95f, 0.95f, 1) };
	HudRect(x + 52, y + 10, 30, 70, glm::vec4(0.25f, 0.25f, 0.3f, 1));   // car
	const float px[4] = { x + 90, x + 18, x + 90, x + 18 }, py[4] = { y + 58, y + 58, y + 8, y + 8 };   // FR FL RR RL
	bool blink = std::fmod(gSimClock, 0.5f) < 0.25f;
	for (int w = 0; w < 4; w++)
	{
		float c = gTyres.cond[w];
		glm::vec4 col = c > 0.6f ? glm::vec4(0.15f, 0.85f, 0.3f, 1) : c > 0.3f ? glm::vec4(1.0f, 0.85f, 0.1f, 1)
			: c > 0.1f ? glm::vec4(1.0f, 0.5f, 0.1f, 1) : glm::vec4(0.95f, 0.1f, 0.1f, 1);
		if (gTyres.flat[w]) col = blink ? glm::vec4(0.95f, 0.05f, 0.05f, 1) : glm::vec4(0.1f, 0.1f, 0.1f, 1);
		HudRect(px[w], py[w], 24, 34, col);
		DrawText(px[w] - 4, py[w] - 4, 1.5f, gTyres.flat[w] ? "FLAT" : std::to_string((int)(c * 100.0f + 0.5f)) + "%", glm::vec4(1));
	}
	HudRect(x + 58, y + 86, 18, 18, compCol[gTyres.compound]);
	DrawText(x + 63, y + 101, 2.0f, std::string(1, kCompoundName[gTyres.compound][0]), glm::vec4(0, 0, 0, 1));
	DrawText(x - 2, y + 101, 1.5f, "TYRES", glm::vec4(0.8f, 0.8f, 0.85f, 1));
	DrawText(x + 86, y + 101, 1.5f, std::string("PIT:") + kCompoundName[gNextCompound][0], compCol[gNextCompound]);
	bool anyFlat = gTyres.flat[0] || gTyres.flat[1] || gTyres.flat[2] || gTyres.flat[3];
	float worst = std::min(std::min(gTyres.cond[0], gTyres.cond[1]), std::min(gTyres.cond[2], gTyres.cond[3]));
	if (anyFlat) DrawText(gWidth * 0.5f - 150, 200.0f, 3.0f, "PUNCTURE - BOX!", blink ? glm::vec4(1, 0.1f, 0.1f, 1) : glm::vec4(1));
	else if (worst < 0.15f) DrawText(gWidth * 0.5f - 160, 200.0f, 2.0f, "TYRES GONE - PIT THIS LAP (T: COMPOUND)", glm::vec4(1.0f, 0.6f, 0.1f, 1));
}

// session report: progress or the images (Left / Right, I / Esc close)
static void DrawReportOverlay()
{
	if (gReportState == 1)
	{
		float cx = gWidth * 0.5f;
		HudRect(cx - 260, gHeight * 0.5f - 30, 520, 60, glm::vec4(0, 0, 0, 0.8f));
		int dots = (int)(SDL_GetTicks() / 400) % 4;
		DrawText(cx - 240, gHeight * 0.5f + 10, 2.0f, "BUILDING SESSION REPORT (FASTF1)" + std::string(dots, '.'), glm::vec4(1));
		return;
	}
	if (gReportState == 3 && gReportView < 0)
	{
		DrawText(gWidth * 0.5f - 300, gHeight * 0.5f, 2.0f, "REPORT FAILED - SEE OUTPUT/REPORT_LOG.TXT", glm::vec4(1, 0.4f, 0.3f, 1));
		return;
	}
	if (gReportView < 0 || gReportView >= (int)gReportTex.size()) return;
	HudRect(0, 0, (float)gWidth, (float)gHeight, glm::vec4(0.03f, 0.03f, 0.05f, 0.94f));
	glm::ivec2 sz = gReportSize[gReportView];
	float maxW = gWidth - 60.0f, maxH = gHeight - 110.0f;
	float sc = std::min(maxW / sz.x, maxH / sz.y);
	float w = sz.x * sc, h = sz.y * sc;
	float x = (gWidth - w) * 0.5f, y = (gHeight - h) * 0.5f - 10.0f;
	gHudShader.setBool("useTex", true);
	glActiveTexture(GL_TEXTURE4);
	glBindTexture(GL_TEXTURE_2D, gReportTex[gReportView]);
	gHudShader.setInt("tex", 4);
	HudRect(x, y, w, h, glm::vec4(1));
	gHudShader.setBool("useTex", false);
	char cap[256];
	snprintf(cap, sizeof(cap), "%d/%d  %s", gReportView + 1, (int)gReportTex.size(), gReportTitle[gReportView].c_str());
	DrawText(30, gHeight - 20.0f, 2.0f, cap, glm::vec4(1));
	DrawText(30, 30.0f, 1.5f, "LEFT / RIGHT NEXT IMAGE    I / ESC CLOSE    SAVED IN " + gReportDir, glm::vec4(0.7f, 0.7f, 0.75f, 1));
}

static glm::vec4 CompoundColour(const std::string& c)
{
	if (c == "SOFT") return glm::vec4(0.95f, 0.15f, 0.12f, 1);
	if (c == "MEDIUM") return glm::vec4(1.0f, 0.85f, 0.1f, 1);
	if (c == "HARD") return glm::vec4(0.95f, 0.95f, 0.95f, 1);
	if (c == "INTERMEDIATE") return glm::vec4(0.2f, 0.8f, 0.3f, 1);
	if (c == "WET") return glm::vec4(0.2f, 0.5f, 1.0f, 1);
	return glm::vec4(0.5f, 0.5f, 0.5f, 1);
}

// race: start lights, lap counter and position, timing tower (gaps from 100 m checkpoints), results
static void DrawRaceHud()
{
	float L = gTrack.length;
	glm::vec4 white(1), grey(0.75f, 0.75f, 0.8f, 1);
	if (gRacePhase == RACE_LIGHTS)
	{
		float cx = gWidth * 0.5f, ly = gHeight - 90.0f;
		float seqStart = -(6.0f + gLightsHold);
		HudRect(cx - 140, ly - 10, 280, 56, glm::vec4(0.02f, 0.02f, 0.02f, 0.85f));
		for (int i = 0; i < 5; i++)
		{
			bool on = gRaceTime >= seqStart + 1.0f + i;
			HudRect(cx - 125 + i * 52, ly, 42, 36, on ? glm::vec4(0.95f, 0.05f, 0.05f, 1) : glm::vec4(0.2f, 0.05f, 0.05f, 1));
		}
	}
	else if (gRaceTime < 2.0f)
		DrawText(gWidth * 0.5f - 50, gHeight - 80.0f, 5.0f, "GO", glm::vec4(0.2f, 1.0f, 0.3f, 1));

	// order: race distance (laps * length + distance into the lap)
	struct Row { std::string code; glm::vec4 col; float dist; const std::vector<float>* cp; bool you; bool pit; std::string comp; };
	std::vector<Row> rows;
	for (auto& rc : gRaceCars)
	{
		if (rc.replaced || (rc.gone && gRaceTime > 0.0f)) continue;
		int lap = 0;
		while (lap < (int)rc.laps.size() - 1 && rc.laps[lap].end > 0.0f && rc.laps[lap].end < gRaceTime) lap++;
		rows.push_back({ rc.code, glm::vec4(rc.color, 1), rc.raceDist, &rc.cp, false, rc.inPit, rc.laps.empty() ? "" : rc.laps[lap].compound });
	}
	rows.push_back({ "YOU", glm::vec4(gPlayerLivery, 1), gPlayerRaceDist, &gPlayerCp, true, gPitState != PIT_NONE || gPitLimiter, "" });
	std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.dist > b.dist; });
	int myPos = 1;
	for (size_t i = 0; i < rows.size(); i++) if (rows[i].you) myPos = (int)i + 1;

	int lapShown = std::min(gLapCount + (gLapRunning ? 1 : 1), gRaceLaps);
	char buf[64];
	snprintf(buf, sizeof(buf), "LAP %d/%d", gRacePhase == RACE_FINISHED ? gRaceLaps : lapShown, gRaceLaps);
	HudRect(14, gHeight - 72.0f, 250, 48, glm::vec4(0, 0, 0, 0.55f));
	DrawText(24, gHeight - 30.0f, 3.0f, buf, white);
	snprintf(buf, sizeof(buf), "P%d", myPos);
	DrawText(190, gHeight - 30.0f, 3.0f, buf, glm::vec4(1.0f, 0.85f, 0.1f, 1));
	if (gRaceTime >= gFlagTime && gRacePhase != RACE_FINISHED)
		DrawText(24, gHeight - 82.0f, 2.0f, "CHEQUERED FLAG", white);

	float x = 20.0f, y = gHeight - 92.0f, lh = 17.0f;
	HudRect(x - 6, y - rows.size() * lh - 6, 236, rows.size() * lh + 12, glm::vec4(0, 0, 0, 0.55f));
	const std::vector<float>& lead = *rows[0].cp;
	for (size_t i = 0; i < rows.size(); i++)
	{
		const Row& r = rows[i];
		float ry = y - i * lh;
		if (r.you) HudRect(x - 4, ry - 14, 232, lh, glm::vec4(0.15f, 0.35f, 0.9f, 0.6f));
		HudRect(x + 26, ry - 13, 4, 13, r.col);
		std::string gap;
		if (i == 0) gap = "LEADER";
		else if (rows[0].dist - r.dist >= L) gap = "+" + std::to_string((int)((rows[0].dist - r.dist) / L)) + " LAP";
		else if (!r.cp->empty() && r.cp->size() <= lead.size())
		{
			size_t k = r.cp->size() - 1;
			char g[16];
			snprintf(g, sizeof(g), "+%.3f", std::max(0.0f, (*r.cp)[k] - lead[k]));
			gap = g;
		}
		char line[64];
		snprintf(line, sizeof(line), "%2d   %-3s  %s", (int)i + 1, r.code.c_str(), gap.c_str());
		DrawText(x, ry, 2.0f, line, white);
		if (r.pit) DrawText(x + 196, ry, 1.5f, "PIT", glm::vec4(0.3f, 0.7f, 1.0f, 1));
		else if (!r.comp.empty()) HudRect(x + 206, ry - 12, 10, 10, CompoundColour(r.comp));
	}

	if (gRacePhase == RACE_FINISHED)   // classification
	{
		float w = 460.0f, h = 80.0f + gResults.size() * 20.0f;
		float x0 = (gWidth - w) * 0.5f, top = (gHeight + h) * 0.5f;
		HudRect(x0, top - h, w, h, glm::vec4(0.02f, 0.02f, 0.04f, 0.88f));
		HudRect(x0, top - 4, w, 4, glm::vec4(1, 1, 1, 1));
		snprintf(buf, sizeof(buf), "RESULT - %d LAPS", gRaceLaps);
		DrawText(x0 + 20, top - 16, 3.0f, buf, white);
		float t0 = gResults.empty() ? 0.0f : gResults[0].time;
		int leadLaps = gResults.empty() ? 0 : gResults[0].laps;
		for (size_t i = 0; i < gResults.size(); i++)
		{
			const ResultRow& r = gResults[i];
			float ry = top - 52.0f - i * 20.0f;
			if (r.you) HudRect(x0 + 8, ry - 16, w - 16, 20, glm::vec4(0.15f, 0.35f, 0.9f, 0.7f));
			HudRect(x0 + 56, ry - 15, 5, 15, glm::vec4(r.color, 1));
			std::string gap = (i == 0) ? FormatLap(r.time) : r.dnf ? "DNF" : (r.laps < leadLaps) ? "+" + std::to_string(leadLaps - r.laps) + " LAP" : "";
			if (gap.empty()) { char g[16]; snprintf(g, sizeof(g), "+%.3f", r.time - t0); gap = g; }
			char line[64];
			snprintf(line, sizeof(line), "%2d   %-3s   %s", (int)i + 1, r.code.c_str(), gap.c_str());
			DrawText(x0 + 20, ry, 2.0f, line, white);
		}
		DrawText(x0 + 20, top - h + 18, 1.5f, "ENTER RACE AGAIN    I SESSION REPORT (IMAGES)    M MENU", grey);
	}
	DrawText(gWidth - 420.0f, gHeight - 44.0f, 1.5f, "M MENU   N CAMERA ON RIVAL   I REPORT", glm::vec4(0.85f, 0.85f, 0.9f, 0.9f));
}

// M: drivers of the session - show / hide ghosts, choose who you race against, take a livery
static void DrawDriverMenu()
{
	int n = (int)gDrivers.size();
	const int SET = 5;
	const float px = 2.0f, lh = 20.0f, w = std::min(1080.0f, gWidth - 20.0f);
	float h = 150.0f + (n + SET) * lh + 10.0f;
	float x0 = (gWidth - w) * 0.5f, top = std::min((gHeight + h) * 0.5f, gHeight - 6.0f);
	HudRect(x0, top - h, w, h, glm::vec4(0.02f, 0.02f, 0.04f, 0.88f));
	HudRect(x0, top - 4, w, 4, glm::vec4(0.9f, 0.1f, 0.1f, 1));
	char title[128];
	snprintf(title, sizeof(title), "%s %d", gTrack.eventName.c_str(), gTrack.year);
	for (auto& ch : title) if (ch == '_') ch = ' ';
	DrawText(x0 + 20, top - 18, 3.0f, title, glm::vec4(1));
	glm::vec4 grey(0.6f, 0.6f, 0.65f, 1), white(1), yellow(1.0f, 0.85f, 0.1f, 1);

	// session settings
	bool hasRace = !gRaceCars.empty();
	std::string slot = "P" + std::to_string((int)gRaceCars.size() + 1) + "  BACK OF THE GRID";
	if (gRaceSlot >= 0 && gRaceSlot < (int)gRaceCars.size())
		slot = "P" + std::to_string(gRaceCars[gRaceSlot].grid) + "  TAKE " + gRaceCars[gRaceSlot].code + "'S PLACE (" + gRaceCars[gRaceSlot].name + ")";
	std::string rows[SET] = {
		std::string("SESSION     < ") + (gMenuMode == MODE_RACE ? "RACE" : "QUALIFYING - TIME TRIAL") + " >",
		"RACE LAPS   < " + std::to_string(gRaceLaps) + " >   OF " + std::to_string(gRaceTotalLaps),
		"GRID SLOT   < " + slot + " >",
		std::string("START TYRE  < ") + kCompoundName[gStartCompound] + " >   (T IN THE CAR: TYRE FOR THE NEXT STOP)",
		gMenuMode == MODE_RACE ? ">>> START THE RACE <<<" : ">>> START QUALIFYING <<<",
	};
	for (int i = 0; i < SET; i++)
	{
		float y = top - 56.0f - i * lh;
		if (gMenuSel == i) HudRect(x0 + 8, y - 16, w - 16, lh, glm::vec4(0.25f, 0.25f, 0.32f, 1));
		bool dim = (i == 1 || i == 2) && (gMenuMode != MODE_RACE || !hasRace);
		DrawText(x0 + 20, y, px, rows[i], i == SET - 1 ? yellow : dim ? grey : white);
	}
	if (!hasRace) DrawText(x0 + 600, top - 56.0f, 1.5f, "NO RACE DATA - SEE README", grey);

	float y0 = top - 56.0f - SET * lh - 14.0f;
	DrawText(x0 + 20, y0, px, "SHOW POS DRIVER                     TEAM                  LAP       GAP", grey);
	float pole = gDrivers.empty() ? 0.0f : gDrivers[0].lapTime;
	for (int i = 0; i < n; i++)
	{
		const Driver& D = gDrivers[i];
		float y = y0 - 22.0f - i * lh;
		if (gMenuSel == SET + i) HudRect(x0 + 8, y - 16, w - 16, lh, glm::vec4(0.25f, 0.25f, 0.32f, 1));
		HudRect(x0 + 66, y - 15, 6, 16, glm::vec4(D.color, 1));
		bool shown = D.active || i == gRef;
		char line[200];
		snprintf(line, sizeof(line), "%s  %2d  %-3s %-22s %-21s %s  %s", shown ? "[X]" : "[ ]", i + 1, D.code.c_str(),
			D.name.substr(0, 22).c_str(), D.team.substr(0, 21).c_str(), FormatLap(D.lapTime).c_str(),
			i == 0 ? "  POLE" : ("+" + std::to_string(D.lapTime - pole).substr(0, 5)).c_str());
		DrawText(x0 + 20, y, px, line, shown ? white : glm::vec4(0.7f, 0.7f, 0.75f, 1));
		float tx = x0 + 20 + 6 * px * 76;
		if (i == gRef) tx += DrawText(tx, y, px, "VS ", yellow);
		if (glm::length(D.color - gPlayerLivery) < 0.01f) DrawText(tx, y, px, "LIVERY", glm::vec4(0.4f, 0.7f, 1.0f, 1));
	}
	DrawText(x0 + 20, top - h + 44, px, "UP/DOWN SELECT  LEFT/RIGHT CHANGE (SHIFT 5 LAPS)  ENTER START  SPACE SHOW GHOST", grey);
	DrawText(x0 + 20, top - h + 22, px, "R RACE AGAINST (QUALI)  L TAKE LIVERY  A SHOW ALL  H HIDE ALL  M / ESC CLOSE", grey);
}

// names over the rivals' cars
static void DrawCarLabels()
{
	glm::mat4 vp = gProj * gView;
	for (const CarState* c : VisibleCars())
	{
		if (c->player || c->code.empty()) continue;
		glm::vec4 clip = vp * glm::vec4(c->pos + glm::vec3(0, 1.9f, 0), 1.0f);
		if (clip.w <= 0.1f) continue;
		glm::vec3 ndc = glm::vec3(clip) / clip.w;
		if (std::fabs(ndc.x) > 1.0f || std::fabs(ndc.y) > 1.0f) continue;
		float dist = glm::length(c->pos - gEye);
		if (dist > 700.0f) continue;
		float px = dist < 60.0f ? 2.0f : 1.5f;
		float sx = (ndc.x * 0.5f + 0.5f) * gWidth, sy = (ndc.y * 0.5f + 0.5f) * gHeight;
		float w = 3 * 6 * px + 10;
		HudRect(sx - w * 0.5f, sy - 2, w, 7 * px + 6, glm::vec4(0.05f, 0.05f, 0.07f, 0.75f));
		HudRect(sx - w * 0.5f, sy - 2, 4, 7 * px + 6, glm::vec4(c->livery, 1));
		DrawText(sx - w * 0.5f + 7, sy + 7 * px + 1, px, c->code, glm::vec4(1));
	}
}

// timing tower: order at your position on the lap (time each driver needed to get here)
static void DrawTimingTower()
{
	struct Row { std::string code; glm::vec3 col; float t; bool you; };
	std::vector<Row> rows;
	for (size_t k = 0; k < gDrivers.size(); k++)
	{
		const Driver& D = gDrivers[k];
		if (!D.active && (int)k != gRef) continue;
		float t = gLapRunning ? GhostTimeAtDist(D, gPlayer.dist) : D.lapTime;
		rows.push_back({ D.code, D.color, t, false });
	}
	if (gLapRunning) rows.push_back({ "YOU", gPlayerLivery, gLapClock, true });
	std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.t < b.t; });
	float x = 20.0f, y = gHeight - 84.0f, lh = 18.0f;
	HudRect(x - 6, y - rows.size() * lh - 6, 176, rows.size() * lh + 26, glm::vec4(0, 0, 0, 0.5f));
	DrawText(x, y + 12, 1.5f, gLapRunning ? "ORDER AT YOUR POSITION" : "QUALIFYING", glm::vec4(0.8f, 0.8f, 0.85f, 1));
	for (size_t i = 0; i < rows.size(); i++)
	{
		float ry = y - i * lh - 2;
		if (rows[i].you) HudRect(x - 4, ry - 15, 172, lh, glm::vec4(0.15f, 0.35f, 0.9f, 0.6f));
		HudRect(x + 22, ry - 14, 4, 14, glm::vec4(rows[i].col, 1));
		char line[64];
		if (i == 0) snprintf(line, sizeof(line), "%2d   %-3s  %s", (int)i + 1, rows[i].code.c_str(), gLapRunning ? "LEADER" : FormatLap(rows[i].t).c_str());
		else snprintf(line, sizeof(line), "%2d   %-3s  +%.3f", (int)i + 1, rows[i].code.c_str(), rows[i].t - rows[0].t);
		DrawText(x, ry, 2.0f, line, glm::vec4(1));
	}
}

void DrawHud()
{
	glDisable(GL_DEPTH_TEST);
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	gHudShader.use();
	gHudShader.setMat4("proj", glm::ortho(0.0f, (float)gWidth, 0.0f, (float)gHeight));
	const glm::vec4 papaya(1.0f, 0.5f, 0.0f, 1.0f), blue(0.25f, 0.55f, 1.0f, 1.0f);

	// --- minimap (bottom right) ---
	float size = std::min(260.0f, gHeight * 0.4f);
	float mx = gWidth - size - 20.0f, my = 20.0f;
	HudRect(mx - 10, my - 10, size + 20, size + 20, glm::vec4(0, 0, 0, 0.45f));
	glm::vec2 c(mx + size * 0.5f, my + size * 0.5f);
	glm::mat4 m = glm::translate(glm::mat4(1), glm::vec3(c, 0)) * glm::scale(glm::mat4(1), glm::vec3(size, size, 1));
	gHudShader.setMat4("model", m);
	glBindVertexArray(gMapVAO);
	// sectors in the colours of the official map: 1 red, 2 blue, 3 yellow; pit lane grey
	int n = (int)gTrack.pts.size();
	int s1 = std::max(1, TrackIndexAtDist(gTrack.sectorDist[0])), s2 = std::max(s1 + 1, TrackIndexAtDist(gTrack.sectorDist[1]));
	if (gTrack.sectorDist[0] <= 0.0f) { s1 = n / 3; s2 = 2 * n / 3; }
	gHudShader.setVec4("color", glm::vec4(0.95f, 0.15f, 0.12f, 1));
	glDrawArrays(GL_LINE_STRIP, 0, s1 + 1);
	gHudShader.setVec4("color", glm::vec4(0.15f, 0.65f, 1.0f, 1));
	glDrawArrays(GL_LINE_STRIP, s1, s2 - s1 + 1);
	gHudShader.setVec4("color", glm::vec4(1.0f, 0.85f, 0.1f, 1));
	glDrawArrays(GL_LINE_STRIP, s2, n + 1 - s2);
	gHudShader.setVec4("color", glm::vec4(0.6f, 0.6f, 0.6f, 0.9f));
	glDrawArrays(GL_LINE_STRIP, n + 1, (int)(gPitLength / 20.0f) + 1);

	float cr = std::cos(gMapRot), sr = std::sin(gMapRot);
	auto toMap = [&](const glm::vec3& w) {
		glm::vec2 q(w.x, -w.z);
		q = glm::vec2(cr * q.x - sr * q.y, sr * q.x + cr * q.y);
		return c + (q - gMapCenter) * gMapScale * size;
	};
	// DRS zones (green dashes outside the line), detection points, speed trap (magenta)
	for (auto& z : gTrack.drsZones)
		for (float d = z.x; d < z.y; d += 60.0f)
		{
			glm::vec2 q = toMap(TrackPosAtDist(d));
			HudRect(q.x - 2, q.y - 2, 4, 4, glm::vec4(0.1f, 0.85f, 0.2f, 1));
		}
	for (float d : gDrsDetect)
	{
		glm::vec2 q = toMap(TrackPosAtDist(d));
		HudRect(q.x - 4, q.y - 4, 8, 8, glm::vec4(0.1f, 0.85f, 0.2f, 1));
	}
	if (gTrack.trapDist > 0.0f)
	{
		glm::vec2 q = toMap(TrackPosAtDist(gTrack.trapDist));
		HudRect(q.x - 4, q.y - 4, 8, 8, glm::vec4(1.0f, 0.1f, 0.9f, 1));
	}
	for (auto& cr : gTrack.corners)
	{
		glm::vec2 q = toMap(gTrack.pts[cr.index].pos);
		HudRect(q.x - 2, q.y - 2, 4, 4, glm::vec4(0.95f, 0.8f, 0.05f, 1));
	}
	glm::vec2 s = toMap(gTrack.pts[0].pos);
	HudRect(s.x - 3, s.y - 3, 6, 6, glm::vec4(1, 1, 1, 1));
	if (gMode == MODE_RACE)
		for (auto& rc : gRaceCars)
		{
			if (rc.replaced || rc.gone) continue;
			glm::vec2 q = toMap(rc.car.pos);
			HudRect(q.x - 4, q.y - 4, 8, 8, glm::vec4(rc.color, 1));
		}
	else
	{
		glm::vec2 qn = toMap(gNorris.pos);
		HudRect(qn.x - 5, qn.y - 5, 10, 10, papaya);
	}
	glm::vec2 qp = toMap(gPlayer.pos);
	HudRect(qp.x - 5, qp.y - 5, 10, 10, blue);

	// --- your telemetry (bottom left) ---
	float bx = 20, by = 20, bw = 320, bh = 16;
	HudRect(bx - 10, by - 10, bw + 20, 4 * (bh + 8) + 12, glm::vec4(0, 0, 0, 0.45f));
	for (int g = 1; g <= 8; g++)
	{
		glm::vec4 col = (g <= gPlayer.gear) ? glm::vec4(0.95f, 0.95f, 0.95f, 1) : glm::vec4(0.25f, 0.25f, 0.25f, 1);
		if (g == gPlayer.gear) col = blue;
		HudRect(bx + (g - 1) * (bw / 8.0f), by + 3 * (bh + 8), bw / 8.0f - 4, bh, col);
	}
	// speed (0..360 km/h), Norris's speed as an orange tick
	HudRect(bx, by + 2 * (bh + 8), bw, bh, glm::vec4(0.2f, 0.2f, 0.2f, 1));
	HudRect(bx, by + 2 * (bh + 8), bw * glm::clamp(gPlayer.speed / 360.0f, 0.0f, 1.0f), bh, blue);
	if (gLapRunning && gMode == MODE_QUALI)
		HudRect(bx + bw * glm::clamp(gNorris.speed / 360.0f, 0.0f, 1.0f) - 2, by + 2 * (bh + 8) - 3, 4, bh + 6, papaya);
	// throttle / brake
	HudRect(bx, by + (bh + 8), bw, bh, glm::vec4(0.2f, 0.2f, 0.2f, 1));
	HudRect(bx, by + (bh + 8), bw * glm::clamp(gPlayer.throttle / 100.0f, 0.0f, 1.0f), bh, glm::vec4(0.1f, 0.85f, 0.25f, 1));
	HudRect(bx, by, bw, bh, glm::vec4(0.2f, 0.2f, 0.2f, 1));
	HudRect(bx, by, bw * glm::clamp(gPlayer.brake, 0.0f, 1.0f), bh, glm::vec4(0.95f, 0.1f, 0.1f, 1));

	// DRS light (green = your flap is open) and off-track warning (yellow)
	HudRect(bx + bw + 20, by + 3 * (bh + 8) - 6, 64, bh + 12, glm::vec4(0, 0, 0, 0.45f));
	HudRect(bx + bw + 26, by + 3 * (bh + 8), 52, bh,
		gPlayer.drs ? glm::vec4(0.1f, 0.9f, 0.3f, 1) : glm::vec4(0.25f, 0.25f, 0.25f, 1));
	if (gPhys.offTrack)
		HudRect(bx + bw + 26, by + 2 * (bh + 8), 52, bh, glm::vec4(1.0f, 0.85f, 0.1f, 1));

	// --- sectors this lap (top left): green = faster than Norris, yellow = slower, grey = not yet ---
	if (gMode == MODE_QUALI)
	{
		float sx = 200.0f, sy = gHeight - 60.0f;
		HudRect(sx - 6, sy - 6, 3 * 70.0f + 12, 24, glm::vec4(0, 0, 0, 0.45f));
		for (int k = 0; k < 3; k++)
		{
			glm::vec4 col(0.3f, 0.3f, 0.3f, 1);
			if (gLapRunning && k < gMySector)
			{
				float mine = (k == 0) ? gMySplit[0] : gMySplit[1] - gMySplit[0];
				col = mine <= gTrack.sector[k] ? glm::vec4(0.1f, 0.85f, 0.25f, 1) : glm::vec4(1.0f, 0.85f, 0.1f, 1);
			}
			HudRect(sx + k * 70.0f, sy, 64, 12, col);
		}
	}
	// pit limiter (blue) and pit stop progress
	if (gPitLimiter || gPitState != PIT_NONE)
		HudRect(bx + bw + 26, by + (bh + 8), 52, bh, glm::vec4(0.15f, 0.45f, 1.0f, 1));
	if (gPitState == PIT_SERVICE)
	{
		float cx = gWidth * 0.5f, py = 150.0f;
		HudRect(cx - 154, py - 4, 308, 22, glm::vec4(0, 0, 0, 0.55f));
		HudRect(cx - 150, py, 300 * glm::clamp(gPitTimer / PIT_SERVICE_TIME, 0.0f, 1.0f), 14, glm::vec4(1.0f, 0.82f, 0.05f, 1));
	}

	if (gMode == MODE_RACE)
	{
		DrawRaceHud();
		DrawCarLabels();
		DrawTyreWidget();
		if (gMenuOpen) DrawDriverMenu();
		DrawReportOverlay();
		glBindVertexArray(0);
		glEnable(GL_DEPTH_TEST);
		return;
	}
	// --- lap progress (top): you (blue) and Norris (orange tick) ---
	float pw = gWidth - 40.0f;
	HudRect(20, gHeight - 30.0f, pw, 8, glm::vec4(0, 0, 0, 0.45f));
	if (gLapRunning)
	{
		HudRect(20, gHeight - 30.0f, pw * glm::clamp(gPlayer.dist / gTrack.length, 0.0f, 1.0f), 8, blue);
		HudRect(20 + pw * glm::clamp(gNorris.dist / gTrack.length, 0.0f, 1.0f) - 2, gHeight - 34.0f, 4, 16, papaya);

		// delta to Norris: green to the left = you are faster, red to the right = slower (full = 2 s)
		float cx = gWidth * 0.5f, dy = gHeight - 56.0f, half = 200.0f;
		HudRect(cx - half - 4, dy - 4, 2 * half + 8, 22, glm::vec4(0, 0, 0, 0.45f));
		float w = half * glm::clamp(std::fabs(gDelta) / 2.0f, 0.0f, 1.0f);
		if (gDelta > 0) HudRect(cx, dy, w, 14, glm::vec4(0.95f, 0.15f, 0.1f, 1));
		else            HudRect(cx - w, dy, w, 14, glm::vec4(0.1f, 0.9f, 0.3f, 1));
		HudRect(cx - 1, dy - 4, 2, 22, glm::vec4(1, 1, 1, 1));
	}
	else
	{
		// waiting for the start: five red lights, cross the line to start the lap
		float cx = gWidth * 0.5f, ly = gHeight - 70.0f;
		HudRect(cx - 130, ly - 8, 260, 46, glm::vec4(0, 0, 0, 0.55f));
		for (int i = 0; i < 5; i++)
			HudRect(cx - 120 + i * 50, ly, 40, 30, glm::vec4(0.85f, 0.05f, 0.05f, 1));
	}

	DrawCarLabels();
	DrawTimingTower();
	DrawText(gWidth - 420.0f, gHeight - 44.0f, 1.5f, "M MENU   N CAMERA ON RIVAL   I REPORT", glm::vec4(0.85f, 0.85f, 0.9f, 0.9f));
	DrawTyreWidget();
	if (gMenuOpen) DrawDriverMenu();
	DrawReportOverlay();
	glBindVertexArray(0);
	glEnable(GL_DEPTH_TEST);
}

// ------------------------------------------------------------------------------------
// Playback of the fastest lap
// ------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------
// Helpers along the lap
// ------------------------------------------------------------------------------------
static float WrapDist(float d)
{
	d = std::fmod(d, gTrack.length);
	return d < 0 ? d + gTrack.length : d;
}

// index i with pts[i].dist <= d < pts[i+1].dist and the fraction between them
static int IndexAtDist(float d, float& frac)
{
	auto& P = gTrack.pts;
	int n = (int)P.size();
	d = WrapDist(d);
	int lo = 0, hi = n - 1;
	while (lo < hi)
	{
		int mid = (lo + hi + 1) / 2;
		if (P[mid].dist <= d) lo = mid; else hi = mid - 1;
	}
	float d1 = (lo + 1 < n) ? P[lo + 1].dist : gTrack.length;
	frac = (d1 > P[lo].dist) ? (d - P[lo].dist) / (d1 - P[lo].dist) : 0.0f;
	return lo;
}

glm::vec3 TrackPosAtDist(float d)
{
	float f;
	int i = IndexAtDist(d, f);
	int n = (int)gTrack.pts.size();
	return glm::mix(gTrack.pts[i].pos, gTrack.pts[(i + 1) % n].pos, f);
}

float NorrisSpeedAtDist(float d)
{
	float f;
	int i = IndexAtDist(d, f);
	int n = (int)gTrack.pts.size();
	return glm::mix(gTrack.pts[i].speed, gTrack.pts[(i + 1) % n].speed, f);
}

// time at which driver D passed lap distance d (d measured on the reference track)
float GhostTimeAtDist(const Driver& D, float d)
{
	auto& P = D.pts;
	int n = (int)P.size();
	float dd = WrapDist(d) * D.length / gTrack.length;
	int lo = 0, hi = n - 1;
	while (lo < hi)
	{
		int mid = (lo + hi + 1) / 2;
		if (P[mid].dist <= dd) lo = mid; else hi = mid - 1;
	}
	float d1 = (lo + 1 < n) ? P[lo + 1].dist : D.length;
	float t1 = (lo + 1 < n) ? P[lo + 1].time : D.lapTime;
	float f = (d1 > P[lo].dist) ? glm::clamp((dd - P[lo].dist) / (d1 - P[lo].dist), 0.0f, 1.0f) : 0.0f;
	return glm::mix(P[lo].time, t1, f);
}

float NorrisTimeAtDist(float d)
{
	return GhostTimeAtDist(gDrivers[gRef], d);
}

// signed curvature (1/m, > 0 = left turn) of the centerline around point i
float CurvatureAt(int i)
{
	int n = (int)gTrack.pts.size();
	glm::vec3 a = gTrack.pts[(i - 3 + n) % n].pos, b = gTrack.pts[i].pos, c = gTrack.pts[(i + 3) % n].pos;
	glm::vec3 t0 = glm::normalize(b - a), t1 = glm::normalize(c - b);
	return glm::cross(t0, t1).y / std::max(0.5f * (glm::length(b - a) + glm::length(c - b)), 0.1f);
}

// closest point of the centerline (searched around the previous index)
struct TrackProj { int i = 0; float t = 0; float lateral = 0; float centreY = 0; float dist = 0; };
TrackProj ProjectOnTrack(const glm::vec3& p, int hint)
{
	auto& P = gTrack.pts;
	int n = (int)P.size();
	TrackProj best;
	float bestD2 = 1e30f;
	auto evalSeg = [&](int i) {
		const glm::vec3& a = P[i].pos;
		const glm::vec3& b = P[(i + 1) % n].pos;
		glm::vec2 ab(b.x - a.x, b.z - a.z), ap(p.x - a.x, p.z - a.z);
		float L2 = glm::dot(ab, ab);
		float t = L2 > 1e-6f ? glm::clamp(glm::dot(ap, ab) / L2, 0.0f, 1.0f) : 0.0f;
		glm::vec2 d = ap - ab * t;
		float d2 = glm::dot(d, d);
		if (d2 < bestD2)
		{
			bestD2 = d2;
			float L = std::sqrt(std::max(L2, 1e-6f));
			glm::vec2 right(-ab.y / L, ab.x / L);   // right of the driving direction
			best.i = i;
			best.t = t;
			best.lateral = glm::dot(d, right);
			best.centreY = glm::mix(a.y, b.y, t);
			best.dist = P[i].dist + t * L;
		}
	};
	for (int k = -30; k <= 30; k++)
		evalSeg((hint + k + n) % n);
	if (bestD2 > 40.0f * 40.0f)          // lost (far off or teleported): search everything
		for (int i = 0; i < n; i++)
			evalSeg(i);
	return best;
}

int TrackIndexAtDist(float d)
{
	float f;
	return IndexAtDist(d, f);
}

// ------------------------------------------------------------------------------------
// Pit lane geometry: pit coordinate u from the entry (0) to the exit (gPitLength). The lane runs
// parallel to the main straight on the infield side, entry after the Parabolica, exit before T1.
// ------------------------------------------------------------------------------------
float PitU(float dist) { return WrapDist(dist - gPitEntry); }

float PitOffset(float u)
{
	if (u < 0.0f || u > gPitLength) return 0.0f;
	if (!gPitProfile.empty())   // measured: lateral offset of the real cars every 5 m
	{
		float f = u / PIT_PROFILE_STEP;
		int i = std::min((int)f, (int)gPitProfile.size() - 2);
		float lat = glm::mix(gPitProfile[i], gPitProfile[i + 1], glm::clamp(f - i, 0.0f, 1.0f));
		return lat * gInfieldSide;
	}
	float in = glm::smoothstep(0.0f, PIT_RAMP, u);
	float out = 1.0f - glm::smoothstep(gPitLength - PIT_RAMP, gPitLength, u);
	return glm::mix(HALF_W - 1.0f, PIT_OFF, std::min(in, out));
}

// the real pit lane and the team boxes, measured from where the cars drove / stood in the race
void LoadPitLane()
{
	std::ifstream f("./data/race/pitlane.txt");
	std::string line, key;
	float entry = 0, length = 0, side = 1;
	std::vector<float> prof;
	std::vector<PitBox> boxes;
	while (std::getline(f, line))
	{
		if (line.empty() || line[0] == '#') continue;
		std::istringstream ss(line);
		ss >> key;
		if (key == "PIT") ss >> entry >> length >> side;
		else if (key == "PROFILE")
		{
			int n; ss >> n;
			for (int i = 0; i < n && std::getline(f, line); i++)
			{
				std::istringstream ps(line);
				float u, lat; ps >> u >> lat;
				prof.push_back(lat);
			}
		}
		else if (key == "BOXES")
		{
			int n; ss >> n;
			while ((int)boxes.size() < n && std::getline(f, line))
			{
				if (line.empty() || line[0] == '#') continue;
				std::istringstream bs(line);
				PitBox b; std::string hex;
				bs >> b.team >> hex >> b.u >> b.lat;
				unsigned long rgb = std::strtoul(hex.c_str(), nullptr, 16);
				b.color = glm::vec3(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f);
				for (auto& ch : b.team) if (ch == '_') ch = ' ';
				boxes.push_back(b);
			}
		}
	}
	if (prof.size() < 20 || boxes.empty())
	{
		for (int k = 0; k < PIT_BOXES; k++)   // no race data: the old 10 generic boxes
			gPitBoxes.push_back({ "TEAM " + std::to_string(k + 1), glm::vec3(0.32f), gPitBox0 + (k + 0.5f) * PIT_BOX_LEN, PIT_OFF + BOX_LAT });
		gMyBox = MY_BOX;
		return;
	}
	// trim the ends where the lane is still on the track (|offset| < 4.5 m)
	int i0 = 0, i1 = (int)prof.size() - 1;
	while (i0 < i1 && std::fabs(prof[i0]) < 4.5f) i0++;
	while (i1 > i0 && std::fabs(prof[i1]) < 4.5f) i1--;
	i0 = std::max(0, i0 - 4); i1 = std::min((int)prof.size() - 1, i1 + 4);
	gPitProfile.assign(prof.begin() + i0, prof.begin() + i1 + 1);
	float shift = i0 * PIT_PROFILE_STEP;
	gPitEntry = std::fmod(entry + shift, gTrack.length);
	gPitLength = (gPitProfile.size() - 1) * PIT_PROFILE_STEP;
	std::sort(boxes.begin(), boxes.end(), [](const PitBox& a, const PitBox& b) { return a.u < b.u; });
	for (auto& b : boxes) { b.u -= shift; b.lat = std::fabs(b.lat); }
	PitBox mine = { "YOU", gPlayerLivery, boxes.back().u + 21.0f, boxes.back().lat };
	boxes.push_back(mine);
	gPitBoxes = boxes;
	gMyBox = (int)gPitBoxes.size() - 1;
	// speed limit lines where the lane leaves / rejoins the track (offset 12 m)
	gPitLimit0 = 0.0f; gPitLimit1 = gPitLength;
	for (size_t i = 0; i < gPitProfile.size(); i++)
		if (std::fabs(gPitProfile[i]) > 12.0f) { gPitLimit0 = i * PIT_PROFILE_STEP; break; }
	for (size_t i = gPitProfile.size(); i-- > 0;)
		if (std::fabs(gPitProfile[i]) > 12.0f) { gPitLimit1 = i * PIT_PROFILE_STEP; break; }
	printf("Pit lane from the race data: entry at %.0f m, %.0f m long, %zu team boxes\n", gPitEntry, gPitLength, gPitBoxes.size() - 1);
}

// where you stop in your box, relative to the lane centre (towards the garages)
float BoxLat()
{
	const PitBox& b = gPitBoxes[gMyBox];
	return glm::clamp(b.lat - PitOffset(b.u), 0.0f, PIT_HALF - 1.2f);
}

glm::vec3 PitLanePos(float u, float extraLat)
{
	float d = gPitEntry + u;
	glm::vec3 r = TrackRight(TrackTangent(TrackIndexAtDist(d)));
	glm::vec3 p = TrackPosAtDist(d);
	return p + r * (gInfieldSide * (PitOffset(u) + extraLat));
}

glm::vec3 PitLaneDir(float u)
{
	glm::vec3 d = PitLanePos(u + 2.0f) - PitLanePos(u - 2.0f);
	d.y = 0.0f;
	return glm::normalize(d);
}

float MyBoxU() { return gPitBoxes.empty() ? gPitBox0 : gPitBoxes[gMyBox].u; }

void SetupPit()
{
	auto& P = gTrack.pts;
	glm::vec3 centre(0.0f);
	for (auto& p : P) centre += p.pos;
	centre /= (float)P.size();
	int i = TrackIndexAtDist(gTrack.length - 100.0f);
	gInfieldSide = glm::dot(centre - P[i].pos, TrackRight(TrackTangent(i))) > 0.0f ? 1.0f : -1.0f;
	gPitEntry = gTrack.length - 480.0f;   // after the Parabolica; the line is at u = 480
	LoadPitLane();
	// DRS detection points of the official map: before T7 (zone 2) and in the Parabolica (zone 1)
	for (auto& c : gTrack.corners)
	{
		if (c.number == 7) gDrsDetect[0] = WrapDist(P[c.index].dist - 120.0f);
		if (c.number == 11) gDrsDetect[1] = WrapDist(P[c.index].dist + 60.0f);
	}
	printf("Pit lane on the %s side of the main straight, %zu garages\n", gInfieldSide > 0 ? "right" : "left", gPitBoxes.size());
}

// pit lane ribbon, drawn with the track shader in pit mode (uv.x = metres towards the garages, uv.y = u)
void BuildPitLane()
{
	struct TV { glm::vec3 p, n; glm::vec2 uv; glm::vec3 aux; };
	const int COLS = 4;
	float offs[COLS] = { -PIT_HALF - 1.0f, -PIT_HALF, PIT_HALF, PIT_HALF + 1.0f };
	float lift[COLS] = { -0.7f, 0.08f, 0.08f, -0.7f };
	std::vector<TV> verts;
	int rings = 0;
	for (float u = 0.0f; u <= gPitLength + 0.01f; u += 3.0f, rings++)
	{
		float d = gPitEntry + u;
		float y = TrackPosAtDist(d).y;
		for (int c = 0; c < COLS; c++)
		{
			TV tv;
			tv.p = PitLanePos(u, offs[c]);
			tv.p.y = y + lift[c];
			tv.n = glm::vec3(0, 1, 0);
			tv.uv = glm::vec2(offs[c], u);
			tv.aux = glm::vec3(0.0f, 0.0f, 0.0f);
			verts.push_back(tv);
		}
	}
	std::vector<unsigned int> idx;
	for (int k = 0; k < rings - 1; k++)
		for (int c = 0; c < COLS - 1; c++)
		{
			unsigned int a = k * COLS + c, b = a + 1, c2 = (k + 1) * COLS + c, d = c2 + 1;
			idx.insert(idx.end(), { a, c2, b, b, c2, d });
		}
	gPitIndexCount = (int)idx.size();
	glGenVertexArrays(1, &gPitVAO);
	glGenBuffers(1, &gPitVBO);
	glGenBuffers(1, &gPitEBO);
	glBindVertexArray(gPitVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gPitVBO);
	glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(TV), verts.data(), GL_STATIC_DRAW);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gPitEBO);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, p));
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, n));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, uv));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(TV), (void*)offsetof(TV, aux));
	glEnableVertexAttribArray(3);
	glBindVertexArray(0);
}

static glm::vec3 CatmullRom(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u)
{
	return 0.5f * ((2.0f * p1) + (-p0 + p2) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u * u +
		(-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u * u * u);
}
static glm::vec3 CatmullRomTangent(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u)
{
	return 0.5f * ((-p0 + p2) + 2.0f * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u +
		3.0f * (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u * u);
}

// ------------------------------------------------------------------------------------
// Norris: replay of the fastest lap, synced to your lap clock (time-trial ghost).
// Position on a Catmull-Rom spline through the telemetry points -> smooth motion.
// ------------------------------------------------------------------------------------
// one driver's lap, replayed on your lap clock (time-trial ghost). Catmull-Rom through the samples.
static void UpdateGhost(Driver& D, float dt)
{
	auto& P = D.pts;
	int n = (int)P.size();
	bool moving = gLapRunning && gLapClock < D.lapTime;
	float t = moving ? gLapClock : (gLapRunning ? D.lapTime - 1e-3f : 0.0f);

	int lo = 0, hi = n - 1;
	while (lo < hi)
	{
		int mid = (lo + hi + 1) / 2;
		if (P[mid].time <= t) lo = mid; else hi = mid - 1;
	}
	int i = lo, j = (lo + 1) % n;
	float t0 = P[i].time, t1 = (j == 0) ? D.lapTime : P[j].time;
	float u = (t1 > t0) ? glm::clamp((t - t0) / (t1 - t0), 0.0f, 1.0f) : 0.0f;
	const glm::vec3& p0 = P[(i - 1 + n) % n].pos;
	const glm::vec3& p1 = P[i].pos;
	const glm::vec3& p2 = P[j].pos;
	const glm::vec3& p3 = P[(i + 2) % n].pos;

	CarState& c = D.car;
	float prevSpeed = c.speed;
	c.pos = CatmullRom(p0, p1, p2, p3, u);
	glm::vec3 tan = CatmullRomTangent(p0, p1, p2, p3, u);
	tan.y = 0.0f;                                   // the ground decides pitch / roll (suspension)
	if (glm::length(tan) > 1e-4f) c.fwd = glm::normalize(tan);
	c.speed = moving ? glm::mix(P[i].speed, P[j].speed, u) : 0.0f;
	c.throttle = moving ? glm::mix(P[i].throttle, P[j].throttle, u) : 0.0f;
	c.brake = moving ? glm::mix(P[i].brake, P[j].brake, u) : 0.0f;
	c.gear = (u < 0.5f) ? P[i].gear : P[j].gear;
	float ownDist = glm::mix(P[i].dist, (j == 0) ? D.length : P[j].dist, u);
	c.dist = ownDist * gTrack.length / D.length;
	c.index = TrackIndexAtDist(c.dist);
	c.drs = moving && P[i].drs != 0;
	c.livery = D.color;
	c.livery2 = SecondColour(D.color);
	c.code = D.code;

	float k = 1.0f - std::exp(-dt * 8.0f);
	glm::vec3 a = P[(i - 3 + n) % n].pos, b = P[i].pos, cc = P[(i + 3) % n].pos;
	glm::vec3 ta = glm::normalize(b - a), tb = glm::normalize(cc - b);
	float curv = glm::cross(ta, tb).y / std::max(0.5f * (glm::length(b - a) + glm::length(cc - b)), 0.1f);
	c.flap += ((c.drs ? 1.0f : 0.0f) - c.flap) * k;
	c.steer += (glm::clamp(std::atan(3.6f * curv), -0.4f, 0.4f) - c.steer) * k;
	c.wheelAngle += (c.speed / 3.6f) / 0.36f * dt;
	if (dt > 0)
		c.longAcc += (((c.speed - prevSpeed) / 3.6f) / dt - c.longAcc) * (1.0f - std::exp(-dt * 4.0f));
	float v = c.speed / 3.6f;
	c.pitch += (glm::clamp(-c.longAcc * 0.0035f, -0.035f, 0.035f) - c.pitch) * k;
	c.roll += (glm::clamp(v * v * curv * 0.0025f, -0.035f, 0.035f) - c.roll) * k;
	if (dt > 0) UpdateSuspension(c, dt, c.index);
}

// ------------------------------------------------------------------------------------
// Race: every car of the real 2024 Italian GP replayed from its position data (FastF1, ~4 Hz,
// Catmull-Rom in between). You start in a grid slot; the race is as long as you choose; the
// classification uses the real laps of the others at the moment the chequered flag falls.
// ------------------------------------------------------------------------------------

bool LoadRace()
{
	std::ifstream idx("./data/race/index.txt");
	std::string key;
	int year;
	if (!(idx >> key >> year >> gRaceTotalLaps) || key != "RACE") return false;
	std::string code, status;
	int grid, fin;
	while (idx >> code >> grid >> fin >> status)
	{
		RaceCar rc;
		std::ifstream f("./data/race/" + code + ".txt");
		std::string line;
		while (std::getline(f, line))
		{
			if (line.empty() || line[0] == '#') continue;
			std::istringstream ss(line);
			std::string k;
			ss >> k;
			if (k == "DRIVER")
			{
				std::string hex, num;
				ss >> rc.code >> rc.name >> rc.team >> hex >> rc.grid >> rc.finish >> rc.status >> num;
				for (auto& ch : rc.name) if (ch == '_') ch = ' ';
				unsigned long rgb = std::strtoul(hex.c_str(), nullptr, 16);
				rc.color = glm::vec3(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f);
			}
			else if (k == "LAPS")
			{
				int n; ss >> n;
				while ((int)rc.laps.size() < n && std::getline(f, line))
				{
					if (line.empty() || line[0] == '#') continue;
					std::istringstream ls(line);
					int lapNo; RaceLap L;
					ls >> lapNo >> L.end >> L.pos >> L.compound >> L.pitIn >> L.pitOut;
					rc.laps.push_back(L);
				}
			}
		}
		std::ifstream b("./data/race/" + code + ".bin", std::ios::binary | std::ios::ate);
		if (!b) continue;
		std::streamsize bytes = b.tellg();
		b.seekg(0);
		rc.s.resize((size_t)bytes / sizeof(float));
		b.read((char*)rc.s.data(), bytes);
		if (rc.s.size() < 9 * 10) continue;
		gRaceCars.push_back(rc);
	}
	std::sort(gRaceCars.begin(), gRaceCars.end(), [](const RaceCar& a, const RaceCar& b) { return a.grid < b.grid; });
	gRaceLaps = std::min(5, gRaceTotalLaps);
	printf("Race data: %zu cars, %d laps\n", gRaceCars.size(), gRaceTotalLaps);
	return !gRaceCars.empty();
}

// position of a race car at time t (Catmull-Rom through the samples)
static bool RaceSample(const RaceCar& rc, float t, glm::vec3& pos, glm::vec3& tan, float* ch)
{
	const std::vector<float>& S = rc.s;
	int n = (int)S.size() / 9;
	if (t > S[(n - 1) * 9]) return false;
	t = std::max(t, S[0]);
	int lo = 0, hi = n - 1;
	while (lo < hi)
	{
		int mid = (lo + hi + 1) / 2;
		if (S[mid * 9] <= t) lo = mid; else hi = mid - 1;
	}
	int i = lo, j = std::min(lo + 1, n - 1);
	float t0 = S[i * 9], t1 = S[j * 9];
	float u = (t1 > t0) ? glm::clamp((t - t0) / (t1 - t0), 0.0f, 1.0f) : 0.0f;
	auto P = [&](int k) { k = glm::clamp(k, 0, n - 1); return glm::vec3(S[k * 9 + 1], S[k * 9 + 2], S[k * 9 + 3]); };
	pos = CatmullRom(P(i - 1), P(i), P(j), P(j + 1), u);
	tan = CatmullRomTangent(P(i - 1), P(i), P(j), P(j + 1), u);
	for (int c = 0; c < 5; c++) ch[c] = glm::mix(S[i * 9 + 4 + c], S[j * 9 + 4 + c], u);
	return true;
}

// race distance that stays continuous over the finish line (laps * length + lap distance)
static float ContinuousRaceDist(float prev, float lapDist, float expected)
{
	float L = gTrack.length;
	float base = std::floor((expected - lapDist) / L + 0.5f) * L + lapDist;
	float best = base;
	for (float c : { base - L, base + L })
		if (std::fabs(c - expected) < std::fabs(best - expected)) best = c;
	return best;
}

static void RecordCheckpoints(std::vector<float>& cp, float raceDist, float t)
{
	int k = (int)std::floor(raceDist / 100.0f);
	while (k >= 0 && (int)cp.size() <= k) cp.push_back(t);
}

void StartRace()
{
	NewTyres(gStartCompound);
	gPunctures = 0; gPitStops = 0;
	gTel.clear(); gLapRecords.clear(); gRecLapCount = 0; gLapPitted = false; gLapFlat = false;
	gMode = MODE_RACE;
	gRacePhase = RACE_LIGHTS;
	gLightsHold = 0.3f + 1.2f * (std::rand() / (float)RAND_MAX);
	gRaceTime = -(6.0f + gLightsHold);
	gPlayerFinished = false;
	gResults.clear();
	gPlayerCp.clear();
	for (size_t i = 0; i < gRaceCars.size(); i++)
	{
		RaceCar& rc = gRaceCars[i];
		rc.replaced = (int)i == gRaceSlot;
		rc.gone = false;
		rc.cp.clear();
		rc.car = CarState();
		rc.car.code = rc.code;
		rc.car.livery = rc.color;
		rc.car.livery2 = SecondColour(rc.color);
	}
	// your grid slot: a driver's real grid position, or behind the last car
	glm::vec3 gp, tan;
	float ch[5];
	if (gRaceSlot >= 0 && gRaceSlot < (int)gRaceCars.size())
		RaceSample(gRaceCars[gRaceSlot], -3.0f, gp, tan, ch);
	else
	{
		const RaceCar& last = gRaceCars.back();
		const RaceCar& prev = gRaceCars[gRaceCars.size() >= 2 ? gRaceCars.size() - 2 : 0];
		glm::vec3 pl, pp;
		RaceSample(last, -3.0f, pl, tan, ch);
		RaceSample(prev, -3.0f, pp, tan, ch);
		TrackProj a = ProjectOnTrack(pp, 0);
		TrackProj b = ProjectOnTrack(pl, a.i);
		float d = b.dist - 16.0f + (b.dist < a.dist ? 0.0f : 0.0f) - 0.0f;
		d = WrapDist(a.dist - 16.0f);   // two slots behind the second to last car, on its side
		glm::vec3 r = TrackRight(TrackTangent(TrackIndexAtDist(d)));
		gp = TrackPosAtDist(d) + r * a.lateral;
	}
	TrackProj tp = ProjectOnTrack(gp, 0);
	ResetPlayer(tp.dist);
	gPlayer.pos.x = gp.x;
	gPlayer.pos.z = gp.z;
	gPlayer.index = tp.i;
	gPlayer.dist = tp.dist;
	gPlayer.suspInit = false;
	// at Monza the grid is past the timing line: lap 1 runs from the lights to the first crossing
	gPlayerRaceDist = tp.dist < gTrack.length * 0.5f ? tp.dist : tp.dist - gTrack.length;
	gLapCount = 0; gPrevLapCount = 0;
	gLapRunning = true; gLapClock = 0.0f; gCheckpoint = false;
	gLastLap = 0.0f; gBestLap = 0.0f; gMySector = 0; gMyTrap = 0.0f;
	ClearDebris();
	// chequered flag: when the first real car completes the chosen number of laps
	gFlagTime = 1e9f;
	for (auto& rc : gRaceCars)
		if (!rc.replaced && (int)rc.laps.size() >= gRaceLaps)
			gFlagTime = std::min(gFlagTime, rc.laps[gRaceLaps - 1].end);
	gCamOnNorris = false;
	gCamMode = CAM_CHASE;
	gChaseInit = false;
	printf("Race: %d laps, you start %s\n", gRaceLaps,
		gRaceSlot >= 0 ? ("from P" + std::to_string(gRaceCars[gRaceSlot].grid) + " (" + gRaceCars[gRaceSlot].code + ")").c_str() : "from the back of the grid");
}

void StartQuali()
{
	NewTyres(gStartCompound);
	gPunctures = 0; gPitStops = 0;
	gTel.clear(); gLapRecords.clear(); gRecLapCount = 0; gLapPitted = false; gLapFlat = false;
	gMode = MODE_QUALI;
	ResetPlayer(gTrack.length - 250.0f);
	gLapRunning = false; gLapClock = 0.0f; gCheckpoint = false;
	gLapCount = 0; gLastLap = 0.0f; gBestLap = 0.0f; gDelta = 0.0f;
	ClearDebris();
	gCamOnNorris = false;
	gChaseInit = false;
}

// final classification at the chequered flag: laps completed, then time
static void BuildResults()
{
	gResults.clear();
	for (auto& rc : gRaceCars)
	{
		if (rc.replaced) continue;
		ResultRow r{ rc.code, rc.color, 0, 0.0f, false, false };
		int k = -1;
		for (size_t i = 0; i < rc.laps.size(); i++)
			if (rc.laps[i].end >= gFlagTime - 1e-3f && rc.laps[i].end > 0.0f) { k = (int)i; break; }
		if (k >= 0) { r.laps = k + 1; r.time = rc.laps[k].end; }
		else { r.laps = (int)rc.laps.size(); r.time = rc.laps.empty() ? 1e9f : rc.laps.back().end; r.dnf = true; }
		gResults.push_back(r);
	}
	gResults.push_back({ "YOU", gPlayerLivery, gPlayerFinishLaps, gPlayerFinishTime, false, true });
	std::sort(gResults.begin(), gResults.end(), [](const ResultRow& a, const ResultRow& b) {
		if (a.dnf != b.dnf) return !a.dnf;
		if (a.laps != b.laps) return a.laps > b.laps;
		return a.time < b.time;
	});
	for (size_t i = 0; i < gResults.size(); i++)
		if (gResults[i].you) printf("Race finished: P%zu of %zu\n", i + 1, gResults.size());
}

void UpdateRace(float dt)
{
	gRaceTime += dt;
	if (gRacePhase == RACE_LIGHTS && gRaceTime >= 0.0f) gRacePhase = RACE_RUNNING;
	float t = gRaceTime;
	float L = gTrack.length;
	for (auto& rc : gRaceCars)
	{
		if (rc.replaced) continue;
		CarState& c = rc.car;
		glm::vec3 pos, tan;
		float ch[5];
		if (!RaceSample(rc, t, pos, tan, ch)) { rc.gone = true; continue; }
		rc.gone = false;
		float prevSpeed = c.speed;
		glm::vec3 prevFwd = c.fwd;
		c.pos = pos;
		tan.y = 0.0f;
		if (glm::length(tan) > 1e-3f) c.fwd = glm::normalize(tan);
		c.speed = ch[0];
		c.throttle = ch[1];
		c.brake = ch[2] > 0.5f ? 1.0f : 0.0f;
		c.gear = (int)(ch[3] + 0.5f);
		c.drs = ch[4] > 0.5f;
		TrackProj tp = ProjectOnTrack(c.pos, c.index);
		c.index = tp.i;
		c.dist = tp.dist;
		float v = c.speed / 3.6f;
		float k = 1.0f - std::exp(-dt * 8.0f);
		c.flap += ((c.drs ? 1.0f : 0.0f) - c.flap) * k;
		c.wheelAngle += v / 0.36f * dt;
		if (dt > 0.0f)
		{
			float yawRate = glm::cross(prevFwd, c.fwd).y / dt;
			c.steer += (glm::clamp(std::atan(3.6f * yawRate / std::max(v, 3.0f)), -0.4f, 0.4f) - c.steer) * k;
			c.longAcc += (((c.speed - prevSpeed) / 3.6f) / dt - c.longAcc) * (1.0f - std::exp(-dt * 4.0f));
			c.pitch += (glm::clamp(-c.longAcc * 0.0035f, -0.035f, 0.035f) - c.pitch) * k;
			c.roll += (glm::clamp(v * yawRate * 0.0025f, -0.035f, 0.035f) - c.roll) * k;
			UpdateSuspension(c, dt, c.index);
		}
		// race distance and pit lane
		int done = 0;
		while (done < (int)rc.laps.size() && rc.laps[done].end > 0.0f && rc.laps[done].end <= t) done++;
		float expected = (rc.cp.empty() ? (tp.dist > L * 0.5f ? tp.dist - L : tp.dist) : rc.raceDist + v * dt);
		rc.raceDist = (t < 1.0f && done == 0) ? (tp.dist > L * 0.5f ? tp.dist - L : tp.dist) : ContinuousRaceDist(rc.raceDist, tp.dist, expected);
		if (t > 0.0f) RecordCheckpoints(rc.cp, rc.raceDist, t);
		float pu = PitU(tp.dist);
		rc.inPit = pu <= gPitLength && std::fabs(gInfieldSide * tp.lateral - PitOffset(pu)) < PIT_HALF + 1.0f && PitOffset(pu) > 10.0f;
	}

	// you
	if (gRacePhase != RACE_LIGHTS)
	{
		gPlayerRaceDist = ContinuousRaceDist(gPlayerRaceDist, gPlayer.dist, gPlayerRaceDist + gPhys.v * dt);
		RecordCheckpoints(gPlayerCp, gPlayerRaceDist, t);
	}
	// laps: the first time you cross the line after the start is not a lap (the grid is behind it)
	if (!gPlayerFinished && gLapCount != gPrevLapCount)
	{
		gPrevLapCount = gLapCount;
		if (gLapCount >= gRaceLaps && gRaceTime < gFlagTime) gFlagTime = gRaceTime;   // you win: the flag falls for you
		if (gRaceTime >= gFlagTime - 1e-3f)
		{
			gPlayerFinished = true;
			gPlayerFinishTime = gRaceTime;
			gPlayerFinishLaps = gLapCount;
			gRacePhase = RACE_FINISHED;
			BuildResults();
		}
	}
}

void UpdateNorris(float dt)
{
	for (size_t k = 0; k < gDrivers.size(); k++)
		if (gDrivers[k].active || (int)k == gRef)
			UpdateGhost(gDrivers[k], dt);
	gNorris = gDrivers[gRef].car;
}

// ------------------------------------------------------------------------------------
// Your car: simple F1-like vehicle model
//   - power limited thrust (~950 W/kg) capped by traction, aero drag (less with DRS open)
//   - braking that gets stronger with speed (downforce), up to ~5 g
//   - lateral grip that grows with speed, speed-sensitive keyboard steering,
//     understeer + scrub when you ask for more than the tyres can give
//   - grass / gravel: less grip, more drag
// ------------------------------------------------------------------------------------
const float WHEELBASE = 3.6f;
static float GripAt(float v) { return std::min(18.0f + 0.0055f * v * v, 55.0f); }   // m/s^2
static float MaxSteer(float v)
{
	if (v < 1.0f) return 0.38f;
	return std::min(0.38f, std::atan(WHEELBASE * GripAt(v) * 1.15f / (v * v)));
}

void ResetPlayer(float dist)
{
	float f;
	int i = IndexAtDist(dist, f);
	glm::vec3 t = TrackTangent(i);
	gPhys = PlayerPhysics();
	gPhys.yaw = std::atan2(t.z, t.x);
	glm::vec3 p = TrackPosAtDist(dist);
	gPhys.y = p.y + 0.05f;
	gPlayer = CarState();
	gPlayer.player = true;
	gPlayer.livery = gPlayerLivery;
	gPlayer.livery2 = gPlayerLivery2;
	gPlayer.code = "YOU";
	gPitState = PIT_NONE;
	gCrewBlend = 0.0f;
	gPlayer.pos = glm::vec3(p.x, gPhys.y, p.z);
	gPlayer.fwd = glm::vec3(std::cos(gPhys.yaw), 0, std::sin(gPhys.yaw));
	gPlayer.index = i;
	gPlayer.dist = WrapDist(dist);
	gChaseInit = false;
}

// pure pursuit steering + Norris's speed profile with a braking envelope (used by --autoshot / --simlap)
static void Autopilot(float& thr, float& brk, float& steer)
{
	float v = std::max(gPhys.v, 0.0f);
	float look = 10.0f + v * 0.45f;
	glm::vec3 target = TrackPosAtDist(gPlayer.dist + look);
	if (gAutoLatOffset != 0.0f)
		target += TrackRight(TrackTangent(TrackIndexAtDist(gPlayer.dist + look))) * gAutoLatOffset;
	if (gAutoPit && PitU(gPlayer.dist + look) <= gPitLength && PitU(gPlayer.dist) < gPitLength + 200.0f)
		target = PitLanePos(PitU(gPlayer.dist + look));
	glm::vec3 fwd(std::cos(gPhys.yaw), 0, std::sin(gPhys.yaw));
	glm::vec3 left(fwd.z, 0, -fwd.x);
	glm::vec3 d = target - gPlayer.pos;
	float alpha = std::atan2(glm::dot(d, left), glm::dot(d, fwd));
	float steerAngle = std::atan(2.0f * WHEELBASE * std::sin(alpha) / look);
	steer = glm::clamp(steerAngle / MaxSteer(v), -1.0f, 1.0f);

	float vt = 1e9f;
	for (float s = 0; s <= 300.0f; s += 10.0f)
	{
		float vn = NorrisSpeedAtDist(gPlayer.dist + s) / 3.6f * 0.9f;
		float pu = PitU(gPlayer.dist + s);
		if (gAutoPit && pu <= gPitLength)
			vn = std::min(vn, pu >= gPitLimit0 - 10.0f ? PIT_SPEED * 0.95f : 42.0f);
		vt = std::min(vt, std::sqrt(vn * vn + 2.0f * 20.0f * s));
	}
	if (v < vt - 0.5f) { thr = 1.0f; brk = 0.0f; }
	else if (v > vt + 1.5f) { thr = 0.0f; brk = glm::clamp((v - vt) / 6.0f, 0.2f, 1.0f); }
	else { thr = 0.35f; brk = 0.0f; }
}

void ReadDriverInput(const Uint8* keys, float dt)
{
	float thr = 0, brk = 0, steer = 0;
	if (gAutopilot || !keys)
		Autopilot(thr, brk, steer);
	else
	{
		thr = keys[SDL_SCANCODE_W] ? 1.0f : 0.0f;
		brk = keys[SDL_SCANCODE_S] ? 1.0f : 0.0f;
		steer = (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f);
	}
	// keyboard keys are on/off: ramp them like a pedal stroke / steering wheel
	float kp = 1.0f - std::exp(-dt * 12.0f);
	gPhys.throttleIn += (thr - gPhys.throttleIn) * kp;
	gPhys.brakeIn += (brk - gPhys.brakeIn) * kp;
	float ks = 1.0f - std::exp(-dt * (steer == 0.0f ? 9.0f : 5.0f));   // returns to centre faster
	gPhys.steerIn += (steer - gPhys.steerIn) * ks;
}

// ------------------------------------------------------------------------------------
// Tyres. Each tyre loses tread with distance, more under load (the outside tyres in a corner,
// the fronts under braking, the rears under power), much more when sliding (understeer scrub,
// wheelspin, locking), on kerbs and on grass. Grip falls slowly at first and fast at the end;
// below 10 % a tyre can puncture.
// ------------------------------------------------------------------------------------
void NewTyres(int compound)
{
	gTyres = TyreSet();
	gTyres.compound = compound;
}

// grip factor of one tyre from its condition (1 new .. 0 worn out)
static float TyreGrip(float c, bool flat)
{
	if (flat) return 0.35f;
	float f = c > 0.5f ? 1.0f : (c > 0.15f ? 0.86f + 0.14f * (c - 0.15f) / 0.35f : 0.62f + 0.24f * c / 0.15f);
	return f * kCompoundGrip[gTyres.compound];
}

static void TyreFactors()
{
	float g[4];
	for (int w = 0; w < 4; w++) g[w] = TyreGrip(gTyres.cond[w], gTyres.flat[w]);
	gTyreFront = 0.5f * (g[0] + g[1]);
	gTyreRear = 0.5f * (g[2] + g[3]);
	gTyreAvg = 0.5f * (gTyreFront + gTyreRear);
}

static void WearTyres(float h, float v, float latA, float longA, float scrub, bool offTrack, bool kerb, float throttle, float brake)
{
	const float G = 9.81f;
	float dist = std::fabs(v) * h;
	gTyres.km += dist / 1000.0f;
	float spin = (throttle > 0.8f && std::fabs(v) < 25.0f) ? 1.5f : 0.0f;    // wheelspin out of slow corners
	float lock = (brake > 0.9f && std::fabs(v) < 30.0f && std::fabs(v) > 2.0f) ? 2.0f : 0.0f;
	for (int w = 0; w < 4; w++)
	{
		bool front = w < 2, right = (w == 0 || w == 2);
		bool outside = (latA > 0.0f) == right;        // left turn -> right tyres on the outside
		float load = 1.0f + std::fabs(latA) / G * (outside ? 0.55f : 0.15f)
			+ (longA < 0.0f ? (front ? 0.5f : 0.15f) * -longA / G : (front ? 0.05f : 0.4f) * longA / G);
		float slide = std::min(scrub * 0.03f, 1.0f) + (offTrack ? 1.0f : 0.0f) + (kerb ? 0.3f : 0.0f) + (front ? lock : spin) * 0.5f;
		float rate = kCompoundWear[gTyres.compound] / 100.0f * load * (1.0f + slide) * gTyreWearMul;   // per km
		gTyres.cond[w] = std::max(0.0f, gTyres.cond[w] - rate * dist / 1000.0f);
		// puncture: the chance grows as the tread goes (per second, only when moving)
		if (!gTyres.flat[w] && gTyres.cond[w] < 0.05f && std::fabs(v) > 5.0f)   // only when the tread is (almost) gone
		{
			float perSecond = 0.02f + 0.3f * (0.05f - gTyres.cond[w]) / 0.05f;
			if ((float)std::rand() / RAND_MAX < perSecond * h)
			{
				gTyres.flat[w] = true;
				gPunctures++;
				gLapFlat = true;
				const char* names[4] = { "front right", "front left", "rear right", "rear left" };
				printf("PUNCTURE: %s tyre\n", names[w]);
			}
		}
	}
}

// pit crew has the car: drive into the box, stand during the service, release into the pit lane
static void PitDrive(float h, float& v, glm::vec3& fwd)
{
	PlayerPhysics& S = gPhys;
	CarState& c = gPlayer;
	float box = MyBoxU();
	float lat = BoxLat();
	if (gPitState == PIT_STOPPING)
	{
		float rem = box - gPitU;
		v = std::min(v, std::sqrt(2.0f * 7.0f * std::max(rem, 0.0f)));
		v = std::max(v, std::min(2.5f, rem * 2.0f));   // creep the last metres
		gPitU += v * h;
		lat = glm::mix(gPitLat0, BoxLat(), glm::smoothstep(gPitStartU, box, gPitU));
		if (gPitU >= box - 0.01f)
		{
			gPitU = box;
			v = 0.0f;
			gPitState = PIT_SERVICE;
			gPitTimer = 0.0f;
		}
	}
	else if (gPitState == PIT_SERVICE)
	{
		v = 0.0f;
		gPitTimer += h;
		if (gPitTimer >= PIT_SERVICE_TIME)
		{
			gLastStop = gPitTimer;
			NewTyres(gNextCompound);
			gPitStops++;
			gLapPitted = true;
			printf("Pit stop: %.2f s stationary, 4 new tyres\n", gLastStop);
			gPitState = PIT_RELEASE;
			gPitTimer = 0.0f;
		}
	}
	else   // PIT_RELEASE
	{
		v = std::min(v + 7.0f * h, PIT_SPEED);
		gPitU += v * h;
		lat = glm::mix(BoxLat(), 0.0f, glm::smoothstep(box, box + 25.0f, gPitU));
		gPitTimer += h;
		if (gPitU > box + 30.0f) gPitState = PIT_NONE;   // you drive again (the limiter stays on)
	}
	glm::vec3 p = PitLanePos(gPitU, lat);
	glm::vec3 dir = PitLaneDir(gPitU);
	c.pos.x = p.x;
	c.pos.z = p.z;
	S.yaw = std::atan2(dir.z, dir.x);
	S.steer = 0.0f;
	fwd = glm::vec3(std::cos(S.yaw), 0, std::sin(S.yaw));
}

// wheel change: jacks up, wheels off, new wheels on, jacks down (times in s of the stop)
static void UpdatePitAnimation()
{
	CarState& c = gPlayer;
	c.lift = 0.0f;
	for (auto& w : c.wheelOff) w = glm::vec2(0.0f);
	c.extraWheels = false;
	if (gPitState != PIT_SERVICE) return;
	float t = gPitTimer;
	c.lift = 0.09f * glm::smoothstep(0.0f, 0.3f, t) * (1.0f - glm::smoothstep(1.75f, 2.05f, t));
	glm::vec2 held(1.0f, 0.45f);        // new wheel in the hands of the "tyre on" man
	glm::vec2 off(0.55f, 0.0f);         // old wheel pulled off the hub
	glm::vec2 away(1.35f, -0.5f);       // old wheel with the "tyre off" man
	glm::vec2 a(0.0f), e(0.0f);
	if (t < 0.35f)      { a = glm::vec2(0.0f); e = held; }
	else if (t < 0.75f) { a = glm::mix(glm::vec2(0.0f), off, glm::smoothstep(0.35f, 0.75f, t)); e = held; }
	else if (t < 0.95f) { a = held; e = glm::mix(off, away, glm::smoothstep(0.75f, 0.95f, t)); }
	else if (t < 1.45f) { a = glm::mix(held, glm::vec2(0.0f), glm::smoothstep(0.95f, 1.45f, t)); e = away; }
	else                { a = glm::vec2(0.0f); e = away; }
	for (auto& w : c.wheelOff) w = a;
	c.extraWheels = true;
	c.extraOff = e;
}

void StepPlayer(float h)
{
	if (h <= 1e-6f) return;   // a zero frame time would divide by zero (NaN -> invisible car)
	gSimClock += h;
	TyreFactors();
	PlayerPhysics& S = gPhys;
	CarState& c = gPlayer;

	// --- where are we on the circuit / in the pit lane ---
	TrackProj tp = ProjectOnTrack(c.pos, c.index);
	float absLat = std::fabs(tp.lateral);
	float pu = PitU(tp.dist);
	bool inPitRange = pu <= gPitLength;
	float pitOff = inPitRange ? PitOffset(pu) : 0.0f;
	float pitLat = gInfieldSide * tp.lateral;                 // + towards the garages
	bool onPitLane = inPitRange && std::fabs(pitLat - pitOff) < PIT_HALF + 0.6f;
	gPitLimiter = onPitLane && pu > gPitLimit0 && pu < gPitLimit1;
	bool pitControlled = gPitState != PIT_NONE;

	float v = S.v;
	float prevV = v;
	float latA = 0.0f;
	glm::vec3 fwd;
	if (pitControlled)
	{
		PitDrive(h, v, fwd);
		S.v = v;
		S.offTrack = false;
		c.drs = false;
	}
	else
	{
		float surfaceGrip = 1.0f, surfaceDrag = 0.0f;
		S.offTrack = false;
		if (onPitLane) {}                               // pit lane asphalt
		else if (absLat > HALF_W + KERB_W + APRON_W)     // grass / gravel
		{
			surfaceGrip = 0.5f;
			surfaceDrag = 3.0f + 0.0015f * S.v * S.v;
			S.offTrack = true;
		}
		else if (absLat > HALF_W + KERB_W + 0.3f)
		{
			if (gTrack.pts[tp.i].curb) { surfaceGrip = 0.85f; surfaceDrag = 0.8f; }
			else { surfaceGrip = 0.6f; surfaceDrag = 2.0f + 0.001f * S.v * S.v; S.offTrack = true; }   // grass verge
		}
		S.lateral = tp.lateral;

		// --- DRS: in a DRS zone, opens at full throttle, closes when you brake ---
		bool inZone = false;
		for (auto& z : gTrack.drsZones)
			if (tp.dist >= z.x && tp.dist <= z.y) inZone = true;
		if (!inZone || S.brakeIn > 0.05f || onPitLane) c.drs = false;
		else if (S.throttleIn > 0.95f) c.drs = true;

		// --- longitudinal ---
		if (S.reverse)
		{
			float a = -S.brakeIn * 4.0f + S.throttleIn * 12.0f + 0.5f;
			v += a * h;
			if (v >= 0.0f) { v = 0.0f; S.reverse = false; }
			v = std::max(v, -7.0f);
		}
		else
		{
			float thrust = S.throttleIn * std::min(12.0f * gTyreRear, 950.0f / std::max(v, 1.0f));   // traction from the rear tyres
			if (gPitLimiter && v >= PIT_SPEED) thrust = 0.0f;           // pit speed limiter
			float drag = (c.drs ? 0.00093f : 0.00105f) * v * v;
			float brake = S.brakeIn * std::min(14.0f + 0.0035f * v * v, 52.0f) * gTyreAvg;
			int flats = 0;
			for (int w = 0; w < 4; w++) flats += gTyres.flat[w] ? 1 : 0;
			float flatDrag = flats * (2.5f + 0.0012f * v * v);   // a flat tyre: rim and rubber drag
			float engineBrake = (S.throttleIn < 0.05f) ? 0.8f : 0.0f;
			float a = thrust - drag - 0.15f - surfaceDrag - brake - engineBrake - flatDrag;
			v += a * h;
			if (gPitLimiter && v > PIT_SPEED) v = std::max(PIT_SPEED, v - 25.0f * h);
			if (v < 0.0f) v = 0.0f;
			if (v < 0.3f && S.brakeIn > 0.9f && S.throttleIn < 0.05f) S.reverseTimer += h; else S.reverseTimer = 0.0f;
			if (S.reverseTimer > 0.4f) S.reverse = true;
		}

		// --- steering (bicycle model) with a grip limit ---
		float av = std::fabs(v);
		float grip = GripAt(av) * surfaceGrip * std::min(gTyreFront, gTyreRear * 1.05f);
		float target = S.steerIn * MaxSteer(av);
		float steerRate = 9.0f * glm::mix(0.5f, 1.0f, glm::clamp((gTyreFront - 0.6f) / 0.4f, 0.0f, 1.0f));   // worn fronts: lazy steering
		S.steer += (target - S.steer) * (1.0f - std::exp(-h * steerRate));
		float scrub = 0.0f;
		float yawRate = v * std::tan(S.steer) / WHEELBASE;   // > 0 = turning left
		latA = v * yawRate;
		if (std::fabs(latA) > grip)
		{
			float excess = std::fabs(latA) - grip;
			scrub = excess;
			yawRate *= grip / std::fabs(latA);                // understeer
			latA = (latA > 0 ? 1.0f : -1.0f) * grip;
			v -= (v > 0 ? 1.0f : -1.0f) * std::min(excess * 0.25f, av) * h;   // tyre scrub
		}
		S.yaw -= yawRate * h;     // yaw grows clockwise seen from above -> a left turn decreases it
		// worn rears: the car gets nervous (small yaw wobble growing with speed)
		float rearWear = glm::clamp((0.95f - gTyreRear) / 0.35f, 0.0f, 1.0f);
		if (rearWear > 0.0f && av > 10.0f)
			S.yaw += rearWear * 0.25f * (std::sin(gSimClock * 7.3f) * std::sin(gSimClock * 2.9f)) * (av / 80.0f) * h;
		// a flat tyre pulls the car to its side
		for (int w = 0; w < 4; w++)
			if (gTyres.flat[w] && av > 3.0f)
				S.yaw += ((w == 0 || w == 2) ? 1.0f : -1.0f) * 0.06f * std::min(av / 40.0f, 1.0f) * h;
		bool onKerb = absLat > HALF_W && absLat < HALF_W + KERB_W && gTrack.pts[tp.i].curb;
		WearTyres(h, v, latA, S.longAcc, scrub, S.offTrack, onKerb, S.throttleIn, S.brakeIn);
		S.v = v;

		fwd = glm::vec3(std::cos(S.yaw), 0, std::sin(S.yaw));
		c.pos.x += fwd.x * v * h;
		c.pos.z += fwd.z * v * h;
		float half = gTrack.terSize * 0.5f - 5.0f;
		float cxm = gTrack.terMinX + gTrack.terSize * 0.5f, czm = gTrack.terMinZ + gTrack.terSize * 0.5f;
		c.pos.x = glm::clamp(c.pos.x, cxm - half, cxm + half);
		c.pos.z = glm::clamp(c.pos.z, czm - half, czm + half);

		// --- your pit box: once you roll into the box area the crew takes over ---
		float box = MyBoxU();
		if (onPitLane && pu > box - 45.0f && pu < box - 3.0f && v > 0.5f && v < PIT_SPEED + 3.0f)
		{
			gPitState = PIT_STOPPING;
			gPitU = pu;
			gPitStartU = pu;
			gPitLat0 = pitLat - pitOff;
			printf("Box, box: the crew takes the car\n");
		}
	}

	// --- after the move: walls, ride height ---
	tp = ProjectOnTrack(c.pos, tp.i);
	absLat = std::fabs(tp.lateral);
	pu = PitU(tp.dist);
	inPitRange = pu <= gPitLength;
	pitOff = inPitRange ? PitOffset(pu) : 0.0f;
	pitLat = gInfieldSide * tp.lateral;
	onPitLane = pitControlled || (inPitRange && std::fabs(pitLat - pitOff) < PIT_HALF + 0.6f);
	glm::vec3 rr = TrackRight(TrackTangent(tp.i));
	if (!pitControlled && gMode == MODE_RACE)
	{
		// the replayed cars do not react, but you cannot drive through them: push out, lose speed
		for (auto& rc : gRaceCars)
		{
			if (rc.replaced || rc.gone) continue;
			glm::vec3 d = c.pos - rc.car.pos;
			d.y = 0.0f;
			if (glm::dot(d, d) > 49.0f) continue;
			glm::vec3 fo = glm::normalize(glm::vec3(rc.car.fwd.x, 0, rc.car.fwd.z));
			glm::vec3 ro = glm::normalize(glm::cross(fo, glm::vec3(0, 1, 0)));
			float lz = glm::dot(d, fo), lx = glm::dot(d, ro);
			const float halfL = 5.4f, halfW = 1.95f;   // two cars touch when their centres are this close
			if (std::fabs(lz) < halfL && std::fabs(lx) < halfW)
			{
				float px = halfW - std::fabs(lx), pz = halfL - std::fabs(lz);
				if (px < pz) c.pos += ro * (lx >= 0.0f ? px : -px);
				else
				{
					c.pos += fo * (lz >= 0.0f ? pz : -pz);
					float vo = rc.car.speed / 3.6f;
					if (lz < 0.0f && S.v > vo) S.v = vo * 0.97f;   // you ran into the back of it
				}
				S.v *= 0.985f;
			}
		}
	}
	if (!pitControlled)
	{
		// barriers: push the car back, scrub speed on impact and turn it along the wall
		int sideIdx = tp.lateral >= 0.0f ? 0 : 1;
		float wall = gBarrierOff[sideIdx].empty() ? 0.0f : gBarrierOff[sideIdx][tp.i];
		bool contact = wall > 0.0f && absLat > wall - 1.1f;
		if (contact)
		{
			float push = absLat - (wall - 1.1f);
			c.pos -= rr * (tp.lateral >= 0.0f ? push : -push);
			if (!S.wallContact)
			{
				S.v *= 0.55f;
				glm::vec3 t = TrackTangent(tp.i);
				float wallYaw = std::atan2(t.z, t.x);
				float dy = std::remainder(wallYaw - S.yaw, glm::two_pi<float>());
				if (std::fabs(dy) > glm::half_pi<float>()) dy = std::remainder(dy + glm::pi<float>(), glm::two_pi<float>());
				S.yaw += dy * 0.6f;
			}
			S.v -= S.v * 1.5f * h;
			absLat = wall - 1.1f;
		}
		// pit wall (between track and pit lane) and the garage wall
		if (inPitRange && pitOff > 15.0f)
		{
			float wallLat = pitOff - PIT_HALF - 1.5f;
			bool sideNow = pitLat > wallLat;
			if (S.pitSideValid && sideNow != S.pitSidePrev)
			{
				float targetLat = wallLat + (S.pitSidePrev ? 0.8f : -0.8f);
				c.pos += rr * (gInfieldSide * (targetLat - pitLat));
				S.v *= 0.5f;
				sideNow = S.pitSidePrev;
			}
			float garage = pitOff + PIT_HALF + 0.8f;
			if (pitLat > garage)
			{
				c.pos += rr * (gInfieldSide * (garage - pitLat));
				S.v *= 0.5f;
			}
			S.pitSidePrev = sideNow;
			S.pitSideValid = true;
		}
		else
			S.pitSideValid = false;
		contact = contact || false;
		S.wallContact = contact;
	}
	// ride height and attitude from the 4 wheel contact points
	c.fwd = fwd;
	c.speed = std::fabs(v) * 3.6f;
	UpdateSuspension(c, h, tp.i);   // (c.dist is still last step's: the lap timing below needs it)

	// --- lap timing, sectors, speed trap ---
	float prevDist = c.dist;
	if (gLapRunning) gLapClock += h;
	if (tp.dist > gTrack.length * 0.4f && tp.dist < gTrack.length * 0.6f) gCheckpoint = true;
	bool crossedForward = prevDist > gTrack.length - 150.0f && tp.dist < 150.0f && v > 0.0f;
	bool crossedBackward = prevDist < 150.0f && tp.dist > gTrack.length - 150.0f;
	if (crossedForward)
	{
		if (gLapRunning && gCheckpoint)
		{
			gLastLap = gLapClock;
			if (gBestLap <= 0.0f || gLastLap < gBestLap) gBestLap = gLastLap;
			gLapCount++;
			if (gMySector == 2)
			{
				gMySectorTimes[0] = gMySplit[0];
				gMySectorTimes[1] = gMySplit[1] - gMySplit[0];
				gMySectorTimes[2] = gLastLap - gMySplit[1];
			}
			printf("Lap %d: %.3f s (Norris %.3f s, %+.3f)\n", gLapCount, gLastLap, gTrack.lapTime, gLastLap - gTrack.lapTime);
		}
		gLapRunning = true;
		gLapClock = 0.0f;
		gCheckpoint = false;
		gMySector = 0;
	}
	if (crossedBackward) gCheckpoint = false;
	if (gLapRunning)
	{
		gDelta = gLapClock - NorrisTimeAtDist(tp.dist);
		for (int k = 0; k < 2; k++)
			if (gMySector == k && prevDist < gTrack.sectorDist[k] && tp.dist >= gTrack.sectorDist[k] && tp.dist < gTrack.sectorDist[k] + 100.0f)
			{
				gMySplit[k] = gLapClock;
				gMySector = k + 1;
			}
		if (gTrack.trapDist > 0.0f && prevDist < gTrack.trapDist && tp.dist >= gTrack.trapDist && tp.dist < gTrack.trapDist + 100.0f)
			gMyTrap = std::fabs(v) * 3.6f;
	}

	// --- state for drawing / HUD ---
	S.longAcc += (((v - prevV) / h) - S.longAcc) * (1.0f - std::exp(-h * 4.0f));
	S.latAcc = latA;
	c.fwd = fwd;
	c.index = tp.i;
	c.dist = tp.dist;
	c.speed = std::fabs(v) * 3.6f;
	c.throttle = pitControlled ? 0.0f : S.throttleIn * 100.0f;
	c.brake = pitControlled ? 0.0f : S.brakeIn;
	static const float upshift[8] = { 0, 85, 125, 160, 195, 230, 265, 300 };
	int g = 1;
	for (int k = 1; k < 8; k++) if (c.speed > upshift[k]) g = k + 1;
	c.gear = S.reverse ? 0 : g;
	c.steer = S.steer;
	c.wheelAngle += v / 0.36f * h;
	float k = 1.0f - std::exp(-h * 8.0f);
	c.flap += ((c.drs ? 1.0f : 0.0f) - c.flap) * k;
	c.pitch += (glm::clamp(-S.longAcc * 0.0035f, -0.04f, 0.04f) - c.pitch) * k;
	c.roll += (glm::clamp(latA * 0.0025f, -0.04f, 0.04f) - c.roll) * k;
	for (int w = 0; w < 4; w++) c.flat[w] = gTyres.flat[w];

	// pit crew: walks to the car when it comes in, back to the garage after the release
	bool crewOut = gPitState == PIT_STOPPING || gPitState == PIT_SERVICE || (gPitState == PIT_RELEASE && gPitU < MyBoxU() + 6.0f);
	gCrewBlend += ((crewOut ? 1.0f : 0.0f) - gCrewBlend) * (1.0f - std::exp(-h * 3.5f));
	UpdatePitAnimation();
}

// one lap with the autopilot, no rendering (--simlap)
void SimulateLap()
{
	const float h = 1.0f / 240.0f;
	float t = 0.0f, vmax = 0.0f, offT = 0.0f;
	int laps0 = gLapCount;
	gAutopilot = true;
	while (t < 400.0f && gLapCount < laps0 + 1)
	{
		ReadDriverInput(nullptr, h);
		StepPlayer(h);
		UpdateNorris(h);
		t += h;
		vmax = std::max(vmax, gPlayer.speed);
		if (gPhys.offTrack) offT += h;
		if (std::fmod(t, 10.0f) < h)
			printf("  t=%5.1f  dist %6.0f m  %5.1f km/h  lateral %+5.1f m  lap clock %6.2f  delta %+6.2f\n",
				t, gPlayer.dist, gPlayer.speed, gPhys.lateral, gLapClock, gDelta);
	}
	printf("SIMLAP tyres (%s): FR %.1f%% FL %.1f%% RR %.1f%% RL %.1f%% left after %.2f km\n", kCompoundName[gTyres.compound], gTyres.cond[0] * 100, gTyres.cond[1] * 100, gTyres.cond[2] * 100, gTyres.cond[3] * 100, gTyres.km);
	printf("SIMLAP: lap %.3f s (Norris %.3f s), top speed %.1f km/h, off track %.1f s, %s\n",
		gLastLap, gTrack.lapTime, vmax, offT, gLapCount > laps0 ? "lap completed" : "NOT completed");
}

glm::mat4 CarMatrix(const CarState& c, float scale)
{
	glm::vec3 f = c.fwd;
	glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0, 1, 0)));
	glm::vec3 u = glm::normalize(glm::cross(r, f));
	glm::mat4 M(1.0f);
	M[0] = glm::vec4(-r, 0);   // local +x (left), keeps a right-handed basis
	M[1] = glm::vec4(u, 0);    // local +y up
	M[2] = glm::vec4(f, 0);    // local +z forward
	M[3] = glm::vec4(c.pos + u * c.lift, 1);   // origin = ground under the mid wheelbase
	// body pitch (braking -> nose down) and roll (towards the outside of the turn)
	M = M * glm::rotate(glm::mat4(1), c.pitch + c.gPitch, glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1), c.roll + c.gRoll, glm::vec3(0, 0, 1));
	return M * glm::scale(glm::mat4(1), glm::vec3(scale));
}

// hierarchical model: car -> body parts, car -> wheel (translate) -> spin (rotate) -> size
void DrawCar(const CarState& c, float scale)
{
	glm::mat4 car = CarMatrix(c, scale);
	glm::vec3 papaya = c.livery, black(0.06f), carbon(0.12f), blue(0.1f, 0.35f, 0.9f);
	struct Part { glm::vec3 off, size, color; };
	Part parts[] = {
		{ { 0.0f, 0.42f,  0.0f }, { 0.85f, 0.45f, 3.4f }, papaya },  // monocoque
		{ { 0.0f, 0.36f,  2.4f }, { 0.40f, 0.28f, 1.8f }, papaya },  // nose
		{ { 0.0f, 0.12f,  3.35f}, { 1.95f, 0.05f, 0.45f}, black  },  // front wing
		{ { 0.0f, 0.22f,  3.35f}, { 1.95f, 0.05f, 0.25f}, papaya },
		{ { 0.70f,0.38f, -0.3f }, { 0.55f, 0.38f, 1.9f }, papaya },  // side pods
		{ {-0.70f,0.38f, -0.3f }, { 0.55f, 0.38f, 1.9f }, papaya },
		{ { 0.0f, 0.85f, -0.7f }, { 0.45f, 0.45f, 1.7f }, papaya },  // engine cover
		{ { 0.0f, 1.08f, -0.1f }, { 0.30f, 0.25f, 0.4f }, black  },  // airbox
		{ { 0.0f, 0.80f,  0.75f}, { 0.55f, 0.08f, 0.7f }, carbon },  // halo
		{ { 0.0f, 0.78f,  0.6f }, { 0.30f, 0.30f, 0.3f }, blue   },  // helmet
		{ { 0.0f, 0.98f, -2.45f}, { 1.05f, 0.08f, 0.45f}, black  },  // rear wing
		{ { 0.0f, 0.82f, -2.45f}, { 1.05f, 0.05f, 0.30f}, papaya },
		{ { 0.53f,0.72f, -2.4f }, { 0.04f, 0.65f, 0.6f }, black  },  // end plates
		{ {-0.53f,0.72f, -2.4f }, { 0.04f, 0.65f, 0.6f }, black  },
		{ { 0.0f, 0.10f, -0.2f }, { 1.40f, 0.05f, 4.0f }, carbon },  // floor
	};
	glBindVertexArray(gCubeVAO);
	gObjectShader.setFloat("ks", 0.6f);
	gObjectShader.setFloat("shininess", 48.0f);
	for (auto& p : parts)
		DrawBox(car * glm::translate(glm::mat4(1), p.off) * glm::scale(glm::mat4(1), p.size), p.color);

	gObjectShader.setFloat("ks", 0.1f);
	glm::vec3 wheels[] = { { 0.82f, 0.33f, 1.75f }, { -0.82f, 0.33f, 1.75f }, { 0.82f, 0.34f, -1.65f }, { -0.82f, 0.34f, -1.65f } };
	for (int w = 0; w < 4; w++)
	{
		glm::vec3 size = (w < 2) ? glm::vec3(0.32f, 0.66f, 0.66f) : glm::vec3(0.40f, 0.70f, 0.70f);
		glm::mat4 wm = car * glm::translate(glm::mat4(1), wheels[w]) * glm::rotate(glm::mat4(1), c.wheelAngle, glm::vec3(1, 0, 0));
		DrawBox(wm * glm::scale(glm::mat4(1), size), black);
		// rim marker makes the rotation visible
		DrawBox(wm * glm::translate(glm::mat4(1), glm::vec3(w % 2 ? -0.17f : 0.17f, 0.2f, 0)) * glm::scale(glm::mat4(1), glm::vec3(0.02f, 0.18f, 0.12f)), glm::vec3(0.9f, 0.8f, 0.1f));
	}
}

// ------------------------------------------------------------------------------------
// Cameras
// ------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------
// Blender F1 car (F1CAR.blend) + tyre (F1Tyre.blend)
// ------------------------------------------------------------------------------------
// The car file is modelled with the nose along +X (Blender), z up, 3.38 units long and
// has no wheels. After the OBJ export (Y up) the nose is still +X and the lateral axis is z.
const float CAR_SCALE = 1.665f;              // 3.38 units -> 5.63 m, the length of a current F1 car
const float CAR_AXLE_MID_X = -1.785f;        // middle of the wheelbase (model units)
const float WHEEL_R = 0.36f / CAR_SCALE;     // 18" F1 wheel: 0.72 m diameter
struct WheelSlot { glm::vec3 pos; float width; };
const WheelSlot kWheels[4] = {
	// F1 rules: 2.0 m overall width, front tyres 305 mm wide, rear 405 mm, wheelbase ~3.6 m
	{ { -0.82f, WHEEL_R,  0.52f }, 0.305f / CAR_SCALE },   // front
	{ { -0.82f, WHEEL_R, -0.52f }, 0.305f / CAR_SCALE },
	{ { -2.75f, WHEEL_R,  0.50f }, 0.405f / CAR_SCALE },   // rear
	{ { -2.75f, WHEEL_R, -0.50f }, 0.405f / CAR_SCALE },
};
float gTyreWidthUnit = 1.0f;   // tyre width after gTyreFix (along y)

void BuildCylinder()
{
	const int SEG = 32;
	std::vector<float> v;
	for (int i = 0; i < SEG; i++)
	{
		float a0 = glm::two_pi<float>() * i / SEG, a1 = glm::two_pi<float>() * (i + 1) / SEG;
		glm::vec3 p0(std::cos(a0), 0, std::sin(a0)), p1(std::cos(a1), 0, std::sin(a1));
		glm::vec3 lo(0, -0.5f, 0), hi(0, 0.5f, 0);
		auto push = [&](const glm::vec3& p, const glm::vec3& n) { v.insert(v.end(), { p.x, p.y, p.z, n.x, n.y, n.z }); };
		// side
		push(p0 + lo, p0); push(p1 + lo, p1); push(p1 + hi, p1);
		push(p0 + lo, p0); push(p1 + hi, p1); push(p0 + hi, p0);
		// caps
		push(hi, { 0, 1, 0 }); push(p0 + hi, { 0, 1, 0 }); push(p1 + hi, { 0, 1, 0 });
		push(lo, { 0, -1, 0 }); push(p1 + lo, { 0, -1, 0 }); push(p0 + lo, { 0, -1, 0 });
	}
	gCylCount = (int)v.size() / 6;
	glGenVertexArrays(1, &gCylVAO);
	glGenBuffers(1, &gCylVBO);
	glBindVertexArray(gCylVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gCylVBO);
	glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)(3 * sizeof(float)));
	glEnableVertexAttribArray(1);
	glDisableVertexAttribArray(2);
	glBindVertexArray(0);
}

void LoadBlenderModels()
{
	if (!gCarModel.Load("./models/f1car.obj"))
		printf("Blender car not found - using the box car (run tools/export_blender_models.py)\n");
	if (gWheelModel.Load("./models/sc20/sc20_wheel.obj"))
	{
		glm::vec3 mn(1e30f), mx(-1e30f);
		for (auto& p : gWheelModel.parts)
		{
			// the brake caliper and the logo on it are fixed to the upright, everything else spins
			const std::string& m = p.material;
			p.spins = !(m == "Material.001" || m == "Material.005" || m == "Material.012" || m == "Chrome_Text_Logo");
			if (m == "Chrome_Text_Logo") { p.ks = 1.0f; p.shininess = 96.0f; }
			else if (m == "pneu.005") { p.color = glm::vec3(0.035f); p.ks = 0.12f; p.shininess = 10.0f; }   // rubber
			else if (m == "plaquette_de_frein.002") { p.ks = 0.6f; p.shininess = 48.0f; }  // brake disc
			else { p.ks = 0.5f; p.shininess = 48.0f; }
			if (m == "pneu.005") { mn = p.bbMin; mx = p.bbMax; }   // the tyre defines radius / width
		}
		if (mn.x > mx.x) { mn = gWheelModel.bbMin; mx = gWheelModel.bbMax; }
		glm::vec3 c = (mn + mx) * 0.5f;
		float radius = 0.5f * std::max(mx.x - mn.x, mx.y - mn.y);
		gWheelWidthUnit = (mx.z - mn.z) / radius;
		gWheelFix = glm::scale(glm::mat4(1), glm::vec3(1.0f / radius)) * glm::translate(glm::mat4(1), -c);
		for (auto& p : gWheelModel.parts)
			printf("  wheel part %-22s %6d tris %s%s\n", p.material.c_str(), p.count / 3,
				p.spins ? "spins" : "static (caliper)", p.texture ? " +texture" : "");
	}
	else
		printf("SC20 wheel not found - using F1Tyre (run tools/export_blender_models.py -- wheel ...)\n");
	if (!gTyreModel.Load("./models/f1tyre.obj"))
		printf("Blender tyre not found\n");

	// livery: colour every part of the car by its Blender object name
	glm::vec3 papaya(1.0f, 0.45f, 0.0f), carbon(0.07f, 0.07f, 0.08f), blue(0.08f, 0.55f, 0.95f);
	for (auto& p : gCarModel.parts)
	{
		if (p.name == "Nose/Body")           { p.color = papaya; p.ks = 0.6f; }  // monocoque, sidepods, engine cover
		else if (p.name == "Nose/Body.001")  { p.color = carbon; p.ks = 0.2f; }  // floor
		else if (p.name == "Nose/Body.002")  { p.color = papaya; p.ks = 0.5f; }  // rear wing flap
		else if (p.name == "Nose/Body.003")  { p.color = carbon; p.ks = 0.3f; }  // rear wing + end plates
		else if (p.name == "FrontWing.001")  { p.color = papaya; p.ks = 0.5f; }  // front wing flaps
		else if (p.name.rfind("FrontWing", 0) == 0) { p.color = carbon; p.ks = 0.3f; }
		else if (p.name == "SideWing")       { p.color = blue;   p.ks = 0.5f; }  // front suspension fairings
		else                                 { p.color = glm::vec3(0.6f); }
		printf("  part %-16s %d triangles\n", p.name.c_str(), p.count / 3);
	}

	// tyre: ring centred at the origin, outer radius 1, axle along y
	if (!gTyreModel.parts.empty())
	{
		glm::vec3 mn = gTyreModel.bbMin, mx = gTyreModel.bbMax;
		glm::vec3 c = (mn + mx) * 0.5f;
		float radius = 0.5f * std::max(mx.x - mn.x, mx.z - mn.z);
		gTyreWidthUnit = (mx.y - mn.y) / radius;
		gTyreFix = glm::scale(glm::mat4(1), glm::vec3(1.0f / radius)) * glm::translate(glm::mat4(1), -c);
		for (auto& p : gTyreModel.parts) p.color = glm::vec3(0.05f);
	}
}

// hierarchical model: track frame -> car (Blender body) -> wheel slot -> spin -> tyre / rim / spokes
// ------------------------------------------------------------------------------------
// Ground contact: the height of the surface that is drawn at a point (track ribbon with kerbs and
// verges, pit lane, terrain mesh) - the highest one wins, exactly like in the picture.
// ------------------------------------------------------------------------------------
enum Surface { SURF_GRASS, SURF_ASPHALT, SURF_KERB, SURF_PIT };

static float TerrainMeshHeight(float x, float z)
{
	// the terrain is a grid of xRes x zRes vertices, heights sampled from the heightmap
	float gx = glm::clamp((x - gTrack.terMinX) / gTrack.terSize, 0.0f, 1.0f) * (xRes - 1);
	float gz = glm::clamp((z - gTrack.terMinZ) / gTrack.terSize, 0.0f, 1.0f) * (zRes - 1);
	int x0 = std::min((int)gx, xRes - 2), z0 = std::min((int)gz, zRes - 2);
	float fx = gx - x0, fz = gz - z0;
	auto H = [&](int ix, int iz) {
		return TerrainHeight(gTrack.terMinX + ix / (float)(xRes - 1) * gTrack.terSize,
			gTrack.terMinZ + iz / (float)(zRes - 1) * gTrack.terSize);
	};
	return glm::mix(glm::mix(H(x0, z0), H(x0 + 1, z0), fx), glm::mix(H(x0, z0 + 1), H(x0 + 1, z0 + 1), fx), fz);
}

float SurfaceHeight(const glm::vec3& p, int hint, Surface* kind)
{
	float h = TerrainMeshHeight(p.x, p.z);
	Surface k = SURF_GRASS;
	TrackProj tp = ProjectOnTrack(p, hint);
	float al = std::fabs(tp.lateral);
	if (al < HALF_W + KERB_W + APRON_W)   // track ribbon: asphalt, kerbs, verge sloping down to the grass
	{
		int n = (int)gTrack.pts.size();
		float kl = glm::mix(gTrack.pts[tp.i].curb ? 0.10f : 0.05f, gTrack.pts[(tp.i + 1) % n].curb ? 0.10f : 0.05f, tp.t);
		float lift;
		if (al <= HALF_W) lift = 0.05f;
		else if (al <= HALF_W + KERB_W) lift = glm::mix(0.05f, kl, (al - HALF_W) / KERB_W);
		else lift = glm::mix(kl, -0.9f, (al - HALF_W - KERB_W) / APRON_W);
		float hr = tp.centreY + lift;
		if (hr > h)
		{
			h = hr;
			k = (al <= HALF_W) ? SURF_ASPHALT : (al <= HALF_W + KERB_W && kl > 0.06f) ? SURF_KERB : SURF_ASPHALT;
			if (al > HALF_W + KERB_W && !gTrack.pts[tp.i].curb) k = SURF_GRASS;
		}
	}
	float u = PitU(tp.dist);
	if (u <= gPitLength)                // pit lane ribbon
	{
		float x = std::fabs(gInfieldSide * tp.lateral - PitOffset(u));
		if (x < PIT_HALF + 1.0f)
		{
			float hp = tp.centreY + (x <= PIT_HALF ? 0.08f : glm::mix(0.08f, -0.7f, x - PIT_HALF));
			if (hp > h) { h = hp; k = SURF_PIT; }
		}
	}
	if (kind) *kind = k;
	return h;
}

// 4 wheels on the ground: the body follows the ground plane (pitch fully, roll 75 % - a stiff F1
// chassis), each wheel's suspension takes the rest (drops into a dip, compresses on a bump).
// Kerbs rattle, the grass is bumpy.
void UpdateSuspension(CarState& c, float dt, int hint)
{
	glm::vec3 f = glm::normalize(glm::vec3(c.fwd.x, 0.0f, c.fwd.z));
	glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0, 1, 0)));
	float h[4], fx[4], lat[4];
	for (int w = 0; w < 4; w++)
	{
		fx[w] = (kWheels[w].pos.x - CAR_AXLE_MID_X) * CAR_SCALE;   // forward of the mid wheelbase
		lat[w] = kWheels[w].pos.z * CAR_SCALE;                     // + = right
		glm::vec3 wp = c.pos + f * fx[w] + r * lat[w];
		Surface kind;
		h[w] = SurfaceHeight(wp, hint, &kind);
		if (c.flat[w]) h[w] -= 0.05f;   // flat tyre: that corner sits lower
		if (kind == SURF_KERB && c.speed > 10.0f)
			h[w] += 0.018f * std::sin(c.dist * 6.0f + w * 1.7f);       // kerb rattle
		else if (kind == SURF_GRASS)
			h[w] += 0.03f * (std::sin(wp.x * 1.3f) + std::sin(wp.z * 1.7f + 1.0f)) * 0.5f;   // uneven grass
	}
	float L = fx[0] - fx[2];
	float T = 0.5f * ((lat[0] - lat[1]) + (lat[2] - lat[3]));
	float hF = 0.5f * (h[0] + h[1]), hR = 0.5f * (h[2] + h[3]);
	float hRight = 0.5f * (h[0] + h[2]), hLeft = 0.5f * (h[1] + h[3]);
	float yT = 0.25f * (h[0] + h[1] + h[2] + h[3]);
	float pitchT = -std::atan((hF - hR) / L);
	float rollT = glm::clamp(std::atan((hLeft - hRight) / T) * 0.75f, -0.15f, 0.15f);
	if (!c.suspInit)
	{
		c.pos.y = yT; c.gPitch = pitchT; c.gRoll = rollT;
		c.suspInit = true;
	}
	float k = 1.0f - std::exp(-dt * 18.0f);
	c.pos.y += (yT - c.pos.y) * k;
	c.gPitch += (pitchT - c.gPitch) * k;
	c.gRoll += (rollT - c.gRoll) * k;
	float kw = 1.0f - std::exp(-dt * 30.0f);
	for (int w = 0; w < 4; w++)
	{
		float plane = c.pos.y - fx[w] * std::sin(c.gPitch) - lat[w] * std::sin(c.gRoll);
		float drop = glm::clamp(plane - h[w], -0.05f, 0.14f);
		c.wheelDrop[w] += (drop - c.wheelDrop[w]) * kw;
	}
}

// ------------------------------------------------------------------------------------
// Debris emitter: every wheel looks at the surface under it. On grass / the verge the tyres throw
// grass clumps and dirt, in the gravel traps stones and dust, on the kerbs a little dust.
// The amount grows with speed and throttle (wheelspin); the rear tyres throw most.
// ------------------------------------------------------------------------------------
static float Rand01()
{
	static std::mt19937 rng(12345);
	static std::uniform_real_distribution<float> U(0.0f, 1.0f);
	return U(rng);
}

static void SpawnParticle(DebrisType type, const glm::vec3& pos, const glm::vec3& vel, float ground)
{
	DebrisParticle d;
	d.type = type;
	d.pos = pos;
	d.vel = vel;
	d.ground = ground;
	float a = Rand01(), b = Rand01();
	switch (type)
	{
	case DEB_GRASS:
		d.color = glm::vec3(0.12f + 0.1f * a, 0.30f + 0.15f * b, 0.07f + 0.05f * a);
		d.size = 0.08f + 0.09f * b;
		d.maxLife = 8.0f + 4.0f * a;
		break;
	case DEB_DIRT:
		d.color = glm::vec3(0.30f, 0.23f, 0.15f) * (0.75f + 0.5f * a);
		d.size = 0.06f + 0.07f * b;
		d.maxLife = 8.0f + 4.0f * a;
		break;
	case DEB_GRAVEL:
		d.color = glm::vec3(0.66f, 0.60f, 0.48f) * (0.7f + 0.45f * a);
		d.size = 0.04f + 0.05f * b;
		d.maxLife = 10.0f + 6.0f * a;
		break;
	case DEB_DUST:
		d.size = 0.45f + 0.45f * b;
		d.maxLife = 1.2f + 0.8f * a;
		break;
	}
	d.life = d.maxLife;
	gDebris.push_back(d);
}

void EmitDebris(float dt)
{
	CarState& c = gPlayer;
	float v = gPhys.v, speed = std::fabs(v);
	if (speed < 3.0f || gPitState != PIT_NONE) return;
	glm::vec3 up(0, 1, 0);
	glm::vec3 f = glm::normalize(glm::vec3(c.fwd.x, 0.0f, c.fwd.z));
	glm::vec3 r = glm::normalize(glm::cross(f, up));
	int n = (int)gTrack.pts.size();
	for (int w = 0; w < 4; w++)
	{
		float fx = (kWheels[w].pos.x - CAR_AXLE_MID_X) * CAR_SCALE;
		float lat = kWheels[w].pos.z * CAR_SCALE;
		float side = lat > 0.0f ? 1.0f : -1.0f;
		glm::vec3 wp = c.pos + f * fx + r * lat;
		Surface kind;
		float gh = SurfaceHeight(wp, c.index, &kind);
		if (gh < wp.y - 0.25f) continue;   // wheel in the air (dip): nothing to throw
		TrackProj tp = ProjectOnTrack(wp, c.index);
		float al = std::fabs(tp.lateral);
		bool corner = false;
		for (int k = -12; k <= 12 && !corner; k++) corner = gTrack.pts[(tp.i + k + n) % n].curb != 0;

		float rate;                         // particles per second for this wheel
		DebrisType main;
		glm::vec3 dustCol;
		if (kind == SURF_GRASS && corner && al > HALF_W + KERB_W + APRON_W && al < 45.0f)
		{
			main = DEB_GRAVEL; rate = speed * 7.0f; dustCol = glm::vec3(0.72f, 0.66f, 0.54f);   // gravel trap
		}
		else if (kind == SURF_GRASS)
		{
			main = DEB_GRASS; rate = speed * 5.0f; dustCol = glm::vec3(0.50f, 0.46f, 0.34f);    // grass / verge
		}
		else if (c.flat[w] && speed > 5.0f)
		{
			main = DEB_DUST; rate = speed * 0.8f; dustCol = glm::vec3(0.18f, 0.18f, 0.2f);       // shredding rubber
		}
		else if (kind == SURF_KERB && speed > 15.0f)
		{
			main = DEB_DUST; rate = speed * 0.25f; dustCol = glm::vec3(0.62f, 0.60f, 0.56f);    // kerb dust
		}
		else
			continue;
		rate *= (w >= 2 ? 1.0f : 0.35f) * (0.6f + 0.8f * gPhys.throttleIn);

		gDebrisAcc[w] += rate * dt;
		int count = (int)gDebrisAcc[w];
		gDebrisAcc[w] -= count;
		for (int i = 0; i < count; i++)
		{
			// thrown up and backwards from the tyre: part of the car's speed, a kick up and outwards
			glm::vec3 p = wp - f * (0.35f + 0.2f * Rand01()) + r * (side * 0.15f * (Rand01() - 0.5f)) + up * 0.12f;
			glm::vec3 vel = f * (v * (0.25f + 0.45f * Rand01()))
				+ up * (1.0f + speed * 0.10f * Rand01())
				+ r * (side * (0.5f + 2.0f * Rand01()))
				- f * (1.0f + 3.0f * Rand01());
			DebrisType t = main;
			if (main == DEB_GRASS && Rand01() < 0.4f) t = DEB_DIRT;
			SpawnParticle(t, p, vel, gh);
			if (t != DEB_DUST && Rand01() < 0.25f)   // a dust cloud now and then
			{
				SpawnParticle(DEB_DUST, p + up * 0.2f, f * (v * 0.3f) + up * 0.6f, gh);
				gDebris.back().color = dustCol * (0.85f + 0.3f * Rand01());
			}
			else if (t == DEB_DUST)
				gDebris.back().color = dustCol;
		}
	}
	if (gDebris.size() > MAX_DEBRIS)   // oldest first
		gDebris.erase(gDebris.begin(), gDebris.begin() + (gDebris.size() - MAX_DEBRIS));
}

// gravity, air drag, bounce, landing on the surface it came from; landed pieces lie still and fade
void UpdateDebris(float dt)
{
	for (auto& d : gDebris)
	{
		d.life -= dt;
		if (d.type == DEB_DUST)
		{
			d.vel *= std::exp(-dt * 2.5f);
			d.vel.y += 0.25f * dt;
			d.size += 0.9f * dt;
			d.pos += d.vel * dt;
			continue;
		}
		if (d.resting) continue;
		d.vel.y -= 9.81f * dt;
		d.vel *= std::exp(-dt * 0.8f);
		d.pos += d.vel * dt;
		float floorY = d.ground + d.size * 0.5f;
		if (d.pos.y < floorY)
		{
			d.pos.y = floorY;
			if (std::fabs(d.vel.y) < 1.2f)
			{
				d.resting = true;
				d.vel = glm::vec3(0.0f);
			}
			else
			{
				d.vel.y *= -0.3f;
				d.vel.x *= 0.5f;
				d.vel.z *= 0.5f;
			}
		}
	}
	gDebris.erase(std::remove_if(gDebris.begin(), gDebris.end(), [](const DebrisParticle& d) { return d.life <= 0.0f; }),
		gDebris.end());
}

// instanced billboards: chunks (grass / dirt / gravel) first, then the see-through dust without depth writes
static void DrawDebris()
{
	if (gDebris.empty()) return;
	if (gDebrisVAO == 0)
	{
		glGenVertexArrays(1, &gDebrisVAO);
		glGenBuffers(1, &gDebrisVBO);
		glBindVertexArray(gDebrisVAO);
		glBindBuffer(GL_ARRAY_BUFFER, gDebrisVBO);
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)0);
		glEnableVertexAttribArray(0);
		glVertexAttribDivisor(0, 1);
		glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)(4 * sizeof(float)));
		glEnableVertexAttribArray(1);
		glVertexAttribDivisor(1, 1);
		glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)(8 * sizeof(float)));
		glEnableVertexAttribArray(2);
		glVertexAttribDivisor(2, 1);
		glBindVertexArray(0);
	}
	std::vector<float> chunks, dust;
	for (const auto& d : gDebris)
	{
		float fade = std::min(1.0f, d.life / 1.5f);
		float alpha = (d.type == DEB_DUST) ? 0.4f * (d.life / d.maxLife) : fade;
		std::vector<float>& out = (d.type == DEB_DUST) ? dust : chunks;
		out.insert(out.end(), { d.pos.x, d.pos.y, d.pos.z, d.size, d.color.r, d.color.g, d.color.b, alpha, (float)d.type });
	}
	gDebrisShader.use();
	gDebrisShader.setMat4("view", gView);
	gDebrisShader.setMat4("proj", gProj);
	gDebrisShader.setVec3("camRight", glm::vec3(gView[0][0], gView[1][0], gView[2][0]));
	gDebrisShader.setVec3("camUp", glm::vec3(gView[0][1], gView[1][1], gView[2][1]));
	gDebrisShader.setVec3("lightDir", gLightDir);
	gDebrisShader.setVec3("lightColor", gLightColor);
	gDebrisShader.setVec3("viewPos", gEye);
	gDebrisShader.setVec3("fogColor", gSkyColor);
	gDebrisShader.setFloat("fogDensity", gFogDensity);
	glBindVertexArray(gDebrisVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gDebrisVBO);
	if (!chunks.empty())
	{
		glBufferData(GL_ARRAY_BUFFER, chunks.size() * sizeof(float), chunks.data(), GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(chunks.size() / 9));
	}
	if (!dust.empty())
	{
		glDepthMask(GL_FALSE);
		glBufferData(GL_ARRAY_BUFFER, dust.size() * sizeof(float), dust.data(), GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(dust.size() / 9));
		glDepthMask(GL_TRUE);
	}
	glBindVertexArray(0);
}

// car frame -> Blender model space (model +X nose -> car +Z forward, metres, origin mid wheelbase)
glm::mat4 CarModelMatrix(const CarState& c, float scale)
{
	const glm::mat4 I(1.0f);
	return CarMatrix(c, scale)
		* glm::rotate(I, glm::radians(-90.0f), glm::vec3(0, 1, 0))
		* glm::scale(I, glm::vec3(CAR_SCALE))
		* glm::translate(I, glm::vec3(-CAR_AXLE_MID_X, 0, 0));
}

// both cars as 9 boxes each (body, nose, wings, floor, wheels) for the per-pixel shadow rays
// cars on screen: you, the reference ghost and the other rivals you switched on
std::vector<const CarState*> VisibleCars()
{
	std::vector<const CarState*> cars;
	cars.push_back(&gPlayer);
	if (gMode == MODE_RACE)
	{
		for (auto& rc : gRaceCars)
			if (!rc.replaced && !rc.gone) cars.push_back(&rc.car);
		return cars;
	}
	cars.push_back(&gNorris);
	for (size_t k = 0; k < gDrivers.size(); k++)
		if (gDrivers[k].active && (int)k != gRef)
			cars.push_back(&gDrivers[k].car);
	return cars;
}

// the 4 cars closest to the camera cast ray traced shadows
static std::vector<const CarState*> ShadowCars()
{
	auto cars = VisibleCars();
	std::sort(cars.begin(), cars.end(), [](const CarState* a, const CarState* b) {
		return glm::length(a->pos - gEye) < glm::length(b->pos - gEye);
	});
	if (cars.size() > 4) cars.resize(4);
	return cars;
}

void ComputeCarOccluders()
{
	gOccInv.clear();
	struct B { glm::vec3 mn, mx; };
	static const B boxes[] = {
		{ { -2.95f, 0.05f, -0.47f }, { -0.55f, 0.66f, 0.47f } },   // chassis, sidepods, engine cover
		{ { -0.55f, 0.12f, -0.16f }, {  0.00f, 0.38f, 0.16f } },   // nose
		{ { -0.45f, 0.11f, -0.60f }, {  0.07f, 0.24f, 0.60f } },   // front wing
		{ { -3.31f, 0.28f, -0.45f }, { -2.82f, 0.63f, 0.45f } },   // rear wing
		{ { -3.10f, 0.01f, -0.50f }, { -1.00f, 0.10f, 0.50f } },   // floor
	};
	const glm::mat4 I(1.0f);
	for (const CarState* c : ShadowCars())
	{
		glm::mat4 M = CarModelMatrix(*c, 1.0f);
		for (const B& b : boxes)
			gOccInv.push_back(glm::inverse(M * glm::translate(I, (b.mn + b.mx) * 0.5f) * glm::scale(I, (b.mx - b.mn) * 0.5f)));
		for (const WheelSlot& w : kWheels)
			gOccInv.push_back(glm::inverse(M * glm::translate(I, w.pos) * glm::scale(I, glm::vec3(WHEEL_R, WHEEL_R, w.width * 0.5f))));
	}
}

void SetShadowUniforms(Shader& s)
{
	s.setInt("shadowMap", 3);
	s.setVec3("shadowMapRect", glm::vec3(gTrack.terMinX, gTrack.terMinZ, gTrack.terSize));
	s.setInt("occCount", (int)gOccInv.size());
	for (size_t i = 0; i < gOccInv.size(); i++)
		s.setMat4("occInv[" + std::to_string(i) + "]", gOccInv[i]);
	auto cars = ShadowCars();
	s.setInt("carCount", (int)cars.size());
	for (size_t i = 0; i < cars.size(); i++)
		s.setVec3("carCentre[" + std::to_string(i) + "]", cars[i]->pos);
}

// your car gets a blue / white livery, Norris keeps papaya
static glm::vec3 LiveryColor(const ModelPart& p, const CarState& c)
{
	if (p.name == "Nose/Body") return c.livery;
	if (p.name == "Nose/Body.002" || p.name == "FrontWing.001") return c.livery2;
	if (p.name == "SideWing") return glm::mix(c.livery, c.livery2, 0.5f);
	return p.color;   // carbon parts
}

void DrawBlenderCar(const CarState& c, float scale, bool lowDetail)
{
	const glm::mat4 I(1.0f);
	glm::mat4 car = CarModelMatrix(c, scale);

	gObjectShader.setFloat("shininess", 64.0f);
	gObjectShader.setFloat("ks", 0.6f);
	for (const auto& p : gCarModel.parts)
	{
		glm::mat4 m = car;
		if (p.name == "Nose/Body.002")
		{
			// DRS: the upper rear wing flap pivots about its trailing edge and its leading edge
			// lifts, driven by the DRS channel of the telemetry
			glm::vec3 pivot(p.bbMin.x, 0.5f * (p.bbMin.y + p.bbMax.y), 0.0f);
			m = car * glm::translate(I, pivot) * glm::rotate(I, glm::radians(32.0f) * c.flap, glm::vec3(0, 0, 1))
				* glm::translate(I, -pivot);
		}
		gObjectShader.setMat4("model", m);
		ModelPart q = p;
		q.color = LiveryColor(p, c);
		// painted parts reflect sky / ground (ray traced in object.frag), carbon only a little
		bool painted = p.name == "Nose/Body" || p.name == "Nose/Body.002" || p.name == "FrontWing.001" || p.name == "SideWing";
		gObjectShader.setFloat("reflectivity", painted ? 0.55f : 0.15f);
		PartModel::DrawPart(gObjectShader, q);
	}
	gObjectShader.setBool("useTexture", false);
	gObjectShader.setFloat("reflectivity", 0.0f);

	if (!gWheelModel.parts.empty() && !lowDetail)
	{
		// SC20 wheels: slot -> steer (front) -> crew offset (pit stop) -> mirror (left side) -> size -> spin -> wheel model
		for (int w = 0; w < 4; w++)
		{
			const WheelSlot& s = kWheels[w];
			float side = (s.pos.z > 0) ? 1.0f : -1.0f;       // outboard face of the model is +z
			float squash = c.flat[w] ? 0.14f : 0.0f;   // flat: the hub drops, the tyre is squashed
			glm::mat4 hub = car * glm::translate(I, s.pos - glm::vec3(0.0f, c.wheelDrop[w] / CAR_SCALE + squash * WHEEL_R, 0.0f));
			if (w < 2) hub = hub * glm::rotate(I, c.steer, glm::vec3(0, 1, 0));
			glm::mat4 size = glm::scale(I, glm::vec3(WHEEL_R, WHEEL_R * (1.0f - squash), side * s.width / gWheelWidthUnit));
			gObjectShader.setMat4("model", hub * size * gWheelFix);
			gWheelModel.Draw(gObjectShader, 2);   // caliper stays on the upright
			glm::vec2 o = c.wheelOff[w];
			glm::mat4 slot = hub * glm::translate(I, glm::vec3(o.y, 0.0f, side * o.x) / CAR_SCALE);
			gObjectShader.setMat4("model", slot * size * glm::rotate(I, -c.wheelAngle, glm::vec3(0, 0, 1)) * gWheelFix);
			gWheelModel.Draw(gObjectShader, 1);   // tyre, rim, disc, centre lock
			if (c.extraWheels)                    // the other set in the crew's hands
			{
				glm::mat4 e = hub * glm::translate(I, glm::vec3(c.extraOff.y, 0.0f, side * c.extraOff.x) / CAR_SCALE);
				gObjectShader.setMat4("model", e * size * gWheelFix);
				gWheelModel.Draw(gObjectShader, 1);
			}
		}
		glBindVertexArray(0);
		return;
	}

	for (int w = 0; w < 4; w++)
	{
		const WheelSlot& s = kWheels[w];
		float side = (s.pos.z > 0) ? 1.0f : -1.0f;
		// the car drives along model +X with y up, so the wheels spin about -z
		glm::mat4 wheel = car * glm::translate(I, s.pos - glm::vec3(0.0f, c.wheelDrop[w] / CAR_SCALE, 0.0f)) * glm::rotate(I, w < 2 ? c.steer : 0.0f, glm::vec3(0, 1, 0))
			* glm::rotate(I, -c.wheelAngle, glm::vec3(0, 0, 1));
		glm::mat4 axleZ = glm::rotate(I, glm::radians(90.0f), glm::vec3(1, 0, 0));   // y axle -> z axle

		// tyre from F1Tyre.blend
		if (!gTyreModel.parts.empty())
		{
			gObjectShader.setFloat("ks", 0.15f);
			gObjectShader.setFloat("shininess", 12.0f);
			gObjectShader.setMat4("model", wheel * axleZ *
				glm::scale(I, glm::vec3(WHEEL_R, s.width / gTyreWidthUnit, WHEEL_R)) * gTyreFix);
			gTyreModel.Draw(gObjectShader);
		}
		// rim (fills the inside of the tyre ring) and spokes, so the rotation is visible
		gObjectShader.setFloat("ks", 0.8f);
		gObjectShader.setFloat("shininess", 64.0f);
		glBindVertexArray(gCylVAO);
		gObjectShader.setMat4("model", wheel * axleZ * glm::scale(I, glm::vec3(WHEEL_R * 0.9f, s.width * 0.92f, WHEEL_R * 0.9f)));
		glVertexAttrib3f(2, 0.12f, 0.12f, 0.13f);
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		// tyre compound band on the sidewall (soft = red)
		gObjectShader.setMat4("model", wheel * axleZ * glm::translate(I, glm::vec3(0, side * s.width * 0.505f, 0)) *
			glm::scale(I, glm::vec3(WHEEL_R * 0.84f, s.width * 0.02f, WHEEL_R * 0.84f)));
		glVertexAttrib3f(2, 0.85f, 0.08f, 0.06f);
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		gObjectShader.setMat4("model", wheel * axleZ * glm::translate(I, glm::vec3(0, side * s.width * 0.512f, 0)) *
			glm::scale(I, glm::vec3(WHEEL_R * 0.78f, s.width * 0.02f, WHEEL_R * 0.78f)));
		glVertexAttrib3f(2, 0.1f, 0.1f, 0.11f);
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		glBindVertexArray(gCubeVAO);
		for (int k = 0; k < 5; k++)
			DrawBox(wheel * glm::rotate(I, glm::radians(72.0f * k), glm::vec3(0, 0, 1)) *
				glm::translate(I, glm::vec3(0, WHEEL_R * 0.4f, side * s.width * 0.5f)) *
				glm::scale(I, glm::vec3(WHEEL_R * 0.14f, WHEEL_R * 0.75f, s.width * 0.04f)),
				glm::vec3(0.75f, 0.75f, 0.78f));
	}
	glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------
// Pit crew at your garage: 12 wheel men (gun, tyre off, tyre on), 2 jack men, 2 stabilisers,
// the release man. They walk out when you arrive and kneel at the wheels during the stop.
// ------------------------------------------------------------------------------------
static void DrawPerson(const glm::vec3& pos, const glm::vec3& face, float crouch, const glm::vec3& shirt)
{
	const glm::vec3 UP(0, 1, 0);
	glm::vec3 f = glm::normalize(glm::vec3(face.x, 0, face.z));
	glm::vec3 r = glm::normalize(glm::cross(f, UP));
	glm::mat4 B(1.0f);
	B[0] = glm::vec4(r, 0); B[1] = glm::vec4(UP, 0); B[2] = glm::vec4(f, 0); B[3] = glm::vec4(pos, 1);
	const glm::mat4 I(1.0f);
	float leg = 0.85f * (1.0f - 0.5f * crouch);
	glm::vec3 trousers(0.1f, 0.1f, 0.12f);
	for (int sd = -1; sd <= 1; sd += 2)
		DrawBox(B * glm::translate(I, glm::vec3(sd * 0.11f, leg * 0.5f, 0)) * glm::scale(I, glm::vec3(0.17f, leg, 0.2f)), trousers);
	glm::mat4 torso = B * glm::translate(I, glm::vec3(0, leg, 0)) * glm::rotate(I, crouch * 0.6f, glm::vec3(1, 0, 0));
	DrawBox(torso * glm::translate(I, glm::vec3(0, 0.33f, 0)) * glm::scale(I, glm::vec3(0.46f, 0.66f, 0.28f)), shirt);
	DrawBox(torso * glm::translate(I, glm::vec3(0, 0.33f, 0.12f)) * glm::scale(I, glm::vec3(0.42f, 0.08f, 0.06f)), glm::vec3(0.95f));
	for (int sd = -1; sd <= 1; sd += 2)   // arms reaching forwards
		DrawBox(torso * glm::translate(I, glm::vec3(sd * 0.28f, 0.45f, 0.2f)) * glm::rotate(I, -1.0f, glm::vec3(1, 0, 0))
			* glm::scale(I, glm::vec3(0.12f, 0.5f, 0.12f)), shirt);
	DrawBox(torso * glm::translate(I, glm::vec3(0, 0.8f, 0)) * glm::scale(I, glm::vec3(0.26f, 0.28f, 0.28f)), glm::vec3(0.95f));   // helmet
}

static void DrawBeam(const glm::vec3& a, const glm::vec3& b, float thick, const glm::vec3& col)
{
	glm::vec3 d = b - a;
	float len = glm::length(d);
	if (len < 1e-4f) return;
	glm::vec3 z = d / len;
	glm::vec3 x = glm::normalize(glm::cross(std::fabs(z.y) > 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0), z));
	glm::vec3 y = glm::cross(z, x);
	glm::mat4 M(1.0f);
	M[0] = glm::vec4(x * thick, 0); M[1] = glm::vec4(y * thick, 0); M[2] = glm::vec4(z * len, 0); M[3] = glm::vec4((a + b) * 0.5f, 1);
	DrawBox(M, col);
}

void DrawPitCrew()
{
	float box = MyBoxU();
	glm::vec3 P = PitLanePos(box, BoxLat());
	P.y = TrackPosAtDist(gPitEntry + box).y + 0.08f;
	if (glm::length(P - gEye) > 250.0f) return;
	glm::vec3 F = PitLaneDir(box);
	glm::vec3 G = gInfieldSide * TrackRight(F);          // towards the garage
	auto at = [&](float f, float g) { return P + F * f + G * g; };
	glm::vec3 shirt(0.08f, 0.2f, 0.7f), shirtB(0.95f, 0.8f, 0.1f);
	float t = gPitTimer;
	bool service = gPitState == PIT_SERVICE;
	float cb = gCrewBlend;
	glBindVertexArray(gCubeVAO);
	gObjectShader.setMat4("model", glm::mat4(1));
	gObjectShader.setFloat("ks", 0.2f);
	gObjectShader.setFloat("shininess", 16.0f);
	gObjectShader.setFloat("sunVisibility", 0.3f + 0.7f * ShadowAt(P.x, P.z));
	int id = 0;
	auto person = [&](float fs, float gs, glm::vec3 face, float crouch, glm::vec3 col) {
		// waiting position: in a line in front of the garage
		glm::vec3 wait = at(-6.0f + (id % 9) * 1.4f, PIT_HALF - BoxLat() + 1.0f + (id / 9) * 0.9f);
		glm::vec3 pos = glm::mix(wait, at(fs, gs), cb);
		glm::vec3 dir = glm::normalize(glm::mix(-G, face, cb) + glm::vec3(0.001f));
		DrawPerson(pos, dir, crouch * cb, col);
		id++;
	};
	// wheel crews
	const float axle[2] = { 1.60f, -1.61f }, track[2] = { 0.87f, 0.83f };
	for (int a = 0; a < 2; a++)
		for (int sd = -1; sd <= 1; sd += 2)
		{
			float lat = sd * (track[a] + 0.75f);
			glm::vec3 toCar = -G * (float)sd;
			person(axle[a], lat, toCar, service ? 1.0f : 0.3f, shirt);                       // wheel gun
			float carry = (service && t > 0.75f) ? 0.4f : 0.0f;
			person(axle[a] - 0.6f - carry, sd * (track[a] + 1.3f + carry), toCar, 0.3f, shirt);   // tyre off
			person(axle[a] + 0.6f, sd * (track[a] + 1.3f), toCar, 0.3f, shirt);               // tyre on
		}
	person(3.9f, 0.0f, -F, 0.2f, shirtB);    // front jack
	person(-3.7f, 0.0f, F, 0.2f, shirtB);    // rear jack
	person(0.2f, 1.7f, -G, 0.0f, shirt);     // stabilisers
	person(0.2f, -1.7f, G, 0.0f, shirt);
	person(4.8f, 2.3f, -F, 0.0f, shirtB);    // release man

	// jacks (orange) under the nose and the gearbox, handles to the jack men
	if (cb > 0.5f)
	{
		float lift = gPlayer.lift;
		glm::vec3 orange(0.95f, 0.45f, 0.05f);
		DrawBox(glm::translate(glm::mat4(1), at(3.05f, 0.0f) + glm::vec3(0, 0.08f + lift * 0.5f, 0)) * glm::scale(glm::mat4(1), glm::vec3(0.5f, 0.16f + lift, 0.5f)), orange);
		DrawBox(glm::translate(glm::mat4(1), at(-3.0f, 0.0f) + glm::vec3(0, 0.12f + lift * 0.5f, 0)) * glm::scale(glm::mat4(1), glm::vec3(0.5f, 0.24f + lift, 0.5f)), orange);
		DrawBeam(at(3.05f, 0.0f) + glm::vec3(0, 0.2f, 0), at(3.8f, 0.0f) + glm::vec3(0, 0.9f, 0), 0.06f, glm::vec3(0.2f));
		DrawBeam(at(-3.0f, 0.0f) + glm::vec3(0, 0.25f, 0), at(-3.6f, 0.0f) + glm::vec3(0, 0.9f, 0), 0.06f, glm::vec3(0.2f));
		// release light: red during the stop, green when the car may go
		bool go = (service && t > 2.05f) || gPitState == PIT_RELEASE;
		glm::vec3 pole = at(4.8f, 2.3f);
		DrawBeam(pole + glm::vec3(0, 0.9f, 0), pole + glm::vec3(0, 2.6f, 0) - F * 0.6f, 0.04f, glm::vec3(0.2f));
		gObjectShader.setBool("unlit", true);
		DrawBox(glm::translate(glm::mat4(1), pole + glm::vec3(0, 2.7f, 0) - F * 0.65f) * glm::scale(glm::mat4(1), glm::vec3(0.45f, 0.45f, 0.08f)),
			go ? glm::vec3(0.1f, 0.95f, 0.2f) : glm::vec3(0.95f, 0.08f, 0.05f));
		gObjectShader.setBool("unlit", false);
	}
	glBindVertexArray(0);
}

// N cycles the camera target: you -> the reference rival -> the other rivals on track -> you
static const CarState& CamTarget()
{
	if (!gCamOnNorris) return gPlayer;
	if (gMode == MODE_RACE)
	{
		if (gCamDriver >= 0 && gCamDriver < (int)gRaceCars.size() && !gRaceCars[gCamDriver].replaced) return gRaceCars[gCamDriver].car;
		return gPlayer;
	}
	if (gCamDriver < 0 || gCamDriver == gRef || gCamDriver >= (int)gDrivers.size() || !gDrivers[gCamDriver].active) return gNorris;
	return gDrivers[gCamDriver].car;
}

static void NextCamTarget()
{
	gChaseInit = false;
	gTopInit = false;
	if (gMode == MODE_RACE)   // you -> every car in grid order -> you
	{
		int next = gCamOnNorris ? gCamDriver + 1 : 0;
		while (next < (int)gRaceCars.size() && (gRaceCars[next].replaced || gRaceCars[next].gone)) next++;
		gCamOnNorris = next < (int)gRaceCars.size();
		gCamDriver = gCamOnNorris ? next : -1;
		return;
	}
	std::vector<int> order;
	order.push_back(-2);
	order.push_back(gRef);
	for (size_t k = 0; k < gDrivers.size(); k++)
		if (gDrivers[k].active && (int)k != gRef) order.push_back((int)k);
	int cur = gCamOnNorris ? (gCamDriver < 0 ? gRef : gCamDriver) : -2;
	size_t pos = 0;
	for (size_t i = 0; i < order.size(); i++) if (order[i] == cur) pos = i;
	int next = order[(pos + 1) % order.size()];
	gCamOnNorris = next != -2;
	gCamDriver = next < 0 ? -1 : next;
}

void UpdateCamera(glm::mat4& view, glm::mat4& proj)
{
	const CarState& C = CamTarget();
	float aspect = gWidth / (float)std::max(gHeight, 1);
	float nearP = 0.5f, farP = 12000.0f;
	glm::vec3 up(0, 1, 0);
	glm::vec3 fh = glm::normalize(glm::vec3(C.fwd.x, 0, C.fwd.z));
	glm::vec3 r = glm::normalize(glm::cross(fh, up));
	float fovWant = gFov;
	glm::vec3 viewUp = up;

	switch (gCamMode)
	{
	case CAM_FREE:
		gEye = camera.Position;
		view = camera.GetViewMatrix();
		proj = glm::perspective(glm::radians(camera.Zoom), aspect, 1.0f, farP);
		return;
	case CAM_CHASE:
	{
		// the camera direction lags behind the car's heading (smooth swing into corners),
		// distance and field of view grow a little with speed
		if (!gChaseInit)
		{
			gChaseDir = fh;
			gChaseEye = C.pos - fh * 9.0f + up * 2.8f;
			gChaseLook = C.pos + fh * 7.0f + up * 0.9f;
			gChaseInit = true;
		}
		gChaseDir = glm::normalize(glm::mix(gChaseDir, fh, 1.0f - std::exp(-deltaTime * 4.5f)));
		float back = 8.5f + C.speed * 0.012f, height = 2.6f + C.speed * 0.003f;
		glm::vec3 wantEye = C.pos - gChaseDir * back + up * height;
		glm::vec3 wantLook = C.pos + gChaseDir * 7.0f + up * 0.9f;
		float ke = 1.0f - std::exp(-deltaTime * 14.0f);
		gChaseEye = glm::mix(gChaseEye, wantEye, ke);
		gChaseLook = glm::mix(gChaseLook, wantLook, ke);
		float ground = TerrainHeight(gChaseEye.x, gChaseEye.z) + 0.5f;
		if (gChaseEye.y < ground) gChaseEye.y = ground;
		gEye = gChaseEye; gTarget = gChaseLook;
		fovWant = gFov + C.speed * 0.035f;
		break;
	}
	case CAM_ONBOARD:
	{
		gEye = C.pos + up * 1.15f + fh * 0.25f;
		gTarget = gEye + fh * 30.0f - up * 1.0f;
		nearP = 0.2f;
		fovWant = gFov + C.speed * 0.03f;
		break;
	}
	case CAM_OVERVIEW:
	{
		gOrbitAngle += deltaTime * 0.05f;
		gEye = glm::vec3(std::cos(gOrbitAngle) * gOrbitRadius, gOrbitRadius * 0.75f, std::sin(gOrbitAngle) * gOrbitRadius);
		gTarget = glm::vec3(0, 0, 0);
		nearP = 5.0f;
		break;
	}
	case CAM_TOP:
	{
		// looking straight down; the screen's "up" is the (smoothed) heading of the car,
		// the focus point sits a little ahead of the car so you see more of the road in front
		if (!gTopInit) { gTopDir = fh; gTopFocus = C.pos; gTopInit = true; }
		gTopDir = glm::normalize(glm::mix(gTopDir, fh, 1.0f - std::exp(-deltaTime * 6.0f)));
		float h = gTopHeight + C.speed * 0.08f;
		glm::vec3 focusWant = C.pos + gTopDir * (h * 0.25f);
		gTopFocus = glm::mix(gTopFocus, focusWant, 1.0f - std::exp(-deltaTime * 12.0f));
		gEye = gTopFocus + up * h;
		gTarget = gTopFocus;
		viewUp = gTopDir;
		nearP = 1.0f;
		fovWant = 50.0f;
		break;
	}
	case CAM_CARORBIT:
	{
		float a = SDL_GetTicks() / 1000.0f * 0.35f;
		glm::vec3 orbit(std::cos(a) * 7.5f, 2.6f, std::sin(a) * 7.5f);
		if (!gCamOnNorris && gPitState != PIT_NONE)   // in the pit box: stay on the pit lane side, not inside the garage
		{
			glm::vec3 G = gInfieldSide * TrackRight(PitLaneDir(gPitU));
			float into = glm::dot(glm::vec3(orbit.x, 0, orbit.z), G);
			if (into > 0.0f) orbit -= G * (2.0f * into);
		}
		gEye = C.pos + orbit;
		float ground = TerrainHeight(gEye.x, gEye.z) + 0.5f;
		if (gEye.y < ground) gEye.y = ground;
		gTarget = C.pos + up * 0.5f;
		nearP = 0.2f;
		break;
	}
	case CAM_TV:
	{
		// cubic Bezier (de Casteljau, CG5) through 4 control points in the car frame
		float T = std::fmod(SDL_GetTicks() / 1000.0f, 16.0f) / 8.0f;
		float t = (T < 1.0f) ? T : 2.0f - T;
		t = t * t * (3.0f - 2.0f * t);
		glm::vec3 ctrl[4] = {
			C.pos - fh * 45.0f + up * 28.0f + r * 20.0f,
			C.pos - fh * 12.0f + up * 2.5f + r * 22.0f,
			C.pos + fh * 14.0f + up * 2.5f - r * 18.0f,
			C.pos + fh * 45.0f + up * 22.0f - r * 25.0f,
		};
		gEye = EvaluateBezierDeCasteljau<4>(ctrl, t);
		float ground = TerrainHeight(gEye.x, gEye.z) + 1.0f;
		if (gEye.y < ground) gEye.y = ground;
		gTarget = C.pos + up * 0.6f;
		break;
	}
	}
	gFovSmooth += (fovWant - gFovSmooth) * (1.0f - std::exp(-deltaTime * 3.0f));
	view = glm::lookAt(gEye, gTarget, viewUp);
	proj = glm::perspective(glm::radians(gFovSmooth), aspect, nearP, farP);
}

// ------------------------------------------------------------------------------------
// Render
// ------------------------------------------------------------------------------------
void SetCommonLighting(Shader& s)
{
	s.setVec3("lightDir", gLightDir);
	s.setVec3("lightColor", gLightColor);
	s.setVec3("viewPos", gEye);
	s.setVec3("fogColor", gSkyColor);
	s.setFloat("fogDensity", gFogDensity);
}

void render()
{
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	UpdateCamera(gView, gProj);

	// sky: one primary ray per pixel (gradient, sun, clouds), drawn behind everything
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	glDepthMask(GL_FALSE);
	gSkyShader.use();
	gSkyShader.setMat4("invViewProj", glm::inverse(gProj * gView));
	gSkyShader.setVec3("viewPos", gEye);
	gSkyShader.setVec3("lightDir", gLightDir);
	gSkyShader.setVec3("lightColor", gLightColor);
	glBindVertexArray(gSkyVAO);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glDepthMask(GL_TRUE);

	glPolygonMode(GL_FRONT_AND_BACK, gWireframe ? GL_LINE : GL_FILL);
	ComputeCarOccluders();
	glActiveTexture(GL_TEXTURE3);
	glBindTexture(GL_TEXTURE_2D, gShadowTex);

	// terrain (heightmap)
	gTerrainShader.use();
	gTerrainShader.setMat4("view", gView);
	gTerrainShader.setMat4("proj", gProj);
	SetCommonLighting(gTerrainShader);
	SetShadowUniforms(gTerrainShader);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, heightTexID);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, diffuseTexID);
	DrawPlane(gTerrainVAO);

	// track ribbon
	gTrackShader.use();
	gTrackShader.setMat4("view", gView);
	gTrackShader.setMat4("proj", gProj);
	SetCommonLighting(gTrackShader);
	SetShadowUniforms(gTrackShader);
	gTrackShader.setFloat("lapLength", gTrack.length);
	gTrackShader.setFloat("halfWidth", HALF_W);
	gTrackShader.setFloat("kerbWidth", KERB_W);
	gTrackShader.setInt("overlayMode", gOverlay);
	gTrackShader.setBool("showDrs", gShowDrs);
	gTrackShader.setFloat("time", SDL_GetTicks() / 1000.0f);
	gTrackShader.setInt("drsCount", (int)std::min<size_t>(gTrack.drsZones.size(), 4));
	for (size_t z = 0; z < gTrack.drsZones.size() && z < 4; z++)
		gTrackShader.setVec2("drsZones[" + std::to_string(z) + "]", gTrack.drsZones[z]);
	gTrackShader.setBool("pitLane", false);
	for (int i = 0; i < 2; i++)
		gTrackShader.setFloat("drsDetect[" + std::to_string(i) + "]", gDrsDetect[i]);
	glBindVertexArray(gTrackVAO);
	glDrawElements(GL_TRIANGLES, gTrackIndexCount, GL_UNSIGNED_INT, 0);
	// pit lane (same shader, pit markings)
	gTrackShader.setBool("pitLane", true);
	gTrackShader.setFloat("halfWidth", PIT_HALF);
	gTrackShader.setInt("boxCount", (int)std::min<size_t>(gPitBoxes.size(), 12));
	for (size_t k = 0; k < gPitBoxes.size() && k < 12; k++)
		gTrackShader.setFloat("boxU[" + std::to_string(k) + "]", gPitBoxes[k].u);
	gTrackShader.setInt("myBox", gMyBox);
	gTrackShader.setVec2("pitLimit", glm::vec2(gPitLimit0, gPitLimit1));
	glEnable(GL_POLYGON_OFFSET_FILL);
	glPolygonOffset(-1.0f, -2.0f);   // the pit lane wins where it overlaps the track at the entry / exit
	glBindVertexArray(gPitVAO);
	glDrawElements(GL_TRIANGLES, gPitIndexCount, GL_UNSIGNED_INT, 0);
	glDisable(GL_POLYGON_OFFSET_FILL);
	gTrackShader.setBool("pitLane", false);

	// scenery + car + markers
	gObjectShader.use();
	gObjectShader.setMat4("view", gView);
	gObjectShader.setMat4("proj", gProj);
	SetCommonLighting(gObjectShader);
	gObjectShader.setBool("unlit", false);
	gObjectShader.setBool("useTexture", false);
	gObjectShader.setInt("diffuseTex", 2);
	gObjectShader.setFloat("reflectivity", 0.0f);
	gObjectShader.setFloat("sunVisibility", 1.0f);
	gObjectShader.setBool("fence", false);
	gObjectShader.setFloat("ks", 0.1f);
	gObjectShader.setFloat("shininess", 16.0f);
	gObjectShader.setMat4("model", glm::mat4(1));
	glBindVertexArray(gSceneryVAO);
	glDrawArrays(GL_TRIANGLES, 0, gSceneryVertexCount);

	// both cars; in the overview / free camera they grow with the distance so they stay visible
	for (const CarState* cp : VisibleCars())
	{
		const CarState& c = *cp;
		float camDist = glm::length(gEye - c.pos);
		bool far = (gCamMode == CAM_OVERVIEW || gCamMode == CAM_FREE);
		float carScale = far ? glm::clamp(camDist / 120.0f, 1.0f, 12.0f) : 1.0f;
		gObjectShader.setFloat("sunVisibility", 0.25f + 0.75f * ShadowAt(c.pos.x, c.pos.z));
		gObjectShader.setFloat("groundY", c.pos.y);
		if (gUseBlenderCar && !gCarModel.parts.empty())
			DrawBlenderCar(c, carScale, camDist > 45.0f && !c.player);   // simple wheels when far away
		else
			DrawCar(c, carScale);
	}
	DrawPitCrew();
	DrawDebris();
	glBindVertexArray(0);

	// catch fence last: partly transparent wire mesh, no depth writes
	gObjectShader.use();
	gObjectShader.setFloat("sunVisibility", 1.0f);
	gObjectShader.setFloat("reflectivity", 0.0f);
	gObjectShader.setBool("useTexture", false);
	gObjectShader.setBool("fence", true);
	gObjectShader.setFloat("ks", 0.3f);
	gObjectShader.setFloat("shininess", 16.0f);
	gObjectShader.setMat4("model", glm::mat4(1));
	glVertexAttrib3f(2, 0.55f, 0.56f, 0.58f);
	glDepthMask(GL_FALSE);
	glBindVertexArray(gFenceVAO);
	glDrawArrays(GL_TRIANGLES, 0, gFenceCount);
	glDepthMask(GL_TRUE);
	gObjectShader.setBool("fence", false);
	glBindVertexArray(0);

	DrawHud();
}


// ------------------------------------------------------------------------------------
// Input
// ------------------------------------------------------------------------------------
void PrintHelp()
{
	printf("\n=== CG7 Monza - you vs %s (%d %s, FastF1) ===\n"
		"W throttle | S brake (hold when stopped = reverse) | A / D steer\n"
		"R back onto the track | Backspace restart from the grid | cross the line to start the lap\n"
		"1 free camera (arrows, PgUp/PgDn, Shift, right mouse look) | 2 chase | 3 onboard | 4 overview\n"
		"C cycle chase / first person / top-down | 5 TV camera (Bezier) | 6 orbit the car | 7 top-down\n"
		"N cameras follow you / Norris | mouse wheel zoom (top-down: height)\n"
		"Space pause | O overlay (none/speed/throttle-brake) | Z DRS zones | F wireframe\n"
		"B Blender car / box car | P screenshot | H help | Esc quit\n\n",
		gTrack.driver.c_str(), gTrack.year, gTrack.session.c_str());
}

static std::string FormatLap(float t)
{
	if (t <= 0.0f) return "-:--.---";
	char b[32];
	int m = (int)(t / 60.0f);
	snprintf(b, sizeof(b), "%d:%06.3f", m, t - m * 60.0f);
	return b;
}

void UpdateTitle()
{
	if (gMode == MODE_RACE)
	{
		char rb[256];
		snprintf(rb, sizeof(rb), "CG7 Monza %d - RACE %d laps | lap %d/%d | %3.0f km/h G%d%s%s",
			gTrack.year, gRaceLaps, std::min(gLapCount + 1, gRaceLaps), gRaceLaps, gPlayer.speed, gPlayer.gear,
			gPitLimiter ? " | PIT LIMITER" : "", gRacePhase == RACE_FINISHED ? " | FINISHED" : "");
		SDL_SetWindowTitle(gWindow, rb);
		return;
	}
	const char* camNames[] = { "", "free", "chase", "first person", "overview", "TV", "car orbit", "top-down" };
	char sectors[160] = "";
	if (gLapRunning)
	{
		int len = 0;
		for (int k = 0; k < gMySector && k < 2; k++)
		{
			float mine = (k == 0) ? gMySplit[0] : gMySplit[1] - gMySplit[0];
			len += snprintf(sectors + len, sizeof(sectors) - len, " S%d %+.2f", k + 1, mine - gTrack.sector[k]);
		}
	}
	char pit[96] = "";
	if (gPitState == PIT_SERVICE) snprintf(pit, sizeof(pit), " | PIT STOP %.1f s", gPitTimer);
	else if (gPitState != PIT_NONE) snprintf(pit, sizeof(pit), " | BOX - crew has the car");
	else if (gPitLimiter) snprintf(pit, sizeof(pit), " | PIT LIMITER 80");
	if (gLastStop > 0.0f && gPitState == PIT_NONE) snprintf(pit + strlen(pit), sizeof(pit) - strlen(pit), " | last stop %.2f s", gLastStop);
	char trap[64] = "";
	if (gMyTrap > 0.0f) snprintf(trap, sizeof(trap), " | trap %.0f (%s %.0f)", gMyTrap, gTrack.driver.c_str(), gTrack.trapSpeed);
	char buf[640];
	if (gLapRunning)
	{
		float gap = gNorris.dist - gPlayer.dist;
		snprintf(buf, sizeof(buf),
			"You vs %s %s | lap %s  delta %+.2f s  gap %.0f m%s | %3.0f km/h G%d%s%s%s%s | last %s best %s | cam %s%s%s",
			gTrack.driver.c_str(), FormatLap(gTrack.lapTime).c_str(), FormatLap(gLapClock).c_str(), gDelta, gap, sectors,
			gPlayer.speed, gPlayer.gear, gPlayer.drs ? " DRS" : "", gPhys.offTrack ? " OFF TRACK" : "", trap, pit,
			FormatLap(gLastLap).c_str(), FormatLap(gBestLap).c_str(),
			camNames[gCamMode], gCamOnNorris ? (" (" + CamTarget().code + ")").c_str() : "", gPaused ? " | PAUSED" : "");
	}
	else
		snprintf(buf, sizeof(buf),
			"You vs %s %s | drive across the start/finish line to start the lap (W A S D) | %3.0f km/h G%d%s | cam %s%s%s",
			gTrack.driver.c_str(), FormatLap(gTrack.lapTime).c_str(), gPlayer.speed, gPlayer.gear, pit,
			camNames[gCamMode], gCamOnNorris ? (" (" + CamTarget().code + ")").c_str() : "", gPaused ? " | PAUSED" : "");
	SDL_SetWindowTitle(gWindow, buf);
}

void HandleKeyDown(const SDL_KeyboardEvent& key)
{
	if (gMenuOpen)   // session + drivers menu
	{
		const int SET = 5;
		int n = (int)gDrivers.size(), total = SET + n;
		bool shift = (key.keysym.mod & KMOD_SHIFT) != 0;
		int dir = 0;
		switch (key.keysym.sym)
		{
		case SDLK_UP: gMenuSel = (gMenuSel - 1 + total) % total; break;
		case SDLK_DOWN: gMenuSel = (gMenuSel + 1) % total; break;
		case SDLK_LEFT: dir = -1; break;
		case SDLK_RIGHT: dir = 1; break;
		case SDLK_RETURN: case SDLK_KP_ENTER:
			if (gMenuSel < SET)
			{
				gMenuOpen = false;
				if (gMenuMode == MODE_RACE && !gRaceCars.empty()) StartRace(); else StartQuali();
				return;
			}
			// fall through: toggle the ghost
		case SDLK_SPACE:
			if (gMenuSel >= SET && gMenuSel - SET != gRef) gDrivers[gMenuSel - SET].active = !gDrivers[gMenuSel - SET].active;
			break;
		case SDLK_r: if (gMenuSel >= SET) SetReference(gMenuSel - SET); break;
		case SDLK_l:
			if (gMenuSel >= SET)
			{
				Driver& D = gDrivers[gMenuSel - SET];
				gPlayerLivery = D.color;
				gPlayerLivery2 = SecondColour(D.color);
				gPlayer.livery = gPlayerLivery;
				gPlayer.livery2 = gPlayerLivery2;
			}
			break;
		case SDLK_a: for (auto& d : gDrivers) d.active = true; break;
		case SDLK_h: for (auto& d : gDrivers) d.active = false; break;
		case SDLK_m: case SDLK_TAB: case SDLK_ESCAPE: gMenuOpen = false; break;
		}
		if (dir != 0)
		{
			if (gMenuSel == 0 && !gRaceCars.empty()) gMenuMode = gMenuMode == MODE_RACE ? MODE_QUALI : MODE_RACE;
			if (gMenuSel == 1) gRaceLaps = glm::clamp(gRaceLaps + dir * (shift ? 5 : 1), 1, gRaceTotalLaps);
			if (gMenuSel == 2 && !gRaceCars.empty())
			{
				int m = (int)gRaceCars.size() + 1;   // -1 .. size-1
				gRaceSlot = ((gRaceSlot + 1 + dir) % m + m) % m - 1;
			}
			if (gMenuSel == 3) gStartCompound = (gStartCompound + dir + 3) % 3;
		}
		if (gCamOnNorris && gMode == MODE_QUALI && gCamDriver >= 0 && gCamDriver != gRef && !gDrivers[gCamDriver].active) gCamDriver = -1;
		if (gMode == MODE_QUALI) UpdateNorris(0.0f);
		return;
	}
	if (gReportView >= 0)   // image viewer
	{
		int n = (int)gReportTex.size();
		if (key.keysym.sym == SDLK_RIGHT) gReportView = (gReportView + 1) % n;
		else if (key.keysym.sym == SDLK_LEFT) gReportView = (gReportView - 1 + n) % n;
		else if (key.keysym.sym == SDLK_ESCAPE || key.keysym.sym == SDLK_i) gReportView = -1;
		return;
	}
	if (key.keysym.sym == SDLK_i)
	{
		if (!gReportTex.empty() && gReportState == 2) gReportView = 0;   // show the last report again
		if (key.keysym.mod & KMOD_SHIFT || gReportTex.empty()) StartReport();
		return;
	}
	if (key.keysym.sym == SDLK_t)
	{
		gNextCompound = (gNextCompound + 1) % 3;
		return;
	}
	if (gMode == MODE_RACE && gRacePhase == RACE_FINISHED && (key.keysym.sym == SDLK_RETURN || key.keysym.sym == SDLK_KP_ENTER))
	{
		StartRace();
		for (auto t : gReportTex) glDeleteTextures(1, &t);
		gReportTex.clear(); gReportSize.clear(); gReportTitle.clear(); gReportState = 0;
		return;
	}
	switch (key.keysym.sym)
	{
	case SDLK_1: gCamMode = CAM_FREE; break;
	case SDLK_2: gCamMode = CAM_CHASE; gChaseInit = false; break;
	case SDLK_3: gCamMode = CAM_ONBOARD; break;
	case SDLK_4: gCamMode = CAM_OVERVIEW; break;
	case SDLK_5: gCamMode = CAM_TV; break;
	case SDLK_7: gCamMode = CAM_TOP; gTopInit = false; break;
	case SDLK_6: gCamMode = CAM_CARORBIT; break;
	case SDLK_c:            // cycle the driving cameras: chase -> first person -> top-down
		if (gCamMode == CAM_CHASE) gCamMode = CAM_ONBOARD;
		else if (gCamMode == CAM_ONBOARD) gCamMode = CAM_TOP;
		else gCamMode = CAM_CHASE;
		gChaseInit = false;
		gTopInit = false;
		break;
	case SDLK_n: NextCamTarget(); break;
	case SDLK_m: case SDLK_TAB: gMenuOpen = true; gMenuSel = 0; gMenuMode = gMode; break;
	case SDLK_SPACE: gPaused = !gPaused; break;
	case SDLK_r:            // back onto the track at the nearest point, standing still
		ResetPlayer(gPlayer.dist);
		break;
	case SDLK_BACKSPACE:    // restart from the grid, the lap has to be started again
		if (gMode == MODE_RACE) { StartRace(); break; }
		ResetPlayer(gTrack.length - 250.0f);
		ClearDebris();
		gLapRunning = false;
		gLapClock = 0.0f;
		gCheckpoint = false;
		gDelta = 0.0f;
		break;
	case SDLK_o: gOverlay = (gOverlay + 1) % 3; break;
	case SDLK_f: gWireframe = !gWireframe; break;
	case SDLK_h: PrintHelp(); break;
	case SDLK_p: gRequestShot = true; break;
	case SDLK_b: gUseBlenderCar = !gUseBlenderCar; break;
	case SDLK_z: gShowDrs = !gShowDrs; break;
	}
}

void HandleMouseMotion(const SDL_MouseMotionEvent& motion)
{
	if (gCamMode == CAM_FREE && gRightDown)
		camera.ProcessMouseMovement((float)motion.xrel, (float)-motion.yrel);
}

void HandleMouseWheel(const SDL_MouseWheelEvent& wheel)
{
	if (gCamMode == CAM_FREE)
		camera.ProcessMouseScroll((float)wheel.y);
	else if (gCamMode == CAM_OVERVIEW)
		gOrbitRadius = glm::clamp(gOrbitRadius * (wheel.y > 0 ? 0.9f : 1.1f), 200.0f, 5000.0f);
	else if (gCamMode == CAM_TOP)
		gTopHeight = glm::clamp(gTopHeight * (wheel.y > 0 ? 0.9f : 1.1f), 12.0f, 400.0f);
	else
		gFov = glm::clamp(gFov - wheel.y * 3.0f, 10.0f, 80.0f);
}

void HandleMouseButton(const SDL_MouseButtonEvent& button, bool down)
{
	if (button.button == SDL_BUTTON_RIGHT)
	{
		gRightDown = down;
		SDL_SetRelativeMouseMode((down && gCamMode == CAM_FREE) ? SDL_TRUE : SDL_FALSE);
	}
}
