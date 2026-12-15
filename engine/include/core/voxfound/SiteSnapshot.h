#pragma once
// Rehearsal (worldforge-v2 on main), the 32nd audit's gaps 1 and 2 -- the parts of VoxFoundWorld that decide
//   (a) what a refused site's UNDO keeps and writes back (the box snapshot: ChunkManager::VoxFoundBoxUndo), and
//   (b) when the structure registry (world_meta "voxfound_structures") is read, and what a read does,
// taken OUT of VoxFoundWorld (which needs the editor's Application and cannot be built in a test) so that the editor
// and the unit tests run the SAME code. Header only. VoxFoundWorld keeps the wiring: which hooks call these, and the
// redraw / occupancy / LOD bookkeeping after a chunk is written back (regionEditSnapshotHost's afterWrite).
//
// The store is reached through SiteSnapshotHost, so the snapshot works over the editor's RegionEdit
// (regionEditSnapshotHost - the write is RegionEdit::loadChunk, the path a loaded save takes) and over the headless
// test world (tests/core/VoxFoundTestWorld.h - a WorldStore, which has no whole-chunk write: its host writes back by
// WorldStore::paint; everything else - which chunks are kept, when, the marks, the counts - is this file's).

#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "core/ChunkManager.h"
#include "core/voxfound/RegionEdit.h"
#include "core/voxfound/StorageLab.h"

