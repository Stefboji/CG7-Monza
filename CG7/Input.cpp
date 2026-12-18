// CG7 Monza - Input.cpp: keyboard and mouse, window title, help text
#include "Monza.h"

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
		"B Blender car / box car | P screenshot | H help | Esc quit\n"
		"T tyre for the next stop (soft / medium / hard / intermediate / wet)\n"
		"K weather (dry / cloudy / light rain / heavy rain / variable) | [ ] time of day -/+ 1 h | U time-lapse\n\n",
		gTrack.driver.c_str(), gTrack.year, gTrack.session.c_str());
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
		const int SET = 7;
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
			if (gMenuSel == 3) gStartCompound = (gStartCompound + dir + TYRE_COUNT) % TYRE_COUNT;
			if (gMenuSel == 4) SetWeather(gWeather + dir, true);
			if (gMenuSel == 5) SetTimeOfDay(gTimeOfDay + dir * (shift ? 0.25f : 1.0f));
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
		gNextCompound = (gNextCompound + 1) % TYRE_COUNT;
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
	case SDLK_k: SetWeather(gWeather + 1, false); printf("Weather: %s\n", kWeatherName[gWeather]); break;   // changes over ~30 s
	case SDLK_LEFTBRACKET: SetTimeOfDay(gTimeOfDay - 1.0f); break;
	case SDLK_RIGHTBRACKET: SetTimeOfDay(gTimeOfDay + 1.0f); break;
	case SDLK_u: gTimeLapse = !gTimeLapse; break;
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
