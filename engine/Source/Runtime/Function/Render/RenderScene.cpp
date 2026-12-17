#include "Runtime/Function/Render/RenderScene.h"

#include "Runtime/Function/Framework/Component/Light/LightComponent.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/Function/Framework/Level/Level.h"
#include "Runtime/Function/Render/RenderHelper.h"
#include "Runtime/Function/Render/RenderPass.h"
#include "Runtime/Function/Render/RenderResource.h"
#include "Runtime/Function/Render/Passes/MainCameraPassShaderCommon.h"
#include "Runtime/Function/Render/RenderGpuResources.h"
#include "Runtime/Function/Render/RenderResourceBase.h"
#include "Runtime/Function/Render/RenderGPUResource.h"
#include "Runtime/Function/Render/Interface/RHI.h"
#include "Runtime/Function/Render/Spine/SpineGpuRenderer.h"
#include "Runtime/Profiler/Profiler.h"
#include "Runtime/Resource/Asset/AssetManager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace
{
    std::string ToUpperCopy(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
            return static_cast<char>(std::toupper(character));
        });
        return value;
    }

    bool EqualsIgnoreCase(const std::string& lhs, const std::string& rhs)
    {
        return ToUpperCopy(lhs) == ToUpperCopy(rhs);
    }

    bool IsBlendModeEnabled(const std::string& blend)
    {
        const std::string normalized_blend = ToUpperCopy(blend);
        return !(normalized_blend.empty() || normalized_blend == "OFF" || normalized_blend == "OPAQUE");
    }

    bool ShouldTrackVisibilityDebug(const eastl::string& mesh_asset)
    {
        // Also track the skinned character mesh so its build-time transform,
        // bounding box and main-camera visibility are logged on device.
        return mesh_asset.find("cube.mesh.json") != eastl::string::npos ||
               mesh_asset.find("anqila.mesh_bind.json") != eastl::string::npos;
    }

    const char* ViewportTypeName(ViewportType viewport_type)
    {
        return viewport_type == ViewportType::game ? "Game" : "Scene";
    }

    std::unordered_set<uint32_t> g_debug_tracked_instances;
    std::unordered_map<uint32_t, bool> g_debug_last_main_camera_visibility;

#if defined(Z_HAS_VULKAN)
    const GpuShaderPassData* FindShaderPassByLightMode(const GpuPBRMaterial& material, const char* light_mode)
    {
        for (const GpuShaderPassData& shader_pass : material.shader_passes)
        {
            if (EqualsIgnoreCase(shader_pass.light_mode, light_mode != nullptr ? light_mode : ""))
            {
                return &shader_pass;
            }
        }
        return nullptr;
    }

    bool ShouldRenderTransparent(const RenderEntity& entity, const GpuPBRMaterial& material)
    {
        if (entity.m_Blend || IsBlendModeEnabled(material.blend))
        {
            return true;
        }

        if (FindShaderPassByLightMode(material, "Transparent") != nullptr)
        {
            return true;
        }

        for (const GpuShaderPassData& shader_pass : material.shader_passes)
        {
            if (IsBlendModeEnabled(shader_pass.blend))
            {
                return true;
            }
        }

        return false;
    }

    bool ShouldRenderForward(const GpuPBRMaterial& material)
    {
        if (FindShaderPassByLightMode(material, "ForwardBase") != nullptr ||
            FindShaderPassByLightMode(material, "Forward") != nullptr)
        {
            return true;
        }

        if (!material.light_mode.empty() &&
            (EqualsIgnoreCase(material.light_mode, "ForwardBase") || EqualsIgnoreCase(material.light_mode, "Forward")))
        {
            return true;
        }

        return false;
    }
#endif

    float CalculateCameraDistanceSquared(const Matrix4x4& model_matrix, const Vector3& camera_position)
    {
        return model_matrix.GetTrans().squaredDistance(camera_position);
    }
}  // namespace

void RenderScene::clear()
{
    g_debug_tracked_instances.clear();
    g_debug_last_main_camera_visibility.clear();
}

void RenderScene::SyncPointLightsFromLevel(Level* level)
{
    m_PointLightList.m_Lights.clear();
    if (level == nullptr)
    {
        return;
    }

    for (const auto& [go_id, game_object] : level->getAllGObjects())
    {
        (void)go_id;
        if (game_object == nullptr)
        {
            continue;
        }
        // 层级激活：停用（含父级被停用）的对象不该再发光。
        //
        // 这里以前只查 LightComponent 自己的 enabled，于是 SetActive(false) 之后
        // 灯还亮着 —— 网格侧有 BaseRenderer::SubmitRenderState 挡着，灯光没有，
        // 同一个 SetActive 在两处表现不一致。
        if (!game_object->IsActiveInHierarchy())
        {
            continue;
        }
        LightComponent* light_component = game_object->tryGetComponent(LightComponent);
        if (light_component == nullptr || !light_component->isEnabled())
        {
            continue;
        }
        Transform* transform = game_object->tryGetComponent(Transform);
        if (transform == nullptr)
        {
            continue;
        }

        PointLight point_light {};
        point_light.m_Position = transform->GetPosition();
        point_light.m_Flux       = light_component->GetFlux();

        // Spot payload: only populated for spot lights so point lights keep
        // their exact previous behaviour (type stays 0 -> shader skips the
        // cone branch entirely).
        if (light_component->IsSpot())
        {
            point_light.m_IsSpot      = true;
            point_light.m_Direction   = light_component->GetDirection().normalisedCopy();
            point_light.m_InnerConeCos = cosf(light_component->GetInnerConeAngle());
            point_light.m_OuterConeCos = cosf(light_component->GetOuterConeAngle());
        }

        m_PointLightList.m_Lights.push_back(point_light);
    }
}

