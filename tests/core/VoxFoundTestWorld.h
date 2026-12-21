#pragma once
// PORT(voxfound) -- the rehearsal merge's shared headless test world (tests only; nothing in the engine uses it).
//
// WHY IT EXISTS: main's surviving headless rig, Testing::CubeWorldReads (CubeWorldReads.h), routes ChunkManager's READS
// to hand-filled whole cubes and carries no material names, no generated terrain and no write path. The WorldForge /
// settlement tests need a ChunkManager whose voxfound hooks are ALL live over a GENERATED region: reads, the batched
// write (voxFoundWrite), the whole-cube clear (voxFoundClearBoxes), the tree-cell read and the material-name read.
// Main has no such headless fixture (in the editor these hooks are set by VoxFoundWorld's world_switch, which needs the
// editor's Application). This one stands them on main's PUBLIC store class, Core::VoxFound::WorldStore:
//   terrain (+ flora)  WorldStore::fromRegion  (forEachRegionChunk - the generation path the switched world uses)
//   reads              a WorldReads over the store's chunks (ChunkManager::setVoxFoundReads)
//   writes             WorldStore::paint       (setVoxFoundWrite)
//   whole-cube clears  WorldStore::fillBox air (setVoxFoundClearBoxes)
//   tree cell          a Leaf* / Log* voxel in the cube's block (VoxFoundWorld's rule, setVoxFoundTreeCell)
//   material name      WorldStore::materialAt  (setVoxFoundMaterialAt)
//
// WHERE IT DIFFERS FROM THE EDITOR'S VoxFoundWorld (stated, not hidden):
//   - no RegionEdit, no edit history / undo, no mesh, no physics occupancy, no streaming: the region is whatever
//     generate() was asked for and it never changes shape;
//   - a write or clear that lands in a chunk the store does not have (or one a test has HIDDEN, see hideChunk) is
//     REFUSED and counted (droppedOutside, absentWrites); the old chunk manager created a chunk on such a write;
//   - an unknown material name is added to the palette (WorldStore::materialId); the editor writes it as air + a warning;
//   - BUILDINGS (the 33rd audit: one building path). wireSink(deps) gives a build the editor's shell SINK
//     (StructureBuildService::Deps::canvasSink + canvasFurnish, and for a settlement canvasBuilt): the SAME placer the
//     editor's VoxFoundWorld::voxFoundPlaceCanvas calls (Core::VoxFound::placeCanvas, core/voxfound/CanvasPlacer.h) over
//     this store through canvasHost(), with a structure registry (structures), a minimal light store (lights) and the
//     residency question of the chunk manager this world is installed on. What is the HOST's and differs: the paint is
//     WorldStore::paint (no undo history, no mesh / occupancy / LOD bookkeeping), a cell in a chunk that is not
//     resident is dropped and counted (the editor: clipped outside its region box), and any material name is taken.
//     WITHOUT wireSink a build goes the old way: StructureGenerator's placements, ninths bridged to eighths by
//     PlacementToVoxels through the write hook (the legacy path; no seat, no registry).

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include <functional>

#include <nlohmann/json.hpp>

#include "core/ChunkManager.h"
#include "core/MicroCanvas.h"
#include "core/PlacedObjectManager.h"
#include "core/SettlementBuildService.h"
#include "core/StructureBuildService.h"
#include "core/WorldGenerator.h"
#include "core/voxfound/CanvasPlacer.h"
#include "core/voxfound/SiteSnapshot.h"
#include "core/voxfound/WorldReads.h"
#include "core/voxfound/WorldStore.h"

namespace Phyxel::Testing {

class VoxFoundTestWorld {
public:
    static int fdiv(int a, int n) { return a >= 0 ? a / n : -((-a + n - 1) / n); }
    static glm::ivec3 fdiv(const glm::ivec3& a, int n) { return {fdiv(a.x, n), fdiv(a.y, n), fdiv(a.z, n)}; }

    Core::VoxFound::WorldStore store;
    long long droppedOutside = 0;   // voxels written / cleared into a chunk the store does not have
    long long voxelsWritten = 0;    // voxels the write hook changed
    long long voxelsCleared = 0;    // voxels the clear hook changed
    /// The engine chunks a write or a clear changed since the last clearTouched() (the rig's stand-in for the old
    /// model's per-chunk "dirty" flag - a statement about THIS rig's hooks, not about main's save path).
    std::set<std::tuple<int, int, int>> touchedChunks;
    void clearTouched() { touchedChunks.clear(); }

