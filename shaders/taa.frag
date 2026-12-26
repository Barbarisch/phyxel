#version 450

// Temporal resolve (LookQualityPlan P2a). Follows the reference engine's taa.wgsl, reproject.wgsl and
// disocclusion.wgsl (JC Voxel at 8500a96): the same blend, clamp, weights and constants.
//
// What it does, per pixel:
//   * The current colour (scene + the OIT composite) is fetched where this frame's jitter drew the
//     pixel's centre, so every frame offers the same unjittered sample and edges hold still.
//   * History is fetched with a Catmull-Rom filter where the pixel's surface was last frame, and is
//     clamped to the current neighbourhood only as far as the pixel has moved lately, so a still
//     image keeps its history and its sharpness.
//   * A pixel is disoccluded, and its history mostly replaced, only where it and its four
//     neighbours are all new.
//
// What differs from the reference, and why:
//   * It reprojects from DEPTH and the camera only (one matrix: this frame's jittered clip space to
//     last frame's). That is exact for everything that does not move. The reference carries each
//     grid's previous pose; ours arrives with the surface prepass (P2a, next) and true motion (P2b).
//   * The disocclusion tolerance widens with the depth slope across the pixel instead of with the
//     surface normal (5% to 10%, the reference's range): there is no normal attachment yet.
//   * The current colour is resampled with the Catmull-Rom filter, not bilinearly (see main()).
//   * It is one fragment pass writing two attachments (colour, depth kept for next frame's test),
//     not three compute passes.

layout (location = 0) in vec2 inUV;
layout (location = 0) out vec4 outColor;   // rgb = resolved HDR colour, a = how lately the pixel moved
layout (location = 1) out float outDepth;  // this frame's depth, for next frame's disocclusion test

layout (set = 0, binding = 0) uniform sampler2D sceneColor;
layout (set = 0, binding = 1) uniform sampler2D sceneDepth;
layout (set = 0, binding = 2) uniform sampler2D oitAccum;
layout (set = 0, binding = 3) uniform sampler2D oitReveal;
layout (set = 0, binding = 4) uniform sampler2D historyColor;
layout (set = 0, binding = 5) uniform sampler2D historyDepth;
layout (set = 0, binding = 6) uniform sampler2D moverVelocity;  // mover_velocity.frag; a = 0 where no tracked mover

layout(push_constant) uniform TaaPush {
    mat4  reproject;      // this frame's jittered clip space -> last frame's jittered clip space
    vec2  jitter;         // this frame's projection jitter, clip units
    vec2  prevJitter;     // last frame's
    vec2  extent;         // image size in pixels
    float historyWeight;  // most history a still, valid pixel keeps (reference default 0.92)
    int   flags;          // bit 0: the history is valid (else output the current colour);
                          // bit 2: show the reactive mask;
                          // bit 4: ignore the reactive mask
                          // bit 5: ignore the mover velocity image (tracked movers fall back to the mask)
                          // bit 1: take the current colour at the pixel's own texel (no resample)
                          // bit 3: resample the current colour bilinearly, as the reference does
} pc;

// The reference's constants (taa.wgsl).
const float MOVING_HISTORY_WEIGHT      = 0.5;
const float DISOCCLUDED_HISTORY_WEIGHT = 0.1;
const float MAX_VELOCITY_AT_1080P      = 30.0;
const float VELOCITY_DECAY             = 0.1;
const float STILL_NEW_SHARE            = 0.5;
const ivec2 CROSS[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));

ivec2 clamped(ivec2 p) { return clamp(p, ivec2(0), ivec2(pc.extent) - 1); }

// The pixel offset at which a frame of `jitter` drew what belongs at a pixel's centre.
vec2 jitterPixels(vec2 jitter) { return jitter * pc.extent * 0.5; }

// Scene colour with the transparent layer composited, bilinearly at `pixel` (integer = texel centre).
// The composite is the one post_process.frag does; it moves here so glass is resolved too.
// rgb = scene + transparency; a = reactive share: how much of the history to give up here because the
// current sample is the one to trust. From the scene image's alpha (1 = still surface, lower = a mover
// with no motion data) and from transparent coverage, as the reference does for water and particles.
vec4 sceneAndReactiveAt(vec2 pixel) {
    vec2 uv = (pixel + 0.5) / pc.extent;
    vec4 s = textureLod(sceneColor, uv, 0.0);
    vec3 c = s.rgb;
    float reactive = 1.0 - clamp(s.a, 0.0, 1.0);
    vec4 accum = textureLod(oitAccum, uv, 0.0);
    float reveal = textureLod(oitReveal, uv, 0.0).r;
    if (accum.a > 1e-5) { c = mix(accum.rgb / accum.a, c, reveal); reactive = max(reactive, clamp(1.0 - reveal, 0.0, 1.0)); }
    // A non-finite or negative value would live in the history for seconds.
    return vec4(clamp(c, vec3(0.0), vec3(65000.0)), reactive);
}
vec3 sceneAt(vec2 pixel) { return sceneAndReactiveAt(pixel).rgb; }

