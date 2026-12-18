// CG7 Monza - Physics.cpp: your car: driver input, autopilot, vehicle model, tyres, walls, suspension, lap timing
#include "Monza.h"

float GripAt(float v) { return std::min(18.0f + 0.0055f * v * v, 55.0f); }

// m/s^2
float MaxSteer(float v)
{
	if (v < 1.0f) return 0.38f;
	return std::min(0.38f, std::atan(WHEELBASE * GripAt(v) * 1.15f / (v * v)));
}

void ResetPlayer(float dist)
{
	float f;
	int i = IndexAtDist(dist, f);
	glm::vec3 t = TrackTangent(i);
	gPhys = PlayerPhysics();
	gPhys.yaw = std::atan2(t.z, t.x);
	glm::vec3 p = TrackPosAtDist(dist);
	gPhys.y = p.y + 0.05f;
	gPlayer = CarState();
	gPlayer.player = true;
	gPlayer.livery = gPlayerLivery;
	gPlayer.livery2 = gPlayerLivery2;
	gPlayer.code = "YOU";
	gPitState = PIT_NONE;
	gCrewBlend = 0.0f;
	gPlayer.pos = glm::vec3(p.x, gPhys.y, p.z);
	gPlayer.fwd = glm::vec3(std::cos(gPhys.yaw), 0, std::sin(gPhys.yaw));
	gPlayer.index = i;
	gPlayer.dist = WrapDist(dist);
	gChaseInit = false;
}

// pure pursuit steering + Norris's speed profile with a braking envelope (used by --autoshot / --simlap)
void Autopilot(float& thr, float& brk, float& steer)
{
	float v = std::max(gPhys.v, 0.0f);
	float look = 10.0f + v * 0.45f;
	glm::vec3 target = TrackPosAtDist(gPlayer.dist + look);
	if (gAutoLatOffset != 0.0f)
		target += TrackRight(TrackTangent(TrackIndexAtDist(gPlayer.dist + look))) * gAutoLatOffset;
	if (gAutoPit && PitU(gPlayer.dist + look) <= gPitLength && PitU(gPlayer.dist) < gPitLength + 200.0f)
		target = PitLanePos(PitU(gPlayer.dist + look));
	glm::vec3 fwd(std::cos(gPhys.yaw), 0, std::sin(gPhys.yaw));
	glm::vec3 left(fwd.z, 0, -fwd.x);
	glm::vec3 d = target - gPlayer.pos;
	float alpha = std::atan2(glm::dot(d, left), glm::dot(d, fwd));
	float steerAngle = std::atan(2.0f * WHEELBASE * std::sin(alpha) / look);
	steer = glm::clamp(steerAngle / MaxSteer(v), -1.0f, 1.0f);

	float vt = 1e9f;
	for (float s = 0; s <= 300.0f; s += 10.0f)
	{
		float vn = NorrisSpeedAtDist(gPlayer.dist + s) / 3.6f * 0.9f;
		float g = std::min(1.0f, gTyreAvg) * AquaplaneFactor(vn);
		if (g < 0.999f)
		{
			// less grip (wet / wet tyres): the corner speed the physics allows on this curve,
			// v^2 * k = g * (18 + 0.0055 v^2)  ->  v^2 = 18 g / (k - 0.0055 g); downforce helps less
			vn *= std::sqrt(g);
			float k = std::fabs(CurvatureAt(TrackIndexAtDist(gPlayer.dist + s)));
			float den = k - 0.0055f * g;
			if (den > 1e-5f) vn = std::min(vn, 0.86f * std::sqrt(18.0f * g / den));
		}
		float pu = PitU(gPlayer.dist + s);
		if (gAutoPit && pu <= gPitLength)
			vn = std::min(vn, pu >= gPitLimit0 - 10.0f ? PIT_SPEED * 0.95f : 42.0f);
		vt = std::min(vt, std::sqrt(vn * vn + 2.0f * 20.0f * std::min(1.0f, gTyreAvg) * s));
	}
	if (v < vt - 0.5f) { thr = 1.0f; brk = 0.0f; }
	else if (v > vt + 1.5f) { thr = 0.0f; brk = glm::clamp((v - vt) / 6.0f, 0.2f, 1.0f); }
	else { thr = 0.35f; brk = 0.0f; }
}

