// CG7 Monza - Weather.cpp: weather (dry / cloudy / rain), water on the track, time of day (sun position and
// colour, sky, fog, ambient light), rain drops, re-baking the ray traced shadows when the sun moves,
// and the grip of the five tyre compounds on a dry / damp / wet track
#include "Monza.h"
#include <future>

// ------------------------------------------------------------------------------------
// Tyres in the wet: grip of each compound at track wetness 0, 0.25, 0.5, 0.75, 1 (linear in between).
// Slicks are best when dry and fall away fast; intermediates win on a damp track, full wets in
// standing water. The crossovers (~0.2 slick -> inter, ~0.75 inter -> wet) are where you should pit.
// ------------------------------------------------------------------------------------
float WetGrip(int compound, float wet)
{
	static const float table[TYRE_COUNT][5] = {
		{ 1.05f, 0.86f, 0.70f, 0.58f, 0.50f },   // soft
		{ 1.00f, 0.83f, 0.67f, 0.56f, 0.48f },   // medium
		{ 0.95f, 0.79f, 0.64f, 0.53f, 0.46f },   // hard
		{ 0.88f, 0.87f, 0.83f, 0.76f, 0.68f },   // intermediate
		{ 0.80f, 0.79f, 0.78f, 0.77f, 0.75f },   // full wet
	};
	float x = glm::clamp(wet, 0.0f, 1.0f) * 4.0f;
	int i = std::min((int)x, 3);
	return glm::mix(table[compound][i], table[compound][i + 1], x - i);
}

// wear multiplier: water cools the tyres. Slicks wear less in the wet; intermediates and wets
// overheat on a dry track and lose their tread several times faster.
float CompoundWearFactor(int compound, float wet)
{
	wet = glm::clamp(wet, 0.0f, 1.0f);
	if (compound == TYRE_INTER) return 1.0f + 5.0f * std::max(0.0f, 0.35f - wet) / 0.35f;
	if (compound == TYRE_WET) return 1.0f + 8.0f * std::max(0.0f, 0.6f - wet) / 0.6f;
	return 1.0f - 0.4f * wet;
}

// standing water at high speed: the tyre rides on the water film (aquaplaning). Deep grooves
// (wets) clear the water, slicks have none.
float AquaplaneFactor(float v)
{
	float water = glm::smoothstep(0.55f, 1.0f, gWetness);
	float k = gTyres.compound == TYRE_WET ? 0.05f : gTyres.compound == TYRE_INTER ? 0.18f : 0.40f;
	return 1.0f - water * glm::smoothstep(40.0f, 80.0f, v) * k;
}

// ------------------------------------------------------------------------------------
// Weather
// ------------------------------------------------------------------------------------
static void WeatherTargets(int w, float& cloud, float& rain)
{
	switch (w)
	{
	case WX_CLOUDY:     cloud = 0.85f; rain = 0.0f;  break;
	case WX_LIGHT_RAIN: cloud = 0.92f; rain = 0.35f; break;
	case WX_HEAVY_RAIN: cloud = 1.0f;  rain = 1.0f;  break;
	default:            cloud = 0.15f; rain = 0.0f;  break;
	}
}

// how wet the track gets in this rain (light rain: damp, heavy rain: standing water)
static float WetnessFor(float rain) { return rain > 0.02f ? std::min(1.0f, 0.25f + 0.8f * rain) : 0.0f; }

static int RandomWeather()
{
	float r = (float)std::rand() / RAND_MAX;
	return r < 0.35f ? WX_DRY : r < 0.6f ? WX_CLOUDY : r < 0.85f ? WX_LIGHT_RAIN : WX_HEAVY_RAIN;
}

// instant: the sky, the rain and the track are set at once (menu); otherwise they change over
// the next half minute and the track gets wet / dries out by itself (K in the car)
void SetWeather(int w, bool instant)
{
	gWeather = (w % WX_COUNT + WX_COUNT) % WX_COUNT;
	int now = gWeather;
	if (gWeather == WX_VARIABLE)
	{
		now = instant ? RandomWeather() : (gRainTarget > 0.0f ? WX_DRY : WX_LIGHT_RAIN);   // something changes
		gVariableTimer = 60.0f + 120.0f * (float)std::rand() / RAND_MAX;
	}
	WeatherTargets(now, gCloudTarget, gRainTarget);
	if (instant)
	{
		gCloud = gCloudTarget;
		gRain = gRainTarget;
		gWetness = WetnessFor(gRain);
	}
	ApplyLighting();
}

