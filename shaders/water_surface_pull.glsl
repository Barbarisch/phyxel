// water_surface_pull.glsl — WaterCore 29 S1: the water's surface mesh made ON THE DEVICE from the volume's dense surface field.
// The rules of buildWaterSurfaceMeshRect (engine/src/core/water/WaterSurfaceMesh.cpp) exactly - a top quad per run with corner
// heights averaged over the neighbouring columns that hold an overlapping run (the 27.15 "other drawer" rule first), a side face
// where a run meets a neighbour with no overlapping run that is not solid up to its top. Shared by wc_surface_mesh.comp (the
// corners, the meta words, the extras list, the test's expansion) and water_surface_pull.vert (the draw), so the two cannot drift.
//
// The includer defines WSP_SET, WSP_B_SURF, WSP_B_CORNERS, WSP_B_META, WSP_SURF_QUAL and WSP_MESH_QUAL (readonly in a vertex shader).
//   surfD[c]              one SurfaceColumn per dense column c = x + nx z (16 floats, WaterSurfaceMesh.h)
//   meshCorners[16 c + 4 r + k]  run r's corner heights, k: 0 (-x,-z) 1 (+x,-z) 2 (+x,+z) 3 (-x,+z)
//   meshMeta[c]           bits 0-2 the run count drawn (0 for a dry or recorded column), bit 4 + 4 r + s: run r's side s
//                         (s: 0 -x, 1 +x, 2 -z, 3 +z) exists
#ifndef WATER_SURFACE_PULL_GLSL
#define WATER_SURFACE_PULL_GLSL

struct SurfCol { float top[4]; float bottom[4]; float solidTopY; float runs; float foam; float u; float w; float body; float pad1; float pad2; };
layout(std430, set = WSP_SET, binding = WSP_B_SURF) WSP_SURF_QUAL buffer WspSurf { SurfCol surfD[]; };
layout(std430, set = WSP_SET, binding = WSP_B_CORNERS) WSP_MESH_QUAL buffer WspCorners { float meshCorners[]; };
layout(std430, set = WSP_SET, binding = WSP_B_META) WSP_MESH_QUAL buffer WspMeta { uint meshMeta[]; };

struct WspGeo { int ox, oz, nx, nz; float h; };

uint wspIdx(WspGeo g, int x, int z) { return uint(x) + uint(g.nx) * uint(z); }
bool wspIn(WspGeo g, int x, int z) { return x >= 0 && z >= 0 && x < g.nx && z < g.nz; }
int wspRuns(uint c) { return int(surfD[c].runs + 0.5); }   // as static_cast<int>(runs + 0.5f): a recorded column (-1) is 0
// col(): inside the field and not another drawer's column (27.15: runs < 0 - a recorded tile, the record draws it)
bool wspCol(WspGeo g, int x, int z) { return wspIn(g, x, z) && surfD[wspIdx(g, x, z)].runs >= 0.0; }