void ReadDriverInput(const Uint8* keys, float dt)
{
	float thr = 0, brk = 0, steer = 0;
	if (gAutopilot || !keys)
		Autopilot(thr, brk, steer);
	else
	{
		thr = keys[SDL_SCANCODE_W] ? 1.0f : 0.0f;
		brk = keys[SDL_SCANCODE_S] ? 1.0f : 0.0f;
		steer = (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f);
	}
	// keyboard keys are on/off: ramp them like a pedal stroke / steering wheel
	float kp = 1.0f - std::exp(-dt * 12.0f);
	gPhys.throttleIn += (thr - gPhys.throttleIn) * kp;
	gPhys.brakeIn += (brk - gPhys.brakeIn) * kp;
	float ks = 1.0f - std::exp(-dt * (steer == 0.0f ? 9.0f : 5.0f));   // returns to centre faster
	gPhys.steerIn += (steer - gPhys.steerIn) * ks;
}

// ------------------------------------------------------------------------------------
// Tyres. Each tyre loses tread with distance, more under load (the outside tyres in a corner,
// the fronts under braking, the rears under power), much more when sliding (understeer scrub,
// wheelspin, locking), on kerbs and on grass. Grip falls slowly at first and fast at the end;
// below 10 % a tyre can puncture.
// ------------------------------------------------------------------------------------
void NewTyres(int compound)
{
	gTyres = TyreSet();
	gTyres.compound = compound;
}

// grip factor of one tyre from its condition (1 new .. 0 worn out)
float TyreGrip(float c, bool flat)
{
	if (flat) return 0.35f;
	float f = c > 0.5f ? 1.0f : (c > 0.15f ? 0.86f + 0.14f * (c - 0.15f) / 0.35f : 0.62f + 0.24f * c / 0.15f);
	return f * WetGrip(gTyres.compound, gWetness);   // = kCompoundGrip on a dry track (Weather.cpp)
}

void TyreFactors()
{
	float g[4];
	for (int w = 0; w < 4; w++) g[w] = TyreGrip(gTyres.cond[w], gTyres.flat[w]);
	gTyreFront = 0.5f * (g[0] + g[1]);
	gTyreRear = 0.5f * (g[2] + g[3]);
	gTyreAvg = 0.5f * (gTyreFront + gTyreRear);
}

void WearTyres(float h, float v, float latA, float longA, float scrub, bool offTrack, bool kerb, float throttle, float brake)
{
	const float G = 9.81f;
	float dist = std::fabs(v) * h;
	gTyres.km += dist / 1000.0f;
	float spin = (throttle > 0.8f && std::fabs(v) < 25.0f) ? 1.5f : 0.0f;    // wheelspin out of slow corners
	float lock = (brake > 0.9f && std::fabs(v) < 30.0f && std::fabs(v) > 2.0f) ? 2.0f : 0.0f;
	for (int w = 0; w < 4; w++)
	{
		bool front = w < 2, right = (w == 0 || w == 2);
		bool outside = (latA > 0.0f) == right;        // left turn -> right tyres on the outside
		float load = 1.0f + std::fabs(latA) / G * (outside ? 0.55f : 0.15f)
			+ (longA < 0.0f ? (front ? 0.5f : 0.15f) * -longA / G : (front ? 0.05f : 0.4f) * longA / G);
		float slide = std::min(scrub * 0.03f, 1.0f) + (offTrack ? 1.0f : 0.0f) + (kerb ? 0.3f : 0.0f) + (front ? lock : spin) * 0.5f;
		float rate = kCompoundWear[gTyres.compound] * CompoundWearFactor(gTyres.compound, gWetness) / 100.0f * load * (1.0f + slide) * gTyreWearMul;   // per km
		gTyres.cond[w] = std::max(0.0f, gTyres.cond[w] - rate * dist / 1000.0f);
		// puncture: the chance grows as the tread goes (per second, only when moving)
		if (!gTyres.flat[w] && gTyres.cond[w] < 0.05f && std::fabs(v) > 5.0f)   // only when the tread is (almost) gone
		{
			float perSecond = 0.02f + 0.3f * (0.05f - gTyres.cond[w]) / 0.05f;
			if ((float)std::rand() / RAND_MAX < perSecond * h)
			{
				gTyres.flat[w] = true;
				gPunctures++;
				gLapFlat = true;
				const char* names[4] = { "front right", "front left", "rear right", "rear left" };
				printf("PUNCTURE: %s tyre\n", names[w]);
			}
		}
	}
}

