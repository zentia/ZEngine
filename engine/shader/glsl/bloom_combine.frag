#version 310 es

#extension GL_GOOGLE_include_directive : enable

#include "constants.h"
precision highp float;
precision highp int;

// ---- Bloom pass 4/4: composite -------------------------------------------------------
// Adds the finished bloom back onto the scene. `scatter` widens the glow by blending the
// tight single-tap bloom against a 4-tap wide gather of the same texture -- a cheap
// stand-in for sampling a coarser mip, and it keeps the bloom chain single-mip (no mip
// allocation, no mip generation pass, works unchanged on every backend).

layout(set = 0, binding = 0) uniform sampler2D in_scene;
layout(set = 0, binding = 1) uniform BloomUB
{
    vec4 filter_params;
    vec4 combine_params;
    vec4 texel_size;
} ubo;
layout(set = 0, binding = 2) uniform sampler2D in_bloom;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

vec3 TonePreservingCap(vec3 c, float cap)
{
    c = max(c, vec3(0.0));
    float peak = max(c.r, max(c.g, c.b));
    return c * (cap / max(peak, cap));
}

vec3 Sanitize(vec3 c, float cap)
{
    bvec3 finite = lessThan(abs(c), vec3(1e30));
    return mix(vec3(0.0), TonePreservingCap(c, cap), finite);
}

void main()
{
    // TAA resolve output can intermittently contain NaN/Inf on this device.
    // Those would survive the final add and blow up the frame.
    vec3 scene = Sanitize(textureLod(in_scene, in_uv, 0.0).rgb, 64.0);

    vec3 tight = Sanitize(textureLod(in_bloom, in_uv, 0.0).rgb, ubo.combine_params.z);

    // 4-tap wide gather at 4x the output texel size.
    vec2 ts = ubo.texel_size.zw * 4.0;
    vec3 wide = (Sanitize(textureLod(in_bloom, in_uv + vec2(-1.0, -1.0) * ts, 0.0).rgb, ubo.combine_params.z) +
                 Sanitize(textureLod(in_bloom, in_uv + vec2( 1.0, -1.0) * ts, 0.0).rgb, ubo.combine_params.z) +
                 Sanitize(textureLod(in_bloom, in_uv + vec2(-1.0,  1.0) * ts, 0.0).rgb, ubo.combine_params.z) +
                 Sanitize(textureLod(in_bloom, in_uv + vec2( 1.0,  1.0) * ts, 0.0).rgb, ubo.combine_params.z)) * 0.25;

    vec3 bloom = Sanitize(mix(tight, wide, clamp(ubo.combine_params.y, 0.0, 1.0)), ubo.combine_params.z);

    // Additive, in HDR, before tone mapping -- that is the whole point of doing bloom
    // on the HDR buffer rather than after the LDR conversion.
    out_color = vec4(scene + bloom * ubo.combine_params.x, 1.0);
}
