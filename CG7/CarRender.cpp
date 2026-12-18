// CG7 Monza - CarRender.cpp: drawing the cars: Blender model, wheels, liveries, box car, car boxes for the ray traced shadows
#include "Monza.h"

glm::mat4 CarMatrix(const CarState& c, float scale)
{
	glm::vec3 f = c.fwd;
	glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0, 1, 0)));
	glm::vec3 u = glm::normalize(glm::cross(r, f));
	glm::mat4 M(1.0f);
	M[0] = glm::vec4(-r, 0);   // local +x (left), keeps a right-handed basis
	M[1] = glm::vec4(u, 0);    // local +y up
	M[2] = glm::vec4(f, 0);    // local +z forward
	M[3] = glm::vec4(c.pos + u * c.lift, 1);   // origin = ground under the mid wheelbase
	// body pitch (braking -> nose down) and roll (towards the outside of the turn)
	M = M * glm::rotate(glm::mat4(1), c.pitch + c.gPitch, glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1), c.roll + c.gRoll, glm::vec3(0, 0, 1));
	return M * glm::scale(glm::mat4(1), glm::vec3(scale));
}

// hierarchical model: car -> body parts, car -> wheel (translate) -> spin (rotate) -> size
void DrawCar(const CarState& c, float scale)
{
	glm::mat4 car = CarMatrix(c, scale);
	glm::vec3 papaya = c.livery, black(0.06f), carbon(0.12f), blue(0.1f, 0.35f, 0.9f);
	struct Part { glm::vec3 off, size, color; };
	Part parts[] = {
		{ { 0.0f, 0.42f,  0.0f }, { 0.85f, 0.45f, 3.4f }, papaya },  // monocoque
		{ { 0.0f, 0.36f,  2.4f }, { 0.40f, 0.28f, 1.8f }, papaya },  // nose
		{ { 0.0f, 0.12f,  3.35f}, { 1.95f, 0.05f, 0.45f}, black  },  // front wing
		{ { 0.0f, 0.22f,  3.35f}, { 1.95f, 0.05f, 0.25f}, papaya },
		{ { 0.70f,0.38f, -0.3f }, { 0.55f, 0.38f, 1.9f }, papaya },  // side pods
		{ {-0.70f,0.38f, -0.3f }, { 0.55f, 0.38f, 1.9f }, papaya },
		{ { 0.0f, 0.85f, -0.7f }, { 0.45f, 0.45f, 1.7f }, papaya },  // engine cover
		{ { 0.0f, 1.08f, -0.1f }, { 0.30f, 0.25f, 0.4f }, black  },  // airbox
		{ { 0.0f, 0.80f,  0.75f}, { 0.55f, 0.08f, 0.7f }, carbon },  // halo
		{ { 0.0f, 0.78f,  0.6f }, { 0.30f, 0.30f, 0.3f }, blue   },  // helmet
		{ { 0.0f, 0.98f, -2.45f}, { 1.05f, 0.08f, 0.45f}, black  },  // rear wing
		{ { 0.0f, 0.82f, -2.45f}, { 1.05f, 0.05f, 0.30f}, papaya },
		{ { 0.53f,0.72f, -2.4f }, { 0.04f, 0.65f, 0.6f }, black  },  // end plates
		{ {-0.53f,0.72f, -2.4f }, { 0.04f, 0.65f, 0.6f }, black  },
		{ { 0.0f, 0.10f, -0.2f }, { 1.40f, 0.05f, 4.0f }, carbon },  // floor
	};
	glBindVertexArray(gCubeVAO);
	gObjectShader.setFloat("ks", 0.6f);
	gObjectShader.setFloat("shininess", 48.0f);
	for (auto& p : parts)
		DrawBox(car * glm::translate(glm::mat4(1), p.off) * glm::scale(glm::mat4(1), p.size), p.color);

	gObjectShader.setFloat("ks", 0.1f);
	glm::vec3 wheels[] = { { 0.82f, 0.33f, 1.75f }, { -0.82f, 0.33f, 1.75f }, { 0.82f, 0.34f, -1.65f }, { -0.82f, 0.34f, -1.65f } };
	for (int w = 0; w < 4; w++)
	{
		glm::vec3 size = (w < 2) ? glm::vec3(0.32f, 0.66f, 0.66f) : glm::vec3(0.40f, 0.70f, 0.70f);
		glm::mat4 wm = car * glm::translate(glm::mat4(1), wheels[w]) * glm::rotate(glm::mat4(1), c.wheelAngle, glm::vec3(1, 0, 0));
		DrawBox(wm * glm::scale(glm::mat4(1), size), black);
		// rim marker makes the rotation visible
		DrawBox(wm * glm::translate(glm::mat4(1), glm::vec3(w % 2 ? -0.17f : 0.17f, 0.2f, 0)) * glm::scale(glm::mat4(1), glm::vec3(0.02f, 0.18f, 0.12f)), glm::vec3(0.9f, 0.8f, 0.1f));
	}
}