    /// Generated terrain (+ flora from floraDir, the 1/8 m template library) for engine chunks [lo, hi].
    bool generate(WorldGenerator& gen, const glm::ivec3& chunkLo, const glm::ivec3& chunkHi, const std::string* floraDir,
                  std::string* err = nullptr) {
        const bool ok = store.fromRegion(gen, chunkLo, chunkHi, floraDir, err);
        refresh();
        return ok;
    }
    /// Resident = the store has the chunk and no test has hidden it.
    bool hasChunk(const glm::ivec3& chunk) const {
        return store.chunkStore(chunk) != nullptr && !m_hidden.count({chunk.x, chunk.y, chunk.z});
    }
    size_t chunkCount() const { return residentChunks().size(); }
    std::vector<glm::ivec3> residentChunks() const {
        std::vector<glm::ivec3> out;
        for (const glm::ivec3& c : store.chunks()) if (!m_hidden.count({c.x, c.y, c.z})) out.push_back(c);
        return out;
    }
    /// "This chunk has not arrived": the reads answer air for it, the chunk list omits it, writes into it are refused
    /// and noted in absentWrites. Its voxels stay in the store and come back with unhideChunk. false if it was not
    /// resident.
    bool hideChunk(const glm::ivec3& chunk) {
        if (!hasChunk(chunk)) return false;
        m_hidden.insert({chunk.x, chunk.y, chunk.z});
        refresh();
        return true;
    }
    void unhideChunk(const glm::ivec3& chunk) {
        if (!m_hidden.erase({chunk.x, chunk.y, chunk.z})) return;
        refresh();
        // a chunk ARRIVES: where the editor's switch-on asks the snapshot to keep the box's new chunks (SiteSnapshot::extend)
        if (m_snapshot.taken) snapshotArrivals += m_snapshot.extend(snapshotHost());
    }
    /// The chunks (absent or hidden) a write or a clear was refused for.
    std::set<std::tuple<int, int, int>> absentWrites;

    /// A hand-made flat pad, no generator: every engine chunk column touching the cube rectangle [xzLo, xzHi] is solid
    /// `material` from y = 0 to topY (whole cubes), and the chunk rows 0..airRowsAbove of those columns are resident
    /// (air above the pad).
    void flatPad(const glm::ivec2& xzLo, const glm::ivec2& xzHi, int topY, int airRowsAbove, const std::string& material) {
        for (int cx = fdiv(xzLo.x, 32); cx <= fdiv(xzHi.x, 32); ++cx)
            for (int cz = fdiv(xzLo.y, 32); cz <= fdiv(xzHi.y, 32); ++cz) {
                store.fillBox(glm::ivec3(cx * 32, 0, cz * 32) * 8, glm::ivec3(cx * 32 + 31, topY, cz * 32 + 31) * 8 + 7, material);
                for (int cy = 0; cy <= airRowsAbove; ++cy) {
                    const glm::ivec3 v = glm::ivec3(cx, cy, cz) * kCV + glm::ivec3(0, kCV - 1, 0);   // an air voxel of the chunk (above topY in row 0)
                    store.fillBox(v, v, "air");   // makes the chunk resident
                }
            }
        refresh();
    }