void RenderScene::BeginVisibleNodeUpdate()
{
    m_VisibleNodeWriteIndex = (m_VisibleNodeWriteIndex + 1) % kVisibleNodeSetCount;
}

void RenderScene::PublishVisibleNodes()
{
    SetVisibleNodesReference();
}

void RenderScene::UpdateVisibleObjects(std::shared_ptr<RenderResource> render_resource,
                                       std::shared_ptr<RenderCamera> camera)
{
    Z_PROFILE_SCOPE("RenderScene::updateVisibleObjects");
    VisibleNodeSet& nodes = writeNodeSet();
    UpdateVisibleObjectsDirectionalLight(nodes, render_resource, camera);
    UpdateVisibleObjectsPointLight(nodes, render_resource);
    UpdateVisibleObjectsMainCamera(nodes, render_resource, camera);
    UpdateVisibleObjectsAxis(nodes, render_resource);
    UpdateVisibleObjectsParticle(render_resource);
}

const std::vector<RenderMeshNode>& RenderScene::GetMainCameraVisibleMeshNodes(ViewportType viewport) const
{
    return publishedNodeSet().main_camera_per_viewport[static_cast<size_t>(viewport)];
}

const std::vector<RenderMeshNode>& RenderScene::GetMainCameraOpaqueMeshNodes(ViewportType viewport) const
{
    return publishedNodeSet().opaque_per_viewport[static_cast<size_t>(viewport)];
}

const std::vector<RenderMeshNode>& RenderScene::GetMainCameraForwardMeshNodes(ViewportType viewport) const
{
    return publishedNodeSet().forward_per_viewport[static_cast<size_t>(viewport)];
}

const std::vector<RenderMeshNode>& RenderScene::GetMainCameraTransparentMeshNodes(ViewportType viewport) const
{
    return publishedNodeSet().transparent_per_viewport[static_cast<size_t>(viewport)];
}

const std::vector<RenderMeshNode>& RenderScene::GetMainCameraSkyMeshNodes(ViewportType viewport) const
{
    return publishedNodeSet().sky_per_viewport[static_cast<size_t>(viewport)];
}

const std::vector<RenderMeshNode>& RenderScene::GetDirectionalLightVisibleMeshNodes() const
{
    return publishedNodeSet().directional_light;
}

void RenderScene::SetVisibleNodesReference()

{
    VisibleNodeSet& nodes = writeNodeSet();
    RenderPass::m_VisiableNodes.p_directional_light_visible_mesh_nodes = &nodes.directional_light;
    RenderPass::m_VisiableNodes.p_point_lights_visible_mesh_nodes = &nodes.point_lights;
    RenderPass::m_VisiableNodes.p_main_camera_visible_mesh_nodes = &nodes.main_camera;
    RenderPass::m_VisiableNodes.p_axis_node = &nodes.axis_node;
}

GuidAllocator<GameObjectPartId>& RenderScene::GetInstanceIdAllocator()
{
    return m_InstanceIdAllocator;
}

GuidAllocator<MeshSourceDesc>& RenderScene::GetMeshAssetIdAllocator()
{
    return m_MeshAssetIdAllocator;
}

GuidAllocator<MaterialSourceDesc>& RenderScene::GetMaterialAssetdAllocator()
{
    return m_MaterialAssetIdAllocator;
}

void RenderScene::AddInstanceIdToMap(uint32_t instance_id, GObjectID go_id)
{
    m_MeshObjectIdMap[instance_id] = go_id;
}

GObjectID RenderScene::GetGObjectIDByMeshID(uint32_t mesh_id) const
{
    auto find_it = m_MeshObjectIdMap.find(mesh_id);
    if (find_it != m_MeshObjectIdMap.end())
    {
        return find_it->second;
    }
    return GObjectID();
}

