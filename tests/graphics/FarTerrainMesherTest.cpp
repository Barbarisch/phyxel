#include <chrono>
#include "core/ContinuousGround.h"
#include <map>
#include <cstdio>
#include <gtest/gtest.h>
#include <climits>
#include "core/SettlementMap.h"
#include <cstdio>
#include <set>
#include "core/FlowField.h"
#include "graphics/FarTerrainMesher.h"
#include "core/WorldForgePlan.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"

#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace Phyxel;
using namespace Phyxel::Graphics;

// ============================================================================
// FarTerrainMesher — pure-CPU far-terrain tile meshing invariants.
//
// Spec under test (see FarTerrainMesher.h):
//   - Columns sampled at their min-corner world coordinate, grid [-1..N] per axis.
//   - quantizeTop: multiple of step, in (surfaceY + 1 - step, surfaceY + 1].
//   - Tops: greedy-merged faceID-4 quads; every column covered exactly once at its
//     quantized height; total top area == tileSize².
//   - Walls: exact side walls on interior planes spanning |qA - qB| between adjacent
//     columns; +X/+Z border planes get exact walls too (using the sampled neighbor
//     column); -X/-Z border walls are owned by the neighbor tile.
//   - Skirts: all four border planes get outward-facing skirts kSkirtSteps*step tall,
//     hanging from min(qHere, qNeighbor).
//   - Mesh is emitted as quads: 4 vertices + 6 indices per quad.
//   - Deterministic: same generator config + key + step => bit-identical mesh.
// ============================================================================

namespace {

constexpr uint32_t kSeed = 12345;
constexpr int N = FarTerrainMesher::kColumns;

std::unique_ptr<WorldGenerator> makeGen() {
    return std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, kSeed);
}

uint16_t fakeResolver(const std::string& mat, int faceID) {
    uint32_t h = 2166136261u;
    for (char c : mat) h = (h ^ uint32_t(uint8_t(c))) * 16777619u;
    return uint16_t(((h * 31u) + uint32_t(faceID)) & 0x7FFFu);
}

struct Quad {
    glm::vec3 v[4];
    uint32_t faceID = 0;
    uint16_t tex = 0;
    float area() const {
        // Planar quad: area = |d1 x d2| / 2 (diagonals).
        return glm::length(glm::cross(v[2] - v[0], v[3] - v[1])) * 0.5f;
    }
    float minC(int axis) const { return std::min(std::min(v[0][axis], v[1][axis]), std::min(v[2][axis], v[3][axis])); }
    float maxC(int axis) const { return std::max(std::max(v[0][axis], v[1][axis]), std::max(v[2][axis], v[3][axis])); }
    bool allOnPlane(int axis, float value) const {
        for (const auto& p : v) if (p[axis] != value) return false;
        return true;
    }
};

// Group the mesh into quads (4 verts + 6 indices each) and sanity-check the layout.
std::vector<Quad> extractQuads(const FarTileMesh& mesh) {
    EXPECT_EQ(mesh.vertices.size() % 4, 0u) << "vertices must come in quads";
    EXPECT_EQ(mesh.indices.size(), mesh.vertices.size() / 4 * 6) << "6 indices per quad";
    std::vector<Quad> quads;
    for (size_t q = 0; q * 4 < mesh.vertices.size(); ++q) {
        Quad quad;
        for (int c = 0; c < 4; ++c) {
            const FarVertex& fv = mesh.vertices[q * 4 + c];
            quad.v[c] = fv.pos;
            quad.faceID = farVertexFaceID(fv.packed);
            quad.tex = farVertexTexIndex(fv.packed);
        }
        // The quad's 6 indices must reference only its own 4 vertices.
        for (size_t k = 0; k < 6; ++k) {
            uint32_t idx = mesh.indices[q * 6 + k];
            EXPECT_GE(idx, uint32_t(q * 4));
            EXPECT_LT(idx, uint32_t(q * 4 + 4));
        }
        quads.push_back(quad);
    }
    return quads;
}

// Ground-truth quantized heights over the sampled grid [-1..N] x [-1..N].
struct GroundTruth {
    int step = 0;
    glm::ivec2 origin{0, 0};
    std::vector<int> q;  // (N+2)*(N+2), index (i+1) + (j+1)*(N+2)
    int at(int i, int j) const { return q[size_t(i + 1) + size_t(j + 1) * (N + 2)]; }
};

GroundTruth computeGroundTruth(const FarTileKey& key, int step) {
    GroundTruth gt;
    gt.step = step;
    const int tileSize = N * step;
    gt.origin = glm::ivec2(key.x * tileSize, key.z * tileSize);
    gt.q.resize(size_t(N + 2) * size_t(N + 2));
    auto gen = makeGen();
    // Mirrors the mesher's FOOTPRINT-MIN rule (2026-08-21): a cell's height is the
    // minimum surface over its 4 footprint corners + centre, quantized down — so a
    // coarse cell can never stand above the true terrain it covers (the "false voxels
    // poking through resident chunks" fix).
    auto surf = [&](int wx, int wz) { return gen->sampleSurface(wx, wz).surfaceY; };
    for (int j = -1; j <= N; ++j) {
        for (int i = -1; i <= N; ++i) {
            const int x0 = gt.origin.x + i * step, z0 = gt.origin.y + j * step;
            int minSurf = std::min({surf(x0, z0), surf(x0 + step, z0), surf(x0, z0 + step),
                                    surf(x0 + step, z0 + step),
                                    surf(x0 + step / 2, z0 + step / 2)});
            // Near rings (step <= 4): EXACT footprint scan, mirroring the mesher.
            if (step <= 4)
                for (int dz = 0; dz < step; ++dz)
                    for (int dx = 0; dx < step; ++dx)
                        minSurf = std::min(minSurf, surf(x0 + dx, z0 + dz));
            // WaterCore 65.3: the near rings also stay under the 1/8 m continuous ground (the lowest metre-centre ground of the
            // footprint grown by one metre, as its solid top, floored to a whole metre) - mirroring the mesher
            if (step <= 4 && !FarTerrainMesher::s_cubeBoundForTest) {
                float minH = 1e30f;
                for (int dz = -1; dz <= step; ++dz)
                    for (int dx = -1; dx <= step; ++dx) {
                        const auto c = gen->sampleSurface(x0 + dx, z0 + dz);
                        minH = std::min(minH, c.graded ? c.gradedHeight : c.bedHeight);
                    }
                minSurf = std::min(minSurf, static_cast<int>(std::floor(Phyxel::continuousSolidTop(minH))) - 1);
            }
            gt.q[size_t(i + 1) + size_t(j + 1) * (N + 2)] =
                FarTerrainMesher::quantizeTop(minSurf, step);
        }
    }
    return gt;
}

const FarTileKey kKey{1, 3, -2};
constexpr int kStep = 2;

} // namespace

// ---------------------------------------------------------------------------

TEST(FarTerrainMesherTest, QuantizeTop_MultipleOfStep_WithinOneStepBelowSurfacePlane) {
    for (int step : {2, 4, 8, 16}) {
        for (int surfaceY = -70; surfaceY <= 70; ++surfaceY) {
            int q = FarTerrainMesher::quantizeTop(surfaceY, step);
            EXPECT_EQ(((q % step) + step) % step, 0) << "y=" << surfaceY << " s=" << step;
            EXPECT_LE(q, surfaceY + 1) << "far terrain must never rise above the real surface plane";
            EXPECT_GT(q, surfaceY + 1 - step) << "y=" << surfaceY << " s=" << step;
        }
    }
}

