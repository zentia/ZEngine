#include "constants.h"
#include "gbuffer.h"
#include "structures.h"

layout(set = 0, binding = 0) readonly buffer _main_camera_per_frame
{
    MainCameraPerFrame per_frame;
};
#include "main_camera_per_frame_access.inl"

layout(set = 0, binding = 3) uniform sampler2D brdfLUT_sampler;
layout(set = 0, binding = 4) uniform samplerCube irradiance_sampler;
layout(set = 0, binding = 5) uniform samplerCube specular_sampler;
layout(set = 0, binding = 6) uniform highp sampler2DArray point_lights_shadow;
layout(set = 0, binding = 7) uniform highp sampler2DArray directional_light_shadow;

layout(input_attachment_index = 0, set = 1, binding = 0) uniform highp subpassInput in_gbuffer_a;
layout(input_attachment_index = 1, set = 1, binding = 1) uniform highp subpassInput in_gbuffer_b;
layout(input_attachment_index = 2, set = 1, binding = 2) uniform highp subpassInput in_gbuffer_c;
layout(input_attachment_index = 3, set = 1, binding = 3) uniform highp subpassInput in_scene_depth;

#ifdef Z_DEFERRED_SCREEN_SPACE_AO
// SSAO 结果（AppleSsaoPass，RG8）：r = 间接光可见度，g = 直接光乘子。
// 逐像素取（和 GBuffer 一样与帧缓冲像素一一对应）；1x1 兜底图时 clamp 到 (0,0)。
layout(set = 1, binding = 4) uniform highp sampler2D in_screen_space_ao;

highp vec2 z_load_screen_space_ao()
{
    highp ivec2 size  = textureSize(in_screen_space_ao, 0);
    highp ivec2 pixel = clamp(ivec2(gl_FragCoord.xy), ivec2(0, 0), size - ivec2(1, 1));
    return texelFetch(in_screen_space_ao, pixel, 0).rg;
}
#endif

layout(set = 2, binding = 1) uniform samplerCube skybox_sampler;

layout(location = 0) in highp vec2 in_texcoord;
layout(location = 0) out highp vec4 out_color;

#include "mesh_lighting.h"

void main()
{
    PGBufferData gbuffer;
    highp vec4   gbuffer_a = subpassLoad(in_gbuffer_a).rgba;
    highp vec4   gbuffer_b = subpassLoad(in_gbuffer_b).rgba;
    highp vec4   gbuffer_c = subpassLoad(in_gbuffer_c).rgba;
    DecodeGBufferData(gbuffer, gbuffer_a, gbuffer_b, gbuffer_c);

    highp vec3  N                   = gbuffer.worldNormal;
    highp vec3  basecolor           = gbuffer.baseColor;
    highp float metallic            = gbuffer.metallic;
    highp float dielectric_specular = 0.08 * gbuffer.specular;
    highp float roughness           = gbuffer.roughness;

    // Specular antialiasing (Toksvig/LEAN-style normal-variance filtering).
    // High-frequency normal maps make a low-roughness surface produce isolated
    // sub-pixel specular fireflies when the camera moves. Widen the roughness by
    // the screen-space variance of the shading normal so the highlight spreads
    // over a pixel instead of exploding to an extreme HDR value.
    {
        highp vec3 dndx = dFdx(N);
        highp vec3 dndy = dFdy(N);
        highp float normal_variance = max(dot(dndx, dndx), dot(dndy, dndy));
        roughness = clamp(sqrt(roughness * roughness + 0.25 * normal_variance), roughness, 1.0);
    }

    highp vec3 in_world_position;
    {
        highp float scene_depth              = subpassLoad(in_scene_depth).r;
        highp vec4  ndc                      = vec4(uv_to_ndcxy(in_texcoord), scene_depth, 1.0);
        highp mat4  inverse_proj_view_matrix = inverse(proj_view_matrix);
        highp vec4  in_world_position_with_w = inverse_proj_view_matrix * ndc;
        in_world_position                    = in_world_position_with_w.xyz / in_world_position_with_w.www;
    }

    highp vec3 result_color = vec3(0.0, 0.0, 0.0);

    if (SHADINGMODELID_UNLIT == gbuffer.shadingModelID)
    {
        // Sky Pass already wrote HDR cubemap into backup_odd; keep those pixels.
        discard;
    }
    else if (SHADINGMODELID_DEFAULT_LIT == gbuffer.shadingModelID)
    {
#include "mesh_lighting.inl"
    }

    out_color = vec4(result_color, 1.0f);
}
