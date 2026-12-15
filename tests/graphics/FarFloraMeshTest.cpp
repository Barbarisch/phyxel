// docs/TreeSystemPlan.md §3.6 (phase 2d.2): the far mesh library per (species, bucket), scaled per instance.
//
// Shape match is measured as SIDE-SILHOUETTE overlap (IoU on an XY raster, 0.25 m pixels) between a forge-v2 tree's
// near stamp (its real voxels) and what the far tier draws for it at the handoff (chain level 1, the finest level the
// mesh tier draws: kTreeMeshLevelDist starts at level 1), for 20 trees of seed 7:
//   NEW  -- the species' bucket mesh (normalized), scaled by the instance's own height / canopyR (farFloraSize);
//   OLD  -- before 2d.2: the far row's family TEMPLATE mesh, unscaled (what a forge oak drew whatever its age) -- the red;
//   POOL -- the pool-v1 baseline: a template's own stamp against its own far mesh (the same object at two resolutions).
// Plus: every bucket mesh is normalized (its height and crown are ~1 at the representative's own envelope).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/MaterialRegistry.h"
#include "core/ObjectTemplateManager.h"
#include "core/PlacedObjectManager.h"
#include "core/TemplateLodChain.h"
#include "core/VoxelTemplate.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "graphics/FarFloraBuckets.h"
#include "graphics/FarTerrainMesher.h"
#include "graphics/TreeLodMeshRegistry.h"
#include "graphics/TreeSpeciesTable.h"

using namespace Phyxel;
using namespace Phyxel::Graphics;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootMesh() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}

constexpr double kPx = 0.25;   // metres per silhouette pixel
using Sil = std::set<std::pair<int, int>>;

void fillRect(Sil& s, double x0, double y0, double x1, double y1) {
    for (int ix = int(std::floor(x0 / kPx)); ix <= int(std::floor(x1 / kPx)); ++ix)
        for (int iy = int(std::floor(y0 / kPx)); iy <= int(std::floor(y1 / kPx)); ++iy) {
            const double cx = (ix + 0.5) * kPx, cy = (iy + 0.5) * kPx;
            if (cx >= x0 && cx < x1 && cy >= y0 && cy < y1) s.insert({ix, iy});
        }
}
/// The XY silhouette of a closed axis-aligned voxel mesh = the union of its +-Z faces' projections.
Sil meshSil(const TreeLodMeshRegistry::CpuMesh& m, glm::vec3 scale) {
    Sil s;
    for (size_t q = 0; q + 3 < m.vertices.size(); q += 4) {
        const uint32_t face = (m.vertices[q].packed >> 16) & 0x7u;
        if (face > 1) continue;
        double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (size_t k = 0; k < 4; ++k) {
            const glm::vec3 p = m.vertices[q + k].pos * scale;
            x0 = std::min(x0, double(p.x)); x1 = std::max(x1, double(p.x));
            y0 = std::min(y0, double(p.y)); y1 = std::max(y1, double(p.y));
        }
        fillRect(s, x0, y0, x1, y1);
    }
    return s;
}
Sil plantSil(const ForgedPlant& p) {   // cell c spans [c/8, (c+1)/8) m from the instance origin
    Sil s;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z)
                if (p.mat[p.idx({x, y, z})]) {
                    const glm::ivec3 c = glm::ivec3(x, y, z) + p.origin;
                    fillRect(s, c.x / 8.0, c.y / 8.0, (c.x + 1) / 8.0, (c.y + 1) / 8.0);
                }
    return s;
}
Sil templateSil(const VoxelTemplate& t) {   // the near stamp of a pool template, at its far anchor
    const glm::vec3 a = TreeLodMeshRegistry::stampAnchorFor(t);
    Sil s;
    for (const auto& c : t.cubes) fillRect(s, c.relativePos.x + a.x, c.relativePos.y, c.relativePos.x + 1 + a.x, c.relativePos.y + 1);
    for (const auto& c : t.subcubes) {
        const glm::vec3 p = glm::vec3(c.parentRelativePos) + glm::vec3(c.subcubePos) / 3.0f;
        fillRect(s, p.x + a.x, p.y, p.x + 1.0 / 3 + a.x, p.y + 1.0 / 3);
    }
    for (const auto& c : t.microcubes) {
        const glm::vec3 p = glm::vec3(c.parentRelativePos) + glm::vec3(c.subcubePos) / 3.0f + glm::vec3(c.microcubePos) / 9.0f;
        fillRect(s, p.x + a.x, p.y, p.x + 1.0 / 9 + a.x, p.y + 1.0 / 9);
    }
    return s;
}
double iou(const Sil& a, const Sil& b) {
    size_t inter = 0;
    for (const auto& k : a) inter += b.count(k);
    const size_t uni = a.size() + b.size() - inter;
    return uni ? double(inter) / double(uni) : 0.0;
}
double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
const FarMaterialResolver kTex = [](const std::string&, int) -> uint16_t { return 0; };
/// the material table, as every engine host has it (the LOD chain's trunk rescue reads plant categories from it)
bool loadMaterials(const std::string& root) {
    return Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json");
}
}  // namespace