MaterialSourceDesc RenderScene::BuildMaterialSourceDesc(const GameObjectPartDesc& game_object_part) const
{
    if (game_object_part.m_MaterialDesc.m_WithTexture)
    {
        MaterialSourceDesc desc;
        desc.m_MaterialAsset = game_object_part.m_MaterialDesc.m_MaterialAsset;
        desc.m_Shader = game_object_part.m_MaterialDesc.m_Shader.empty() ? "StandardLit"
                                                                         : game_object_part.m_MaterialDesc.m_Shader;
        desc.m_BaseColorFile = game_object_part.m_MaterialDesc.m_BaseColorTextureFile;
        desc.m_MetallicRoughnessFile = game_object_part.m_MaterialDesc.m_MetallicRoughnessTextureFile;
        desc.m_NormalFile = game_object_part.m_MaterialDesc.m_NormalTextureFile;
        desc.m_OcclusionFile = game_object_part.m_MaterialDesc.m_OcclusionTextureFile;
        desc.m_EmissiveFile = game_object_part.m_MaterialDesc.m_EmissiveTextureFile;
        desc.m_EnabledShaderKeywords = game_object_part.m_MaterialDesc.m_EnabledShaderKeywords;
        for (uint32_t slot = 0; slot < ZEngine::ShaderLab::k_MaterialTextureSlotCount; ++slot)
        {
            desc.m_TextureSlotFiles[slot] = game_object_part.m_MaterialDesc.m_TextureSlotFiles[slot];
        }
        return desc;
    }

    return {"",
            "StandardLit",
            GET_SYSTEM(AssetManager)->GetFullPath("asset/texture/default/albedo.jpg").generic_string().c_str(),
            GET_SYSTEM(AssetManager)->GetFullPath("asset/texture/default/mr.jpg").generic_string().c_str(),
            GET_SYSTEM(AssetManager)->GetFullPath("asset/texture/default/normal.jpg").generic_string().c_str(),
            "",
            ""};
}

RenderEntity RenderScene::BuildRenderEntity(RHI* rhi,
                                            RenderResourceBase& render_resource,
                                            GObjectID go_id,
                                            size_t part_index,
                                            const GameObjectPartDesc& game_object_part)
{
    const GameObjectPartId part_id {go_id, part_index};

    RenderEntity render_entity;
    render_entity.m_InstanceId = static_cast<uint32_t>(m_InstanceIdAllocator.allocGuid(part_id));
    render_entity.m_ModelMatrix = game_object_part.m_TransformDesc.m_TransformMatrix;
    AddInstanceIdToMap(render_entity.m_InstanceId, go_id);

    const MeshSourceDesc mesh_source {game_object_part.m_MeshDesc.m_MeshAsset};
    const bool mesh_cache_registered = m_MeshAssetIdAllocator.hasElement(mesh_source);
    size_t cached_mesh_asset_id = 0;
    if (mesh_cache_registered)
    {
        m_MeshAssetIdAllocator.getElementGuid(mesh_source, cached_mesh_asset_id);
    }
    const AxisAlignedBox cached_bounding_box =
        mesh_cache_registered ? render_resource.GetCachedBoudingBox(mesh_source) : AxisAlignedBox();
    const bool gpu_mesh_ready = render_resource.HasValidMesh(cached_mesh_asset_id);
    const bool mesh_cache_hit = mesh_cache_registered && cached_bounding_box.IsValid() && gpu_mesh_ready;

    RenderMeshData mesh_data;
    if (!mesh_cache_hit)
    {
        mesh_data = render_resource.LoadMeshData(mesh_source, render_entity.m_BoundingBox);
    }
    else
    {
        render_entity.m_BoundingBox = cached_bounding_box;
    }

    bool mesh_has_geometry = mesh_cache_hit;
    if (!mesh_cache_hit)
    {
        mesh_has_geometry =
            mesh_data.m_StaticMeshData.m_VertexBuffer != nullptr && mesh_data.m_StaticMeshData.m_VertexBuffer->m_Size > 0 &&
            mesh_data.m_StaticMeshData.m_IndexBuffer != nullptr && mesh_data.m_StaticMeshData.m_IndexBuffer->m_Size > 0;
    }
    render_entity.m_EnableVertexBlending = game_object_part.m_SkeletonAnimationResult.m_Transforms.size() > 1;
    render_entity.m_JointMatrices.resize(game_object_part.m_SkeletonAnimationResult.m_Transforms.size());
    for (size_t transform_index = 0; transform_index < game_object_part.m_SkeletonAnimationResult.m_Transforms.size(); ++transform_index)
    {
        render_entity.m_JointMatrices[transform_index] =
            game_object_part.m_SkeletonAnimationResult.m_Transforms[transform_index].m_Matrix;
    }

    render_entity.m_Blend = game_object_part.m_MaterialDesc.m_IsBlend;
    render_entity.m_DoubleSided = game_object_part.m_MaterialDesc.m_IsDoubleSided;
    // Built-in texture fallback (no project Material): always render both faces.
    if (!game_object_part.m_MaterialDesc.m_WithTexture)
    {
        render_entity.m_DoubleSided = true;
    }
    render_entity.m_BaseColorFactor = game_object_part.m_MaterialDesc.m_BaseColorFactor;
    render_entity.m_MetallicFactor = game_object_part.m_MaterialDesc.m_MetallicFactor;
    render_entity.m_RoughnessFactor = game_object_part.m_MaterialDesc.m_RoughnessFactor;
    render_entity.m_NormalScale = game_object_part.m_MaterialDesc.m_NormalScale;
    render_entity.m_OcclusionStrength = game_object_part.m_MaterialDesc.m_OcclusionStrength;
    render_entity.m_EmissiveFactor = game_object_part.m_MaterialDesc.m_EmissiveFactor;
    for (uint32_t param_index = 0; param_index < k_MaterialCustomParamCount; ++param_index)
    {
        render_entity.m_CustomParams[param_index] = game_object_part.m_MaterialDesc.m_CustomParams[param_index];
    }
    // ShaderLab 具名属性：资产值 + per-renderer override 已经在 BaseRenderer 里
    // 合成好，这里整块拷过去（132 字节，POD）。
    render_entity.m_PropertyBlob = game_object_part.m_MaterialDesc.m_PropertyBlob;

    const MaterialSourceDesc material_source = BuildMaterialSourceDesc(game_object_part);
    const bool is_material_loaded = m_MaterialAssetIdAllocator.hasElement(material_source);

    RenderMaterialData material_data;
    if (!is_material_loaded)
    {
        material_data = render_resource.LoadMaterialData(material_source);
    }

    render_entity.m_MaterialAssetId = m_MaterialAssetIdAllocator.allocGuid(material_source);

    if (!mesh_has_geometry)
    {
        LOG_WARNING(ZRender,
                    "buildRenderEntity skipped mesh upload: asset='{}' go_id={} part={} cache_hit={}",
                    mesh_source.m_MeshAsset.c_str(),
                    go_id,
                    part_index,
                    mesh_cache_hit);
        return render_entity;
    }

    render_entity.m_MeshAssetId = m_MeshAssetIdAllocator.allocGuid(mesh_source);

    if (!mesh_cache_hit)
    {
        render_resource.UploadGameObjectRenderResource(rhi, render_entity, mesh_data);
    }

    if (!is_material_loaded)
    {
        render_resource.UploadGameObjectRenderResource(rhi, render_entity, material_data);
    }

    // 运行时材质实例。只有脚本在这个 part 上放了 override 才建：其余 part 继续用
    // 共享材质，draw 才能按材质合批。
    //
    // 必须在共享材质上传之后 —— 实例是它的克隆（纹理视图 / 采样器 / shader 都从它来）。
    if (game_object_part.m_MaterialDesc.m_UseMaterialInstance && render_entity.m_InstanceId != 0)
    {
        render_entity.m_MaterialInstanceId = render_entity.m_InstanceId;
        render_resource.UploadGameObjectMaterialInstance(rhi, render_entity);
    }

    if (ShouldTrackVisibilityDebug(mesh_source.m_MeshAsset))
    {
        const Vector3 model_position = render_entity.m_ModelMatrix.GetTrans();
        const Vector3 bbox_min = render_entity.m_BoundingBox.getMinCorner();
        const Vector3 bbox_max = render_entity.m_BoundingBox.getMaxCorner();
        g_debug_tracked_instances.insert(render_entity.m_InstanceId);
        g_debug_last_main_camera_visibility.erase(render_entity.m_InstanceId);
        LOG_INFO(ZRender,
                 "buildRenderEntity tracked mesh='{}' go_id={} part={} instance={} mesh_cached={} material_cached={} material_asset='{}' model_pos=({}, {}, {}) bbox_min=({}, {}, {}) bbox_max=({}, {}, {})",
                 mesh_source.m_MeshAsset.c_str(),
                 go_id,
                 part_index,
                 render_entity.m_InstanceId,
                 mesh_cache_hit,
                 is_material_loaded,
                 material_source.m_MaterialAsset.c_str(),
                 model_position.x,
                 model_position.y,
                 model_position.z,
                 bbox_min.x,
                 bbox_min.y,
                 bbox_min.z,
                 bbox_max.x,
                 bbox_max.y,
                 bbox_max.z);
    }

    return render_entity;
}

