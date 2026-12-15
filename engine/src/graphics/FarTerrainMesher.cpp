#include "core/ContinuousGround.h"
#include "graphics/FarTerrainMesher.h"
#include <chrono>
#include "core/WorldForgePlan.h"
#include "graphics/TreeSpeciesTable.h"
#include "graphics/FarFloraBuckets.h"
#include "core/WorldGenerator.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/FloraRecords.h"

#include <algorithm>
#include <unordered_map>

namespace Phyxel {
namespace Graphics {

FarTerrainMesher::FarTerrainMesher(std::unique_ptr<WorldGenerator> generator,
                                   FarMaterialResolver resolver)
    : m_generator(std::move(generator)), m_resolveTex(std::move(resolver)) {
    if (m_generator) m_generator->setFloraWaterDirect(true);   // 2d.4: far tiles read water as direct sub-blocks
}

FarTerrainMesher::~FarTerrainMesher() = default;

int FarTerrainMesher::quantizeTop(int surfaceY, int step) {
    // Quantize the real surface plane (surfaceY + 1) DOWN to a multiple of step.
    const int plane = surfaceY + 1;
    const int d = (plane >= 0) ? (plane / step) : -((-plane + step - 1) / step);
    return d * step;
}

namespace {

// Emits quads into a FarTileMesh: 4 vertices + 6 indices each, CCW seen from the
// face normal side (matches the test contract: each index sextet references only
// its own quad's vertices).
struct QuadEmitter {
    FarTileMesh& mesh;
    bool any = false;

    explicit QuadEmitter(FarTileMesh& m) : mesh(m) {}

    void emit(const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2,
              const glm::vec3& v3, uint32_t faceID, uint16_t tex) {
        const uint32_t base = uint32_t(mesh.vertices.size());
        const uint32_t packed = packFarVertex(tex, faceID);
        for (const glm::vec3& p : {v0, v1, v2, v3}) {
            mesh.vertices.push_back({p, packed});
            if (!any) { mesh.minY = mesh.maxY = p.y; any = true; }
            else { mesh.minY = std::min(mesh.minY, p.y); mesh.maxY = std::max(mesh.maxY, p.y); }
        }
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    // Vertical wall on an X plane (constant x), spanning z0..z1 * yLo..yHi.
    // faceID 2 = +X normal, 3 = -X.
    void wallX(float x, float z0, float z1, float yLo, float yHi, uint32_t faceID, uint16_t tex) {
        if (faceID == 2)
            emit({x, yLo, z0}, {x, yHi, z0}, {x, yHi, z1}, {x, yLo, z1}, faceID, tex);
        else
            emit({x, yLo, z1}, {x, yHi, z1}, {x, yHi, z0}, {x, yLo, z0}, faceID, tex);
    }

    // Vertical wall on a Z plane (constant z), spanning x0..x1 * yLo..yHi.
    // faceID 0 = +Z normal, 1 = -Z.
    void wallZ(float z, float x0, float x1, float yLo, float yHi, uint32_t faceID, uint16_t tex) {
        if (faceID == 0)
            emit({x1, yLo, z}, {x1, yHi, z}, {x0, yHi, z}, {x0, yLo, z}, faceID, tex);
        else
            emit({x0, yLo, z}, {x0, yHi, z}, {x1, yHi, z}, {x1, yLo, z}, faceID, tex);
    }

    // Horizontal top face (+Y, faceID 4) covering x0..x1 * z0..z1 at height y.
    void top(float x0, float x1, float z0, float z1, float y, uint16_t tex) {
        emit({x0, y, z0}, {x0, y, z1}, {x1, y, z1}, {x1, y, z0}, 4u, tex);
    }
};

} // namespace

FarTileMesh FarTerrainMesher::buildTile(const FarTileKey& key, int step) {
    syncFloraState();   // phase 4: trees at the newest flora state
    const int N = kColumns;
    const int G = N + 2;  // sampled grid side: columns -1..N per axis

    const auto tBuild0 = std::chrono::steady_clock::now();   // M7-I5 (pm_chain717.txt): the tile's own build time, by phase
    const auto usSince = [](std::chrono::steady_clock::time_point t) {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t).count());
    };
    FarTileMesh mesh;
    mesh.ring = key.ring;
    mesh.step = step;
    mesh.tileSize = N * step;
    mesh.originXZ = glm::ivec2(key.x * mesh.tileSize, key.z * mesh.tileSize);

    // ---- Sample the column grid (min-corner world coordinate per column). ----
    std::vector<int> qGrid(size_t(G) * G);
    std::vector<int> biomeGrid(size_t(G) * G);
    std::vector<std::string> topMat(size_t(N) * N);
    auto q = [&](int i, int j) -> int& { return qGrid[size_t(i + 1) + size_t(j + 1) * G]; };
    auto biomeAt = [&](int i, int j) -> int& { return biomeGrid[size_t(i + 1) + size_t(j + 1) * G]; };

