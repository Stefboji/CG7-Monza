// CG7 Monza - Debris.cpp: grass, dirt, gravel and dust thrown up by the tyres
#include "Monza.h"

void ClearDebris()
{
	gDebris.clear();
	gDebrisLapClearCount = gLapCount;
}

// ------------------------------------------------------------------------------------
// Debris emitter: every wheel looks at the surface under it. On grass / the verge the tyres throw
// grass clumps and dirt, in the gravel traps stones and dust, on the kerbs a little dust.
// The amount grows with speed and throttle (wheelspin); the rear tyres throw most.
// ------------------------------------------------------------------------------------
float Rand01()
{
	static std::mt19937 rng(12345);
	static std::uniform_real_distribution<float> U(0.0f, 1.0f);
	return U(rng);
}

void SpawnParticle(DebrisType type, const glm::vec3& pos, const glm::vec3& vel, float ground)
{
	DebrisParticle d;
	d.type = type;
	d.pos = pos;
	d.vel = vel;
	d.ground = ground;
	float a = Rand01(), b = Rand01();
	switch (type)
	{
	case DEB_GRASS:
		d.color = glm::vec3(0.12f + 0.1f * a, 0.30f + 0.15f * b, 0.07f + 0.05f * a);
		d.size = 0.08f + 0.09f * b;
		d.maxLife = 8.0f + 4.0f * a;
		break;
	case DEB_DIRT:
		d.color = glm::vec3(0.30f, 0.23f, 0.15f) * (0.75f + 0.5f * a);
		d.size = 0.06f + 0.07f * b;
		d.maxLife = 8.0f + 4.0f * a;
		break;
	case DEB_GRAVEL:
		d.color = glm::vec3(0.66f, 0.60f, 0.48f) * (0.7f + 0.45f * a);
		d.size = 0.04f + 0.05f * b;
		d.maxLife = 10.0f + 6.0f * a;
		break;
	case DEB_DUST:
		d.size = 0.45f + 0.45f * b;
		d.maxLife = 1.2f + 0.8f * a;
		break;
	}
	d.life = d.maxLife;
	gDebris.push_back(d);
}

void EmitDebris(float dt)
{
	CarState& c = gPlayer;
	float v = gPhys.v, speed = std::fabs(v);
	if (speed < 3.0f || gPitState != PIT_NONE) return;
	glm::vec3 up(0, 1, 0);
	glm::vec3 f = glm::normalize(glm::vec3(c.fwd.x, 0.0f, c.fwd.z));
	glm::vec3 r = glm::normalize(glm::cross(f, up));
	int n = (int)gTrack.pts.size();
	for (int w = 0; w < 4; w++)
	{
		float fx = (kWheels[w].pos.x - CAR_AXLE_MID_X) * CAR_SCALE;
		float lat = kWheels[w].pos.z * CAR_SCALE;
		float side = lat > 0.0f ? 1.0f : -1.0f;
		glm::vec3 wp = c.pos + f * fx + r * lat;
		Surface kind;
		float gh = SurfaceHeight(wp, c.index, &kind);
		if (gh < wp.y - 0.25f) continue;   // wheel in the air (dip): nothing to throw
		TrackProj tp = ProjectOnTrack(wp, c.index);
		float al = std::fabs(tp.lateral);
		bool corner = false;
		for (int k = -12; k <= 12 && !corner; k++) corner = gTrack.pts[(tp.i + k + n) % n].curb != 0;

		float rate;                         // particles per second for this wheel
		DebrisType main;
		glm::vec3 dustCol;
		if (kind == SURF_GRASS && corner && al > HALF_W + KERB_W + APRON_W && al < 45.0f)
		{
			main = DEB_GRAVEL; rate = speed * 7.0f; dustCol = glm::vec3(0.72f, 0.66f, 0.54f);   // gravel trap
		}
		else if (kind == SURF_GRASS)
		{
			main = DEB_GRASS; rate = speed * 5.0f; dustCol = glm::vec3(0.50f, 0.46f, 0.34f);    // grass / verge
		}
		else if (c.flat[w] && speed > 5.0f)
		{
			main = DEB_DUST; rate = speed * 0.8f; dustCol = glm::vec3(0.18f, 0.18f, 0.2f);       // shredding rubber
		}
		else if (gWetness > 0.15f && speed > 12.0f)
		{
			// spray: the tyres throw the water up in a mist behind the car (mostly the rears)
			main = DEB_DUST; rate = speed * 1.0f * gWetness; dustCol = glm::mix(gSkyColor, glm::vec3(0.92f), 0.7f);
		}
		else if (kind == SURF_KERB && speed > 15.0f)
		{
			main = DEB_DUST; rate = speed * 0.25f; dustCol = glm::vec3(0.62f, 0.60f, 0.56f);    // kerb dust
		}
		else
			continue;
		rate *= (w >= 2 ? 1.0f : 0.35f) * (0.6f + 0.8f * gPhys.throttleIn);

		gDebrisAcc[w] += rate * dt;
		int count = (int)gDebrisAcc[w];
		gDebrisAcc[w] -= count;
		for (int i = 0; i < count; i++)
		{
			// thrown up and backwards from the tyre: part of the car's speed, a kick up and outwards
			glm::vec3 p = wp - f * (0.35f + 0.2f * Rand01()) + r * (side * 0.15f * (Rand01() - 0.5f)) + up * 0.12f;
			glm::vec3 vel = f * (v * (0.25f + 0.45f * Rand01()))
				+ up * (1.0f + speed * 0.10f * Rand01())
				+ r * (side * (0.5f + 2.0f * Rand01()))
				- f * (1.0f + 3.0f * Rand01());
			DebrisType t = main;
			if (main == DEB_GRASS && Rand01() < 0.4f) t = DEB_DIRT;
			SpawnParticle(t, p, vel, gh);
			if (t != DEB_DUST && Rand01() < 0.25f)   // a dust cloud now and then
			{
				SpawnParticle(DEB_DUST, p + up * 0.2f, f * (v * 0.3f) + up * 0.6f, gh);
				gDebris.back().color = dustCol * (0.85f + 0.3f * Rand01());
			}
			else if (t == DEB_DUST)
				gDebris.back().color = dustCol;
		}
	}
	if (gDebris.size() > MAX_DEBRIS)   // oldest first
		gDebris.erase(gDebris.begin(), gDebris.begin() + (gDebris.size() - MAX_DEBRIS));
}