void RenderScene::UpsertRenderEntity(const RenderEntity& render_entity)
{
    for (RenderEntity& entity : m_RenderEntities)
    {
        if (entity.m_InstanceId == render_entity.m_InstanceId)
        {
            entity = render_entity;
            return;
        }
    }

    m_RenderEntities.push_back(render_entity);
}

void RenderScene::DeleteEntityByPartID(const GameObjectPartId& part_id)
{
    size_t guid = s_InvalidGuid;
    if (!m_InstanceIdAllocator.getElementGuid(part_id, guid))
    {
        return;
    }

    m_InstanceIdAllocator.freeElement(part_id);
    m_MeshObjectIdMap.erase(static_cast<uint32_t>(guid));
    g_debug_tracked_instances.erase(static_cast<uint32_t>(guid));
    g_debug_last_main_camera_visibility.erase(static_cast<uint32_t>(guid));
    m_RenderEntities.erase(std::remove_if(m_RenderEntities.begin(),
                                          m_RenderEntities.end(),
                                          [guid](const RenderEntity& entity) {
                                              return entity.m_InstanceId == guid;
                                          }),
                           m_RenderEntities.end());
}

void RenderScene::RemoveStalePartEntities(GObjectID go_id, size_t valid_part_count)
{
    const std::vector<size_t> allocated_guids = m_InstanceIdAllocator.getAllocatedGuids();
    for (size_t guid : allocated_guids)
    {
        GameObjectPartId allocated_part_id;
        if (!m_InstanceIdAllocator.getGuidRelatedElement(guid, allocated_part_id))
        {
            continue;
        }

        if (allocated_part_id.m_GoId == go_id && allocated_part_id.m_PartId >= valid_part_count)
        {
            DeleteEntityByPartID(allocated_part_id);
        }
    }
}

