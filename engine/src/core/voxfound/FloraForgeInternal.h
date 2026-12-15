#pragma once
// Shared primitives of the flora generator (FloraForge = the phase-1a port, FloraModel = the phase-1b age-aware
// model): the RNG, the forge's envelope sampler, and the canvas rasterizers (tools/forge_core.py's capsule / sphere).
// Internal to engine/src/core/voxfound.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "core/voxfound/FloraForge.h"

namespace Phyxel::Core::VoxFound::ForgeDetail {

constexpr double kPi = 3.14159265358979323846;

/// SplitMix64 seeded by FNV-1a of a string key (or a 64-bit seed).
struct Rng {
    uint64_t s;
    explicit Rng(const std::string& key) {
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : key) { h ^= c; h *= 1099511628211ull; }
        s = h;
    }
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double random() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }
    double uniform(double a, double b) { return a + (b - a) * random(); }
    int randint(int a, int b) { return a + int(next() % uint64_t(b - a + 1)); }
};

inline glm::dvec3 norm3(glm::dvec3 v) {
    double m = glm::length(v);
    if (m == 0.0) m = 1.0;
    return v / m;
}

/// One point of tree_forge._envelope_points for the given shape, or false when the sample is rejected.
/// (u, w in [-1, 1], ev in [0, 1] are the three draws the Python makes per try.)
inline bool envelopeSample(const std::string& shape, glm::dvec3 c, double rr, double hh, double u, double w, double ev,
                           glm::dvec3& out) {
    const double px = u * rr, pz = w * rr;
    const double rad = rr != 0.0 ? std::hypot(px, pz) / rr : 0.0;
    double py;
    if (shape == "cone") {
        if (rad > 1.0 - ev) return false;
        py = c.y - hh + ev * 2 * hh;
    } else if (shape == "column") {
        if (rad > 1.0) return false;
        py = c.y - hh + ev * 2 * hh;
    } else if (shape == "sphere") {
        py = c.y - hh + ev * 2 * hh;
        const double d = (px / rr) * (px / rr) + ((py - c.y) / hh) * ((py - c.y) / hh) + (pz / rr) * (pz / rr);
        if (d > 1.0) return false;
    } else if (shape == "umbrella") {
        if (rad > 1.0) return false;
        py = c.y + hh * (0.35 + 0.65 * ev) * (1.0 - 0.3 * rad * rad);
    } else if (shape == "weeping") {
        if (ev < 0.3) {
            if (rad > 1.0) return false;
            py = c.y + (ev / 0.3) * hh;
        } else {
            if (!(0.55 <= rad && rad <= 1.05)) return false;
            const double t = (ev - 0.3) / 0.7;
            py = (c.y + hh) - t * (c.y + hh - 2.0);
        }
    } else {  // dome
        py = c.y - hh * 0.4 + ev * hh * 1.4;
        const double d = (px / rr) * (px / rr) + ((py - c.y) / hh) * ((py - c.y) / hh) + (pz / rr) * (pz / rr);
        if (d > 1.0) return false;
    }
    out = {c.x + px, py, c.z + pz};
    return true;
}

/// The vertical extent [bottom, top] of the forge envelope shape (for stretching it between a crown base and a top).
inline void envelopeExtent(const std::string& shape, glm::dvec3 c, double hh, double& bottom, double& top) {
    if (shape == "dome") { bottom = c.y - hh * 0.4; top = c.y + hh; }
    else if (shape == "umbrella") { bottom = c.y + hh * 0.35 * 0.7; top = c.y + hh; }
    else if (shape == "weeping") { bottom = 2.0; top = c.y + hh; }
    else { bottom = c.y - hh; top = c.y + hh; }
}

struct Canvas {
    glm::ivec3 lo{0}, dim{0};
    std::vector<uint8_t> m;
    void init(glm::ivec3 lo_, glm::ivec3 hiIncl) {
        lo = lo_;
        dim = hiIncl - lo_ + 1;
        m.assign(size_t(dim.x) * size_t(dim.y) * size_t(dim.z), 0);
    }
    bool in(int x, int y, int z) const {
        return x >= lo.x && y >= lo.y && z >= lo.z && x < lo.x + dim.x && y < lo.y + dim.y && z < lo.z + dim.z;
    }
    size_t li(int x, int y, int z) const {
        return size_t(z - lo.z) + size_t(dim.z) * (size_t(y - lo.y) + size_t(dim.y) * size_t(x - lo.x));
    }
    uint8_t& at(int x, int y, int z) { return m[li(x, y, z)]; }
    void set(int x, int y, int z, uint8_t v, bool overwrite) {
        if (!in(x, y, z)) throw std::runtime_error("flora canvas bounds too small");
        uint8_t& c = at(x, y, z);
        if (overwrite || c == 0) c = v;
    }
};