    /// Route every voxfound hook of `cm` here.
    void install(ChunkManager& cm) {
        m_cm = &cm;
        refresh();
        cm.setVoxFoundWrite([this](const std::vector<std::pair<glm::ivec3, std::string>>& vox, const std::string&) -> size_t {
            return write(vox);
        });
        cm.setVoxFoundClearBoxes([this](const std::vector<std::pair<glm::ivec3, glm::ivec3>>& boxes, const std::string&) -> size_t {
            // VoxFoundWorld's rule: each box names one cube COLUMN (its x, z) over the cube rows its y range touches,
            // and the whole cubes are cleared.
            size_t changed = 0;
            for (const auto& [a, b] : boxes)
                for (int y = a.y >> 3; y <= b.y >> 3; ++y) changed += static_cast<size_t>(clearCube(glm::ivec3(a.x >> 3, y, a.z >> 3)));
            voxelsCleared += static_cast<long long>(changed);
            return changed;
        });
        cm.setVoxFoundTreeCell([this](const glm::ivec3& cube) -> bool {
            bool tree = false;
            // the ENGINE's rule (VoxFoundWorld F7.14 / §3.10: tree matter by category - Twig, Fruit... too), not this
            // file's older Leaf* / Log* prefix (stage 1: the prefix made the clearing's tree-cell pre-check skip 19 voxels)
            forEachVoxelOfCube(cube, [&](const std::string& m) { if (Core::VoxFound::isTreeMatterName(m)) tree = true; });
            return tree;
        });
        cm.setVoxFoundMaterialAt([this](const glm::ivec3& v) -> std::string { return materialAt(v); });
        // The undo of a box (ChunkManager::VoxFoundBoxUndo - the seam the lazy realizer's undo of a refused site asks).
        // THE SAME SNAPSHOT CODE AS THE EDITOR'S (the 32nd audit; Core::VoxFound::SiteSnapshot: which chunks are kept
        // and when, the marks, what is written back, the counts), over this store through snapshotHost() below. ONE
        // DIFFERENCE REMAINS AND IS THE HOST'S: the editor's host writes a kept chunk back with RegionEdit::loadChunk
        // (regionEditSnapshotHost - exercised on a real RegionEdit by VoxFoundSiteSnapshotTest); WorldStore has no
        // whole-chunk write, so this host's writeChunk paints every voxel that differs (WorldStore::paint). The
        // structure registry is the sink's (structures; empty when no build went through wireSink): its ids are kept
        // at take and every later entry goes at restore with its lights / props / fixture records, as in the editor
        // (VoxFoundWorld::voxFoundSiteSnapshotRestore).
        ChunkManager::VoxFoundBoxUndo undo;
        undo.take = [this](const glm::ivec3& minCube, const glm::ivec3& maxCube) {
            ++snapshotsTaken;
            snapshotArrivals = 0;
            return m_snapshot.take(snapshotHost(), minCube, maxCube, structures, structureNext);
        };
        undo.restore = [this] {
            ChunkManager::VoxFoundBoxUndoStats out = m_snapshot.restoreVoxels(snapshotHost());
            if (out.ran) ++snapshotsRestored;
            m_snapshot.trimStructures(structures, structureNext, [this](int id) { return removeLight(id); }, removeProp, removeFixture, out, removeRecord);
            m_snapshot.clear();
            return out;
        };
        undo.drop = [this] { m_snapshot.clear(); ++snapshotsDropped; };
        cm.setVoxFoundBoxUndo(std::move(undo));
    }

