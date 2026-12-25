#version 450
#extension GL_GOOGLE_include_directive : require
#include "lighting.glsl"   // phxTonemap — THE single tone map for the whole frame

// Tone mapping lives HERE, not in the scene shaders, and that ordering matters twice over:
//   1. It runs AFTER compositing. Ten shaders each tone-mapping their own output meant every
//      blended pass (water, OIT glass) was tone-mapped BEFORE it was blended, which is simply the
//      wrong order -- you cannot correctly blend two independently compressed images.
//   2. It leaves the scene target as linear HDR. A per-shader AgX clamped everything to ~1.0, so
//      there were no highlights above white left for bloom to find.

layout (location = 0) in vec2 inUV;
layout (location = 0) out vec4 outColor;

layout (set = 0, binding = 0) uniform sampler2D sceneColor;
layout (set = 0, binding = 1) uniform sampler2D bloomBlur;
layout (set = 0, binding = 2) uniform sampler2D ssaoTex;
layout (set = 0, binding = 3) uniform sampler2D oitAccum;   // OIT accumulation (RGBA16F)
layout (set = 0, binding = 4) uniform sampler2D oitReveal;  // OIT reveal factor (R8_UNORM)

// Exposure + curve arrive as push constants rather than a UBO: two scalars, changed per frame by
// POST /api/debug/tonemap, and this pass owns no descriptor set beyond its samplers.
layout(push_constant) uniform GradePush {
    float exposure;
    int   curve;      // 0 = linear (A/B control), 1 = AgX
    float bloom;      // bloom intensity; 0 disables it entirely (the A/B control)
    float dither;     // tone-map dither in 8-bit output steps; 0 = off
    int   phase;      // dither pattern of this frame, 0..7; held while effect time is frozen
    int   oitDone;    // 1 = sceneColor is the temporal resolve, which already composited transparency
} grade;

// The EXACT sRGB transfer pair, matching the hardware encode of the swapchain. A pow(2.2) stand-in is
// wrong by several steps near black (the curve has a linear toe), which is where banding shows most:
// measured with pow, a dusk sky changed in 1.8% of its pixels and kept its 19 px bands.
vec3 phxSrgbEncode(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
vec3 phxSrgbDecode(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

// One uniform value in [-0.5, 0.5] per pixel and frame phase, the same for the three channels, as the
// reference engine dithers (composite.wgsl: half an output step either way, an eight-frame cycle).
// The phase is held while effect time is frozen, so two captures of one pose are then identical (G5).
float phxDitherNoise(ivec2 p, int phase) {
    uint h = (uint(p.x) * 73856093u) ^ (uint(p.y) * 19349663u) ^ (uint(phase) * 83492791u) ^ 0x9E3779B9u;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return float(h) * (1.0 / 4294967296.0) - 0.5;
}

// EDITOR-PARITY COMPOSITE.
//
// The editor viewport displays the RAW offscreen scene texture (linear,
// R16G16B16A16F) — the swapchain post-process pass is hidden under the
// dockspace there, so anything done here is only ever visible in STANDALONE
// games. Games therefore must composite to exactly the editor's look:
// scene color + OIT transparency, nothing else. The swapchain is
// VK_FORMAT_B8G8R8A8_SRGB, so the hardware applies the linear->sRGB encode;
// do NOT add a manual pow(1/2.2) here (double gamma = washed-out white).
//
// Disabled legacy effects (kept bound so the pipeline layout is unchanged):
//  - bloom add: blur input has NO brightness threshold, so it added a blurred
//    copy of the whole frame (~2x brightness, washed-out).
//  - SSAO multiply: normal reconstruction degenerates at grazing angles,
//    drawing a dark band along the ground horizon (screen center).
//  - Reinhard tonemap: the editor reference look has none.
// Re-enable deliberately (thresholded bloom, fixed SSAO) once they match the
// editor preview too — they must be visible during authoring, not only in
// packaged games.
void main()
{
    vec3 color = texture(sceneColor, inUV).rgb;

    // OIT composite: blend transparent geometry onto opaque scene
    vec4 accum  = texture(oitAccum, inUV);
    float reveal = texture(oitReveal, inUV).r;
    if (grade.oitDone == 0 && accum.a > 1e-5) {
        vec3 transparentColor = accum.rgb / accum.a;
        // reveal = product of (1 - alpha) across all transparent layers
        // 0 = fully covered by transparent, 1 = nothing transparent
        color = mix(transparentColor, color, reveal);
    }

    // Bloom is ADDED BEFORE the tone map, because bloom is light -- it has to go through the same
    // response curve as everything else. Adding it after would paste display-referred haze on top of
    // a tone-mapped image and blow the highlights straight back out.
    if (grade.bloom > 0.0) {
        color += texture(bloomBlur, inUV).rgb * grade.bloom;
    }

    vec3 mapped = phxTonemap(color, grade.exposure, grade.curve);

    // Dither at one OUTPUT step. The swapchain is 8-bit sRGB and the encode happens in hardware,
    // so the noise has to be added in the encoded domain: a fixed linear amount would be far too
    // large in the shadows. Skipped for the linear control curve, which exists to be measured.
    if (grade.dither > 0.0 && grade.curve != 0) {
        vec3 enc = phxSrgbEncode(clamp(mapped, 0.0, 1.0));
        enc += phxDitherNoise(ivec2(gl_FragCoord.xy), grade.phase) * (grade.dither / 255.0);
        mapped = phxSrgbDecode(clamp(enc, 0.0, 1.0));
    }

    outColor = vec4(mapped, 1.0);
}
