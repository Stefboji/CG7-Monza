// CG7 Monza - Track.cpp: the circuit: track data, terrain (CG7 heightmap), track ribbon, scenery, barriers, baked shadows, helpers along the lap, ground height
#include "Monza.h"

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

float DistanceToTrack(const glm::vec3& p, int* nearest)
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

float WrapDist0(float d)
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
void AddQuad(std::vector<SV>& v, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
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
// Playback of the fastest lap
// ------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------
// Helpers along the lap
// ------------------------------------------------------------------------------------
float WrapDist(float d)
{
	d = std::fmod(d, gTrack.length);
	return d < 0 ? d + gTrack.length : d;
}

// index i with pts[i].dist <= d < pts[i+1].dist and the fraction between them
int IndexAtDist(float d, float& frac)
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

// signed curvature (1/m, > 0 = left turn) of the centerline around point i
float CurvatureAt(int i)
{
	int n = (int)gTrack.pts.size();
	glm::vec3 a = gTrack.pts[(i - 3 + n) % n].pos, b = gTrack.pts[i].pos, c = gTrack.pts[(i + 3) % n].pos;
	glm::vec3 t0 = glm::normalize(b - a), t1 = glm::normalize(c - b);
	return glm::cross(t0, t1).y / std::max(0.5f * (glm::length(b - a) + glm::length(c - b)), 0.1f);
}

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

float TerrainMeshHeight(float x, float z)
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