    // WorldForge far roads (docs/WorldForge.md): the min-corner point sample misses a
    // 5-6 u road in a coarse cell (step 8 rendered dashes, step 16 mostly lost it —
    // FarTerrainMesherTest.RoadsShowInFarTiles, red-first). Widen the acceptance to
    // halfWidth + step/2 at the CELL CENTRE: any cell the road passes through reads as
    // road, so the far ribbon stays continuous at every ring (a 1-cell-wide line is the
    // correct far-map thickness). Near columns are untouched — this is far-tile-only.
    const WorldForgePlan* roadPlan = m_generator->worldForge();
    // FOOTPRINT-MIN heights: a cell is `step` wide, but its height used to come from ONE
    // sample at its min-corner — a cell whose sample landed on the high side of an
    // intra-cell slope rendered its whole flat top up to `step` cubes ABOVE the true
    // terrain across the rest of its footprint. Wherever such a cell overlapped resident
    // chunks (streaming frontier, hide-check gaps) it poked THROUGH the real ground as
    // offset, unlit, non-raycastable geometry flickering with the camera (the
    // user-reported "false voxels"). Each cell now takes the MINIMUM surface over its 4
    // footprint corners + centre, then quantizes down — it can no longer stand above any
    // true surface point it covers (sub-sample dips excepted). Corner samples are shared
    // between neighbouring cells, and the same rule reproduces the adjacent tile's border
    // cells exactly, so tiles still seam.
    // WaterCore 65.4: the near rings (step <= 4) read every metre column under the tile several times (corners, the footprint
    // scan, the 1/8 m bound's grown footprint) - each ONE sampleSurface into a per-tile grid (its surfaceY and its 1/8 m ground),
    // so the 65.3 bound costs no more samples than the scan already took. Far rings sample as before (no grid).
    const bool nearRing = step <= 4;
    const int gx0 = mesh.originXZ.x - step - 1, gz0 = mesh.originXZ.y - step - 1;   // cells -1..N, footprints grown by 1 m
    const int gW = (N + 2) * step + 3;
    struct ColH { int surfaceY; float ground; };
    std::vector<ColH> colGrid;
    if (nearRing) {
        colGrid.resize(size_t(gW) * gW);
        for (int z = 0; z < gW; ++z)
            for (int x = 0; x < gW; ++x) {
                const auto c = m_generator->sampleSurface(gx0 + x, gz0 + z);
                colGrid[size_t(x) + size_t(z) * gW] = {c.surfaceY, c.graded ? c.gradedHeight : c.bedHeight};   // StorageLab groundOf (F7.20)
            }
    }
    auto colAt = [&](int wx, int wz) -> const ColH& { return colGrid[size_t(wx - gx0) + size_t(wz - gz0) * gW]; };
    auto surfAt = [&](int wx, int wz) -> int { return nearRing ? colAt(wx, wz).surfaceY : m_generator->sampleSurface(wx, wz).surfaceY; };
    const int C = N + 3;   // corner grid: i = -1 .. N+1
    std::vector<int> cornerY(size_t(C) * C);
    auto corner = [&](int i, int j) -> int& { return cornerY[size_t(i + 1) + size_t(j + 1) * C]; };
    for (int j = -1; j <= N + 1; ++j)
        for (int i = -1; i <= N + 1; ++i)
            corner(i, j) = surfAt(mesh.originXZ.x + i * step, mesh.originXZ.y + j * step);
    for (int j = -1; j <= N; ++j) {
        for (int i = -1; i <= N; ++i) {
            WorldGenerator::ColumnSample col = m_generator->sampleSurface(
                mesh.originXZ.x + i * step + step / 2, mesh.originXZ.y + j * step + step / 2);
            int minSurf =
                std::min({corner(i, j), corner(i + 1, j), corner(i, j + 1), corner(i + 1, j + 1),
                          col.surfaceY});
            // Near rings (steps 2/4) can overlap RESIDENT chunks, so their bound must be
            // EXACT: scan every column of the footprint (4/16 samples). Far rings keep
            // the 5-point approximation — they never reach residency, and their footprints
            // (64/256 columns) would make the exact scan the dominant tile-build cost.
            if (step <= 4) {
                for (int dz = 0; dz < step; ++dz)
                    for (int dx = 0; dx < step; ++dx)
                        minSurf = std::min(minSurf, colAt(mesh.originXZ.x + i * step + dx, mesh.originXZ.y + j * step + dz).surfaceY);
            }
            // WaterCore §65.3: the near rings also stay under the 1/8 m CONTINUOUS ground the near terrain is built from (ContinuousGround.h;
            // bilinear between metre centres, so it dips up to ~half a metre below a whole cube's top at a step - the far cell stood
            // above it there: the beige wedges at the Coast shore). The bilinear height anywhere in the footprint is >= the lowest metre-
            // centre ground of the footprint grown by one metre (a bilinear blend never undershoots its corners), and the solid top is
            // monotonic in it: a conservative bound from (step + 2)^2 grid reads. The plane (minSurf + 1) is floored to a whole metre.
            if (step <= 4 && !s_cubeBoundForTest) {
                float minH = 1e30f;
                for (int dz = -1; dz <= step; ++dz)
                    for (int dx = -1; dx <= step; ++dx)
                        minH = std::min(minH, colAt(mesh.originXZ.x + i * step + dx, mesh.originXZ.y + j * step + dz).ground);
                const int plane = static_cast<int>(std::floor(Phyxel::continuousSolidTop(minH)));
                minSurf = std::min(minSurf, plane - 1);
            }
            q(i, j) = quantizeTop(minSurf, step);
            biomeAt(i, j) = col.biomeIndex;
            if (i >= 0 && i < N && j >= 0 && j < N) {
                if (roadPlan && col.roadClass == 0 && col.riverOrder == 0 &&
                    col.bridgeDeckY == INT_MIN) {
                    const auto hit = roadPlan->roadAt(
                        mesh.originXZ.x + i * step + step * 0.5f,
                        mesh.originXZ.y + j * step + step * 0.5f);
                    if (hit.cls > 0 &&
                        hit.dist <= WorldForgePlan::roadHalfWidth(hit.cls) + step * 0.5f)
                        col.surfaceMat = WorldForgePlan::roadMaterial(hit.cls);
                }
                topMat[size_t(i) + size_t(j) * N] = std::move(col.surfaceMat);
            }
        }
    }

