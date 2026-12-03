// docs/VoxelFoundationPlan.md F7.13 X1 -- centre sampling partitions a cube at every level.
#include <gtest/gtest.h>

#include <map>
#include <tuple>

#include <cstdio>
#include <set>
#include <string>

#include "core/voxfound/MicroVoxelRelation.h"
#include "core/voxfound/PlacementToVoxels.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/WorldReads.h"

using Phyxel::Core::VoxFound::placementVoxels;

namespace {
std::map<std::tuple<int, int, int>, int> countAll(glm::ivec3 cube, int level) {
    std::map<std::tuple<int, int, int>, int> n;
    std::vector<glm::ivec3> out;
    const int subs = level >= 1 ? 3 : 1, micros = level >= 2 ? 3 : 1;
    for (int sx = 0; sx < subs; ++sx)
        for (int sy = 0; sy < subs; ++sy)
            for (int sz = 0; sz < subs; ++sz)
                for (int mx = 0; mx < micros; ++mx)
                    for (int my = 0; my < micros; ++my)
                        for (int mz = 0; mz < micros; ++mz) {
                            out.clear();
                            placementVoxels(cube, level, {sx, sy, sz}, {mx, my, mz}, out);
                            for (const auto& v : out) ++n[{v.x, v.y, v.z}];
                        }
    return n;
}
}  // namespace

TEST(VoxFoundPlacementToVoxels, EveryLevelPartitionsTheCube) {
    for (const glm::ivec3 cube : {glm::ivec3(0), glm::ivec3(8132, 27, 68), glm::ivec3(-5, -1, -9)}) {
        for (int level = 0; level <= 2; ++level) {
            const auto n = countAll(cube, level);
            ASSERT_EQ(n.size(), 512u) << "level " << level;
            for (const auto& [v, c] : n) {
                ASSERT_EQ(c, 1) << "voxel covered " << c << " times, level " << level;
                const glm::ivec3 p(std::get<0>(v), std::get<1>(v), std::get<2>(v));
                ASSERT_TRUE(glm::all(glm::greaterThanEqual(p, cube * 8)) && glm::all(glm::lessThan(p, cube * 8 + 8)));
            }
        }
    }
}

// Rehearsal merge (the first village, the third meeting with nine micro columns on eight voxel columns: the bridge's
// empty fifth cell, the paving's side restore, a door approach's centre column answering from the door stub's tread).
// THE ROUND TRIP, exhaustively over one cube, per axis: each micro cell placed ALONE through the placement path
// (placementVoxelsForPlacing into a BlockStore) and every micro cell of its row read back through
// WorldReads::occupiedMicro. Listed: the indices that do not read back (dropped) and the ones that read back as a
// neighbour too (aliased). The same for the ERASE mapping (placementVoxels, the partition), and for a COLUMN filled
// to each height (the top row that reads solid afterwards).
namespace {
using namespace Phyxel::Core::VoxFound;
constexpr int kChunkCubes = WorldReads::kChunkVoxels / kVoxelsPerMetre;   // an engine chunk in cubes (metres)
struct RoundTrip { std::set<int> dropped; std::set<std::pair<int, int>> aliased; };
RoundTrip roundTrip(glm::ivec3 cube, int axis, bool placing) {
    RoundTrip rt;
    const glm::ivec3 chunk(mvFloorDiv(cube.x, kChunkCubes), mvFloorDiv(cube.y, kChunkCubes), mvFloorDiv(cube.z, kChunkCubes));
    for (int m = 0; m < kMicroPerMetre; ++m) {
        BlockStore s{glm::ivec3(WorldReads::kChunkVoxels)};
        glm::ivec3 idx(1, 1, 1);   // an index that shares with no neighbour on the two other axes
        idx[axis] = m;
        std::vector<glm::ivec3> vox;
        const glm::ivec3 sub(idx.x / 3, idx.y / 3, idx.z / 3), mic(idx.x % 3, idx.y % 3, idx.z % 3);
        if (placing) placementVoxelsForPlacing(cube, 2, sub, mic, vox); else placementVoxels(cube, 2, sub, mic, vox);
        for (const auto& v : vox) s.set(v - chunk * WorldReads::kChunkVoxels, 1);
        const WorldReads r([&](glm::ivec3 c) { return c == chunk ? &s : nullptr; }, {chunk});
        for (int j = 0; j < kMicroPerMetre; ++j) {
            glm::ivec3 q = cube * kMicroPerMetre + idx;
            q[axis] = cube[axis] * kMicroPerMetre + j;
            const bool solid = r.occupiedMicro(q);
            if (j == m && !solid) rt.dropped.insert(m);
            if (j != m && solid) rt.aliased.insert({m, j});
        }
    }
    return rt;
}
std::string show(const RoundTrip& rt) {
    std::string s = "dropped {";
    for (int d : rt.dropped) s += " " + std::to_string(d);
    s += " } aliased {";
    for (const auto& [a, b] : rt.aliased) s += " " + std::to_string(a) + "->" + std::to_string(b);
    return s + " }";
}
}  // namespace

