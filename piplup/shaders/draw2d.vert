#version 460
#extension GL_EXT_buffer_reference : require
// mirrors pip__gpu_quad in core/draw2d.hpp
struct Quad { vec2 center, half_size, axis; float radius, thickness; vec4 uv; uint color, texture_id, is_letter, pad; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Quads { vec2 screen; vec2 pad; Quad v[]; };
layout(push_constant) uniform Push { Quads quads; };

layout(location = 0) out vec2 out_local;            // pixels from the centre, before rotation
layout(location = 1) out vec2 out_uv;
layout(location = 2) flat out vec4 out_color;
layout(location = 3) flat out vec4 out_shape;       // half size, radius, thickness
layout(location = 4) flat out uvec2 out_texture;    // id; 1 = a letter, 2 = colours multiplied by alpha
layout(location = 5) flat out vec4 out_uv_bounds;

void main() {
    const vec2 corners[6] = vec2[](vec2(-1,-1), vec2(-1,1), vec2(1,1), vec2(-1,-1), vec2(1,1), vec2(1,-1));
    Quad q = quads.v[gl_InstanceIndex];
    // one pixel bigger all round, so the smooth edge has room
    vec2 half_size = max(q.half_size, vec2(1e-4)), corner = corners[gl_VertexIndex];
    out_local = corner * (half_size + (q.is_letter == 1 ? 0 : 1));
    out_uv = mix(q.uv.xy, q.uv.zw, out_local / half_size * 0.5 + 0.5);
    out_uv_bounds = vec4(min(q.uv.xy, q.uv.zw), max(q.uv.xy, q.uv.zw));
    vec4 c = unpackUnorm4x8(q.color);
    out_color = vec4(mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), greaterThan(c.rgb, vec3(0.04045))), c.a);
    out_shape = vec4(q.half_size, q.radius, q.thickness);
    out_texture = uvec2(q.texture_id, q.is_letter);
    vec2 pixel = q.center + out_local.x * q.axis + out_local.y * vec2(-q.axis.y, q.axis.x);
    gl_Position = vec4(pixel / quads.screen * 2 - 1, 0, 1);
}
