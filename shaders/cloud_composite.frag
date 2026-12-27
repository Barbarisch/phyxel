#version 450
#extension GL_GOOGLE_include_directive : require
// Volumetric clouds, the composite (LookQualityPlan P8): this frame's half-resolution cloud image is
// blended over SKY pixels only (src ONE, dst SRC_ALPHA: cloud light + sky * what still shows through),
// before the fog composite, so fog and rain lie over the clouds like over everything else.
#include "frame_ubo.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 1, binding = 1) uniform sampler2D cloudsNow;
layout(set = 1, binding = 2) uniform sampler2D cloudsPrev;
layout(set = 1, binding = 3) uniform sampler2D contactNow;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    if (texelFetch(sceneDepth, px, 0).r > 0.0) discard;
    ivec2 size = textureSize(cloudsNow, 0);
    vec2 t = (vec2(px) + 0.5) * 0.5 - 0.5;
    ivec2 base = ivec2(floor(t));
    vec2 f = t - vec2(base);
    vec4 sum = vec4(0.0); float wsum = 0.0;
    for (int n = 0; n < 4; ++n) {
        ivec2 o = ivec2(n & 1, n >> 1);
        vec4 v = texelFetch(cloudsNow, clamp(base + o, ivec2(0), size - 1), 0);
        if (v.a > 1.5) continue;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        sum += v * w; wsum += w;
    }
    if (wsum < 1.0e-3) discard;
    outColor = sum / wsum;
}
