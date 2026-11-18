#version 450
// A vertex colour and texture coordinate, interpolated across the triangle.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in float v_fog;

layout(location = 0) out vec4 o_color;

// Untextured draws bind a 1x1 white texture, so one shader covers both cases.
layout(set = 0, binding = 0) uniform sampler2D u_texture;

// u_alpha_test: x is the reference alpha (0 to 1), y is 1 while alpha testing is on and 0
// while it is off. u_fog_color: rgb is the fog colour, a is 1 while fog is on.
layout(push_constant) uniform Push { vec4 u_alpha_test; vec4 u_fog_color; } pc;

void main()
{
	vec4 colour = texture(u_texture, v_uv) * v_color;
	// Xenos has no fixed-function alpha test; GameMaker's is a hard cutoff on the sampled alpha.
	if (pc.u_alpha_test.y > 0.5 && colour.a < pc.u_alpha_test.x) discard;
	// Fog replaces the RGB with the fog colour by the vertex stage's factor, keeping alpha.
	colour.rgb = mix(colour.rgb, pc.u_fog_color.rgb, clamp(v_fog, 0.0, 1.0) * pc.u_fog_color.a);
	o_color = colour;
}
