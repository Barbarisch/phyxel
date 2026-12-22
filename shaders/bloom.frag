#version 450

// BLOOM PYRAMID (docs/LookQualityPlan.md P1). Replaces blur.frag, the ten-pass gaussian at one
// resolution, whose total width was about +/-15 screen pixels: every bright thing kept its shape and
// gained a tight rim, which reads as a SPOT, not a glow (measured 2026-12-22, a 3x3 m emitter:
// all of the bloom sat within 12 px of its edge). Width at one resolution grows only as sqrt(passes);
// a pyramid doubles it per level.
//
//   mode 0  prefilter:  scene (full res) -> level 0 (half res). Bright-pass with a soft knee, each
//                       tap's excess over the threshold BOUNDED, taps weighted by 1/(1+luma) so a
//                       lone hot pixel cannot own the average (Karis). Alpha carries the mean scene
//                       luminance, unthresholded, down the chain for exposure metering.
//   mode 1  downsample: level i-1 -> level i, 13 taps (Jimenez 2014), which does not alias.
//   mode 2  upsample:   3x3 tent of the level below + this level's downsample. The last upsample
//                       multiplies by `scale` (1 / levels) so a wide bright field returns itself.

layout (location = 0) in vec2 inUV;
layout (location = 0) out vec4 outColor;

layout (set = 0, binding = 0) uniform sampler2D srcTex;    // modes 0,1: the source. mode 2: the level below
layout (set = 0, binding = 1) uniform sampler2D sameTex;   // mode 2: this level's downsample

layout(push_constant) uniform BloomPush {
    int   mode;
    float threshold;    // pre-exposure radiance
    float knee;         // pre-exposure radiance
    float maxExcess;    // pre-exposure radiance a single tap may contribute above the threshold
    float scale;        // mode 2: output multiplier
    float radius;       // mode 2: tent radius in source texels
} pc;

float phxLuma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// What one tap gives to bloom: its colour, scaled so its peak equals its bounded excess over the
// threshold. A pixel 1000x over the threshold and one 2x over it differ by at most maxExcess.
vec3 phxBright(vec3 c) {
    c = max(c, vec3(0.0));
    float peak = max(c.r, max(c.g, c.b));
    if (peak < 1e-6) return vec3(0.0);
    float soft = clamp(peak - pc.threshold + pc.knee, 0.0, 2.0 * pc.knee);
    soft = (pc.knee > 0.0) ? soft * soft / (4.0 * pc.knee) : 0.0;
    float excess = min(max(peak - pc.threshold, soft), pc.maxExcess);
    return c * (excess / peak);
}

// One 2x2 box of the 13-tap pattern. In the prefilter each tap is bright-passed first and weighted.
vec4 phxBox(vec2 uv, vec2 texel, bool prefilter) {
    vec4 acc = vec4(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 o = vec2((i & 1) == 0 ? -0.5 : 0.5, (i & 2) == 0 ? -0.5 : 0.5);
        vec4 s = texture(srcTex, uv + o * texel);
        if (prefilter) {
            float lum = phxLuma(max(s.rgb, vec3(0.0)));
            vec3 b = phxBright(s.rgb);
            float w = 1.0 / (1.0 + phxLuma(b) / max(pc.maxExcess, 1e-6));
            acc += vec4(b * w, lum);          // luminance is NOT weighted: it is a plain mean
            wsum += w;
        } else {
            acc += s;
            wsum += 1.0;
        }
    }
    return vec4(acc.rgb / wsum, acc.a * 0.25);
}

void main() {
    if (pc.mode == 2) {
        vec2 t = pc.radius / vec2(textureSize(srcTex, 0));
        vec4 up = vec4(0.0);
        up += texture(srcTex, inUV + vec2(-t.x, -t.y)) * 1.0;
        up += texture(srcTex, inUV + vec2( 0.0, -t.y)) * 2.0;
        up += texture(srcTex, inUV + vec2( t.x, -t.y)) * 1.0;
        up += texture(srcTex, inUV + vec2(-t.x,  0.0)) * 2.0;
        up += texture(srcTex, inUV                   ) * 4.0;
        up += texture(srcTex, inUV + vec2( t.x,  0.0)) * 2.0;
        up += texture(srcTex, inUV + vec2(-t.x,  t.y)) * 1.0;
        up += texture(srcTex, inUV + vec2( 0.0,  t.y)) * 2.0;
        up += texture(srcTex, inUV + vec2( t.x,  t.y)) * 1.0;
        up *= (1.0 / 16.0);
        vec4 same = texture(sameTex, inUV);
        outColor = vec4((up.rgb + same.rgb) * pc.scale, same.a);
        return;
    }

    // 13 taps as five overlapping 2x2 boxes: the centre box weighs 0.5, the four corners 0.125 each.
    bool pre = (pc.mode == 0);
    vec2 texel = 2.0 / vec2(textureSize(srcTex, 0));   // one DESTINATION texel, in source uv
    vec4 c  = phxBox(inUV, texel, pre);
    vec4 tl = phxBox(inUV + vec2(-1.0, -1.0) * texel * 0.5, texel, pre);
    vec4 tr = phxBox(inUV + vec2( 1.0, -1.0) * texel * 0.5, texel, pre);
    vec4 bl = phxBox(inUV + vec2(-1.0,  1.0) * texel * 0.5, texel, pre);
    vec4 br = phxBox(inUV + vec2( 1.0,  1.0) * texel * 0.5, texel, pre);
    outColor = c * 0.5 + (tl + tr + bl + br) * 0.125;
}