    mesh.sampleUs = usSince(tBuild0);
    const auto tMesh0 = std::chrono::steady_clock::now();

    // ---- Texture resolution (memoized; a tile touches only a few materials). ----
    std::unordered_map<std::string, uint16_t> texMemo[6];
    auto tex = [&](const std::string& mat, int faceID) -> uint16_t {
        auto& memo = texMemo[faceID];
        auto it = memo.find(mat);
        if (it != memo.end()) return it->second;
        const uint16_t t = m_resolveTex ? m_resolveTex(mat, faceID) : 0;
        memo.emplace(mat, t);
        return t;
    };

    const std::vector<WorldGenerator::Biome>& biomes = m_generator->getBiomes();
    static const std::string kFallbackMat = "Stone";
    // Walls read the biome's below-surface materials. The old rule mirrored
    // materialForColumn (< 4 → subsurface, else deep), but far-tile walls are
    // QUANTIZATION steps — at ring step 4/8 every rolling hillside produced ≥4-tall
    // walls, painting the whole far field with the grey deep material while the same
    // terrain up close reads as tan dirt (user-reported jarring color band at the
    // real-chunk boundary). Quantization steps of ordinary relief keep the
    // subsurface tone; only genuinely tall cliff faces (> 12) read as deep rock.
    auto wallMatFor = [&](int biomeIdx, int height) -> const std::string& {
        if (biomes.empty()) return kFallbackMat;
        const WorldGenerator::Biome& b =
            biomes[size_t(std::clamp(biomeIdx, 0, int(biomes.size()) - 1))];
        return (height <= 12) ? b.subsurfaceMaterial : b.deepMaterial;
    };

    QuadEmitter out(mesh);
    const float S = float(step);
    const float tileSizeF = float(mesh.tileSize);

    // ---- 1) Top faces: 2D greedy merge over (height, texture). ----
    {
        std::vector<uint16_t> topTex(size_t(N) * N);
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i)
                topTex[size_t(i) + size_t(j) * N] = tex(topMat[size_t(i) + size_t(j) * N], 4);

