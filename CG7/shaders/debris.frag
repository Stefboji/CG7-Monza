#version 330 core
in vec3 vColor;
in float vAlpha;
in vec2 vUV;
in vec3 vWorld;
flat in int vType;

out vec4 FragColor;

uniform vec3 lightDir;
uniform vec3 lightColor;
uniform vec3 viewPos;
uniform vec3 fogColor;
uniform float fogDensity;
uniform vec3 ambientTint;

void main()
{
	float r = length(vUV);
	float alpha = vAlpha;
	vec3 n = vec3(0.0, 1.0, 0.0);
	if (vType == 3)            // dust: soft round puff
	{
		alpha *= 1.0 - smoothstep(0.2, 1.0, r);
		if (alpha < 0.01) discard;
	}
	else if (vType == 0)       // grass clump: a few blades, narrow at the top
	{
		float y = vUV.y * 0.5 + 0.5;               // 0 bottom .. 1 top
		float blades = abs(fract(vUV.x * 1.5 + 0.5) - 0.5) * 2.0;
		if (blades > 1.0 - y * 0.85 || r > 1.4) discard;
	}
	else                       // dirt / gravel: rough round chunk, lit like a little ball
	{
		float rough = 0.85 + 0.15 * sin(atan(vUV.y, vUV.x) * 5.0 + vColor.r * 40.0);
		if (r > rough) discard;
		n = normalize(vec3(vUV * 0.8, sqrt(max(1.0 - r * r, 0.0))));
		n = normalize(vec3(n.x, n.z, n.y));
	}

	float diff = max(dot(n, lightDir), 0.0);
	vec3 ambient = vec3(0.33, 0.36, 0.40) * ambientTint;
	vec3 color = vColor * (ambient + 0.8 * diff * lightColor);
	if (vType == 3) color = vColor * (0.6 * ambientTint + 0.5 * lightColor);   // dust scatters light

	float d = length(viewPos - vWorld) * fogDensity;
	float fog = 1.0 - exp(-d * d);
	FragColor = vec4(mix(color, fogColor, clamp(fog, 0.0, 1.0)), alpha);
}
