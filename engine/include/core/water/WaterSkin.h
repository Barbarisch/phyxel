#pragma once

#include "core/water/WaterCore.h"
#include "core/water/WaterSurfaceMesh.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// WaterCore §51.4 S3 - the far SKIN (docs/WaterCore.md 51.4): recorded water beyond the record tiles (s_locality.drawM) drawn as
// coarse surface fields - the pond surface's own mesh, tiler, shader and material - on clipmap rings whose cell doubles with
// distance, built from a SUMMARY of the record per 4 x 4 m world cell.
//
//   the record (spans) --summarize--> 4 m cells, kept per chunk column (a storage unit: no cell straddles one)
//                      --rings------> per level k (cell base x 2^k, N x N round the viewer), one field per world tile of 36 cells
//
// A cell's look is a function of world position and the record alone: the 4 m cells are world-aligned, a coarser cell aggregates
// its world-aligned children (wet when at least half its columns are, its top their highest), a field is a world tile. The camera
// decides only WHICH level draws a place (cost), never what a level's cell holds.
namespace Phyxel::Core::Water {

constexpr int kSkinCellM = 4;            ///< the summary's cell (m): divides the record tile (8) and the chunk (32)
constexpr int kSkinCellsPerChunk = 8;    ///< 32 / 4

/// One summary cell: `wet` = its wet world columns (a 4 m cell holds 16; an aggregate up to its area), the highest run top and
/// the lowest run bottom over them (+-1e30 when dry), and the rectangle they span. A drawn cell covers that rectangle only, and is
/// drawn when at least half the rectangle is wet: a straight shore lies exactly on the shore at any cell size; two waters far apart
/// in one coarse cell (a sparse rectangle) are not joined into one sheet.
struct SkinCell {
    int wet = 0;
    float top = -1e30f, bottom = 1e30f;
    int64_t depthUm = 0;   ///< §64: the wet columns' water thickness summed in MICROMETRES (drawn as the mean, not the deepest column);
                           ///< an integer so the sum is the same in any order - per chunk or whole (TheSummaryIsTheSamePerChunkAndWhole)
    int x0 = 0, z0 = 0, x1 = -1, z1 = -1;   ///< the wet columns' extent (world columns, inclusive; x1 < x0 when dry)
    uint16_t cols = 0;   ///< 51.6: a 4 m cell's wet columns, bit (x mod 4) + 4 (z mod 4) (0 in the 8-32 m aggregates)
    uint16_t sub = 0;    ///< 51.6: WaterSkin::aggregate's answer - the cell's 4 x 4 sub-cells (each a quarter of its side) at least half wet
    bool operator==(const SkinCell& o) const {
        return wet == o.wet && top == o.top && bottom == o.bottom && depthUm == o.depthUm && cols == o.cols
               && (wet == 0 || (x0 == o.x0 && z0 == o.z0 && x1 == o.x1 && z1 == o.z1));
    }
};

/// Adds the runs' columns into 4 m cells keyed by world cell index (floor division). A column is wet when one of its runs is at
/// least 1 mm thick (the surface extraction's own floor); its top is its highest such run's, its bottom its lowest.
void summarizeSkinCells(const std::vector<ColumnRuns>& runs, std::map<std::pair<int, int>, SkinCell>& out);

class WaterSkin {
public:
    struct Settings {
        bool on = true;               ///< ON: the owner, 2026-11-11, from the fly-out clip (51.4g); pinned by TheSkinShipsOn
        float farM = 1024.0f;         ///< the skin's reach (m, horizontal); cells whose centre is farther are not drawn. The engine sets
                                      ///< it from the far terrain's reach at a world's start (W6.1: the water drawn as far as the land)
        float genM = 1024.0f;         ///< W6.1: never-loaded chunk columns within this (m, horizontal, the column's nearest point) get
                                      ///< the GENERATOR's summary (the full flood, ~40 ms a column); every never-loaded column first gets a
                                      ///< SAMPLED one (one generator column per 4 m cell against the bake's level - cheap), replaced by the
                                      ///< generator's when it lands. Changes how exact a far shore is and how fast the reach fills, never
                                      ///< where water is drawn at sea or in a lake's middle
        int baseCellM = 4;            ///< level 0's cell: 4 or 8 (a level-0 cell must lie inside one 8 m record tile, or the seam moves)
        int ringCells = 64;           ///< N: cells per side of a level (a multiple of 4, so each level sits on the next one's lattice)
        int summariesPerCall = 32;    ///< chunk columns summarized per call, nearest first (bounds a frame; late, never blank)
        int generatorThreads = 2;     ///< step 2: workers for never-loaded columns (~35 ms a chunk column each, measured); read when the
                                      ///< source is set
        bool genCache = true;         ///< 51.16: the generator summaries cached per world (a file beside the world DB); pinned by
                                      ///< TheGenCacheShipsOn. Changes WHEN the skin is ready, never what it draws
    };
    static inline bool s_wholeCellsForTest = false;
    static inline bool s_maskInRangeForTest = false;
    static inline bool s_rectShoreForTest = false;
    /// §64 red control: a skin column's drawn thickness from the cell's DEEPEST column (the rule before §64), not its mean depth
    static inline bool s_deepestThicknessForTest = false;
    static inline bool s_volumeBoxMaskForTest = false;   ///< TEST ONLY: 51.7's red control - a cell masked when its centre is in a box (S3)     ///< TEST ONLY: 51.6's red control - the shore by the wet rectangle alone (S3)   ///< TEST ONLY: 51.5's red control - mask the tiles in range (S3), not the drawn ones   ///< TEST ONLY: the red control - a cell drawn whole when half its AREA is wet
    struct Stats {
        int levels = 0, fields = 0, wetCells = 0, ringCells = 0;
        int summaries = 0, summariesBuiltLastCall = 0, pending = 0, fieldsRebuiltLastCall = 0;
        long summariesBuilt = 0;
        int genPending = 0;           ///< step 2: chunk columns queued on (or in) the generator worker
        int maskTiles = 0;            ///< 51.5: record tiles the skin leaves to the record (the ones that draw)
        long genBuilt = 0;            ///< step 2: summaries made from the generator
        int genHeld = 0;              ///< step 2: summaries held that came from the generator (sampled ones included)
        long sampledBuilt = 0;        ///< W6.1: summaries made from the sampled source
        int sampledHeld = 0;          ///< W6.1: summaries held that are sampled (not yet replaced by the generator's)
        long upgrades = 0;            ///< W6.1: sampled summaries replaced by the generator's
        double msLastCall = 0.0, msMax = 0.0;
        int fieldsExaminedLastCall = 0;   ///< 58 item 1: field tiles walked - the work, changed or not
        long cellsAggregatedLastCall = 0; ///< 58 item 1: cells aggregated (a cell copied from its field unchanged is not counted)
        double msScan = 0.0, msRead = 0.0, msBuild = 0.0, msFields = 0.0;   ///< 58 item 1: the last call by part (up to the summary loop; the record reads; the summaries; the fields)
        int scannedLastCall = 0;          ///< 58 item 1: chunk columns the summary scan walked
        long countWalkedLastCall = 0;     ///< 58 item 1: summaries walked to recount genHeld / sampledHeld
        long writeWalkedLast = 0;         ///< 58 item 1: summaries the last spansWritten walked
    };
    using Reader = std::function<void(const glm::ivec3&, const glm::ivec3&, std::vector<ColumnRuns>&)>;
    struct Inputs {
        glm::vec3 view{0.0f};
        float drawM = 48.0f;                  ///< the record tiles' radius
        bool recordTilesOn = true;            ///< false: no record tiles are drawn, the skin masks none
        int recordTileM = 8;
        /// 51.5 (S4 step 1): the record tiles that DRAW (built at least once - a stale one keeps its last field), as (tx, tz). The
        /// skin masks exactly these: a tile in range but not yet built is the skin's until its build turn (late, never a hole).
        /// Null: the tiles in range (refreshRecordTiles' own test) - the S3 rule.
        const std::vector<std::pair<int, int>>* recordDrawn = nullptr;
        const Reader* reader = nullptr;       ///< the record (null: the skin draws nothing)
        uint64_t spanRevision = 0;            ///< any change: the summaries held are re-read (nearest first)
        uint64_t residentGlobal = 0;          ///< 32.4: the resident set's stamp - when it moves, each summary's column stamp is asked
        const std::function<uint64_t(int, int)>* residentColumn = nullptr;
        const std::vector<std::pair<glm::ivec3, glm::ivec3>>* volumeBoxes = nullptr;   ///< live volumes draw their own columns
        uint64_t volumeBoxesRevision = 0;
        /// 51.7: whether a live volume DRAWS world column (x, z) itself - inside its box and not in one of its RECORDED tiles (the
        /// record's to draw: the record tiles near, the skin beyond them). Null: the boxes alone. Asked per sub-cell (a quarter of the
        /// cell's side; 8 m at 32 m cells - a tile), only for cells that meet a box. volumeBoxesRevision must change when it does.
        std::function<bool(int, int)> volumeDraws;
        std::function<WaterLookPacked(int, int, float)> look;   ///< the body's look at a world column
        /// 51.4f (step 3): the world's STORED chunks. Only edited chunks are saved (a pristine one regenerates identically), so a
        /// chunk column with nothing resident is the generator's water EXCEPT in its stored chunks: `storedChunks` lists their y
        /// (chunk coords; a cheap ask, no decode), `storedRuns` reads one's water (world runs; decodes it - edited columns only, a
        /// few a call). Both on the calling thread. Null: every non-resident column is the generator's (an edit made, saved and
        /// unloaded shows the generator's water - 51.4 item 7). `storedChunks` answers a whole box of chunk columns at once
        /// (cx0, cz0, cx1, cz1 inclusive -> the stored chunks' coords) - one query a scan.
        const std::function<void(int, int, int, int, std::vector<glm::ivec3>&)>* storedChunks = nullptr;
        const std::function<void(int, int, int, std::vector<ColumnRuns>&)>* storedRuns = nullptr;
    };
    static constexpr int kStoredReadsPerCall = 4;   ///< 51.4f: edited non-resident chunk columns read per call
    static constexpr int kYLo = -128, kYHi = 1023;   ///< the band a chunk column's summary reads (chunks y -4..31)
    static constexpr int kMaxLevels = 8;
    static constexpr int kSourceBit = 0x20000000;    ///< a skin field's source (record tiles: 0x40000000; volumes count up from 1)
    static bool isSkinField(const WaterSurfaceField& f) { return f.source > 0 && (f.source & kSourceBit) != 0 && (f.source & 0x40000000) == 0; }