        std::vector<bool> used(size_t(N) * N, false);
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                if (used[size_t(i) + size_t(j) * N]) continue;
                const int h0 = q(i, j);
                const uint16_t t0 = topTex[size_t(i) + size_t(j) * N];
                // Grow width along +X.
                int w = 1;
                while (i + w < N && !used[size_t(i + w) + size_t(j) * N] &&
                       q(i + w, j) == h0 && topTex[size_t(i + w) + size_t(j) * N] == t0)
                    ++w;
                // Grow height along +Z while the whole row segment matches.
                int h = 1;
                for (; j + h < N; ++h) {
                    bool rowOK = true;
                    for (int k = 0; k < w; ++k) {
                        if (used[size_t(i + k) + size_t(j + h) * N] ||
                            q(i + k, j + h) != h0 ||
                            topTex[size_t(i + k) + size_t(j + h) * N] != t0) { rowOK = false; break; }
                    }
                    if (!rowOK) break;
                }
                for (int jj = 0; jj < h; ++jj)
                    for (int ii = 0; ii < w; ++ii)
                        used[size_t(i + ii) + size_t(j + jj) * N] = true;
                out.top(i * S, (i + w) * S, j * S, (j + h) * S, float(h0), t0);
            }
        }
    }

    // ---- 1b) Bridge decks (M7-I2, pm_chain712.txt; D95 proposed): a cell whose centre lies within a span's half
    // width + half a cell of its deck line gets ONE extra top quad at the deck's TRUE height (never floored to the
    // ring's step - a deck is a cube layer, cube-as-atomic) in the deck's material. The carved bed below stays as
    // sampled; no pier and no rail at this tier. A road without a bridge is untouched.
    if (m_bridgeDecks && roadPlan && !roadPlan->bridges().empty()) {
        const uint16_t deckTex = tex("Wood", 4);   // what generation places at the deck (WorldGenerator::generateChunk)
        for (const auto& b : roadPlan->bridges()) {
            const glm::vec2 ab = b.b - b.a;
            const float len2 = glm::dot(ab, ab);
            if (len2 <= 0.0f) continue;
            const float len = std::sqrt(len2);
            const glm::vec2 nrm(-ab.y / len, ab.x / len);
            const float reach = WorldForgePlan::roadHalfWidth(b.cls) + S * 0.5f;
            const float deckTop = std::round(b.deckY) + 1.0f;
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    const glm::vec2 c(float(mesh.originXZ.x) + (i + 0.5f) * S, float(mesh.originXZ.y) + (j + 0.5f) * S);
                    const float t = glm::dot(c - b.a, ab) / len2;
                    if (t < -0.5f * S / len || t > 1.0f + 0.5f * S / len) continue;   // half a cell past each end (the cell that holds the end)
                    if (std::abs(glm::dot(c - b.a, nrm)) > reach) continue;
                    out.top(i * S, (i + 1) * S, j * S, (j + 1) * S, deckTop, deckTex);
                }
        }
    }

    // ---- 2) Side walls between adjacent columns of differing quantized height. ----
    // A wall's normal points at the LOWER column; its material comes from the HIGHER
    // column's biome. Interior planes plus the +X/+Z tile borders (using the sampled
    // neighbor column); -X/-Z border walls are owned by the neighbor tile.
    struct WallRun {
        int yLo, yHi;
        uint32_t faceID;
        uint16_t tex;
        bool valid = false;
        bool matches(int lo, int hi, uint32_t f, uint16_t t) const {
            return valid && lo == yLo && hi == yHi && f == faceID && t == tex;
        }
    };

    // X planes: between columns (i,j) and (i+1,j), plane at x=(i+1)*step, run along j.
    for (int i = 0; i < N; ++i) {
        WallRun run{};
        int runStart = 0;
        auto flush = [&](int endJ) {
            if (run.valid)
                out.wallX((i + 1) * S, runStart * S, endJ * S,
                          float(run.yLo), float(run.yHi), run.faceID, run.tex);
            run.valid = false;
        };
        for (int j = 0; j < N; ++j) {
            const int qa = q(i, j), qb = q(i + 1, j);
            if (qa == qb) { flush(j); continue; }
            const int yLo = std::min(qa, qb), yHi = std::max(qa, qb);
            const uint32_t faceID = (qa > qb) ? 2u : 3u;  // lower side gets the normal
            const int hiBiome = (qa > qb) ? biomeAt(i, j) : biomeAt(i + 1, j);
            const uint16_t t = tex(wallMatFor(hiBiome, yHi - yLo), int(faceID));
            if (!run.matches(yLo, yHi, faceID, t)) {
                flush(j);
                run = {yLo, yHi, faceID, t, true};
                runStart = j;
            }
        }
        flush(N);
    }

    // Z planes: between columns (i,j) and (i,j+1), plane at z=(j+1)*step, run along i.
    for (int j = 0; j < N; ++j) {
        WallRun run{};
        int runStart = 0;
        auto flush = [&](int endI) {
            if (run.valid)
                out.wallZ((j + 1) * S, runStart * S, endI * S,
                          float(run.yLo), float(run.yHi), run.faceID, run.tex);
            run.valid = false;
        };
        for (int i = 0; i < N; ++i) {
            const int qa = q(i, j), qb = q(i, j + 1);
            if (qa == qb) { flush(i); continue; }
            const int yLo = std::min(qa, qb), yHi = std::max(qa, qb);
            const uint32_t faceID = (qa > qb) ? 0u : 1u;  // lower at greater Z => +Z normal
            const int hiBiome = (qa > qb) ? biomeAt(i, j) : biomeAt(i, j + 1);
            const uint16_t t = tex(wallMatFor(hiBiome, yHi - yLo), int(faceID));
            if (!run.matches(yLo, yHi, faceID, t)) {
                flush(i);
                run = {yLo, yHi, faceID, t, true};
                runStart = i;
            }
        }
        flush(N);
    }

    // ---- 3) Border skirts: outward-facing, kSkirtSteps*step tall, hanging from
    // min(qHere, qNeighbor) so they sit below any exact border wall (no coplanar
    // overlap) and cover cross-ring quantization cracks. ----
    const int skirtDepth = kSkirtSteps * step;
    struct SkirtRun {
        int top;
        uint16_t tex;
        bool valid = false;
    };
    // edge: 0=-X (x=0, faceID 3), 1=+X (x=tileSize, faceID 2),
    //       2=-Z (z=0, faceID 1), 3=+Z (z=tileSize, faceID 0)
    for (int edge = 0; edge < 4; ++edge) {
        SkirtRun run{};
        int runStart = 0;
        auto skirtAt = [&](int k, int& top, uint16_t& t) {
            int hereQ, nbrQ, hereBiome;
            switch (edge) {
                case 0:  hereQ = q(0, k);     nbrQ = q(-1, k);    hereBiome = biomeAt(0, k);     break;
                case 1:  hereQ = q(N - 1, k); nbrQ = q(N, k);     hereBiome = biomeAt(N - 1, k); break;
                case 2:  hereQ = q(k, 0);     nbrQ = q(k, -1);    hereBiome = biomeAt(k, 0);     break;
                default: hereQ = q(k, N - 1); nbrQ = q(k, N);     hereBiome = biomeAt(k, N - 1); break;
            }
            top = std::min(hereQ, nbrQ);
            const uint32_t faceID = (edge == 0) ? 3u : (edge == 1) ? 2u : (edge == 2) ? 1u : 0u;
            t = tex(wallMatFor(hereBiome, skirtDepth), int(faceID));
        };
        auto flush = [&](int endK) {
            if (!run.valid) return;
            const float a = runStart * S, b = endK * S;
            const float yHi = float(run.top), yLo = float(run.top - skirtDepth);
            switch (edge) {
                case 0:  out.wallX(0.0f,      a, b, yLo, yHi, 3u, run.tex); break;
                case 1:  out.wallX(tileSizeF, a, b, yLo, yHi, 2u, run.tex); break;
                case 2:  out.wallZ(0.0f,      a, b, yLo, yHi, 1u, run.tex); break;
                default: out.wallZ(tileSizeF, a, b, yLo, yHi, 0u, run.tex); break;
            }
            run.valid = false;
        };
        for (int k = 0; k < N; ++k) {
            int top;
            uint16_t t;
            skirtAt(k, top, t);
            if (!(run.valid && run.top == top && run.tex == t)) {
                flush(k);
                run = {top, t, true};
                runStart = k;
            }
        }
        flush(N);
    }

    // Far tiles sit strictly BELOW the real surface (docs/FarRepresentationProviders.md,
    // compositing layer). Two components:
    //  - kBaseBelowSurface: a geometric push-down applied to EVERY ring (including the
    //    finest, ring 1, which used to get zero). `quantizeTop` floors the real surface
    //    plane to a step multiple, so at step-aligned columns the tile is exactly
    //    COPLANAR with the real chunk surface. The pipeline depth bias alone only
    //    reliably resolves that tie at grazing angles (slope-scaled); on flat terrain
    //    viewed top-down the coplanar tiles bled up THROUGH the real grass as the
    //    depth precision dropped with distance (user-reported "seam lines"). A real
    //    ~0.5-voxel vertical gap makes real chunks win at ALL angles/distances within
    //    the overlap zone. Invisible on far terrain (already ±step-quantized).
    //  - the per-ring increment: cross-RING ordering, so where two rings quantize a
    //    column to the same plane the finer ring wins cleanly.
    const float yBias = -kBelowSurfaceBias - 0.01f * float(std::max(0, key.ring - 1));
    for (FarVertex& v : mesh.vertices) v.pos.y += yBias;
    mesh.minY += yBias;
    mesh.maxY += yBias;

    // ---- Building massing (M7-I4, pm_chain727.txt): the part of each handed box that lies inside this tile, in its
    // own section. Whole-cube planes at the box's true levels (cube-as-atomic: never the ring's step); a top, and a
    // wall on each side of the box that lies inside the tile - a side cut by the tile's edge gets none (the
    // neighbour tile draws the rest). The same below-surface bias as the terrain, so real geometry wins the depth.
    {
        std::vector<FarMassBox> boxes;
        {
            std::lock_guard<std::mutex> lock(m_exclusionMutex);
            boxes = m_massBoxes;
        }
        if (!boxes.empty()) {
            FarTileMesh mass;
            QuadEmitter mo(mass);
            const int tx0 = mesh.originXZ.x, tz0 = mesh.originXZ.y, tx1 = tx0 + mesh.tileSize, tz1 = tz0 + mesh.tileSize;
            for (const FarMassBox& b : boxes) {
                const int bx0 = b.min.x, bx1 = b.max.x + 1, bz0 = b.min.z, bz1 = b.max.z + 1;   // half-open in world cubes
                const int cx0 = std::max(bx0, tx0), cx1 = std::min(bx1, tx1), cz0 = std::max(bz0, tz0), cz1 = std::min(bz1, tz1);
                if (cx0 >= cx1 || cz0 >= cz1) continue;
                const float lx0 = float(cx0 - tx0), lx1 = float(cx1 - tx0), lz0 = float(cz0 - tz0), lz1 = float(cz1 - tz0);
                const float yLo = float(b.min.y), yHi = float(b.max.y + 1);
                mo.top(lx0, lx1, lz0, lz1, yHi, tex(b.material, 4));
                if (bx0 >= tx0 && bx0 < tx1) mo.wallX(lx0, lz0, lz1, yLo, yHi, 3u, tex(b.material, 3));   // the box's -X side
                if (bx1 > tx0 && bx1 <= tx1) mo.wallX(lx1, lz0, lz1, yLo, yHi, 2u, tex(b.material, 2));   // +X
                if (bz0 >= tz0 && bz0 < tz1) mo.wallZ(lz0, lx0, lx1, yLo, yHi, 1u, tex(b.material, 1));   // -Z
                if (bz1 > tz0 && bz1 <= tz1) mo.wallZ(lz1, lx0, lx1, yLo, yHi, 0u, tex(b.material, 0));   // +Z
            }
            if (!mass.vertices.empty()) {
                for (FarVertex& v : mass.vertices) v.pos.y += yBias;
                mesh.minY = std::min(mesh.minY, mass.minY + yBias);
                mesh.maxY = std::max(mesh.maxY, mass.maxY + yBias);
                mesh.massVertices = std::move(mass.vertices);
                mesh.massIndices = std::move(mass.indices);
            }
        }
    }

    // Far-tree impostors (world-look A1 rethink): ask the deterministic flora plan which
    // trees live on this tile. After the bias so anchors share the mesh's final surface.
    mesh.meshUs = usSince(tMesh0);
    const auto tFlora0 = std::chrono::steady_clock::now();
    planTrees(mesh, yBias);
    mesh.floraUs = usSince(tFlora0);
    mesh.buildUs = usSince(tBuild0);

    return mesh;
}

