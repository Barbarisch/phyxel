#pragma once

#include <vector>
#include <string>

namespace Phyxel {
namespace Utils {

// File I/O utilities
// "shaders/x.spv" -> <exe dir>/shaders/x.spv when a promoted runtime carries its shaders there, else unchanged.
std::string resolveShaderPath(const std::string& path);

std::vector<char> readFile(const std::string& filename);

// Shader loading
std::vector<char> loadShader(const std::string& shaderPath);

} // namespace Utils
} // namespace Phyxel