    WaterSkin();
    ~WaterSkin();
    WaterSkin(const WaterSkin&) = delete;
    WaterSkin& operator=(const WaterSkin&) = delete;
    /// 51.4 step 2: a chunk column with NO resident chunk is summarized from the generator's water (generatedWaterRuns) on worker
    /// threads. `factory` is called once per worker, here (the caller's thread): each source it returns is used by its worker ALONE,
    /// so it must share nothing mutable with the others or the main thread (each its own generator copy: WorldGenerator memoizes).
    /// Null: none (such a column reads the record, which holds nothing there). Replacing it drops every summary the old one made. A
    /// column that becomes resident is re-read from the record; one that stops being resident keeps its record summary until the
    /// generator's arrives.
    using GeneratorSource = std::function<void(const glm::ivec2&, std::vector<ColumnRuns>&)>;
    using GeneratorFactory = std::function<GeneratorSource()>;
    /// W6.1: `sampled` (optional) makes the SAMPLED source (sampledWaterRuns: cheap, coarse at the shore) - its jobs are served
    /// before the generator's, so the whole reach fills fast and the generator's replace them within Settings::genM.
    void setGeneratorSource(GeneratorFactory factory, int threads = 2, GeneratorFactory sampled = nullptr);
    bool hasGeneratorSource() const { return static_cast<bool>(m_worker); }
    bool hasSampledSource() const;
    /// 51.16: a per-world cache FILE of the generator's summaries (a pure cache: never part of the save, deletable). `key` names
    /// what made them (generatedWaterCacheKey: the recipe + kGeneratedWaterVersion); a file with another key is ignored and
    /// rewritten. Loaded on its own thread; generator jobs wait for it, then the kGenCacheVerify cached columns nearest the viewer
    /// are regenerated and compared bit-exact - any difference drops the whole file (code changed without the version bump).
    /// A column with STORED (edited) chunks never uses or writes the cache (its summary is the generator's runs with the stored
    /// chunks cut in, 51.4f). New generator summaries are appended in batches. Empty path: off. Call after setGeneratorSource
    /// (which flushes and closes any cache: a cache belongs to its source).
    void setGeneratorCache(const std::string& path, uint64_t key);
    void flushGeneratorCache();   ///< appends the summaries not yet written (also on close and every kGenCacheBatch)
    enum GenCacheState { GcOff = 0, GcLoading, GcVerifying, GcLoaded, GcRejectedKey, GcRejectedVerify, GcNone };
    static const char* genCacheStateName(int s);
    struct GenCacheStats {
        int state = GcOff;
        long columnsLoaded = 0;   ///< summaries read from the file
        long hits = 0;            ///< summaries taken from the cache (no generator job)
        long misses = 0;          ///< generator jobs asked while a cache was in use
        long bypassedStored = 0;  ///< columns with stored chunks: the generator + stored path, never the cache
        long written = 0;         ///< summaries appended to the file
        int verified = 0;         ///< cached columns regenerated and compared at load
        double loadMs = 0.0;      ///< the file read (on the loader thread)
        long fileBytes = 0;
    };
    const GenCacheStats& genCacheStats() const { return m_gcStats; }
    static constexpr int kGenCacheVerify = 2;
    static constexpr int kGenCacheBatch = 64;
    void update(const Settings& s, const Inputs& in);
    const std::vector<const WaterSurfaceField*>& fields() const { return m_out; }
    const Stats& stats() const { return m_stats; }
    /// what the skin draws at world (x, z): the drawn top (false = the skin draws nothing here); `claims` = how many skin fields do
    bool drawnAt(float x, float z, float& top, int* claims = nullptr) const;
    /// the summary's 4 m cell (cx, cz) (false: its chunk column is not summarized)
    bool cellAt(int cx, int cz, SkinCell& out) const;
    /// 51.6: the wet columns in the s x s world square at (wx, wz) (s a power of two, the square aligned to s), from the summaries
    int wetIn(long wx, long wz, long s) const;
    void clear();   ///< drops every summary and field (the generator source stays)
    /// §56: the core wrote the record (WaterCoreManager::writeSpans; the revision went before -> after): a summary up to date before
    /// the write and not in a touched chunk column (`touched`: keys (cx << 32) | cz) stays up to date - the record tiles' rule (29 S4).
    /// Any other revision change (another writer) still re-reads every summary.
    void spansWritten(uint64_t before, uint64_t after, const std::unordered_set<uint64_t>& touched);

private:
    // per chunk column: the 4 m cells and the 8 / 16 / 32 m aggregates above them (8x8 + 4x4 + 2x2 + 1)
    struct Summary {
        SkinCell cells[85];
        uint64_t spanRev = ~0ull, res = ~0ull;
        bool built = false;
        bool fromGen = false;     // step 2: made from the generator (the column had no resident chunk)
        bool requested = false;   // step 2: queued on the generator worker (the generator's summary)
        bool sampled = false;     // W6.1: built from the sampled source (fromGen is true too)
        bool requestedS = false;  // W6.1: a sampled job queued
        bool reread = false;      // 58 item 1: its chunks came or went - read again (was spanRev = ~0)
        std::vector<int> storedCy;            // 51.4f: its stored (edited) chunks' y - their water replaces the generator's there
        std::vector<ColumnRuns> storedRuns;   // 51.4f: their water, held until the generator's arrives
        uint64_t version = 0;
    };
    static constexpr int kPyrOffset[4] = {0, 64, 80, 84};
    std::unordered_map<uint64_t, Summary> m_sum;
    uint64_t m_resSeen = ~0ull;
    uint64_t m_sumVersion = 0;               // bumped whenever a summary's cells change
    void buildSummary(int ccx, int ccz, Summary& s, const std::vector<ColumnRuns>& runs);
    struct Worker;
    std::unique_ptr<Worker> m_worker;
    struct GenCache;                          // 51.16
    std::unique_ptr<GenCache> m_gc;
    GenCacheStats m_gcStats;
    uint64_t m_genEpoch = 0;
    bool aggregate(int level, int sizeM, long gx, long gz, SkinCell& out) const;
    bool aggregateCell(int level, int sizeM, long gx, long gz, SkinCell& out) const;   // the cell without its sub-cells   // the cell of size sizeM at world cell index (gx, gz)

