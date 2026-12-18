#version 330 core
// full screen triangle; the fragment shader turns every pixel into a camera ray (CG9 primaryRay)
out vec2 ndc;

void main()
{
	vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
	ndc = p;
	gl_Position = vec4(p, 0.9999, 1.0);
}
