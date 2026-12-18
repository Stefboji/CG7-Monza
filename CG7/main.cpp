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
// CG7 Monza - main.cpp: program start: window and OpenGL context, loading everything, the main loop, screenshots
#include "Monza.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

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
	bool autoshot = false, simlap = false, racetest = false, tyretest = false, wetlap = false, weathertest = false;
	for (int i = 1; i < argc; i++)
	{
		std::string a = args[i];
		if (a == "--autoshot") autoshot = true;
		if (a == "--simlap") simlap = true;
		if (a == "--pittest") gAutoPit = true;
		if (a == "--racetest") racetest = true;
		if (a == "--tyretest") tyretest = true;
		if (a == "--wetlap") wetlap = true;
		if (a == "--weathertest") weathertest = true;
	}
	if (!init())
		return 1;
	PrintHelp();
	ResetPlayer(gTrack.length - 250.0f);   // on the main straight, 250 m before the line
	UpdateNorris(0.0f);

	if (wetlap)   // one lap on every compound on a dry, a damp and a wet track (tests the wet grip)
	{
		float times[3][TYRE_COUNT];
		const float wets[3] = { 0.0f, 0.45f, 1.0f };
		for (int k = 0; k < 3; k++)
			for (int c = 0; c < TYRE_COUNT; c++)
			{
				ResetPlayer(gTrack.length - 250.0f);
				gLapRunning = false; gLapClock = 0.0f; gCheckpoint = false; gDelta = 0.0f; gLastLap = 0.0f;
				NewTyres(c);
				gWetness = wets[k];
				printf("--- %s, track wetness %.2f\n", kCompoundName[c], wets[k]);
				SimulateLap();
				times[k][c] = gLastLap;
			}
		printf("\nWETLAP           dry     damp(0.45)  wet(1.0)\n");
		for (int c = 0; c < TYRE_COUNT; c++)
			printf("WETLAP %-12s %7.3f  %7.3f  %7.3f\n", kCompoundName[c], times[0][c], times[1][c], times[2][c]);
		close();
		return 0;
	}

	if (simlap)   // drive one lap with the autopilot without rendering (tests the car model)
	{
		SimulateLap();
		close();
		return 0;
	}

	// --autoshot: the autopilot drives, the cameras are switched and screenshots are saved
	gAutopilot = autoshot || gAutoPit || racetest || tyretest || weathertest;
	if (weathertest)
		for (auto& d : gDrivers)
			if (d.code == "LEC" || d.code == "PIA" || d.code == "VER" || d.code == "HAM") d.active = true;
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
			UpdateEnvironment(simDt);
			UpdateRain(deltaTime);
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
		if (weathertest)   // weather and time of day: set a state, wait for the shadows, screenshot
		{
			struct WS { float hour; int wx; CamMode cam; const char* file; };
			static const WS ws[] = {
				{ 13.0f, WX_DRY, CAM_CHASE, "wx_noon.bmp" },          { 19.6f, WX_DRY, CAM_CHASE, "wx_sunset.bmp" },
				{ 21.5f, WX_DRY, CAM_CHASE, "wx_night.bmp" },         { 15.0f, WX_CLOUDY, CAM_TV, "wx_cloudy.bmp" },
				{ 15.0f, WX_HEAVY_RAIN, CAM_CHASE, "wx_rain_chase.bmp" }, { 15.0f, WX_HEAVY_RAIN, CAM_ONBOARD, "wx_rain_onboard.bmp" },
				{ 15.0f, WX_HEAVY_RAIN, CAM_TV, "wx_rain_tv.bmp" },   { 18.0f, WX_LIGHT_RAIN, CAM_CHASE, "wx_light_rain.bmp" },
				{ 18.0f, WX_LIGHT_RAIN, CAM_CARORBIT, "wx_light_rain_orbit.bmp" },
			};
			static int wi = 0;
			static float wt = 0.0f;
			wt += deltaTime;
			if (wi < (int)(sizeof(ws) / sizeof(ws[0])))
			{
				if (wt < deltaTime * 1.5f)
				{
					SetTimeOfDay(ws[wi].hour);
					SetWeather(ws[wi].wx, true);
					NewTyres(ws[wi].wx >= WX_LIGHT_RAIN ? (ws[wi].wx == WX_HEAVY_RAIN ? TYRE_WET : TYRE_INTER) : TYRE_MEDIUM);
					gCamMode = ws[wi].cam;
					gChaseInit = false;
				}
				if (wt > 4.0f)
				{
					render();
					SaveScreenshot(ws[wi].file);
					printf("  %s: %s %s, sun height %.2f, wetness %.2f, %.0f km/h\n", ws[wi].file, ClockText().c_str(), kWeatherName[gWeather], gSunHeight, gWetness, gPlayer.speed);
					wi++;
					wt = 0.0f;
				}
			}
			else quit = true;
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
	ApplyLighting();      // sun position for the time of day, before the shadows are baked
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