namespace {

/// Deterministic per-tree hash in [0,1). World-coordinate keyed, so subsampling and jitter
/// are identical no matter which tile/ring evaluates the tree.
float treeHash01(int wx, int wz, uint32_t salt) {
    uint64_t h = (uint64_t(uint32_t(wx)) << 32) ^ uint64_t(uint32_t(wz)) ^ (uint64_t(salt) << 13);
    h ^= h >> 33; h *= 0xff51afd7ed558ccdULL; h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ULL; h ^= h >> 33;
    return float(h & 0xFFFFFFu) / float(0x1000000u);
}

} // namespace

void FarTerrainMesher::setMassingBoxes(std::vector<FarMassBox> boxes) {
    std::lock_guard<std::mutex> lock(m_exclusionMutex);
    m_massBoxes = std::move(boxes);
}

bool farFloraSize(const Core::VoxFound::FloraSpeciesTable& table, bool regrowth, const WorldGenerator::FloraPlacement& p,
                  FarFloraSize& out, double gen_floraG, const WorldGenerator* gen) {
    using namespace Core::VoxFound;
    const FloraSpecies* sp = table.find(p.species);
    if (!sp) return false;
    if (sp->form != GrowthForm::Tree && sp->form != GrowthForm::Palm && sp->form != GrowthForm::Succulent) return false;
    out.row = farRowForFloraSpecies(p.species);
    if (out.row < 0) return false;
    // the life state the stamp uses (StorageLab stampFlora: G = 0 until phase 4's growth counter)
    PlantLife life;
    if (gen) {
        if (!gen->floraLifeOf(p, life)) return false;   // §3.3 / §3.4: the stamp's own life (records, T = G + tOffset)
    } else {
        PlantClock clock;
        clock.cellSeed = p.cellSeed;
        clock.age0 = p.age0;
        clock.regrowth = regrowth;
        life = plantLifeAt(*sp, clock, gen_floraG);
    }
    if (life.state == LifeState::Gone || life.state == LifeState::Unborn || life.decayStage >= 8) return false;
    // a succulent collapses from decay 4 (FloraModel: a slumped heap, gone at 7): nothing standing to see far away
    if (sp->form == GrowthForm::Succulent && life.decayStage >= 4) return false;
    // the species envelope at that age (the far tier has no skeleton): decay snaps the top as the model does
    // (FloraModel: stage 6 at the skeleton's snapFrac ~0.65, stage 7 a stump)
    double h = floraFarHeight(*sp, life.age, life.decayStage);   // shared with the bucket mesh normalization
    // audit 3 #7: a FELLED plant (its record, this generation) is a stump far away too -- under the far cut, no instance
    if (gen)
        if (const auto* rec = gen->floraRecordOf(p); rec && rec->generation == life.generation) {
            if (rec->felled) h = std::min(h, rec->cutHeight);
            // audit 5 #6: §3.2's stage-6 rule far away too -- a notched dead tree is a stump at the notch from stage 6
            if (rec->notch.has && rec->notch.fraction > 0 && life.decayStage >= 6) h = std::min(h, rec->notch.height);
        }
    if (h < kFarFloraMinHeightM) return false;
    out.heightM = h;
    out.crownM = crownRadiusAt(*sp, life.age);
    size_t n = 0;
    out.shapeClass = treeSpeciesTable(n)[size_t(out.row)].shapeClass;
    if (life.decayStage >= 2) out.shapeClass = 3;   // leaves gone: the bare silhouette
    out.bucket = floraFarBucketOf(*sp, life.age, life.decayStage);   // 2d.2: the far mesh bucket
    return true;
}

