#version 330 core
out vec4 FragColor;

in vec3 FragPos;
in vec3 Normal;
in vec2 uv;      // x = lateral offset from Norris's line (m), y = lap distance (m)
in vec3 aux;     // x = kerb flag, y = speed 0..1, z = throttle 0..1 (-1 = braking)

uniform vec3 lightDir;
uniform vec3 lightColor;
uniform vec3 viewPos;
uniform vec3 fogColor;
uniform float fogDensity;

uniform float halfWidth;
uniform float kerbWidth;
uniform float lapLength;
uniform int overlayMode;   // 0 = normal, 1 = speed heat map, 2 = throttle / brake

// DRS zones (lap distance from / to, from the DRS channel of the telemetry)
uniform vec2 drsZones[4];
uniform int drsCount;
uniform bool showDrs;
uniform float time;
uniform float drsDetect[2];    // DRS detection lines (lap distance)

// pit lane mode: the same shader draws the pit lane ribbon (uv.x = metres towards the garages)
uniform bool pitLane;
uniform float boxU[12];        // pit coordinate of every team's box (from the race data)
uniform int boxCount;
uniform int myBox;
uniform vec2 pitLimit;         // speed limit lines

// ---------------------------------------------------------------------------------------
// Ray traced shadows (CG9: a shadow ray from the surface towards the light, "anyIntersection")
// ---------------------------------------------------------------------------------------
uniform sampler2D shadowMap;   // static shadows of trees / grandstands, ray traced on the CPU at startup
uniform vec3 shadowMapRect;    // minX, minZ, size of the area it covers (world, m)
uniform mat4 occInv[36];       // up to 4 cars x 9 boxes: inverse box matrices (box = [-1;1]^3)
uniform int occCount;
uniform vec3 carCentre[4];
uniform int carCount;
uniform vec3 carColour[4];     // livery of those cars (seen in the reflections on a wet track)

// weather and time of day (Weather.cpp)
uniform vec3 ambientTint;
uniform vec3 skyHorizon;
uniform vec3 skyZenith;
uniform float wetness;         // water on the track 0..1
uniform float rain;            // rain intensity 0..1 (ripples)

float StaticShadow(vec3 p)
{
	return texture(shadowMap, (p.xz - shadowMapRect.xy) / shadowMapRect.z).r;
}

bool RayHitsBox(mat4 inv, vec3 o, vec3 d)
{
	vec3 lo = (inv * vec4(o, 1.0)).xyz;
	vec3 ld = (inv * vec4(d, 0.0)).xyz + vec3(1e-7);
	vec3 t0 = (-1.0 - lo) / ld, t1 = (1.0 - lo) / ld;
	vec3 tmin = min(t0, t1), tmax = max(t0, t1);
	float tn = max(max(tmin.x, tmin.y), tmin.z);
	float tf = min(min(tmax.x, tmax.y), tmax.z);
	return tf >= max(tn, 0.0);
}

bool NearCar(vec3 p)
{
	if (occCount == 0) return false;
	for (int i = 0; i < carCount; i++)
		if (distance(p.xz, carCentre[i].xz) < 25.0) return true;
	return false;
}

// 4 shadow rays to points on the sun disc -> soft shadow edges
float CarShadow(vec3 p, vec3 n)
{
	if (!NearCar(p)) return 1.0;
	vec3 o = p + n * 0.03;
	vec3 t1 = normalize(cross(lightDir, vec3(0.0, 1.0, 0.0)));
	vec3 t2 = cross(lightDir, t1);
	float lit = 0.0;
	for (int s = 0; s < 4; s++)
	{
		vec2 j = vec2((s & 1) == 0 ? 1.0 : -1.0, (s & 2) == 0 ? 1.0 : -1.0) * 0.015;
		vec3 d = normalize(lightDir + t1 * j.x + t2 * j.y);
		bool hit = false;
		for (int i = 0; i < occCount; i++)
			if (RayHitsBox(occInv[i], o, d)) { hit = true; break; }
		lit += hit ? 0.0 : 0.25;
	}
	return lit;
}

// ambient occlusion under the cars: rays straight up and slightly tilted hit the car body
float CarAO(vec3 p)
{
	if (!NearCar(p)) return 1.0;
	float occ = 0.0;
	vec3 dirs[3] = vec3[](vec3(0, 1, 0), normalize(vec3(0.5, 1, 0)), normalize(vec3(-0.5, 1, 0.3)));
	for (int s = 0; s < 3; s++)
		for (int i = 0; i < occCount; i++)
			if (RayHitsBox(occInv[i], p + vec3(0, 0.02, 0), dirs[s])) { occ += 1.0; break; }
	return 1.0 - 0.22 * occ;
}

