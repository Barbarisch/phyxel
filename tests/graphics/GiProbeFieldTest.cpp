#include <gtest/gtest.h>

#include "graphics/GiProbeField.h"

namespace {

using Phyxel::Graphics::GiProbeField;

TEST(GiProbeFieldTest, DefaultAndDiagnosticDispatchSizesStayExact) {
    EXPECT_EQ(GiProbeField::kPhases, 8u);
    EXPECT_EQ(GiProbeField::s_batchGroups, 8u);
    EXPECT_EQ(GiProbeField::dispatchProbeCount(8), 6912u);
    EXPECT_EQ(GiProbeField::dispatchGroupCount(8), 108u);
    EXPECT_EQ(GiProbeField::dispatchProbeCount(16), 3456u);
    EXPECT_EQ(GiProbeField::dispatchGroupCount(16), 54u);
    EXPECT_EQ(GiProbeField::dispatchProbeCount(32), 1728u);
    EXPECT_EQ(GiProbeField::dispatchGroupCount(32), 27u);
    EXPECT_EQ(GiProbeField::dispatchCommandCount(8, 0), 1u);
    EXPECT_EQ(GiProbeField::dispatchCommandCount(8, 8), 14u);
}

}  // namespace