void FarTerrainMesher::setTreeExclusions(std::vector<glm::vec4> rects) {
    std::lock_guard<std::mutex> lock(m_exclusionMutex);
    m_treeExclusions = std::move(rects);
}

void FarTerrainMesher::setFloraState(double g, std::shared_ptr<const Core::VoxFound::FloraRecordIndex> rec, uint64_t epoch,
                                     std::vector<WorldRecipe::FloraStandAgeOverride> stand) {
    std::lock_guard<std::mutex> lock(m_exclusionMutex);
    m_floraPending = true;
    m_pendingG = g;
    m_pendingRecords = std::move(rec);
    m_pendingEpoch = epoch;
    m_pendingStand = std::move(stand);
}

void FarTerrainMesher::syncFloraState() {
    std::lock_guard<std::mutex> lock(m_exclusionMutex);
    if (!m_floraPending) return;
    m_floraPending = false;
    m_generator->setFloraGrowthG(m_pendingG);
    m_generator->setFloraRecords(m_pendingRecords);
    {   // 4.10: the stand-age overrides the near field shows (the far tier used to keep its configure-time recipe's)
        WorldRecipe withStand;
        withStand.floraStandAgeOverrides = m_pendingStand;
        m_generator->setFloraStandAgeOverrides(withStand);
    }
    m_floraEpoch = m_pendingEpoch;
}