    // ---- the box undo (see install) ---------------------------------------------------------------------------------
    int snapshotsTaken = 0, snapshotsRestored = 0, snapshotsDropped = 0, snapshotArrivals = 0;
    const Core::VoxFound::SiteSnapshot& snapshot() const { return m_snapshot; }
    /// This store as Core::VoxFound::SiteSnapshot sees one. Resident = not hidden; a HIDDEN chunk is "gone from the
    /// region" (its voxels stay in the store, as an edited chunk's stay in the editor's stream cache), and "edited" is
    /// "a write, a clear or a fill changed it" (m_edited).
    Core::VoxFound::SiteSnapshotHost snapshotHost() {
        using Core::VoxFound::BlockStore;
        using Core::VoxFound::ChunkKey;
        auto list = std::make_shared<std::vector<glm::ivec3>>(residentChunks());
        Core::VoxFound::SiteSnapshotHost h;
        h.chunkCount = [list] { return list->size(); };
        h.chunkCoord = [list](size_t i) { return (*list)[i]; };
        h.chunkStore = [this, list](size_t i) { return store.chunkStore((*list)[i]); };
        h.chunkEdited = [this, list](size_t i) { return m_edited.count(Core::VoxFound::chunkKey((*list)[i])) > 0; };
        h.indexOf = [list](const glm::ivec3& c) {
            for (size_t i = 0; i < list->size(); ++i) if ((*list)[i] == c) return static_cast<int>(i);
            return -1;
        };
        h.writeChunk = [this, list](size_t i, const BlockStore& kept) { return paintBack((*list)[i], kept); };
        h.setEdited = [this, list](size_t i, bool e) { setEditedMark((*list)[i], e); };
        h.awayKeys = [this] {
            std::vector<ChunkKey> keys;
            for (const auto& k : m_hidden) if (m_edited.count(k)) keys.push_back(k);
            return keys;
        };
        h.putAway = [this](const ChunkKey& key, const BlockStore& kept, bool keptEdited) {
            const glm::ivec3 c(std::get<0>(key), std::get<1>(key), std::get<2>(key));
            if (!store.chunkStore(c)) return;
            paintBack(c, kept);   // the hidden chunk's voxels ARE its away copy
            setEditedMark(c, keptEdited);
        };
        return h;
    }
    /// Writes `kept` over chunk c of the store (hidden or not) by painting every voxel that differs; returns them.
    size_t paintBack(const glm::ivec3& c, const Core::VoxFound::BlockStore& kept) {
        const Core::VoxFound::BlockStore* cur = store.chunkStore(c);
        if (!cur) return 0;
        std::vector<std::pair<glm::ivec3, std::string>> cells;
        const glm::ivec3 nb = kept.dim() / kBlockVoxels;
        for (int bx = 0; bx < nb.x; ++bx) for (int by = 0; by < nb.y; ++by) for (int bz = 0; bz < nb.z; ++bz) {
            const glm::ivec3 b(bx, by, bz);
            uint8_t us = 0, uc = 0;
            if (kept.uniformBlock(b, us) && cur->uniformBlock(b, uc) && us == uc) continue;
            for (int x = 0; x < kBlockVoxels; ++x) for (int y = 0; y < kBlockVoxels; ++y) for (int z = 0; z < kBlockVoxels; ++z) {
                const glm::ivec3 p = b * kBlockVoxels + glm::ivec3(x, y, z);
                const uint8_t want = kept.at(p);
                if (cur->at(p) == want) continue;
                cells.push_back({c * kCV + p, want ? store.palette()[want] : std::string("air")});   // the palette only grows: a kept id still names its material
            }
        }
        std::string err;
        if (cells.empty() || !store.paint(cells, &err)) return 0;   // (a refused paint writes nothing)
        forgetLast();
        return cells.size();
    }
    bool editedMark(const glm::ivec3& c) const { return m_edited.count(Core::VoxFound::chunkKey(c)) > 0; }
    void setEditedMark(const glm::ivec3& c, bool e) {
        if (e) m_edited.insert(Core::VoxFound::chunkKey(c));
        else m_edited.erase(Core::VoxFound::chunkKey(c));
    }

    // ---- the canvas SINK (the 33rd audit: one building path; see the header comment) --------------------------------
    std::vector<Core::VoxFound::StructureRecord> structures;   // the sink's structure registry (the editor's voxFoundStructures)
    int structureNext = 1;
    std::set<std::tuple<int, int, int>> lastCanvasCells;       // the last placed shell's cells (the editor's struct_check set)
    nlohmann::json canvasLog = nlohmann::json::array();        // every sink reply (without the samples)
    int canvasPainted = 0, canvasRefused = 0;
    /// REHEARSAL (the 34th audit: "nothing asserts standing shells == records after a build"): every shell this sink
    /// painted, by the registry id its reply carries - the shell's OWN cells (world voxels), kept so a test can ask
    /// afterwards how many of them still stand (shellStanding).
    std::map<int, std::set<std::tuple<int, int, int>>> shellCellsById;
    /// (cells of that shell, of them solid now); {0, 0} for an id this sink never painted.
    std::pair<size_t, size_t> shellStanding(int id) const {
        const auto it = shellCellsById.find(id);
        if (it == shellCellsById.end()) return {0, 0};
        size_t solid = 0;
        for (const auto& c : it->second) if (voxelId(glm::ivec3(std::get<0>(c), std::get<1>(c), std::get<2>(c))) != 0) ++solid;
        return {it->second.size(), solid};
    }
    /// a minimal light store (ids as a light manager hands them out)
    std::map<int, glm::vec3> lights;
    int lightNext = 1, lightsAdded = 0, lightsRemoved = 0;
    int addLight(const glm::vec3& p) { lights[lightNext] = p; ++lightsAdded; return lightNext++; }
    bool removeLight(int id) { if (!lights.erase(id)) return false; ++lightsRemoved; return true; }
    /// what an overlapped / undone structure's props and fixture records leave through (set by wireSink; null = no store)
    std::function<bool(const std::string&)> removeProp, removeFixture;
    /// PORT(voxfound) the building record: what takes a dropped registry entry's placed-object record (the record
    /// only; set by wireSink - PlacedObjectManager::removeSinkStructureRecord, as the editor's host)
    std::function<bool(int)> removeRecord;
    int structuresRemovedThroughTheStore = 0, structureRemovalsRefused = 0;
    nlohmann::json lastStructureRemoval;
    /// The remover wireSink hands the placed-object manager (the editor: VoxFoundWorld::voxFoundRemoveStructure): the
    /// SAME Core::VoxFound::removeStructure over this store.
    bool removeStructure(int id) {
        Core::VoxFound::CanvasPlacerHost h = canvasHost();
        h.hasChunk = [this](const glm::ivec3& c) { return hasChunk(c); };
        lastStructureRemoval = Core::VoxFound::removeStructure(h, structures, id);
        const bool ok = lastStructureRemoval.value("success", false);
        ++(ok ? structuresRemovedThroughTheStore : structureRemovalsRefused);
        return ok;
    }

