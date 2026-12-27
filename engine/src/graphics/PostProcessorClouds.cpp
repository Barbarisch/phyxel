// Volumetric clouds, the noise (LookQualityPlan P8): the three textures the cloud march samples, after
// the reference's cloud_noise.wgsl - a 128^3 shape volume (perlin-worley + three worley fbm), a 32^3
// detail volume (three worley fbm) and a 512^2 weather map (coverage, type). The reference fills them
// with a compute pass; here they are generated ONCE on worker threads the first time clouds are asked
// for (so an engine that never draws clouds never pays for them) and uploaded when ready.
#include "graphics/PostProcessor.h"
#include "vulkan/VulkanDevice.h"
#include "utils/Logger.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace Phyxel {
namespace Graphics {

namespace {
constexpr uint32_t kShapeSize = 128, kDetailSize = 32, kWeatherSize = 512;
constexpr VkFormat kNoiseFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct V3 { float x, y, z; };
inline void pcg3(uint32_t& x, uint32_t& y, uint32_t& z) {
    x = x * 1664525u + 1013904223u; y = y * 1664525u + 1013904223u; z = z * 1664525u + 1013904223u;
    x += y * z; y += z * x; z += x * y;
    x ^= x >> 16; y ^= y >> 16; z ^= z >> 16;
    x += y * z; y += z * x; z += x * y;
}
inline V3 hash3(int cx, int cy, int cz, int period) {
    uint32_t x = static_cast<uint32_t>(cx + period) % static_cast<uint32_t>(period);
    uint32_t y = static_cast<uint32_t>(cy + period) % static_cast<uint32_t>(period);
    uint32_t z = static_cast<uint32_t>(cz + period) % static_cast<uint32_t>(period);
    pcg3(x, y, z);
    return {x / 4294967296.0f, y / 4294967296.0f, z / 4294967296.0f};
}
inline float saturate(float v) { return std::min(std::max(v, 0.0f), 1.0f); }
float worley(float px, float py, float pz, int cells) {
    const float qx = px * cells, qy = py * cells, qz = pz * cells;
    const int bx = static_cast<int>(std::floor(qx)), by = static_cast<int>(std::floor(qy)), bz = static_cast<int>(std::floor(qz));
    const float fx = qx - bx, fy = qy - by, fz = qz - bz;
    float nearest = 1e9f;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const V3 h = hash3(bx + x, by + y, bz + z, cells);
                const float dx = x + h.x - fx, dy = y + h.y - fy, dz = z + h.z - fz;
                nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
            }
    return 1.0f - saturate(std::sqrt(nearest));
}
float worleyFbm(float x, float y, float z, int cells) {
    return worley(x, y, z, cells) * 0.625f + worley(x, y, z, cells * 2) * 0.25f + worley(x, y, z, cells * 4) * 0.125f;
}
float perlin(float px, float py, float pz, int period) {
    const float qx = px * period, qy = py * period, qz = pz * period;
    const int bx = static_cast<int>(std::floor(qx)), by = static_cast<int>(std::floor(qy)), bz = static_cast<int>(std::floor(qz));
    const float f[3] = {qx - bx, qy - by, qz - bz};
    float u[3];
    for (int i = 0; i < 3; ++i) u[i] = f[i] * f[i] * f[i] * (f[i] * (f[i] * 6.0f - 15.0f) + 10.0f);
    float c[8];
    for (int i = 0; i < 8; ++i) {
        const int ox = i & 1, oy = (i >> 1) & 1, oz = (i >> 2) & 1;
        V3 g = hash3(bx + ox, by + oy, bz + oz, period);
        g = {g.x * 2.0f - 1.0f + 1e-5f, g.y * 2.0f - 1.0f + 1e-5f, g.z * 2.0f - 1.0f + 1e-5f};
        const float len = std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z);
        c[i] = (g.x * (f[0] - ox) + g.y * (f[1] - oy) + g.z * (f[2] - oz)) / len;
    }
    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    const float x00 = mix(c[0], c[1], u[0]), x10 = mix(c[2], c[3], u[0]);
    const float x01 = mix(c[4], c[5], u[0]), x11 = mix(c[6], c[7], u[0]);
    return mix(mix(x00, x10, u[1]), mix(x01, x11, u[1]), u[2]);
}
float perlinFbm(float x, float y, float z, int period, int octaves) {
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f;
    for (int o = 0; o < octaves; ++o) {
        sum += perlin(x, y, z, period << o) * amplitude;
        total += amplitude;
        amplitude *= 0.5f;
    }
    return saturate(sum / total * 1.2f + 0.5f);
}
inline uint8_t u8(float v) { return static_cast<uint8_t>(saturate(v) * 255.0f + 0.5f); }