void SetTimeOfDay(float hours)
{
	gTimeOfDay = std::fmod(std::fmod(hours, 24.0f) + 24.0f, 24.0f);
	ApplyLighting();
}

static float Approach(float x, float target, float rate)
{
	return x < target ? std::min(target, x + rate) : std::max(target, x - rate);
}

// runs with the simulation time: clouds and rain move to their targets, water builds up / dries
void UpdateEnvironment(float dt)
{
	if (gWeather == WX_VARIABLE)
	{
		gVariableTimer -= dt;
		if (gVariableTimer <= 0.0f)
		{
			WeatherTargets(RandomWeather(), gCloudTarget, gRainTarget);
			gVariableTimer = 60.0f + 120.0f * (float)std::rand() / RAND_MAX;
		}
	}
	gCloud = Approach(gCloud, gCloudTarget, dt * 0.05f);
	gRain = Approach(gRain, gRainTarget, dt * 0.04f);

	float target = WetnessFor(gRain);
	if (gWetness < target)
		gWetness = std::min(target, gWetness + dt * 0.03f * (0.5f + gRain));   // heavy rain: wet in ~25 s
	else
	{
		float sun = std::max(gSunHeight, 0.0f) * (1.0f - gCloud);
		gWetness = std::max(target, gWetness - dt * 0.003f * (0.4f + sun));    // dries in a few minutes
	}
	if (gTimeLapse) gTimeOfDay = std::fmod(gTimeOfDay + dt * 120.0f / 3600.0f, 24.0f);
	ApplyLighting();
	PollShadowBake();
}

// ------------------------------------------------------------------------------------
// Time of day: the sun's position over Monza (45.6 N, 9.3 E) on the race weekend (early
// September, declination ~ +5 deg, summer time -> solar noon ~ 13:23). The compass is turned
// so that 15:00 (the race start) has the sun in the direction the scene was designed with.
// ------------------------------------------------------------------------------------
static float SunAzimuth(float hours, float& sinEl)
{
	const float lat = glm::radians(45.62f), dec = glm::radians(5.0f);
	float H = glm::radians((hours - 13.38f) * 15.0f);   // hour angle
	sinEl = std::sin(lat) * std::sin(dec) + std::cos(lat) * std::cos(dec) * std::cos(H);
	return std::atan2(std::sin(H), std::cos(H) * std::sin(lat) - std::tan(dec) * std::cos(lat));
}

static glm::vec3 SunDirection(float hours, float& sinEl)
{
	float dummy;
	float offset = std::atan2(0.45f, 0.55f) - SunAzimuth(15.0f, dummy);
	float a = SunAzimuth(hours, sinEl) + offset;
	float cosEl = std::sqrt(std::max(0.0f, 1.0f - sinEl * sinEl));
	return glm::normalize(glm::vec3(cosEl * std::cos(a), sinEl, cosEl * std::sin(a)));
}

