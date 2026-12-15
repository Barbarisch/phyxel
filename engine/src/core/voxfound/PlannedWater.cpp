// docs/TreeSystemPlan.md §3.9 / §3.11 (phase 2c) -- see PlannedWater.h.
#include "core/voxfound/PlannedWater.h"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

#include "core/WaterOccupancy.h"
#include "core/WorldGenerator.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

namespace Phyxel {

PlannedWaterBlock plannedWaterForBlock(WorldGenerator& gen, int minX, int minZ, int w, int d) {
    PlannedWaterBlock b;
    b.minX = minX; b.minZ = minZ; b.w = std::max(0, w); b.d = std::max(0, d);
    b.cols.assign(size_t(b.w) * size_t(b.d), PlannedWaterColumn{});
    if (b.w == 0 || b.d == 0) return b;
    // ONE block query over the request enlarged by the reach (the distance search); kWaterBlockMargin untouched
    constexpr int R = kFloraWaterReach;
    const int ex = minX - R, ez = minZ - R, ew = b.w + 2 * R, ed = b.d + 2 * R;
    std::vector<WaterSpan> spans(size_t(ew) * size_t(ed));
    std::vector<uint8_t> has(size_t(ew) * size_t(ed), 0), flowing(size_t(ew) * size_t(ed), 0);
    if (gen.floraWaterDirect()) {
        // the FAR tier's generator (FarTerrainMesher sets it on its private copy): direct waterSpansForBlock sub-blocks
        // of at most kFloraWaterSubBlockM -- a size threshold also caught chunk planning windows (~190 m with the flora
        // margin) and made them cold (2.7 s, audit-fix run) --
        // nothing else computes water out there, and a cold chunk tile pays the generator's whole water padding alone
        // (3.6 s for a 128 m far tile, measured: docs/TreeSystemPlan.md 2d.4). Each sub-block's padded area fits the
        // column cache. The answers equal the tiles' (FloraWater.LargeWindowsEqualTheTiledAnswer).
        constexpr int S = kFloraWaterSubBlockM;
        std::vector<WaterSpan> ss;
        std::vector<uint8_t> sh, sf;
        for (int bz = 0; bz < ed; bz += S)
            for (int bx = 0; bx < ew; bx += S) {
                const int w = std::min(S, ew - bx), d = std::min(S, ed - bz);
                gen.waterSpansForBlock(ex + bx, ez + bz, w, d, ss, sh, &sf);
                for (int z = 0; z < d; ++z)
                    for (int x = 0; x < w; ++x) {
                        const size_t s = size_t(z) * size_t(w) + size_t(x);
                        if (s >= sh.size() || !sh[s]) continue;
                        const size_t di = size_t(bz + z) * size_t(ew) + size_t(bx + x);
                        spans[di] = ss[s];
                        has[di] = 1;
                        flowing[di] = s < sf.size() ? sf[s] : 0;
                    }
            }
    } else {
    // composed from the generator's MEMOIZED chunk tiles (waterColumnSpans: the same 32x32 requests chunk generation
    // makes, the request size the column cache is sized for). One big waterSpansForBlock thrashed that cache: 2.5 s
    // per planning window, measured (docs/TreeSystemPlan.md Progress, 2c). Equal answers: the block is seam-free.
    auto fdiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    for (int cz = fdiv(ez, 32); cz <= fdiv(ez + ed - 1, 32); ++cz)
        for (int cx = fdiv(ex, 32); cx <= fdiv(ex + ew - 1, 32); ++cx) {
            const auto tile = gen.waterColumnSpans(glm::ivec2(cx, cz));
            if (!tile) continue;
            for (int lx = 0; lx < 32; ++lx)
                for (int lz = 0; lz < 32; ++lz) {
                    const int gx = cx * 32 + lx - ex, gz = cz * 32 + lz - ez;
                    if (gx < 0 || gz < 0 || gx >= ew || gz >= ed) continue;
                    const size_t s = size_t(lx) * 32 + size_t(lz), di = size_t(gz) * size_t(ew) + size_t(gx);
                    if (s < tile->has.size() && tile->has[s]) {
                        spans[di] = tile->spans[s];
                        has[di] = 1;
                        flowing[di] = s < tile->flowing.size() ? tile->flowing[s] : 0;
                    }
                }
        }
    }
    auto wetAt = [&](int x, int z) {   // enlarged-block coordinates
        const size_t i = size_t(z) * size_t(ew) + size_t(x);
        return has[i] && spans[i].valid();
    };
    // exact Euclidean distance to the nearest wet column, capped at the reach, by two passes: per row the nearest wet
    // column along x (|dx| <= R), then per column the minimum over |dz| <= R of sqrt(rowDx^2 + dz^2)
    constexpr int kNone = 1 << 20;
    std::vector<int> rowDx(size_t(ew) * size_t(ed), kNone);
    for (int z = 0; z < ed; ++z) {
        int last = -kNone;
        for (int x = 0; x < ew; ++x) {   // left to right
            if (wetAt(x, z)) last = x;
            if (x - last <= R) rowDx[size_t(z) * size_t(ew) + size_t(x)] = x - last;
        }
        last = kNone;
        for (int x = ew - 1; x >= 0; --x) {   // right to left
            if (wetAt(x, z)) last = x;
            int& v = rowDx[size_t(z) * size_t(ew) + size_t(x)];
            if (last - x <= R) v = std::min(v, last - x);
        }
    }
    for (int z = 0; z < b.d; ++z)
        for (int x = 0; x < b.w; ++x) {
            PlannedWaterColumn& c = b.cols[size_t(z) * size_t(b.w) + size_t(x)];
            const int gx = x + R, gz = z + R;
            const size_t i = size_t(gz) * size_t(ew) + size_t(gx);
            if (wetAt(gx, gz)) {
                c.hasWater = true;
                c.surfaceY = spans[i].topY;
                // the water over the ground the stem stands on: floraStemGroundVoxelY, the ONE function the stamp anchors
                // stems with (StorageLab) -- not the span's whole-metre bottom, nor bedHeight. Live Rig E: a 0.82 m span
                // over ground 4 cm below its top; audit 2c #1: a column-centre rule was a voxel off on slopes.
                c.depth = std::max(0.0f, spans[i].topY - float(Core::VoxFound::floraStemGroundVoxelY(gen, minX + x, minZ + z)) /
                                                             float(Core::VoxFound::kVoxelsPerM));
                c.flowing = flowing[i] != 0;
                c.distanceToWater = 0.0f;
                continue;
            }
            double best2 = double(R) * double(R);
            for (int dz = -R; dz <= R; ++dz) {
                const int dx = rowDx[size_t(gz + dz) * size_t(ew) + size_t(gx)];
                if (dx == kNone) continue;
                best2 = std::min(best2, double(dx) * dx + double(dz) * dz);
            }
            c.distanceToWater = float(std::min(double(R), std::sqrt(best2)));
        }
    return b;
}

bool floraWaterFits(const Core::VoxFound::FloraSpecies& s, const PlannedWaterColumn& w) {
    if (s.form == Core::VoxFound::GrowthForm::Aquatic) {
        if (!w.hasWater) return false;
        // decision (phase 2c): at least one voxel of water over the ground -- depth_min_m is null (UNGROUNDED) for
        // reed / cattail / pondweed, and a plant drawn in a water film has no water cell to stand in
        if (w.depth < kFloraMinWaterDepthM) return false;
        const double hi = s.depthMaxM > 0 ? s.depthMaxM : 1e9;
        if (w.depth < s.depthMinM || w.depth > hi) return false;
        if ((s.flow == "still" || s.flow == "still_or_slow") && w.flowing) return false;
        return true;
    }
    if (w.hasWater) return false;   // §3.11: no land plant on water (replaces the sea-level and baked-lake gates)
    if (s.maxDistanceToWaterM > 0 && w.distanceToWater > s.maxDistanceToWaterM) return false;   // riparian band
    return true;
}

}  // namespace Phyxel
