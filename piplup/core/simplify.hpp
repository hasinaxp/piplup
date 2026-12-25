// piplup - makes a piece of a mesh with fewer triangles that looks the same from far enough away. No public API.
//
// Edge collapse: a point is moved onto a neighbour, which removes the triangles between the two. The cheapest collapse
// goes first, and its cost is in metres: how far the surface, its shading or its texture moves. Points only ever move
// onto existing vertices, so normals, uvs and bones stay right, and all levels of detail share one vertex buffer.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_SIMPLIFY_IMPL)
#define PIP_SIMPLIFY_IMPL

// The weighted sum of squared distances to a set of planes, as a function of the point (Garland and Heckbert).
struct pip__quadric {
    double xx, xy, xz, yy, yz, zz, x, y, z, c, weight;

    void add_plane(vec3 n, vec3 on, double w) {
        double d = -((double)n.x * on.x + (double)n.y * on.y + (double)n.z * on.z);
        xx += w * n.x * n.x; xy += w * n.x * n.y; xz += w * n.x * n.z; yy += w * n.y * n.y; yz += w * n.y * n.z; zz += w * n.z * n.z;
        x += w * n.x * d; y += w * n.y * d; z += w * n.z * d; c += w * d * d; weight += w;
    }
    void add(const pip__quadric& q) {
        xx += q.xx; xy += q.xy; xz += q.xz; yy += q.yy; yz += q.yz; zz += q.zz; x += q.x; y += q.y; z += q.z; c += q.c; weight += q.weight;
    }
    double at(vec3 p) const {
        return p.x * (xx * p.x + 2 * (xy * p.y + xz * p.z + x)) + p.y * (yy * p.y + 2 * (yz * p.z + y)) + p.z * (zz * p.z + 2 * z) + c;
    }
};

// Several vertices can sit at one place, with different normals or uvs. Together they are one point, and move together.
struct pip__simplifier {
    const pip_vertex* vertices;
    std::vector<uint32_t>& corners;             // three vertices per triangle
    const std::vector<uint32_t>& point_of;      // for every vertex of the mesh
    std::vector<uint32_t> points;               // the ones in use, sorted; what follows is by position in this list
    std::vector<uint32_t> corner_points;        // like `corners`
    std::vector<bool> alive;                    // triangles
    struct point { vec3 at; bool locked, border; pip__quadric planes; std::vector<uint32_t> triangles; };
    std::vector<point> all;

    struct collapse { float cost; uint32_t from, to; bool operator<(const collapse& other) const { return cost > other.cost; } };   // cheapest on top
    std::vector<collapse> queue;
    std::vector<std::pair<uint32_t, uint32_t>> moves;       // vertices of `from`, and which of `to` each becomes
    std::vector<uint32_t> marks;                // by point: the last `mark` it was given
    uint32_t mark = 0;
    // A blade of grass is thin, but a meadow that loses a thousand of them goes bald. So the area that disappears at
    // open edges adds up, and counts as one hole of that size.
    float hole = 0, total_hole = 0;             // square metres: by the last cost(), and by all that was done

    static vec3 cross_of(vec3 a, vec3 b, vec3 c) { return v3cross(v3sub(b, a), v3sub(c, a)); }
    int corner(uint32_t t, uint32_t p) const { for (int k = 0; k < 3; k++) if (corner_points[t * 3 + k] == p) return k; return -1; }
    int shared(uint32_t p, uint32_t q) const { int n = 0; for (uint32_t t : all[p].triangles) n += alive[t] && corner(t, q) >= 0; return n; }

    // Calls visit(q) once for each point that shares a triangle with p.
    template <typename F> void each_neighbour(uint32_t p, F&& visit) {
        uint32_t seen = ++mark;
        for (uint32_t t : all[p].triangles)
            if (alive[t]) for (int k = 0; k < 3; k++) {
                uint32_t q = corner_points[t * 3 + k];
                if (q != p && marks[q] != seen) { marks[q] = seen; visit(q); }
            }
    }

    void start(const std::vector<bool>& locked) {
        for (uint32_t v : corners) points.push_back(point_of[v]);
        std::sort(points.begin(), points.end());
        points.erase(std::unique(points.begin(), points.end()), points.end());
        all.resize(points.size());
        marks.resize(points.size());
        for (point& p : all) p.triangles.reserve(8);        // most have six
        for (uint32_t v : corners) {
            uint32_t p = (uint32_t)(std::lower_bound(points.begin(), points.end(), point_of[v]) - points.begin());
            corner_points.push_back(p);
            all[p].at = vertices[v].position;
            all[p].locked = locked[point_of[v]];
        }
        alive.resize(corners.size() / 3);
        for (uint32_t t = 0; t < alive.size(); t++) {
            const uint32_t* p = &corner_points[t * 3];
            alive[t] = p[0] != p[1] && p[1] != p[2] && p[2] != p[0];
            if (alive[t]) for (int k = 0; k < 3; k++) all[p[k]].triangles.push_back(t);
        }
        for (uint32_t t = 0; t < alive.size(); t++) {
            if (!alive[t]) continue;
            const uint32_t* p = &corner_points[t * 3];
            vec3 n = cross_of(all[p[0]].at, all[p[1]].at, all[p[2]].at);
            float area = v3len(n);
            n = v3norm(n);
            for (int k = 0; k < 3; k++) if (area > 0) all[p[k]].planes.add_plane(n, all[p[k]].at, area);
            for (int k = 0; k < 3; k++) {       // an open edge is held in place by a wall standing on it
                uint32_t a = p[k], b = p[(k + 1) % 3];
                if (shared(a, b) != 1) continue;
                all[a].border = all[b].border = true;
                vec3 along = v3sub(all[b].at, all[a].at), wall = v3norm(v3cross(along, n));
                for (uint32_t q : { a, b }) all[q].planes.add_plane(wall, all[q].at, v3dot(along, along));
            }
        }
    }

