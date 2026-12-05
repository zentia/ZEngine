#version 310 es

#extension GL_GOOGLE_include_directive : enable

#include "constants.h"
precision highp float;
precision highp int;

// ---- Bloom pass 2/4: 13-tap downsample ----------------------------------------------
// A plain 4-tap box aliases badly once the mip gets small: bright pixels flicker in and
// out as the camera moves. The 13-tap filter (Jimenez, SIGGRAPH 2014) is a cheap
// approximation of a wide Gaussian -- five 4-tap boxes, the centre one weighted 4x --
// and is stable enough to be used unchanged for every step of the chain.

layout(set = 0, binding = 0) uniform sampler2D in_color;

layout(set = 0, binding = 1) uniform BloomUB
{
    vec4 filter_params;
    vec4 combine_params;
    vec4 texel_size;
} ubo;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

// Kill NaN/Inf and cap pathological HDR values before they enter the mip
// chain, where the tent filters would spread them into saturated coloured blobs.
const float kBloomCap = 2.0;
vec3 TonePreservingCap(vec3 c, float cap)
{
    c = max(c, vec3(0.0));
    float peak = max(c.r, max(c.g, c.b));
    return c * (cap / max(peak, cap));
}

vec3 Sanitize(vec3 c)
{
    bvec3 finite = lessThan(abs(c), vec3(1e30));
    return mix(vec3(0.0), TonePreservingCap(c, kBloomCap), finite);
}

vec3 Fetch(float dx, float dy)
{
    // Explicit LOD 0: fullscreen-triangle implicit derivatives are unreliable
    // on some mobile drivers and can pick a wrong mip.
    return Sanitize(textureLod(in_color, in_uv + vec2(dx, dy) * ubo.texel_size.xy, 0.0).rgb);
}

void main()
{
    // 2x2 box downsample with explicit LOD 0. The 13-tap Jimenez filter used
    // here previously produced intermittent saturated coloured blobs on this
    // Adreno device; a plain 2x2 box is stable and adequate because the up-chain
    // tent filter already does the wide blur.
    ivec2 sz = textureSize(in_color, 0);
    ivec2 p = ivec2(in_uv * vec2(sz));
    ivec2 hi = sz - ivec2(1);
    vec3 result = vec3(0.0);
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            ivec2 q = clamp(p + ivec2(x, y), ivec2(0), hi);
            result += Sanitize(texelFetch(in_color, q, 0).rgb);
        }
    }
    result *= 0.25;

    out_color = vec4(Sanitize(result), 1.0);
}
