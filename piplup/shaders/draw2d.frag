#version 460
#extension GL_EXT_nonuniform_qualifier : require
layout(set = 0, binding = 0) uniform sampler2D textures[];
layout(location = 0) in vec2 local;
layout(location = 1) in vec2 uv;
layout(location = 2) flat in vec4 color;
layout(location = 3) flat in vec4 shape;
layout(location = 4) flat in uvec2 tex;
layout(location = 5) flat in vec4 uv_bounds;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 texel = textureGrad(textures[nonuniformEXT(tex.x)], clamp(uv, uv_bounds.xy, uv_bounds.zw), dFdx(uv), dFdy(uv));
    float coverage;
    if (tex.y == 1) {       // a letter: the texel is the distance to its outline
        coverage = clamp((texel.r - 0.5) * shape.w + 0.5, 0, 1);
        texel = vec4(1);
    } else {                // distance to a rounded rectangle, in pixels, negative inside
        vec2 q = abs(local) - shape.xy + shape.z;
        float d = length(max(q, 0)) + min(max(q.x, q.y), 0) - shape.z;
        if (shape.w > 0) d = max(d, -d - shape.w);
        coverage = clamp(0.5 - d, 0, 1);
    }
    if (tex.y == 2) {       // what a window without a sky holds is multiplied by its alpha already
        out_color = texel * vec4(color.rgb, 1) * color.a * coverage;
        return;
    }
    vec4 c = texel * color;
    out_color = vec4(c.rgb, 1) * c.a * coverage;     // premultiplied
}