// tyre width after gTyreFix (along y)
void BuildCylinder()
{
	const int SEG = 32;
	std::vector<float> v;
	for (int i = 0; i < SEG; i++)
	{
		float a0 = glm::two_pi<float>() * i / SEG, a1 = glm::two_pi<float>() * (i + 1) / SEG;
		glm::vec3 p0(std::cos(a0), 0, std::sin(a0)), p1(std::cos(a1), 0, std::sin(a1));
		glm::vec3 lo(0, -0.5f, 0), hi(0, 0.5f, 0);
		auto push = [&](const glm::vec3& p, const glm::vec3& n) { v.insert(v.end(), { p.x, p.y, p.z, n.x, n.y, n.z }); };
		// side
		push(p0 + lo, p0); push(p1 + lo, p1); push(p1 + hi, p1);
		push(p0 + lo, p0); push(p1 + hi, p1); push(p0 + hi, p0);
		// caps
		push(hi, { 0, 1, 0 }); push(p0 + hi, { 0, 1, 0 }); push(p1 + hi, { 0, 1, 0 });
		push(lo, { 0, -1, 0 }); push(p1 + lo, { 0, -1, 0 }); push(p0 + lo, { 0, -1, 0 });
	}
	gCylCount = (int)v.size() / 6;
	glGenVertexArrays(1, &gCylVAO);
	glGenBuffers(1, &gCylVBO);
	glBindVertexArray(gCylVAO);
	glBindBuffer(GL_ARRAY_BUFFER, gCylVBO);
	glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)(3 * sizeof(float)));
	glEnableVertexAttribArray(1);
	glDisableVertexAttribArray(2);
	glBindVertexArray(0);
}

void LoadBlenderModels()
{
	if (!gCarModel.Load("./models/f1car.obj"))
		printf("Blender car not found - using the box car (run tools/export_blender_models.py)\n");
	if (gWheelModel.Load("./models/sc20/sc20_wheel.obj"))
	{
		glm::vec3 mn(1e30f), mx(-1e30f);
		for (auto& p : gWheelModel.parts)
		{
			// the brake caliper and the logo on it are fixed to the upright, everything else spins
			const std::string& m = p.material;
			p.spins = !(m == "Material.001" || m == "Material.005" || m == "Material.012" || m == "Chrome_Text_Logo");
			if (m == "Chrome_Text_Logo") { p.ks = 1.0f; p.shininess = 96.0f; }
			else if (m == "pneu.005") { p.color = glm::vec3(0.035f); p.ks = 0.12f; p.shininess = 10.0f; }   // rubber
			else if (m == "plaquette_de_frein.002") { p.ks = 0.6f; p.shininess = 48.0f; }  // brake disc
			else { p.ks = 0.5f; p.shininess = 48.0f; }
			if (m == "pneu.005") { mn = p.bbMin; mx = p.bbMax; }   // the tyre defines radius / width
		}
		if (mn.x > mx.x) { mn = gWheelModel.bbMin; mx = gWheelModel.bbMax; }
		glm::vec3 c = (mn + mx) * 0.5f;
		float radius = 0.5f * std::max(mx.x - mn.x, mx.y - mn.y);
		gWheelWidthUnit = (mx.z - mn.z) / radius;
		gWheelFix = glm::scale(glm::mat4(1), glm::vec3(1.0f / radius)) * glm::translate(glm::mat4(1), -c);
		for (auto& p : gWheelModel.parts)
			printf("  wheel part %-22s %6d tris %s%s\n", p.material.c_str(), p.count / 3,
				p.spins ? "spins" : "static (caliper)", p.texture ? " +texture" : "");
	}
	else
		printf("SC20 wheel not found - using F1Tyre (run tools/export_blender_models.py -- wheel ...)\n");
	if (!gTyreModel.Load("./models/f1tyre.obj"))
		printf("Blender tyre not found\n");

	// livery: colour every part of the car by its Blender object name
	glm::vec3 papaya(1.0f, 0.45f, 0.0f), carbon(0.07f, 0.07f, 0.08f), blue(0.08f, 0.55f, 0.95f);
	for (auto& p : gCarModel.parts)
	{
		if (p.name == "Nose/Body")           { p.color = papaya; p.ks = 0.6f; }  // monocoque, sidepods, engine cover
		else if (p.name == "Nose/Body.001")  { p.color = carbon; p.ks = 0.2f; }  // floor
		else if (p.name == "Nose/Body.002")  { p.color = papaya; p.ks = 0.5f; }  // rear wing flap
		else if (p.name == "Nose/Body.003")  { p.color = carbon; p.ks = 0.3f; }  // rear wing + end plates
		else if (p.name == "FrontWing.001")  { p.color = papaya; p.ks = 0.5f; }  // front wing flaps
		else if (p.name.rfind("FrontWing", 0) == 0) { p.color = carbon; p.ks = 0.3f; }
		else if (p.name == "SideWing")       { p.color = blue;   p.ks = 0.5f; }  // front suspension fairings
		else                                 { p.color = glm::vec3(0.6f); }
		printf("  part %-16s %d triangles\n", p.name.c_str(), p.count / 3);
	}

	// tyre: ring centred at the origin, outer radius 1, axle along y
	if (!gTyreModel.parts.empty())
	{
		glm::vec3 mn = gTyreModel.bbMin, mx = gTyreModel.bbMax;
		glm::vec3 c = (mn + mx) * 0.5f;
		float radius = 0.5f * std::max(mx.x - mn.x, mx.z - mn.z);
		gTyreWidthUnit = (mx.y - mn.y) / radius;
		gTyreFix = glm::scale(glm::mat4(1), glm::vec3(1.0f / radius)) * glm::translate(glm::mat4(1), -c);
		for (auto& p : gTyreModel.parts) p.color = glm::vec3(0.05f);
	}
}