void RenderScene::UpsertGameObject(RHI* rhi, RenderResourceBase& render_resource, const GameObjectDesc& gobject)
{
    const std::vector<GameObjectPartDesc>& object_parts = gobject.getObjectParts();
    for (size_t part_index = 0; part_index < object_parts.size(); ++part_index)
    {
        const RenderEntity render_entity =
            BuildRenderEntity(rhi, render_resource, gobject.getId(), part_index, object_parts[part_index]);
        if (!render_entity.m_BoundingBox.IsValid())
        {
            continue;
        }
        UpsertRenderEntity(render_entity);
    }

    RemoveStalePartEntities(gobject.getId(), object_parts.size());
}

void RenderScene::DeleteEntityByGObjectID(GObjectID go_id)
{
#if !defined(ZENGINE_SHARED_NO_SPINE)
    // GPU-Spine 的世界实例（SpineRenderer 组件）不在实体表里，但删除语义相同：对象删了 / 关卡卸载了
    // 就别再画。组件若随撤销复活，下一次 tick 会发现 id 不认识而重建（SpineGpuRenderer.h）。
    SpineGpuRenderer::Get().RemoveWorldInstancesOfOwner(static_cast<uint64_t>(go_id));
#endif

    const std::vector<size_t> allocated_guids = m_InstanceIdAllocator.getAllocatedGuids();
    for (size_t guid : allocated_guids)
    {
        GameObjectPartId allocated_part_id;
        if (!m_InstanceIdAllocator.getGuidRelatedElement(guid, allocated_part_id))
        {
            continue;
        }

        if (allocated_part_id.m_GoId == go_id)
        {
            DeleteEntityByPartID(allocated_part_id);
        }
    }
}

void RenderScene::ClearForLevelReloading()
{
    m_InstanceIdAllocator.clear();
    m_MeshObjectIdMap.clear();
    m_RenderEntities.clear();
    g_debug_tracked_instances.clear();
    g_debug_last_main_camera_visibility.clear();
}

void RenderScene::UpdateVisibleObjectsDirectionalLight(VisibleNodeSet& nodes,
                                                       std::shared_ptr<RenderResource> render_resource,
                                                       std::shared_ptr<RenderCamera> camera)
{
    Matrix4x4 directional_light_proj_view = CalculateDirectionalLightCamera(*this, *camera);
    ViewportType viewport_type =
        (camera->m_CurrentCameraType == RenderCameraType::Game) ? ViewportType::game : ViewportType::scene;

    // ---- CSM：把视锥切成 N 段，每段一个光空间 ----
    //
    // 单张的 directional_light_proj_view 继续算、继续发布：它是"只有一级"时的
    // 行为，退化路径（拿不到有效深度范围）用的就是它，也方便对照。
    Matrix4x4 cascade_proj_views[s_MaxCascadeCount];
    float     cascade_split_depth[s_MaxCascadeCount];
    for (uint32_t i = 0; i < s_MaxCascadeCount; ++i)
    {
        cascade_split_depth[i] = std::numeric_limits<float>::infinity();
    }
    // 后端能不能真的把每一级画到各自的层上，决定了级数上限：不能的后端退回单级
    // （= 加 CSM 之前的行为），而不是"4 级全挤到第 0 层"那种静默错图。
    uint32_t requested_cascade_count = s_MaxCascadeCount;
    if (RHI* rhi = GET_SYSTEM(RHI))
    {
        if (!rhi->IsDirectionalLightCsmSupported())
        {
            requested_cascade_count = 1;
        }
    }
    const uint32_t cascade_count = CalculateDirectionalLightCascadeCameras(*this,
                                                                          *camera,
                                                                          s_CascadeSplitLambda,
                                                                          cascade_proj_views,
                                                                          cascade_split_depth,
                                                                          requested_cascade_count);

    auto publish_cascades = [cascade_count, &cascade_proj_views, &cascade_split_depth](MainCameraPerFrame& per_frame)
    {
        per_frame.directional_light_cascade_count = cascade_count;
        per_frame.directional_light_cascade_split_depth = Vector4(
            cascade_split_depth[0], cascade_split_depth[1], cascade_split_depth[2], cascade_split_depth[3]);
        for (uint32_t i = 0; i < s_MaxCascadeCount; ++i)
        {
            per_frame.directional_light_proj_view_cascades[i] = cascade_proj_views[i];
        }
    };
    publish_cascades(render_resource->m_MainCameraPerFrameByViewport[static_cast<size_t>(viewport_type)]);
    publish_cascades(render_resource->m_MainCameraPerFrame);

    render_resource->m_MainCameraPerFrameByViewport[static_cast<size_t>(viewport_type)].directional_light_proj_view =
        directional_light_proj_view;
    render_resource->m_MainCameraPerFrame.directional_light_proj_view = directional_light_proj_view;
    render_resource->m_DirectionalLightShadowPerFrame.light_proj_view =
        directional_light_proj_view;

    // 生成侧：shadow pass 每级各上传一份 per-frame（各带自己的 light proj-view）。
    render_resource->m_DirectionalLightCascadeCount = cascade_count;
    for (uint32_t i = 0; i < s_MaxCascadeCount; ++i)
    {
        render_resource->m_DirectionalLightCascadeProjView[i] = cascade_proj_views[i];
    }

    nodes.directional_light.clear();

    ClusterFrustum frustum =
        CreateClusterFrustumFromMatrix(directional_light_proj_view, -1.0, 1.0, -1.0, 1.0, 0.0, 1.0);

    for (const RenderEntity& entity : m_RenderEntities)
    {
        BoundingBox mesh_asset_bounding_box {entity.m_BoundingBox.getMinCorner(),
                                             entity.m_BoundingBox.getMaxCorner()};

        if (TiledFrustumIntersectBox(frustum, BoundingBoxTransform(mesh_asset_bounding_box, entity.m_ModelMatrix)))
        {
            nodes.directional_light.emplace_back();
            RenderMeshNode& temp_node = nodes.directional_light.back();

            temp_node.model_matrix = &entity.m_ModelMatrix;

            assert(entity.m_JointMatrices.size() <= s_MeshVertexBlendingMaxJointCount);
            if (!entity.m_JointMatrices.empty())
            {
                temp_node.joint_count = static_cast<uint32_t>(entity.m_JointMatrices.size());
                temp_node.joint_matrices = entity.m_JointMatrices.data();
            }
            temp_node.node_id = entity.m_InstanceId;

            RenderMeshGPUResource& mesh_asset = render_resource->GetEntityMesh(entity);
            temp_node.ref_mesh = &mesh_asset;
            temp_node.enable_vertex_blending = entity.m_EnableVertexBlending;

            RenderMaterialGPUResource& material_asset = render_resource->GetEntityMaterial(entity);
            temp_node.ref_material = &material_asset;
        }
    }
}