// sun / moon light, ambient tint, sky colours and fog from the time of day and the weather
void ApplyLighting()
{
	float e;
	glm::vec3 sunDir = SunDirection(gTimeOfDay, e);
	gSunHeight = e;
	float cloud = gCloud, rain = gRain;

	glm::vec3 sunCol = glm::mix(glm::vec3(1.0f, 0.48f, 0.22f), glm::vec3(1.0f, 0.97f, 0.9f), glm::smoothstep(0.0f, 0.4f, e));
	float sunI = glm::smoothstep(-0.03f, 0.08f, e) * (1.0f - 0.85f * cloud);
	float moonI = (1.0f - glm::smoothstep(-0.12f, 0.0f, e)) * (1.0f - 0.7f * cloud);
	if (sunI >= moonI * 0.3f)
	{
		gLightDir = glm::normalize(glm::vec3(sunDir.x, std::max(sunDir.y, 0.02f), sunDir.z));
		gLightColor = sunCol * sunI;
	}
	else
	{
		gLightDir = glm::normalize(glm::vec3(-0.35f, 0.75f, 0.3f));   // the moon
		gLightColor = glm::vec3(0.16f, 0.19f, 0.27f) * moonI;
	}

	float dayF = glm::smoothstep(-0.2f, 0.12f, e);
	float warm = (1.0f - glm::smoothstep(0.02f, 0.3f, e)) * dayF;   // sunrise / sunset
	glm::vec3 tint = glm::mix(glm::vec3(0.30f, 0.34f, 0.50f), glm::vec3(1.0f), dayF);
	tint *= glm::mix(glm::vec3(1.0f), glm::vec3(1.08f, 0.85f, 0.72f), warm * 0.7f);
	float lum = (tint.r + tint.g + tint.b) / 3.0f;
	tint = glm::mix(tint, glm::vec3(lum), cloud * 0.5f) * (1.0f + 0.15f * cloud * dayF) * (1.0f - 0.25f * rain);
	gAmbientTint = tint;

	glm::vec3 hor = glm::mix(glm::vec3(0.74f, 0.81f, 0.90f), glm::vec3(0.98f, 0.60f, 0.36f), warm);
	glm::vec3 zen = glm::mix(glm::vec3(0.28f, 0.50f, 0.85f), glm::vec3(0.27f, 0.36f, 0.62f), warm);
	hor = glm::mix(glm::vec3(0.045f, 0.055f, 0.09f), hor, dayF);
	zen = glm::mix(glm::vec3(0.008f, 0.012f, 0.03f), zen, dayF);
	glm::vec3 grey = glm::mix(glm::vec3(0.62f, 0.64f, 0.67f), glm::vec3(0.42f, 0.44f, 0.47f), rain) * (0.08f + 0.92f * dayF);
	gSkyColor = glm::mix(hor, grey, cloud * 0.9f);
	gSkyZenith = glm::mix(zen, grey * 0.85f, cloud * 0.95f);
	gFogDensity = glm::mix(1.0f / 4500.0f, 1.0f / 800.0f, rain * rain) * (1.0f + 0.4f * cloud);

	RequestShadowBake();
}

void SetEnvironmentUniforms(Shader& s)
{
	s.setVec3("ambientTint", gAmbientTint);
	s.setVec3("skyHorizon", gSkyColor);
	s.setVec3("skyZenith", gSkyZenith);
	s.setFloat("wetness", gWetness);
	s.setFloat("rain", gRain);
	s.setFloat("cloud", gCloud);
	s.setFloat("night", 1.0f - glm::smoothstep(-0.15f, 0.05f, gSunHeight));
}

// ------------------------------------------------------------------------------------
// The static shadows follow the sun: the ray traced shadow map (CG9 shadow rays, 2048^2) is
// baked again on a worker thread when the light has moved more than ~1.5 degrees; the new map
// replaces the old one when it is ready, so the frame rate does not drop.
// ------------------------------------------------------------------------------------
static std::future<std::vector<unsigned char>> sBakeJob;
static bool sBaking = false;
static glm::vec3 sBakedDir(0.0f), sBakingDir(0.0f);

void RequestShadowBake()
{
	if (gShadowTex == 0 || sBaking) return;   // the startup bake has not run yet / one is running
	if (glm::dot(sBakedDir, gLightDir) > 0.99966f) return;   // < 1.5 deg
	sBakingDir = gLightDir;
	sBaking = true;
	glm::vec3 dir = gLightDir;
	sBakeJob = std::async(std::launch::async, [dir]() {
		ShadowBaker baker;
		baker.Build(gOccluders, gTrack.terMinX, gTrack.terMinZ, gTrack.terSize);
		return baker.BakeLightmap(SHADOW_RES, gTrack.terSize, dir, [](float x, float z) { return TerrainHeight(x, z); });
	});
}