// car frame -> Blender model space (model +X nose -> car +Z forward, metres, origin mid wheelbase)
glm::mat4 CarModelMatrix(const CarState& c, float scale)
{
	const glm::mat4 I(1.0f);
	return CarMatrix(c, scale)
		* glm::rotate(I, glm::radians(-90.0f), glm::vec3(0, 1, 0))
		* glm::scale(I, glm::vec3(CAR_SCALE))
		* glm::translate(I, glm::vec3(-CAR_AXLE_MID_X, 0, 0));
}

// both cars as 9 boxes each (body, nose, wings, floor, wheels) for the per-pixel shadow rays
// cars on screen: you, the reference ghost and the other rivals you switched on
std::vector<const CarState*> VisibleCars()
{
	std::vector<const CarState*> cars;
	cars.push_back(&gPlayer);
	if (gMode == MODE_RACE)
	{
		for (auto& rc : gRaceCars)
			if (!rc.replaced && !rc.gone) cars.push_back(&rc.car);
		return cars;
	}
	cars.push_back(&gNorris);
	for (size_t k = 0; k < gDrivers.size(); k++)
		if (gDrivers[k].active && (int)k != gRef)
			cars.push_back(&gDrivers[k].car);
	return cars;
}

// the 4 cars closest to the camera cast ray traced shadows
std::vector<const CarState*> ShadowCars()
{
	auto cars = VisibleCars();
	std::sort(cars.begin(), cars.end(), [](const CarState* a, const CarState* b) {
		return glm::length(a->pos - gEye) < glm::length(b->pos - gEye);
	});
	if (cars.size() > 4) cars.resize(4);
	return cars;
}

void ComputeCarOccluders()
{
	gOccInv.clear();
	struct B { glm::vec3 mn, mx; };
	static const B boxes[] = {
		{ { -2.95f, 0.05f, -0.47f }, { -0.55f, 0.66f, 0.47f } },   // chassis, sidepods, engine cover
		{ { -0.55f, 0.12f, -0.16f }, {  0.00f, 0.38f, 0.16f } },   // nose
		{ { -0.45f, 0.11f, -0.60f }, {  0.07f, 0.24f, 0.60f } },   // front wing
		{ { -3.31f, 0.28f, -0.45f }, { -2.82f, 0.63f, 0.45f } },   // rear wing
		{ { -3.10f, 0.01f, -0.50f }, { -1.00f, 0.10f, 0.50f } },   // floor
	};
	const glm::mat4 I(1.0f);
	for (const CarState* c : ShadowCars())
	{
		glm::mat4 M = CarModelMatrix(*c, 1.0f);
		for (const B& b : boxes)
			gOccInv.push_back(glm::inverse(M * glm::translate(I, (b.mn + b.mx) * 0.5f) * glm::scale(I, (b.mx - b.mn) * 0.5f)));
		for (const WheelSlot& w : kWheels)
			gOccInv.push_back(glm::inverse(M * glm::translate(I, w.pos) * glm::scale(I, glm::vec3(WHEEL_R, WHEEL_R, w.width * 0.5f))));
	}
}

