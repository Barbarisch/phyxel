#version 450
#extension GL_GOOGLE_include_directive : require
// The weather cover map (LookQualityPlan P7), after the reference's cover map: for each texel of a
// 256 x 256 square around the viewer (96 m across, texel-snapped), the world height of the highest
// solid voxel in that column, found by one downward ray through the micro occupancy. Rebuilt every
// frame, so an edit (a roof broken open) shows the next frame. Readers: phxWeatherExposed
// (screenfx.glsl) - a point is in the weather if it is not below this height.
// Drawn into the corner of a half-resolution target; r = height (a column with nothing in it: -1e6).
// What the occupancy does not hold does not shelter: leaves, grass, characters, debris, doors.
#include "frame_ubo.glsl"
#include "occupancy.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // a: min x, min z, extent, top y; b.x: bottom y

void main() {
    vec2 xz = pc.a.xy + gl_FragCoord.xy * (pc.a.z / 256.0);
    float h = -1.0e6;
    vec3 hit, n;
    if ((ubo.occupancyBox.w & 1) != 0 &&
        phxDdaTraceProbe(vec3(xz.x, pc.a.w, xz.y), vec3(xz.x, pc.b.x, xz.y), ubo.occupancyBox, hit, n))
        h = hit.y;
    outColor = vec4(h, 0.0, 0.0, 1.0);
}