// Rows [z0, z1) of each texture; the weather map's rows are spread over the same slabs.
void fillSlab(PostProcessor::CloudNoiseData& d, uint32_t part, uint32_t parts) {
    for (uint32_t z = part; z < kShapeSize; z += parts)
        for (uint32_t y = 0; y < kShapeSize; ++y)
            for (uint32_t x = 0; x < kShapeSize; ++x) {
                const float px = (x + 0.5f) / kShapeSize, py = (y + 0.5f) / kShapeSize, pz = (z + 0.5f) / kShapeSize;
                const float w4 = worley(px, py, pz, 4), w8 = worley(px, py, pz, 8), w16 = worley(px, py, pz, 16);
                const float w32 = worley(px, py, pz, 32), w64 = worley(px, py, pz, 64);
                const float f4 = w4 * 0.625f + w8 * 0.25f + w16 * 0.125f;
                const float f8 = w8 * 0.625f + w16 * 0.25f + w32 * 0.125f;
                const float f16 = w16 * 0.625f + w32 * 0.25f + w64 * 0.125f;
                const float value = perlinFbm(px, py, pz, 4, 4);
                uint8_t* o = &d.shape[(static_cast<size_t>(z) * kShapeSize * kShapeSize + static_cast<size_t>(y) * kShapeSize + x) * 4];
                o[0] = u8(f4 + value * (1.0f - f4)); o[1] = u8(f4); o[2] = u8(f8); o[3] = u8(f16);
            }
    for (uint32_t z = part; z < kDetailSize; z += parts)
        for (uint32_t y = 0; y < kDetailSize; ++y)
            for (uint32_t x = 0; x < kDetailSize; ++x) {
                const float px = (x + 0.5f) / kDetailSize, py = (y + 0.5f) / kDetailSize, pz = (z + 0.5f) / kDetailSize;
                uint8_t* o = &d.detail[(static_cast<size_t>(z) * kDetailSize * kDetailSize + static_cast<size_t>(y) * kDetailSize + x) * 4];
                o[0] = u8(worleyFbm(px, py, pz, 2)); o[1] = u8(worleyFbm(px, py, pz, 4)); o[2] = u8(worleyFbm(px, py, pz, 8)); o[3] = 255;
            }
    for (uint32_t y = part; y < kWeatherSize; y += parts)
        for (uint32_t x = 0; x < kWeatherSize; ++x) {
            const float px = (x + 0.5f) / kWeatherSize, py = (y + 0.5f) / kWeatherSize;
            const float coverage = perlinFbm(px, py, 0.0f, 4, 4);
            const float cellular = worleyFbm(px, py, 0.0f, 10);
            uint8_t* o = &d.weather[(static_cast<size_t>(y) * kWeatherSize + x) * 4];
            o[0] = u8(cellular * 0.8f + coverage * 0.35f - 0.1f); o[1] = u8(perlinFbm(px, py, 0.5f, 2, 3)); o[2] = 0; o[3] = 255;
        }
}
} // namespace

