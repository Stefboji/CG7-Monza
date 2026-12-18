#version 330 core
out vec4 FragColor;

in vec3 FragPos;
in vec3 Normal;
in vec3 Color;
in vec2 UV;

uniform vec3 lightDir;
uniform vec3 lightColor;
uniform vec3 viewPos;
uniform vec3 fogColor;
uniform float fogDensity;

uniform float ks;          // specular coefficient
uniform float shininess;
uniform bool unlit;        // emissive markers
uniform bool useTexture;   // diffuse texture from the model's material
uniform sampler2D diffuseTex;

uniform float reflectivity;   // > 0: ray traced reflection (car paint)
uniform float groundY;        // height of the ground plane under the car (reflection rays)
uniform float sunVisibility;  // 0..1: is the car itself in the shadow of a tree / grandstand
uniform bool fence;
uniform vec3 ambientTint;
uniform vec3 skyHorizon;
uniform vec3 skyZenith;
uniform float wetness;           // catch fence: wire mesh pattern, partly transparent

// sky seen along a direction (same as sky.frag)
vec3 SkyColor(vec3 d)
{
	float h = max(d.y, 0.0);
	vec3 sky = mix(skyHorizon, skyZenith, pow(h, 0.45));
	float sun = max(dot(d, lightDir), 0.0);
	return sky + lightColor * (pow(sun, 900.0) * 6.0 + pow(sun, 12.0) * 0.18);
}

void main()
{
	vec3 albedo = useTexture ? texture(diffuseTex, UV).rgb : Color;
	// grandstand seats are tagged with magenta: fill them with a crowd (mostly red, like Monza)
	if (Color.r > 0.99 && Color.g < 0.01 && Color.b > 0.99)
	{
		vec3 cell = floor(FragPos * vec3(2.2, 1.6, 2.2));
		float h = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
		float h2 = fract(h * 91.7);
		if (h < 0.42)      albedo = vec3(0.78, 0.06, 0.05);   // red shirts / flags
		else if (h < 0.55) albedo = vec3(0.95, 0.45, 0.05);   // orange
		else if (h < 0.67) albedo = vec3(0.92);               // white
		else if (h < 0.76) albedo = vec3(0.10, 0.25, 0.70);   // blue
		else if (h < 0.82) albedo = vec3(0.95, 0.85, 0.15);   // yellow
		else if (h < 0.90) albedo = vec3(0.80, 0.62, 0.48);   // skin / bare arms
		else               albedo = vec3(0.18, 0.18, 0.20);   // empty seat
		albedo *= 0.85 + 0.3 * h2;
	}
	float alpha = 1.0;
	if (fence)
	{
		// diamond wire mesh (5 cm wire, 12 cm cells) + 2 horizontal cables, anti-aliased with fwidth
		vec2 g = vec2(UV.x + UV.y, UV.x - UV.y) / 0.12;
		vec2 w = fwidth(g) + 1e-4;
		vec2 a = smoothstep(vec2(0.5) - w - 0.04, vec2(0.5) - 0.04, abs(fract(g) - 0.5));
		float wire = max(a.x, a.y);
		float cable = 1.0 - smoothstep(0.0, 0.04 + fwidth(UV.y), min(abs(UV.y - 0.1), abs(UV.y - 3.4)));
		float coverage = max(wire, cable);
		// far away the wires are thinner than a pixel: use their average coverage
		alpha = mix(coverage, 0.28, clamp(length(w) * 3.0, 0.0, 1.0));
		if (alpha < 0.02) discard;
	}

	vec3 color;
	if (unlit)
		color = albedo;
	else
	{
		vec3 n = normalize(Normal);
		if (!gl_FrontFacing) n = -n;   // thin / mirrored geometry is lit from both sides
		float diff = max(dot(n, lightDir), 0.0);
		vec3 viewDir = normalize(viewPos - FragPos);
		vec3 reflectDir = reflect(-lightDir, n);
		float spec = pow(max(dot(viewDir, reflectDir), 0.0), shininess);
		vec3 ambient = mix(vec3(0.24, 0.23, 0.20), vec3(0.33, 0.39, 0.49), n.y * 0.5 + 0.5) * ambientTint;
		color = albedo * (ambient + 0.85 * diff * lightColor * sunVisibility) + ks * spec * lightColor * sunVisibility;

		if (reflectivity > 0.0)
		{
			// CG9 reflection ray (depth 1): reflect the view ray at the surface, intersect it with the
			// ground plane under the car, otherwise it sees the sky. Fresnel (Schlick) decides how much.
			vec3 I = normalize(FragPos - viewPos);
			vec3 R = reflect(I, n);
			vec3 env;
			if (R.y < -0.001)
			{
				float t = (groundY - FragPos.y) / R.y;
				vec3 hp = FragPos + R * max(t, 0.0);
				float far = clamp(t / 60.0, 0.0, 1.0);
				env = mix(vec3(0.07, 0.07, 0.075), vec3(0.16, 0.2, 0.12), far);   // asphalt close, grass further
			}
			else
				env = SkyColor(R);
			float fres = 0.04 + 0.96 * pow(1.0 - max(dot(-I, n), 0.0), 5.0);
			color = mix(color, env, clamp(reflectivity * (0.25 + 0.75 * fres), 0.0, 1.0));
		}
	}

	float d = length(viewPos - FragPos) * fogDensity;
	float fog = 1.0 - exp(-d * d);
	FragColor = vec4(mix(color, fogColor, clamp(fog, 0.0, 1.0)), alpha);
}