// THE STANDING INVARIANT behind the "false voxels" fix (65585dbe): no far-tile cell may
// stand above the true terrain anywhere in its footprint. Before footprint-min sampling,
// a cell took its height from ONE corner sample and could render up to step cubes above
// the real ground across the rest of its width — poking through resident chunks as
// offset, unlit, non-raycastable flicker (user-reported; pre-dated the fix's session).
// This test walks EVERY cell of tiles at every ring step and probes the true surface at
// a dense sub-grid of the cell's footprint: the cell top (minus the compositing bias)
// must never exceed the real surface plane at any probe. It fails against the old
// point-sample rule by construction.
TEST(FarTerrainMesherTest, CellsNeverRiseAboveTheGroundTheyCover) {
    // Strict for the near rings only (steps 2/4 use an EXACT footprint scan): those are
    // the rings that can overlap resident chunks. Far rings (8/16) use a 5-point
    // approximate min — they never reach residency, and sub-sample dips there are
    // sub-pixel at their draw distance.
    for (int step : {2, 4}) {
        FarTerrainMesher mesher(makeGen(), fakeResolver);
        auto gen = makeGen();
        const FarTileKey key{1, 1, -1};
        FarTileMesh mesh = mesher.buildTile(key, step);
        // Recover per-cell top heights from the +Y quads (tops sit at quantized height
        // + yBias; undo the bias with the mesh's own step/ring bias convention by
        // comparing against the RAW surface plane with a half-cube tolerance).
        int violations = 0;
        for (size_t v = 0; v + 3 < mesh.vertices.size(); v += 4) {
            // Top faces are axis-aligned quads; identify by 4 equal Ys.
            const float y = mesh.vertices[v].pos.y;
            if (mesh.vertices[v + 1].pos.y != y || mesh.vertices[v + 2].pos.y != y ||
                mesh.vertices[v + 3].pos.y != y)
                continue;
            float minX = 1e30f, maxX = -1e30f, minZ = 1e30f, maxZ = -1e30f;
            for (int k = 0; k < 4; ++k) {
                minX = std::min(minX, mesh.vertices[v + k].pos.x);
                maxX = std::max(maxX, mesh.vertices[v + k].pos.x);
                minZ = std::min(minZ, mesh.vertices[v + k].pos.z);
                maxZ = std::max(maxZ, mesh.vertices[v + k].pos.z);
            }
            if (maxX - minX < 0.5f || maxZ - minZ < 0.5f) continue;   // wall, not a top
            // Probe the true surface across the quad's footprint at ~1-cube density.
            for (float px = minX + 0.5f; px < maxX; px += 1.0f)
                for (float pz = minZ + 0.5f; pz < maxZ; pz += 1.0f) {
                    // Mesh vertices are TILE-LOCAL; the surface probe needs world coords.
                    const int surf =
                        gen->sampleSurface(
                               static_cast<int>(std::floor(px)) + mesh.originXZ.x,
                               static_cast<int>(std::floor(pz)) + mesh.originXZ.y)
                            .surfaceY;
                    // The cell top (bias included, so y is already sunk slightly) must
                    // not exceed the surface PLANE (surf + 1).
                    if (y > static_cast<float>(surf + 1) + 0.001f) {
                        if (violations < 5)
                            std::cout << "[VIOLATION] step=" << step << " probe=(" << px << ","
                                      << pz << ") quadY=" << y << " surf=" << surf
                                      << " quad x[" << minX << ".." << maxX << "] z[" << minZ
                                      << ".." << maxZ << "]" << std::endl;
                        ++violations;
                    }
                }
        }
        EXPECT_EQ(violations, 0) << "step " << step
                                 << ": far-tile tops rise above the true surface plane";
    }
}

// WaterCore §65.3 (the owner, 2026-12-03: "yes, build it"): the near terrain is the 1/8 m CONTINUOUS ground (ContinuousGround.h -
// bilinear between metre centres; a 1/8 m voxel is solid when its centre lies below h + 0.5). It dips up to ~half a metre below a
// whole cube's top at a step, so a near-ring far cell bounded by the whole-cube surface stood ABOVE it there - the beige wedges seen
// through the Coast shore water (65.2). Prediction: every near-ring (step 2 / 4) top quad stays at or below the 1/8 m solid top at
// every 1/8 m sub-column centre of its footprint. RED (FarTerrainMesher::s_cubeBoundForTest, the rule before 65.3): violations > 0.
TEST(FarTerrainMesherTest, NearRingCellsStayUnderTheEighthMetreGround) {
    struct Off { ~Off() { FarTerrainMesher::s_cubeBoundForTest = false; } } off;
    auto ground = [](WorldGenerator& g, int ix, int iz) {
        const auto c = g.sampleSurface(ix, iz);
        return c.graded ? c.gradedHeight : c.bedHeight;   // StorageLab groundOf (F7.20)
    };
    double buildMs = 0.0;
    auto count = [&](bool cubeBound, long& probes, float& worst) {
        buildMs = 0.0;
        FarTerrainMesher::s_cubeBoundForTest = cubeBound;
        long violations = 0; probes = 0; worst = 0.0f;
        for (int step : {2, 4}) {
            FarTerrainMesher mesher(makeGen(), fakeResolver);
            auto gen = makeGen();
            std::map<std::pair<int, int>, float> memo;
            auto g = [&](int ix, int iz) {
                auto it = memo.find({ix, iz});
                if (it != memo.end()) return it->second;
                return memo[{ix, iz}] = ground(*gen, ix, iz);
            };
            for (const FarTileKey key : {FarTileKey{1, 1, -1}, FarTileKey{1, 3, -2}}) {
                const auto tb = std::chrono::steady_clock::now();
                FarTileMesh mesh = mesher.buildTile(key, step);
                buildMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tb).count();
                for (size_t v = 0; v + 3 < mesh.vertices.size(); v += 4) {
                    const float y = mesh.vertices[v].pos.y;
                    if (mesh.vertices[v + 1].pos.y != y || mesh.vertices[v + 2].pos.y != y || mesh.vertices[v + 3].pos.y != y) continue;
                    float minX = 1e30f, maxX = -1e30f, minZ = 1e30f, maxZ = -1e30f;
                    for (int k = 0; k < 4; ++k) {
                        minX = std::min(minX, mesh.vertices[v + k].pos.x); maxX = std::max(maxX, mesh.vertices[v + k].pos.x);
                        minZ = std::min(minZ, mesh.vertices[v + k].pos.z); maxZ = std::max(maxZ, mesh.vertices[v + k].pos.z);
                    }
                    if (maxX - minX < 0.5f || maxZ - minZ < 0.5f) continue;   // a wall
                    for (float px = minX + 1.0f / 16.0f; px < maxX; px += 1.0f / 8.0f)
                        for (float pz = minZ + 1.0f / 16.0f; pz < maxZ; pz += 1.0f / 8.0f) {
                            const float wx = px + static_cast<float>(mesh.originXZ.x), wz = pz + static_cast<float>(mesh.originXZ.y);
                            const float top = Phyxel::continuousSolidTop(Phyxel::continuousGroundAt(wx, wz, g));
                            ++probes;
                            if (y > top + 1e-3f) { ++violations; worst = std::max(worst, y - top); }
                        }
                }
            }
        }
        return violations;
    };
    long probes; float worst;
    const long red = count(true, probes, worst);
    std::printf("[far 65.3] whole-cube bound (red control): %ld of %ld probes under a far top, worst %.3f m above the 1/8 m ground; 4 tiles built in %.1f ms\n", red, probes, worst, buildMs);
    EXPECT_GT(red, 0);   // the control measures the defect
    const long green = count(false, probes, worst);
    std::printf("[far 65.3] 1/8 m bound:                    %ld of %ld probes under a far top, worst %.3f m; 4 tiles built in %.1f ms\n", green, probes, worst, buildMs);
    EXPECT_EQ(green, 0);
}

TEST(FarTerrainMesherTest, BuildTile_NonEmptyAndDeterministic) {
    FarTerrainMesher mesherA(makeGen(), fakeResolver);
    FarTerrainMesher mesherB(makeGen(), fakeResolver);
    FarTileMesh a = mesherA.buildTile(kKey, kStep);
    FarTileMesh b = mesherB.buildTile(kKey, kStep);

    ASSERT_GT(a.vertices.size(), 0u) << "tile over Perlin terrain must produce geometry";
    ASSERT_EQ(a.vertices.size(), b.vertices.size());
    ASSERT_EQ(a.indices.size(), b.indices.size());
    EXPECT_EQ(0, std::memcmp(a.vertices.data(), b.vertices.data(),
                             a.vertices.size() * sizeof(FarVertex)));
    EXPECT_EQ(0, std::memcmp(a.indices.data(), b.indices.data(),
                             a.indices.size() * sizeof(uint32_t)));
    EXPECT_EQ(a.originXZ, glm::ivec2(kKey.x * N * kStep, kKey.z * N * kStep));
    EXPECT_EQ(a.step, kStep);
    EXPECT_EQ(a.tileSize, N * kStep);
    EXPECT_EQ(a.minY, b.minY);
    EXPECT_EQ(a.maxY, b.maxY);
}

