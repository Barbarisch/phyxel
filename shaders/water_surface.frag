#version 450
#extension GL_GOOGLE_include_directive : require
#include "lighting.glsl"   // shared lighting model
//
// water_surface.frag — WaterCore Phase F (docs/WaterCore.md 17): shading of the simulated water's
// own surface mesh. All the shading lives in water_common.glsl, shared with the sea sheet, so the
// two cannot drift apart; this stage supplies the per-fragment inputs: the mesh's own normal (the
// height field's shape IS the water's shape - a wake, a splash ring, a slosh are geometry, not a
// ripple texture), the run's thickness as the absorption floor, and the top/side flag.
//
// Outputs LINEAR HDR; the one tone map lives in post_process.frag (see water_cell.frag's note).
//
layout(location = 0) in vec3  fragWorldPos;
layout(location = 1) in float fragDepth;
layout(location = 2) in float fragSide;
layout(location = 3) in vec3  fragNormal;
layout(location = 4) in float fragFoam;   // G2
layout(location = 5) in vec2  fragFlow;   // G2
layout(location = 6) flat in float fragRipple;   // 22: ripple layer + 1 (0 = none)
layout(location = 0) out vec4 outColor;

// Shared scene UBO — declared as a std140 PREFIX (only the fields we use, in order).
layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrix;
    vec3 sunDirection;
    vec3 sunColor;
    uint numInstances;
    float ambientLight;
    float emissiveMultiplier;
    vec3  cameraPosition;
    mat4  reflectedViewProj;
    float elapsedTime;
    mat4  viewProj;
    mat4  biasedLightSpace;
    vec3  cameraWorld;
    int   debugShadowMode;
    float shadowDepthRange;
    vec4  grassDisplacers[16];
    vec4  grassDisplacersAux[16];
    ivec4 grassDisplacerMeta;
    mat4  biasedLightSpaceNear;
    vec4  shadowCascadeNear;
    mat4  lightSpaceMatrixNear;
    mat4  biasedLightSpaceFar;
    vec4  shadowCascadeFar;
    mat4  lightSpaceMatrixFar;
    vec3  ambientColor;
    vec3  hazeHorizonColor;
    vec3  hazeZenithColor;
    vec3  moonDirection;
    vec3  moonColor;
    float exposure;
    int   tonemapCurve;
    // 21.3: std140 is positional - the lit in-scatter needs occupancyBox / giProbeGrid (gi_field.glsl)
    vec4  skyBodyDirRadius[4];
    vec4  skyBodyDisc[4];
    vec4  skyBodyLitDir[4];
    vec4  skyBodyLight[4];
    int   skyBodyCount;
    ivec4 occupancyBox;
    vec4  giProbeGrid;
} ubo;

layout(set = 1, binding = 0) uniform sampler2D refractionTex;
layout(set = 1, binding = 1) uniform sampler2D sceneDepthTex;
// 22 (WaterCore.md 22.4): the ripple layers - per layer geo = (world origin x, z, 1/pitch, -), meta = (offset, nx, nz,
// smooth); heights in metres, row-major per layer. L2 (43.2): fade = (viewer x, viewer z, near, far) - the ripples' weight by the
// HORIZONTAL distance to the viewer, a pure function of world position (far < 0 = none, weight 1).
layout(std430, set = 1, binding = 2) readonly buffer Ripples { vec4 fade; vec4 geo[8]; ivec4 meta[8]; vec4 far[8];   // far: 58.8
    vec4 edgeParams; ivec4 edgeBox[8]; float edgeTops[73728];   // 58.11 (read by the vertex stage)
    float rh[]; } rip;