FarTileMesh FarTerrainMesher::rebuildTrees(const FarTileKey& key, int step, float yBias, std::shared_ptr<const FarFloraPlan> plan) {
    syncFloraState();
    FarTileMesh mesh;
    mesh.ring = key.ring;
    mesh.step = step;
    mesh.tileSize = kColumns * step;
    mesh.originXZ = glm::ivec2(key.x, key.z) * mesh.tileSize;
    mesh.treesOnly = true;
    mesh.treeYBias = yBias;
    mesh.floraEpoch = m_floraEpoch;
    mesh.floraPlan = plan;
    if (plan) treesFromPlan(mesh, *plan, yBias);
    else { planTrees(mesh, yBias); mesh.planFresh = true; }   // the kept plan is stale (stand age): plan afresh
    return mesh;
}

void FarTerrainMesher::planTrees(FarTileMesh& mesh, float yBias) {
    if (mesh.step > kTreeMaxStep) return;

    // Subsample by ring coarseness: total instances per band stay bounded as area grows.
    // The kept set at a coarse step is a SUBSET of the fine step's set (same world-keyed
    // hash), so a tile crossing rings thins rather than reshuffles.
    const float keep = (mesh.step <= 2) ? 1.0f : (mesh.step <= 4 ? 0.55f : 0.30f);

    // Structure footprints: the plan is pristine, the world is edited. Any tree the plan
    // puts inside a placed structure's rect exists ONLY in the plan — the near field's
    // chunks were rebuilt by the structure — so the far tier must drop it or it renders
    // a phantom tree through a building (user-reported over the PG village).
    std::vector<glm::vec4> exclusions;
    {
        std::lock_guard<std::mutex> lock(m_exclusionMutex);
        exclusions = m_treeExclusions;
    }
    auto excluded = [&exclusions](int wx, int wz) {
        for (const auto& r : exclusions)
            if (float(wx) >= r.x && float(wx) <= r.z &&
                float(wz) >= r.y && float(wz) <= r.w) return true;
        return false;
    };

    const glm::ivec2 o = mesh.originXZ;
    // 2d.4: only the layers that can hold a far-visible plant (forge-v2; pool-v1 keeps every layer)
    // O65 (pm_chain720.txt): the ring's thinning is a hash of the tree's position, known before its column is
    // sampled - ask the plan only for the trees this tile keeps (the same trees; the test pins it)
    const uint64_t farLayers = m_generator->floraFarLayerMask();
    const std::function<bool(int, int)> keepAt = [keep](int wx, int wz) { return treeHash01(wx, wz, 0xA11CE) < keep; };
    auto placements = (m_floraPreFilter && keep < 1.0f)
                          ? m_generator->planFlora(o.x, o.y, o.x + mesh.tileSize - 1, o.y + mesh.tileSize - 1, /*edgeInset=*/0, keepAt, farLayers)
                          : m_generator->planFlora(o.x, o.y, o.x + mesh.tileSize - 1, o.y + mesh.tileSize - 1, /*edgeInset=*/0, farLayers);
    // phase 4: the GENERATED plan, filtered by what never changes with G (ring thinning, structure footprints) and
    // without the placed plants (they come from the records at every re-plan) -- kept with the tile
    auto plan = std::make_shared<FarFloraPlan>();
    plan->cells.reserve(placements.size());
    for (auto& p : placements) {
        if (p.placed) continue;
        if (treeHash01(p.worldX, p.worldZ, 0xA11CE) >= keep) continue;
        if (excluded(p.worldX, p.worldZ)) continue;
        plan->cells.push_back(std::move(p));
    }
    mesh.floraPlan = plan;
    mesh.treeYBias = yBias;
    mesh.floraEpoch = m_floraEpoch;
    treesFromPlan(mesh, *plan, yBias);
}