bool PostProcessor::createCloudNoiseImages() {
    VkDevice vk = device->getDevice();
    auto make = [&](uint32_t size, bool volume, VkImage& image, VkDeviceMemory& memory, VkImageView& view) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        ci.format = kNoiseFormat;
        ci.extent = {size, size, volume ? size : 1u};
        ci.mipLevels = 1; ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(vk, &ci, nullptr, &image) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(vk, image, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = device->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (vkAllocateMemory(vk, &ai, nullptr, &memory) != VK_SUCCESS) return false;
        vkBindImageMemory(vk, image, memory, 0);
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image;
        vi.viewType = volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
        vi.format = kNoiseFormat;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return vkCreateImageView(vk, &vi, nullptr, &view) == VK_SUCCESS;
    };
    if (!make(kShapeSize, true, cloudNoiseImage[0], cloudNoiseMemory[0], cloudNoiseView[0]) ||
        !make(kDetailSize, true, cloudNoiseImage[1], cloudNoiseMemory[1], cloudNoiseView[1]) ||
        !make(kWeatherSize, false, cloudNoiseImage[2], cloudNoiseMemory[2], cloudNoiseView[2])) return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (vkCreateSampler(vk, &si, nullptr, &cloudNoiseSampler) != VK_SUCCESS) return false;
    // Sampled by descriptor before they are filled (the cloud passes stay off until then).
    VkCommandBuffer cmd = device->beginSingleTimeCommands();
    VkImageMemoryBarrier b[3]{};
    for (int i = 0; i < 3; ++i) {
        b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b[i].image = cloudNoiseImage[i];
        b[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 3, b);
    device->endSingleTimeCommands(cmd);
    return true;
}

void PostProcessor::destroyCloudNoise() {
    if (m_cloudNoiseJob.valid()) m_cloudNoiseJob.wait();
    VkDevice vk = device->getDevice();
    for (int i = 0; i < 3; ++i) {
        if (cloudNoiseView[i]) vkDestroyImageView(vk, cloudNoiseView[i], nullptr);
        if (cloudNoiseImage[i]) vkDestroyImage(vk, cloudNoiseImage[i], nullptr);
        if (cloudNoiseMemory[i]) vkFreeMemory(vk, cloudNoiseMemory[i], nullptr);
        cloudNoiseView[i] = VK_NULL_HANDLE; cloudNoiseImage[i] = VK_NULL_HANDLE; cloudNoiseMemory[i] = VK_NULL_HANDLE;
    }
    if (cloudNoiseSampler) vkDestroySampler(vk, cloudNoiseSampler, nullptr);
    cloudNoiseSampler = VK_NULL_HANDLE;
}

bool PostProcessor::ensureCloudNoise() {
    if (m_cloudNoiseReady) return true;
    if (!cloudNoiseImage[0]) return false;
    if (!m_cloudNoiseJob.valid()) {
        m_cloudNoiseJob = std::async(std::launch::async, []() {
            auto d = std::make_shared<CloudNoiseData>();
            d->shape.resize(static_cast<size_t>(kShapeSize) * kShapeSize * kShapeSize * 4);
            d->detail.resize(static_cast<size_t>(kDetailSize) * kDetailSize * kDetailSize * 4);
            d->weather.resize(static_cast<size_t>(kWeatherSize) * kWeatherSize * 4);
            const uint32_t parts = std::max(2u, std::min(16u, std::thread::hardware_concurrency()));
            std::vector<std::thread> workers;
            for (uint32_t p = 0; p < parts; ++p) workers.emplace_back([&d, p, parts]() { fillSlab(*d, p, parts); });
            for (auto& w : workers) w.join();
            return d;
        });
        return false;
    }
    if (m_cloudNoiseJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    std::shared_ptr<CloudNoiseData> d = m_cloudNoiseJob.get();
    VkDevice vk = device->getDevice();
    const std::vector<uint8_t>* src[3] = {&d->shape, &d->detail, &d->weather};
    const uint32_t size[3] = {kShapeSize, kDetailSize, kWeatherSize};
    for (int i = 0; i < 3; ++i) {
        VkBuffer staging = VK_NULL_HANDLE; VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
        device->createBuffer(src[i]->size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging, stagingMemory);
        void* mapped = nullptr;
        vkMapMemory(vk, stagingMemory, 0, src[i]->size(), 0, &mapped);
        std::memcpy(mapped, src[i]->data(), src[i]->size());
        vkUnmapMemory(vk, stagingMemory);
        VkCommandBuffer cmd = device->beginSingleTimeCommands();
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = cloudNoiseImage[i];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {size[i], size[i], i < 2 ? size[i] : 1u};
        vkCmdCopyBufferToImage(cmd, staging, cloudNoiseImage[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        device->endSingleTimeCommands(cmd);
        vkDestroyBuffer(vk, staging, nullptr);
        vkFreeMemory(vk, stagingMemory, nullptr);
    }
    m_cloudNoiseReady = true;
    LOG_INFO("PostProcessor", "Cloud noise generated and uploaded (128^3 shape, 32^3 detail, 512^2 weather)");
    return true;
}

} // namespace Graphics
} // namespace Phyxel
