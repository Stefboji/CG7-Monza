#version 330 core
out vec4 FragColor;
in vec2 uv;

uniform vec4 color;
uniform bool useTex;      // report images
uniform sampler2D tex;

void main()
{
	FragColor = useTex ? texture(tex, uv) * color : color;
}
