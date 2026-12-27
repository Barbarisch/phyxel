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
layout (set = 0, binding = 2) uniform sampler2D sceneDepth;   // was the disabled SSAO image
layout (set = 0, binding = 3) uniform sampler2D oitAccum;   // OIT accumulation (RGBA16F)
layout (set = 0, binding = 4) uniform sampler2D oitReveal;
layout (set = 0, binding = 5) uniform sampler2D sceneRaw;    // the scene as drawn; a = the resolve's "still" share (1 = still)  // OIT reveal factor (R8_UNORM)

// Exposure + curve arrive as push constants rather than a UBO: two scalars, changed per frame by
// POST /api/debug/tonemap, and this pass owns no descriptor set beyond its samplers.
layout(push_constant) uniform GradePush {
    float exposure;
    int   curve;      // 0 = linear (A/B control), 1 = AgX
    float bloom;      // bloom intensity; 0 disables it entirely (the A/B control)
    float dither;     // tone-map dither in 8-bit output steps; 0 = off
    int   phase;      // dither pattern of this frame, 0..7; held while effect time is frozen
    int   oitDone;    // 1 = sceneColor is the temporal resolve, which already composited transparency
    float shutter;    // motion blur: share of the frame the shutter is open; 0 = off
    float maxMotion;  // motion blur: longest blur, pixels
    mat4  reproj;     // this frame's (ndc, depth, 1) -> last frame's clip position (camera motion only)
    vec4  dof;        // x 1/focus distance (<= 0 auto), y blur pixels per unit of 1/distance, z max radius px, w on
    vec4  lens;       // x P[3][2], y P[2][2] (view distance = x / (depth + y)), zw texel size
    vec4  extra;      // x sharpening of the temporally resolved image (0 = off); y added per unit of reactive share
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
// The scene at a screen position, transparency composited (every lens tap reads this).
vec3 phxSceneAt(vec2 uv) {
    vec3 color = textureLod(sceneColor, uv, 0.0).rgb;
    if (grade.oitDone == 0) {
        vec4 accum = textureLod(oitAccum, uv, 0.0);
        // reveal = product of (1 - alpha) across all transparent layers: 0 covered, 1 nothing transparent
        if (accum.a > 1e-5) color = mix(accum.rgb / accum.a, color, textureLod(oitReveal, uv, 0.0).r);
    }
    return color;
}

// ---- Motion blur and depth of field, after the reference engine (motion_blur.wgsl, dof_*.wgsl) ----
// 1 / view distance at a screen position; 0 for the sky (reverse-Z: depth 0 is the far plane).
float phxInvDistance(vec2 uv) {
    float d = textureLod(sceneDepth, uv, 0.0).r;
    return d <= 0.0 ? 0.0 : (d + grade.lens.y) / grade.lens.x;
}
// Pixels this position moved since last frame through camera motion alone.
vec2 phxScreenMotion(vec2 uv) {
    float d = textureLod(sceneDepth, uv, 0.0).r;
    vec4 c = grade.reproj * vec4(uv * 2.0 - 1.0, max(d, 1.0e-6), 1.0);
    if (c.w <= 0.0) return vec2(0.0);
    return (uv - (c.xy / c.w * 0.5 + 0.5)) / grade.lens.zw;
}
vec3 phxMotionBlur(vec2 uv, vec3 own) {
    vec2 motion = phxScreenMotion(uv) * grade.shutter;
    float len = length(motion);
    if (len > grade.maxMotion) motion *= grade.maxMotion / len;
    float taps = min(floor(min(len, grade.maxMotion) * 0.5), 8.0);   // MOTION_TAPS
    if (taps < 1.0) return own;
    vec3 color = own;
    float total = 1.0;
    for (float i = 1.0; i <= taps; i += 1.0) {
        float t = 0.5 * i / taps;
        float weight = 1.0 - 2.0 * t + 0.5 / taps;
        color += (phxSceneAt(uv + motion * t * grade.lens.zw) + phxSceneAt(uv - motion * t * grade.lens.zw)) * weight;
        total += 2.0 * weight;
    }
    return color / total;
}
// The inverse distances of the near and far end of what is in focus. Manual: both the set distance.
// Auto: the harmonic mean distances of a small and a large disc in the middle of the view (the
// reference's dof_focus, with 8 + 16 samples where it takes 32 + 256, and no easing over time: this
// pass keeps no state).
vec2 phxFocusRange() {
    if (grade.dof.x > 0.0) return vec2(grade.dof.x);
    float inner = 0.0, all = 0.0;
    float aspect = grade.lens.z / grade.lens.w;   // texel w / texel h = height / width
    for (int i = 0; i < 24; ++i) {
        float r = 0.15 * sqrt((float(i) + 0.5) / 24.0);
        float a = float(i) * 2.39996323;
        float inv = phxInvDistance(vec2(0.5) + vec2(cos(a) * aspect, sin(a)) * r);
        all += inv;
        if (i < 8) inner += inv;
    }
    inner /= 8.0; all /= 24.0;
    return vec2(max(inner, all), min(inner, all));
}
// Signed blur radius in pixels: negative in front of the focus range, positive behind, 0 inside.
float phxBlurRadius(vec2 uv, vec2 range) {
    float inv = phxInvDistance(uv);
    float apart = min(range.x - inv, 0.0) + max(range.y - inv, 0.0);
    return clamp(apart * grade.dof.y, -grade.dof.z, grade.dof.z);
}
vec3 phxDepthOfField(vec2 uv, vec3 own) {
    vec2 range = phxFocusRange();
    float blur = phxBlurRadius(uv, range);
    float size = abs(blur);
    const vec2 RIM[8] = vec2[8](vec2(0.7, 0.7), vec2(0.7, -0.7), vec2(-0.7, 0.7), vec2(-0.7, -0.7),
                                vec2(0.0, 1.0), vec2(0.0, -1.0), vec2(1.0, 0.0), vec2(-1.0, 0.0));
    for (int i = 0; i < 8; ++i)
        size = max(size, abs(phxBlurRadius(uv + RIM[i] * grade.dof.z * grade.lens.zw, range)));
    size = min(size, grade.dof.z);
    if (size < 0.75) return own;
    float n = phxDitherNoise(ivec2(gl_FragCoord.xy), grade.phase) + 0.5;
    float radius = 0.5 + n * 0.5;                                    // RADIUS_STEP
    float angle = fract(n * 7.31) * 6.2831853;
    vec3 color = own;
    float total = 1.0;
    for (int guard = 0; guard < 320 && radius < size; ++guard) {
        radius += 0.5 / radius;
        vec2 at = uv + vec2(cos(angle), sin(angle)) * radius * grade.lens.zw;
        float sampleBlur = phxBlurRadius(at, range);
        if (sampleBlur > blur) sampleBlur = min(abs(sampleBlur), abs(blur * 2.0));
        float reach = smoothstep(radius - 0.5, radius + 0.5, min(abs(sampleBlur), grade.dof.z));
        color += mix(color / total, phxSceneAt(at), reach);
        total += 1.0;
        angle += 2.39996323;
    }
    return color / total;
}

// Sharpening after the temporal resolve. Not in the reference engine: its resolve leaves moving
// foliage (grass in wind is marked reactive, so it leans on the blurred current frame) softer than
// the same view without anti-aliasing. A 4-neighbour unsharp step, clamped to the neighbourhood's
// own range so it cannot ring or brighten a highlight (bloom and exposure see the same range).
vec3 phxResolveSharpen(vec2 uv, vec3 c) {
    vec3 n = phxSceneAt(uv + vec2(0.0, -grade.lens.w)), s = phxSceneAt(uv + vec2(0.0, grade.lens.w));
    vec3 w = phxSceneAt(uv + vec2(-grade.lens.z, 0.0)), e = phxSceneAt(uv + vec2(grade.lens.z, 0.0));
    vec3 lo = min(c, min(min(n, s), min(w, e))), hi = max(c, max(max(n, s), max(w, e)));
    // Wind-moved grass and leaves gave up part of their history and lean on the resampled current
    // frame, which is the softest thing the resolve produces: they get more.
    float reactive = 1.0 - clamp(textureLod(sceneRaw, uv, 0.0).a, 0.0, 1.0);
    float strength = min(grade.extra.x + grade.extra.y * reactive, 1.5);
    return clamp(c + strength * 0.5 * (4.0 * c - n - s - w - e), lo, hi);
}

void main()
{
    vec3 color = phxSceneAt(inUV);
    if (grade.extra.x > 0.0) color = phxResolveSharpen(inUV, color);
    // Depth of field first, then motion blur where the pixel is in focus. (The reference chains
    // them as two passes; in this single pass a blurred pixel takes depth of field only.)
    if (grade.dof.w > 0.5) {
        vec3 focused = color;
        color = phxDepthOfField(inUV, color);
        if (grade.shutter > 0.0 && color == focused) color = phxMotionBlur(inUV, color);
    } else if (grade.shutter > 0.0) {
        color = phxMotionBlur(inUV, color);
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
