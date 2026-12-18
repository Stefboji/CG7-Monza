#version 330 core
// Terrain from a heightmap (CG7): the grid is flat in [0;1] x [0;1],
// the height (y) is read from the heightmap that was built from the
// FastF1 elevation (Z) of the Monza circuit.
layout (location = 0) in vec3 aPos;

out vec2 tex;
out vec3 FragPos;
out vec3 Normal;

uniform mat4 view;
uniform mat4 proj;

uniform sampler2D heightmap;
uniform float terrainMinX;
uniform float terrainMinZ;
uniform float terrainSize;   // meters (square terrain)
uniform float heightMin;     // meters for heightmap value 0
uniform float heightMax;     // meters for heightmap value 1

float H(vec2 uv)
{
	return heightMin + textureLod(heightmap, uv, 0.0).r * (heightMax - heightMin);
}

void main()
{
	tex = aPos.xz;
	float h = H(tex);

	// normal from central differences of the heightmap
	vec2 texel = 1.0 / vec2(textureSize(heightmap, 0));
	float hL = H(tex - vec2(texel.x, 0.0));
	float hR = H(tex + vec2(texel.x, 0.0));
	float hD = H(tex - vec2(0.0, texel.y));
	float hU = H(tex + vec2(0.0, texel.y));
	float cell = terrainSize * texel.x;
	Normal = normalize(vec3(hL - hR, 2.0 * cell, hD - hU));

	FragPos = vec3(terrainMinX + aPos.x * terrainSize, h, terrainMinZ + aPos.z * terrainSize);
	gl_Position = proj * view * vec4(FragPos, 1.0);
}