TEST(FarFloraMesh, BucketMeshesAreNormalized) {
    const std::string root = repoRootMesh();
    ASSERT_FALSE(root.empty());
    ASSERT_TRUE(loadMaterials(root));
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(root + "/resources/tree_growth.json"));
    int checked = 0;
    for (const char* id : {"oak", "spruce", "coconut_palm", "saguaro", "birch"}) {
        const FloraSpecies* s = t.find(id);
        ASSERT_NE(s, nullptr) << id;
        for (int b = 1; b <= kFloraFarBuckets; ++b) {
            // a bucket whose representative is under the far cut is never drawn (farFloraSize gives no instance)
            if (heightAt(*s, floraFarBucketRef(*s, b).age) < kFarFloraMinHeightM) continue;
            // a collapsing succulent (decay >= 4: the dead buckets) has no far instance (farFloraSize)
            if (s->form == GrowthForm::Succulent && b >= 5) continue;
            const auto levels = TreeLodMeshRegistry::buildFloraBucketMeshes(*s, b, kTex);
            const auto& m = levels[1];
            if (m.vertices.empty()) continue;   // a bucket that draws nothing (e.g. a seedling cactus) stays on cards
            ++checked;
            float top = 0, crown = 0;
            for (const auto& v : m.vertices) {
                top = std::max(top, v.pos.y);
                crown = std::max(crown, std::hypot(v.pos.x, v.pos.z));
            }
            // the representative's own voxels over its species envelope: ~1 (the forge scatters around the envelope;
            // dead-bare has lost its leaves, so its crown can be well under 1)
            EXPECT_GT(top, 0.6f) << id << " bucket " << b;
            EXPECT_LT(top, 1.5f) << id << " bucket " << b;
            EXPECT_LT(crown, 2.0f) << id << " bucket " << b;
        }
    }
    EXPECT_GE(checked, 18);
}

