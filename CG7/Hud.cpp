// CG7 Monza - Hud.cpp: 2D overlay: bitmap font, HUD, minimap, menu, timing towers, tyre widget
#include "Monza.h"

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
const unsigned char* Glyph(char ch)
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

// tyres: 4 boxes coloured by wear, % left, compound, next set, flat warning
void DrawTyreWidget()
{
	float x = 380.0f, y = 20.0f;
	HudRect(x - 8, y - 8, 150, 118, glm::vec4(0, 0, 0, 0.5f));
	const glm::vec4 compCol[TYRE_COUNT] = { glm::vec4(0.95f, 0.15f, 0.12f, 1), glm::vec4(1.0f, 0.85f, 0.1f, 1), glm::vec4(0.95f, 0.95f, 0.95f, 1),
		glm::vec4(0.2f, 0.8f, 0.3f, 1), glm::vec4(0.2f, 0.5f, 1.0f, 1) };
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
void DrawReportOverlay()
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

glm::vec4 CompoundColour(const std::string& c)
{
	if (c == "SOFT") return glm::vec4(0.95f, 0.15f, 0.12f, 1);
	if (c == "MEDIUM") return glm::vec4(1.0f, 0.85f, 0.1f, 1);
	if (c == "HARD") return glm::vec4(0.95f, 0.95f, 0.95f, 1);
	if (c == "INTERMEDIATE") return glm::vec4(0.2f, 0.8f, 0.3f, 1);
	if (c == "WET") return glm::vec4(0.2f, 0.5f, 1.0f, 1);
	return glm::vec4(0.5f, 0.5f, 0.5f, 1);
}

// race: start lights, lap counter and position, timing tower (gaps from 100 m checkpoints), results
void DrawRaceHud()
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
void DrawDriverMenu()
{
	int n = (int)gDrivers.size();
	const int SET = 7;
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
		std::string("WEATHER     < ") + kWeatherName[gWeather] + " >   (K IN THE CAR: CHANGES SLOWLY)",
		"TIME OF DAY < " + ClockText() + " >   (SHIFT: 15 MIN, [ ] IN THE CAR, U TIME-LAPSE)",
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
void DrawCarLabels()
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
void DrawTimingTower()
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
		DrawWeatherWidget();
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
	DrawWeatherWidget();
	if (gMenuOpen) DrawDriverMenu();
	DrawReportOverlay();
	glBindVertexArray(0);
	glEnable(GL_DEPTH_TEST);
}

std::string FormatLap(float t)
{
	if (t <= 0.0f) return "-:--.---";
	char b[32];
	int m = (int)(t / 60.0f);
	snprintf(b, sizeof(b), "%d:%06.3f", m, t - m * 60.0f);
	return b;
}
