// piplup - vectors and matrices, with the names and layout pix uses.
#ifndef PIP_MATH_HPP
#define PIP_MATH_HPP
#include <math.h>

struct vec2 { float x, y; };
struct vec3 { float x, y, z; };
struct vec4 { float x, y, z, w; };
struct quat { float x, y, z, w; };   // a rotation
struct mat4 { float data[16]; };   // column-major: data[column * 4 + row]

#define PIP_PI 3.14159265358979f

static inline vec3  v3(float x, float y, float z) { return { x, y, z }; }
static inline vec4  v4(float x, float y, float z, float w) { return { x, y, z, w }; }
static inline vec3  v3add(vec3 a, vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static inline vec3  v3sub(vec3 a, vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static inline vec3  v3scale(vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static inline float v3dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float v3len(vec3 a) { return sqrtf(v3dot(a, a)); }
static inline vec3  v3cross(vec3 a, vec3 b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static inline vec3 v3norm(vec3 a) {
    float l = v3len(a);
    return l > 0 ? v3scale(a, 1 / l) : a;
}

static inline vec3 v3lerp(vec3 a, vec3 b, float t) { return v3add(v3scale(a, 1 - t), v3scale(b, t)); }

static inline quat quat_norm(quat q) {
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 0 ? quat{ q.x / l, q.y / l, q.z / l, q.w / l } : quat{ 0, 0, 0, 1 };
}
// turns from a to b at an even speed, the short way round
static inline quat quat_slerp(quat a, quat b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w, side = d < 0 ? -1.0f : 1.0f;
    float ka = 1 - t, kb = t;
    if (fabsf(d) < 0.9995f) {           // closer than that, a straight line is as good
        float angle = acosf(fabsf(d)), s = sinf(angle);
        ka = sinf(angle * (1 - t)) / s;
        kb = sinf(angle * t) / s;
    }
    kb *= side;
    return quat_norm({ a.x * ka + b.x * kb, a.y * ka + b.y * kb, a.z * ka + b.z * kb, a.w * ka + b.w * kb });
}

static inline mat4 mat4_scale(float x, float y, float z) { return { { x,0,0,0, 0,y,0,0, 0,0,z,0, 0,0,0,1 } }; }
static inline mat4 mat4_translate(float x, float y, float z) { return { { 1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1 } }; }
static inline mat4 mat4_identity() { return mat4_scale(1, 1, 1); }
// a * b: applies b first, then a
static inline mat4 mat4_mul(const mat4& a, const mat4& b) {
    mat4 r = {};
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++)
            for (int row = 0; row < 4; row++) r.data[c * 4 + row] += a.data[k * 4 + row] * b.data[c * 4 + k];
    return r;
}
static inline mat4 mat4_rotate(vec3 axis, float radians) {
    vec3 a = v3norm(axis);
    float c = cosf(radians), s = sinf(radians), t = 1 - c;
    return { { t*a.x*a.x + c,     t*a.x*a.y + s*a.z, t*a.x*a.z - s*a.y, 0,
               t*a.x*a.y - s*a.z, t*a.y*a.y + c,     t*a.y*a.z + s*a.x, 0,
               t*a.x*a.z + s*a.y, t*a.y*a.z - s*a.x, t*a.z*a.z + c,     0,  0, 0, 0, 1 } };
}
static inline vec3 quat_rotate(quat q, vec3 v) {
    vec3 axis = { q.x, q.y, q.z }, t = v3scale(v3cross(axis, v), 2);
    return v3add(v3add(v, v3scale(t, q.w)), v3cross(axis, t));
}
// the shortest turn that makes direction a point along b; both of length 1
static inline quat quat_between(vec3 a, vec3 b) {
    vec3 axis = v3cross(a, b);
    return quat_norm({ axis.x, axis.y, axis.z, 1 + v3dot(a, b) });
}
static inline vec3 mat4_point(const mat4& m, vec3 p) {
    return { m.data[0] * p.x + m.data[4] * p.y + m.data[8] * p.z + m.data[12], m.data[1] * p.x + m.data[5] * p.y + m.data[9] * p.z + m.data[13],
             m.data[2] * p.x + m.data[6] * p.y + m.data[10] * p.z + m.data[14] };
}
// the point that m moves to p; m must not flatten anything
static inline vec3 mat4_unpoint(const mat4& m, vec3 p) {
    vec3 x = { m.data[0], m.data[1], m.data[2] }, y = { m.data[4], m.data[5], m.data[6] }, z = { m.data[8], m.data[9], m.data[10] };
    vec3 yz = v3cross(y, z), d = v3sub(p, { m.data[12], m.data[13], m.data[14] });
    float volume = v3dot(x, yz);
    return { v3dot(d, yz) / volume, v3dot(d, v3cross(z, x)) / volume, v3dot(d, v3cross(x, y)) / volume };
}
// scales first, then turns, then moves
static inline mat4 mat4_from_trs(vec3 t, quat q, vec3 s) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    return { { (1 - 2 * (y*y + z*z)) * s.x, 2 * (x*y + z*w) * s.x, 2 * (x*z - y*w) * s.x, 0,
               2 * (x*y - z*w) * s.y, (1 - 2 * (x*x + z*z)) * s.y, 2 * (y*z + x*w) * s.y, 0,
               2 * (x*z + y*w) * s.z, 2 * (y*z - x*w) * s.z, (1 - 2 * (x*x + y*y)) * s.z, 0,  t.x, t.y, t.z, 1 } };
}

#endif // PIP_MATH_HPP