void RenderScene::UpdateVisibleObjectsPointLight(VisibleNodeSet& nodes,
                                                 std::shared_ptr<RenderResource> render_resource)
{
    nodes.point_lights.clear();

    std::vector<BoundingSphere> point_lights_bounding_spheres;
    uint32_t point_light_num = static_cast<uint32_t>(m_PointLightList.m_Lights.size());
    point_lights_bounding_spheres.resize(point_light_num);
    for (size_t i = 0; i < point_light_num; i++)
    {
        point_lights_bounding_spheres[i].m_Center = m_PointLightList.m_Lights[i].m_Position;
        point_lights_bounding_spheres[i].m_Radius = m_PointLightList.m_Lights[i].calculateRadius();
    }

    for (const RenderEntity& entity : m_RenderEntities)
    {
        BoundingBox mesh_asset_bounding_box {entity.m_BoundingBox.getMinCorner(),
                                             entity.m_BoundingBox.getMaxCorner()};

        bool intersect_with_point_lights = true;
        for (size_t i = 0; i < point_light_num; i++)
        {
            if (!BoxIntersectsWithSphere(BoundingBoxTransform(mesh_asset_bounding_box, entity.m_ModelMatrix),
                                         point_lights_bounding_spheres[i]))
            {
                intersect_with_point_lights = false;
                break;
            }
        }

        if (intersect_with_point_lights)
        {
            nodes.point_lights.emplace_back();
            RenderMeshNode& temp_node = nodes.point_lights.back();

            temp_node.model_matrix = &entity.m_ModelMatrix;

            assert(entity.m_JointMatrices.size() <= s_MeshVertexBlendingMaxJointCount);
            if (!entity.m_JointMatrices.empty())
            {
                temp_node.joint_count = static_cast<uint32_t>(entity.m_JointMatrices.size());
                temp_node.joint_matrices = entity.m_JointMatrices.data();
            }
            temp_node.node_id = entity.m_InstanceId;

            RenderMeshGPUResource& mesh_asset = render_resource->GetEntityMesh(entity);
            temp_node.ref_mesh = &mesh_asset;
            temp_node.enable_vertex_blending = entity.m_EnableVertexBlending;

            RenderMaterialGPUResource& material_asset = render_resource->GetEntityMaterial(entity);
            temp_node.ref_material = &material_asset;
        }
    }
}