void PollShadowBake()
{
	if (gShadowTex != 0 && sBakedDir == glm::vec3(0.0f)) sBakedDir = gLightDir;   // the startup bake
	if (!sBaking || sBakeJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	gShadowCPU = sBakeJob.get();
	sBaking = false;
	sBakedDir = sBakingDir;
	glBindTexture(GL_TEXTURE_2D, gShadowTex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SHADOW_RES, SHADOW_RES, GL_RED, GL_UNSIGNED_BYTE, gShadowCPU.data());
	RequestShadowBake();   // the sun moved on while baking
}

// ------------------------------------------------------------------------------------
// Rain: drops in a 50 m box that travels with the camera, drawn as short lines. The streak of a
// drop is its velocity relative to the camera over a 1/30 s exposure, so at 300 km/h the rain
// comes at you almost horizontally.
// ------------------------------------------------------------------------------------
static std::vector<glm::vec3> sDrops;
static GLuint sRainVAO = 0, sRainVBO = 0;
static glm::vec3 sLastEye(0.0f), sCamVel(0.0f);
static Shader sRainShader;
const int MAX_DROPS = 12000;
const float RAIN_BOX = 25.0f;

static float Rnd() { return (float)std::rand() / RAND_MAX; }

void UpdateRain(float dt)
{
	if (dt > 0.0f)
	{
		glm::vec3 v = (gEye - sLastEye) / dt;
		if (glm::length(v) > 150.0f) v = glm::vec3(0.0f);   // camera cut
		sCamVel = glm::mix(sCamVel, v, 0.3f);
	}
	sLastEye = gEye;
	int want = (int)(MAX_DROPS * glm::clamp(gRain, 0.0f, 1.0f));
	while ((int)sDrops.size() < want)
		sDrops.push_back(gEye + glm::vec3((Rnd() * 2 - 1) * RAIN_BOX, Rnd() * 30.0f - 12.0f, (Rnd() * 2 - 1) * RAIN_BOX));
	if ((int)sDrops.size() > want) sDrops.resize(want);
	glm::vec3 fall(1.2f, -9.0f - 2.0f * gRain, 0.5f);
	for (auto& p : sDrops)
	{
		p += fall * dt;
		glm::vec3 r = p - gEye;
		if (r.y < -12.0f) { r.y += 30.0f; r.x = (Rnd() * 2 - 1) * RAIN_BOX; r.z = (Rnd() * 2 - 1) * RAIN_BOX; }
		if (r.y > 18.0f) r.y -= 30.0f;
		r.x = std::fmod(r.x + 3 * RAIN_BOX, 2 * RAIN_BOX) - RAIN_BOX;
		r.z = std::fmod(r.z + 3 * RAIN_BOX, 2 * RAIN_BOX) - RAIN_BOX;
		p = gEye + r;
	}
}

void DrawRain()
{
	if (sDrops.empty()) return;
	if (sRainVAO == 0)
	{
		sRainShader.Load("./shaders/rain.vert", "./shaders/rain.frag");
		glGenVertexArrays(1, &sRainVAO);
		glGenBuffers(1, &sRainVBO);
		glBindVertexArray(sRainVAO);
		glBindBuffer(GL_ARRAY_BUFFER, sRainVBO);
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
		glEnableVertexAttribArray(0);
	}
	glm::vec3 fall(1.2f, -9.0f - 2.0f * gRain, 0.5f);
	glm::vec3 streak = (fall - sCamVel) * (1.0f / 30.0f);
	if (glm::length(streak) > 3.0f) streak = glm::normalize(streak) * 3.0f;
	std::vector<float> v;
	v.reserve(sDrops.size() * 8);
	for (const auto& p : sDrops)
	{
		float d = glm::length(p - gEye);
		float a = 0.35f * (1.0f - glm::smoothstep(10.0f, RAIN_BOX, d));   // fade at the edge of the box
		v.insert(v.end(), { p.x, p.y, p.z, a, p.x - streak.x, p.y - streak.y, p.z - streak.z, 0.0f });
	}
	sRainShader.use();
	sRainShader.setMat4("view", gView);
	sRainShader.setMat4("proj", gProj);
	sRainShader.setVec3("rainColor", glm::mix(gSkyColor, glm::vec3(0.85f), 0.4f) * (0.3f + 0.7f * gAmbientTint));
	glBindVertexArray(sRainVAO);
	glBindBuffer(GL_ARRAY_BUFFER, sRainVBO);
	glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STREAM_DRAW);
	glDepthMask(GL_FALSE);
	glDrawArrays(GL_LINES, 0, (GLsizei)(v.size() / 4));
	glDepthMask(GL_TRUE);
	glBindVertexArray(0);
}

