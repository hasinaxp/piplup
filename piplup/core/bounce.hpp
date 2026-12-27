// piplup - global illumination: light that bounces. No public API: pip_env().bounce_distance turns it on.
// How it works is in shaders/probes.glsl (reading) and shaders/bounce.comp (filling); this decides what rays can hit.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_BOUNCE_IMPL)
#define PIP_BOUNCE_IMPL

static void pip__free_probes(pip__probe_grid& grid) {
    for (auto* buffer : { &grid.state, &grid.rays, &grid.light_texels, &grid.distance_texels, &grid.scratch[0], &grid.scratch[1] }) pip__gpu_destroy_buffer(*buffer);
    for (auto& world : grid.worlds) if (world.handle) pip__gpu_free_ray_world(world);
    if (grid.light) pip__gpu_free_texture(grid.light);
    if (grid.distance) pip__gpu_free_texture(grid.distance);
    grid = {};
}

static bool pip__make_probes(pip__probe_grid& grid) {
    if (grid.light) return true;
    grid.light = pip__gpu_create_light_texture(PIP__PROBES_ACROSS * 8, PIP__PROBES_DOWN * 8, 4);
    grid.distance = pip__gpu_create_light_texture(PIP__PROBES_ACROSS * 16, PIP__PROBES_DOWN * 16, 2);
    if (!grid.light || !grid.distance) return false;
    grid.state = pip__gpu_create_buffer(PIP__PROBE_COUNT * 16, PIP__GPU_ONLY);
    grid.rays = pip__gpu_create_buffer(PIP__PROBE_COUNT / 4 * PIP__PROBE_RAYS * sizeof(vec4), PIP__GPU_ONLY);
    grid.light_texels = pip__gpu_create_buffer(PIP__PROBE_COUNT * 8 * 8 * 8, PIP__GPU_ONLY);
    grid.distance_texels = pip__gpu_create_buffer(PIP__PROBE_COUNT * 16 * 16 * 4, PIP__GPU_ONLY);
    return true;
}

// Everything solid that is near enough to matter. Skinned meshes are left out: their shape changes on the GPU only.
// shortcut: characters block and bounce no light; when that shows, skin them into a buffer and build their shapes each frame
static uint64_t pip__build_ray_world(pip__scene& queued, pip__probe_grid& grid, vec3 middle, float distance) {
    std::vector<vec4> balls = pip__find_balls(queued);
    std::vector<pip__ray_build> builds;
    std::vector<pip__ray_place> places;
    std::vector<uint32_t> numbers;
    uint64_t triangles = 0;
    const float reach = distance * 2, small = grid.spacing * 0.08f;        // rays go further than the grid; what is smaller, probes cannot make out
    for (uint32_t i = 0; i < balls.size(); i++) {
        const pip__gpu_instance& instance = queued.instances[i];
        const vec4& ball = balls[i];
        if (ball.w < small || instance.first_bone || (pip__geo.materials[instance.material].flags & 2)) continue;
        if (fabsf(ball.x - middle.x) - ball.w > reach || fabsf(ball.y - middle.y) - ball.w > reach || fabsf(ball.z - middle.z) - ball.w > reach) continue;
        uint32_t number = queued.shapes[i].mesh;
        pip__mesh_range& mesh = pip__geo.meshes[number];
        if (!mesh.ray_indices.bytes) continue;
        uint32_t count = (uint32_t)(mesh.ray_indices.bytes / 12);
        if (!mesh.rays.handle) {            // not built yet: do that, but not for a whole level at once
            if (triangles && triangles + count > 1000000) continue;
            triangles += count;
            mesh.rays.handle = 1;           // so it is built once; the backend puts the real one here
            builds.push_back({ .vertices = pip__geo.vertices.buffer.address, .indices = pip__geo.ray_indices.buffer.address + mesh.ray_indices.offset, .vertex_bytes = sizeof(pip_vertex),
                               .last_vertex = (uint32_t)((mesh.vertices.offset + mesh.vertices.bytes) / sizeof(pip_vertex)) - 1, .triangles = count, .result = &mesh.rays });
        }
        pip__ray_place place{ .instance = i, .mask = 0xFF, .first_triangle = (uint32_t)(mesh.ray_indices.offset / 12) };
        // 1: both faces count. 4 and 8: nothing, or everything, has holes to look for
        place.flags = 1 | (pip__geo.materials[instance.material].flags & PIP__CUTOUT ? 8 : 4);
        for (int row = 0; row < 3; row++) for (int c = 0; c < 4; c++) place.transform[row * 4 + c] = instance.transform.data[c * 4 + row];
        places.push_back(place);
        numbers.push_back(number);
    }
    pip__gpu_build_ray_shapes(builds, grid.scratch[pip__gpu_slot()]);
    for (size_t i = 0; i < places.size(); i++) places[i].shape = pip__geo.meshes[numbers[i]].rays.address;
    return pip__gpu_build_ray_world(grid.worlds[pip__gpu_slot()], places);
}