    /// The palette id at world voxel v (0 = air, no chunk, or a hidden chunk).
    uint8_t voxelId(const glm::ivec3& v) const {
        const glm::ivec3 c = fdiv(v, kCV);
        const Core::VoxFound::BlockStore* st = residentStore(c);
        return st ? st->at(v - c * kCV) : uint8_t(0);
    }
    /// This store as Core::VoxFound::placeCanvas sees one.
    Core::VoxFound::CanvasPlacerHost canvasHost() {
        Core::VoxFound::CanvasPlacerHost h;
        h.voxelAt = [this](const glm::ivec3& v) { return voxelId(v); };
        h.materialId = [this](const std::string& name, std::string* err) {
            const int m = store.materialId(name);
            if (m < 0 && err) *err = "palette full";
            return m;
        };
        h.isVegetation = [this](uint8_t m) { return m != 0 && m < store.palette().size() && Core::VoxFound::isTreeMatterName(store.palette()[m]); };
        h.paintCells = [this](const std::string&, const std::vector<std::pair<glm::ivec3, uint8_t>>& cells) { return paintIds(cells); };
        if (m_cm) h.refuseWrites = Core::VoxFound::chunkManagerWritesRefusal(m_cm);   // the editor's question, on this world's chunk manager
        h.removeLight = [this](int id) { return removeLight(id); };
        h.removeProp = removeProp;
        h.removeFixture = removeFixture;
        h.removeRecord = removeRecord;
        // THE RED of the no-stacking tests (the 34th audit's pass): TEST HOOK PHYXEL_TEST_OVERLAP_BY_BOX=1 (was REHEARSAL_OVERLAP_BY_BOX) runs every
        // sink build of this world on the rule as it stood before the footprints (CanvasPlacerHost::overlapByWholeBoxStub)
        static const bool byBox = [] { const char* e = std::getenv("PHYXEL_TEST_OVERLAP_BY_BOX"); return e && std::string(e) == "1"; }();
        h.overlapByWholeBoxStub = byBox;
        return h;
    }
    /// The host's paint: the listed cells through write() (a cell in a chunk that is not resident is dropped and
    /// counted), then read back. The reply's keys are the editor's voxFoundPaintCells' that the placer reads.
    nlohmann::json paintIds(const std::vector<std::pair<glm::ivec3, uint8_t>>& cells) {
        std::vector<std::pair<glm::ivec3, std::string>> vox;
        vox.reserve(cells.size());
        for (const auto& [p, m] : cells) vox.push_back({p, m ? store.palette()[m] : std::string("air")});
        const size_t changed = write(vox);
        forgetLast();
        size_t bad = 0, clipped = 0;
        for (const auto& [p, m] : cells) {
            if (!hasChunk(fdiv(p, kCV))) { ++clipped; continue; }
            if (voxelId(p) != m) ++bad;
        }
        return {{"voxels_changed", changed}, {"verify_bad", bad}, {"verify_samples", nlohmann::json::array()},
                {"cells", cells.size()}, {"clipped_outside_region", clipped}, {"error", std::string()}};
    }
    /// THE SINK: Core::VoxFound::placeCanvas (the editor's placer) over this store.
    nlohmann::json placeCanvas(const Core::MicroCanvas& canvas, int floorTopCell, int originXM, int originZM, int seatBaseEighth) {
        Core::VoxFound::CanvasPlacement placed =
            Core::VoxFound::placeCanvas(canvasHost(), structures, structureNext, canvas, floorTopCell, originXM, originZM, seatBaseEighth);
        if (placed.painted) {
            ++canvasPainted;
            if (placed.reply.contains("structure_id")) shellCellsById[placed.reply["structure_id"].get<int>()] = placed.shellCells;
            lastCanvasCells = std::move(placed.shellCells);
            nlohmann::json logged = placed.reply;
            logged.erase("verify_samples");
            canvasLog.push_back(logged);
        } else {
            ++canvasRefused;
        }
        return placed.reply;
    }
    /// Gives a build the sink, the 1/8 m furnish and (when it has none) this world's light store - the editor's
    /// makeSettlementBuildDeps wiring. `placed` = the record store fixture records leave through when their structure
    /// is cleared or undone (default: the deps' own).
    void wireSink(Core::StructureBuildService::Deps& d, Core::PlacedObjectManager* placed = nullptr) { wireSinkCommon(d, placed); }
    void wireSink(Core::SettlementBuildService::Deps& d, Core::PlacedObjectManager* placed = nullptr) {
        wireSinkCommon(d, placed);
        d.canvasBuilt = [this](const nlohmann::json& reply) { Core::VoxFound::attachFurnishToStructure(structures, reply); };
    }