    // What it costs to move `from` onto `to`, or below 0 if that must not be. Fills `moves`.
    float cost(uint32_t from, uint32_t to) {
        const point &a = all[from], &b = all[to];
        moves.clear();
        hole = 0;
        if (a.locked) return -1;
        int between = 0;
        for (uint32_t t : a.triangles) {
            if (!alive[t]) continue;
            uint32_t v = corners[t * 3 + corner(t, from)];
            int other = corner(t, to);
            auto known = std::find_if(moves.begin(), moves.end(), [&](auto& m) { return m.first == v; });
            if (known == moves.end()) known = moves.insert(moves.end(), { v, UINT32_MAX });
            if (other < 0) continue;
            between++;
            uint32_t becomes = corners[t * 3 + other];
            if (known->second != UINT32_MAX && known->second != becomes) return -1;     // the texture is cut along this edge
            known->second = becomes;
        }
        if (!between || (a.border && between != 1)) return -1;      // an open edge only gets shorter along itself
        // Another neighbour in common than across the triangles between them: the surface would be pinched together.
        int common = 0;
        each_neighbour(from, [](uint32_t) {});
        uint32_t near_from = mark++;
        for (uint32_t t : b.triangles)
            if (alive[t]) for (int k = 0; k < 3; k++) {
                uint32_t q = corner_points[t * 3 + k];
                if (q != to && marks[q] == near_from) { common++; marks[q] = mark; }       // counted once
            }
        if (common != between) return -1;

        float length = v3len(v3sub(b.at, a.at));
        for (auto& [v, becomes] : moves) {      // a vertex with no triangle on this edge becomes the most similar one
            if (becomes != UINT32_MAX) continue;
            float best = 1e30f;
            for (uint32_t t : b.triangles) {
                if (!alive[t]) continue;
                uint32_t w = corners[t * 3 + corner(t, to)];
                float du = vertices[w].uv.x - vertices[v].uv.x, dv = vertices[w].uv.y - vertices[v].uv.y;
                float differs = 1 - v3dot(vertices[w].normal, vertices[v].normal) + du * du + dv * dv;
                if (differs < best) { best = differs; becomes = w; }
            }
        }

        // Where the point was, the new surface has some normal and uv: how far are they off?
        float off = 0;
        for (auto& [v, becomes] : moves) {
            float inside = -1e30f, normal_off = 0, uv_off = 0;
            for (uint32_t t : a.triangles) {
                if (!alive[t] || corner(t, to) >= 0) continue;
                int k = corner(t, from);
                if (corners[t * 3 + k] != v) continue;
                uint32_t v1 = corners[t * 3 + (k + 1) % 3], v2 = corners[t * 3 + (k + 2) % 3];
                vec3 p1 = all[corner_points[t * 3 + (k + 1) % 3]].at, p2 = all[corner_points[t * 3 + (k + 2) % 3]].at;
                vec3 before = cross_of(a.at, p1, p2), after = cross_of(b.at, p1, p2);
                float size = v3dot(after, after);
                if (v3dot(before, after) <= 0.2f * v3len(before) * v3len(after) && v3dot(before, before) > 0) return -1;     // folds over
                if (size <= 0) continue;
                float w1 = v3dot(cross_of(a.at, p2, b.at), after) / size, w2 = v3dot(cross_of(a.at, b.at, p1), after) / size, w0 = 1 - w1 - w2;
                float least = fminf(w0, fminf(w1, w2));
                if (least <= inside) continue;
                inside = least;
                w0 = fmaxf(w0, 0); w1 = fmaxf(w1, 0); w2 = fmaxf(w2, 0);
                float sum = w0 + w1 + w2;
                const pip_vertex &x = vertices[becomes], &y = vertices[v1], &z = vertices[v2], &old = vertices[v];
                vec3 n = v3norm(v3add(v3scale(x.normal, w0), v3add(v3scale(y.normal, w1), v3scale(z.normal, w2))));
                normal_off = v3len(v3sub(n, old.normal));
                float du = (x.uv.x * w0 + y.uv.x * w1 + z.uv.x * w2) / sum - old.uv.x, dv = (x.uv.y * w0 + y.uv.y * w1 + z.uv.y * w2) / sum - old.uv.y;
                float edge = hypotf(x.uv.x - old.uv.x, x.uv.y - old.uv.y);
                uv_off = edge > 0 ? fminf(hypotf(du, dv) / edge, 1) : 0;
            }
            // Both in metres: a tilt matters over the length it covers, a texture slides by a share of that length.
            off = fmaxf(off, fmaxf(normal_off * 0.25f, uv_off) * length);
        }
        if (a.border) {
            float before = 0, after = 0;
            for (uint32_t t : a.triangles) {
                if (!alive[t]) continue;
                int k = corner(t, from);
                vec3 p1 = all[corner_points[t * 3 + (k + 1) % 3]].at, p2 = all[corner_points[t * 3 + (k + 2) % 3]].at;
                before += v3len(cross_of(a.at, p1, p2)) / 2;
                after += v3len(cross_of(b.at, p1, p2)) / 2;
            }
            hole = fabsf(before - after);
        }
        pip__quadric planes = a.planes;
        planes.add(b.planes);
        double moved = planes.weight > 0 ? fmax(planes.at(b.at), 0) / planes.weight : 0;
        return sqrtf((float)moved + off * off + hole);
    }