struct Reprojection {
    vec2  pixel;          // unjittered pixel position last frame
    bool  inside;
    bool  sky;
    float expectedDepth;  // the depth the history should hold there
};

// Where pixel `p`'s surface was last frame, with both frames' jitter taken out so a still pixel maps
// onto itself. The projection is infinite reverse-Z: depth 0 is the sky, which lands on w = 0 in
// world space and so reprojects by rotation alone, as it should.
// A pixel a tracked mover covers (mover_velocity pass): rg = its screen motion in pixels, b = its depth
// last frame. Zero alpha everywhere else.
vec4 trackedAt(ivec2 p) {
    if ((pc.flags & 32) != 0) return vec4(0.0);
    return texelFetch(moverVelocity, clamped(p), 0);
}

Reprojection reprojectPixel(ivec2 p, float depth) {
    Reprojection r;
    vec4 tracked = trackedAt(p);
    if (tracked.a > 0.5) {
        // The surface carries its own motion: follow it, not the camera alone.
        r.sky = false;
        r.pixel = vec2(p) - tracked.xy;
        r.expectedDepth = tracked.b;
        r.inside = all(greaterThanEqual(r.pixel, vec2(-0.5))) && all(lessThanEqual(r.pixel, pc.extent - 0.5));
        return r;
    }
    r.sky = depth <= 0.0;
    vec2 ndc = (vec2(p) + 0.5) / pc.extent * 2.0 - 1.0;
    vec4 prev = pc.reproject * vec4(ndc, depth, 1.0);
    float w = max(prev.w, 1e-6);
    vec2 prevNdc = prev.xy / w;
    r.expectedDepth = r.sky ? 0.0 : prev.z / w;
    r.pixel = (prevNdc * 0.5 + 0.5) * pc.extent - 0.5 - jitterPixels(pc.prevJitter) + jitterPixels(pc.jitter);
    r.inside = prev.w > 0.0 && all(greaterThanEqual(r.pixel, vec2(-0.5))) &&
               all(lessThanEqual(r.pixel, pc.extent - 0.5));
    return r;
}

// Whether the history holds nothing of what `p` sees.
bool newPixel(ivec2 p, float depth, float tolerance) {
    Reprojection r = reprojectPixel(p, depth);
    if (!r.inside) return true;
    float stored = texelFetch(historyDepth, clamped(ivec2(round(r.pixel))), 0).r;
    if (stored < 0.0) return true;                      // nothing was written there
    if ((stored <= 0.0) != r.sky) return true;          // sky against a surface, or the reverse
    if (r.sky) return false;
    return abs(stored - r.expectedDepth) > tolerance * r.expectedDepth;
}

vec3 bilinearIn(in vec3 block[16], ivec2 cell, vec2 f) {
    int first = cell.y * 4 + cell.x;
    return mix(mix(block[first], block[first + 1], f.x), mix(block[first + 4], block[first + 5], f.x), f.y);
}

