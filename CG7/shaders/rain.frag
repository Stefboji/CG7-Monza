#version 330 core
in float vAlpha;
out vec4 FragColor;
uniform vec3 rainColor;   // lit by the sky
void main()
{
	FragColor = vec4(rainColor, vAlpha);
}