void RenderScene::UpdateVisibleObjectsMainCamera(VisibleNodeSet& nodes,
                                                 std::shared_ptr<RenderResource> render_resource,
                                                 std::shared_ptr<RenderCamera> camera)
{
    ViewportType viewport_type =
        (camera->m_CurrentCameraType == RenderCameraType::Game) ? ViewportType::game : ViewportType::scene;
    const size_t viewport_index = static_cast<size_t>(viewport_type);

    auto& visible_mesh_nodes = nodes.main_camera_per_viewport[viewport_index];
    auto& opaque_mesh_nodes = nodes.opaque_per_viewport[viewport_index];
    auto& forward_mesh_nodes = nodes.forward_per_viewport[viewport_index];
    auto& transparent_mesh_nodes = nodes.transparent_per_viewport[viewport_index];
    auto& sky_mesh_nodes = nodes.sky_per_viewport[viewport_index];
    visible_mesh_nodes.clear();
    opaque_mesh_nodes.clear();
    forward_mesh_nodes.clear();
    transparent_mesh_nodes.clear();
    sky_mesh_nodes.clear();

    Matrix4x4 view_matrix = camera->GetViewMatrix();
    Matrix4x4 proj_matrix = camera->GetProjectionMatrix();
    if (RHI* rhi = GET_SYSTEM(RHI))
    {
        if (RHIViewport* viewport = rhi->GetViewport(viewport_type))
        {
            if (viewport->width > 0.0f && viewport->height > 0.0f)
            {
                proj_matrix = camera->GetProjectionMatrixForAspect(viewport->width / viewport->height);
            }
        }
    }
    Matrix4x4 proj_view_matrix = proj_matrix * view_matrix;
    Vector3 camera_position = camera->position();

    ClusterFrustum f = CreateClusterFrustumFromMatrix(proj_view_matrix, -1.0, 1.0, -1.0, 1.0, 0.0, 1.0);

    for (const RenderEntity& entity : m_RenderEntities)
    {
        BoundingBox mesh_asset_bounding_box {entity.m_BoundingBox.getMinCorner(),
                                             entity.m_BoundingBox.getMaxCorner()};
        const BoundingBox world_bounding_box = BoundingBoxTransform(mesh_asset_bounding_box, entity.m_ModelMatrix);

        RenderMaterialGPUResource& material_asset = render_resource->GetEntityMaterial(entity);
        GpuPBRMaterial* gpu_material = AsGpuMaterial(&material_asset);
        const bool is_sky_material =
            gpu_material != nullptr && MainCameraPassShaderCommon::IsSkyMaterial(*gpu_material);

        // Sky domes are often camera-interior or unbounded; never frustum-cull them.
        const bool is_visible = is_sky_material || TiledFrustumIntersectBox(f, world_bounding_box);

        if (g_debug_tracked_instances.count(entity.m_InstanceId) > 0)
        {
            const auto visibility_it = g_debug_last_main_camera_visibility.find(entity.m_InstanceId);
            if (visibility_it == g_debug_last_main_camera_visibility.end() || visibility_it->second != is_visible)
            {
                const Vector3 model_position = entity.m_ModelMatrix.GetTrans();
                const Vector3 bbox_min = entity.m_BoundingBox.getMinCorner();
                const Vector3 bbox_max = entity.m_BoundingBox.getMaxCorner();
                LOG_INFO(ZRender,
                         "main camera visibility viewport={} instance={} visible={} camera_pos=({}, {}, {}) model_pos=({}, {}, {}) local_bbox_min=({}, {}, {}) local_bbox_max=({}, {}, {})",
                         ViewportTypeName(viewport_type),
                         entity.m_InstanceId,
                         is_visible,
                         camera_position.x,
                         camera_position.y,
                         camera_position.z,
                         model_position.x,
                         model_position.y,
                         model_position.z,
                         bbox_min.x,
                         bbox_min.y,
                         bbox_min.z,
                         bbox_max.x,
                         bbox_max.y,
                         bbox_max.z);
                g_debug_last_main_camera_visibility[entity.m_InstanceId] = is_visible;
            }
        }

        if (!is_visible)
        {
            continue;
        }

        RenderMeshNode temp_node;
        temp_node.model_matrix = &entity.m_ModelMatrix;

        assert(entity.m_JointMatrices.size() <= s_MeshVertexBlendingMaxJointCount);
        if (!entity.m_JointMatrices.empty())
        {
            temp_node.joint_count = static_cast<uint32_t>(entity.m_JointMatrices.size());
            temp_node.joint_matrices = entity.m_JointMatrices.data();
        }
        temp_node.node_id = entity.m_InstanceId;

        RenderMeshGPUResource& mesh_asset = render_resource->GetEntityMesh(entity);
        temp_node.ref_mesh = &mesh_asset;
        temp_node.enable_vertex_blending = entity.m_EnableVertexBlending;
        temp_node.ref_material = &material_asset;

        visible_mesh_nodes.emplace_back(temp_node);

        // DX12 RP1 always uses the built-in mesh_gbuffer pass; ShaderLab light-mode routing
        // (Forward vs GBuffer) is Vulkan-only. Without this branch, StandardLit-style materials
        // land in forward_mesh_nodes and are never drawn by MainCameraRp1Pass::DrawMeshGbuffer.
        const bool dx12_builtin_gbuffer_routing =
            GET_SYSTEM(RHI) != nullptr && GET_SYSTEM(RHI)->getGraphicsAPI() == GraphicsAPI::DirectX12;

#if defined(Z_HAS_VULKAN)
        if (is_sky_material)
        {
            sky_mesh_nodes.emplace_back(temp_node);
        }
        else if (dx12_builtin_gbuffer_routing)
        {
            if (entity.m_Blend)
            {
                transparent_mesh_nodes.emplace_back(temp_node);
            }
            else
            {
                opaque_mesh_nodes.emplace_back(temp_node);
            }
        }
        else
        {
            if (gpu_material != nullptr && ShouldRenderTransparent(entity, *gpu_material))
            {
                transparent_mesh_nodes.emplace_back(temp_node);
            }
            else if (gpu_material != nullptr && ShouldRenderForward(*gpu_material) &&
                     FindShaderPassByLightMode(*gpu_material, "GBuffer") == nullptr)
            {
                forward_mesh_nodes.emplace_back(temp_node);
            }
            else
            {
                opaque_mesh_nodes.emplace_back(temp_node);
            }
        }
#else
        if (is_sky_material)
        {
            sky_mesh_nodes.emplace_back(temp_node);
        }
        else if (entity.m_Blend)
        {
            transparent_mesh_nodes.emplace_back(temp_node);
        }
        else
        {
            opaque_mesh_nodes.emplace_back(temp_node);
        }
#endif
    }

    std::sort(transparent_mesh_nodes.begin(),
              transparent_mesh_nodes.end(),
              [&camera_position](const RenderMeshNode& lhs, const RenderMeshNode& rhs) {
                  const float lhs_distance = CalculateCameraDistanceSquared(*lhs.model_matrix, camera_position);
                  const float rhs_distance = CalculateCameraDistanceSquared(*rhs.model_matrix, camera_position);
                  return lhs_distance > rhs_distance;
              });

    nodes.main_camera = visible_mesh_nodes;
}