// WaterLocality::detail: 1 at or under near, 0 at or over far, a smoothstep between (far <= near: a hard reach at near)
float rippleWeight(vec2 xz) {
    const vec4 f = rip.fade;
    if (f.w < 0.0) return 1.0;
    const float d = length(xz - f.xy);
    if (d <= f.z) return 1.0;
    if (d >= f.w) return 0.0;
    const float t = (d - f.z) / (f.w - f.z);
    return 1.0 - t * t * (3.0 - 2.0 * t);
}
float rippleAt(int L, int x, int z) {
    const ivec4 m = rip.meta[L];
    // 54.4 (W5.3): outside the layer's window the water has no ripple (0) - the river layer is drawn on record tiles that reach past
    // its window; the old clamp smeared the edge row outward (harmless while a layer covered its whole field: its rim absorbs to 0)
    if (x < 0 || z < 0 || x >= m.y || z >= m.z) return 0.0;
    return rip.rh[m.x + x + m.y * z];
}
// The ripple slope (dr/dx, dr/dz) and height at world xz. FACETS (default): the slope of
// the canonical 1/8 m cell the point lies in - constant over the square. Smooth (A/B): the bilinear surface's gradient.
vec3 rippleSample(int L, vec2 xz) {
    const vec4 g = rip.geo[L]; const ivec4 m = rip.meta[L];
    if (m.y <= 0) return vec3(0.0);
    const vec2 c = (xz - g.xy) * g.z;
    if (m.w == 0) {
        const ivec2 i = ivec2(floor(c));
        if (i.x < 0 || i.y < 0 || i.x >= m.y || i.y >= m.z) return vec3(0.0);
        const float dx = (rippleAt(L, i.x + 1, i.y) - rippleAt(L, i.x - 1, i.y)) * 0.5 * g.z;
        const float dz = (rippleAt(L, i.x, i.y + 1) - rippleAt(L, i.x, i.y - 1)) * 0.5 * g.z;
        return vec3(dx, dz, rippleAt(L, i.x, i.y));
    }
    const vec2 p = c - 0.5; const ivec2 i = ivec2(floor(p)); const vec2 t = p - vec2(i);
    const float h00 = rippleAt(L, i.x, i.y), h10 = rippleAt(L, i.x + 1, i.y), h01 = rippleAt(L, i.x, i.y + 1), h11 = rippleAt(L, i.x + 1, i.y + 1);
    const float dx = mix(h10 - h00, h11 - h01, t.y) * g.z, dz = mix(h01 - h00, h11 - h10, t.x) * g.z;
    return vec3(dx, dz, mix(mix(h00, h10, t.x), mix(h01, h11, t.x), t.y));
}

// 58.8 (item 6): the far ripple - engine/include/core/water/FarRipple.h's farRippleSlope LINE FOR LINE (WaterFarRippleTest pins the
// rules there): 3 octaves x 8 directional sine trains (each its own wavelength), fixed incommensurate directions (no tiling, no cell borders), deep-water speed,
// each octave's per-axis slope RMS = its band's S; an octave under kFarPixelsPerWave pixels draws nothing (detail fades, motion never)
const float kFarLambda[3] = float[3](0.45, 1.8, 7.1);
const float kFarAngle0[3] = float[3](0.37, 1.91, 4.27);
const float kFarPhase[8] = float[8](0.0, 2.1, 4.4, 1.3, 5.7, 3.2, 0.9, 2.6);
const float kFarSpread[8] = float[8](0.7745967, 0.8366600, 0.9055385, 0.9746794, 1.0488088, 1.1180340, 1.2041595, 1.2884099);
vec2 farRippleSlope(vec2 xz, float t, vec3 S, float pixelM) {
    vec2 slope = vec2(0.0);
    for (int b = 0; b < 3; ++b) {
        if (S[b] <= 0.0) continue;
        const float lambda = kFarLambda[b];
        const float vis = clamp(lambda / (4.0 * max(pixelM, 1e-6)) - 1.0, 0.0, 1.0);
        if (vis <= 0.0) continue;
        for (int i = 0; i < 8; ++i) {
            const float k = 6.2831853 / (lambda * kFarSpread[i]), w = sqrt(9.81 * k);
            const float a = S[b] * sqrt(4.0 / 8.0) / k;
            const float ang = kFarAngle0[b] + 2.399963 * float(i);
            const vec2 d = vec2(cos(ang), sin(ang));
            const float ph = k * dot(d, xz) - w * t + kFarPhase[i];
            slope += vis * a * k * cos(ph) * d;
        }
    }
    return slope;
}
// 58.8: 1 inside the layer's window, 0 past it, a linear ramp over its last 2 m (the simulated rings hand over to the far ripple there)
float rippleWindowWeight(int L, vec2 xz) {
    const vec4 g = rip.geo[L]; const ivec4 m = rip.meta[L];
    if (m.y <= 0) return 0.0;
    const vec2 c = (xz - g.xy) * g.z;
    const float edge = min(min(c.x, float(m.y) - c.x), min(c.y, float(m.z) - c.y)) / g.z;   // metres to the nearest window edge
    return clamp(edge / 2.0, 0.0, 1.0);
}

