// Volumetric clouds, shared (LookQualityPlan P8), after the reference's clouds.wgsl: layer shape,
// density, phase and light depth. Constants are the reference's unless a line says otherwise.
// Requires: screenfx.glsl (the PhxScreenFx block) and the three noise samplers declared by the includer:
//   cloudShapeNoise (3D, r = perlin-worley, gba = worley fbm at 4 / 8 / 16 cells)
//   cloudDetailNoise (3D, rgb = worley fbm at 2 / 4 / 8 cells)
//   cloudWeatherNoise (2D, r = coverage, g = type)
// Lengths are METRES throughout (the reference mixes km and m).
#ifndef PHYXEL_CLOUDS_GLSL
#define PHYXEL_CLOUDS_GLSL

const float kCloudMaxDistance = 60000.0;
const float kCloudDetailWind = 1.6;
const int   kCloudOctaves = 3;
const float kCloudDetailErosion = 0.6;
const float kCloudCoverageBand = 0.7;
const float kCloudCoverageCurve = 0.65;
const float kCloudOvercastStart = 0.75;
const float kCloudOvercastReach = 0.8;
const float kCloudEdgeSharpness = 1.2;
const float kCloudPlanetRadius = 6360000.0;
// The reference's scales (settings.rs Clouds::default): shape 6000 m, detail 1500 m, weather 40 km.
const float kCloudShapeScale = 6000.0;
const float kCloudDetailScale = 1500.0;
const float kCloudWeatherScale = 40000.0;
const float kCloudExtinction = 0.06;
const float kCloudForwardG = 0.7;
const float kCloudBackG = -0.25;
const float kCloudBackWeight = 0.3;

float phxCloudRemap(float v, float lo, float hi, float nlo, float nhi) {
    return nlo + (v - lo) * (nhi - nlo) / (hi - lo);
}
float phxCloudHeightProfile(float height, float kind) {
    float base = smoothstep(0.0, mix(0.12, 0.06, kind), height);
    float topStart = mix(0.08, 0.15, kind);
    float topEnd = mix(0.3, 1.0, kind);
    float top = clamp(phxCloudRemap(height, topStart, topEnd, 1.0, 0.0), 0.0, 1.0);
    return base * sqrt(top);
}
// x coverage, y kind
vec2 phxCloudWeather(vec2 posXZ) {
    vec4 w = textureLod(cloudWeatherNoise, (posXZ - fx.cloudC.xz) / kCloudWeatherScale, 0.0);
    float coverage = fx.cloudA.x;
    float threshold = 1.0 - pow(coverage, kCloudCoverageCurve)
                    - kCloudOvercastReach * smoothstep(kCloudOvercastStart, 1.0, coverage);
    return vec2(clamp(phxCloudRemap(w.r, threshold, threshold + kCloudCoverageBand, 0.0, 1.0), 0.0, 1.0),
                clamp(fx.cloudA.z + (w.g - 0.5) * 0.5, 0.0, 1.0));
}
// position: world metres (y = altitude above sea level); height: 0..1 through the layer.
float phxCloudDensity(vec3 position, float height, bool detailed) {
    if (height <= 0.0 || height >= 1.0) return 0.0;
    vec2 weather = phxCloudWeather(position.xz);
    float profile = phxCloudHeightProfile(height, weather.y) * weather.x;
    if (profile <= 0.0) return 0.0;
    vec4 shape = textureLod(cloudShapeNoise, (position - fx.cloudC.xyz) / kCloudShapeScale, 0.0);
    float shapeFbm = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
    float noise = clamp(phxCloudRemap(shape.r, shapeFbm - 1.0, 1.0, 0.0, 1.0), 0.0, 1.0);
    if (detailed) {
        vec3 dp = (position - fx.cloudC.xyz * kCloudDetailWind) / kCloudDetailScale;
        vec3 detail = textureLod(cloudDetailNoise, dp, 0.0).rgb;
        float detailFbm = detail.r * 0.625 + detail.g * 0.25 + detail.b * 0.125;
        float erosion = mix(detailFbm, 1.0 - detailFbm, clamp(height * 3.0, 0.0, 1.0)) * kCloudDetailErosion * fx.cloudA.w;
        noise = clamp(phxCloudRemap(noise, erosion, 1.0, 0.0, 1.0), 0.0, 1.0);
    }
    return clamp((noise - (1.0 - profile)) * kCloudEdgeSharpness, 0.0, 1.0);
}
float phxCloudExtinction(float density) { return density * fx.cloudA.y * kCloudExtinction; }
float phxCloudLayerHeight(float altitudeM) { return (altitudeM - fx.cloudB.x) / fx.cloudB.y; }
float phxCloudSphereExit(float radius, float mu, float sphere) {
    float projected = radius * mu;
    float disc = projected * projected + (sphere - radius) * (sphere + radius);
    return -projected + sqrt(max(disc, 0.0));
}
float phxCloudHG(float c, float g) {
    float g2 = g * g;
    float d = 1.0 + g2 - 2.0 * g * c;
    return (1.0 - g2) / (12.566370614 * d * sqrt(d));
}
float phxCloudPhase(float c, float ecc) {
    return mix(phxCloudHG(c, kCloudForwardG * ecc), phxCloudHG(c, kCloudBackG * ecc), kCloudBackWeight);
}
float phxCloudLightDepth(vec3 position, vec3 towards, int steps) {
    float stepLen = fx.cloudB.y / (float(steps) * max(towards.y, 0.25));
    float depth = 0.0;
    for (int i = 0; i < steps; ++i) {
        float d = stepLen * (float(i) + 0.5);
        vec3 p = position + towards * d;
        depth += phxCloudExtinction(phxCloudDensity(p, phxCloudLayerHeight(p.y), i < 2)) * stepLen;
    }
    return depth;
}
#endif