vec4 sharpWeights(float f) {
    float f2 = f * f, f3 = f2 * f;
    return vec4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Catmull-Rom over the sixteen texels, kept within the range of the four around the position: a
// bilinear fetch softens the image a little every frame it moves; this keeps thin things, and its
// range keeps it from ringing.
vec3 sharpIn(in vec3 block[16], vec2 f) {
    vec4 across = sharpWeights(f.x), down = sharpWeights(f.y);
    vec3 sum = vec3(0.0), low = vec3(1e30), high = vec3(-1e30);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            vec3 t = block[y * 4 + x];
            sum += t * (across[x] * down[y]);
            if (x >= 1 && x <= 2 && y >= 1 && y <= 2) { low = min(low, t); high = max(high, t); }
        }
    return clamp(sum, low, high);
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, px, 0).r;
    outDepth = depth;

    // The reference fetches the current colour where the jitter drew the pixel's centre, bilinearly.
    // Bit 1 takes the pixel's own texel instead: sharper, and each frame's sample then sits a
    // fraction of a pixel off centre (the comparison is in docs/evidence/look/p2).
    vec2 unjittered = vec2(px) + (((pc.flags & 2) != 0) ? vec2(0.0) : jitterPixels(pc.jitter));
    vec4 currentAndReactive = sceneAndReactiveAt(unjittered);
    vec3 current = currentAndReactive.rgb;
    if ((pc.flags & 8) == 0 && (pc.flags & 2) == 0) {
        // The same unjittered position, fetched with the filter the history uses. The reference's
        // bilinear fetch, up to half a pixel off centre, averages four texels every frame: measured
        // against the supersampled image (tools/look_taa_truth.py) it left stills 9-11% softer than
        // that image; this leaves them 0-3% softer, for about 0.2 ms. Bit 3 restores the bilinear fetch.
        vec3 seen[16];
        ivec2 first = ivec2(floor(unjittered));
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                seen[y * 4 + x] = sceneAt(vec2(clamped(first + ivec2(x - 1, y - 1))));
        current = sharpIn(seen, fract(unjittered));
    }
    // Taken at the pixel's own texel too: a mover's edge must not inherit 'still' from its neighbour.
    float reactive = max(currentAndReactive.a, sceneAndReactiveAt(vec2(px)).a);
    // A tracked mover is reprojected exactly, so its history is as good as the still world's.
    bool tracked = trackedAt(px).a > 0.5;
    if (tracked) reactive = 0.0;
    if ((pc.flags & 16) != 0) reactive = 0.0;                      // debug: movers as if still (the 'before')
    if ((pc.flags & 4) != 0) { outColor = vec4(vec3(reactive), 0.0); return; }   // debug: the reactive mask
    if ((pc.flags & 1) == 0) { outColor = vec4(current, 0.0); return; }

    vec3 low = current, high = current;
    float depthN[4];
    float slope = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec3 n = sceneAt(unjittered + vec2(CROSS[i]));
        low = min(low, n); high = max(high, n);
        depthN[i] = texelFetch(sceneDepth, clamped(px + CROSS[i]), 0).r;
        if (depth > 0.0 && depthN[i] > 0.0) slope = max(slope, abs(depthN[i] - depth) / depth);
    }

    Reprojection r = reprojectPixel(px, depth);
    if (!r.inside) { outColor = vec4(current, 1.0); return; }

    float velocity = length(vec2(px) - r.pixel);
    // A marked mover carries no motion data, so its pixels count as moving at full speed. The stored
    // value then decays over ten frames on whatever the mover uncovers, which keeps the clamp on there:
    // without it the ground behind a running figure kept a tenth of the figure's colour and lost it at
    // only 4% a frame (a speckled trail; docs/evidence/look/p2/stress). The reference gets the same
    // effect from its per-object velocity.
    float mover = ((pc.flags & 16) != 0 || tracked) ? 0.0 : step(0.5, 1.0 - clamp(texelFetch(sceneColor, px, 0).a, 0.0, 1.0));
    float accumulated = max(texelFetch(historyColor, px, 0).a - VELOCITY_DECAY, max(clamp(velocity, 0.0, 1.0), mover));

    vec3 kept[16];
    ivec2 base = ivec2(floor(r.pixel));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            kept[y * 4 + x] = texelFetch(historyColor, clamped(base + ivec2(x - 1, y - 1)), 0).rgb;
    vec2 prevOffset = fract(r.pixel);
    vec3 old = sharpIn(kept, prevOffset);
    vec3 oldLow = old, oldHigh = old;
    for (int i = 0; i < 4; ++i) {
        vec3 n = bilinearIn(kept, ivec2(1) + CROSS[i], prevOffset);
        oldLow = min(oldLow, n); oldHigh = max(oldHigh, n);
    }

    // Clamp only as far as the pixel moved lately, or where the two ranges stopped overlapping (a
    // change of the light comes through at once).
    const vec3 sum = vec3(1.0);
    float clamping = accumulated;
    clamping = max(clamping, dot(low, sum) / (dot(oldHigh, sum) + 0.001) - 0.5);
    clamping = max(clamping, dot(oldLow, sum) / (dot(high, sum) + 0.001) - 0.5);
    old = mix(old, clamp(old, low, high), clamp(clamping, 0.0, 1.0));
    old = max(old, vec3(0.0));

    // Disoccluded only where the pixel and its four neighbours are all new, so a feature thinner than
    // a pixel, which the jitter hits only on some frames, keeps its history.
    float tolerance = clamp(0.05 + slope, 0.05, 0.10);
    bool disoccluded = newPixel(px, depth, tolerance);
    for (int i = 0; i < 4 && disoccluded; ++i)
        disoccluded = newPixel(clamped(px + CROSS[i]), depthN[i], tolerance);

    float historyWeight = DISOCCLUDED_HISTORY_WEIGHT;
    if (!disoccluded) {
        float maxVelocity = MAX_VELOCITY_AT_1080P * pc.extent.x / 1920.0;
        historyWeight = mix(pc.historyWeight, MOVING_HISTORY_WEIGHT, min(velocity, maxVelocity) / maxVelocity);
        if (accumulated <= 0.0) historyWeight = 1.0 - (1.0 - historyWeight) * STILL_NEW_SHARE;
    }
    historyWeight *= 1.0 - reactive;
    vec3 resolved = mix(current, old, historyWeight);
    outColor = vec4(resolved, accumulated);
}