    struct FieldEntry { WaterSurfaceField field; bool wetAny = false; };
    std::map<std::tuple<int, int, int>, FieldEntry> m_fieldMap;   // (level, tile x, tile z)
    std::vector<const WaterSurfaceField*> m_out;
    uint64_t m_fieldVersion = 0;
    struct Key {
        glm::vec3 view{0.0f}; float drawM = 0.0f, farM = 0.0f; int base = 0, n = 0; bool rec = false; uint64_t sumVersion = 0, boxRev = 0;
        bool operator==(const Key& o) const {
            return view == o.view && drawM == o.drawM && farM == o.farM && base == o.base && n == o.n && rec == o.rec && sumVersion == o.sumVersion && boxRev == o.boxRev;
        }
    };
    Key m_key; bool m_keyValid = false;
    struct LevelKey {
        long gx0 = 0, gz0 = 0, hx0 = 0, hz0 = 0; uint64_t mask = 0; bool valid = false;
        bool operator==(const LevelKey& o) const { return valid && o.valid && gx0 == o.gx0 && gz0 == o.gz0 && hx0 == o.hx0 && hz0 == o.hz0 && mask == o.mask; }
    };
    std::vector<LevelKey> m_levelKeys;
    long m_maskTiles[4] = {0, -1, 0, -1};   // level 0's tiles under the record mask (x0, x1, z0, z1)
    // 58 item 1: the volumes' revision and boxes seen last call - a change walks only the fields meeting the old or the new boxes
    uint64_t m_volRev = 0; bool m_volRevValid = false;
    // 58 item 1: the chunk columns whose summary changed since the last field pass (a write's or a source's summary): only the cells
    // over them are walked. m_sumAllEpoch bumps when every summary may have changed (a new generator source) - a whole walk
    std::vector<uint64_t> m_sumChanged; uint64_t m_sumAllEpoch = 0;
    // 58 item 1: chunk columns a core write touched while the scan was valid - re-read without a whole scan of the reach
    std::vector<uint64_t> m_writeStale;
    // 58 item 1: a record summary is up to date when built at or after m_bulkRev (the last revision change no spansWritten
    // reported) and its column was not written after it (m_touchedAt: chunk column -> the write's revision). spansWritten walked
    // every summary to advance its revision instead - ~70k entries at 4 km, ~4.7 ms of every tile a live patch recorded
    uint64_t m_bulkRev = 0;
    std::unordered_map<uint64_t, uint64_t> m_touchedAt;
    bool upToDate(uint64_t key, const Summary& sm) const;
    std::vector<std::pair<glm::ivec3, glm::ivec3>> m_volBoxesPrev;
    // the summary scan's inputs (it runs only when one moved, or work is pending)
    bool m_scanValid = false; long m_scanCx = 0, m_scanCz = 0; uint64_t m_scanSpanRev = 0, m_scanResGen = 0, m_resGen = 0; float m_scanReach = 0.0f; int m_lastPending = 0;
    Stats m_stats;
};

}  // namespace Phyxel::Core::Water