TEST(FarTerrainMesherTest, BuildTile_EveryColumnCoveredOnceAtQuantizedHeight) {
    FarTerrainMesher mesher(makeGen(), fakeResolver);
    FarTileMesh mesh = mesher.buildTile(kKey, kStep);
    GroundTruth gt = computeGroundTruth(kKey, kStep);
    std::vector<Quad> quads = extractQuads(mesh);

    const float tileSize = float(N * kStep);
    float topArea = 0.0f;
    for (const auto& q : quads) {
        if (q.faceID == 4) topArea += q.area();
    }
    EXPECT_FLOAT_EQ(topArea, tileSize * tileSize) << "tops must tile the whole footprint";

    for (int j = 0; j < N; ++j) {
        for (int i = 0; i < N; ++i) {
            const float cx = (i + 0.5f) * kStep;   // tile-local column center
            const float cz = (j + 0.5f) * kStep;
            int covering = 0;
            float coveredY = 0.0f;
            for (const auto& q : quads) {
                if (q.faceID != 4) continue;
                if (cx > q.minC(0) && cx < q.maxC(0) && cz > q.minC(2) && cz < q.maxC(2)) {
                    ++covering;
                    coveredY = q.v[0].y;
                }
            }
            ASSERT_EQ(covering, 1) << "column (" << i << "," << j << ") must have exactly one top";
            // Tops sit at the quantized surface MINUS the compositing below-surface bias
            // (docs/FarRepresentationProviders.md), so far tiles never rise above real
            // chunk geometry. ring==1 for kKey, so the cross-ring term is zero.
            const float expectedY = float(gt.at(i, j)) - FarTerrainMesher::kBelowSurfaceBias
                                    - 0.01f * float(std::max(0, kKey.ring - 1));
            EXPECT_FLOAT_EQ(coveredY, expectedY)
                << "column (" << i << "," << j << ") top at wrong height";
        }
    }
}

TEST(FarTerrainMesherTest, BuildTile_InteriorWallAreaMatchesHeightDiffs) {
    FarTerrainMesher mesher(makeGen(), fakeResolver);
    FarTileMesh mesh = mesher.buildTile(kKey, kStep);
    GroundTruth gt = computeGroundTruth(kKey, kStep);
    std::vector<Quad> quads = extractQuads(mesh);

    // Interior X planes (tile-local x = k*step, k = 1..N-1): no skirts live there, so
    // emitted wall area must equal the sum of adjacent-column height differences.
    for (int k = 1; k < N; ++k) {
        float expected = 0.0f;
        for (int j = 0; j < N; ++j) expected += float(std::abs(gt.at(k - 1, j) - gt.at(k, j))) * kStep;
        float emitted = 0.0f;
        for (const auto& q : quads) {
            if ((q.faceID == 2 || q.faceID == 3) && q.allOnPlane(0, float(k * kStep))) emitted += q.area();
        }
        EXPECT_FLOAT_EQ(emitted, expected) << "X wall plane k=" << k;
    }
    // Interior Z planes.
    for (int k = 1; k < N; ++k) {
        float expected = 0.0f;
        for (int i = 0; i < N; ++i) expected += float(std::abs(gt.at(i, k - 1) - gt.at(i, k))) * kStep;
        float emitted = 0.0f;
        for (const auto& q : quads) {
            if ((q.faceID == 0 || q.faceID == 1) && q.allOnPlane(2, float(k * kStep))) emitted += q.area();
        }
        EXPECT_FLOAT_EQ(emitted, expected) << "Z wall plane k=" << k;
    }
}

TEST(FarTerrainMesherTest, BuildTile_BorderSkirtsAndExactBorderWalls) {
    FarTerrainMesher mesher(makeGen(), fakeResolver);
    FarTileMesh mesh = mesher.buildTile(kKey, kStep);
    GroundTruth gt = computeGroundTruth(kKey, kStep);
    std::vector<Quad> quads = extractQuads(mesh);

    const float tileSize = float(N * kStep);
    const float skirtArea = float(N) * FarTerrainMesher::kSkirtSteps * kStep * kStep;

    // -X border plane (x=0): skirts only, facing outward (-X => faceID 3).
    float minusX = 0.0f;
    for (const auto& q : quads) {
        if (q.faceID != 4 && q.allOnPlane(0, 0.0f)) {
            EXPECT_EQ(q.faceID, 3u) << "-X border geometry must face outward";
            minusX += q.area();
        }
    }
    EXPECT_FLOAT_EQ(minusX, skirtArea);

    // +X border plane (x=tileSize): skirts (outward, faceID 2) plus exact walls whose
    // facing points at the LOWER column — outward (2) when our column is higher, inward
    // (3) when the neighbor column is higher.
    float plusXExpected2 = skirtArea, plusXExpected3 = 0.0f;
    for (int j = 0; j < N; ++j) {
        int diff = gt.at(N - 1, j) - gt.at(N, j);
        if (diff > 0) plusXExpected2 += float(diff) * kStep;
        else          plusXExpected3 += float(-diff) * kStep;
    }
    float plusX2 = 0.0f, plusX3 = 0.0f;
    for (const auto& q : quads) {
        if (q.faceID != 4 && q.allOnPlane(0, tileSize)) {
            ASSERT_TRUE(q.faceID == 2u || q.faceID == 3u);
            (q.faceID == 2u ? plusX2 : plusX3) += q.area();
        }
    }
    EXPECT_FLOAT_EQ(plusX2, plusXExpected2);
    EXPECT_FLOAT_EQ(plusX3, plusXExpected3);

    // -Z border plane (z=0): skirts only, facing outward (-Z => faceID 1).
    float minusZ = 0.0f;
    for (const auto& q : quads) {
        if (q.faceID != 4 && q.allOnPlane(2, 0.0f)) {
            EXPECT_EQ(q.faceID, 1u) << "-Z border geometry must face outward";
            minusZ += q.area();
        }
    }
    EXPECT_FLOAT_EQ(minusZ, skirtArea);

    // +Z border plane: skirts (outward, faceID 0) plus exact walls facing the lower
    // column — outward (0) when our column is higher, inward (1) when neighbor is higher.
    float plusZExpected0 = skirtArea, plusZExpected1 = 0.0f;
    for (int i = 0; i < N; ++i) {
        int diff = gt.at(i, N - 1) - gt.at(i, N);
        if (diff > 0) plusZExpected0 += float(diff) * kStep;
        else          plusZExpected1 += float(-diff) * kStep;
    }
    float plusZ0 = 0.0f, plusZ1 = 0.0f;
    for (const auto& q : quads) {
        if (q.faceID != 4 && q.allOnPlane(2, tileSize)) {
            ASSERT_TRUE(q.faceID == 0u || q.faceID == 1u);
            (q.faceID == 0u ? plusZ0 : plusZ1) += q.area();
        }
    }
    EXPECT_FLOAT_EQ(plusZ0, plusZExpected0);
    EXPECT_FLOAT_EQ(plusZ1, plusZExpected1);
}

TEST(FarTerrainMesherTest, BuildTile_YBoundsAreTight) {
    FarTerrainMesher mesher(makeGen(), fakeResolver);
    FarTileMesh mesh = mesher.buildTile(kKey, kStep);
    ASSERT_GT(mesh.vertices.size(), 0u);

    float lo = mesh.vertices[0].pos.y, hi = lo;
    for (const auto& v : mesh.vertices) {
        lo = std::min(lo, v.pos.y);
        hi = std::max(hi, v.pos.y);
    }
    EXPECT_FLOAT_EQ(mesh.minY, lo);
    EXPECT_FLOAT_EQ(mesh.maxY, hi);
}

