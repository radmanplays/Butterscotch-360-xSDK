#version 450
// A batched vertex: its position in game space, its colour and where it samples the texture.
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;
// Reference GLSL for the GL backend. The Xbox default vertex shader is hand-assembled as a
// pass-through and does not emit this fog factor.
layout(location = 2) out float v_fog;

// u_wvp is set before each draw; u_world_view and u_fog_range follow it in the same block.
// x360_renderer.c relies on this declaration order (see x360SetVertexConstants), so the
// members must not be reordered without updating the offsets there.
layout(push_constant) uniform Push {
	mat4 u_wvp;
	mat4 u_world_view;
	// x is 1/(fogEnd - fogStart) (0 when the range is empty), y is fogEnd.
	vec2 u_fog_range;
} pc;

void main()
{
	// Xenos clip space matches D3D9's: z runs 0 (near) to w (far), so the game's
	// matrices are used as-is and no GL-style z conversion is applied.
	gl_Position = pc.u_wvp * vec4(a_position, 1.0);
	v_color = a_color;
	v_uv = a_uv;
	// The same depth-based factor the GL backend computes; the enable flag is applied in
	// the fragment stage, so the fog colour is only mixed in while fog is on.
	float depth = (pc.u_world_view * vec4(a_position, 1.0)).z;
	v_fog = 1.0 - (pc.u_fog_range.y - depth) * pc.u_fog_range.x;
}
