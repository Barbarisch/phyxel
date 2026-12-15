#pragma once
// Rehearsal (worldforge-v2 on main), the 33rd audit's structural gap: THE ONE BUILDING PATH.
// On the 1/8 m world a realized shell (a Core::MicroCanvas on the foundation grid) reaches the world through the
// canvas SINK (StructureBuildService::Deps::canvasSink). The sink's logic used to live in
// VoxFoundWorld::voxFoundPlaceCanvas, which needs the editor's Application and cannot be built in a test - so the
// headless fixture had no sink, tests built through the old place stage, and every fix proven by a test was proven
// on a path the editor never runs. This is that logic, taken out (the pattern of SiteSnapshot.h): what it needs of a
// world it reaches through CanvasPlacerHost, so the editor (VoxFoundWorld, over RegionEdit) and the headless test
// world (tests/core/VoxFoundTestWorld.h, over WorldStore) run the SAME code.
//
// WHAT THE PLACER DOES (unchanged from voxFoundPlaceCanvas, F7.11 / F8.3 / F8.4 and the rehearsal's seat):
//   overlapping registered structures cleared (air over each one's box from its floor surface up; their lights,
//   item props and fixture records removed), the seat (given, or the MEDIAN ground top under the footprint; tree
//   matter is not ground), a foundation of Dirt under every column that holds the shell's base (not under an
//   overhang), tree matter cleared in the footprint columns from the floor up, the excavation (region solids in the
//   canvas box above the floor that the canvas does not paint), the shell's cells - one paint - and a registry entry.
// WHAT STAYS WITH THE HOST: how a list of cells is written (the editor: undo history, incremental rebuild, occupancy,
//   LOD, the drawn lists; the test world: WorldStore::paint), the palette, the placement log.
//
// ORDER (changed in this extraction, failure paths only): everything is DECIDED before anything is written - the
// overlap clears are read through an overlay and written only once the build is known to go ahead. The old order
// cleared overlapped structures first and could then refuse ("no ground", an unknown material) with them gone.

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "core/voxfound/Collides.h"   // isTreeMatter (main §3.10)
#include "core/voxfound/SiteSnapshot.h"   // StructureRecord