namespace Phyxel::Core::VoxFound {

// ---- the structure registry ------------------------------------------------------------------------------------------

/// One registered structure of the switched world (F8.4; was VoxFoundWorld::VoxFoundStructure): its box in world
/// voxels, its floor surface voxel, and what it owns (lights F7.21c, item props F7.21d, fixture records F7.21e).
struct StructureRecord {
    glm::ivec3 lo{0}, hi{0};
    int floor = 0;
    int id = 0;
    /// Rehearsal (the lab world's town, built by the editor: 20 buildings reported, 18 standing - a butcher and a croft
    /// aired from their floors up by the house built on the NEXT lot, whose floor row reached their EAVES' box). The
    /// structure's FOOTPRINT: the x / z extent (world voxels, inclusive) of its shell on its floor's top row - what the
    /// no-stacking test compares a new footprint against. hasFoot false = a record made before this field (a saved
    /// world's): the whole box is compared, as before.
    bool hasFoot = false;
    glm::ivec2 footLo{0}, footHi{0};
    nlohmann::json lights = nlohmann::json::array();
    nlohmann::json props = nlohmann::json::array();
    nlohmann::json fixtures = nlohmann::json::array();
};

/// WHEN the registry is read: once per DATABASE. Every stream shift switches the world off and on again and each
/// switch-on asks; a second read of the same database would add every saved structure's lights again.
/// The 32nd audit's loss risk: the "already read" mark used to be set BEFORE the store was looked at, so a first ask
/// with no store attached meant that world's registry was never read. Here nothing is decided until a store is
/// present; the decision is remembered WITH the database it was made for, so another database is read again without
/// anyone having to say so; reset() forgets it (a boot, a scene leaving - the same file may hold another world's
/// registry by the time it is opened again).
class RegistryReadGate {
public:
    enum class Decision {
        NoStore,       ///< no database attached: nothing decided, the next ask decides
        AlreadyRead,   ///< this database's registry was read (or found absent) before: do nothing
        Read,          ///< read it now
        Absent,        ///< this database holds no registry: decided, nothing to read
    };
    Decision ask(bool storePresent, const std::string& database, const std::function<bool()>& hasMeta) {
        ++calls;
        if (!storePresent) {
            ++noStore;
            return Decision::NoStore;
        }
        if (m_decided && database == m_database) {
            ++skipped;
            return Decision::AlreadyRead;
        }
        m_decided = true;
        m_database = database;
        return (hasMeta && hasMeta()) ? Decision::Read : Decision::Absent;
    }
    void reset() {
        m_decided = false;
        m_database.clear();
    }
    bool decided() const { return m_decided; }
    const std::string& database() const { return m_database; }
    size_t calls = 0, skipped = 0, noStore = 0;

private:
    bool m_decided = false;
    std::string m_database;
};

struct RegistryLoadReport {
    RegistryReadGate::Decision decision = RegistryReadGate::Decision::NoStore;
    bool read = false;                 ///< the registry in memory is now the database's
    size_t structures = 0, lights = 0;
    size_t replaced = 0;               ///< in-memory entries the read replaced
    size_t replacedLightsRemoved = 0;  ///< of their lights, the ones the light store gave back
    std::string error;                 ///< a registry that could not be parsed
};

/// The registry's read: asks the gate, and on Decision::Read replaces `structures` by the database's (the entries
/// being replaced give their lights back first; every saved light is registered again - light ids are per session).
/// addLight / removeLight null = no light store (the entries then carry no lights, as before).
inline RegistryLoadReport loadStructureRegistryOnce(
    RegistryReadGate& gate, bool storePresent, const std::string& database, const std::function<bool()>& hasMeta,
    const std::function<std::string()>& getMeta, std::vector<StructureRecord>& structures, int& next,
    const std::function<int(const glm::vec3& pos, const glm::vec3& color, float intensity, float radius)>& addLight,
    const std::function<bool(int id)>& removeLight) {
    RegistryLoadReport rep;
    rep.decision = gate.ask(storePresent, database, hasMeta);
    if (rep.decision != RegistryReadGate::Decision::Read) return rep;
    try {
        const nlohmann::json j = nlohmann::json::parse(getMeta());
        // the entries being replaced give their lights back first (a registry read over a live one must not leave them)
        if (removeLight)
            for (const auto& old : structures)
                for (const auto& l : old.lights)
                    if (l.is_object() && l.value("id", -1) >= 0 && removeLight(l["id"].get<int>())) ++rep.replacedLightsRemoved;
        rep.replaced = structures.size();
        structures.clear();
        for (const auto& e : j.at("structures")) {
            StructureRecord s;
            s.id = e.at("id").get<int>();
            s.lo = {e["lo"][0].get<int>(), e["lo"][1].get<int>(), e["lo"][2].get<int>()};
            s.hi = {e["hi"][0].get<int>(), e["hi"][1].get<int>(), e["hi"][2].get<int>()};
            s.floor = e.at("floor").get<int>();
            if (e.contains("foot") && e["foot"].is_array() && e["foot"].size() == 4) {
                s.hasFoot = true;
                s.footLo = {e["foot"][0].get<int>(), e["foot"][1].get<int>()};
                s.footHi = {e["foot"][2].get<int>(), e["foot"][3].get<int>()};
            }
            if (e.contains("lights") && addLight)   // F7.21c: re-registered (light ids are per session)
                for (const auto& l : e["lights"]) {
                    nlohmann::json r = l;
                    const auto& p = l["pos"];
                    const auto& c = l["color"];
                    r["id"] = addLight(glm::vec3(p[0].get<float>(), p[1].get<float>(), p[2].get<float>()),
                                       glm::vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>()), l.value("intensity", 1.0f),
                                       l.value("radius", 1.0f));
                    s.lights.push_back(r);
                }
            if (e.contains("props")) s.props = e["props"];   // F7.21d: placed-object ids (the props persist themselves)
            if (e.contains("fixtures")) s.fixtures = e["fixtures"];   // F7.21e
            structures.push_back(s);
        }
        next = j.value("next", int(structures.size()) + 1);
        rep.read = true;
        rep.structures = structures.size();
        for (const auto& s : structures) rep.lights += s.lights.size();
    } catch (const std::exception& e) {
        rep.error = e.what();
    }
    return rep;
}

struct RegistryForgetReport {
    size_t structures = 0;      ///< in-memory entries that went
    size_t lightsRemoved = 0;   ///< of their lights, the ones the light store gave back
};

/// A NEW WORLD BEGINS (a boot). The 33rd audit: the boot reset the gate but left the registry in memory, so a world
/// with NO saved registry booted after another kept the previous world's entries (the gate answers Absent and reads
/// nothing) - their lights shown in it and saved into it. What a boot does to the registry is this function, called by
/// VoxFoundWorld::voxFoundBoot and run by VoxFoundSiteSnapshotTest.
inline RegistryForgetReport forgetStructureRegistry(RegistryReadGate& gate, std::vector<StructureRecord>& structures, int& next,
                                                    const std::function<bool(int id)>& removeLight) {
    RegistryForgetReport rep;
    rep.structures = structures.size();
    if (removeLight)
        for (const auto& st : structures)
            for (const auto& l : st.lights)
                if (l.is_object() && l.value("id", -1) >= 0 && removeLight(l["id"].get<int>())) ++rep.lightsRemoved;
    structures.clear();
    next = 1;   // a new world's ids start again (a saved registry sets its own "next" when it is read)
    gate.reset();
    return rep;
}