void StepPlayer(float h)
{
	if (h <= 1e-6f) return;   // a zero frame time would divide by zero (NaN -> invisible car)
	gSimClock += h;
	TyreFactors();
	PlayerPhysics& S = gPhys;
	CarState& c = gPlayer;

	// --- where are we on the circuit / in the pit lane ---
	TrackProj tp = ProjectOnTrack(c.pos, c.index);
	float absLat = std::fabs(tp.lateral);
	float pu = PitU(tp.dist);
	bool inPitRange = pu <= gPitLength;
	float pitOff = inPitRange ? PitOffset(pu) : 0.0f;
	float pitLat = gInfieldSide * tp.lateral;                 // + towards the garages
	bool onPitLane = inPitRange && std::fabs(pitLat - pitOff) < PIT_HALF + 0.6f;
	gPitLimiter = onPitLane && pu > gPitLimit0 && pu < gPitLimit1;
	bool pitControlled = gPitState != PIT_NONE;

	float v = S.v;
	float prevV = v;
	float latA = 0.0f;
	glm::vec3 fwd;
	if (pitControlled)
	{
		PitDrive(h, v, fwd);
		S.v = v;
		S.offTrack = false;
		c.drs = false;
	}
	else
	{
		float surfaceGrip = 1.0f, surfaceDrag = 0.0f;
		S.offTrack = false;
		if (onPitLane) {}                               // pit lane asphalt
		else if (absLat > HALF_W + KERB_W + APRON_W)     // grass / gravel
		{
			surfaceGrip = 0.5f;
			surfaceDrag = 3.0f + 0.0015f * S.v * S.v;
			S.offTrack = true;
		}
		else if (absLat > HALF_W + KERB_W + 0.3f)
		{
			if (gTrack.pts[tp.i].curb) { surfaceGrip = 0.85f; surfaceDrag = 0.8f; }
			else { surfaceGrip = 0.6f; surfaceDrag = 2.0f + 0.001f * S.v * S.v; S.offTrack = true; }   // grass verge
		}
		S.lateral = tp.lateral;

		// --- DRS: in a DRS zone, opens at full throttle, closes when you brake ---
		bool inZone = false;
		for (auto& z : gTrack.drsZones)
			if (tp.dist >= z.x && tp.dist <= z.y) inZone = true;
		if (!inZone || S.brakeIn > 0.05f || onPitLane) c.drs = false;
		else if (S.throttleIn > 0.95f) c.drs = true;

		// --- longitudinal ---
		if (S.reverse)
		{
			float a = -S.brakeIn * 4.0f + S.throttleIn * 12.0f + 0.5f;
			v += a * h;
			if (v >= 0.0f) { v = 0.0f; S.reverse = false; }
			v = std::max(v, -7.0f);
		}
		else
		{
			float thrust = S.throttleIn * std::min(12.0f * gTyreRear, 950.0f / std::max(v, 1.0f));   // traction from the rear tyres
			if (gPitLimiter && v >= PIT_SPEED) thrust = 0.0f;           // pit speed limiter
			float drag = (c.drs ? 0.00093f : 0.00105f) * v * v;
			float brake = S.brakeIn * std::min(14.0f + 0.0035f * v * v, 52.0f) * gTyreAvg * AquaplaneFactor(v);
			int flats = 0;
			for (int w = 0; w < 4; w++) flats += gTyres.flat[w] ? 1 : 0;
			float flatDrag = flats * (2.5f + 0.0012f * v * v);   // a flat tyre: rim and rubber drag
			float engineBrake = (S.throttleIn < 0.05f) ? 0.8f : 0.0f;
			float a = thrust - drag - 0.15f - surfaceDrag - brake - engineBrake - flatDrag;
			v += a * h;
			if (gPitLimiter && v > PIT_SPEED) v = std::max(PIT_SPEED, v - 25.0f * h);
			if (v < 0.0f) v = 0.0f;
			if (v < 0.3f && S.brakeIn > 0.9f && S.throttleIn < 0.05f) S.reverseTimer += h; else S.reverseTimer = 0.0f;
			if (S.reverseTimer > 0.4f) S.reverse = true;
		}

		// --- steering (bicycle model) with a grip limit ---
		float av = std::fabs(v);
		if (S.offTrack) surfaceGrip *= 1.0f - 0.3f * gWetness;   // wet grass is like ice
		float grip = GripAt(av) * surfaceGrip * std::min(gTyreFront, gTyreRear * 1.05f) * AquaplaneFactor(av);
		float target = S.steerIn * MaxSteer(av);
		// wear effects use the grip relative to a new tyre of this compound in these conditions
		// (a new wet tyre has less grip than a slick, but it is not a worn tyre)
		float fresh = WetGrip(gTyres.compound, gWetness);
		float frontRel = gTyreFront / fresh, rearRel = gTyreRear / fresh;
		float steerRate = 9.0f * glm::mix(0.5f, 1.0f, glm::clamp((frontRel - 0.6f) / 0.4f, 0.0f, 1.0f));   // worn fronts: lazy steering
		S.steer += (target - S.steer) * (1.0f - std::exp(-h * steerRate));
		float scrub = 0.0f;
		float yawRate = v * std::tan(S.steer) / WHEELBASE;   // > 0 = turning left
		latA = v * yawRate;
		if (std::fabs(latA) > grip)
		{
			float excess = std::fabs(latA) - grip;
			scrub = excess;
			yawRate *= grip / std::fabs(latA);                // understeer
			latA = (latA > 0 ? 1.0f : -1.0f) * grip;
			v -= (v > 0 ? 1.0f : -1.0f) * std::min(excess * 0.25f, av) * h;   // tyre scrub
		}
		S.yaw -= yawRate * h;     // yaw grows clockwise seen from above -> a left turn decreases it
		// worn rears: the car gets nervous (small yaw wobble growing with speed)
		float rearWear = glm::clamp((0.95f - rearRel) / 0.35f, 0.0f, 1.0f);
		if (rearWear > 0.0f && av > 10.0f)
			S.yaw += rearWear * 0.25f * (std::sin(gSimClock * 7.3f) * std::sin(gSimClock * 2.9f)) * (av / 80.0f) * h;
		// a flat tyre pulls the car to its side
		for (int w = 0; w < 4; w++)
			if (gTyres.flat[w] && av > 3.0f)
				S.yaw += ((w == 0 || w == 2) ? 1.0f : -1.0f) * 0.06f * std::min(av / 40.0f, 1.0f) * h;
		bool onKerb = absLat > HALF_W && absLat < HALF_W + KERB_W && gTrack.pts[tp.i].curb;
		WearTyres(h, v, latA, S.longAcc, scrub, S.offTrack, onKerb, S.throttleIn, S.brakeIn);
		S.v = v;

		fwd = glm::vec3(std::cos(S.yaw), 0, std::sin(S.yaw));
		c.pos.x += fwd.x * v * h;
		c.pos.z += fwd.z * v * h;
		float half = gTrack.terSize * 0.5f - 5.0f;
		float cxm = gTrack.terMinX + gTrack.terSize * 0.5f, czm = gTrack.terMinZ + gTrack.terSize * 0.5f;
		c.pos.x = glm::clamp(c.pos.x, cxm - half, cxm + half);
		c.pos.z = glm::clamp(c.pos.z, czm - half, czm + half);

		// --- your pit box: once you roll into the box area the crew takes over ---
		float box = MyBoxU();
		if (onPitLane && pu > box - 45.0f && pu < box - 3.0f && v > 0.5f && v < PIT_SPEED + 3.0f)
		{
			gPitState = PIT_STOPPING;
			gPitU = pu;
			gPitStartU = pu;
			gPitLat0 = pitLat - pitOff;
			printf("Box, box: the crew takes the car\n");
		}
	}

	// --- after the move: walls, ride height ---
	tp = ProjectOnTrack(c.pos, tp.i);
	absLat = std::fabs(tp.lateral);
	pu = PitU(tp.dist);
	inPitRange = pu <= gPitLength;
	pitOff = inPitRange ? PitOffset(pu) : 0.0f;
	pitLat = gInfieldSide * tp.lateral;
	onPitLane = pitControlled || (inPitRange && std::fabs(pitLat - pitOff) < PIT_HALF + 0.6f);
	glm::vec3 rr = TrackRight(TrackTangent(tp.i));
	if (!pitControlled && gMode == MODE_RACE)
	{
		// the replayed cars do not react, but you cannot drive through them: push out, lose speed
		for (auto& rc : gRaceCars)
		{
			if (rc.replaced || rc.gone) continue;
			glm::vec3 d = c.pos - rc.car.pos;
			d.y = 0.0f;
			if (glm::dot(d, d) > 49.0f) continue;
			glm::vec3 fo = glm::normalize(glm::vec3(rc.car.fwd.x, 0, rc.car.fwd.z));
			glm::vec3 ro = glm::normalize(glm::cross(fo, glm::vec3(0, 1, 0)));
			float lz = glm::dot(d, fo), lx = glm::dot(d, ro);
			const float halfL = 5.4f, halfW = 1.95f;   // two cars touch when their centres are this close
			if (std::fabs(lz) < halfL && std::fabs(lx) < halfW)
			{
				float px = halfW - std::fabs(lx), pz = halfL - std::fabs(lz);
				if (px < pz) c.pos += ro * (lx >= 0.0f ? px : -px);
				else
				{
					c.pos += fo * (lz >= 0.0f ? pz : -pz);
					float vo = rc.car.speed / 3.6f;
					if (lz < 0.0f && S.v > vo) S.v = vo * 0.97f;   // you ran into the back of it
				}
				S.v *= 0.985f;
			}
		}
	}
	if (!pitControlled)
	{
		// barriers: push the car back, scrub speed on impact and turn it along the wall
		int sideIdx = tp.lateral >= 0.0f ? 0 : 1;
		float wall = gBarrierOff[sideIdx].empty() ? 0.0f : gBarrierOff[sideIdx][tp.i];
		bool contact = wall > 0.0f && absLat > wall - 1.1f;
		if (contact)
		{
			float push = absLat - (wall - 1.1f);
			c.pos -= rr * (tp.lateral >= 0.0f ? push : -push);
			if (!S.wallContact)
			{
				S.v *= 0.55f;
				glm::vec3 t = TrackTangent(tp.i);
				float wallYaw = std::atan2(t.z, t.x);
				float dy = std::remainder(wallYaw - S.yaw, glm::two_pi<float>());
				if (std::fabs(dy) > glm::half_pi<float>()) dy = std::remainder(dy + glm::pi<float>(), glm::two_pi<float>());
				S.yaw += dy * 0.6f;
			}
			S.v -= S.v * 1.5f * h;
			absLat = wall - 1.1f;
		}
		// pit wall (between track and pit lane) and the garage wall
		if (inPitRange && pitOff > 15.0f)
		{
			float wallLat = pitOff - PIT_HALF - 1.5f;
			bool sideNow = pitLat > wallLat;
			if (S.pitSideValid && sideNow != S.pitSidePrev)
			{
				float targetLat = wallLat + (S.pitSidePrev ? 0.8f : -0.8f);
				c.pos += rr * (gInfieldSide * (targetLat - pitLat));
				S.v *= 0.5f;
				sideNow = S.pitSidePrev;
			}
			float garage = pitOff + PIT_HALF + 0.8f;
			if (pitLat > garage)
			{
				c.pos += rr * (gInfieldSide * (garage - pitLat));
				S.v *= 0.5f;
			}
			S.pitSidePrev = sideNow;
			S.pitSideValid = true;
		}
		else
			S.pitSideValid = false;
		contact = contact || false;
		S.wallContact = contact;
	}
	// ride height and attitude from the 4 wheel contact points
	c.fwd = fwd;
	c.speed = std::fabs(v) * 3.6f;
	UpdateSuspension(c, h, tp.i);   // (c.dist is still last step's: the lap timing below needs it)

	// --- lap timing, sectors, speed trap ---
	float prevDist = c.dist;
	if (gLapRunning) gLapClock += h;
	if (tp.dist > gTrack.length * 0.4f && tp.dist < gTrack.length * 0.6f) gCheckpoint = true;
	bool crossedForward = prevDist > gTrack.length - 150.0f && tp.dist < 150.0f && v > 0.0f;
	bool crossedBackward = prevDist < 150.0f && tp.dist > gTrack.length - 150.0f;
	if (crossedForward)
	{
		if (gLapRunning && gCheckpoint)
		{
			gLastLap = gLapClock;
			if (gBestLap <= 0.0f || gLastLap < gBestLap) gBestLap = gLastLap;
			gLapCount++;
			if (gMySector == 2)
			{
				gMySectorTimes[0] = gMySplit[0];
				gMySectorTimes[1] = gMySplit[1] - gMySplit[0];
				gMySectorTimes[2] = gLastLap - gMySplit[1];
			}
			printf("Lap %d: %.3f s (Norris %.3f s, %+.3f)\n", gLapCount, gLastLap, gTrack.lapTime, gLastLap - gTrack.lapTime);
		}
		gLapRunning = true;
		gLapClock = 0.0f;
		gCheckpoint = false;
		gMySector = 0;
	}
	if (crossedBackward) gCheckpoint = false;
	if (gLapRunning)
	{
		gDelta = gLapClock - NorrisTimeAtDist(tp.dist);
		for (int k = 0; k < 2; k++)
			if (gMySector == k && prevDist < gTrack.sectorDist[k] && tp.dist >= gTrack.sectorDist[k] && tp.dist < gTrack.sectorDist[k] + 100.0f)
			{
				gMySplit[k] = gLapClock;
				gMySector = k + 1;
			}
		if (gTrack.trapDist > 0.0f && prevDist < gTrack.trapDist && tp.dist >= gTrack.trapDist && tp.dist < gTrack.trapDist + 100.0f)
			gMyTrap = std::fabs(v) * 3.6f;
	}

	// --- state for drawing / HUD ---
	S.longAcc += (((v - prevV) / h) - S.longAcc) * (1.0f - std::exp(-h * 4.0f));
	S.latAcc = latA;
	c.fwd = fwd;
	c.index = tp.i;
	c.dist = tp.dist;
	c.speed = std::fabs(v) * 3.6f;
	c.throttle = pitControlled ? 0.0f : S.throttleIn * 100.0f;
	c.brake = pitControlled ? 0.0f : S.brakeIn;
	static const float upshift[8] = { 0, 85, 125, 160, 195, 230, 265, 300 };
	int g = 1;
	for (int k = 1; k < 8; k++) if (c.speed > upshift[k]) g = k + 1;
	c.gear = S.reverse ? 0 : g;
	c.steer = S.steer;
	c.wheelAngle += v / 0.36f * h;
	float k = 1.0f - std::exp(-h * 8.0f);
	c.flap += ((c.drs ? 1.0f : 0.0f) - c.flap) * k;
	c.pitch += (glm::clamp(-S.longAcc * 0.0035f, -0.04f, 0.04f) - c.pitch) * k;
	c.roll += (glm::clamp(latA * 0.0025f, -0.04f, 0.04f) - c.roll) * k;
	for (int w = 0; w < 4; w++) c.flat[w] = gTyres.flat[w];

	// pit crew: walks to the car when it comes in, back to the garage after the release
	bool crewOut = gPitState == PIT_STOPPING || gPitState == PIT_SERVICE || (gPitState == PIT_RELEASE && gPitU < MyBoxU() + 6.0f);
	gCrewBlend += ((crewOut ? 1.0f : 0.0f) - gCrewBlend) * (1.0f - std::exp(-h * 3.5f));
	UpdatePitAnimation();
}

