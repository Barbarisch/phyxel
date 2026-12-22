// docs/archive/VoxFoundMerge.md step 4, miss 3: water a main-made world STORES (the v2 water section of each PXB2 chunk blob)
// must reach the switched world's span store, as main's chunk load gave it. Red on the merge rehearsal: the fill took
// the generator's spans for every chunk, so WaterBench_Small's / WaterBench_Scenes' ponds read 0 m^3 in the record.
#include <gtest/gtest.h>
#include <cstring>
#include "core/voxfound/StorageLab.h"

using namespace Phyxel::Core::VoxFound;

namespace {
// A PXB2 blob as main writes it: a stone floor (cubes y 0..13) and the given water spans in the v2 section.
std::vector<uint8_t> blobWithSpans(const Phyxel::WaterSpanList& spans) {
    V1ChunkRows rows;
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z)
            for (int y = 0; y < 14; ++y) rows.cubes.push_back({glm::ivec3(x, y, z), "Stone"});
    std::vector<uint8_t> b = encodePxb2FromRows(rows);   // ends with u32 0 (an empty water section)
    b.resize(b.size() - 4);
    auto u32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) b.push_back(uint8_t(v >> (8 * k))); };
    auto f32 = [&](float f) { uint32_t v; std::memcpy(&v, &f, 4); u32(v); };
    u32(uint32_t(spans.size()));
    for (const auto& s : spans) {
        b.push_back(s.x);
        b.push_back(s.z);
        f32(s.bottom);
        f32(s.top);
    }
    return b;
}
Phyxel::WaterSpanList generatorSpans() { return {{7, 9, 1.0f, 2.0f}}; }
}  // namespace

TEST(VoxFoundStoredSpans, StoredChunkCarriesItsSpans) {
    const Phyxel::WaterSpanList pond = {{4, 12, 14.0f, 16.5f}, {5, 12, 14.0f, 16.5f}};
    const std::vector<uint8_t> blob = blobWithSpans(pond);
    // the blob is a valid PXB2 chunk (the converter still reads it whole)
    BlockStore s;
    std::vector<std::string> names;
    std::string err;
    ASSERT_TRUE(convertPxb2(blob.data(), blob.size(), s, names, nullptr, &err)) << err;
    const Phyxel::WaterSpanList got = regionChunkSpans(&blob, generatorSpans);
    ASSERT_EQ(got.size(), 2u);
    for (size_t k = 0; k < 2; ++k) {
        EXPECT_EQ(got[k].x, pond[k].x);
        EXPECT_EQ(got[k].z, pond[k].z);
        EXPECT_FLOAT_EQ(got[k].bottom, pond[k].bottom);
        EXPECT_FLOAT_EQ(got[k].top, pond[k].top);
    }
}

TEST(VoxFoundStoredSpans, StoredDryChunkStaysDry) {   // stored with an empty section: no generated water appears
    const std::vector<uint8_t> blob = blobWithSpans({});
    EXPECT_TRUE(regionChunkSpans(&blob, generatorSpans).empty());
}

TEST(VoxFoundStoredSpans, UnstoredChunkGetsTheGenerator) {
    const Phyxel::WaterSpanList got = regionChunkSpans(nullptr, generatorSpans);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].x, 7);
}

TEST(VoxFoundStoredSpans, NotAPxb2BlobFallsBackToTheGenerator) {
    const std::vector<uint8_t> junk = {1, 2, 3, 4, 5};
    EXPECT_EQ(regionChunkSpans(&junk, generatorSpans).size(), 1u);
    Phyxel::WaterSpanList out;
    EXPECT_FALSE(pxb2WaterSpans(junk.data(), junk.size(), out));
}
