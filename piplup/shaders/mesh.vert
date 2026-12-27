#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "common.glsl"
#ifdef CUSTOM_VERTEX
#include "surface.glsl"
#include "custom.glsl"
#endif
layout(location = 0) out vec3 out_position;
layout(location = 1) out vec3 out_normal;
layout(location = 2) flat out uint out_instance;
layout(location = 3) out vec2 out_uv;

// Every draw is one cluster. Its indices point straight into the buffer of all vertices, so a vertex shared by
// several triangles is only processed once.
void main() {
    Vertex v = scene.vertices.v[gl_VertexIndex];
    mat4 transform = scene.instances.v[gl_InstanceIndex].transform;
    uint bone = scene.instances.v[gl_InstanceIndex].first_bone;
    if (bone != 0) {
        Skin s = scene.skins.v[gl_VertexIndex + scene.instances.v[gl_InstanceIndex].skin_offset];
        vec4 weight = vec4(unpackUnorm2x16(s.weights01), unpackUnorm2x16(s.weights23));
        transform = transform * (scene.bones.v[bone + (s.joints01 & 0xFFFFu)] * weight.x + scene.bones.v[bone + (s.joints01 >> 16)] * weight.y +
                                 scene.bones.v[bone + (s.joints23 & 0xFFFFu)] * weight.z + scene.bones.v[bone + (s.joints23 >> 16)] * weight.w);
    }
    mat3 m = mat3(transform);
    // Cofactor matrix: the inverse transpose without the division, right under any scale.
    mat3 cofactor = mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    if (dot(m[0], cofactor[0]) < 0) cofactor = -cofactor;  // mirrored: keep the normals pointing out

    out_position = (transform * vec4(v.px, v.py, v.pz, 1)).xyz;
    out_normal = cofactor * vec3(v.nx, v.ny, v.nz);
    out_uv = vec2(v.u, v.v);
#ifdef CUSTOM_VERTEX
    Point p = Point(out_position, out_normal, out_uv, scene.materials.v[scene.instances.v[gl_InstanceIndex].material].params, scene.instances.v[gl_InstanceIndex].custom);
    vertex(p);
    out_position = p.position;
    out_normal = p.normal;
    out_uv = p.uv;
#endif
    // PIP_VIEW_CLUSTERS needs a number per cluster and no instance. Every vertex pays for an output, so they share.
    out_instance = scene.debug_view == 1 ? scene.commands.v[first_draw + gl_DrawID].first_index / 3 : gl_InstanceIndex;
    gl_Position = scene.view_proj * vec4(out_position, 1);
    gl_ClipDistance[0] = scene.in_mirror != 0 ? out_position.y - scene.mirror_height : 1;  // cuts off what is under water
}
