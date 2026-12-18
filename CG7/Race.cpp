// CG7 Monza - Race.cpp: race mode: the real race replayed, start, positions, chequered flag, classification
#include "Monza.h"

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
bool RaceSample(const RaceCar& rc, float t, glm::vec3& pos, glm::vec3& tan, float* ch)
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
float ContinuousRaceDist(float prev, float lapDist, float expected)
{
	float L = gTrack.length;
	float base = std::floor((expected - lapDist) / L + 0.5f) * L + lapDist;
	float best = base;
	for (float c : { base - L, base + L })
		if (std::fabs(c - expected) < std::fabs(best - expected)) best = c;
	return best;
}

void RecordCheckpoints(std::vector<float>& cp, float raceDist, float t)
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
void BuildResults()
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
