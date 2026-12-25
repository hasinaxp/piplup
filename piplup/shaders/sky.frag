#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec3 ray;
layout(location = 0) out vec4 out_color;

float hash(vec3 p) {
    uvec3 q = uvec3(ivec3(p)) * uvec3(1597334673u, 3812015801u, 2798796415u);
    return float((q.x ^ q.y ^ q.z) * 1597334673u) / 4294967295.0;
}
float noise(vec3 p) {
    vec3 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), f.x), mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), f.x), mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}

const float BOTTOM = 1700, TOP = 3000;     // metres

// Heaped clouds: flat below, billowing above.
float cloud(vec3 p, int octaves) {
    float up = (p.y - BOTTOM) / (TOP - BOTTOM);
    if (up < 0 || up > 1) return 0;
    vec3 q = p / 1500;
    float needed = mix(0.72, 0.34, scene.clouds) + up * 0.20, total = 1 - exp2(-octaves), sum = 0, size = 0.5;
    for (int i = 0; i < octaves; i++) {
        sum += noise(q) * size;
        // `size` is also all that the octaves still to come can add: clear sky is known after one or two
        if (sum + size <= needed * total) return 0;
        size *= 0.5;
        q = q * 2.13 + 17.3;
    }
    float shape = sum / total - needed;
    return clamp(shape * 7, 0, 1) * smoothstep(0, 0.10, up);
}

// Marches through the layer. Returns light, and in w how much of the sky behind still shows.
vec4 clouds(vec3 dir) {
    float climb = max(dir.y, 0.02);
    float start = (BOTTOM - scene.camera.y) / climb, end = (TOP - scene.camera.y) / climb;
    const int STEPS = 64;
    float len = min(end - start, 9000) / STEPS;
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float behind = 1, facing = dot(dir, scene.to_sun.xyz);
    float phase = 0.55 + 0.5 * pow(max(facing, 0), 4) + 1.5 * pow(max(facing, 0), 40);    // bright rims towards the sun
    vec3 light = vec3(0);
    for (int i = 0; i < STEPS && behind > 0.02; i++) {
        vec3 p = scene.camera.xyz + dir * (start + (i + jitter) * len);
        float density = cloud(p, 6);
        if (density <= 0) continue;
        float deep = 0;                    // cloud between here and the sun
        for (int k = 1; k <= 4; k++) deep += cloud(p + scene.to_sun.xyz * k * k * 28.0, 4) * (2 * k - 1) * 28.0;
        float direct = max(exp(-deep * 0.018), 0.35 * exp(-deep * 0.004));      // the second term: light that bounced around
        vec3 here = scene.sun_color.rgb * direct * phase * 0.42 + mix(scene.sky_horizon.rgb, scene.sky_zenith.rgb, 0.35) * mix(0.45, 0.85, (p.y - BOTTOM) / (TOP - BOTTOM));
        float kept = exp(-density * len * 0.012);
        light += behind * (1 - kept) * here;
        behind *= kept;
    }
    return vec4(light, behind);
}

void main() {
    vec3 dir = normalize(ray);
    float sun = smoothstep(0.9994, 0.9998, dot(dir, scene.to_sun.xyz));
    vec3 color = sky(dir) + sun * scene.sun_color.rgb * 5;
    if (scene.clouds > 0 && dir.y > 0.01 && scene.camera.y < BOTTOM) {
        vec4 c = clouds(dir);
        color = mix(color, color * c.w + c.rgb, smoothstep(0.01, 0.09, dir.y));
    }
    out_color = vec4(keep_light(add_fog(color, dir, 60000)), 1);
}