    // ---- the batched write (world 1/8 m voxels, material names; "" / "air" erases) ---------------------------------
    size_t write(const std::vector<std::pair<glm::ivec3, std::string>>& vox) {
        std::vector<std::pair<glm::ivec3, std::string>> in;
        in.reserve(vox.size());
        size_t changed = 0;
        for (const auto& [p, name] : vox) {
            const glm::ivec3 c = fdiv(p, kCV);
            if (!hasChunk(c)) { ++droppedOutside; absentWrites.insert({c.x, c.y, c.z}); continue; }
            const std::string was = store.materialAt(p);   // (resident: checked above)
            const std::string now = (name == "air") ? std::string() : name;
            if (was != now) { ++changed; touchedChunks.insert({c.x, c.y, c.z}); m_edited.insert({c.x, c.y, c.z}); }
            in.push_back({p, name});
        }
        std::string err;
        if (!in.empty() && !store.paint(in, &err)) return 0;   // palette overflow: nothing written
        voxelsWritten += static_cast<long long>(changed);
        return changed;
    }
    /// Clears the whole 1 m cube; returns the voxels that were solid.
    int clearCube(const glm::ivec3& cube) {
        const glm::ivec3 c = fdiv(cube, 32);
        if (!hasChunk(c)) { droppedOutside += 512; absentWrites.insert({c.x, c.y, c.z}); return 0; }
        const int was = cubeVoxels(cube);
        if (was > 0) {
            store.fillBox(cube * 8, cube * 8 + 7, "air");
            touchedChunks.insert({c.x, c.y, c.z});
            m_edited.insert({c.x, c.y, c.z});
        }
        return was;
    }
    /// Fills the whole 1 m cube with one material.
    void fillCube(const glm::ivec3& cube, const std::string& material) {
        const glm::ivec3 c = fdiv(cube, 32);
        if (!hasChunk(c)) { droppedOutside += 512; absentWrites.insert({c.x, c.y, c.z}); return; }
        store.fillBox(cube * 8, cube * 8 + 7, material);
        touchedChunks.insert({c.x, c.y, c.z});
        m_edited.insert({c.x, c.y, c.z});
    }