// ============================================================================
// WorldForge far-road LOD (docs/WorldForge.md; closes the LodTierLedger "roads
// have no far tier" P-DERIVED gap): sampleColumn stamps road material, and the
// mesher's private generator copy carries the baked plan — so far tiles must
// show the road wherever their column sampling lands on the corridor, with NO
// far-terrain code changes. This pins that end-to-end.
// ============================================================================
TEST(FarTerrainMesherTest, RoadsShowInFarTiles) {
    auto gen = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816);
    WorldRecipe r = gen->makeRecipe();
    r.worldforge.enabled = true;
    r.worldforge.siteCount = 3;
    r.worldforge.regionRadius = 768.0f;
    r.worldforge.minSpacing = 256.0f;
    gen->applyRecipe(r);
    const WorldForgePlan* plan = gen->worldForge();
    ASSERT_NE(plan, nullptr);
    ASSERT_FALSE(plan->roads().empty());
    const auto& road = plan->roads()[0];
    const glm::vec2 mid = road.centerline[road.centerline.size() / 2];
    const uint16_t roadTex =
        fakeResolver(WorldForgePlan::roadMaterial(road.cls), 4);   // tops are faceID 4
    // CONTINUITY, not mere presence (point-sampling passed ">0 quads" while rendering the
    // road as dashes at coarse rings): the road-material top AREA must cover at least a
    // 1-column-wide connected line along the centerline's arc inside the tile.
    for (const int step : {2, 4, 8, 16}) {
        const int tileSize = FarTerrainMesher::kColumns * step;
        FarTileKey key;
        key.ring = 0;
        key.x = static_cast<int>(std::floor(mid.x / tileSize));
        key.z = static_cast<int>(std::floor(mid.y / tileSize));
        FarTerrainMesher mesher(std::make_unique<WorldGenerator>(*gen), fakeResolver);
        const FarTileMesh mesh = mesher.buildTile(key, step);
        float roadArea = 0.0f;
        for (const Quad& q : extractQuads(mesh))
            if (q.faceID == 4u && q.tex == roadTex) roadArea += q.area();
        const float roadColumns = roadArea / float(step * step);
        // Arc length of the road's centerlines clipped to this tile (ALL roads: a tile can
        // hold more than one; the material is per-class so same-class roads share the tex).
        const float x0 = float(key.x * tileSize), z0 = float(key.z * tileSize);
        const float x1 = x0 + tileSize, z1 = z0 + tileSize;
        float arcLen = 0.0f;
        for (const auto& rd : plan->roads()) {
            if (rd.cls != road.cls) continue;
            for (size_t i = 0; i + 1 < rd.centerline.size(); ++i) {
                glm::vec2 a = rd.centerline[i], b = rd.centerline[i + 1];
                // Coarse clip: count the segment if its midpoint lies in the tile.
                const glm::vec2 m = (a + b) * 0.5f;
                if (m.x >= x0 && m.x < x1 && m.y >= z0 && m.y < z1)
                    arcLen += glm::length(b - a);
            }
        }
        ASSERT_GT(arcLen, float(step) * 4.0f) << "tile must actually contain road";
        EXPECT_GE(roadColumns, 0.8f * arcLen / float(step))
            << "step-" << step << " far tile renders the road as dashes ("
            << roadColumns << " road columns for " << arcLen << "u of road)";
    }
}

// ============================================================================
// M7-I2 (docs/evidence/worldforge_v2/m3c_chains/pm_chain712.txt; the plan's named red): a bridge's DECK is drawn in a
// far tile. The world is RoadFieldSeamTest's BridgeWorld: two sites pinned across the nearest order >= 3 channel.
// ============================================================================
TEST(FarTerrainMesherTest, RoadAndBridgeDrawn) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 20260816);
    const FlowField* flow = gen.riverNetwork();
    ASSERT_NE(flow, nullptr);
    glm::vec2 stem(0.0f); bool found = false;
    for (int r = 2; r < 40 && !found; ++r)
        for (int cx = -r; cx <= r && !found; ++cx) for (int cz = -r; cz <= r && !found; ++cz) {
            if (std::max(std::abs(cx), std::abs(cz)) != r) continue;
            const glm::vec2 p(cx * 128.0f + 64.0f, cz * 128.0f + 64.0f);
            if (flow->orderAt(p.x, p.y) >= 3) { stem = p; found = true; }
        }
    ASSERT_TRUE(found) << "no order >= 3 channel within 5 km on this seed - the fixture is dead";
    const glm::vec2 dir = flow->flowDirAt(stem.x, stem.y);
    ASSERT_GT(glm::length(dir), 0.01f);
    const glm::vec2 perp = glm::normalize(glm::vec2(-dir.y, dir.x));
    WorldRecipe r = gen.makeRecipe();
    r.worldforge.enabled = true; r.worldforge.siteCount = 3; r.worldforge.minSpacing = 256.0f;
    r.worldforge.regionRadius = 8192.0f;
    r.worldforge.sitePins = {{static_cast<int>(stem.x + perp.x * 140.0f), static_cast<int>(stem.y + perp.y * 140.0f)},
                             {static_cast<int>(stem.x - perp.x * 140.0f), static_cast<int>(stem.y - perp.y * 140.0f)}};
    gen.applyRecipe(r);
    const WorldForgePlan* plan = gen.worldForge();
    ASSERT_NE(plan, nullptr);
    ASSERT_FALSE(plan->bridges().empty()) << "the plan has no bridge - the fixture is dead";
    const WorldForgeBridgeSpan& b = plan->bridges()[0];
    const float spanLen = glm::length(b.b - b.a);
    const uint16_t deckTex = fakeResolver("Wood", 4);
    for (const int step : {2, 4, 8, 16}) {
        const int tileSize = FarTerrainMesher::kColumns * step;
        std::set<std::pair<int, int>> keys;
        for (int k = 0; k <= 64; ++k) {
            const glm::vec2 p = b.a + (b.b - b.a) * (float(k) / 64.0f);
            keys.insert({static_cast<int>(std::floor(p.x / tileSize)), static_cast<int>(std::floor(p.y / tileSize))});
        }
        float deckArea = 0.0f; int deckQuads = 0, offHeight = 0, offCorridor = 0, overhang = 0, othersDiffer = 0, overlapping = 0;
        for (const auto& kz : keys) {
            FarTileKey key; key.ring = 0; key.x = kz.first; key.z = kz.second;
            FarTerrainMesher mesher(std::make_unique<WorldGenerator>(gen), fakeResolver);
            const FarTileMesh mesh = mesher.buildTile(key, step);
            {   // the control (W2): the same tile with decks OFF is this tile less its deck quads, in order
                FarTerrainMesher plainMesher(std::make_unique<WorldGenerator>(gen), fakeResolver);
                plainMesher.setBridgeDecksEnabled(false);
                const std::vector<Quad> withDecks = extractQuads(mesh), without = extractQuads(plainMesher.buildTile(key, step));
                std::vector<const Quad*> rest;
                for (const Quad& q : withDecks) if (!(q.faceID == 4u && q.tex == deckTex)) rest.push_back(&q);
                if (rest.size() != without.size()) othersDiffer += 1 + static_cast<int>(rest.size() > without.size() ? rest.size() - without.size() : without.size() - rest.size());
                else for (size_t qi = 0; qi < rest.size(); ++qi) {
                    bool same = rest[qi]->faceID == without[qi].faceID && rest[qi]->tex == without[qi].tex;
                    for (int c4 = 0; same && c4 < 4; ++c4) same = rest[qi]->v[c4] == without[qi].v[c4];
                    if (!same) ++othersDiffer;
                }
            }
            for (const Quad& q : extractQuads(mesh)) {
                if (q.faceID != 4u || q.tex != deckTex) continue;
                ++deckQuads; deckArea += q.area();
                // world position of the quad: the extractor's vertices are tile-local in x / z
                const glm::vec2 c(float(key.x * tileSize) + (q.minC(0) + q.maxC(0)) * 0.5f, float(key.z * tileSize) + (q.minC(2) + q.maxC(2)) * 0.5f);
                const glm::vec2 ab = b.b - b.a;
                const float t = glm::dot(c - b.a, ab) / glm::dot(ab, ab);
                const float lateral = std::abs(glm::dot(c - b.a, glm::vec2(-ab.y, ab.x) / spanLen));
                // the fifth audit (W2): the corridor is the mesher's OWN reach (half width + half a cell, half a cell past each end)
                if (t < -0.5f * float(step) / spanLen - 1e-4f || t > 1.0f + 0.5f * float(step) / spanLen + 1e-4f || lateral > WorldForgePlan::roadHalfWidth(b.cls) + 0.5f * float(step) + 1e-3f) ++offCorridor;
                // ... and the height is the REAL generator's deck at that column (bridgeDeckY + 1, less the tile's bias), to
                // a thousandth - where the cell's centre is no deck column of the generator the quad is OVERHANG (the widening)
                // the sixth audit (S2): by OVERLAP - every column of the quad's cell against the generator's deck columns
                int realDeck = INT_MIN, deckCols = 0;
                for (int wz = static_cast<int>(std::floor(float(key.z * tileSize) + q.minC(2))); wz < static_cast<int>(std::floor(float(key.z * tileSize) + q.maxC(2))); ++wz)
                    for (int wx = static_cast<int>(std::floor(float(key.x * tileSize) + q.minC(0))); wx < static_cast<int>(std::floor(float(key.x * tileSize) + q.maxC(0))); ++wx) {
                        const int dy = gen.sampleSurface(wx, wz).bridgeDeckY;
                        if (dy != INT_MIN) { realDeck = dy; ++deckCols; }
                    }
                if (deckCols == 0) {   // overlaps NO deck column of the generator: the widening alone - still at the span's own deck height
                    ++overhang;        // (the seventh audit: this assertion was dropped unstated in chain 724; restored)
                    if (std::abs(q.v[0].y + FarTerrainMesher::kBelowSurfaceBias - (std::round(b.deckY) + 1.0f)) > 1e-3f) ++offHeight;
                }
                else { ++overlapping; if (std::abs(q.v[0].y + FarTerrainMesher::kBelowSurfaceBias - float(realDeck + 1)) > 1e-3f) ++offHeight; }
            }
        }
        const float deckColumns = deckArea / float(step * step);
        std::printf("[ M7-I2 ] step %d: %zu tiles on the span; %.1f deck columns (%d quads) for %.1f u of span (the bound %.1f); quads off the REAL deck's height %d, off the span's corridor %d, overlapping the generator's deck %d, overlapping none of it (overhang) %d; the tile's other quads differing with decks off %d%s",
                    step, keys.size(), deckColumns, deckQuads, spanLen, 0.8f * spanLen / float(step), offHeight, offCorridor, overlapping, overhang, othersDiffer, "\n");
        EXPECT_GE(deckColumns, 0.8f * spanLen / float(step)) << "step " << step << ": " << deckColumns << " deck columns for " << spanLen << " u of span";
        EXPECT_EQ(offHeight, 0) << "a deck quad is not at the deck's true height";
        EXPECT_EQ(offCorridor, 0) << "a deck quad lies outside the span";
        EXPECT_EQ(othersDiffer, 0) << "the deck rule changed a quad that is not a deck";
        EXPECT_GT(overlapping, 0) << "step " << step << ": no drawn deck quad overlaps the generator's deck - the height check reads nothing";
    }
}

