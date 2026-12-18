// CG7 Monza - PitLane.cpp: the pit lane (measured from the race data), the automatic pit stop and its animation, the pit crew
#include "Monza.h"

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

// pit crew has the car: drive into the box, stand during the service, release into the pit lane
void PitDrive(float h, float& v, glm::vec3& fwd)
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
void UpdatePitAnimation()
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

// ------------------------------------------------------------------------------------
// Pit crew at your garage: 12 wheel men (gun, tyre off, tyre on), 2 jack men, 2 stabilisers,
// the release man. They walk out when you arrive and kneel at the wheels during the stop.
// ------------------------------------------------------------------------------------
void DrawPerson(const glm::vec3& pos, const glm::vec3& face, float crouch, const glm::vec3& shirt)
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

void DrawBeam(const glm::vec3& a, const glm::vec3& b, float thick, const glm::vec3& col)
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