float wspRestTop(uint c) {
#ifdef WSP_REST_TOP
    return WSP_REST_TOP(c);
#else
    return surfD[c].pad1;
#endif
}
// WaterSurfaceMesh.h visibleSurfaceFlow, line for line. The partial wake's dying solver flow is
// physical state but not a visible current; without this render dead band its brick footprint shifts
// the material's ripple phase and roughness into faint squares. Transport and coupling stay exact.
vec2 wspVisibleSurfaceFlow(vec2 flow) {
    const float quietMps = 0.02;
    const float fullMps = 0.08;
    const float speed = length(flow);
    if (speed <= quietMps) return vec2(0.0);
    if (speed >= fullMps) return flow;
    const float x = (speed - quietMps) / (fullMps - quietMps);
    const float w = x * x * (3.0 - 2.0 * x);
    return flow * w;
}
// WaterSurfaceMesh.h visibleSurfaceColumnFlow, line for line. A pressure projection can produce
// velocity at a rough bed step before that column's recorded free surface has moved. Keep that
// solver state physical, but do not render it as a detached material ripple. Direct contact and a
// coherently displaced column remain visible immediately.
vec2 wspVisibleSurfaceColumnFlow(uint c, int run) {
    const vec2 flow = wspVisibleSurfaceFlow(vec2(surfD[c].u, surfD[c].w));
    const int runs = wspRuns(c);
    if (run < 0 || run != runs - 1) return vec2(0.0);
    const float rest = wspRestTop(c);
    const bool hasRestTop = rest != 0.0 || floatBitsToUint(rest) == 0x80000000u;
    if (!hasRestTop || surfD[c].body > 0.0) return flow;
    const float departure = abs(surfD[c].top[run] - rest);
    if (departure <= 0.005) return vec2(0.0);
    if (departure >= 0.015) return flow;
    const float x = (departure - 0.005) / 0.010;
    const float w = x * x * (3.0 - 2.0 * x);
    return flow * w;
}
float wspVisibleTop(uint c, int run) {
    const int runs = wspRuns(c);
    const float top = surfD[c].top[run];
    const float rest = wspRestTop(c);
    const bool hasRestTop = rest != 0.0 || floatBitsToUint(rest) == 0x80000000u;
    if (run < 0 || run != runs - 1 || !hasRestTop) return top;
    if (dot(wspVisibleSurfaceColumnFlow(c, run), wspVisibleSurfaceColumnFlow(c, run)) > 0.0) return top;
    return abs(top - rest) < 0.01 ? rest : top;
}
vec3 wspVisibleSurfaceNormal(vec3 normal, float side, vec2 visibleFlow) {
    if (side != 0.0 || dot(visibleFlow, visibleFlow) > 0.0) return normal;
    const float quietSlope = 0.010;
    const float fullSlope = 0.020;
    const float slope = length(normal.xz);
    if (slope <= quietSlope) return vec3(0.0, 1.0, 0.0);
    if (slope >= fullSlope) return normal;
    const float x = (slope - quietSlope) / (fullSlope - quietSlope);
    const float w = x * x * (3.0 - 2.0 * x);
    return normalize(mix(vec3(0.0, 1.0, 0.0), normal, w));
}
int wspOverlap(uint c, float lo, float hi) {
    const int n = wspRuns(c);
    for (int r = 0; r < 4; ++r) if (r < n && surfD[c].top[r] > lo && surfD[c].bottom[r] < hi) return r;
    return -1;
}
// 58.11: WSP_OWN_TOP_AT_RECORD (the includer's; false by default) - with the edge blend the record is lifted to meet this surface, so a
// corner at a recorded neighbour keeps the field's own top (27.15's other-drawer level made a 1 cm facet the blend could not reach)
#ifndef WSP_OWN_TOP_AT_RECORD
#define WSP_OWN_TOP_AT_RECORD false
#endif
float wspCornerY(WspGeo g, int x, int z, int cx, int cz, float lo, float hi, float ownTop) {
    precise float gSum = 0.0; int gN = 0;
    if (!(WSP_OWN_TOP_AT_RECORD))
    for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
        const int gx = x + cx + dx, gz = z + cz + dz;
        if (!wspIn(g, gx, gz)) continue;
        const uint gi = wspIdx(g, gx, gz);
        const float t0 = surfD[gi].top[0], b0 = surfD[gi].bottom[0];
        precise float t0h = t0 + g.h;
        if (surfD[gi].runs < 0.0 && t0 > b0 && b0 < hi && t0h > lo) { gSum += t0; ++gN; }
    }
    if (gN > 0) return gSum / float(gN);
    float values[4];
    precise float sum = 0.0; int n = 0; bool quiet = true;
    for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
        const int nx_ = x + cx + dx, nz_ = z + cz + dz;
        if (!wspCol(g, nx_, nz_)) continue;
        const uint ni = wspIdx(g, nx_, nz_);
        quiet = quiet && surfD[ni].u * surfD[ni].u + surfD[ni].w * surfD[ni].w <= 0.0004;
        if (nx_ == x && nz_ == z) { values[n++] = ownTop; sum += ownTop; continue; }
        const int r = wspOverlap(ni, lo, hi);
        if (r >= 0) { const float y = wspVisibleTop(ni, r); values[n++] = y; sum += y; }
    }
    // §66 L10: a symmetric quiet-neighbourhood estimator for compact one- or
    // two-column millimetre-scale solver kinks. The immediate middle pair and
    // broad clamped box both preserve a plane; centimetre-scale splash geometry
    // keeps the immediate rule.
    if (n == 4) {
        float q;
        if (values[0] > values[1]) { q = values[0]; values[0] = values[1]; values[1] = q; }
        if (values[2] > values[3]) { q = values[2]; values[2] = values[3]; values[3] = q; }
        if (values[0] > values[2]) { q = values[0]; values[0] = values[2]; values[2] = q; }
        if (values[1] > values[3]) { q = values[1]; values[1] = values[3]; values[3] = q; }
        if (values[1] > values[2]) { q = values[1]; values[1] = values[2]; values[2] = q; }
        const float immediate = 0.5 * (values[1] + values[2]);
        if (quiet && values[3] - values[0] < 0.01) {
            float broad[16];
            int broadN = 0;
            for (int dz = -2; dz <= 1; ++dz) for (int dx = -2; dx <= 1; ++dx) {
                const int nx_ = x + cx + dx, nz_ = z + cz + dz;
                if (!wspCol(g, nx_, nz_)) continue;
                float y = ownTop;
                if (nx_ != x || nz_ != z) {
                    const uint ni = wspIdx(g, nx_, nz_);
                    const int r = wspOverlap(ni, lo, hi);
                    if (r < 0) continue;
                    y = wspVisibleTop(ni, r);
                }
                broad[broadN++] = clamp(y, values[0], values[3]);
            }
            if (broadN == 16) {
                precise float r0 = (broad[0] + broad[1]) + (broad[2] + broad[3]);
                precise float r1 = (broad[4] + broad[5]) + (broad[6] + broad[7]);
                precise float r2 = (broad[8] + broad[9]) + (broad[10] + broad[11]);
                precise float r3 = (broad[12] + broad[13]) + (broad[14] + broad[15]);
                precise float result = ((r0 + r1) + (r2 + r3)) * (1.0 / 16.0);
                return result;
            }
            return immediate;
        }
    }
    return n > 0 ? sum / float(n) : ownTop;
}