// ============================================================================
// M7-I3 (docs/evidence/worldforge_v2/m3c_chains/pm_chain714.txt): over a gated site a far tile shows the terraces and
// no tree on a parcel. A PIN of what the M6-8 recipe switches already give the far view - no engine code.
// ============================================================================
TEST(FarTerrainMesherTest, AGatedSiteShowsItsTerracesAndNoParcelTrees) {
    const auto make = [](bool gates) {
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
        WorldRecipe r;   // SettlementMapLiveSiteTest's civRecipe
        r.version = 2; r.type = "Perlin"; r.seed = 20260816u;
        r.worldforge.enabled = true; r.worldforge.civ = true; r.worldforge.siteCount = 8; r.worldforge.regionRadius = 2048; r.worldforge.minSpacing = 400;
        r.worldforge.siteFloraGate = gates; r.worldforge.siteGroundGate = gates;
        g->applyRecipe(r);
        return g;
    };
    auto off = make(false), on = make(true);
    const WorldForgePlan* plan = on->worldForge();
    ASSERT_NE(plan, nullptr);
    ASSERT_GE(plan->sites().size(), 3u);
    const auto topAt = [](const std::vector<Quad>& quads, uint16_t skipTex, float lx, float lz) {
        float best = -1e30f;
        for (const Quad& q : quads)
            if (q.faceID == 4u && q.tex != skipTex && lx > q.minC(0) && lx < q.maxC(0) && lz > q.minC(2) && lz < q.maxC(2)) best = std::max(best, q.v[0].y);
        return best;
    };
    const uint16_t deckTex = fakeResolver("Wood", 4);
    for (const int step : {2, 4, 8}) {
        const int tileSize = FarTerrainMesher::kColumns * step;
        int treesOnParcelsOff = 0, treesOnParcelsOn = 0, treesOff = 0, treesOn = 0, exactCells = 0, mismatches = 0, offDiffers = 0, tiles = 0, shown = 0, treesInMaskOff = 0;
        std::set<std::string> offAll, onAll, offInMask;   // the sixth audit (S3): positions, not counts
        for (size_t si = 0; si < 3; ++si) {
            const WorldForgeSite& site = plan->sites()[si];
            const nlohmann::json mapJson = on->siteMapJson(site.id);
            ASSERT_TRUE(mapJson.is_object()) << "site " << site.id << " has no map from the generator";
            const Phyxel::Core::SettlementMap map = Phyxel::Core::SettlementMap::fromJson(mapJson);
            const auto onParcel = [&](float wx, float wz) {
                for (const auto& l : map.lots)
                    for (const Phyxel::Core::Rect& pr : {l.rect, l.parcelRect()})
                        if (wx >= map.originX + pr.x - 4 && wx < map.originX + pr.x + pr.w + 4 && wz >= map.originZ + pr.z - 4 && wz < map.originZ + pr.z + pr.d + 4) return true;
                return false;
            };
            // the fifth audit (W3): the WHOLE mask - parcels and rects (+4) and the way bands (ceil(width / 2) + 2)
            std::set<std::pair<int, int>> wayMask;
            for (const auto& w : map.ways) {
                const int rr = static_cast<int>(std::ceil(w.width * 0.5f)) + 2;
                for (size_t k = 0; k < w.nodes.size(); ++k) {
                    const Phyxel::Core::MapNode* a = map.node(w.nodes[k]); const Phyxel::Core::MapNode* bb = map.node(w.nodes[std::min(k + 1, w.nodes.size() - 1)]);
                    if (!a || !bb) continue;
                    const int steps = std::max(std::abs(bb->x - a->x), std::abs(bb->z - a->z));
                    for (int q = 0; q <= steps; ++q) {
                        const int cx = map.originX + a->x + (steps ? (bb->x - a->x) * q / steps : 0), cz = map.originZ + a->z + (steps ? (bb->z - a->z) * q / steps : 0);
                        for (int dz = -rr; dz <= rr; ++dz) for (int dx = -rr; dx <= rr; ++dx) wayMask.insert({cx + dx, cz + dz});
                    }
                }
            }
            const auto inMask = [&](float wx, float wz) { return onParcel(wx, wz) || wayMask.count({static_cast<int>(std::floor(wx)), static_cast<int>(std::floor(wz))}) != 0; };
            std::map<std::pair<int, int>, int> target;
            for (const auto& t : on->siteTerraceTargets(site.id)) target[{t.x, t.z}] = t.y;
            const int x0 = site.pos.x - site.width / 2, x1 = site.pos.x + site.width / 2, z0 = site.pos.y - site.depth / 2, z1 = site.pos.y + site.depth / 2;
            for (int kx = static_cast<int>(std::floor(float(x0) / tileSize)); kx <= static_cast<int>(std::floor(float(x1) / tileSize)); ++kx)
                for (int kz = static_cast<int>(std::floor(float(z0) / tileSize)); kz <= static_cast<int>(std::floor(float(z1) / tileSize)); ++kz) {
                    ++tiles;
                    FarTileKey key; key.ring = 0; key.x = kx; key.z = kz;
                    FarTerrainMesher mOff(std::make_unique<WorldGenerator>(*off), fakeResolver), mOn(std::make_unique<WorldGenerator>(*on), fakeResolver);
                    const FarTileMesh a = mOff.buildTile(key, step), b = mOn.buildTile(key, step);
                    for (const auto& t : a.trees) {
                        ++treesOff;
                        const float wx = kx * tileSize + t.localX, wz = kz * tileSize + t.localZ;
                        const std::string at = std::to_string(static_cast<int>(std::floor(wx))) + "," + std::to_string(static_cast<int>(std::floor(wz)));
                        offAll.insert(at);
                        if (onParcel(wx, wz)) ++treesOnParcelsOff;
                        if (inMask(wx, wz)) { ++treesInMaskOff; offInMask.insert(at); }
                    }
                    for (const auto& t : b.trees) onAll.insert(std::to_string(static_cast<int>(std::floor(kx * tileSize + t.localX))) + "," + std::to_string(static_cast<int>(std::floor(kz * tileSize + t.localZ))));
                    for (const auto& t : b.trees) { ++treesOn; if (onParcel(kx * tileSize + t.localX, kz * tileSize + t.localZ)) ++treesOnParcelsOn; }
                    const std::vector<Quad> qa = extractQuads(a), qb = extractQuads(b);
                    for (int j = 0; j < FarTerrainMesher::kColumns; ++j)
                        for (int i = 0; i < FarTerrainMesher::kColumns; ++i) {
                            // the cell's whole footprint as the mesher reads it: its columns, the far corner's, and (since
                            // WaterCore 65.3) the 1/8 m ground bound's footprint grown by one metre (dx/dz from -1), so a
                            // cell at a terrace's edge, whose bound rightly reads the lower ground beside it, is not counted
                            int level = INT_MIN; bool whole = true;
                            for (int dz = -1; dz <= step && whole; ++dz)
                                for (int dx = -1; dx <= step && whole; ++dx) {
                                    const auto it = target.find({kx * tileSize + i * step + dx, kz * tileSize + j * step + dz});
                                    if (it == target.end() || (level != INT_MIN && it->second != level)) whole = false; else level = it->second;
                                }
                            if (!whole) continue;
                            // and every one of them really AT that level in the gated world (a road or channel column is left as generated)
                            for (int dz = -1; dz <= step && whole; ++dz)
                                for (int dx = -1; dx <= step && whole; ++dx)
                                    if (on->sampleSurface(kx * tileSize + i * step + dx, kz * tileSize + j * step + dz).surfaceY != level) whole = false;
                            if (!whole) continue;
                            ++exactCells;
                            const float want = float(FarTerrainMesher::quantizeTop(level, step)) - FarTerrainMesher::kBelowSurfaceBias;
                            const float lx = (i + 0.5f) * step, lz = (j + 0.5f) * step;
                            const float got = topAt(qb, deckTex, lx, lz);
                            if (std::abs(got - want) > 0.011f) {
                                ++mismatches;
                                if (shown++ < 4) std::printf("[ M7-I3 ]   step %d site %d cell (%d,%d): the tile's top %.2f, the terrace's %.2f (level %d)\n", step, site.id, kx * tileSize + i * step, kz * tileSize + j * step, got, want, level);
                            }
                            if (std::abs(topAt(qa, deckTex, lx, lz) - want) > 0.011f) ++offDiffers;
                        }
                }
        }
        std::printf("[ M7-I3 ] step %d: %d tiles over 3 sites; trees %d with the gates off (%d on a parcel), %d with them on (%d on a parcel); cells wholly on one terrace level %d, the gated tile's top off it at %d, the ungated tile's at %d\n",
                    step, tiles, treesOff, treesOnParcelsOff, treesOn, treesOnParcelsOn, exactCells, mismatches, offDiffers);
        EXPECT_GT(treesOnParcelsOff, 0) << "CONTROL step " << step << ": with the gates off no far tree stands on a parcel - the defect is not reproduced, the test reads nothing";
        EXPECT_EQ(treesOnParcelsOn, 0) << "step " << step << ": far trees on a parcel of a gated site";
        std::printf("[ M7-I3 ]   step %d: the gates remove %d trees; trees inside the whole mask (parcels, rects, way bands) with the gates off: %d\n", step, treesOff - treesOn, treesInMaskOff);
        EXPECT_EQ(treesOff - treesOn, treesInMaskOff) << "step " << step << ": the gates removed trees that are not inside their mask, or left some that are";
        std::set<std::string> removed;
        for (const auto& at : offAll) if (!onAll.count(at)) removed.insert(at);
        std::printf("[ M7-I3 ]   step %d: as SETS of positions - removed %zu, inside the mask with the gates off %zu, equal: %d; trees with the gates on that were not there with them off: %zu\n",
                    step, removed.size(), offInMask.size(), (removed == offInMask) ? 1 : 0, [&] { size_t n = 0; for (const auto& at : onAll) if (!offAll.count(at)) ++n; return n; }());
        EXPECT_TRUE(removed == offInMask) << "step " << step << ": the SET of trees the gates remove is not the set inside the mask";
        EXPECT_EQ(mismatches, 0) << "step " << step << ": a far cell wholly on a terrace is not at the terrace's level";
        if (step == 2) {
            EXPECT_GT(exactCells, 0) << "no cell lies wholly on a terrace at step 2 - the terrace half reads nothing";
            EXPECT_GT(offDiffers, 0) << "CONTROL: the ungated tile is at the terrace's level everywhere too - the gate shows nothing here";
        }
    }
    // away from every site: one tile, vertex for vertex
    {
        const WorldForgeSite& site = plan->sites()[0];
        const int step = 4, tileSize = FarTerrainMesher::kColumns * step;
        FarTileKey key; key.ring = 0; key.x = static_cast<int>(std::floor(float(site.pos.x + 4096) / tileSize)); key.z = static_cast<int>(std::floor(float(site.pos.y + 4096) / tileSize));
        FarTerrainMesher mOff(std::make_unique<WorldGenerator>(*off), fakeResolver), mOn(std::make_unique<WorldGenerator>(*on), fakeResolver);
        const FarTileMesh a = mOff.buildTile(key, step), b = mOn.buildTile(key, step);
        bool same = a.vertices.size() == b.vertices.size() && a.trees.size() == b.trees.size();
        for (size_t i = 0; same && i < a.vertices.size(); ++i) same = a.vertices[i].pos == b.vertices[i].pos && a.vertices[i].packed == b.vertices[i].packed;
        std::printf("[ M7-I3 ] a tile 4096 u from site %d: %zu vertices, %zu trees; identical with the gates on: %d\n", site.id, a.vertices.size(), a.trees.size(), same ? 1 : 0);
        EXPECT_TRUE(same) << "the gates changed a far tile away from every site";
    }
}