vec3 Ambient(vec3 n)
{
	return mix(vec3(0.24, 0.23, 0.20), vec3(0.33, 0.39, 0.49), n.y * 0.5 + 0.5) * ambientTint;
}

// ---------------------------------------------------------------------------------------
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x),
	           mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}

vec3 heat(float t)
{
	t = clamp(t, 0.0, 1.0);
	vec3 c0 = vec3(0.10, 0.25, 0.95);
	vec3 c1 = vec3(0.05, 0.85, 0.85);
	vec3 c2 = vec3(0.15, 0.85, 0.20);
	vec3 c3 = vec3(0.95, 0.85, 0.10);
	vec3 c4 = vec3(0.95, 0.15, 0.10);
	if (t < 0.25) return mix(c0, c1, t / 0.25);
	if (t < 0.50) return mix(c1, c2, (t - 0.25) / 0.25);
	if (t < 0.75) return mix(c2, c3, (t - 0.50) / 0.25);
	return mix(c3, c4, (t - 0.75) / 0.25);
}

void main()
{
	float au = abs(uv.x);
	vec3 n = normalize(Normal);
	float shininess = 24.0;
	float ks = 0.06;
	// fade the fine detail with distance (no shimmering)
	float footprint = length(fwidth(FragPos.xz));
	float detail = 1.0 - smoothstep(0.03, 0.35, footprint);

	// ---- asphalt: aggregate grain, large blotches ----
	float grain = vnoise(FragPos.xz * 22.0) * 0.6 + vnoise(FragPos.xz * 7.0) * 0.4;
	float blotch = vnoise(FragPos.xz * 0.35) * 0.6 + vnoise(FragPos.xz * 0.06) * 0.4;
	vec3 col = vec3(0.25, 0.255, 0.265) * (0.86 + 0.14 * blotch);
	col *= mix(1.0, 0.84 + 0.32 * grain, detail);
	// rubbered-in racing line: the ribbon is centred on Norris's actual line
	float rubber = exp(-uv.x * uv.x / (2.0 * 1.2 * 1.2));
	col *= 1.0 - 0.2 * rubber * (0.75 + 0.25 * vnoise(vec2(uv.x * 5.0, uv.y * 0.04)));
	// brake marks: the two wheel tracks where Norris was braking (aux.z < 0)
	float braking = clamp(-aux.z, 0.0, 1.0);
	float wheelTracks = exp(-pow((au - 0.8) / 0.2, 2.0));
	col *= 1.0 - 0.35 * braking * wheelTracks * (0.4 + 0.6 * vnoise(vec2(uv.x * 25.0, uv.y * 0.2)));
	// dust / marbles off the line towards the edges
	col = mix(col, vec3(0.34, 0.33, 0.31), 0.25 * smoothstep(halfWidth - 3.0, halfWidth - 0.3, au));

	if (pitLane)
	{
		// pit lane: clean asphalt, white edges, dashed fast/working lane line, speed limit lines,
		// garage boxes in the working lane (yours in yellow)
		col = vec3(0.27, 0.275, 0.285) * (0.88 + 0.12 * blotch) * mix(1.0, 0.86 + 0.28 * grain, detail);
		float x = uv.x, u = uv.y;
		if (au > halfWidth - 0.2 && au <= halfWidth) col = vec3(0.9);
		if (abs(x) < 0.08 && fract(u / 6.0) < 0.6) col = vec3(0.9);
		if (au < halfWidth && (abs(u - pitLimit.x) < 0.3 || abs(u - pitLimit.y) < 0.3)) col = vec3(0.92);
		for (int k = 0; k < boxCount; k++)
		{
			float lu = u - boxU[k] + 6.0;          // box marking 12 m long, centred on the stop position
			if (lu < 0.0 || lu > 12.0) continue;
			bool mine = k == myBox;
			vec3 lineCol = mine ? vec3(1.0, 0.82, 0.05) : vec3(0.9);
			bool inRect = lu > 0.5 && lu < 11.5 && x > 0.3 && x < 4.1;
			bool edge = inRect && (lu < 0.65 || lu > 11.35 || x < 0.45 || x > 3.95);
			if (mine && inRect) col = mix(col, vec3(1.0, 0.82, 0.05), 0.15);
			if (edge) col = lineCol;
			if (mine && abs(lu - 7.6) < 0.08 && x > 0.6 && x < 3.8) col = lineCol;   // front wheel mark
		}
		ks = 0.08;
	}
	else if (au > halfWidth - 0.25 && au <= halfWidth)
	{
		col = vec3(0.9) * (0.92 + 0.08 * grain);  // white track limit line
		ks = 0.15;
	}
	else if (au > halfWidth && au <= halfWidth + kerbWidth)
	{
		if (aux.x > 0.5)
		{
			// Monza's tricolore kerbs (red / white / green / white), ridged
			float s = mod(floor(uv.y / 1.5), 4.0);
			col = (s < 0.5) ? vec3(0.80, 0.07, 0.06) : (abs(s - 2.0) < 0.5) ? vec3(0.06, 0.55, 0.25) : vec3(0.93);
			float ridge = 0.85 + 0.15 * sin(fract(uv.y / 2.0) * 3.14159);
			col *= ridge;
			ks = 0.3; shininess = 32.0;
		}
		else
			col = vec3(0.42, 0.42, 0.40) * (0.9 + 0.1 * grain);   // concrete strip
	}
	else if (au > halfWidth + kerbWidth)
	{
		if (aux.x > 0.5)   // painted run-off at the corners: green, white line, red band (as at the Parabolica)
		{
			float o = au - halfWidth - kerbWidth;
			col = vec3(0.10, 0.52, 0.30) * (0.92 + 0.08 * vnoise(FragPos.xz * 3.0));
			if (o < 0.15 || (o > 2.6 && o < 2.85)) col = vec3(0.92);
			else if (o >= 2.85) col = vec3(0.80, 0.10, 0.08);
		}
		else               // grass verge, blends into the terrain
			col = vec3(0.19, 0.37, 0.12) * (0.85 + 0.25 * vnoise(FragPos.xz * 0.8));
		ks = 0.03;
	}

	// DRS detection lines: dashed white line across the track
	if (!pitLane && au < halfWidth)
		for (int i = 0; i < 2; i++)
			if (abs(uv.y - drsDetect[i]) < 0.2 && fract(uv.x / 1.2) < 0.5) col = vec3(0.92);

	if (pitLane) { /* no track markings on the pit lane */ }
	// start / finish line (lap distance 0)
	else if (uv.y < 2.4 && au < halfWidth)
	{
		float c = mod(floor((uv.x + 10.0) / 0.6) + floor(uv.y / 0.6), 2.0);
		col = (c < 0.5) ? vec3(0.05) : vec3(0.95);
	}

	// starting grid: 20 staggered boxes, 8 m apart, before the line
	float dd = lapLength - uv.y;
	if (!pitLane && dd > 4.0 && dd < 170.0 && au < halfWidth - 0.6)
	{
		float k = floor((dd - 6.0) / 8.0 + 0.5);
		float slot = 6.0 + 8.0 * k;
		float side = (mod(k, 2.0) < 0.5) ? 1.0 : -1.0;
		bool onSide = uv.x * side > 0.6 && au < 5.0;
		if (k >= 0.0 && k < 20.0 && onSide)
		{
			if (abs(dd - slot) < 0.12) col = vec3(0.92);
			if ((abs(au - 0.7) < 0.08 || abs(au - 4.9) < 0.08) && dd <= slot && dd > slot - 1.6) col = vec3(0.92);
		}
	}

	// DRS zones: activation line + animated green chevrons pointing in the driving direction
	if (showDrs && !pitLane && au < halfWidth)
	{
		for (int i = 0; i < drsCount; i++)
		{
			float z0 = drsZones[i].x, z1 = drsZones[i].y;
			if (uv.y >= z0 && uv.y <= z1)
			{
				float along = uv.y - z0;
				float fade = smoothstep(0.0, 40.0, along) * smoothstep(0.0, 40.0, z1 - uv.y);
				float s = fract((along + abs(uv.x) * 0.8 - time * 25.0) / 12.0);
				float chevron = smoothstep(0.0, 0.04, s) * (1.0 - smoothstep(0.14, 0.18, s));
				vec3 drsGreen = vec3(0.05, 0.85, 0.30);
				col = mix(col, drsGreen, fade * (0.10 + 0.45 * chevron));
				if (au > halfWidth - 0.65)
					col = mix(col, drsGreen, 0.8 * fade);
			}
			if (uv.y >= z0 && uv.y < z0 + 0.5)
				col = vec3(0.95);
			if (uv.y >= z0 + 1.0 && uv.y < z0 + 3.0)
				col = mix(col, vec3(0.05, 0.85, 0.30), 0.9);
		}
	}

	// telemetry overlays of the fastest lap
	if (!pitLane && au < halfWidth)
	{
		if (overlayMode == 1)
			col = mix(col, heat(aux.y), 0.8);
		else if (overlayMode == 2)
		{
			vec3 o = (aux.z < 0.0) ? vec3(0.95, 0.08, 0.08)
			                       : mix(vec3(0.25, 0.25, 0.25), vec3(0.10, 0.90, 0.25), aux.z);
			col = mix(col, o, 0.8);
		}
	}

	// ---- wet track: water darkens the asphalt, collects in puddles (noise + the low parts of the
	// camber near the edges), the racing line dries first; rain drops make ripples ----
	float water = 0.0;
	if (wetness > 0.0 && au < halfWidth + kerbWidth)
	{
		float puddle = vnoise(FragPos.xz * 0.18) * 0.65 + vnoise(FragPos.xz * 0.9) * 0.35;
		puddle = smoothstep(0.75 - 0.45 * wetness, 0.95 - 0.3 * wetness, puddle + 0.25 * smoothstep(0.5, 1.0, au / halfWidth));
		float line = exp(-pow((uv.x - 0.0) / 3.5, 2.0));          // the racing line (middle of the track) dries first
		water = clamp(wetness * (0.55 + 0.45 * puddle) * (1.0 - 0.35 * line * (1.0 - wetness)), 0.0, 1.0);
		col *= mix(1.0, 0.5, water);
		if (rain > 0.0)
		{
			// ripples: expanding rings from drops at random cells, a new drop every 0.6 s per cell
			vec2 cell = floor(FragPos.xz * 2.5);
			vec2 f = fract(FragPos.xz * 2.5) - 0.5 - (vec2(hash(cell), hash(cell + 7.3)) - 0.5) * 0.6;
			float ph = fract(time * 1.6 + hash(cell + 1.7));
			float ring = sin((length(f) - ph * 0.5) * 60.0) * (1.0 - ph) * smoothstep(0.0, 0.05, 0.5 * ph - abs(length(f) - 0.5 * ph) + 0.05);
			n = normalize(n + vec3(f.x, 0.0, f.y) * ring * 0.25 * rain * water);
		}
		ks = mix(ks, 0.9, water);
		shininess = mix(shininess, 180.0, water);
	}

	// ---- lighting: hemisphere ambient + sun (with ray traced shadows) + Phong highlight ----
	float shadow = min(StaticShadow(FragPos), CarShadow(FragPos, n));
	float ao = CarAO(FragPos);
	float diff = max(dot(n, lightDir), 0.0);
	vec3 viewDir = normalize(viewPos - FragPos);
	vec3 reflectDir = reflect(-lightDir, n);
	float spec = pow(max(dot(viewDir, reflectDir), 0.0), shininess);
	vec3 color = col * (Ambient(n) * ao + 0.85 * diff * lightColor * shadow) + ks * spec * lightColor * shadow;

	// CG9 reflection ray off the water: the sky along the mirrored view ray, or a car if the ray
	// hits one of the car boxes (the same boxes the shadow rays use); Schlick fresnel
	if (water > 0.0)
	{
		vec3 R = reflect(-viewDir, n);
		vec3 env = mix(skyHorizon, skyZenith, pow(max(R.y, 0.0), 0.45));
		env += lightColor * pow(max(dot(R, lightDir), 0.0), 400.0) * 3.0 * shadow;
		if (NearCar(FragPos))
			for (int i = 0; i < occCount; i++)
				if (RayHitsBox(occInv[i], FragPos + n * 0.02, R)) { env = mix(env, carColour[i / 9] * (0.25 * ambientTint + 0.4 * lightColor), 0.55); break; }
		float fres = 0.04 + 0.96 * pow(1.0 - max(dot(viewDir, n), 0.0), 5.0);
		color = mix(color, env, water * clamp(0.15 + 0.85 * fres, 0.0, 0.9));
	}

	float d = length(viewPos - FragPos) * fogDensity;
	float fog = 1.0 - exp(-d * d);
	FragColor = vec4(mix(color, fogColor, clamp(fog, 0.0, 1.0)), 1.0);
}