// G2/\u00a761: foam is a scalar field on the free surface, shared at a geometric corner just as the corner height is. This is the
// device twin of buildWaterSurfaceMeshRect's cornerFoam: only a column's highest overlapping run contributes foam, while every
// overlapping run still contributes to the average's denominator. Recorded columns belong to another drawer and do not enter it.
float wspCornerFoam(WspGeo g, int x, int z, int cx, int cz, float lo, float hi, bool ownTopRun) {
    precise float sum = 0.0; int count = 0;
    for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
        const int gx = x + cx + dx, gz = z + cz + dz;
        if (!wspCol(g, gx, gz)) continue;
        const uint gi = wspIdx(g, gx, gz);
        const int gr = wspOverlap(gi, lo, hi);
        if (gr < 0) continue;
        if (gx == x && gz == z) sum += ownTopRun ? surfD[gi].foam : 0.0;
        else if (gr == wspRuns(gi) - 1) sum += surfD[gi].foam;
        ++count;
    }
    return count > 0 ? sum / float(count) : 0.0;
}

float wspFoamAt(WspGeo g, uint c, int r, int face, int corner, float ownFoam) {
    if (face != 0) return ownFoam;
    const int n = int(meshMeta[c] & 7u);
    if (r != n - 1) return 0.0;
    const int x = int(c % uint(g.nx)), z = int(c / uint(g.nx));
    const float lo = surfD[c].bottom[r], hi = surfD[c].top[r] + g.h;
    const ivec2 d = corner == 0 ? ivec2(0, 0) : (corner == 1 ? ivec2(0, 1) : (corner == 2 ? ivec2(1, 1) : ivec2(1, 0)));
    return wspCornerFoam(g, x, z, d.x, d.y, lo, hi, true);
}
const ivec2 kWspSideDir[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));

