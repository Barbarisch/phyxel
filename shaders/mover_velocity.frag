#version 450

// See mover_velocity.vert. Output, per pixel a tracked mover covers:
//   rg = how far the surface moved on screen since last frame, in pixels, with both frames' jitter
//        taken out (a still surface under a still camera writes 0)
//   b  = the depth it had last frame (what the resolve's kept depth should hold there)
//   a  = 1 (0 everywhere else: the image is cleared each frame)

layout(location = 0) in vec4 vCurClip;
layout(location = 1) in vec4 vPrevClip;
layout(location = 2) in flat vec4 vJitters;
layout(location = 3) in flat vec2 vExtent;
layout(location = 0) out vec4 outVelocity;

void main() {
    if (vPrevClip.w <= 1e-6) { outVelocity = vec4(0.0); return; }   // was behind the camera: untracked
    vec2 cur = vCurClip.xy / vCurClip.w - vJitters.xy;
    vec2 prev = vPrevClip.xy / vPrevClip.w - vJitters.zw;
    outVelocity = vec4((cur - prev) * 0.5 * vExtent, vPrevClip.z / vPrevClip.w, 1.0);
}