// one lap with the autopilot, no rendering (--simlap)
void SimulateLap()
{
	const float h = 1.0f / 240.0f;
	float t = 0.0f, vmax = 0.0f, offT = 0.0f;
	int laps0 = gLapCount;
	gAutopilot = true;
	while (t < 400.0f && gLapCount < laps0 + 1)
	{
		ReadDriverInput(nullptr, h);
		StepPlayer(h);
		UpdateNorris(h);
		t += h;
		vmax = std::max(vmax, gPlayer.speed);
		if (gPhys.offTrack) offT += h;
		if (std::fmod(t, 10.0f) < h)
			printf("  t=%5.1f  dist %6.0f m  %5.1f km/h  lateral %+5.1f m  lap clock %6.2f  delta %+6.2f\n",
				t, gPlayer.dist, gPlayer.speed, gPhys.lateral, gLapClock, gDelta);
	}
	printf("SIMLAP tyres (%s): FR %.1f%% FL %.1f%% RR %.1f%% RL %.1f%% left after %.2f km\n", kCompoundName[gTyres.compound], gTyres.cond[0] * 100, gTyres.cond[1] * 100, gTyres.cond[2] * 100, gTyres.cond[3] * 100, gTyres.km);
	printf("SIMLAP: lap %.3f s (Norris %.3f s), top speed %.1f km/h, off track %.1f s, %s\n",
		gLastLap, gTrack.lapTime, vmax, offT, gLapCount > laps0 ? "lap completed" : "NOT completed");
}