// ---- the box snapshot --------------------------------------------------------------------------------------------------

using ChunkKey = std::tuple<int, int, int>;
inline ChunkKey chunkKey(const glm::ivec3& c) { return std::make_tuple(c.x, c.y, c.z); }

/// What the snapshot needs of a store. Indices are valid for the one call the host is handed to.
struct SiteSnapshotHost {
    std::function<size_t()> chunkCount;                        ///< resident chunks
    std::function<glm::ivec3(size_t)> chunkCoord;              ///< engine chunk coordinate of resident chunk i
    std::function<const BlockStore*(size_t)> chunkStore;       ///< its voxels
    std::function<bool(size_t)> chunkEdited;                   ///< its "differs from the generator" mark
    std::function<int(const glm::ivec3&)> indexOf;             ///< resident index of a chunk, -1 = not resident
    /// writes `kept` over resident chunk i; returns the voxels that changed (the mark is set by setEdited after it)
    std::function<size_t(size_t, const BlockStore& kept)> writeChunk;
    std::function<void(size_t, bool)> setEdited;
    /// chunks that are NOT resident but hold changes (the editor: the stream cache's keys). May be null.
    std::function<std::vector<ChunkKey>()> awayKeys;
    /// a snapshot chunk that is no longer resident: its away copy is put right (keptEdited false = it was the
    /// generator's before the job: the away copy goes, the chunk generates again when it returns). May be null.
    std::function<void(const ChunkKey&, const BlockStore& kept, bool keptEdited)> putAway;
};

class SiteSnapshot {
public:
    struct Kept {
        BlockStore store;
        bool edited = false;
        bool arrived = false;   ///< kept when the chunk ENTERED the region during the job (extend), not at take
    };
    bool taken = false;
    std::map<ChunkKey, Kept> chunks;
    std::set<ChunkKey> editedBefore;   ///< chunks OUTSIDE the box already edited when first seen (resident or away)
    std::set<ChunkKey> known;          ///< every resident chunk seen so far (take + each extend)
    std::set<int> structureIds;
    int structureNext = 1;
    size_t bytes = 0;
    glm::ivec3 chunkLo{0}, chunkHi{-1};   ///< the box, engine chunks, inclusive
    int arrivals = 0;                    ///< chunks kept by extend

    static int chunkOfCube(int v) { return v >= 0 ? v / kChunkM : -((-v + kChunkM - 1) / kChunkM); }
    bool inBox(const glm::ivec3& c) const {
        return !(glm::any(glm::lessThan(c, chunkLo)) || glm::any(glm::greaterThan(c, chunkHi)));
    }
    void clear() { *this = SiteSnapshot{}; }

    /// Keeps every resident chunk touching the inclusive cube box as the store holds it, with its mark, and the
    /// registry's ids. Returns the chunks kept.
    int take(const SiteSnapshotHost& h, const glm::ivec3& minCube, const glm::ivec3& maxCube,
             const std::vector<StructureRecord>& structures, int nextStructureId) {
        clear();
        chunkLo = {chunkOfCube(minCube.x), chunkOfCube(minCube.y), chunkOfCube(minCube.z)};
        chunkHi = {chunkOfCube(maxCube.x), chunkOfCube(maxCube.y), chunkOfCube(maxCube.z)};
        const size_t n = h.chunkCount ? h.chunkCount() : 0;
        for (size_t i = 0; i < n; ++i) {
            const glm::ivec3 c = h.chunkCoord(i);
            const ChunkKey key = chunkKey(c);
            known.insert(key);
            const bool edited = h.chunkEdited && h.chunkEdited(i);
            if (!inBox(c)) {
                if (edited) editedBefore.insert(key);
                continue;
            }
            keep(key, *h.chunkStore(i), edited, false);
        }
        if (h.awayKeys)
            for (const ChunkKey& k : h.awayKeys()) editedBefore.insert(k);
        for (const auto& st : structures) structureIds.insert(st.id);
        structureNext = nextStructureId;
        taken = true;
        return static_cast<int>(chunks.size());
    }