// Which cells the grid covers now, and which quarters of the probes to fill this frame. False: not possible here.
struct pip__bounce { bool on, fresh; uint32_t first_quarter, quarters; };
static pip__bounce pip__place_probes(pip__scene& queued, pip__gpu_scene& scene, vec3 eye, float distance) {
    if (distance <= 0 || scene.debug_view) return {};
    if (!pip__gpu_has_rays()) {
        static bool told;
        if (!told) pip_log("piplup: this GPU cannot trace rays, so pip_env().bounce_distance does nothing on it");
        told = true;
        return {};
    }
    pip__probe_grid& grid = queued.probes;
    if (!pip__make_probes(grid)) return {};
    pip__bounce bounce{ .on = true };
    float spacing = distance * 2 / (PIP__PROBES_X - 1);
    bounce.fresh = grid.spacing != spacing || !queued.probes_filled;
    grid.spacing = spacing;
    int start[3] = { (int)floorf(eye.x / spacing) - PIP__PROBES_X / 2 + 1, (int)floorf(eye.y / spacing) - PIP__PROBES_Y / 2 + 1, (int)floorf(eye.z / spacing) - PIP__PROBES_X / 2 + 1 };
    int moved = 0;
    for (int i = 0; i < 3; i++) { moved = std::max(moved, abs(start[i] - grid.start[i])); grid.start[i] = start[i]; }
    bool all = bounce.fresh || moved > 2;       // walking only changes the edge, which is faded out
    grid.frame++;
    bounce.first_quarter = all ? 0 : grid.frame % 4;
    bounce.quarters = all ? 4 : 1;

    scene.probe_start[0] = start[0]; scene.probe_start[1] = start[1]; scene.probe_start[2] = start[2];
    scene.probe_spacing = spacing;
    scene.probe_frame = grid.frame;
    scene.probes_are_new = bounce.fresh;
    scene.probe_light = grid.light;
    scene.probe_distance = grid.distance;
    scene.probes = grid.state.address;
    scene.probe_rays = grid.rays.address;
    scene.probe_light_texels = grid.light_texels.address;
    scene.probe_distance_texels = grid.distance_texels.address;
    scene.ray_indices = pip__geo.ray_indices.buffer.address;
    return bounce;
}

static void pip__fill_probes(const pip__probe_grid& grid, const pip__bounce& bounce, uint64_t scene) {
    const uint32_t a_quarter = PIP__PROBE_COUNT / 4, rows = PIP__PROBES_DOWN / 4;
    for (uint32_t q = bounce.first_quarter; q < bounce.first_quarter + bounce.quarters; q++) {
        auto step = [&](uint32_t which, uint32_t per_probe) { pip__gpu_dispatch(pip__r3d.bounce, scene, a_quarter * per_probe / 64, q * 4 + which); };
        pip__gpu_sync(PIP__USE_COMPUTE | PIP__USE_FRAGMENT | PIP__USE_COPY, PIP__USE_COMPUTE);
        step(0, PIP__PROBE_RAYS);
        pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COMPUTE);
        step(1, 8 * 8);
        step(2, 16 * 16);
        pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COMPUTE | PIP__USE_COPY);
        step(3, 1);
    }
    pip__gpu_sync(PIP__USE_COMPUTE, PIP__USE_COMPUTE | PIP__USE_COPY | PIP__USE_FRAGMENT);
    pip__gpu_copy_to_texture(grid.light_texels, grid.light, 8, bounce.first_quarter * rows * 8, bounce.quarters * rows * 8);
    pip__gpu_copy_to_texture(grid.distance_texels, grid.distance, 4, bounce.first_quarter * rows * 16, bounce.quarters * rows * 16);
}
#endif
