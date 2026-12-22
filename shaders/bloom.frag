#version 450

// BLOOM PYRAMID (docs/LookQualityPlan.md P1). The shape and every constant follow the reference
// engine the plan compares against (JC Voxel at 8500a96: bloom_down / bloom_up / bloom_streak.wgsl),
// because its look is the target:
//
//   mode 0  extract:    scene (full res) -> level 0 (half res). The BRIGHTEST of each block of four,
//                       scaled by how far its strongest channel lies over the threshold and by no
//                       more than the ceiling, times the gain. A lamp blooms as much as a white wall
//                       in the sun, and a source however bright does not flood the image.
//                       Alpha carries the mean metered brightness of the block for exposure.
//   mode 1  downsample: level i-1 -> level i, the mean of each block of four.
//   mode 2  upsample:   this level's downsample mixed half and half with the tent-filtered level
//                       below. Level 0 therefore holds 1/2 of itself, 1/4 of level 1, and so on.
//   mode 3  streak:     the finished bloom smeared sideways, red less far than green and blue
//                       further, as a lens with a horizontal flare does it, mixed half and half
//                       with the bloom it was made from. The composite adds this image.
//
// It replaced blur.frag, ten gaussian passes at one resolution that reached about 14 screen pixels:
// every bright thing kept its shape and gained a tight rim, a SPOT and not a glow.

layout (location = 0) in vec2 inUV;
layout (location = 0) out vec4 outColor;

layout (set = 0, binding = 0) uniform sampler2D srcTex;    // modes 0,1,3: the source. mode 2: the level below
layout (set = 0, binding = 1) uniform sampler2D sameTex;   // mode 2: this level's downsample

layout(push_constant) uniform BloomPush {
    int   mode;
    float threshold;    // pre-exposure radiance where bloom starts
    float knee;         // pre-exposure radiance; 0 (the default) = the reference's hard threshold
    float ceiling;      // pre-exposure radiance: the most of a pixel's excess that blooms
    float meterCap;     // pre-exposure radiance: the brightest a sample counts as for the meter
    float radius;       // mode 2: tent reach, 1 = the reference
} pc;

// What the extracted brightness is multiplied by (reference BLOOM_GAIN).
const float kBloomGain = 3.0;

// Streak (reference bloom_streak.wgsl).
const int   kStreakSteps   = 4;
const float kStreakSpacing = 4.0;                       // bloom-image pixels between green taps
const vec3  kStreakSpread  = vec3(0.7, 1.0, 1.3);
const float kStreakShare   = 0.5;

vec3 phxBright(vec3 c) {
    float peak = max(c.r, max(c.g, c.b)) + 0.001;
    float over = peak - pc.threshold;
    if (pc.knee > 0.0) {
        float soft = clamp(over + pc.knee, 0.0, 2.0 * pc.knee);
        over = max(over, soft * soft / (4.0 * pc.knee));
    }
    return c * (clamp(over, 0.0, pc.ceiling) / peak * kBloomGain);
}

float phxMeter(vec3 c) { return min(dot(c, vec3(0.3, 0.4, 0.3)), pc.meterCap); }

vec4 phxAt(sampler2D t, ivec2 p, ivec2 size) {
    return texelFetch(t, clamp(p, ivec2(0), size - 1), 0);
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);

    if (pc.mode == 0 || pc.mode == 1) {
        ivec2 size = textureSize(srcTex, 0);
        ivec2 o = px * 2;
        vec4 a = phxAt(srcTex, o, size), b = phxAt(srcTex, o + ivec2(1, 0), size);
        vec4 c = phxAt(srcTex, o + ivec2(0, 1), size), d = phxAt(srcTex, o + ivec2(1, 1), size);
        if (pc.mode == 1) { outColor = (a + b + c + d) * 0.25; return; }
        vec3 ca = max(a.rgb, vec3(0.0)), cb = max(b.rgb, vec3(0.0));
        vec3 cc = max(c.rgb, vec3(0.0)), cd = max(d.rgb, vec3(0.0));
        float lum = (phxMeter(ca) + phxMeter(cb) + phxMeter(cc) + phxMeter(cd)) * 0.25;
        outColor = vec4(phxBright(max(max(ca, cb), max(cc, cd))), lum);
        return;
    }

    if (pc.mode == 2) {
        ivec2 lowSize = textureSize(srcTex, 0);
        ivec2 outSize = textureSize(sameTex, 0);
        vec2 coord = (vec2(px) + 0.5) * (vec2(lowSize) / vec2(outSize)) - 0.5;
        ivec2 base = ivec2(floor(coord));
        vec2 f = coord - vec2(base);
        vec3 sum = vec3(0.0);
        float wsum = 0.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                float w = (1.0 - abs(float(x) - f.x) * 0.5 / pc.radius) * (1.0 - abs(float(y) - f.y) * 0.5 / pc.radius);
                w = max(w, 0.0);
                sum += phxAt(srcTex, base + ivec2(x, y), lowSize).rgb * w;
                wsum += w;
            }
        vec4 same = texelFetch(sameTex, px, 0);
        outColor = vec4(mix(same.rgb, sum / max(wsum, 1e-6), 0.5), same.a);
        return;
    }

    // mode 3: streak
    ivec2 size = textureSize(srcTex, 0);
    vec3 streak = vec3(0.0);
    float total = 0.0;
    for (int s = -kStreakSteps; s < kStreakSteps; ++s) {
        float fade = 1.0 - abs(float(s)) / float(kStreakSteps + 1);
        float w = fade * fade;
        vec3 reach = float(s) * kStreakSpacing * kStreakSpread;
        vec3 v;
        for (int ch = 0; ch < 3; ++ch) {
            float whole = floor(reach[ch]);
            ivec2 p = px + ivec2(int(whole), 0);
            v[ch] = mix(phxAt(srcTex, p, size)[ch], phxAt(srcTex, p + ivec2(1, 0), size)[ch], reach[ch] - whole);
        }
        streak += v * w;
        total += w;
    }
    vec3 bloom = texelFetch(srcTex, px, 0).rgb;
    outColor = vec4(mix(bloom, streak / total, kStreakShare), 1.0);
}