namespace Phyxel {
class ChunkManager;
namespace Core {
class MicroCanvas;
namespace VoxFound {

/// The region's column is searched for ground, and cleared of tree matter, between these heights (metres).
inline constexpr int kCanvasColumnTopM = 160;
inline constexpr int kCanvasColumnBottomM = -64;

/// One of the placer's writes, as the world CUBES (1 m) it writes or may write - what the residency question is asked of.
struct CanvasWrite {
    const char* name = "";
    std::vector<glm::ivec3> cubes;
};

/// What the placer needs of a world. Voxels are world 1/8 m voxels; a material is the host's palette id (0 = air).
struct CanvasPlacerHost {
    /// the palette id at a voxel; 0 = air, or no chunk there
    std::function<uint8_t(const glm::ivec3& voxel)> voxelAt;
    /// the palette id of a material name (the host may add it to its palette); -1 = refused, *err says why
    std::function<int(const std::string& name, std::string* err)> materialId;
    /// tree matter (the flora's Leaf* / Log* voxels) is not ground
    std::function<bool(uint8_t id)> isVegetation;
    /// writes the listed cells as ONE edit; the reply carries "voxels_changed", "verify_bad" and "error" ("" = none)
    std::function<nlohmann::json(const std::string& label, const std::vector<std::pair<glm::ivec3, uint8_t>>& cells)> paintCells;
    /// THE RESIDENCY QUESTION: null json = every chunk these writes touch may be written; else the refusal, returned
    /// to the caller as it is (the old place stage's shape: "error" naming un-generated terrain, "ungenerated_chunks",
    /// "writes"). Null function = not asked.
    std::function<nlohmann::json(const std::vector<CanvasWrite>& writes)> refuseWrites;
    /// what an overlapped structure owns goes with it (null = that store is not there)
    std::function<bool(int id)> removeLight;
    std::function<bool(const std::string& id)> removeProp, removeFixture;
    /// PORT(voxfound) the building record: the placed-object RECORD of registry entry `structureId` goes with the entry
    /// (the record only - PlacedObjectManager::removeSinkStructureRecord; null = no record store)
    std::function<bool(int structureId)> removeRecord;
    /// is this engine chunk in the world now? (removeStructure asks it of every chunk its box touches; null = not asked)
    std::function<bool(const glm::ivec3& chunk)> hasChunk;
    /// F8.4: registered structures the footprint overlaps are cleared first (false = the editor's overlap stub)
    bool clearOverlaps = true;
    /// tests: the no-stacking test as it stood BEFORE the footprints - the new shell's whole canvas box against each
    /// old structure's whole box (the red: eave contact airs the neighbour). Never set by the editor.
    bool overlapByWholeBoxStub = false;
};

struct CanvasPlacement {
    nlohmann::json reply;   ///< the sink's reply (voxFoundPlaceCanvas's keys)
    /// the shell's cells in world voxels; filled when `painted`
    std::set<std::tuple<int, int, int>> shellCells;
    bool painted = false;   ///< the paint ran (whatever it reported)
};

/// Leaf* / Log* by material name (the rule both hosts use for CanvasPlacerHost::isVegetation).
inline bool isTreeMatterName(const std::string& m) { return isTreeMatter(m); }   // merge with main: §3.10, by category

/// Places a 1/8 m shell. originXM / originZM: the canvas origin in metres (world cubes); seatBaseEighth: the world
/// voxel Y of the canvas's local y = 0, or Core::kCanvasSinkNoSeat (the median rule). `structures` / `nextId` are the
/// host's structure registry: overlapped entries leave it, the placed shell joins it.
CanvasPlacement placeCanvas(const CanvasPlacerHost& host, std::vector<StructureRecord>& structures, int& nextId,
                            const Core::MicroCanvas& canvas, int floorTopCell, int originXM, int originZM, int seatBaseEighth);

/// CanvasPlacerHost::refuseWrites over a chunk manager: the place stage's own question
/// (detail::ungeneratedWritesRefusal - in a streaming world, a chunk that is not resident, not saved, and where the
/// generator would put terrain under that write's columns). One rule for both building paths.
std::function<nlohmann::json(const std::vector<CanvasWrite>&)> chunkManagerWritesRefusal(ChunkManager* chunkManager);

/// A furnished building's lights, item props and fixture records (the forge's "furnish_grid8" on the sink's reply)
/// join its registry entry ("structure_id"): saved, restored and cleared with it. Returns the ids attached.
size_t attachFurnishToStructure(std::vector<StructureRecord>& structures, const nlohmann::json& reply);

/// PORT(voxfound) the building record: REMOVES registry entry `id` THROUGH THE STORE - what
/// PlacedObjectManager::remove of a sink-built building's record asks (PlacedObjectManager::SinkStructureRemover).
/// The placer's own overlap rule, for one entry: air over its box from its floor surface up (ONE paint,
/// "remove_structure"), its lights / item props / fixture records removed, the entry dropped. As with an overlap
/// clear, what lies UNDER the floor surface stays (the slab's lower cells and the Dirt foundation: the entry does not
/// say which cells under its floor were the building's and which the ground's).
/// REFUSED, nothing changed ("success" false, "error"): a chunk the box touches from the floor up is not in the world
/// (host.hasChunk) - its voxels would read as air here and stand again when the chunk returns; or the paint failed.
/// No such entry: "success" true, "found" false. The placed-object record is NOT touched (the caller is its removal).
nlohmann::json removeStructure(const CanvasPlacerHost& host, std::vector<StructureRecord>& structures, int id);

}  // namespace VoxFound
}  // namespace Core
}  // namespace Phyxel