    void push(uint32_t from, uint32_t to) {
        float c = cost(from, to);
        if (c < 0) return;
        queue.push_back({ c, from, to });
        std::push_heap(queue.begin(), queue.end());
    }

    void apply(uint32_t from, uint32_t to) {    // right after cost(), which leaves `moves`
        for (uint32_t t : all[from].triangles) {
            if (!alive[t]) continue;
            if (corner(t, to) >= 0) { alive[t] = false; continue; }
            int k = corner(t, from);
            for (auto& [v, becomes] : moves) if (corners[t * 3 + k] == v) { corners[t * 3 + k] = becomes; break; }
            corner_points[t * 3 + k] = to;
            all[to].triangles.push_back(t);
        }
        all[to].planes.add(all[from].planes);
        all[from].triangles.clear();
        std::erase_if(all[to].triangles, [&](uint32_t t) { return !alive[t]; });
    }

    float run(size_t target, float limit) {
        size_t left = std::count(alive.begin(), alive.end(), true);
        std::vector<uint32_t> around;
        for (uint32_t p = 0; p < all.size(); p++) {
            if (all[p].locked) continue;
            around.clear();
            each_neighbour(p, [&](uint32_t q) { around.push_back(q); });
            for (uint32_t q : around) push(p, q);
        }
        float worst = 0;
        while (left > target && !queue.empty()) {
            std::pop_heap(queue.begin(), queue.end());
            collapse next = queue.back();
            queue.pop_back();
            float now = cost(next.from, next.to);       // things around it may have changed since
            if (now < 0) continue;
            if (now > next.cost * 1.001f + 1e-12f) { queue.push_back({ now, next.from, next.to }); std::push_heap(queue.begin(), queue.end()); continue; }
            if (now > limit || total_hole + hole > limit * limit) break;
            total_hole += hole;
            left -= shared(next.from, next.to);
            apply(next.from, next.to);
            worst = fmaxf(worst, fmaxf(now, sqrtf(total_hole)));
            around.clear();
            each_neighbour(next.to, [&](uint32_t q) { around.push_back(q); });
            for (uint32_t q : around) { push(next.to, q); push(q, next.to); }
        }
        size_t kept = 0;
        for (size_t t = 0; t < alive.size(); t++)
            if (alive[t]) { for (int k = 0; k < 3; k++) corners[kept * 3 + k] = corners[t * 3 + k]; kept++; }
        corners.resize(kept * 3);
        return worst;
    }
};

// Numbers the places where vertices are: those at the same place get the same number.
static std::vector<uint32_t> pip__find_points(const pip_vertex* vertices, uint32_t count) {
    std::vector<uint32_t> order(count), point_of(count);
    for (uint32_t i = 0; i < count; i++) order[i] = i;
    auto less = [&](uint32_t i, uint32_t j) {
        vec3 a = vertices[i].position, b = vertices[j].position;
        return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
    };
    std::sort(order.begin(), order.end(), less);
    uint32_t number = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (i && less(order[i - 1], order[i])) number++;
        point_of[order[i]] = number;
    }
    return point_of;
}

// Brings `triangles` down to about `target`, or as far as it goes while staying within `limit` metres. Points in `locked` stay where they are.
// Returns how far off the result is, in metres.
static float pip__simplify(const pip_vertex* vertices, const std::vector<uint32_t>& point_of, const std::vector<bool>& locked, std::vector<uint32_t>& triangles, size_t target, float limit) {
    pip__simplifier s{ .vertices = vertices, .corners = triangles, .point_of = point_of };
    s.start(locked);
    return s.run(target, limit);
}

#endif // PIP_SIMPLIFY_IMPL
