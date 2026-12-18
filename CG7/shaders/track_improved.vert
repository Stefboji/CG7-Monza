#version 330 core
// Vertex shader for improved track (TrackImproved.cpp)
// Attributes match TrackImproved.cpp TV struct: p, n, uv, aux

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec3 aAux;

out vec3 FragPos;
out vec3 Normal;
out vec2 uv;
out vec3 aux;

uniform mat4 model;
uniform mat4 view;
uniform mat4 proj;

void main()
{
    vec4 worldPos = model * vec4(aPos, 1.0);
    FragPos = worldPos.xyz;
    Normal = mat3(model) * aNormal;
    uv = aUV;
    aux = aAux;
    gl_Position = proj * view * worldPos;
}