// CG7 Monza - Drivers.cpp: qualifying laps of all drivers (FastF1) replayed as ghost cars
#include "Monza.h"

glm::vec3 SecondColour(const glm::vec3& c)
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

glm::vec3 CatmullRom(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u)
{
	return 0.5f * ((2.0f * p1) + (-p0 + p2) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u * u +
		(-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u * u * u);
}

glm::vec3 CatmullRomTangent(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float u)
{
	return 0.5f * ((-p0 + p2) + 2.0f * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u +
		3.0f * (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u * u);
}

// ------------------------------------------------------------------------------------
// Norris: replay of the fastest lap, synced to your lap clock (time-trial ghost).
// Position on a Catmull-Rom spline through the telemetry points -> smooth motion.
// ------------------------------------------------------------------------------------
// one driver's lap, replayed on your lap clock (time-trial ghost). Catmull-Rom through the samples.
void UpdateGhost(Driver& D, float dt)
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

void UpdateNorris(float dt)
{
	for (size_t k = 0; k < gDrivers.size(); k++)
		if (gDrivers[k].active || (int)k == gRef)
			UpdateGhost(gDrivers[k], dt);
	gNorris = gDrivers[gRef].car;
}
