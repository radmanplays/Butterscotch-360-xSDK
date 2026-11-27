#version 450
// A vertex colour and texture coordinate, interpolated across the triangle.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;

layout(location = 0) out vec4 o_color;

// Untextured draws bind a 1x1 white texture, so one shader covers both cases.
layout(set = 0, binding = 0) uniform sampler2D u_texture;

// u_alpha_test: x is the reference alpha (0 to 1), y is 1 while alpha testing is on and 0
// while it is off. u_fog_color carries fog state for GameMaker shaders; the default shader
// does not mix it because the hand-assembled vertex stage has no fog factor.
layout(push_constant) uniform Push { vec4 u_alpha_test; vec4 u_fog_color; } pc;

void main()
{
	vec4 colour = texture(u_texture, v_uv) * v_color;
	// Xenos has no fixed-function alpha test; GameMaker's is a hard cutoff on the sampled alpha.
	if (pc.u_alpha_test.y > 0.5 && colour.a < pc.u_alpha_test.x) discard;
	o_color = colour;
}
