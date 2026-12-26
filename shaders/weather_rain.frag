#version 450
#extension GL_GOOGLE_include_directive : require
// Falling rain (LookQualityPlan P7). The reference draws rain as stateless streak quads in a box that
// wraps around the camera (40 x 32 x 40 m, 9 m/s, streak stretched along its velocity, at least 1.4
// pixels wide, faded near the eye, culled under cover). This engine has no particle pipeline in the
// scene pass, so the same picture is drawn by ONE full-screen blend: five vertical cylinder shells
// around the camera (2 to 26 m), each tiled into cells that hold one falling streak; a pixel's ray
// meets each shell once and asks whether a streak is there. Kept from the reference: the fall speed
// and its 15% spread, the minimum width in pixels, the near fade (0.3 to 1.2 m), and the cover test
// (no streak below the cover map's height). Not built: splashes, falling snow, wind slant.
// Because the shells are centred on the camera, the rain moves with the viewer when they walk.
#include "frame_ubo.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // a.x time (s), a.y rain amount

const int   LAYERS = 5;
const float FALL_SPEED = 9.0;         // m/s, the reference's
const float SPEED_RANDOM = 0.15;
const float STREAK_SECONDS = 0.045;   // exposure time the streak is stretched over
const float CELL_WIDTH = 0.28;        // m of arc per cell
const float CELL_HEIGHT = 5.0;        // m between one drop and the next in a column

float hash1(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

void main() {
    float rain = pc.a.y;
    ivec2 px = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, px, 0).r;
    vec2 ndc = (vec2(px) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 far = fx.invViewProj * vec4(ndc, depth <= 0.0 ? 1.0e-5 : depth, 1.0);
    vec3 rel = far.xyz / far.w;
    float sceneDist = depth <= 0.0 ? 1.0e6 : length(rel);
    vec3 dir = normalize(rel);
    float horiz = length(dir.xz);
    if (rain <= 0.0 || horiz < 0.08) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }

    // the angle one pixel covers, for the minimum streak width
    vec4 farX = fx.invViewProj * vec4(ndc + vec2(fx.screen.z * 2.0, 0.0), 0.5, 1.0);
    vec4 farC = fx.invViewProj * vec4(ndc, 0.5, 1.0);
    float pixelAngle = length(normalize(farX.xyz / farX.w) - normalize(farC.xyz / farC.w));

    float angle = atan(dir.z, dir.x);
    float acc = 0.0;
    for (int k = 0; k < LAYERS; ++k) {
        float radius = 2.0 * pow(1.9, float(k));
        float t = radius / horiz;                     // where the ray meets this shell
        if (t > sceneDist) break;
        vec3 world = dir * t + fx.cameraWorld.xyz;
        if (phxWeatherExposed(world, vec3(0.0)) < 0.5) continue;
        float u = angle * radius / CELL_WIDTH;
        float cell = floor(u);
        vec2 id = vec2(cell, float(k) * 17.0);
        if (hash1(id) > rain) continue;               // fewer streaks in light rain
        float centre = 0.2 + 0.6 * hash1(id + 3.1);
        float across = abs(fract(u) - centre) * CELL_WIDTH;
        float width = max(0.006, 1.4 * t * pixelAngle);
        float line = 1.0 - smoothstep(width * 0.5, width, across);
        if (line <= 0.0) continue;
        float speed = FALL_SPEED * (1.0 + SPEED_RANDOM * (hash1(id + 7.7) * 2.0 - 1.0));
        float along = fract((world.y + pc.a.x * speed) / CELL_HEIGHT + hash1(id + 5.3)) * CELL_HEIGHT;
        float len = speed * STREAK_SECONDS;
        float body = smoothstep(0.0, len * 0.25, along) * (1.0 - smoothstep(len * 0.6, len, along));
        acc += line * body * smoothstep(0.3, 1.2, t) / (1.0 + 0.06 * t);
    }
    acc = min(acc, 1.0);
    vec3 colour = (ubo.ambientColor * 1.2 + ubo.sunColor * 0.04) * vec3(0.85, 0.9, 1.0);
    outColor = vec4(colour * acc * 0.6, 1.0 - acc * 0.35);
}
