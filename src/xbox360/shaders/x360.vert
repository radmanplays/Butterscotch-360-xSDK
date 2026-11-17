#version 450
// A batched vertex: its position in game space, its colour and where it samples the texture.
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;

// The world-view-projection the renderer sets before each draw, column-major.
layout(push_constant) uniform Push { mat4 u_wvp; } pc;

void main()
{
	// Xenos clip space matches D3D9's: z runs 0 (near) to w (far), so the game's
	// matrices are used as-is and no GL-style z conversion is applied.
	gl_Position = pc.u_wvp * vec4(a_position, 1.0);
	v_color = a_color;
	v_uv = a_uv;
}