/// forge_core.rasterize_capsule (cells): voxel centres within the lerped radius + 30 % of a half cell.
inline void capsule(Canvas& cv, glm::dvec3 a, glm::dvec3 b, double ra, double rb, int vs, uint8_t mat,
                    bool overwrite = true) {
    const glm::dvec3 ab = b - a;
    double abl2 = glm::dot(ab, ab);
    if (abl2 == 0.0) abl2 = 1.0;
    const double rmax = std::max(ra, rb) + vs;
    int lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
        lo[i] = int(std::floor((std::min(a[i], b[i]) - rmax) / vs)) * vs;
        hi[i] = int(std::ceil((std::max(a[i], b[i]) + rmax) / vs)) * vs;
    }
    const double half = vs * 0.5;
    for (int vx = lo[0]; vx <= hi[0]; vx += vs)
        for (int vy = lo[1]; vy <= hi[1]; vy += vs)
            for (int vz = lo[2]; vz <= hi[2]; vz += vs) {
                const double apx = vx + half - a.x, apy = vy + half - a.y, apz = vz + half - a.z;
                double tt = (apx * ab.x + apy * ab.y + apz * ab.z) / abl2;
                tt = tt < 0 ? 0.0 : (tt > 1 ? 1.0 : tt);
                const double dx = apx - ab.x * tt, dy = apy - ab.y * tt, dz = apz - ab.z * tt;
                const double r = ra + (rb - ra) * tt;
                if (dx * dx + dy * dy + dz * dz <= (r + half * 0.3) * (r + half * 0.3))
                    for (int ix = 0; ix < vs; ++ix)
                        for (int iy = 0; iy < vs; ++iy)
                            for (int iz = 0; iz < vs; ++iz) cv.set(vx + ix, vy + iy, vz + iz, mat, overwrite);
            }
}

/// forge_core.rasterize_sphere (cells) on the vs grid.
inline void sphere(Canvas& cv, glm::dvec3 c, double r, int vs, uint8_t mat, bool overwrite) {
    const double half = vs * 0.5;
    const double r2 = (r + half) * (r + half);
    int lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
        lo[i] = int(std::floor((c[i] - r - vs) / vs)) * vs;
        hi[i] = int(std::ceil((c[i] + r + vs) / vs)) * vs;
    }
    for (int vx = lo[0]; vx <= hi[0]; vx += vs) {
        const double ddx = vx + half - c.x;
        for (int vy = lo[1]; vy <= hi[1]; vy += vs) {
            const double ddy = vy + half - c.y;
            for (int vz = lo[2]; vz <= hi[2]; vz += vs) {
                const double ddz = vz + half - c.z;
                if (ddx * ddx + ddy * ddy + ddz * ddz <= r2)
                    for (int ix = 0; ix < vs; ++ix)
                        for (int iy = 0; iy < vs; ++iy)
                            for (int iz = 0; iz < vs; ++iz) cv.set(vx + ix, vy + iy, vz + iz, mat, overwrite);
            }
        }
    }
}

/// An axis-aligned ellipsoid (cells), for barrel cacti, pads, caps.
inline void ellipsoid(Canvas& cv, glm::dvec3 c, glm::dvec3 r, uint8_t mat, bool overwrite) {
    const glm::ivec3 lo(glm::floor(c - r - 1.0)), hi(glm::ceil(c + r + 1.0));
    for (int x = lo.x; x <= hi.x; ++x)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int z = lo.z; z <= hi.z; ++z) {
                const glm::dvec3 d = (glm::dvec3(x, y, z) + 0.5 - c) / glm::max(r, glm::dvec3(0.5));
                if (glm::dot(d, d) <= 1.0) cv.set(x, y, z, mat, overwrite);
            }
}