TEST(FarFloraMesh, SilhouetteMatchesTheNearStampBetterThanTheTemplate) {
    const std::string root = repoRootMesh();
    ASSERT_FALSE(root.empty());
    ASSERT_TRUE(loadMaterials(root));
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const FloraSpeciesTable* table = gen.floraSpecies();
    ASSERT_NE(table, nullptr);
    ObjectTemplateManager mgr(nullptr);
    size_t nRows = 0;
    const TreeSpecies* rows = treeSpeciesTable(nRows);

    std::map<std::string, int> perSpecies;
    std::vector<double> newIou, oldIou, poolIou;
    std::map<std::string, std::array<TreeLodMeshRegistry::CpuMesh, Core::TemplateLodChain::kLevelCount>> bucketCache;
    std::string log;
    for (const glm::ivec2 tile : {glm::ivec2(256, 0), glm::ivec2(896, 512), glm::ivec2(-768, 1152), glm::ivec2(1536, -384),
                                  glm::ivec2(-2560, -1792), glm::ivec2(3200, 2304)}) {
        for (const auto& p : gen.planFlora(tile.x, tile.y, tile.x + 127, tile.y + 127, 0)) {
            if (newIou.size() >= 20) break;
            if (!p.forge) continue;
            FarFloraSize fs;
            if (!farFloraSize(*table, gen.floraRegrowth(), p, fs)) continue;
            const std::string tpl = rows[size_t(fs.row)].meshTemplate;
            if (tpl.empty() || perSpecies[p.species] >= 3) continue;
            if (!mgr.getTemplate(tpl) && !mgr.loadTemplate(root + "/resources/templates/nature/" + tpl + ".voxel", tpl)) continue;
            const VoxelTemplate* vt = mgr.getTemplate(tpl);
            if (!vt) continue;
            // the near stamp (the stamp's life state)
            const FloraSpecies* sp = table->find(p.species);
            PlantClock clock;
            clock.cellSeed = p.cellSeed;
            clock.age0 = p.age0;
            clock.regrowth = gen.floraRegrowth();
            const PlantLife life = plantLifeAt(*sp, clock, 0.0);
            PlantRequest r;
            r.species = sp; r.seed = life.seed; r.age = life.age; r.decayStage = life.decayStage; r.leafMatOverride = p.leafMat;
            const ForgedPlant plant = floraPlant(r);
            if (!plant.cells) continue;
            const Sil nearS = plantSil(plant);
            // NEW: the bucket mesh, scaled by the instance
            const std::string bk = p.species + "#" + std::to_string(fs.bucket);
            if (!bucketCache.count(bk)) bucketCache[bk] = TreeLodMeshRegistry::buildFloraBucketMeshes(*sp, fs.bucket, kTex);
            const Sil newS = meshSil(bucketCache[bk][1], glm::vec3(float(fs.crownM), float(fs.heightM), float(fs.crownM)));
            // OLD: the family template mesh, unscaled, at its stamp anchor
            const auto chain = Core::TemplateLodChain::build(*vt);
            const auto oldMesh = TreeLodMeshRegistry::buildLevelMesh(chain[1], kTex, TreeLodMeshRegistry::stampAnchorFor(*vt));
            const Sil oldS = meshSil(oldMesh, glm::vec3(1.0f));
            newIou.push_back(iou(nearS, newS));
            oldIou.push_back(iou(nearS, oldS));
            ++perSpecies[p.species];
            char line[200];
            std::snprintf(line, sizeof line, "%s age %.0f decay %d bucket %d: new %.2f old %.2f; ", p.species.c_str(),
                          life.age, life.decayStage, fs.bucket, newIou.back(), oldIou.back());
            log += line;
            // POOL baseline: this template's own stamp vs its own far mesh (once per template)
            if (perSpecies[p.species] == 1) poolIou.push_back(iou(templateSil(*vt), oldS));
        }
    }
    std::printf("[far mesh] %zu trees: %s\n", newIou.size(), log.c_str());
    std::printf("[far mesh] silhouette IoU median: NEW %.3f, OLD (template, unscaled) %.3f, POOL-v1 baseline %.3f (%zu templates)\n",
                median(newIou), median(oldIou), median(poolIou), poolIou.size());
    ASSERT_GE(newIou.size(), 20u) << "20 forge trees with a template family";
    // PREDICTION (written before the run): the per-plant scaled bucket mesh beats the unscaled template by >= 0.15 IoU
    // at the median, and reaches >= 0.5 (a different individual of the same species at the same envelope).
    EXPECT_GE(median(newIou), median(oldIou) + 0.15);
    EXPECT_GE(median(newIou), 0.5);
}