// ============================================================================
// M7-I5 (docs/evidence/worldforge_v2/m3c_chains/pm_chain717.txt): a tile records its build time by phase. The printed
// figures are a LAB report (headless, one thread, no engine) - they do not close the plan's perf gate.
// ============================================================================
TEST(FarTerrainMesherTest, ATilesBuildTimeIsRecorded) {
    struct World { const char* name; std::unique_ptr<WorldGenerator> gen; };
    std::vector<World> worlds;
    worlds.push_back({"version 1 (per-column noise)", makeGen()});
    {
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
        WorldRecipe r; r.version = 2; r.type = "Perlin"; r.seed = 20260816u;
        g->applyRecipe(r);
        worlds.push_back({"version 2 (the sheet)", std::move(g)});
    }
    for (const World& w : worlds)
        for (const int step : {2, 4, 8, 16}) {
            FarTileKey key; key.ring = 0; key.x = 3; key.z = -2;
            FarTerrainMesher mesher(std::make_unique<WorldGenerator>(*w.gen), fakeResolver);
            const FarTileMesh warm = mesher.buildTile(key, step);   // the first build pays one-off caches; the second is reported
            const FarTileMesh m = mesher.buildTile(key, step);
            std::printf("[ M7-I5 ] %s, step %d: %.1f ms (samples %.1f, mesh %.1f, flora %.1f); %zu vertices, %zu trees; the first build of this tile %.1f ms\n",
                        w.name, step, m.buildUs / 1000.0, m.sampleUs / 1000.0, m.meshUs / 1000.0, m.floraUs / 1000.0, m.vertices.size(), m.trees.size(), warm.buildUs / 1000.0);
            EXPECT_GT(m.buildUs, 0u) << "no build time recorded";
            EXPECT_GT(m.sampleUs, 0u);
            EXPECT_GT(m.meshUs, 0u);
            const uint64_t parts = m.sampleUs + m.meshUs + m.floraUs;
            EXPECT_LE(parts, m.buildUs + m.buildUs / 20 + 50) << "the parts exceed the total";
            EXPECT_GE(parts + m.buildUs / 20 + 50, m.buildUs) << "the parts do not account for the total";
        }
}

