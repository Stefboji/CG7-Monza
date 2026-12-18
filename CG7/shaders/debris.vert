#version 330 core
// Debris particles: one camera facing quad per particle (instanced, 4 vertices = triangle strip)
layout(location = 0) in vec4 aPosSize;     // per instance: world position, size (m)
layout(location = 1) in vec4 aColorAlpha;  // per instance: colour, alpha
layout(location = 2) in float aType;       // per instance: 0 grass, 1 dirt, 2 gravel, 3 dust

out vec3 vColor;
out float vAlpha;
out vec2 vUV;
out vec3 vWorld;
flat out int vType;

uniform mat4 view;
uniform mat4 proj;
uniform vec3 camRight;
uniform vec3 camUp;

void main()
{
	const vec2 corners[4] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(1, 1));   // strip order
	vec2 c = corners[gl_VertexID];
	int type = int(aType + 0.5);
	vec2 scale = aPosSize.w * ((type == 0) ? vec2(0.7, 1.3) : vec2(1.0));   // grass clumps are taller
	vec3 wp = aPosSize.xyz + camRight * (c.x * scale.x) + camUp * (c.y * scale.y);
	vColor = aColorAlpha.rgb;
	vAlpha = aColorAlpha.a;
	vUV = c;
	vWorld = wp;
	vType = type;
	gl_Position = proj * view * vec4(wp, 1.0);
}