    // ---- reads ------------------------------------------------------------------------------------------------------
    static bool isTreeMatter(const std::string& m) { return m.rfind("Leaf", 0) == 0 || m.rfind("Log", 0) == 0; }
    /// The 1/8 m voxel under the centre of 1/9 m micro cell m (WorldReads::occupiedMicro's sampling: voxel = m * 8 / 9).
    static glm::ivec3 voxelOfMicro(const glm::ivec3& m) { return {fdiv(m.x * 8 + 4, 9), fdiv(m.y * 8 + 4, 9), fdiv(m.z * 8 + 4, 9)}; }
    bool solidMicro(int mx, int my, int mz) const { return m_reads && m_reads->occupiedMicro(glm::ivec3(mx, my, mz)); }
    /// The material name under the centre of a 1/9 m micro cell ("" = air / no chunk).
    std::string microMaterial(int mx, int my, int mz) const { return materialAt(voxelOfMicro(glm::ivec3(mx, my, mz))); }
    /// The material name of world 1/8 m voxel v ("" = air, no chunk, or a hidden chunk).
    std::string materialAt(const glm::ivec3& v) const {
        const glm::ivec3 c = fdiv(v, kCV);
        const Core::VoxFound::BlockStore* st = residentStore(c);
        if (!st) return std::string();
        const uint8_t m = st->at(v - c * kCV);
        return m ? store.palette()[m] : std::string();
    }
    /// Solid 1/8 m voxels in the 1 m cube (0..512).
    int cubeVoxels(const glm::ivec3& cube) const {
        int n = 0;
        forEachVoxelOfCube(cube, [&](const std::string&) { ++n; });
        return n;
    }
    /// The old model's "a whole Cube stands here": all 512 voxels solid.
    bool cubeFull(const glm::ivec3& cube) const { return cubeVoxels(cube) == 512; }
    /// (solid voxels, solid voxels that are not tree matter) of the cube.
    std::pair<int, int> cubeCounts(const glm::ivec3& cube) const {
        std::pair<int, int> r{0, 0};
        forEachVoxelOfCube(cube, [&](const std::string& m) { ++r.first; if (!isTreeMatter(m)) ++r.second; });
        return r;
    }
    /// The material names present in the cube (optionally without tree matter).
    std::set<std::string> cubeMaterials(const glm::ivec3& cube, bool skipTree = false) const {
        std::set<std::string> r;
        forEachVoxelOfCube(cube, [&](const std::string& m) { if (!skipTree || !isTreeMatter(m)) r.insert(m); });
        return r;
    }
    /// Solid voxels of the cube per material name.
    std::map<std::string, int> cubeMaterialCounts(const glm::ivec3& cube) const {
        std::map<std::string, int> r;
        forEachVoxelOfCube(cube, [&](const std::string& m) { ++r[m]; });
        return r;
    }
    /// Solid voxels of the cube whose material is `material`.
    int cubeVoxelsOf(const glm::ivec3& cube, const std::string& material) const {
        int n = 0;
        forEachVoxelOfCube(cube, [&](const std::string& m) { if (m == material) ++n; });
        return n;
    }
    /// The material of a FULL cube (the old Cube::getMaterialName): its majority material; "" when the cube is not full.
    std::string fullCubeMaterial(const glm::ivec3& cube) const {
        std::map<std::string, int> count;
        int n = 0;
        forEachVoxelOfCube(cube, [&](const std::string& m) { ++count[m]; ++n; });
        if (n != 512) return std::string();
        std::string best; int bestN = 0;
        for (const auto& kv : count) if (kv.second > bestN) { best = kv.first; bestN = kv.second; }
        return best;
    }

