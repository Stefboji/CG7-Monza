#version 330 core
// Phong lit objects: car, wheels, trees, grandstands, gantry, markers
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec3 aColor;  // per-vertex color (or a constant generic attribute)
layout (location = 3) in vec2 aUV;     // texture coordinates (models with textures)

out vec3 FragPos;
out vec3 Normal;
out vec3 Color;
out vec2 UV;

uniform mat4 model;
uniform mat4 view;
uniform mat4 proj;

void main()
{
	FragPos = vec3(model * vec4(aPos, 1.0));
	Normal = mat3(transpose(inverse(model))) * aNormal;
	Color = aColor;
	UV = aUV;
	gl_Position = proj * view * vec4(FragPos, 1.0);
}
