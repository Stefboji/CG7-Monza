#version 330 core
out vec4 FragColor;
in vec2 ndc;

uniform mat4 invViewProj;   // pixel -> world: the primary ray of this pixel (like CG9 Camera::primaryRay)
uniform vec3 viewPos;
uniform vec3 lightDir;
uniform vec3 lightColor;
uniform vec3 skyHorizon;    // sky colours from the time of day and the weather (Weather.cpp)
uniform vec3 skyZenith;
uniform vec3 ambientTint;
uniform float cloud;        // cloud cover 0..1
uniform float rain;         // rain 0..1
uniform float night;        // 0 day .. 1 night (stars)

float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x),
	           mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}

void main()
{
	vec4 w = invViewProj * vec4(ndc, 1.0, 1.0);
	vec3 dir = normalize(w.xyz / w.w - viewPos);

	float h = max(dir.y, 0.0);
	vec3 sky = mix(skyHorizon, skyZenith, pow(h, 0.45));

	// stars at night (hidden by the clouds)
	if (night > 0.0 && dir.y > 0.0)
	{
		vec2 sp = dir.xz / (dir.y + 0.3) * 220.0;
		float s = hash(floor(sp));
		float star = step(0.9965, s) * (0.5 + 0.5 * hash(floor(sp) + 3.1));
		sky += vec3(star) * night * (1.0 - cloud) * smoothstep(0.0, 0.2, dir.y);
	}
	// sun disc + glow (dimmed by the clouds)
	float sun = max(dot(dir, lightDir), 0.0);
	sky += lightColor * (pow(sun, 900.0) * 6.0 * (1.0 - 0.9 * cloud) + pow(sun, 12.0) * 0.18);

	// clouds: intersect the ray with a cloud plane 2 km up; more cover = lower threshold,
	// rain clouds are dark grey
	if (dir.y > 0.02)
	{
		vec2 cp = dir.xz / dir.y * 2.0;
		float c = vnoise(cp * 0.8) * 0.6 + vnoise(cp * 2.3) * 0.3 + vnoise(cp * 6.0) * 0.1;
		c = smoothstep(0.55 - 0.45 * cloud, 0.85 - 0.25 * cloud, c) * smoothstep(0.02, 0.25, dir.y);
		vec3 lit = vec3(0.97) * ambientTint + lightColor * 0.15;
		vec3 cloudCol = mix(lit, vec3(0.30, 0.31, 0.34) * ambientTint, rain * 0.8 + cloud * 0.2);
		sky = mix(sky, cloudCol, c * (0.7 + 0.25 * cloud));
	}
	// below the horizon (never visible over the terrain, but keep it neutral)
	if (dir.y < 0.0) sky = skyHorizon;
	FragColor = vec4(sky, 1.0);
}
