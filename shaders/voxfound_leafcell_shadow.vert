#version 450

// Canopy caster for the 1/8 m world, MID and NEAR cascades: each leaf sprig's CELL casts as a solid disc. The leaf
// cards themselves never cast.
//
// Why (measured 2026-12-01, docs/LightingPipeline.md section 9): a leaf card is a thin, randomly oriented quad. Seen
// from the light it is mostly a sub-texel sliver of the mid map (0.1125 m a texel), so the set of texels it writes
// changes as the light basis turns with the day cycle (0.3 deg/s) -- the same failure grass blades had in the mid map
// (docs/NearShadowCascade.md). A tree's whole shadow was those cards: 3.42 % of the view changed per ~1.1 s from the
// sun alone, 0.26 % with the card casters off. Casting the cards into the NEAR cascade only (0.0195 m a texel) was
// tried next and removed (2026-12-02): 1.27 ms of shadow pass for little on the ground (receivers take
// min(near, mid), so the mid mass already covered it) and card-on-card flips in the canopy (7.49 % of a canopy crop
// against 4.72 % without them). Their shader, voxfound_foliage_shadow.vert, is deleted.
//
// What casts here instead: one disc per sprig instance (a sprig = an exposed leaf cell kept by the hash thinning,
// VoxFound::foliageSprigs), centred on the cell centre, facing the light, radius = pc.cardSize -- the half-extent of
// the cards that cell draws, so the disc is the light's view of the ball those cards fill. No per-card hash, no
// jitter, no wind and no cutout: the shape depends on the cell position alone, so it does not re-rasterise when the
// light turns (7.5 mid texels across, 21.5 near texels).
//
// INSET. The disc is pushed pc.cardSize AWAY from the light, behind the cell centre. A card reaches at most about its
// half-extent behind its own cell centre, so a cell's disc does not shade the cards that cell draws; it shades what
// lies deeper in the canopy and the ground. Without the inset the solid mass would black out the canopy's own outer
// cards. The offset is applied here, in clip space along the light's depth axis; no global shadow bias changes.
//
// Same vertex inputs, set 0 and push constants as the leaf cards (FoliagePush), so it shares that pipeline layout.
// Depth-only, no fragment stage. One pipeline per cascade (each built against its own map -- caster pipelines bake a
// static viewport, rule R5); kCascade picks the light matrix.
layout(constant_id = 0) const int kCascade = 0;   // 0 = mid (ubo.lightSpaceMatrix), 1 = near (ubo.lightSpaceMatrixNear)

layout(location = 0) in uint inPacked;  // 0-7 x |8-15 y |16-23 z (1/8 m cell, 0-255) |24-27 sky
layout(location = 1) in uint inTex;     // unused here (declared: the binding carries it)

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrix;
    vec3 sunDirection;
    vec3 sunColor;
    uint numInstances;
    float ambientLight;
    float emissiveMultiplier;
    vec3 cameraPosition;
    mat4 reflectedViewProj;
    float elapsedTime;
    mat4 viewProj;
    mat4 biasedLightSpace;
    // ---- prefix to reach lightSpaceMatrixNear (std140 is positional; must match UniformBufferObject) ----
    vec3 cameraWorld;
    int  debugShadowMode;
    float shadowDepthRange;
    vec4  grassDisplacers[16];
    vec4  grassDisplacersAux[16];
    ivec4 grassDisplacerMeta;
    mat4 biasedLightSpaceNear;
    vec4 shadowCascadeNear;
    mat4 lightSpaceMatrixNear;  // raw near matrix (caster pass only)
} ubo;

layout(push_constant) uniform PushConstants {
    vec3  chunkBaseOffset;   // chunk origin, camera-relative
    float cardSize;          // leaf card half-extent = the disc radius and the inset
    float windStrength;
    float radius;            // the cards' safety cull cap (a cell whose cards are not drawn does not cast)
    uint  cardsPerVoxel;
    float windDirX;
    float windDirZ;
    float windBase;
    float gustAmp;
    float gustScale;
    float windScrollX;
    float windScrollZ;
    float absBaseX;
    float absBaseY;
    float absBaseZ;
    float windAniso;
} pc;

void main() {
    vec3 cell = vec3(float(inPacked & 0xFFu), float((inPacked >> 8) & 0xFFu), float((inPacked >> 16) & 0xFFu));
    vec3 center = pc.chunkBaseOffset + (cell + 0.5) / 8.0;   // 1/8 m cell centre, camera-relative metres

    // Octagon fan: triangle t of 6 = (v0, v[t+1], v[t+2]), vertices on the circle of radius 1.
    int tri = gl_VertexIndex / 3;
    int k   = gl_VertexIndex - tri * 3;
    int vi  = (k == 0) ? 0 : tri + k;
    float a = float(vi) * 0.78539816;   // 2 pi / 8
    vec2 q  = vec2(cos(a), sin(a));

    // The light matrix is orthographic (orthoRH_ZO x lookAt): its rows are the light's right / up / depth axes times
    // the world-to-clip scale. Offsetting in clip space by (world length x that scale) is a world-space offset along
    // those axes: the disc lies in the plane facing the light, and +z is away from the light (forward-Z shadow pass).
    mat4 light = (kCascade == 1) ? ubo.lightSpaceMatrixNear : ubo.lightSpaceMatrix;
    mat3 rows = transpose(mat3(light));
    vec3 s = vec3(length(rows[0]), length(rows[1]), length(rows[2]));

    float dist = length(ubo.cameraPosition - center);
    float r = pc.cardSize * (dist > pc.radius ? 0.0 : 1.0);

    vec4 clip = light * vec4(center, 1.0);
    clip.xy += q * r * s.xy;
    clip.z  += pc.cardSize * s.z;   // the inset
    gl_Position = clip;
}