void SetShadowUniforms(Shader& s)
{
	s.setInt("shadowMap", 3);
	s.setVec3("shadowMapRect", glm::vec3(gTrack.terMinX, gTrack.terMinZ, gTrack.terSize));
	s.setInt("occCount", (int)gOccInv.size());
	for (size_t i = 0; i < gOccInv.size(); i++)
		s.setMat4("occInv[" + std::to_string(i) + "]", gOccInv[i]);
	auto cars = ShadowCars();
	s.setInt("carCount", (int)cars.size());
	for (size_t i = 0; i < cars.size(); i++)
	{
		s.setVec3("carCentre[" + std::to_string(i) + "]", cars[i]->pos);
		s.setVec3("carColour[" + std::to_string(i) + "]", cars[i]->livery);
	}
}

// your car gets a blue / white livery, Norris keeps papaya
glm::vec3 LiveryColor(const ModelPart& p, const CarState& c)
{
	if (p.name == "Nose/Body") return c.livery;
	if (p.name == "Nose/Body.002" || p.name == "FrontWing.001") return c.livery2;
	if (p.name == "SideWing") return glm::mix(c.livery, c.livery2, 0.5f);
	return p.color;   // carbon parts
}

void DrawBlenderCar(const CarState& c, float scale, bool lowDetail)
{
	const glm::mat4 I(1.0f);
	glm::mat4 car = CarModelMatrix(c, scale);

	gObjectShader.setFloat("shininess", 64.0f);
	gObjectShader.setFloat("ks", 0.6f);
	for (const auto& p : gCarModel.parts)
	{
		glm::mat4 m = car;
		if (p.name == "Nose/Body.002")
		{
			// DRS: the upper rear wing flap pivots about its trailing edge and its leading edge
			// lifts, driven by the DRS channel of the telemetry
			glm::vec3 pivot(p.bbMin.x, 0.5f * (p.bbMin.y + p.bbMax.y), 0.0f);
			m = car * glm::translate(I, pivot) * glm::rotate(I, glm::radians(32.0f) * c.flap, glm::vec3(0, 0, 1))
				* glm::translate(I, -pivot);
		}
		gObjectShader.setMat4("model", m);
		ModelPart q = p;
		q.color = LiveryColor(p, c);
		// painted parts reflect sky / ground (ray traced in object.frag), carbon only a little
		bool painted = p.name == "Nose/Body" || p.name == "Nose/Body.002" || p.name == "FrontWing.001" || p.name == "SideWing";
		gObjectShader.setFloat("reflectivity", painted ? 0.55f : 0.15f);
		PartModel::DrawPart(gObjectShader, q);
	}
	gObjectShader.setBool("useTexture", false);
	gObjectShader.setFloat("reflectivity", 0.0f);

	if (!gWheelModel.parts.empty() && !lowDetail)
	{
		// SC20 wheels: slot -> steer (front) -> crew offset (pit stop) -> mirror (left side) -> size -> spin -> wheel model
		for (int w = 0; w < 4; w++)
		{
			const WheelSlot& s = kWheels[w];
			float side = (s.pos.z > 0) ? 1.0f : -1.0f;       // outboard face of the model is +z
			float squash = c.flat[w] ? 0.14f : 0.0f;   // flat: the hub drops, the tyre is squashed
			glm::mat4 hub = car * glm::translate(I, s.pos - glm::vec3(0.0f, c.wheelDrop[w] / CAR_SCALE + squash * WHEEL_R, 0.0f));
			if (w < 2) hub = hub * glm::rotate(I, c.steer, glm::vec3(0, 1, 0));
			glm::mat4 size = glm::scale(I, glm::vec3(WHEEL_R, WHEEL_R * (1.0f - squash), side * s.width / gWheelWidthUnit));
			gObjectShader.setMat4("model", hub * size * gWheelFix);
			gWheelModel.Draw(gObjectShader, 2);   // caliper stays on the upright
			glm::vec2 o = c.wheelOff[w];
			glm::mat4 slot = hub * glm::translate(I, glm::vec3(o.y, 0.0f, side * o.x) / CAR_SCALE);
			gObjectShader.setMat4("model", slot * size * glm::rotate(I, -c.wheelAngle, glm::vec3(0, 0, 1)) * gWheelFix);
			gWheelModel.Draw(gObjectShader, 1);   // tyre, rim, disc, centre lock
			if (c.extraWheels)                    // the other set in the crew's hands
			{
				glm::mat4 e = hub * glm::translate(I, glm::vec3(c.extraOff.y, 0.0f, side * c.extraOff.x) / CAR_SCALE);
				gObjectShader.setMat4("model", e * size * gWheelFix);
				gWheelModel.Draw(gObjectShader, 1);
			}
		}
		glBindVertexArray(0);
		return;
	}

	for (int w = 0; w < 4; w++)
	{
		const WheelSlot& s = kWheels[w];
		float side = (s.pos.z > 0) ? 1.0f : -1.0f;
		// the car drives along model +X with y up, so the wheels spin about -z
		glm::mat4 wheel = car * glm::translate(I, s.pos - glm::vec3(0.0f, c.wheelDrop[w] / CAR_SCALE, 0.0f)) * glm::rotate(I, w < 2 ? c.steer : 0.0f, glm::vec3(0, 1, 0))
			* glm::rotate(I, -c.wheelAngle, glm::vec3(0, 0, 1));
		glm::mat4 axleZ = glm::rotate(I, glm::radians(90.0f), glm::vec3(1, 0, 0));   // y axle -> z axle

		// tyre from F1Tyre.blend
		if (!gTyreModel.parts.empty())
		{
			gObjectShader.setFloat("ks", 0.15f);
			gObjectShader.setFloat("shininess", 12.0f);
			gObjectShader.setMat4("model", wheel * axleZ *
				glm::scale(I, glm::vec3(WHEEL_R, s.width / gTyreWidthUnit, WHEEL_R)) * gTyreFix);
			gTyreModel.Draw(gObjectShader);
		}
		// rim (fills the inside of the tyre ring) and spokes, so the rotation is visible
		gObjectShader.setFloat("ks", 0.8f);
		gObjectShader.setFloat("shininess", 64.0f);
		glBindVertexArray(gCylVAO);
		gObjectShader.setMat4("model", wheel * axleZ * glm::scale(I, glm::vec3(WHEEL_R * 0.9f, s.width * 0.92f, WHEEL_R * 0.9f)));
		glVertexAttrib3f(2, 0.12f, 0.12f, 0.13f);
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		// tyre compound band on the sidewall (soft = red)
		gObjectShader.setMat4("model", wheel * axleZ * glm::translate(I, glm::vec3(0, side * s.width * 0.505f, 0)) *
			glm::scale(I, glm::vec3(WHEEL_R * 0.84f, s.width * 0.02f, WHEEL_R * 0.84f)));
		{
			glm::vec4 band = c.player ? CompoundColour(kCompoundName[gTyres.compound]) : glm::vec4(0.85f, 0.08f, 0.06f, 1);
			glVertexAttrib3f(2, band.r * 0.9f, band.g * 0.9f, band.b * 0.9f);
		}
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		gObjectShader.setMat4("model", wheel * axleZ * glm::translate(I, glm::vec3(0, side * s.width * 0.512f, 0)) *
			glm::scale(I, glm::vec3(WHEEL_R * 0.78f, s.width * 0.02f, WHEEL_R * 0.78f)));
		glVertexAttrib3f(2, 0.1f, 0.1f, 0.11f);
		glDrawArrays(GL_TRIANGLES, 0, gCylCount);
		glBindVertexArray(gCubeVAO);
		for (int k = 0; k < 5; k++)
			DrawBox(wheel * glm::rotate(I, glm::radians(72.0f * k), glm::vec3(0, 0, 1)) *
				glm::translate(I, glm::vec3(0, WHEEL_R * 0.4f, side * s.width * 0.5f)) *
				glm::scale(I, glm::vec3(WHEEL_R * 0.14f, WHEEL_R * 0.75f, s.width * 0.04f)),
				glm::vec3(0.75f, 0.75f, 0.78f));
	}
	glBindVertexArray(0);
}
