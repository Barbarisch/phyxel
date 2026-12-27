#version 450
#extension GL_GOOGLE_include_directive : require
// Falling rain (LookQualityPlan P7). The reference draws rain as stateless streak quads in a box that
// wraps around the camera (40 x 32 x 40 m, 9 m/s, streak stretched along its velocity, at least 1.4
// pixels wide, faded near the eye, culled under cover). This engine has no particle pipeline in the
// scene pass, so the same picture is drawn by ONE full-screen blend: five vertical cylinder shells
// around the camera (2 to 26 m), each tiled into cells that hold one falling streak; a pixel's ray
// meets each shell once and asks whether a streak is there. Kept from the reference: the fall speed
// and its 15% spread, the minimum width in pixels, the near fade (0.3 to 1.2 m), and the cover test
// (no streak below the cover map's height). Not built: splashes.
// Added for the weather system (docs/Weather.md): the streaks lean with the wind, and falling SNOW is
// the same shells with slow round flakes (1.3 m/s, a sideways drift) in place of streaks.
// Because the shells are centred on the camera, the rain moves with the viewer when they walk.
#include "frame_ubo.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // a.x time (s), a.y rain, a.z snowfall, a.w wind m/s; b.xy wind dir (xz)

const int   LAYERS = 8;
const float FALL_SPEED = 9.0;         // m/s, the reference's
const float SPEED_RANDOM = 0.15;
const float STREAK_SECONDS = 0.045;   // exposure time the streak is stretched over
const float CELL_WIDTH = 0.28;        // m of arc per cell
const float CELL_HEIGHT = 3.0;        // m between one drop and the next in a column

float hash1(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// One kind of precipitation over the five shells. Rain: long thin streaks. Snow: slow round flakes.
float precip(bool snow, float amount, vec3 dir, float horiz, float sceneDist, float pixelAngle) {
    float fall   = snow ? 1.3 : FALL_SPEED;
    float cellW  = snow ? 0.22 : CELL_WIDTH;
    float cellH  = snow ? 0.8 : CELL_HEIGHT;
    float seed   = snow ? 91.0 : 0.0;
    // Wind lean as a SHEAR of space, not a twist of each shell: a drop falls along (lean, -1), so in
    // the coordinates xz + lean * y its path is vertical. The shells are cylinders in those
    // coordinates, which makes every streak a straight line in the world and on screen (a per-shell
    // tangential lean made helices, seen as long arcs when looking up or down).
    vec2 leanV = pc.b.xy * min(pc.a.w * (snow ? 0.5 : 0.35) / fall, snow ? 2.5 : 0.9);
    vec2 sdir = dir.xz + leanV * dir.y;
    horiz = length(sdir);
    if (horiz < 0.08) return 0.0;                     // looking along the fall line
    float angle = atan(sdir.y, sdir.x);
    float acc = 0.0;
    for (int k = 0; k < LAYERS; ++k) {
        float radius = 1.5 * pow(1.6, float(k));      // 1.5 m to 40 m
        float t = radius / horiz;                     // where the ray meets this shell
        if (t > sceneDist) break;
        vec3 world = dir * t + fx.cameraWorld.xyz;
        if (phxWeatherExposed(world, vec3(0.0)) < 0.5) continue;
        float u = angle * radius / cellW;
        float cell = floor(u);
        vec2 id = vec2(cell, float(k) * 17.0 + seed);
        if (hash1(id) > amount * 1.3) continue;       // fewer in light weather; every cell in a downpour
        float speed = fall * (1.0 + SPEED_RANDOM * (hash1(id + 7.7) * 2.0 - 1.0));
        float along = fract((world.y + pc.a.x * speed) / cellH + hash1(id + 5.3)) * cellH;
        float centre = 0.2 + 0.6 * hash1(id + 3.1);
        // Rain fades in later than the reference's 0.3 to 1.2 m: a 0.4 m streak on a shell 1.5 to 2.5 m
        // away spans a tenth of the view and read as a few long bright lines across the frame.
        float fade = snow ? smoothstep(0.3, 1.2, t) : smoothstep(1.5, 5.0, t);
        if (snow) {
            centre += 0.12 * sin(pc.a.x * (0.9 + hash1(id + 1.7)) + hash1(id + 9.1) * 6.2831);
            float size = max(0.014, 1.3 * t * pixelAngle);
            vec2 d = vec2((fract(u) - centre) * cellW, along - cellH * 0.5);
            acc += (1.0 - smoothstep(size * 0.5, size, length(d))) * fade / (1.0 + 0.03 * t);
        } else {
            float across = abs(fract(u) - centre) * cellW;
            // Never wider than a fraction of its cell: looking steeply down, t is large, and a width of
            // "1.4 pixels at distance t" used to exceed the cell and draw the streak as a ring round the nadir.
            float width = min(max(0.006, 1.4 * t * pixelAngle), cellW * 0.12);
            float line = 1.0 - smoothstep(width * 0.5, width, across);
            if (line <= 0.0) continue;
            // A pixel's footprint along the fall direction grows as the view steepens; a streak shorter
            // than that is drawn at the footprint's length and dimmed by the same ratio (no shimmer).
            float len = speed * STREAK_SECONDS;
            float footprint = 1.5 * t * pixelAngle / max(horiz, 0.08);
            float drawn = max(len, footprint);
            float body = smoothstep(0.0, drawn * 0.25, along) * (1.0 - smoothstep(drawn * 0.6, drawn, along));
            acc += line * body * (len / drawn) * fade * smoothstep(0.15, 0.45, horiz) / (1.0 + 0.04 * t);
        }
    }
    return min(acc, 1.0);
}

void main() {
    float rain = pc.a.y, snowfall = pc.a.z;
    ivec2 px = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, px, 0).r;
    vec2 ndc = (vec2(px) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 far = fx.invViewProj * vec4(ndc, depth <= 0.0 ? 1.0e-5 : depth, 1.0);
    vec3 rel = far.xyz / far.w;
    float sceneDist = depth <= 0.0 ? 1.0e6 : length(rel);
    vec3 dir = normalize(rel);
    float horiz = length(dir.xz);
    if (rain <= 0.0 && snowfall <= 0.0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }

    // the angle one pixel covers, for the minimum streak width
    vec4 farX = fx.invViewProj * vec4(ndc + vec2(fx.screen.z * 2.0, 0.0), 0.5, 1.0);
    vec4 farC = fx.invViewProj * vec4(ndc, 0.5, 1.0);
    float pixelAngle = length(normalize(farX.xyz / farX.w) - normalize(farC.xyz / farC.w));

    float streaks = rain > 0.0 ? precip(false, rain, dir, horiz, sceneDist, pixelAngle) : 0.0;
    float flakes = snowfall > 0.0 ? precip(true, snowfall, dir, horiz, sceneDist, pixelAngle) : 0.0;
    vec3 light = ubo.ambientColor * 1.2 + ubo.sunColor * 0.04;
    vec3 colour = light * vec3(0.85, 0.9, 1.0) * streaks * 0.6 + (ubo.ambientColor * 1.6 + ubo.sunColor * 0.25) * flakes;
    outColor = vec4(colour, 1.0 - min(streaks * 0.35 + flakes * 0.7, 1.0));
}
