#version 450

// Puts a render target's content back at the start of a pass, see dxvk_panvk_swap.inc.

#extension GL_EXT_samplerless_texture_functions : require

layout(set = 0, binding = 0) uniform texture2DArray s_image;
layout(location = 0) out vec4 o_color;

void main() {
  o_color = texelFetch(s_image, ivec3(gl_FragCoord.xy, 0), 0);
}