    /// CHUNKS THAT BECOME RESIDENT DURING THE JOB (the 32nd audit, gap 1b). Call whenever the region's membership
    /// has changed and BEFORE anything can write into the new chunks (the editor: at the end of every switch-on's
    /// load, which is where a stream shift's chunks arrive; the test world: when a hidden chunk is shown). A chunk of
    /// the box that is resident now and was never kept is kept as it arrived - no site write can have reached it,
    /// because a write into a chunk the region does not hold is dropped; a chunk that was kept, left and came back is
    /// NOT kept again (its first copy is the pre-job one). A chunk outside the box that arrives already edited (a
    /// saved chunk) is not a change of this job. Returns the chunks kept by this call.
    int extend(const SiteSnapshotHost& h) {
        if (!taken) return 0;
        int added = 0;
        const size_t n = h.chunkCount ? h.chunkCount() : 0;
        for (size_t i = 0; i < n; ++i) {
            const glm::ivec3 c = h.chunkCoord(i);
            const ChunkKey key = chunkKey(c);
            if (!known.insert(key).second) continue;   // seen before: whatever it holds now is not "as it arrived"
            const bool edited = h.chunkEdited && h.chunkEdited(i);
            if (!inBox(c)) {
                if (edited) editedBefore.insert(key);
                continue;
            }
            if (chunks.count(key)) continue;
            keep(key, *h.chunkStore(i), edited, true);
            ++added;
        }
        arrivals += added;
        return added;
    }

    /// Writes every kept chunk back (resident: host.writeChunk + its mark; gone from the region: host.putAway) and
    /// counts what changed since the snapshot and is not in it. The snapshot is left as it is (clear() after the
    /// registry has been trimmed).
    ChunkManager::VoxFoundBoxUndoStats restoreVoxels(const SiteSnapshotHost& h) const {
        ChunkManager::VoxFoundBoxUndoStats out;
        if (!taken) return out;
        out.ran = true;
        out.chunksSnapshotted = static_cast<int>(chunks.size());
        out.chunksAddedOnArrival = arrivals;
        out.snapshotBytes = bytes;
        for (const auto& [key, kept] : chunks) {
            const glm::ivec3 cc(std::get<0>(key), std::get<1>(key), std::get<2>(key));
            const int i = h.indexOf(cc);
            if (i < 0) {
                // the chunk left the region while the job ran (a stream shift)
                ++out.chunksLeftRegion;
                if (h.putAway) h.putAway(key, kept.store, kept.edited);
                continue;
            }
            const size_t changed = h.writeChunk(size_t(i), kept.store);
            h.setEdited(size_t(i), kept.edited);   // the write marks it edited; it is what it was
            if (changed == 0) continue;
            ++out.chunksRestored;
            out.voxelsRestored += static_cast<long long>(changed);
        }
        // what changed since the snapshot and is NOT in it: counted, not undone
        const size_t n = h.chunkCount ? h.chunkCount() : 0;
        for (size_t i = 0; i < n; ++i) {
            const ChunkKey key = chunkKey(h.chunkCoord(i));
            if (h.chunkEdited && h.chunkEdited(i) && !editedBefore.count(key) && !chunks.count(key)) ++out.chunksChangedOutside;
        }
        if (h.awayKeys)
            for (const ChunkKey& k : h.awayKeys())
                if (!editedBefore.count(k) && !chunks.count(k)) ++out.chunksChangedOutside;
        return out;
    }