TEST(VoxFoundPlacementToVoxels, EveryMicroIndexAloneRoundTripsAsTheSharedRelationStates) {
    for (const glm::ivec3 cube : {glm::ivec3(5, 6, 7), glm::ivec3(-5, 3, -9)}) {
        for (int axis = 0; axis < 3; ++axis) {
            const RoundTrip place = roundTrip(cube, axis, /*placing=*/true), erase = roundTrip(cube, axis, /*placing=*/false);
            std::printf("[ 9-on-8 ] cube (%d,%d,%d) axis %c: PLACING %s ; the ERASE partition %s\n", cube.x, cube.y, cube.z, "xyz"[axis],
                        show(place).c_str(), show(erase).c_str());
            // what MicroVoxelRelation.h states: a cell reads back as itself and as every cell that answers from its voxel
            RoundTrip want;
            for (int m = 0; m < kMicroPerMetre; ++m)
                for (int j = 0; j < kMicroPerMetre; ++j)
                    if (j != m && voxelUnderMicroCentre(cube[axis] * kMicroPerMetre + j) == voxelUnderMicroCentre(cube[axis] * kMicroPerMetre + m)) want.aliased.insert({m, j});
            EXPECT_TRUE(place.dropped.empty()) << "a micro cell placed alone does not read back: " << show(place);
            EXPECT_EQ(place.aliased, want.aliased) << "the write and the read are not one relation on axis " << axis;
            // nine on eight: exactly one pair of neighbours shares a voxel (each way round), and it is the pair
            // (owner, owner + 1) the planners are told about
            EXPECT_EQ(place.aliased.size(), static_cast<size_t>(2 * (kMicroPerMetre - kVoxelsPerMetre)));
            for (const auto& [a, b] : place.aliased)
                EXPECT_TRUE(microColumnOwner(cube[axis] * kMicroPerMetre + std::max(a, b)) == cube[axis] * kMicroPerMetre + std::min(a, b)) << a << " " << b;
            // THE BIJECTION CLAIM (run first, red: 2 of 9 indices on every axis) - place one, read one - cannot hold
            // on nine-on-eight and is NOT asserted; what is asserted above is that the sharing is exactly the one
            // pair the shared relation names.
            // the erase partition: the owner of the shared pair holds no voxel centre (it erases nothing), and the
            // other of the pair erases the voxel both answer from
            std::set<int> wantDropped;
            for (int m = 0; m < kMicroPerMetre; ++m) if (microSharesVoxelWithLower(cube[axis] * kMicroPerMetre + m + 1)) wantDropped.insert(m);
            EXPECT_EQ(erase.dropped, wantDropped);
        }
        // a COLUMN filled from row 0 to row t (the paving's and the stoop's write): the top row that reads solid
        for (int t = 0; t < kMicroPerMetre; ++t) {
            const glm::ivec3 chunk(mvFloorDiv(cube.x, kChunkCubes), mvFloorDiv(cube.y, kChunkCubes), mvFloorDiv(cube.z, kChunkCubes));
            BlockStore s{glm::ivec3(WorldReads::kChunkVoxels)};
            std::vector<glm::ivec3> vox;
            for (int y = 0; y <= t; ++y) placementVoxelsForPlacing(cube, 2, glm::ivec3(0, y / 3, 0), glm::ivec3(1, y % 3, 1), vox);
            for (const auto& v : vox) s.set(v - chunk * WorldReads::kChunkVoxels, 1);
            const WorldReads r([&](glm::ivec3 c) { return c == chunk ? &s : nullptr; }, {chunk});
            int top = -1;
            for (int y = 0; y < kMicroPerMetre; ++y)
                if (r.occupiedMicro(cube * kMicroPerMetre + glm::ivec3(1, y, 1))) top = y;
            const int base = cube.y * kMicroPerMetre;
            if (top != t) std::printf("[ 9-on-8 ]   a column filled to row %d reads its top at row %d\n", t, top);
            EXPECT_EQ(base + top, microTopAsBuilt(base + t)) << "filled to " << t;
            EXPECT_EQ(microFeetAsBuilt(base + t + 1), base + top + 1);
        }
    }
}

// THE RED of the round trip, kept as the statement of what cannot be had: were micro cells and voxels one-to-one, no
// index would read back as a neighbour. Run first as EXPECT_EQ(aliased, 0u): RED, 6 of 27 (scratch
// rehearsal_pin_unit3.txt). Counted, and pinned at what nine-on-eight gives (never 0): one pair, both ways, an axis.
TEST(VoxFoundPlacementToVoxels, NineOnEightIsNotOneToOne) {
    size_t aliased = 0;
    for (int axis = 0; axis < 3; ++axis) aliased += roundTrip(glm::ivec3(5, 6, 7), axis, true).aliased.size();
    std::printf("[ 9-on-8 ] indices reading back as a neighbour too, the three axes together: %zu of %d\n", aliased, 3 * kMicroPerMetre);
    EXPECT_EQ(aliased, static_cast<size_t>(3 * 2 * (kMicroPerMetre - kVoxelsPerMetre))) << "two micro indices answer from one voxel on every axis - no more, no fewer";
}

TEST(VoxFoundPlacementToVoxels, LoneSizes) {
    std::vector<glm::ivec3> out;
    placementVoxels({0, 0, 0}, 0, {}, {}, out);
    EXPECT_EQ(out.size(), 512u);
    for (int s = 0; s < 3; ++s) {
        out.clear();
        placementVoxels({0, 0, 0}, 1, {s, s, s}, {}, out);
        EXPECT_TRUE(out.size() == 8u || out.size() == 27u) << out.size();   // 2 or 3 voxels per axis
    }
}