// 4 wheels on the ground: the body follows the ground plane (pitch fully, roll 75 % - a stiff F1
// chassis), each wheel's suspension takes the rest (drops into a dip, compresses on a bump).
// Kerbs rattle, the grass is bumpy.
void UpdateSuspension(CarState& c, float dt, int hint)
{
	glm::vec3 f = glm::normalize(glm::vec3(c.fwd.x, 0.0f, c.fwd.z));
	glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0, 1, 0)));
	float h[4], fx[4], lat[4];
	for (int w = 0; w < 4; w++)
	{
		fx[w] = (kWheels[w].pos.x - CAR_AXLE_MID_X) * CAR_SCALE;   // forward of the mid wheelbase
		lat[w] = kWheels[w].pos.z * CAR_SCALE;                     // + = right
		glm::vec3 wp = c.pos + f * fx[w] + r * lat[w];
		Surface kind;
		h[w] = SurfaceHeight(wp, hint, &kind);
		if (c.flat[w]) h[w] -= 0.05f;   // flat tyre: that corner sits lower
		if (kind == SURF_KERB && c.speed > 10.0f)
			h[w] += 0.018f * std::sin(c.dist * 6.0f + w * 1.7f);       // kerb rattle
		else if (kind == SURF_GRASS)
			h[w] += 0.03f * (std::sin(wp.x * 1.3f) + std::sin(wp.z * 1.7f + 1.0f)) * 0.5f;   // uneven grass
	}
	float L = fx[0] - fx[2];
	float T = 0.5f * ((lat[0] - lat[1]) + (lat[2] - lat[3]));
	float hF = 0.5f * (h[0] + h[1]), hR = 0.5f * (h[2] + h[3]);
	float hRight = 0.5f * (h[0] + h[2]), hLeft = 0.5f * (h[1] + h[3]);
	float yT = 0.25f * (h[0] + h[1] + h[2] + h[3]);
	float pitchT = -std::atan((hF - hR) / L);
	float rollT = glm::clamp(std::atan((hLeft - hRight) / T) * 0.75f, -0.15f, 0.15f);
	if (!c.suspInit)
	{
		c.pos.y = yT; c.gPitch = pitchT; c.gRoll = rollT;
		c.suspInit = true;
	}
	float k = 1.0f - std::exp(-dt * 18.0f);
	c.pos.y += (yT - c.pos.y) * k;
	c.gPitch += (pitchT - c.gPitch) * k;
	c.gRoll += (rollT - c.gRoll) * k;
	float kw = 1.0f - std::exp(-dt * 30.0f);
	for (int w = 0; w < 4; w++)
	{
		float plane = c.pos.y - fx[w] * std::sin(c.gPitch) - lat[w] * std::sin(c.gRoll);
		float drop = glm::clamp(plane - h[w], -0.05f, 0.14f);
		c.wheelDrop[w] += (drop - c.wheelDrop[w]) * kw;
	}
}