    /// The registry: every entry made since the snapshot goes, with whatever it still owns (null remover = that
    /// store is not there; nothing of the kind is counted).
    /// PORT(voxfound) the building record: removeRecord(entry id) takes the entry's placed-object RECORD with it (the
    /// record only - the voxels were written back by restoreVoxels; PlacedObjectManager::removeSinkStructureRecord).
    /// Not counted in `out` (the lazy realizer forgets the job's records itself and counts them).
    void trimStructures(std::vector<StructureRecord>& structures, int& next, const std::function<bool(int)>& removeLight,
                        const std::function<bool(const std::string&)>& removeProp,
                        const std::function<bool(const std::string&)>& removeFixture, ChunkManager::VoxFoundBoxUndoStats& out,
                        const std::function<bool(int)>& removeRecord = nullptr) const {
        if (!taken) return;
        std::vector<StructureRecord> keepList;
        for (const auto& st : structures) {
            if (structureIds.count(st.id)) {
                keepList.push_back(st);
                continue;
            }
            ++out.structuresRemoved;
            if (removeLight)
                for (const auto& l : st.lights)
                    if (l.is_object() && l.value("id", -1) >= 0 && removeLight(l["id"].get<int>())) ++out.structureLightsRemoved;
            if (removeProp)
                for (const auto& p : st.props)
                    if (p.is_string() && removeProp(p.get<std::string>())) ++out.structurePropsRemoved;
            if (removeFixture)
                for (const auto& f : st.fixtures)
                    if (f.is_string() && removeFixture(f.get<std::string>())) ++out.structureFixturesRemoved;
            if (removeRecord) removeRecord(st.id);
        }
        structures.swap(keepList);
        next = structureNext;
    }

private:
    void keep(const ChunkKey& key, const BlockStore& store, bool edited, bool arrived) {
        Kept k;
        k.store = store;
        k.edited = edited;
        k.arrived = arrived;
        bytes += k.store.memoryBytes();
        chunks.emplace(key, std::move(k));
    }
};

/// The editor's store as a snapshot host: the region (RegionEdit), the stream cache (edited chunks that left the
/// region, codec v3 by chunk) and the region palette the cache is encoded with. afterWrite(i, stats) runs for every
/// chunk whose voxels a write-back changed (the editor: occupancy / LOD / face-builder bookkeeping). References are
/// held: the host must not outlive them.
inline SiteSnapshotHost regionEditSnapshotHost(RegionEdit& edit, std::map<ChunkKey, std::vector<uint8_t>>& streamCache,
                                               const std::vector<std::string>& palette,
                                               std::function<void(size_t, const RegionEdit::Stats&)> afterWrite,
                                               std::function<void(const std::string&)> warn = nullptr) {
    SiteSnapshotHost h;
    h.chunkCount = [&edit] { return edit.chunkCount(); };
    h.chunkCoord = [&edit](size_t i) { return edit.chunk(i).chunk; };
    h.chunkStore = [&edit](size_t i) { return &edit.chunk(i).store; };
    h.chunkEdited = [&edit](size_t i) { return edit.chunk(i).edited; };
    h.indexOf = [&edit](const glm::ivec3& c) { return edit.indexOf(c); };
    h.writeChunk = [&edit, afterWrite](size_t i, const BlockStore& kept) {
        // RegionEdit::loadChunk - the exact incremental rebuild a loaded save goes through
        const RegionEdit::Stats st = edit.loadChunk(i, kept);
        if (st.voxelsChanged != 0 && afterWrite) afterWrite(i, st);
        return st.voxelsChanged;
    };
    h.setEdited = [&edit](size_t i, bool e) { edit.setEdited(i, e); };
    h.awayKeys = [&streamCache] {
        std::vector<ChunkKey> keys;
        for (const auto& kv : streamCache) keys.push_back(kv.first);
        return keys;
    };
    h.putAway = [&streamCache, &palette, warn](const ChunkKey& key, const BlockStore& kept, bool keptEdited) {
        // its copy in the stream cache is put right - gone when the chunk was the generator's before the job (it is
        // generated again when it returns), the kept voxels when it was already edited
        if (!keptEdited) {
            streamCache.erase(key);
            return;
        }
        std::string err;
        // merge with main (TreeSystemPlan 3.1): every chunk-blob encode goes through the edit-layer codec; no base =
        // the full snapshot, byte-identical to the BlockStore codec this called before
        std::vector<uint8_t> blob = encodeEditLayer(kept, nullptr, palette, &err);
        if (!blob.empty()) streamCache[key] = std::move(blob);
        else if (warn) warn("site undo: chunk " + std::to_string(std::get<0>(key)) + "," + std::to_string(std::get<1>(key)) + "," +
                            std::to_string(std::get<2>(key)) + " left the region and its kept copy could not be encoded: " + err);
    };
    return h;
}

}  // namespace Phyxel::Core::VoxFound
