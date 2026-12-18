// CG7 Monza - Render.cpp: cameras and the 3D frame (sky, terrain, track, scenery, cars, fence, HUD)
#include "Monza.h"

// N cycles the camera target: you -> the reference rival -> the other rivals on track -> you
const CarState& CamTarget()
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

void NextCamTarget()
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
	SetEnvironmentUniforms(s);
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
	SetEnvironmentUniforms(gSkyShader);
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

	DrawRain();
	DrawHud();
}