    /// A position-and-material sum over every solid voxel of the store (order-free), with the voxel count.
    struct Sum {
        uint64_t sum = 0; long long voxels = 0;
        bool operator==(const Sum& o) const { return sum == o.sum && voxels == o.voxels; }
    };
    Sum sumAll() const {
        Sum s;
        const auto mix = [](uint64_t h) { h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27; h *= 0x94d049bb133111ebULL; h ^= h >> 31; return h; };
        std::vector<uint64_t> nameHash;
        for (const std::string& name : store.palette()) {
            uint64_t h = 0xcbf29ce484222325ULL;
            for (unsigned char c : name) { h ^= c; h *= 0x100000001b3ULL; }
            nameHash.push_back(h);
        }
        for (const glm::ivec3& c : residentChunks()) {
            const Core::VoxFound::BlockStore* st = store.chunkStore(c);
            if (!st) continue;
            const glm::ivec3 base = c * kCV;
            for (int bx = 0; bx < 32; ++bx) for (int by = 0; by < 32; ++by) for (int bz = 0; bz < 32; ++bz) {
                const glm::ivec3 b(bx, by, bz);
                uint8_t u = 0;
                if (st->uniformBlock(b, u) && u == 0) continue;
                for (int k = 0; k < 512; ++k) {
                    const glm::ivec3 p = b * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7);
                    const uint8_t m = st->at(p);
                    if (!m) continue;
                    const glm::ivec3 w = base + p;
                    uint64_t h = mix(0x9e3779b97f4a7c15ULL);
                    for (const int v : {w.x, w.y, w.z}) h = mix(h ^ static_cast<uint64_t>(static_cast<int64_t>(v)));
                    s.sum += mix(h ^ nameHash[m]);
                    ++s.voxels;
                }
            }
        }
        return s;
    }

private:
    template <class Deps>
    void wireSinkCommon(Deps& d, Core::PlacedObjectManager* placed) {
        d.canvasSink = [this](const Core::MicroCanvas& c, int floorTop, int ox, int oz, int seatBaseEighth) {
            return placeCanvas(c, floorTop, ox, oz, seatBaseEighth);
        };
        d.canvasFurnish = true;
        if (!d.addPointLight) d.addPointLight = [this](const glm::vec3& p, const glm::vec3&, float, float) { return addLight(p); };
        if (!placed) placed = d.placedObjects;
        if (placed) removeFixture = [placed](const std::string& id) { return placed->remove(id); };
        // PORT(voxfound) the building record: the registry drops a record with its entry; a record's own removal
        // clears through this store (the editor's wiring: VoxFoundWorld::voxFoundPlaceCanvas / voxFoundWireStructureRemover)
        if (placed) {
            removeRecord = [placed](int id) { return placed->removeSinkStructureRecord(id); };
            placed->setSinkStructureRemover([this](int id) { return removeStructure(id); });
        }
    }
    static constexpr int kCV = Core::VoxFound::WorldReads::kChunkVoxels;
    static constexpr int kChunkCubes = Core::VoxFound::kChunkM;            // 1 m cubes along an engine chunk
    static constexpr int kBlockVoxels = Core::VoxFound::kBlock;            // 1/8 m voxels along a block
    std::set<std::tuple<int, int, int>> m_hidden;
    Core::VoxFound::SiteSnapshot m_snapshot;                 // the box undo (the editor's own snapshot code)
    std::set<std::tuple<int, int, int>> m_edited;            // chunks a write / clear / fill changed ("differs from the generator")
    template <class F>
    void forEachVoxelOfCube(const glm::ivec3& cube, F&& f) const {
        const glm::ivec3 c = fdiv(cube, 32);
        const Core::VoxFound::BlockStore* st = residentStore(c);
        if (!st) return;
        const glm::ivec3 b = cube - c * 32;
        const std::vector<std::string>& pal = store.palette();
        uint8_t u = 0;
        if (st->uniformBlock(b, u)) {
            if (u) for (int k = 0; k < 512; ++k) f(pal[u]);
            return;
        }
        for (int k = 0; k < 512; ++k) {
            const uint8_t m = st->at(b * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7));
            if (m) f(pal[m]);
        }
    }
    // The resident store of a chunk, with the last answer remembered: the settlement pipeline's ground scan asks the
    // material hook for up to 64 voxels a cube layer, column after column. (In the first run of the ported live-site
    // file a hamlet's plan took 19.5 s; that this lookup was the cost is a GUESS, not measured.) refresh() forgets it.
    const Core::VoxFound::BlockStore* residentStore(const glm::ivec3& c) const {
        // PER THREAD (the 33rd audit's pass: the gate gave different answers on one world). This answer used to be kept
        // in three members of the world; NavGraph::buildRegion reads the world from several worker threads at once
        // (the settlement gate's residents' graph), so one thread's "last chunk" was handed to another with a
        // different chunk's store - a column read from the wrong chunk, a different graph on every build.
        struct Last { const VoxFoundTestWorld* owner = nullptr; unsigned long long stamp = 0; glm::ivec3 chunk{0}; const Core::VoxFound::BlockStore* found = nullptr; };
        static thread_local Last last;
        const unsigned long long stamp = m_stamp.load(std::memory_order_acquire);
        if (last.owner == this && last.stamp == stamp && last.chunk == c) return last.found;
        last.owner = this;
        last.stamp = stamp;
        last.chunk = c;
        last.found = hasChunk(c) ? store.chunkStore(c) : nullptr;
        return last.found;
    }
    void refresh() {
        forgetLast();
        m_reads = std::make_unique<Core::VoxFound::WorldReads>(
            [this](glm::ivec3 c) -> const Core::VoxFound::BlockStore* { return residentStore(c); },
            residentChunks());
        if (m_cm) m_cm->setVoxFoundReads(m_reads.get());
    }
    // every remembered answer of residentStore() carries the stamp it was made under; a new stamp (unique in the
    // process, so a later world at this address is never mistaken for this one) forgets them all
    static unsigned long long nextStamp() { static std::atomic<unsigned long long> n{1}; return n.fetch_add(1); }
    void forgetLast() const { m_stamp.store(nextStamp(), std::memory_order_release); }
    mutable std::atomic<unsigned long long> m_stamp{nextStamp()};
    std::unique_ptr<Core::VoxFound::WorldReads> m_reads;
    ChunkManager* m_cm = nullptr;
};

}  // namespace Phyxel::Testing
