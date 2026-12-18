#version 330 core
out vec4 FragColor;

in vec2 tex;
in vec3 FragPos;
in vec3 Normal;

uniform sampler2D diffuseMap;
uniform vec3 lightDir;     // direction TO the sun (normalized)
uniform vec3 lightColor;
uniform vec3 viewPos;
uniform vec3 fogColor;
uniform float fogDensity;
uniform vec3 ambientTint;
uniform float wetness;

// ray traced shadows (CG9 shadow rays) - see track.frag
uniform sampler2D shadowMap;
uniform vec3 shadowMapRect;
uniform mat4 occInv[36];       // up to 4 cars x 9 boxes
uniform int occCount;
uniform vec3 carCentre[4];
uniform int carCount;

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

float CarShadow(vec3 p, vec3 n)
{
	bool nearCar = false;
	for (int i = 0; i < carCount; i++)
		if (distance(p.xz, carCentre[i].xz) < 25.0) nearCar = true;
	if (occCount == 0 || !nearCar) return 1.0;
	vec3 o = p + n * 0.05;
	for (int i = 0; i < occCount; i++)
		if (RayHitsBox(occInv[i], o, lightDir)) return 0.0;
	return 1.0;
}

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
	vec3 base = texture(diffuseMap, tex).rgb;
	float footprint = length(fwidth(FragPos.xz));
	float detail = 1.0 - smoothstep(0.05, 0.6, footprint);
	// close-up grass detail, larger colour variation further away
	float fine = mix(1.0, 0.8 + 0.4 * vnoise(FragPos.xz * 3.0), detail);
	float mid = 0.85 + 0.25 * vnoise(FragPos.xz * 0.6);
	float large = 0.9 + 0.2 * vnoise(FragPos.xz * 0.03);
	base *= fine * mid * large;
	base *= mix(1.0, 0.78, wetness);   // wet grass is darker

	vec3 n = normalize(Normal);
	float diff = max(dot(n, lightDir), 0.0);
	float shadow = min(StaticShadow(FragPos), CarShadow(FragPos, n));
	vec3 ambient = mix(vec3(0.24, 0.23, 0.20), vec3(0.33, 0.39, 0.49), n.y * 0.5 + 0.5) * ambientTint;
	vec3 color = base * (ambient + 0.85 * diff * lightColor * shadow);

	float d = length(viewPos - FragPos) * fogDensity;
	float fog = 1.0 - exp(-d * d);
	FragColor = vec4(mix(color, fogColor, clamp(fog, 0.0, 1.0)), 1.0);
}
