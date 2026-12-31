// Named save slots (core/SaveSlots.h; feedback 2026-12-30 EndarSpire2: a Load screen needs a list of saves).
#include <gtest/gtest.h>

#include "core/SaveSlots.h"

#include <filesystem>

using namespace Phyxel::Core;
namespace fs = std::filesystem;

namespace {
struct TempProject {
    fs::path dir;
    TempProject() {
        dir = fs::temp_directory_path() / ("phyxel_saveslots_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
                                           "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~TempProject() { std::error_code ec; fs::remove_all(dir, ec); }
    std::string str() const { return dir.string(); }
};
}  // namespace

TEST(SaveSlotsTest, WriteListReadAndDeleteNewestFirst) {
    TempProject p;
    ASSERT_TRUE(SaveSlots::write(p.str(), "slot_a", {{"name", "Bridge"}, {"saved_at", "2026-12-30 10:00:00"}, {"playtime_s", 65.0}},
                                 {{"scene", "endar_spire"}}));
    ASSERT_TRUE(SaveSlots::write(p.str(), "slot_b", {{"name", "Cell"}, {"saved_at", "2026-12-30 11:00:00"}}, {{"scene", "brig"}}));
    const auto l = SaveSlots::list(p.str());
    ASSERT_EQ(l.size(), 2u);
    EXPECT_EQ(l[0].value("slot", ""), "slot_b") << "newest first";
    EXPECT_EQ(*SaveSlots::token(p.str(), "save.count"), "2");
    EXPECT_EQ(*SaveSlots::token(p.str(), "save.1.name"), "Bridge");
    EXPECT_EQ(*SaveSlots::token(p.str(), "save.1.playtime"), "1:05");
    EXPECT_EQ(*SaveSlots::token(p.str(), "save.5.exists"), "0");
    EXPECT_EQ(*SaveSlots::token(p.str(), "save.5.name"), "");
    EXPECT_EQ(SaveSlots::resolve(p.str(), "1"), "slot_a") << "a number is a list index";
    auto doc = SaveSlots::read(p.str(), "slot_a");
    ASSERT_TRUE(doc.has_value());
    EXPECT_EQ((*doc)["profile"].value("scene", ""), "endar_spire");
    EXPECT_TRUE(SaveSlots::remove(p.str(), "slot_a"));
    EXPECT_FALSE(SaveSlots::read(p.str(), "slot_a").has_value());
    EXPECT_EQ(SaveSlots::list(p.str()).size(), 1u);
}

TEST(SaveSlotsTest, RefusesNamesThatAreNotPlainFileNames) {
    TempProject p;
    std::string err;
    EXPECT_FALSE(SaveSlots::write(p.str(), "../escape", {}, {}, &err));
    EXPECT_FALSE(err.empty());
    EXPECT_FALSE(SaveSlots::write(p.str(), "", {}, {}));
    EXPECT_FALSE(SaveSlots::read(p.str(), "a/b").has_value());
    EXPECT_FALSE(SaveSlots::remove(p.str(), "..\\x"));
    EXPECT_EQ(SaveSlots::formatPlaytime(3725), "1:02:05");
}
