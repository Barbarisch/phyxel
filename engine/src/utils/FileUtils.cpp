#include "utils/FileUtils.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Phyxel {
namespace Utils {

namespace {
// The folder of the running executable ("" when unknown).
const std::filesystem::path& exeDir() {
    static const std::filesystem::path dir = [] {
#ifdef _WIN32
        wchar_t buf[MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) return std::filesystem::path(buf).parent_path();
#endif
        return std::filesystem::path();
    }();
    return dir;
}

// A promoted engine runtime carries the shaders it was built with in <exe dir>/shaders (phyxel promote). Reading
// "shaders/x.spv" from the working directory - the repo - mixed an older exe with newer shaders after a pull, and
// the engine exited at start with "Failed to open file: shaders/blur.frag.spv" (feedback 2026-12-28 EndarSpire2).
// A dev build has no shaders folder beside its exe and keeps reading the working directory.
std::string resolveBesideExeImpl(const std::string& filename) {
    if (filename.rfind("shaders/", 0) != 0 && filename.rfind("shaders\\", 0) != 0) return filename;
    const auto& dir = exeDir();
    if (dir.empty()) return filename;
    std::error_code ec;
    const auto local = dir / std::filesystem::path(filename);
    return std::filesystem::is_regular_file(local, ec) ? local.string() : filename;
}
}  // namespace

std::string resolveShaderPath(const std::string& path) { return resolveBesideExeImpl(path); }

std::vector<char> readFile(const std::string& requested) {
    const std::string filename = resolveShaderPath(requested);
    std::ifstream file(filename, std::ios::ate | std::ios::binary);

    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file: " + filename);
    }

    size_t fileSize = static_cast<size_t>(file.tellg());
    std::vector<char> buffer(fileSize);

    file.seekg(0);
    file.read(buffer.data(), fileSize);
    file.close();

    return buffer;
}

std::vector<char> loadShader(const std::string& shaderPath) {
    try {
        return readFile(shaderPath);
    } catch (const std::exception& e) {
        throw std::runtime_error("Failed to load shader: " + shaderPath + " - " + e.what());
    }
}

} // namespace Utils
} // namespace Phyxel
