#include "core/voxfound/CanvasPlacer.h"

#include <algorithm>
#include <limits>
#include <map>

#include "../StructureBuildDetail.h"   // detail::ungeneratedWritesRefusal (the place stage's residency question)
#include "core/MicroCanvas.h"
#include "core/StructureBuildService.h"   // kCanvasSinkNoSeat
#include "core/voxfound/StorageLab.h"     // kVoxelsPerM
#include "utils/Logger.h"

namespace Phyxel {
namespace Core {
namespace VoxFound {

namespace {
using Cell = std::tuple<int, int, int>;
inline Cell cellOf(const glm::ivec3& p) { return std::make_tuple(p.x, p.y, p.z); }
inline int cubeOf(int voxel) { return voxel >= 0 ? voxel / kVoxelsPerM : -((-voxel + kVoxelsPerM - 1) / kVoxelsPerM); }
inline glm::ivec3 cubeOf(const glm::ivec3& v) { return {cubeOf(v.x), cubeOf(v.y), cubeOf(v.z)}; }
nlohmann::json refusal(const std::string& error) { return {{"success", false}, {"error", error}}; }
}  // namespace

// F7.11: a realized 1/8 m shell on the switched world. Seated: story 0's walkable floor surface = the highest solid
// region voxel under the footprint + 1; excavated: the canvas box's air cells above the floor that are solid in the
// region become air (terrain bumps, trees); painted with the canvas's solid cells -- all ONE paint.
// SEAT (rehearsal, run R3): seatBaseEighth != Core::kCanvasSinkNoSeat puts the canvas's local y = 0 at that world
// voxel Y instead (the caller's level - a settlement's pad); the median is still measured and reported. The ground
// work below then runs against the REAL ground at the given seat:
//  - seat ABOVE the ground in a column: the foundation fill raises Dirt from that column's ground top to the shell's
//    lowest cell there (the old path's pad fill); the excavation finds nothing to cut.
//  - seat BELOW the ground in a column: the foundation loop is empty there; shell cells replace the ground they
//    land in; the excavation airs every region solid in the canvas BOX from the floor surface up that the canvas
//    does not paint (the old path's pad cut, but bounded by the canvas box: ground higher than the roof's top row
//    stays, and ground beside the box stands as a cut face). Ground under the floor surface that no shell cell
//    replaces (inside a crawlspace's walls) stays.
CanvasPlacement placeCanvas(const CanvasPlacerHost& host, std::vector<StructureRecord>& structures, int& nextId,
                            const Core::MicroCanvas& canvas, int floorTopCell, int ox, int oz, int seatBaseEighth) {
    CanvasPlacement out;
    if (canvas.cellsPerM() != kVoxelsPerM) {
        out.reply = refusal("canvas is not 1/8 m");
        return out;
    }
    const std::vector<glm::ivec3> occ = canvas.occupiedCells();
    if (occ.empty()) {
        out.reply = refusal("empty canvas");
        return out;
    }
    glm::ivec3 clo(std::numeric_limits<int>::max()), chi(std::numeric_limits<int>::min());
    for (const glm::ivec3& c : occ) clo = glm::min(clo, c), chi = glm::max(chi, c);
    const int ox8 = ox * kVoxelsPerM, oz8 = oz * kVoxelsPerM;
    const int columnTop = kCanvasColumnTopM * kVoxelsPerM, columnBottom = kCanvasColumnBottomM * kVoxelsPerM;
    // tree matter (the flora's Leaf* / Log* voxels) is not ground: the region's trees are voxels, not the placed
    // objects the old vegetation gate removes (found live: the first seat landed on a canopy 20 m up).
    // Asked of the host once per palette id (ids added by THIS call name the shell's materials; no world voxel holds
    // one before the paint).
    signed char vegKnown[256];
    std::fill(std::begin(vegKnown), std::end(vegKnown), static_cast<signed char>(-1));
    const auto vegetation = [&](uint8_t m) {
        if (vegKnown[m] < 0) vegKnown[m] = (host.isVegetation && host.isVegetation(m)) ? 1 : 0;
        return vegKnown[m] == 1;
    };
    // F8.4: registered structures this one's footprint overlaps are cleared first (no stacking -- the old pipeline's
    // rule): air over each one's box from its floor surface up (its slab / foundation stay).
    // DECIDED here, WRITTEN below (after every refusal): the rest of the plan reads the world through `read`, which
    // answers air for a cell an overlap clear will air.
    struct Overlap {
        StructureRecord st;
        std::vector<std::pair<glm::ivec3, uint8_t>> air;
    };
    std::vector<Overlap> overlaps;
    std::vector<StructureRecord> keep;
    std::set<Cell> aired;
    // this shell's footprint (world voxels, x / z inclusive): its extent on its floor's top row; the whole box for a
    // canvas with nothing on that row. Set below when overlaps are looked for, recorded with the structure either way.
    glm::ivec2 footLo(ox8 + clo.x, oz8 + clo.z), footHi(ox8 + chi.x, oz8 + chi.z);
    {
        glm::ivec3 flo(std::numeric_limits<int>::max()), fhi(std::numeric_limits<int>::min());
        bool any = false;
        for (const glm::ivec3& c : occ)
            if (c.y == floorTopCell - 1) { flo = glm::min(flo, c); fhi = glm::max(fhi, c); any = true; }
        if (any) { footLo = {ox8 + flo.x, oz8 + flo.z}; footHi = {ox8 + fhi.x, oz8 + fhi.z}; }
    }
    const auto read = [&](const glm::ivec3& p) -> uint8_t {
        if (!aired.empty() && aired.count(cellOf(p))) return 0;
        return host.voxelAt(p);
    };
    if (host.clearOverlaps) {
        // Rehearsal merge (the town: 24 buildings reported built, 23 standing - a general store was aired from its
        // floor up, its props and its record removed, when the croft on the next lot was built: the two canvases'
        // boxes met by one row, EAVE to EAVE, across the gap between the lots). "No stacking" is the old pipeline's
        // rule (StructureForge::stageFootprint): the NEW building's FOOTPRINT against what stands - not its eaves.
        // The footprint here = the shell's extent on its floor's top row (the row under the walkable surface: the
        // floor and the walls' feet; no eave, no chimney cap); a canvas with nothing on that row keeps its whole box.
        glm::ivec3 flo(std::numeric_limits<int>::max()), fhi(std::numeric_limits<int>::min());
        bool anyOnTheFloorRow = false;
        for (const glm::ivec3& c : occ)
            if (c.y == floorTopCell - 1) { flo = glm::min(flo, c); fhi = glm::max(fhi, c); anyOnTheFloorRow = true; }
        if (!anyOnTheFloorRow || host.overlapByWholeBoxStub) { flo = clo; fhi = chi; }
        const int fx0 = ox8 + flo.x, fx1 = ox8 + fhi.x, fz0 = oz8 + flo.z, fz1 = oz8 + fhi.z;
        for (const auto& st : structures) {
            // the OLD structure's footprint too (rehearsal, the editor's town: a new floor row under a neighbour's EAVE
            // aired the neighbour) - its whole box only for a record that carries no footprint
            const bool sFoot = st.hasFoot && !host.overlapByWholeBoxStub;
            const glm::ivec2 slo = sFoot ? st.footLo : glm::ivec2(st.lo.x, st.lo.z), shi = sFoot ? st.footHi : glm::ivec2(st.hi.x, st.hi.z);
            const bool overlap = slo.x <= fx1 && shi.x >= fx0 && slo.y <= fz1 && shi.y >= fz0;
            if (!overlap) {
                keep.push_back(st);
                continue;
            }
            Overlap o;
            o.st = st;
            for (int x = st.lo.x; x <= st.hi.x; ++x)
                for (int y = st.floor; y <= st.hi.y; ++y)
                    for (int z = st.lo.z; z <= st.hi.z; ++z)
                        if (read({x, y, z})) o.air.push_back({{x, y, z}, uint8_t(0)});
            for (const auto& a : o.air) aired.insert(cellOf(a.first));
            overlaps.push_back(std::move(o));
        }
    } else {
        keep = structures;
    }
    // F8.3: the floor seats at the MEDIAN ground top under the footprint (the old pipeline's pad level,
    // StructureGenerator::planPadLevel) -- the highest top floated houses 10 m over a slope; each column is then filled
    // up to the shell's lowest cell (a foundation) and cut above the floor (the excavation below)
    std::map<std::pair<int, int>, int> colTop;
    std::set<std::pair<int, int>> cols;
    for (const glm::ivec3& c : occ) cols.insert({c.x, c.z});
    std::vector<int> tops;
    for (const auto& [x, z] : cols)
        for (int y = columnTop; y > columnBottom; --y) {   // the region's column, from the top down
            const uint8_t m = read({ox8 + x, y, oz8 + z});
            if (m && !vegetation(m)) {
                colTop[{x, z}] = y;
                tops.push_back(y);
                break;
            }
        }
    if (tops.empty()) {
        out.reply = refusal("no ground under the footprint");
        return out;
    }
    std::nth_element(tops.begin(), tops.begin() + tops.size() / 2, tops.end());
    const int groundTop = tops[tops.size() / 2];
    const bool seatGiven = seatBaseEighth != Core::kCanvasSinkNoSeat;
    const int medianBase = groundTop + 1 - floorTopCell;   // main's rule: the floor surface on the median ground top
    const glm::ivec3 origin(ox8, seatGiven ? seatBaseEighth : medianBase, oz8);
    const int floorY = origin.y + floorTopCell;   // story 0's walkable surface (== groundTop + 1 with no seat)
    std::vector<std::pair<glm::ivec3, uint8_t>> cells;
    std::set<Cell> shell;
    std::map<std::string, uint8_t> ids;
    for (const glm::ivec3& c : occ) {
        const std::string name = canvas.materialAt(c.x, c.y, c.z);
        auto it = ids.find(name);
        if (it == ids.end()) {
            std::string err;
            const int m = host.materialId(name, &err);
            if (m < 0) {
                out.reply = refusal(err);
                return out;
            }
            it = ids.emplace(name, uint8_t(m)).first;
        }
        cells.push_back({origin + c, it->second});
        shell.insert(cellOf(origin + c));
    }
    size_t foundation = 0;   // F8.3: each footprint column filled from its ground to the shell's lowest cell
    // RULE (rehearsal run r5): only a column that holds the shell's BASE is founded - one whose lowest canvas cell is at
    // or below the floor (floorTopCell, canvas-local). A column whose lowest cell is above the floor holds an overhang
    // only (an eave, a jetty): it gets no Dirt under it (the fill stood a Dirt wall under every roof overhang).
    size_t foundationOverhangSkipped = 0;   // such columns, left unfounded
    std::vector<glm::ivec3> foundationCells;   // the fill, as written (the residency question is asked of this list)
    {
        std::string ferr;
        const int dirt = host.materialId("Dirt", &ferr);
        std::map<std::pair<int, int>, int> colLow;   // the shell's lowest cell per column (world voxel)
        for (const glm::ivec3& c : occ) {
            auto it = colLow.find({c.x, c.z});
            const int y = origin.y + c.y;
            if (it == colLow.end() || y < it->second) colLow[{c.x, c.z}] = y;
        }
        for (const auto& [xz, low] : colLow) {
            if (low > floorY) { ++foundationOverhangSkipped; continue; }   // an overhang column: no base, no foundation
            auto t = colTop.find(xz);
            if (t == colTop.end() || dirt < 0) continue;
            for (int y = t->second + 1; y < low; ++y) {
                const glm::ivec3 w(ox8 + xz.first, y, oz8 + xz.second);
                if (shell.count(cellOf(w))) continue;
                cells.push_back({w, uint8_t(dirt)});
                foundationCells.push_back(w);
                ++foundation;
            }
        }
    }
    const int boxFloor = std::max(clo.y, floorTopCell);   // canvas-local: the box pass starts at the floor surface
    size_t clearedTrees = 0;   // tree matter in the footprint columns from the floor up (above the canvas box too)
    for (int x = clo.x; x <= chi.x; ++x)
        for (int z = clo.z; z <= chi.z; ++z)
            for (int y = groundTop + 1; y < columnTop; ++y) {
                const glm::ivec3 w(ox8 + x, y, oz8 + z);
                const uint8_t m = read(w);
                if (!m || !vegetation(m) || shell.count(cellOf(w))) continue;
                if (y - origin.y >= boxFloor && y - origin.y <= chi.y) continue;   // the box pass
                cells.push_back({w, uint8_t(0)});
                ++clearedTrees;
            }
    size_t excavated = 0;   // the canvas box above the floor: region solids the canvas does not paint
    for (int x = clo.x; x <= chi.x; ++x)
        for (int y = boxFloor; y <= chi.y; ++y)
            for (int z = clo.z; z <= chi.z; ++z) {
                const glm::ivec3 w = origin + glm::ivec3(x, y, z);
                if (shell.count(cellOf(w)) || !read(w)) continue;
                cells.push_back({w, uint8_t(0)});
                ++excavated;
            }
    {   // F8.3: one decision per cell, the first wins (the shell, then the foundation, then the clears)
        std::set<Cell> seen;
        std::vector<std::pair<glm::ivec3, uint8_t>> once;
        once.reserve(cells.size());
        for (const auto& c : cells)
            if (seen.insert(cellOf(c.first)).second) once.push_back(c);
        cells.swap(once);
    }
    // THE RESIDENCY QUESTION (the 33rd audit: the sink path had none - a shell at the edge of what is resident was
    // painted with its cells in the missing chunks dropped, and its ground work read "air" there). Asked BEFORE the
    // first write, of EVERY write, each as the world cubes it writes or MAY write:
    //   shell            the canvas's cells (the list painted)
    //   foundation       the Dirt fill (the list painted)
    //   excavation       the canvas BOX from the floor surface up - the whole box, not the cells listed above: in a
    //                    chunk that is not there the excavation reads air and cuts nothing, and the terrain arrives uncut
    //   tree_clearing    the box's columns from the median ground top to the top of the searched column (as the loop)
    //   overlap_clearing the overlapped structures' cells (the lists painted)
    // The host answers (the editor and the test world: the place stage's own rule, chunkManagerWritesRefusal); a
    // refusal is returned as it is and NOTHING has been written.
    if (host.refuseWrites) {
        const auto cubesOfCells = [](const std::set<Cell>& voxels) {
            std::set<Cell> cubes;
            for (const Cell& v : voxels) cubes.insert({cubeOf(std::get<0>(v)), cubeOf(std::get<1>(v)), cubeOf(std::get<2>(v))});
            std::vector<glm::ivec3> list;
            list.reserve(cubes.size());
            for (const Cell& c : cubes) list.push_back({std::get<0>(c), std::get<1>(c), std::get<2>(c)});
            return list;
        };
        std::vector<CanvasWrite> writes;
        writes.push_back({"shell", cubesOfCells(shell)});
        {
            std::set<Cell> f;
            for (const glm::ivec3& w : foundationCells) f.insert(cellOf(w));
            writes.push_back({"foundation", cubesOfCells(f)});
        }
        const glm::ivec3 boxLo = cubeOf(origin + glm::ivec3(clo.x, boxFloor, clo.z)), boxHi = cubeOf(origin + chi);
        CanvasWrite excavation{"excavation", {}}, trees{"tree_clearing", {}};
        for (int x = boxLo.x; x <= boxHi.x; ++x)
            for (int z = boxLo.z; z <= boxHi.z; ++z) {
                for (int y = boxLo.y; y <= boxHi.y; ++y) excavation.cubes.push_back({x, y, z});
                for (int y = cubeOf(groundTop + 1); y <= cubeOf(columnTop - 1); ++y) trees.cubes.push_back({x, y, z});
            }
        writes.push_back(std::move(excavation));
        writes.push_back(std::move(trees));
        {
            std::set<Cell> o;
            for (const Overlap& ov : overlaps)
                for (const auto& a : ov.air) o.insert(cellOf(a.first));
            writes.push_back({"overlap_clearing", cubesOfCells(o)});
        }
        nlohmann::json no = host.refuseWrites(writes);
        if (!no.is_null()) {
            out.reply = std::move(no);
            return out;
        }
    }
    // ---- everything is decided; from here the world is written ----
    nlohmann::json overlapsCleared = nlohmann::json::array();
    for (const Overlap& o : overlaps) {
        const nlohmann::json cr = host.paintCells("clear_overlapping_structure", o.air);
        size_t lightsRemoved = 0;   // F7.21c: its lights go with it
        if (host.removeLight)
            for (const auto& l : o.st.lights)
                if (l.value("id", -1) >= 0 && host.removeLight(l["id"].get<int>())) ++lightsRemoved;
        size_t propsRemoved = 0;   // F7.21d: and its item props
        if (host.removeProp)
            for (const auto& p : o.st.props)
                if (host.removeProp(p.get<std::string>())) ++propsRemoved;
        size_t fixturesRemoved = 0;   // F7.21e: and its fixture records (they own no voxels)
        if (host.removeFixture)
            for (const auto& f : o.st.fixtures)
                if (host.removeFixture(f.get<std::string>())) ++fixturesRemoved;
        // PORT(voxfound): and its placed-object record (the record only: its voxels were aired just above)
        const bool recordRemoved = host.removeRecord && host.removeRecord(o.st.id);
        overlapsCleared.push_back({{"id", o.st.id}, {"voxels", cr.value("voxels_changed", size_t(0))},
                                   {"lights_removed", lightsRemoved}, {"props_removed", propsRemoved},
                                   {"fixtures_removed", fixturesRemoved}, {"record_removed", recordRemoved}});
    }
    if (host.clearOverlaps) structures.swap(keep);
    nlohmann::json r = host.paintCells("build_structure", cells);
    out.painted = true;
    out.shellCells = std::move(shell);
    r["success"] = r.value("error", std::string()).empty() && r.value("verify_bad", size_t(1)) == 0;
    if (r.value("error", std::string()).empty()) r.erase("error");   // F7.12: callers read any "error" key as a refusal
    r["world"] = "voxfound";
    r["canvas_cells"] = occ.size();
    r["excavated"] = excavated;
    r["cleared_tree_voxels"] = clearedTrees;
    r["foundation_voxels"] = foundation;   // F8.3
    r["foundation_columns_skipped_as_overhang"] = foundationOverhangSkipped;
    r["overlaps_cleared"] = overlapsCleared;   // F8.4
    if (r.value("success", false)) {   // F8.4: registered
        StructureRecord st;
        st.lo = origin + clo;
        st.hi = origin + chi;
        st.floor = floorY;
        st.hasFoot = true; st.footLo = footLo; st.footHi = footHi;
        st.id = nextId++;
        structures.push_back(st);
        r["structure_id"] = st.id;
    }
    r["floor_y_voxel"] = floorY;
    r["origin"] = {origin.x, origin.y, origin.z};
    r["seat_given"] = seatGiven;
    r["seat_base_eighth"] = origin.y;            // the canvas's local y = 0 (the seat used)
    r["median_base_eighth"] = medianBase;        // where the median rule would have put it
    r["median_ground_top_eighth"] = groundTop;   // the median ground top under the footprint
    r["median_floor_y_voxel"] = groundTop + 1;   // the floor surface the median rule would have given
    const double perM = static_cast<double>(kVoxelsPerM);
    LOG_INFO_FMT("StructureBuild", "canvas sink seat: " << (seatGiven ? "GIVEN" : "not given (median)") << ", base " << origin.y
                 << " eighths = " << (origin.y / perM) << " m, median ground top " << groundTop << " eighths (median base "
                 << medianBase << "), floor top " << floorY << " eighths = " << (floorY / perM) << " m, foundation " << foundation
                 << " voxels (" << foundationOverhangSkipped << " overhang columns skipped), excavated " << excavated);
    out.reply = std::move(r);
    return out;
}

std::function<nlohmann::json(const std::vector<CanvasWrite>&)> chunkManagerWritesRefusal(ChunkManager* chunkManager) {
    return [chunkManager](const std::vector<CanvasWrite>& writes) -> nlohmann::json {
        std::vector<detail::WriteExtent> extents;
        extents.reserve(writes.size());
        for (const CanvasWrite& w : writes) extents.push_back({w.name, &w.cubes});
        return detail::ungeneratedWritesRefusal(chunkManager, extents);
    };
}

size_t attachFurnishToStructure(std::vector<StructureRecord>& structures, const nlohmann::json& reply) {
    if (!reply.is_object() || !reply.contains("structure_id") || !reply.contains("furnish_grid8")) return 0;
    const int sid = reply["structure_id"].get<int>();
    const nlohmann::json& fg = reply["furnish_grid8"];
    size_t attached = 0;
    for (auto& s : structures) {
        if (s.id != sid) continue;
        for (const auto& l : fg.value("lights", nlohmann::json::array())) {
            s.lights.push_back(l);
            ++attached;
        }
        for (const auto& p : fg.value("props", nlohmann::json::array()))
            if (!p.value("id", std::string()).empty()) {
                s.props.push_back(p["id"]);
                ++attached;
            }
        for (const auto& f : fg.value("fixtures", nlohmann::json::array()))
            if (!f.value("id", std::string()).empty()) {
                s.fixtures.push_back(f["id"]);
                ++attached;
            }
        break;
    }
    return attached;
}

nlohmann::json removeStructure(const CanvasPlacerHost& host, std::vector<StructureRecord>& structures, int id) {
    const auto find = [&] { return std::find_if(structures.begin(), structures.end(), [id](const StructureRecord& s) { return s.id == id; }); };
    auto it = find();
    if (it == structures.end()) return {{"success", true}, {"found", false}, {"id", id}};
    const StructureRecord st = *it;   // a copy: the removers below may reach the registry
    // every chunk the box touches from the floor up must be in the world (see the header)
    if (host.hasChunk) {
        const int cv = kChunkM * kVoxelsPerM;
        const auto chunkOf = [cv](int v) { return v >= 0 ? v / cv : -((-v + cv - 1) / cv); };
        nlohmann::json absent = nlohmann::json::array();
        for (int cx = chunkOf(st.lo.x); cx <= chunkOf(st.hi.x); ++cx)
            for (int cy = chunkOf(st.floor); cy <= chunkOf(st.hi.y); ++cy)
                for (int cz = chunkOf(st.lo.z); cz <= chunkOf(st.hi.z); ++cz)
                    if (!host.hasChunk({cx, cy, cz})) absent.push_back({cx, cy, cz});
        if (!absent.empty())
            return {{"success", false}, {"found", true}, {"id", id}, {"absent_chunks", absent},
                    {"error", "structure " + std::to_string(id) + " not removed: " + std::to_string(absent.size()) +
                              " chunk(s) of its box are not in the world now (its voxels there would be left standing)"}};
    }
    std::vector<std::pair<glm::ivec3, uint8_t>> air;
    for (int x = st.lo.x; x <= st.hi.x; ++x)
        for (int y = st.floor; y <= st.hi.y; ++y)
            for (int z = st.lo.z; z <= st.hi.z; ++z)
                if (host.voxelAt({x, y, z})) air.push_back({{x, y, z}, uint8_t(0)});
    size_t voxels = 0;
    if (!air.empty()) {
        const nlohmann::json pr = host.paintCells("remove_structure", air);
        const std::string err = pr.value("error", std::string());
        if (!err.empty())
            return {{"success", false}, {"found", true}, {"id", id}, {"error", "structure " + std::to_string(id) + " not removed: " + err}};
        voxels = pr.value("voxels_changed", size_t(0));
    }
    size_t lightsRemoved = 0, propsRemoved = 0, fixturesRemoved = 0;
    if (host.removeLight)
        for (const auto& l : st.lights)
            if (l.is_object() && l.value("id", -1) >= 0 && host.removeLight(l["id"].get<int>())) ++lightsRemoved;
    if (host.removeProp)
        for (const auto& p : st.props)
            if (p.is_string() && host.removeProp(p.get<std::string>())) ++propsRemoved;
    if (host.removeFixture)
        for (const auto& f : st.fixtures)
            if (f.is_string() && host.removeFixture(f.get<std::string>())) ++fixturesRemoved;
    it = find();   // (found again: a remover may have changed the list)
    if (it != structures.end()) structures.erase(it);
    LOG_INFO_FMT("StructureBuild", "structure " << id << " removed through the store: " << voxels << " voxels aired from its floor surface up ("
                 << air.size() << " asked), " << lightsRemoved << " lights, " << propsRemoved << " item props, " << fixturesRemoved
                 << " fixture records; what lies under its floor surface stays");
    return {{"success", true}, {"found", true}, {"id", id}, {"voxels", voxels}, {"cells_asked", air.size()},
            {"lights_removed", lightsRemoved}, {"props_removed", propsRemoved}, {"fixtures_removed", fixturesRemoved}};
}

}  // namespace VoxFound
}  // namespace Core
}  // namespace Phyxel