// gravity, air drag, bounce, landing on the surface it came from; landed pieces lie still and fade
void UpdateDebris(float dt)
{
	for (auto& d : gDebris)
	{
		d.life -= dt;
		if (d.type == DEB_DUST)
		{
			d.vel *= std::exp(-dt * 2.5f);
			d.vel.y += 0.25f * dt;
			d.size += 0.9f * dt;
			d.pos += d.vel * dt;
			continue;
		}
		if (d.resting) continue;
		d.vel.y -= 9.81f * dt;
		d.vel *= std::exp(-dt * 0.8f);
		d.pos += d.vel * dt;
		float floorY = d.ground + d.size * 0.5f;
		if (d.pos.y < floorY)
		{
			d.pos.y = floorY;
			if (std::fabs(d.vel.y) < 1.2f)
			{
				d.resting = true;
				d.vel = glm::vec3(0.0f);
			}
			else
			{
				d.vel.y *= -0.3f;
				d.vel.x *= 0.5f;
				d.vel.z *= 0.5f;
			}
		}
	}
	gDebris.erase(std::remove_if(gDebris.begin(), gDebris.end(), [](const DebrisParticle& d) { return d.life <= 0.0f; }),
		gDebris.end());
}

// instanced billboards: chunks (grass / dirt / gravel) first, then the see-through dust without depth writes
void DrawDebris()
{
	if (gDebris.empty()) return;
	if (gDebrisVAO == 0)
	{
		glGenVertexArrays(1, &gDebrisVAO);
		glGenBuffers(1, &gDebrisVBO);
		glBindVertexArray(gDebrisVAO);
		glBindBuffer(GL_ARRAY_BUFFER, gDebrisVBO);
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)0);
		glEnableVertexAttribArray(0);
		glVertexAttribDivisor(0, 1);
		glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)(4 * sizeof(float)));
		glEnableVertexAttribArray(1);
		glVertexAttribDivisor(1, 1);
		glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 9 * sizeof(float), (void*)(8 * sizeof(float)));
		glEnableVertexAttribArray(2);
		glVertexAttribDivisor(2, 1);
		glBindVertexArray(0);
	}
	std::vector<float> chunks, dust;
	for (const auto& d : gDebris)
	{
		float fade = std::min(1.0f, d.life / 1.5f);
		float alpha = (d.type == DEB_DUST) ? 0.4f * (d.life / d.maxLife) : fade;
		std::vector<float>& out = (d.type == DEB_DUST) ? dust : chunks;
		out.insert(out.end(), { d.pos.x, d.pos.y, d.pos.z, d.size, d.color.r, d.color.g, d.color.b, alpha, (float)d.type });
	}
	gDebrisShader.use();
	gDebrisShader.setMat4("view", gView);
	gDebrisShader.setMat4("proj", gProj);
	gDebrisShader.setVec3("camRight", glm::vec3(gView[0][0], gView[1][0], gView[2][0]));
	gDebrisShader.setVec3("camUp", glm::vec3(gView[0][1], gView[1][1], gView[2][1]));
	gDebrisShader.setVec3("lightDir", gLightDir);
	gDebrisShader.setVec3("lightColor", gLightColor);
	gDebrisShader.setVec3("viewPos", gEye);
	gDebrisShader.setVec3("fogColor", gSkyColor);
	gDebrisShader.setFloat("fogDensity", gFogDensity);
	gDebrisShader.setVec3("ambientTint", gAmbientTint);
	glBindVertexArray(gDebrisVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gDebrisVBO);
	if (!chunks.empty())
	{
		glBufferData(GL_ARRAY_BUFFER, chunks.size() * sizeof(float), chunks.data(), GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(chunks.size() / 9));
	}
	if (!dust.empty())
	{
		glDepthMask(GL_FALSE);
		glBufferData(GL_ARRAY_BUFFER, dust.size() * sizeof(float), dust.data(), GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(dust.size() / 9));
		glDepthMask(GL_TRUE);
	}
	glBindVertexArray(0);
}
