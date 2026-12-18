#version 330 core
out vec4 FragColor;

uniform sampler2D diffuseMap; 

in vec2 tex; //the texture coordinates calculated in the vertex shader

  
void main()
{
	//todo: use texture for the terrain
	FragColor = texture(diffuseMap, tex);
} 


