#pragma once
// CG7 Monza - shared declarations of all modules: types, constants, global state (extern), functions.
// The global variables are defined once in Globals.cpp.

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
};
extern TrackData gTrack;
const float HALF_W = 6.5f;
// half track width (Monza is ~13 m wide)
const float KERB_W = 1.5f;
const float APRON_W = 4.0f;
extern SDL_Window* gWindow;
extern SDL_GLContext gContext;
extern int gWidth, gHeight;
extern Shader gTerrainShader, gTrackShader, gObjectShader, gHudShader, gSkyShader, gDebrisShader;
extern GLuint gSkyVAO;
extern GLuint gFenceVAO, gFenceVBO;
extern int gFenceCount;
extern std::vector<float> gBarrierOff[2];
extern std::vector<OBB> gOccluders;
extern bool gRecordOccluders;
extern GLuint gShadowTex;
extern std::vector<unsigned char> gShadowCPU;
const int SHADOW_RES = 2048;
extern std::vector<glm::mat4> gOccInv;
extern GLuint gTerrainVAO, gTerrainVBO, gTerrainEBO;
extern GLuint heightTexID, diffuseTexID;
extern int xRes, zRes;
extern GLuint gTrackVAO, gTrackVBO, gTrackEBO;
extern int gTrackIndexCount;
extern GLuint gCubeVAO, gCubeVBO;
extern GLuint gCylVAO, gCylVBO;
extern int gCylCount;
extern PartModel gCarModel, gTyreModel;
extern bool gUseBlenderCar;
extern PartModel gWheelModel;
extern glm::mat4 gWheelFix;
extern float gWheelWidthUnit;
extern bool gShowDrs;
extern glm::mat4 gTyreFix;
extern GLuint gSceneryVAO, gSceneryVBO;
extern int gSceneryVertexCount;
extern GLuint gQuadVAO, gQuadVBO;
extern GLuint gMapVAO, gMapVBO;
extern int gMapCount;
extern glm::vec2 gMapCenter;
extern float gMapScale;
extern std::vector<unsigned char> gHeightCPU;
extern int gHW, gHH;
// ------------------------------------------------------------------------------------
// Camera / state
// ------------------------------------------------------------------------------------
enum CamMode { CAM_FREE = 1, CAM_CHASE, CAM_ONBOARD, CAM_OVERVIEW, CAM_TV, CAM_CARORBIT, CAM_TOP };
extern CamMode gCamMode;
extern Camera camera;
extern glm::vec3 gEye, gTarget;
extern glm::vec3 gChaseEye, gChaseLook;
extern bool gChaseInit;
extern float gOrbitAngle, gOrbitRadius;
extern float gFov;
extern bool gRightDown;
extern float deltaTime;
extern bool gPaused, gWireframe;
extern int gOverlay;
extern glm::vec3 gChaseDir;
extern float gFovSmooth;
extern float gTopHeight;
extern glm::vec3 gTopDir, gTopFocus;
extern bool gTopInit;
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
extern CarState gNorris;
extern CarState gPlayer;
extern bool gCamOnNorris;
// N: the cameras follow a rival instead of you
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
extern std::vector<Driver> gDrivers;
extern int gRef;
extern int gCamDriver;
extern bool gMenuOpen;
extern int gMenuSel;
extern glm::vec3 gPlayerLivery, gPlayerLivery2;
extern GLuint gTextVAO, gTextVBO;
extern float gAutoLatOffset;
// autopilot: drive off the racing line (suspension test)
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
extern std::vector<DebrisParticle> gDebris;
extern GLuint gDebrisVAO, gDebrisVBO;
extern int gDebrisLapClearCount;
extern float gDebrisAcc[4];
// fractional particles per wheel
const size_t MAX_DEBRIS = 4000;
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
};
extern PlayerPhysics gPhys;
extern bool gLapRunning;
extern float gLapClock;
extern float gLastLap, gBestLap;
extern int gLapCount;
extern bool gCheckpoint;
extern float gDelta;
extern bool gAutopilot;
extern float gMySplit[2];
extern int gMySector;
extern float gMySectorTimes[3];
extern float gMyTrap;
extern float gDrsDetect[2];
extern float gInfieldSide;
// +1: the infield is on the right of the driving direction
const float PIT_OFF = 26.0f;
// lateral distance of the pit lane centre from the racing line
const float PIT_HALF = 4.5f;
// half width of the pit lane
const float PIT_RAMP = 160.0f;
// length of the entry / exit roads
const float PIT_SPEED = 80.0f / 3.6f;
const float BOX_LAT = 1.6f;
// you stop 1.6 m from the lane centre, towards the garages
const float PIT_BOX_LEN = 14.0f;
const int PIT_BOXES = 10, MY_BOX = 4;
const float PIT_SERVICE_TIME = 2.3f;
extern float gPitEntry;
extern float gPitLength;
extern float gPitLimit0, gPitLimit1;
extern float gPitBox0;
extern std::vector<float> gPitProfile;
const float PIT_PROFILE_STEP = 5.0f;
struct PitBox { std::string team; glm::vec3 color; float u, lat; };
extern std::vector<PitBox> gPitBoxes;
extern int gMyBox;
// ---- race mode (the real 2024 race replayed, you start on the grid) ----
enum GameMode { MODE_QUALI, MODE_RACE };
extern GameMode gMode, gMenuMode;
enum RacePhase { RACE_LIGHTS, RACE_RUNNING, RACE_FINISHED };
extern RacePhase gRacePhase;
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
extern std::vector<RaceCar> gRaceCars;
extern float gRaceTime;
extern float gLightsHold;
extern int gRaceTotalLaps, gRaceLaps, gRaceSlot;
extern float gFlagTime;
extern bool gPlayerFinished;
extern float gPlayerFinishTime;
extern int gPlayerFinishLaps, gPrevLapCount;
extern float gPlayerRaceDist;
extern std::vector<float> gPlayerCp;
extern float gTimeScale;
// --racetest runs faster than real time
// ---- your tyres: wear, grip loss, punctures (compounds as in F1: soft / medium / hard) ----
// slicks (soft / medium / hard) for a dry track, intermediates (green) for a damp or wet track,
// full wets (blue) for standing water
enum Compound { TYRE_SOFT = 0, TYRE_MEDIUM = 1, TYRE_HARD = 2, TYRE_INTER = 3, TYRE_WET = 4, TYRE_COUNT = 5 };
const char* const kCompoundName[TYRE_COUNT] = { "SOFT", "MEDIUM", "HARD", "INTERMEDIATE", "WET" };
const float kCompoundGrip[TYRE_COUNT] = { 1.05f, 1.00f, 0.95f, 0.88f, 0.80f };
// grip when new on a dry track
const float kCompoundWear[TYRE_COUNT] = { 0.45f, 0.28f, 0.20f, 0.30f, 0.32f };
// % tread per km at normal load (medium ~ 25 laps of Monza)
struct TyreSet
{
	int compound = TYRE_MEDIUM;
	float cond[4] = { 1, 1, 1, 1 };     // 1 = new .. 0 = worn out (FR, FL, RR, RL)
	bool flat[4] = { false, false, false, false };
	float km = 0.0f;
};
extern TyreSet gTyres;
// ---- weather and time of day (Weather.cpp) ----
enum WeatherKind { WX_DRY = 0, WX_CLOUDY, WX_LIGHT_RAIN, WX_HEAVY_RAIN, WX_VARIABLE, WX_COUNT };
const char* const kWeatherName[WX_COUNT] = { "DRY", "CLOUDY", "LIGHT RAIN", "HEAVY RAIN", "VARIABLE" };
extern int gWeather;                 // chosen in the menu or with K
extern float gTimeOfDay;             // local time in hours (15.0 = the race start)
extern bool gTimeLapse;              // U: the clock runs 120x
extern float gRain, gCloud;          // now: rain intensity 0..1, cloud cover 0..1
extern float gRainTarget, gCloudTarget;
extern float gWetness;               // water on the track 0 (dry) .. 1 (standing water)
extern float gSunHeight;             // sin of the sun elevation (< 0: below the horizon)
extern glm::vec3 gAmbientTint, gSkyZenith;
extern float gVariableTimer;
extern int gStartCompound, gNextCompound;
extern float gTyreWearMul;
extern float gTyreFront, gTyreRear, gTyreAvg;
extern int gPunctures, gPitStops;
extern float gSimClock;
// ---- session recording for the report (key I) ----
struct TelSample { int lap; float dist, time, speed, throttle; bool brake; int gear; float cond; };
extern std::vector<TelSample> gTel;
struct LapRecord { int lap; float time; int compound; float cond; bool pitted; bool flat; };
extern std::vector<LapRecord> gLapRecords;
extern bool gLapPitted, gLapFlat;
extern int gRecLapCount;
extern float gRecTimer;
extern std::atomic<int> gReportState;
extern std::vector<GLuint> gReportTex;
extern std::vector<glm::ivec2> gReportSize;
extern std::vector<std::string> gReportTitle;
extern int gReportView;
extern std::string gReportDir;
struct ResultRow { std::string code; glm::vec3 color; int laps; float time; bool dnf; bool you; };
extern std::vector<ResultRow> gResults;
enum PitState { PIT_NONE, PIT_STOPPING, PIT_SERVICE, PIT_RELEASE };
extern PitState gPitState;
extern float gPitTimer, gPitU, gPitStartU, gPitLat0, gLastStop;
extern float gCrewBlend;
extern bool gPitLimiter;
extern bool gAutoPit;
extern GLuint gPitVAO, gPitVBO, gPitEBO;
extern int gPitIndexCount;
extern float gMapRot;
extern glm::vec3 gLightDir;
extern glm::vec3 gLightColor;
extern glm::vec3 gSkyColor;   // horizon colour of the sky = fog colour
extern float gFogDensity;
struct SV;
struct CarState;
extern glm::mat4 gView, gProj;
extern int gShotCounter;
extern bool gRequestShot;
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
// ------------------------------------------------------------------------------------
// Static scenery baked into one mesh: trees (Monza park), grandstands, pit building,
// start gantry and corner marker boards. One draw call.
// ------------------------------------------------------------------------------------
struct SV { glm::vec3 p, n, c; };
// closest point of the centerline (searched around the previous index)
struct TrackProj { int i = 0; float t = 0; float lateral = 0; float centreY = 0; float dist = 0; };
// ------------------------------------------------------------------------------------
// Your car: simple F1-like vehicle model
//   - power limited thrust (~950 W/kg) capped by traction, aero drag (less with DRS open)
//   - braking that gets stronger with speed (downforce), up to ~5 g
//   - lateral grip that grows with speed, speed-sensitive keyboard steering,
//     understeer + scrub when you ask for more than the tyres can give
//   - grass / gravel: less grip, more drag
// ------------------------------------------------------------------------------------
const float WHEELBASE = 3.6f;
// ------------------------------------------------------------------------------------
// Cameras
// ------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------
// Blender F1 car (F1CAR.blend) + tyre (F1Tyre.blend)
// ------------------------------------------------------------------------------------
// The car file is modelled with the nose along +X (Blender), z up, 3.38 units long and
// has no wheels. After the OBJ export (Y up) the nose is still +X and the lateral axis is z.
const float CAR_SCALE = 1.665f;
// 3.38 units -> 5.63 m, the length of a current F1 car
const float CAR_AXLE_MID_X = -1.785f;
// middle of the wheelbase (model units)
const float WHEEL_R = 0.36f / CAR_SCALE;
// 18" F1 wheel: 0.72 m diameter
struct WheelSlot { glm::vec3 pos; float width; };
const WheelSlot kWheels[4] = {
	// F1 rules: 2.0 m overall width, front tyres 305 mm wide, rear 405 mm, wheelbase ~3.6 m
	{ { -0.82f, WHEEL_R,  0.52f }, 0.305f / CAR_SCALE },   // front
	{ { -0.82f, WHEEL_R, -0.52f }, 0.305f / CAR_SCALE },
	{ { -2.75f, WHEEL_R,  0.50f }, 0.405f / CAR_SCALE },   // rear
	{ { -2.75f, WHEEL_R, -0.50f }, 0.405f / CAR_SCALE },
};
extern float gTyreWidthUnit;
// hierarchical model: track frame -> car (Blender body) -> wheel slot -> spin -> tyre / rim / spokes
// ------------------------------------------------------------------------------------
// Ground contact: the height of the surface that is drawn at a point (track ribbon with kerbs and
// verges, pit lane, terrain mesh) - the highest one wins, exactly like in the picture.
// ------------------------------------------------------------------------------------
enum Surface { SURF_GRASS, SURF_ASPHALT, SURF_KERB, SURF_PIT };

