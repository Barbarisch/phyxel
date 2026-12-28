// Feedback 2026-12-28 (EndarSpire2): a promoted engine read shaders from the repo's live shaders/ folder, so a pull
// that deleted blur.frag.spv made it exit at start. A runtime now carries shaders/ beside its exe and the readers
// prefer that copy (Utils::resolveShaderPath); a build with no such folder keeps reading the working directory.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "utils/FileUtils.h"

namespace fs = std::filesystem;

#ifdef _WIN32
TEST(FileUtilsShaderPath, AShaderBesideTheExeWinsAndAMissingOneFallsBackToTheWorkingDirectory) {
    wchar_t buf[MAX_PATH];
    ASSERT_GT(GetModuleFileNameW(nullptr, buf, MAX_PATH), 0u);
    const fs::path dir = fs::path(buf).parent_path() / "shaders";
    const bool hadDir = fs::exists(dir);
    fs::create_directories(dir);
    const fs::path probe = dir / "zz_resolve_probe.spv";
    { std::ofstream(probe, std::ios::binary) << "beside-exe"; }

    EXPECT_EQ(fs::path(Phyxel::Utils::resolveShaderPath("shaders/zz_resolve_probe.spv")), probe);
    const auto bytes = Phyxel::Utils::readFile("shaders/zz_resolve_probe.spv");
    EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "beside-exe");
    // Not beside the exe: unchanged, read from the working directory as before.
    EXPECT_EQ(Phyxel::Utils::resolveShaderPath("shaders/zz_not_here.spv"), "shaders/zz_not_here.spv");
    // Only shader paths are redirected.
    EXPECT_EQ(Phyxel::Utils::resolveShaderPath("resources/zz_resolve_probe.spv"), "resources/zz_resolve_probe.spv");

    fs::remove(probe);
    if (!hadDir) fs::remove(dir);
}
#endif
