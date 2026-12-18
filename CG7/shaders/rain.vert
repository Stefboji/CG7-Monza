#version 330 core
// Rain drops: one line per drop (head and tail of the streak), alpha per vertex
layout(location = 0) in vec4 aPosAlpha;
out float vAlpha;
uniform mat4 view;
uniform mat4 proj;
void main()
{
	vAlpha = aPosAlpha.w;
	gl_Position = proj * view * vec4(aPosAlpha.xyz, 1.0);
}