void FarTerrainMesher::treesFromPlan(FarTileMesh& mesh, const FarFloraPlan& plan, float yBias) {
    const glm::ivec2 o = mesh.originXZ;
    const float keep = (mesh.step <= 2) ? 1.0f : (mesh.step <= 4 ? 0.55f : 0.30f);
    std::vector<glm::vec4> exclusions;
    {
        std::lock_guard<std::mutex> lock(m_exclusionMutex);
        exclusions = m_treeExclusions;
    }
    // the generated plan + the PLACED plants of the records (§3.3), filtered as the plan was
    std::vector<const WorldGenerator::FloraPlacement*> all;
    all.reserve(plan.cells.size() + 8);
    for (const auto& p : plan.cells) all.push_back(&p);
    std::vector<WorldGenerator::FloraPlacement> placed;
    {
        std::vector<WorldGenerator::FloraPlacement> rec;
        m_generator->appendPlacedFlora(o.x, o.y, o.x + mesh.tileSize - 1, o.y + mesh.tileSize - 1,
                                       m_generator->floraFarLayerMask(), rec);
        for (auto& p : rec) {
            if (treeHash01(p.worldX, p.worldZ, 0xA11CE) >= keep) continue;
            bool ex = false;
            for (const auto& r : exclusions)
                ex |= float(p.worldX) >= r.x && float(p.worldX) <= r.z && float(p.worldZ) >= r.y && float(p.worldZ) <= r.w;
            if (!ex) placed.push_back(std::move(p));
        }
    }
    for (const auto& p : placed) all.push_back(&p);

    size_t speciesCount = 0;
    const TreeSpecies* species = treeSpeciesTable(speciesCount);

    mesh.trees.clear();
    mesh.treeRanges.clear();
    mesh.trees.reserve(all.size() / 2);
    const Core::VoxFound::FloraSpeciesTable* floraTable = m_generator->floraSpecies();
    for (const WorldGenerator::FloraPlacement* pp : all) {
        const auto& p = *pp;
        // docs/TreeSystemPlan.md §3.6 (phase 2d): a forge-v2 plant's far instance is ITS OWN size at its life state
        // TreeSystemPlan phase 6: every plant is forge-v2 (the pool-v1 template path -- a fixed template-sized impostor --
        // is deleted); no flora table = no far trees
        FarFloraSize fs;
        if (!p.forge || !floraTable) continue;
        if (!farFloraSize(*floraTable, m_generator->floraRegrowth(), p, fs, m_generator->floraGrowthG(),
                          m_generator.get())) continue;
        const int sid = fs.row;
        if (sid < 0) continue;
        const TreeSpecies& a = species[size_t(sid)];

        // Anchor on the tile's QUANTIZED, biased surface — the impostor stands on the far
        // mesh exactly, never floating above it (the defect this representation replaces).
        const float baseY = float(quantizeTop(p.surfaceY, mesh.step)) + yBias;

        // NO size jitter, deliberately: each far instance is ITS plant's own forge-v2 size, so it
        // dissolves into the real plant at the residency handoff (the correspondence break of
        // 2026-08-02 was a jittered size).
        FarTreeInstance t;
        t.localX  = float(p.worldX - o.x) + 0.5f;
        t.localZ  = float(p.worldZ - o.y) + 0.5f;
        t.worldY  = baseY;
        t.height  = float(fs.heightM);
        t.canopyR = float(fs.crownM);
        t.packed  = packFarTree(fs.shapeClass, uint32_t(sid), a.r, a.g, a.b);   // a: the row's colour
        t.bucket  = uint32_t(fs.bucket);
        mesh.trees.push_back(t);
    }

    // Sort by species (then deterministically by position) and record per-species runs —
    // the instanced-mesh tier draws each run with a single firstInstance offset.
    std::sort(mesh.trees.begin(), mesh.trees.end(),
              [](const FarTreeInstance& a, const FarTreeInstance& b) {
                  const uint32_t sa = farTreeSpecies(a.packed), sb = farTreeSpecies(b.packed);
                  if (sa != sb) return sa < sb;
                  if (a.bucket != b.bucket) return a.bucket < b.bucket;   // 2d.2: runs keyed (species, bucket)
                  if (a.localZ != b.localZ) return a.localZ < b.localZ;
                  return a.localX < b.localX;
              });
    for (size_t i = 0; i < mesh.trees.size();) {
        const uint32_t sid = farTreeSpecies(mesh.trees[i].packed);
        const uint32_t bk = mesh.trees[i].bucket;
        size_t j = i;
        while (j < mesh.trees.size() && farTreeSpecies(mesh.trees[j].packed) == sid && mesh.trees[j].bucket == bk) ++j;
        mesh.treeRanges.push_back({uint16_t(sid), uint16_t(bk), uint32_t(i), uint32_t(j - i)});
        i = j;
    }
}

} // namespace Graphics
} // namespace Phyxel