/// Ground clip (cells with y < 0 removed, optional), keep only cells 6-connected to the seed cells, crop.
/// Fast path for giants (tens of millions of canvas cells): row memsets, a flat-index BFS with the visited flag in bit 7
/// of the material byte (palettes stay below 128), no per-neighbour bounds checks (the outer shell is cleared first;
/// any cell found there is counted stranded), row copies for the crop.
inline ForgedPlant finishCanvas(Canvas& cv, std::vector<std::string> palette, const std::vector<glm::ivec3>& seeds,
                                bool clip, const std::vector<char>& woodByMaterial) {
    ForgedPlant out;
    out.palette = std::move(palette);
    const int DX = cv.dim.x, DY = cv.dim.y, DZ = cv.dim.z;
    if (DX < 3 || DY < 3 || DZ < 3) return out;
    const size_t sy = size_t(DZ), sx = size_t(DY) * size_t(DZ);
    uint8_t* m = cv.m.data();
    if (clip)
        for (int x = 0; x < DX; ++x)
            for (int y = 0; y < std::min(DY, 0 - cv.lo.y); ++y) std::fill_n(m + x * sx + y * sy, DZ, uint8_t(0));
    // outer shell -> stranded
    auto shell = [&](size_t i) {
        if (m[i]) { ++out.strandedRemoved; m[i] = 0; }
    };
    for (int x = 0; x < DX; ++x)
        for (int y = 0; y < DY; ++y) {
            const bool edgeXY = x == 0 || y == 0 || x == DX - 1 || y == DY - 1;
            if (edgeXY) for (int z = 0; z < DZ; ++z) shell(x * sx + y * sy + z);
            else { shell(x * sx + y * sy); shell(x * sx + y * sy + DZ - 1); }
        }
    std::vector<uint32_t> q;
    q.reserve(1 << 16);
    for (const auto& c : seeds) {
        if (!cv.in(c.x, c.y, c.z)) continue;
        const size_t i = cv.li(c.x, c.y, c.z);
        if (m[i] && !(m[i] & 0x80)) { m[i] |= 0x80; q.push_back(uint32_t(i)); }
    }
    const int64_t nb[6] = {1, -1, int64_t(sy), -int64_t(sy), int64_t(sx), -int64_t(sx)};
    for (size_t h = 0; h < q.size(); ++h) {
        const int64_t i = q[h];
        for (int k = 0; k < 6; ++k) {
            const int64_t j = i + nb[k];
            uint8_t& v = m[j];
            if (v && !(v & 0x80)) { v |= 0x80; q.push_back(uint32_t(j)); }
        }
    }
    // bounds of the kept cells + stranded count
    int x0 = INT32_MAX, y0 = INT32_MAX, z0 = INT32_MAX, x1 = -1, y1 = -1, z1 = -1;
    for (int x = 0; x < DX; ++x)
        for (int y = 0; y < DY; ++y) {
            const uint8_t* row = m + x * sx + y * sy;
            int zf = -1, zl = -1;
            for (int z = 0; z < DZ; ++z) {
                const uint8_t v = row[z];
                if (!v) continue;
                if (!(v & 0x80)) { ++out.strandedRemoved; continue; }
                if (zf < 0) zf = z;
                zl = z;
            }
            if (zf < 0) continue;
            x0 = std::min(x0, x); x1 = std::max(x1, x);
            y0 = std::min(y0, y); y1 = std::max(y1, y);
            z0 = std::min(z0, zf); z1 = std::max(z1, zl);
        }
    if (x1 < 0) return out;
    out.origin = cv.lo + glm::ivec3(x0, y0, z0);
    out.dim = glm::ivec3(x1 - x0 + 1, y1 - y0 + 1, z1 - z0 + 1);
    out.mat.assign(size_t(out.dim.x) * out.dim.y * out.dim.z, 0);
    std::vector<size_t> hist(256, 0);
    for (int x = x0; x <= x1; ++x)
        for (int y = y0; y <= y1; ++y) {
            const uint8_t* row = m + x * sx + y * sy + z0;
            uint8_t* dst = out.mat.data() + out.idx(glm::ivec3(x - x0, y - y0, 0));
            for (int z = 0; z < out.dim.z; ++z) {
                const uint8_t v = row[z];
                const uint8_t keep = (v & 0x80) ? uint8_t(v & 0x7F) : uint8_t(0);
                dst[z] = keep;
                ++hist[keep];
            }
        }
    for (size_t k = 1; k < 128; ++k) {
        if (!hist[k]) continue;
        out.cells += hist[k];
        if (k < woodByMaterial.size() && woodByMaterial[k]) out.woodCells += hist[k]; else out.leafCells += hist[k];
    }
    return out;
}

}  // namespace Phyxel::Core::VoxFound::ForgeDetail