// Must match water_surface.vert's block exactly. 128 bytes.
layout(push_constant) uniform PushConstants {
    mat4 viewProj;
    vec4 camPosTime;
    vec4 screen;
    vec4 look0;      // G3: tint.rgb (x < 0 = unset), clarity m (0 = derived)
    vec4 look1;      // G3: turbidity (< 0 = derived), roughness (< 0 = derived); z: 1 = 22.12 horizon guard OFF; w: default clarity m (25.26)
} pc;

#include "water_common.glsl"
#include "screenfx.glsl"   // the fog a surface drawn after the fog composite takes itself (phxFogForward)

void main() {
    WaterSurfaceInput inp;
    inp.worldPos     = fragWorldPos;
    inp.camPos       = pc.camPosTime.xyz;
    inp.time         = pc.camPosTime.w;
    inp.screenSize   = pc.screen.xy;
    inp.fragDepthNdc = gl_FragCoord.z;
    inp.fragCoord    = gl_FragCoord.xy;
    inp.sideFace     = fragSide > 1.5 ? 0.0 : fragSide;   // 21: side 2 = a droplet cube
    inp.droplet      = fragSide > 1.5 ? 1.0 : 0.0;
    inp.minThickness = fragDepth;          // the solver knows how deep this run is
    // G2: the solver's surface velocity drives the ripple advection and the whitewater streaks, its
    // foam field (bore fronts, convergence, the swash tongue) the whitewater itself.
    const float speed = length(fragFlow);
    inp.flowDir      = speed > 1e-3 ? fragFlow / speed : vec2(0.0);
    inp.flowStrength = clamp(speed / 2.0, 0.0, 1.0);   // 2 m/s = full streaking
    inp.foam         = clamp(fragFoam, 0.0, 1.0);
    // The mesh normal is the water's real shape. A lateral face is a vertical wall of water; its
    // normal points out of the water.
    const vec3 meshNormal = normalize(fragNormal);
    vec3 n = meshNormal;
    if (dot(n, pc.camPosTime.xyz - fragWorldPos) < 0.0) n = -n;   // face the viewer (an underwater camera sees the underside)
    const int dbg = int(pc.screen.z + 0.5);   // water_render_core {debug: 0..5}
    // 22: the ripple layer tilts the top surface (not side faces, not droplet cubes)
    const int rl = int(fragRipple + 0.5) - 1;
    vec3 rs = vec3(0.0);
    // Kept separately from rs so debug 7 can report the physical simulated ripple before
    // the material turns its normal into reflection/refraction.
    vec3 disturbance = vec3(0.0);
    if (rl >= 0 && rl < 8 && fragSide < 0.5) {
        disturbance = rippleSample(rl, fragWorldPos.xz);
        rs = disturbance * rippleWeight(fragWorldPos.xz);   // L2: tilt and height faded alike
        if (rip.far[rl].w > 0.5) {   // 58.8: where the simulated rings fade (distance) or end (the window), the far ripple takes over
            const float w = rippleWeight(fragWorldPos.xz) * rippleWindowWeight(rl, fragWorldPos.xz);
            const vec2 fw = fwidth(fragWorldPos.xz);
            rs = rippleSample(rl, fragWorldPos.xz) * w;
            rs.xy += (1.0 - w) * farRippleSlope(fragWorldPos.xz, pc.camPosTime.w, rip.far[rl].xyz, max(fw.x, fw.y));
        }
        rs *= rip.geo[rl].w;   // the layer's drawn gain: 1 for every layer except the river's under its look switch (water_ripples {river: {gain}})
        if (n.y > 0.0) n = normalize(n + vec3(-rs.x, 0.0, -rs.y));
    }
    if (dbg == 7) {
        // A magnitude instrument, not patch membership. The previous categorical view painted
        // an entire awake patch when any non-zero flow existed and therefore hid the wave fronts
        // being investigated. Red/blue are the signed, actually drawn ripple displacement;
        // green is its drawn slope plus physical mesh slope/flow. Exponential gain keeps zero
        // exactly zero while making sub-millimetre changes visible without saturating centimetres.
        vec3 rasterNormal = normalize(cross(dFdx(fragWorldPos), dFdy(fragWorldPos)));
        const float rasterTilt = length(rasterNormal.xz) / max(abs(rasterNormal.y), 1.0e-4);
        const float meshTilt = length(meshNormal.xz) / max(abs(meshNormal.y), 1.0e-4);
        const float crest = 1.0 - exp(-max(rs.z, 0.0) * 400.0);
        const float trough = 1.0 - exp(-max(-rs.z, 0.0) * 400.0);
        const float slope = 1.0 - exp(-max(length(rs.xy), max(rasterTilt, meshTilt)) * 80.0);
        const float flow = 1.0 - exp(-speed * 40.0);
        const vec3 signal = vec3(max(crest, flow * 0.65), max(slope, flow), trough);
        const float invExposure = 1.0 / max(ubo.exposure, 1.0e-4);
        const vec3 displayLinear = vec3(0.035) + signal * 0.965;
        outColor = vec4(displayLinear * invExposure, 1.0);
        return;
    }
    // Diagnostic 9: source-separated disturbance magnitude. This is the companion to debug 7's
    // signed result: red is physical raster/mesh slope, green is the RippleLayer's drawn slope,
    // blue is solver surface flow. A remote event can therefore be assigned to geometry, ripple,
    // or velocity without inferring its source from the lit material.
    if (dbg == 9) {
        vec3 rasterNormal = normalize(cross(dFdx(fragWorldPos), dFdy(fragWorldPos)));
        const float rasterTilt = length(rasterNormal.xz) / max(abs(rasterNormal.y), 1.0e-4);
        const float meshTilt = length(meshNormal.xz) / max(abs(meshNormal.y), 1.0e-4);
        const float physical = 1.0 - exp(-max(rasterTilt, meshTilt) * 80.0);
        const float ripple = 1.0 - exp(-length(rs.xy) * 80.0);
        const float flow = 1.0 - exp(-speed * 40.0);
        const vec3 signal = vec3(physical, ripple, flow);
        outColor = vec4((vec3(0.035) + signal * 0.965) / max(ubo.exposure, 1.0e-4), 1.0);
        return;
    }
    if (dbg == 1) { outColor = vec4(n * 0.5 + 0.5, 1.0); return; }   // the mesh normal as colour: shape only
    if (dbg == 6) { outColor = vec4(inp.foam, inp.flowStrength, 0.0, 1.0); return; }   // G2 tap: foam (red) and flow strength (green) as fed by the solver
    inp.baseNormal   = n;
    inp.wavePhase    = 0.0;
    inp.breakDepth   = 0.0;
    inp.restLevelY   = -1e9;               // the solver decides the level per sub-column
    // G3: the body's look (one draw per field). Unset knobs keep the derived values below.
    inp.turbidity    = pc.look1.x >= 0.0 ? pc.look1.x : 0.0;
    inp.roughness    = (pc.look1.y >= 0.0 ? pc.look1.y : 0.35) + 0.45 * inp.flowStrength;   // base: a pond is calmer than the sea's shipped detail (17.3); moving water is choppier (G2)
    inp.tint         = max(pc.look0.rgb, vec3(0.0));
    inp.tintSet      = pc.look0.r >= 0.0 ? 1.0 : 0.0;
    // 25.26 M: a body's own clarity wins; else the simulated water's DEFAULT (look1.w, `water_render_core {default_clarity}`,
    // 5 m Secchi - slightly murky, the owner 2026-10-12); 0 there = the derived Pope & Fry clear water (~10.8 m), the old look
    inp.clarity      = pc.look0.a > 0.0 ? pc.look0.a : max(pc.look1.w, 0.0);
    inp.viewProj     = pc.viewProj;
    inp.ssr          = 0.0;
    inp.debugMode    = dbg;
    inp.horizonGuard = pc.look1.z > 0.5 ? 0.0 : 1.0;   // 22.12 B2: water_render_core {horizon_guard: false} sets look1.z = 1 (A/B only)
    inp.shoreFoam    = 0.0;                 // no shoreline model on simulated water: its edge IS the mesh; foam comes from the solver (F2)
    inp.scatterLit   = pc.screen.w > 0.5 ? 0.0 : 1.0;   // 21.3: water_render_core {scatter: "legacy"} sets w = 1 (A/B only)

    outColor = shadeWaterSurface(inp);
    // Water is drawn after the fog composite, so it takes the fog here.
    outColor.rgb = phxFogForward(outColor.rgb, fragWorldPos - pc.camPosTime.xyz, ubo.ambientColor);
}