// ============================================================================
// M7-I1 (docs/evidence/worldforge_v2/m3c_chains/pm_chain719.txt): how far below the ground a far tile reads, per ring
// step - a characterization against the COLUMN SAMPLER (not chunk meshes). The number is the deliverable.
// ============================================================================
TEST(FarTerrainMesherTest, HowLowAFarTileReads) {
    struct World { const char* name; std::unique_ptr<WorldGenerator> gen; };
    std::vector<World> worlds;
    worlds.push_back({"version 1", makeGen()});
    {
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
        WorldRecipe r; r.version = 2; r.type = "Perlin"; r.seed = 20260816u;
        g->applyRecipe(r);
        worlds.push_back({"version 2", std::move(g)});
    }
    for (World& w : worlds)
        for (const int step : {2, 4, 8, 16}) {
            const int tileSize = FarTerrainMesher::kColumns * step;
            FarTileKey key; key.ring = 0; key.x = 3; key.z = -2;
            FarTerrainMesher mesher(std::make_unique<WorldGenerator>(*w.gen), fakeResolver);
            const FarTileMesh mesh = mesher.buildTile(key, step);
            const std::vector<Quad> quads = extractQuads(mesh);
            // the tile's top per cell, from its top quads (a quad covers whole cells)
            std::vector<float> top(size_t(N) * N, -1e30f);
            for (const Quad& q : quads) {
                if (q.faceID != 4u) continue;
                for (int j = int(std::lround(q.minC(2) / step)); j < int(std::lround(q.maxC(2) / step)); ++j)
                    for (int i = int(std::lround(q.minC(0) / step)); i < int(std::lround(q.maxC(0) / step)); ++i)
                        if (i >= 0 && j >= 0 && i < N && j < N) top[size_t(i) + size_t(j) * N] = std::max(top[size_t(i) + size_t(j) * N], q.v[0].y + FarTerrainMesher::kBelowSurfaceBias);
            }
            double sumMean = 0.0, sumHigh = 0.0, sumRelief = 0.0; float worst = 0.0f; int cells = 0, aboveLowest = 0, uncovered = 0;
            // every 4th cell on BOTH axes at the coarse steps (one cell in sixteen) keeps the run short (a full step-16 tile is 1M samples)
            const int stride = step >= 8 ? 4 : 1;
            for (int j = 0; j < N; j += stride)
                for (int i = 0; i < N; i += stride) {
                    const float t = top[size_t(i) + size_t(j) * N];
                    if (t < -1e29f) { ++uncovered; continue; }
                    int lo = INT_MAX, hi = INT_MIN; long sum = 0; int n = 0;
                    for (int dz = 0; dz < step; ++dz)
                        for (int dx = 0; dx < step; ++dx) {
                            const int y = w.gen->sampleSurface(key.x * tileSize + i * step + dx, key.z * tileSize + j * step + dz).surfaceY + 1;
                            lo = std::min(lo, y); hi = std::max(hi, y); sum += y; ++n;
                        }
                    ++cells;
                    sumMean += double(sum) / n - t; sumHigh += hi - t; sumRelief += hi - lo;
                    worst = std::max(worst, float(hi) - t);
                    if (t > float(lo) + 1e-3f) ++aboveLowest;
                }
            std::printf("[ M7-I1 ] %s, step %d: %d cells; the tile's top is below the cell's MEAN ground by %.2f cubes on average, below its HIGHEST column by %.2f (worst %.0f); relief inside a cell %.2f on average; cells whose top is above their lowest column %d; cells with no top quad %d%s",
                        w.name, step, cells, cells ? sumMean / cells : 0.0, cells ? sumHigh / cells : 0.0, worst, cells ? sumRelief / cells : 0.0, aboveLowest, uncovered, "\n");
            EXPECT_GT(cells, 0);
            EXPECT_EQ(uncovered, 0) << "a cell with no top quad";
            EXPECT_GE(sumMean, 0.0) << "the tile stands above the ground's mean";
            if (step <= 4) EXPECT_EQ(aboveLowest, 0) << "step " << step << ": a cell above its lowest column (the exact scan's rings)";
        }
}

// ============================================================================
// O65 (docs/evidence/worldforge_v2/m3c_chains/pm_chain720.txt): the flora plan filtered BEFORE the column samples is
// the same plan, and a far tile's trees are the same trees.
// ============================================================================
TEST(FarTerrainMesherTest, ThePreFilteredFloraPlanIsTheSamePlan) {
    struct World { const char* name; std::unique_ptr<WorldGenerator> gen; };
    std::vector<World> worlds;
    worlds.push_back({"version 1", makeGen()});
    {
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
        WorldRecipe r; r.version = 2; r.type = "Perlin"; r.seed = 20260816u;
        g->applyRecipe(r);
        worlds.push_back({"version 2", std::move(g)});
    }
    {   // the sixth audit (S4): a GATED world - the flora gate's site bake is on the plan's path here
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
        WorldRecipe r; r.version = 2; r.type = "Perlin"; r.seed = 20260816u;
        r.worldforge.enabled = true; r.worldforge.civ = true; r.worldforge.siteCount = 8; r.worldforge.regionRadius = 2048; r.worldforge.minSpacing = 400;
        r.worldforge.siteFloraGate = true;
        g->applyRecipe(r);
        worlds.push_back({"gated (the flora gate on)", std::move(g)});
    }
    const auto keepThird = [](int wx, int wz) { return ((static_cast<uint32_t>(wx) * 73856093u) ^ (static_cast<uint32_t>(wz) * 19349663u)) % 10u < 3u; };
    for (World& w : worlds) {
        // the generator's two entries on one box
        int x0 = 384, z0 = -1024;
        if (const WorldForgePlan* plan = w.gen->worldForge()) if (!plan->sites().empty()) { x0 = plan->sites()[0].pos.x - 256; z0 = plan->sites()[0].pos.y - 256; }   // the box over a site
        const int x1 = x0 + 511, z1 = z0 + 511;
        const auto all = w.gen->planFlora(x0, z0, x1, z1, 0);
        const auto pre = w.gen->planFlora(x0, z0, x1, z1, 0, keepThird);
        std::vector<std::string> want, got;
        for (const auto& p : all) if (keepThird(p.worldX, p.worldZ)) want.push_back(p.templateName + "@" + std::to_string(p.worldX) + "," + std::to_string(p.surfaceY) + "," + std::to_string(p.worldZ));
        for (const auto& p : pre) got.push_back(p.templateName + "@" + std::to_string(p.worldX) + "," + std::to_string(p.surfaceY) + "," + std::to_string(p.worldZ));
        std::printf("[ O65 ] %s: the plan of a 512 x 512 box - %zu plants; kept by the predicate afterwards %zu; asked with the predicate %zu; the same list in the same order: %d\n",
                    w.name, all.size(), want.size(), got.size(), (want == got) ? 1 : 0);
        if (std::string(w.name) == "version 1") {
            // Merge with main (TreeSystemPlan phase 6, 2026-12-08): pool-v1 is deleted and a generator with no flora recipe
            // applied plants NOTHING (WorldGenerator::floraCellLayer: !m_floraForgeV2). This arm can no longer compare a
            // plan; it states that, and the comparison runs on "version 2" (forge-v2 via the recipe) and on the gated world.
            EXPECT_EQ(all.size(), 0u) << "a bare (no-recipe) generator planted flora - pool-v1 is back? re-enable this arm";
            EXPECT_EQ(pre.size(), 0u);
            continue;
        }
        EXPECT_GT(all.size(), want.size()) << "the predicate drops nothing - the test reads nothing";
        EXPECT_GT(want.size(), 0u);
        EXPECT_TRUE(want == got) << "the pre-filtered plan is not the plan filtered afterwards";
        // a far tile's trees, thinned before and after
        const WorldForgePlan* wplan = w.gen->worldForge();
        const bool gated = wplan && !wplan->sites().empty() && wplan->params().siteFloraGate;
        if (gated) {   // the seventh audit (S4): the gate must be SEEN to act on the tile compared - the step-2 tile over site 0 against an ungated twin
            const int tileSize2 = FarTerrainMesher::kColumns * 2;
            FarTileKey sk; sk.ring = 0; sk.x = static_cast<int>(std::floor(float(wplan->sites()[0].pos.x) / tileSize2)); sk.z = static_cast<int>(std::floor(float(wplan->sites()[0].pos.y) / tileSize2));
            auto twin = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
            { WorldRecipe r; r.version = 2; r.type = "Perlin"; r.seed = 20260816u; r.worldforge.enabled = true; r.worldforge.civ = true; r.worldforge.siteCount = 8; r.worldforge.regionRadius = 2048; r.worldforge.minSpacing = 400; twin->applyRecipe(r); }
            FarTerrainMesher gm(std::make_unique<WorldGenerator>(*w.gen), fakeResolver), um(std::move(twin), fakeResolver);
            const size_t gatedTrees = gm.buildTile(sk, 2).trees.size(), ungatedTrees = um.buildTile(sk, 2).trees.size();
            std::printf("[ O65 ] %s: the step-2 tile over site 0 - %zu trees with the gate, %zu without it\n", w.name, gatedTrees, ungatedTrees);
            EXPECT_LT(gatedTrees, ungatedTrees) << "the gate removed no tree on the tile over the site - this arm exercises nothing";
        }
        for (const int step : {4, 8}) {
            FarTileKey key; key.ring = 0; key.x = 3; key.z = -2;
            if (gated) {   // the tile over the site, not an unrelated one
                const int ts = FarTerrainMesher::kColumns * step;
                key.x = static_cast<int>(std::floor(float(wplan->sites()[0].pos.x) / ts)); key.z = static_cast<int>(std::floor(float(wplan->sites()[0].pos.y) / ts));
            }
            FarTerrainMesher before(std::make_unique<WorldGenerator>(*w.gen), fakeResolver), after(std::make_unique<WorldGenerator>(*w.gen), fakeResolver);
            after.setFloraPreFilter(false);
            const FarTileMesh a = before.buildTile(key, step), b = after.buildTile(key, step);
            bool same = a.trees.size() == b.trees.size();
            for (size_t i = 0; same && i < a.trees.size(); ++i)
                same = a.trees[i].localX == b.trees[i].localX && a.trees[i].localZ == b.trees[i].localZ && a.trees[i].worldY == b.trees[i].worldY && a.trees[i].packed == b.trees[i].packed;
            std::printf("[ O65 ] %s, step %d: trees %zu thinned before the samples, %zu thinned after; identical %d; the flora phase %.1f ms before, %.1f ms after\n",
                        w.name, step, a.trees.size(), b.trees.size(), same ? 1 : 0, a.floraUs / 1000.0, b.floraUs / 1000.0);
            EXPECT_TRUE(same) << "step " << step << ": the tile's trees changed";
        }
    }
}