// ---- functions (defined in the module named in the comment) ----
// main.cpp
void SaveScreenshot(const char* path);
int main(int argc, char* args[]);
bool init();
bool initGL();
void close();
// Track.cpp
bool LoadTrack(const char* path);
bool LoadTexture(const char* filename, GLuint& texID, GLint wrap);
bool LoadHeightCPU(const char* filename);
float TerrainHeight(float x, float z);
GLuint CreatePlane(GLuint& VBO, GLuint& EBO);
void DrawPlane(GLuint vaoID);
glm::vec3 TrackTangent(int i);
glm::vec3 TrackRight(const glm::vec3& tangent);
void BuildTrackMesh();
void BuildCube();
void DrawBox(const glm::mat4& model, const glm::vec3& color);
void AddBox(std::vector<SV>& out, const glm::vec3& center, const glm::vec3& right, const glm::vec3& up,
	const glm::vec3& fwd, const glm::vec3& size, const glm::vec3& color);
float DistanceToTrack(const glm::vec3& p, int* nearest = nullptr);
float WrapDist0(float d);
void BuildScenery();
void AddQuad(std::vector<SV>& v, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
	const glm::vec3& n, const glm::vec3& col);
void BuildBarriers(std::vector<SV>& v);
void BakeStaticShadows();
float ShadowAt(float x, float z);
float WrapDist(float d);
int IndexAtDist(float d, float& frac);
glm::vec3 TrackPosAtDist(float d);
float NorrisSpeedAtDist(float d);
float CurvatureAt(int i);
TrackProj ProjectOnTrack(const glm::vec3& p, int hint);
int TrackIndexAtDist(float d);
float TerrainMeshHeight(float x, float z);
float SurfaceHeight(const glm::vec3& p, int hint, Surface* kind);
// PitLane.cpp
float PitU(float dist);
float PitOffset(float u);
void LoadPitLane();
float BoxLat();
glm::vec3 PitLanePos(float u, float extraLat = 0.0f);
glm::vec3 PitLaneDir(float u);
float MyBoxU();
void SetupPit();
void BuildPitLane();
void PitDrive(float h, float& v, glm::vec3& fwd);
void UpdatePitAnimation();
void DrawPerson(const glm::vec3& pos, const glm::vec3& face, float crouch, const glm::vec3& shirt);
void DrawBeam(const glm::vec3& a, const glm::vec3& b, float thick, const glm::vec3& col);
void DrawPitCrew();
// Drivers.cpp
glm::vec3 SecondColour(const glm::vec3& c);
bool LoadDrivers();
void SetReference(int i);
float GhostTimeAtDist(const Driver& D, float d);
float NorrisTimeAtDist(float d);
glm::vec3 CatmullRom(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u);
glm::vec3 CatmullRomTangent(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u);
void UpdateGhost(Driver& D, float dt);
void UpdateNorris(float dt);
// Race.cpp
bool LoadRace();
bool RaceSample(const RaceCar& rc, float t, glm::vec3& pos, glm::vec3& tan, float* ch);
float ContinuousRaceDist(float prev, float lapDist, float expected);
void RecordCheckpoints(std::vector<float>& cp, float raceDist, float t);
void StartRace();
void StartQuali();
void BuildResults();
void UpdateRace(float dt);
// Physics.cpp
float GripAt(float v);
float MaxSteer(float v);
void ResetPlayer(float dist);
void Autopilot(float& thr, float& brk, float& steer);
void ReadDriverInput(const Uint8* keys, float dt);
void NewTyres(int compound);
float TyreGrip(float c, bool flat);
void TyreFactors();
void WearTyres(float h, float v, float latA, float longA, float scrub, bool offTrack, bool kerb, float throttle, float brake);
void StepPlayer(float h);
void SimulateLap();
void UpdateSuspension(CarState& c, float dt, int hint);
// CarRender.cpp
glm::mat4 CarMatrix(const CarState& c, float scale);
void DrawCar(const CarState& c, float scale);
void BuildCylinder();
void LoadBlenderModels();
glm::mat4 CarModelMatrix(const CarState& c, float scale);
std::vector<const CarState*> VisibleCars();
std::vector<const CarState*> ShadowCars();
void ComputeCarOccluders();
void SetShadowUniforms(Shader& s);
glm::vec3 LiveryColor(const ModelPart& p, const CarState& c);
void DrawBlenderCar(const CarState& c, float scale, bool lowDetail = false);
// Debris.cpp
void ClearDebris();
float Rand01();
void SpawnParticle(DebrisType type, const glm::vec3& pos, const glm::vec3& vel, float ground);
void EmitDebris(float dt);
void UpdateDebris(float dt);
void DrawDebris();
// Hud.cpp
void BuildHud();
void HudRect(float x, float y, float w, float h, const glm::vec4& color);
const unsigned char* Glyph(char ch);
float DrawText(float x, float y, float px, const std::string& text, const glm::vec4& color);
void DrawTyreWidget();
void DrawReportOverlay();
glm::vec4 CompoundColour(const std::string& c);
void DrawRaceHud();
void DrawDriverMenu();
void DrawCarLabels();
void DrawTimingTower();
void DrawHud();
std::string FormatLap(float t);
// Weather.cpp
void SetWeather(int w, bool instant);
void SetTimeOfDay(float hours);
void UpdateEnvironment(float dt);
void ApplyLighting();
void RequestShadowBake();
void PollShadowBake();
void UpdateRain(float dt);
void DrawRain();
void SetEnvironmentUniforms(Shader& s);
float WetGrip(int compound, float wet);
float CompoundWearFactor(int compound, float wet);
float AquaplaneFactor(float v);
std::string ClockText();
void DrawWeatherWidget();
// Report.cpp
void StartReport();
void LoadReportImages();
// Render.cpp
const CarState& CamTarget();
void NextCamTarget();
void UpdateCamera(glm::mat4& view, glm::mat4& proj);
void SetCommonLighting(Shader& s);
void render();
// Input.cpp
void PrintHelp();
void UpdateTitle();
void HandleKeyDown(const SDL_KeyboardEvent& key);
void HandleMouseMotion(const SDL_MouseMotionEvent& motion);
void HandleMouseWheel(const SDL_MouseWheelEvent& wheel);
void HandleMouseButton(const SDL_MouseButtonEvent& button, bool down);