void RenderScene::RegisterAxisMeshSources(const std::array<size_t, 3>& mesh_asset_ids,
                                          const std::array<RenderMeshData, 3>& mesh_datas)
{
    m_AxisMeshAssetIds = mesh_asset_ids;
    m_AxisMeshDatas = mesh_datas;
    m_AxisMeshSourcesRegistered = true;
}

const RenderMeshData* RenderScene::FindAxisMeshSourceData(size_t mesh_asset_id) const
{
    if (!m_AxisMeshSourcesRegistered || mesh_asset_id == 0)
    {
        return nullptr;
    }

    for (size_t i = 0; i < m_AxisMeshAssetIds.size(); ++i)
    {
        if (m_AxisMeshAssetIds[i] == mesh_asset_id)
        {
            return &m_AxisMeshDatas[i];
        }
    }

    return nullptr;
}

void RenderScene::UpdateVisibleObjectsAxis(VisibleNodeSet& nodes, std::shared_ptr<RenderResource> render_resource)
{
    if (!m_RenderAxis.has_value())
    {
        nodes.axis_node.ref_mesh = nullptr;
        return;
    }

    RenderEntity axis = *m_RenderAxis;

    nodes.axis_node.model_matrix = axis.m_ModelMatrix;
    nodes.axis_node.node_id = axis.m_InstanceId;
    nodes.axis_node.mesh_asset_id = axis.m_MeshAssetId;
    nodes.axis_node.enable_vertex_blending = axis.m_EnableVertexBlending;

    if (render_resource == nullptr || axis.m_MeshAssetId == 0)
    {
        nodes.axis_node.ref_mesh = nullptr;
        return;
    }

    int axis_source_index = -1;
    if (m_AxisMeshSourcesRegistered)
    {
        for (size_t i = 0; i < m_AxisMeshAssetIds.size(); ++i)
        {
            if (m_AxisMeshAssetIds[i] == axis.m_MeshAssetId)
            {
                axis_source_index = static_cast<int>(i);
                break;
            }
        }
    }

    bool needs_axis_mesh_upload = !render_resource->HasValidMesh(axis.m_MeshAssetId);
    if (!needs_axis_mesh_upload && m_UploadRhi != nullptr && axis_source_index >= 0 &&
        m_UploadRhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        const RenderMeshGPUResource& mesh_asset = render_resource->GetEntityMesh(axis);
        needs_axis_mesh_upload = mesh_asset.mesh_vertex_interleaved_buffer == nullptr;
    }

    if (needs_axis_mesh_upload && m_UploadRhi != nullptr && axis_source_index >= 0)
    {
        render_resource->UploadGameObjectRenderResource(m_UploadRhi, axis, m_AxisMeshDatas[axis_source_index]);
    }

    if (!render_resource->HasValidMesh(axis.m_MeshAssetId))
    {
        static std::unordered_set<size_t> warned_axis_mesh_ids;
        if (warned_axis_mesh_ids.insert(axis.m_MeshAssetId).second)
        {
            LOG_WARNING(ZRender,
                        "UpdateVisibleObjectsAxis: axis mesh asset id {} has no valid GPU buffers (source_index={})",
                        axis.m_MeshAssetId,
                        axis_source_index);
        }
        nodes.axis_node.ref_mesh = nullptr;
        return;
    }

    RenderMeshGPUResource& mesh_asset = render_resource->GetEntityMesh(axis);
    nodes.axis_node.ref_mesh = &mesh_asset;
}

void RenderScene::UpdateVisibleObjectsParticle(std::shared_ptr<RenderResource> render_resource)
{
    // TODO
}