// One quad of the mesh: column c, run r, face 0 = the top, 1-4 = the side faces -x +x -z +z. False = no such quad.
// p[0..3] wound as buildWaterSurfaceMeshRect's quad(a, b, c, d); indices 0 1 2 0 2 3.
bool wspQuad(WspGeo g, uint c, int r, int face, out vec3 p[4], out vec3 nrm, out float depth, out float side, out float foam, out vec2 flow) {
    p[0] = vec3(0.0); p[1] = vec3(0.0); p[2] = vec3(0.0); p[3] = vec3(0.0);
    nrm = vec3(0.0, 1.0, 0.0); depth = 0.0; side = 0.0; foam = 0.0; flow = vec2(0.0);
    const int n = int(meshMeta[c] & 7u);
    if (r >= n) return false;
    if (face > 0 && (meshMeta[c] & (1u << uint(4 + 4 * r + face - 1))) == 0u) return false;
    const int x = int(c % uint(g.nx)), z = int(c / uint(g.nx));
    const float h = g.h;
    precise float ox = float(g.ox) * h, oz = float(g.oz) * h;
    precise float x0 = ox + float(x) * h, z0 = oz + float(z) * h;
    precise float x1 = x0 + h, z1 = z0 + h;
    const float y00 = meshCorners[16u * c + 4u * uint(r) + 0u], y10 = meshCorners[16u * c + 4u * uint(r) + 1u];
    const float y11 = meshCorners[16u * c + 4u * uint(r) + 2u], y01 = meshCorners[16u * c + 4u * uint(r) + 3u];
    // Match buildWaterSurfaceMeshRect: a quiet activated column can draw at its
    // exact per-column rest top while its physical solver top finishes settling.
    // Depth is a rendered attribute too, so it must use that same visible top;
    // using the raw top made level geometry carry a drifting depth into shading.
    const float top = wspVisibleTop(c, r), bottom = surfD[c].bottom[r];
    precise float dep = top - bottom;
    depth = dep;
    if (r == n - 1) { foam = surfD[c].foam; flow = wspVisibleSurfaceColumnFlow(c, r); }   // G2: foam and visible flow belong to the top run
    vec3 outward;
    if (face == 0) {
        p[0] = vec3(x0, y00, z0); p[1] = vec3(x0, y01, z1); p[2] = vec3(x1, y11, z1); p[3] = vec3(x1, y10, z0);
        outward = vec3(0.0, 1.0, 0.0); side = 0.0;
    } else {
        const int s = face - 1;
        const ivec2 d = kWspSideDir[s];
        const uint nb = wspIdx(g, x + d.x, z + d.y);
        const float floorY = max(bottom, surfD[nb].solidTopY);
        vec2 a, b; float ya, yb;
        if (s == 0)      { a = vec2(x0, z0); b = vec2(x0, z1); ya = y00; yb = y01; }
        else if (s == 1) { a = vec2(x1, z1); b = vec2(x1, z0); ya = y11; yb = y10; }
        else if (s == 2) { a = vec2(x1, z0); b = vec2(x0, z0); ya = y10; yb = y00; }
        else             { a = vec2(x0, z1); b = vec2(x1, z1); ya = y01; yb = y11; }
        p[0] = vec3(a.x, ya, a.y); p[1] = vec3(b.x, yb, b.y); p[2] = vec3(b.x, floorY, b.y); p[3] = vec3(a.x, floorY, a.y);
        outward = vec3(float(d.x), 0.0, float(d.y)); side = 1.0;
    }
    vec3 nv = cross(p[2] - p[0], p[1] - p[3]);
    if (dot(nv, outward) < 0.0) nv = -nv;   // the geometric normal, oriented out of the water
    const float len = length(nv);
    nrm = len > 1e-12 ? nv / len : outward;
    nrm = wspVisibleSurfaceNormal(nrm, side, flow);
    return true;
}

#endif