// ============================================================================
// M7-I4 (docs/evidence/worldforge_v2/m3c_chains/pm_chain727.txt): massing boxes are drawn whole across tiles - the top
// area is the footprint's, the wall area the perimeter times the height, wherever the tile edges fall.
// ============================================================================
TEST(FarTerrainMesherTest, MassingBoxesAreDrawnWholeAcrossTiles) {
    for (const int step : {2, 8}) {
        const int tileSize = FarTerrainMesher::kColumns * step;
        // inside tile (0,0); across the x edge between tiles (0,0) and (1,0); across the corner of four tiles
        std::vector<FarMassBox> boxes(5);
        boxes[0].min = {20, 40, 30};                       boxes[0].max = {31, 46, 37};
        boxes[1].min = {tileSize - 5, 50, 60};             boxes[1].max = {tileSize + 6, 58, 67};
        boxes[2].min = {tileSize - 4, 30, tileSize - 3};   boxes[2].max = {tileSize + 3, 35, tileSize + 6};
        boxes[1].material = "Bricks";
        // the seventh audit: a box whose +X side lies EXACTLY on a tile edge, and one at NEGATIVE coordinates across x = 0 and z = 0
        boxes[3].min = {tileSize - 10, 20, 100};           boxes[3].max = {tileSize - 1, 25, 107};
        boxes[4].min = {-6, 30, -5};                       boxes[4].max = {5, 36, 4};
        std::vector<float> topArea(5, 0.0f), wallArea(5, 0.0f);
        int quads = 0, outside = 0, terrainDiffers = 0, emptyWithoutBoxes = 0;
        for (int kz = -1; kz <= 1; ++kz)
            for (int kx = -1; kx <= 1; ++kx) {
                FarTileKey key; key.ring = 0; key.x = kx; key.z = kz;
                FarTerrainMesher with(makeGen(), fakeResolver), without(makeGen(), fakeResolver);
                with.setMassingBoxes(boxes);
                const FarTileMesh a = with.buildTile(key, step), b = without.buildTile(key, step);
                if (!b.massVertices.empty()) ++emptyWithoutBoxes;
                if (a.vertices.size() != b.vertices.size()) ++terrainDiffers;
                else for (size_t i = 0; i < a.vertices.size(); ++i) if (!(a.vertices[i].pos == b.vertices[i].pos) || a.vertices[i].packed != b.vertices[i].packed) { ++terrainDiffers; break; }
                for (size_t q = 0; q * 4 < a.massVertices.size(); ++q) {
                    ++quads;
                    glm::vec3 lo(1e30f), hi(-1e30f);
                    for (int c = 0; c < 4; ++c) { lo = glm::min(lo, a.massVertices[q * 4 + c].pos); hi = glm::max(hi, a.massVertices[q * 4 + c].pos); }
                    const glm::vec3 v0 = a.massVertices[q * 4].pos, v1 = a.massVertices[q * 4 + 1].pos, v2 = a.massVertices[q * 4 + 2].pos, v3 = a.massVertices[q * 4 + 3].pos;
                    const float area = glm::length(glm::cross(v2 - v0, v3 - v1)) * 0.5f;
                    const bool isTop = farVertexFaceID(a.massVertices[q * 4].packed) == 4u;
                    // which box: the one whose world extent holds the quad (x, z world = tile origin + local)
                    int owner = -1;
                    for (int bi = 0; bi < 5; ++bi) {
                        const FarMassBox& bx = boxes[bi];
                        const float wx0 = kx * tileSize + lo.x, wx1 = kx * tileSize + hi.x, wz0 = kz * tileSize + lo.z, wz1 = kz * tileSize + hi.z;
                        if (wx0 >= bx.min.x - 1e-3f && wx1 <= bx.max.x + 1 + 1e-3f && wz0 >= bx.min.z - 1e-3f && wz1 <= bx.max.z + 1 + 1e-3f &&
                            lo.y + FarTerrainMesher::kBelowSurfaceBias >= bx.min.y - 1e-3f && hi.y + FarTerrainMesher::kBelowSurfaceBias <= bx.max.y + 1 + 1e-3f) { owner = bi; break; }
                    }
                    if (owner < 0) { ++outside; continue; }
                    (isTop ? topArea : wallArea)[owner] += area;
                }
            }
        for (int bi = 0; bi < 5; ++bi) {
            const glm::ivec3 size = boxes[bi].max - boxes[bi].min + glm::ivec3(1);
            const float wantTop = float(size.x * size.z), wantWall = float(2 * (size.x + size.z) * size.y);
            std::printf("[ M7-I4 ] step %d, box %d (%d x %d x %d): top area %.1f (the footprint %.1f), wall area %.1f (the perimeter x the height %.1f)\n",
                        step, bi, size.x, size.y, size.z, topArea[bi], wantTop, wallArea[bi], wantWall);
            EXPECT_FLOAT_EQ(topArea[bi], wantTop) << "step " << step << " box " << bi;
            EXPECT_FLOAT_EQ(wallArea[bi], wantWall) << "step " << step << " box " << bi;
        }
        std::printf("[ M7-I4 ] step %d: %d massing quads for 5 boxes over 9 tiles; quads outside every box %d; tiles whose TERRAIN differs with boxes set %d; tiles with massing when no box is set %d\n",
                    step, quads, outside, terrainDiffers, emptyWithoutBoxes);
        EXPECT_GT(quads, 0) << "0 massing quads for 3 boxes";
        EXPECT_EQ(outside, 0);
        EXPECT_EQ(terrainDiffers, 0) << "the massing changed the terrain section";
        EXPECT_EQ(emptyWithoutBoxes, 0);
    }
}
