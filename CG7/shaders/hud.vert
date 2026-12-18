#version 330 core
// 2D overlay in pixel coordinates (orthographic projection)
layout (location = 0) in vec2 aPos;

out vec2 uv;

uniform mat4 proj;
uniform mat4 model;

void main()
{
	uv = aPos;   // the unit quad doubles as texture coordinates (report images)
	gl_Position = proj * model * vec4(aPos, 0.0, 1.0);
}
