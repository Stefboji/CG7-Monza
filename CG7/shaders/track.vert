#version 330 core
// Track ribbon generated on the CPU from the FastF1 centerline
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aUV;   // x = lateral offset (m), y = lap distance (m)
layout (location = 3) in vec3 aAux;  // x = kerb flag, y = speed 0..1, z = throttle 0..1 (-1 = braking)

out vec3 FragPos;
out vec3 Normal;
out vec2 uv;
out vec3 aux;

uniform mat4 view;
uniform mat4 proj;

void main()
{
	FragPos = aPos;
	Normal = aNormal;
	uv = aUV;
	aux = aAux;
	gl_Position = proj * view * vec4(aPos, 1.0);
}