// ------------------------------------------------------------------------------------
// HUD: clock, weather, track condition and a tyre hint
// ------------------------------------------------------------------------------------
std::string ClockText()
{
	int m = (int)(gTimeOfDay * 60.0f + 0.5f) % (24 * 60);
	char buf[8];
	snprintf(buf, sizeof(buf), "%02d:%02d", m / 60, m % 60);
	return buf;
}

void DrawWeatherWidget()
{
	float x = 540.0f, y = 20.0f;
	HudRect(x - 8, y - 8, 236, 118, glm::vec4(0, 0, 0, 0.5f));
	glm::vec4 grey(0.8f, 0.8f, 0.85f, 1), white(1);
	DrawText(x, y + 101, 1.5f, "WEATHER", grey);
	DrawText(x + 120, y + 101, 1.5f, ClockText() + (gTimeLapse ? " >>" : ""), white);
	const char* now = gRain > 0.6f ? "HEAVY RAIN" : gRain > 0.05f ? "LIGHT RAIN" : gCloud > 0.6f ? "CLOUDY" : gSunHeight < -0.05f ? "CLEAR NIGHT" : "SUNNY";
	DrawText(x, y + 78, 2.0f, now, gRain > 0.05f ? glm::vec4(0.45f, 0.7f, 1.0f, 1) : white);
	if (gWeather == WX_VARIABLE) DrawText(x, y + 58, 1.5f, "VARIABLE (K)", grey);
	else DrawText(x, y + 58, 1.5f, std::string("SET: ") + kWeatherName[gWeather] + " (K)", grey);
	// track water bar
	const char* state = gWetness < 0.1f ? "DRY" : gWetness < 0.4f ? "DAMP" : gWetness < 0.75f ? "WET" : "STANDING WATER";
	DrawText(x, y + 36, 1.5f, std::string("TRACK ") + state, white);
	HudRect(x, y + 4, 216, 12, glm::vec4(0.25f, 0.22f, 0.18f, 1));
	HudRect(x, y + 4, 216 * glm::clamp(gWetness, 0.0f, 1.0f), 12, glm::vec4(0.2f, 0.5f, 1.0f, 1));
	HudRect(x + 216 * 0.2f, y + 2, 2, 16, glm::vec4(0.2f, 0.8f, 0.3f, 1));    // slick -> inter
	HudRect(x + 216 * 0.75f, y + 2, 2, 16, glm::vec4(0.2f, 0.5f, 1.0f, 1));   // inter -> wet

	// wrong tyres for the conditions
	bool slick = gTyres.compound <= TYRE_HARD;
	int best = gWetness < 0.2f ? TYRE_MEDIUM : gWetness < 0.75f ? TYRE_INTER : TYRE_WET;
	std::string hint;
	if (slick && gWetness > 0.25f) hint = "WET TRACK - BOX FOR INTERS / WETS (T)";
	else if (gTyres.compound == TYRE_INTER && gWetness > 0.85f) hint = "STANDING WATER - FULL WETS ARE FASTER";
	else if (!slick && gWetness < 0.12f) hint = "TRACK IS DRY - WET TYRES OVERHEATING, BOX FOR SLICKS";
	if (!hint.empty() && gPitState == PIT_NONE)
		DrawText(gWidth * 0.5f - hint.size() * 6.0f, 230.0f, 2.0f, hint, best == TYRE_WET ? glm::vec4(0.4f, 0.7f, 1.0f, 1) : glm::vec4(0.4f, 0.95f, 0.5f, 1));
}
