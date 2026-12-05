#include "Runtime/Function/Render/Pipeline/DesktopRenderPipelineModule.h"

#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Function/Render/DebugDraw/DebugDrawManager.h"
#include "Runtime/Function/Render/RenderingThread/RHIDrawList.h"
#include "Runtime/Profiler/Profiler.h"
#if defined(__APPLE__)
    #include <TargetConditionals.h>
#endif
#if defined(Z_HAS_LUMEN)
    #include "Runtime/Function/Render/Lumen/LumenRenderPass.h"
#endif
#include "Runtime/Function/Render/Nanite/NaniteRenderer.h"
// ParticlePass.h 以前只在这个 Vulkan 块里 include —— 那时 ParticlePass.cpp 拉
// `vulkan/vulkan.h`，所以整个 TU 被排除在 Apple 构建之外。解耦之后它是后端中立的，
// Apple 也要用它（见 Setup 的 Apple 分支）。
#include "Runtime/Function/Render/Passes/ParticlePass.h"
#if defined(Z_HAS_VULKAN)
    #include "Runtime/Function/Render/Interface/Vulkan/VulkanRHI.h"
    #include "Runtime/Function/Render/Passes/BindlessTonemapPass.h"
    #include "Runtime/Function/Render/Passes/BloomPass.h"
    #include "Runtime/Function/Render/Passes/ColorGradingPass.h"
    #include "Runtime/Function/Render/Passes/CombineUIPass.h"
    #include "Runtime/Function/Render/Passes/DirectionalLightPass.h"
    #include "Runtime/Function/Render/Passes/MainCameraPass.h"
    #include "Runtime/Function/Render/Passes/PickPass.h"
    #include "Runtime/Function/Render/Passes/PointLightPass.h"
    #include "Runtime/Function/Render/Passes/UIPass.h"
    #include "Runtime/Function/Render/MegaLights/MegaLightsSettings.h"
#endif
#if defined(_WIN32)
    #include "Runtime/Function/Render/Passes/DX12MainCameraPass.h"
    #include "Runtime/Function/Render/Passes/DirectionalLightPass.h"
    #include "Runtime/Function/Render/Passes/PointLightPass.h"
    #include "Runtime/Function/Render/Passes/ShadowPassShared.h"
    #include "Runtime/Function/Render/Passes/UIPass.h"
    #include "Runtime/Function/Render/MegaLights/MegaLightsSettings.h"
#endif
#if defined(_WIN32)
    #include "Runtime/Function/Render/Interface/DX12/DX12RHI.h"
#endif
#include "Runtime/Function/Render/RenderPass.h"
#include "Runtime/Function/Render/RenderResource.h"
#include "Runtime/Function/Render/RenderSwapContext.h"
#include "Runtime/Function/Render/RenderSystem.h"
#if defined(__APPLE__)
    #include "Runtime/Function/Render/Passes/DirectionalLightPass.h"
    #include "Runtime/Function/Render/Passes/MainCameraFramebufferResources.h"
    #include "Runtime/Function/Render/Passes/MainCameraRp1Pass.h"
    #include "Runtime/Function/Render/Passes/PointLightPass.h"
    #include "Runtime/Function/Render/Passes/ShadowPassShared.h"
#endif

#if defined(_WIN32)
namespace
{
    bool LogDx12DeviceLost(RHI* rhi, const char* step)
    {
        if (rhi == nullptr || rhi->getGraphicsAPI() != GraphicsAPI::DirectX12)
        {
            return false;
        }
        auto* dx12_rhi = static_cast<DX12RHI*>(rhi);
        if (dx12_rhi->IsDeviceRemoved(step))
        {
            LOG_ERROR(ZRender, "DesktopRenderPipelineModule(DX12): aborting init after {}", step);
            return true;
        }
        return false;
    }
}  // namespace
#endif

void DesktopRenderPipelineModule::Setup(const RenderPipelineInitInfo& init_info)
{
    // Lumen 是**纯 CPU** 的：距离场体素化、表面缓存、辐照度 probe 网格，一行都不跑在
    // GPU 上。它不需要 render pass、framebuffer 或 swapchain，所以在任何编译了它的
    // 配置上都能建 —— 包括 Metal/Apple，而这个函数剩下的部分在那里是直接 return 的。
    //
    // 以前这行在 `#if defined(Z_HAS_VULKAN)` 块里，于是 Apple（编译 Lumen 但没有
    // Vulkan）永远拿不到 m_LumenPass。Z_HAS_LUMEN 才是"Lumen 的 .cpp 在不在这份
    // ZRuntime 里"的正确开关。
#if defined(Z_HAS_LUMEN)
    {
        RenderPassCommonInfo pass_common_info;
        pass_common_info.rhi = m_Pipeline.m_Rhi;
        pass_common_info.render_resource = init_info.render_resource;

        m_Pipeline.m_LumenPass = std::make_shared<LumenRenderPass>();
        m_Pipeline.m_LumenPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_LumenPass->Initialize(nullptr);
    }
#endif
    // Nanite 同样是纯 CPU 的（集群构建 + 逐簇裁剪 + 批次组装），不需要 render pass /
    // framebuffer / swapchain，所以在任何配置上都能建 —— 包括下面的 Apple 早退分支
    // （那里连 Vulkan 通道都没建）。
    {
        RenderPassCommonInfo pass_common_info;
        pass_common_info.rhi = m_Pipeline.m_Rhi;
        pass_common_info.render_resource = init_info.render_resource;

        m_Pipeline.m_NanitePass = std::make_shared<NaniteRenderPass>();
        m_Pipeline.m_NanitePass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_NanitePass->Initialize(nullptr);
    }
#if defined(__APPLE__)
    // Metal 场景管线：shadow 两个 pass + MainCameraRp1Pass（GBuffer / 延迟光照 /
    // forward 三个独立 pass，无 subpass）。
    //
    // RP2 那一整套（BindlessTonemap / ColorGrading / FXAA / CombineUI）在 Apple 上
    // 根本没有 TU（它们拉 VulkanRHI.h 或 d3d12.h），所以这里**不做**后处理，场景
    // 结果是离屏的：由 RenderSystem::Tick 把 RP1 的颜色 blit 上 swapchain，UI
    // 再在 swapchain pass 里直接画（那里是 Apple 上唯一开着的命令缓冲）。
    //
    // 门：RenderSystem 还没把 RenderResource / RenderScene 建好时（init_info.
    // render_resource == nullptr）保持旧行为 —— 只跑 UI，不建场景 pass。少这个
    // 门的话，Apple 上 Setup 会带着空 render resource 去 Initialize 一堆 pass，
    // 把现在唯一能跑的 UI 路径一起搞坏。
    if (init_info.render_resource == nullptr)
    {
        return;
    }

    {
        RHIDescriptorSetLayout* per_mesh_layout = nullptr;
        if (!ShadowPassShared::CreatePerMeshDescriptorSetLayout(m_Pipeline.m_Rhi, per_mesh_layout))
        {
            LOG_ERROR(ZRender, "DesktopRenderPipelineModule(Metal): failed to create shadow per-mesh descriptor layout");
            return;
        }

        if (auto* render_resource = dynamic_cast<RenderResource*>(init_info.render_resource.get()))
        {
            render_resource->m_MeshDescriptorSetLayout = &ShadowPassShared::GetPerMeshLayoutPtr();
        }

        m_Pipeline.m_PointLightShadowPass = std::make_shared<PointLightShadowPass>();
        m_Pipeline.m_DirectionalLightPass = std::make_shared<DirectionalLightShadowPass>();
        m_Pipeline.m_MainCameraPass       = std::make_shared<MainCameraRp1Pass>();
        m_Pipeline.m_ParticlePass         = std::make_shared<ParticlePass>();

        RenderPassCommonInfo pass_common_info;
        pass_common_info.rhi = m_Pipeline.m_Rhi;
        pass_common_info.render_resource = init_info.render_resource;

        m_Pipeline.m_PointLightShadowPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_DirectionalLightPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_MainCameraPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_ParticlePass->SetCommonInfo(pass_common_info);

        m_Pipeline.m_PointLightShadowPass->Initialize(nullptr);
        m_Pipeline.m_DirectionalLightPass->Initialize(nullptr);

        // 粒子的 Initialize 只接一个 ParticleManager，真正的建管线在
        // `SetupParticlePass()` 里 —— 那时才知道 render pass / 深度图是什么。
        ParticlePassInitInfo particle_init_info {};
        particle_init_info.m_ParticleManager = GET_SYSTEM(ParticleManager);
        m_Pipeline.m_ParticlePass->Initialize(&particle_init_info);

        static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())
            ->setPerMeshLayout(per_mesh_layout);
        static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())
            ->setPerMeshLayout(per_mesh_layout);

        m_Pipeline.m_PointLightShadowPass->PostInitialize();
        m_Pipeline.m_DirectionalLightPass->PostInitialize();

        auto* rp1 = static_cast<MainCameraRp1Pass*>(m_Pipeline.m_MainCameraPass.get());

        m_AppleMainCameraFramebuffers = std::make_unique<MainCameraFramebufferResources>();
        if (!m_AppleMainCameraFramebuffers->Initialize(m_Pipeline.m_Rhi, init_info.enable_fxaa))
        {
            LOG_ERROR(ZRender, "DesktopRenderPipelineModule(Metal): failed to create main camera framebuffers");
            m_AppleMainCameraFramebuffers.reset();
            m_Pipeline.m_MainCameraPass.reset();
            return;
        }
        rp1->SetFramebufferResources(m_AppleMainCameraFramebuffers.get());
        rp1->SetPerMeshLayout(per_mesh_layout);
        rp1->SetShadowImageViews(
            static_cast<RenderPass*>(m_Pipeline.m_DirectionalLightPass.get())->m_Framebuffer.attachments[0].view,
            static_cast<RenderPass*>(m_Pipeline.m_PointLightShadowPass.get())->GetFramebufferImageViews()[0]);

        if (!rp1->Initialize())
        {
            LOG_ERROR(ZRender, "DesktopRenderPipelineModule(Metal): MainCameraRp1Pass::Initialize failed");
            m_Pipeline.m_MainCameraPass.reset();
            return;
        }

        // 粒子：RP1 持有它（`Draw()` 必须在 forward pass 开着的时候被代调，只有 RP1
        // 知道那一站是什么时候），并把它接到 forward lighting 的 render pass 上。
        //
        // `SetupParticlePass()` 会真的去建管线：emit / kickoff / simulate 三个 compute
        // pipeline（SPIR-V blob）+ billboard 的 graphics pipeline。MSL 是**运行时**
        // 编译的，构建期永远看不见错误，所以这里必须包 try：失败就退回到"没有粒子"
        // 这个老行为，绝不能让一个可选特性把整个编辑器拖崩。
        rp1->SetParticlePass(std::static_pointer_cast<ParticlePass>(m_Pipeline.m_ParticlePass));
        try
        {
            rp1->SetupParticlePass();
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(ZRender,
                      "DesktopRenderPipelineModule(Metal): ParticlePass setup failed ({}), "
                      "particles stay disabled",
                      e.what());
            rp1->SetParticlePass(nullptr);
            m_Pipeline.m_ParticlePass.reset();
        }

        if (auto* render_resource = dynamic_cast<RenderResource*>(init_info.render_resource.get()))
        {
            render_resource->m_MaterialDescriptorSetLayout = &rp1->GetMaterialDescriptorSetLayoutPtr();
        }

        // 和 DX12 一样：把 Nanite 交给 RP1，让集群绘制发生在 GBuffer pass 里，
        // 而不是 Nanite 自己的离屏 target（那等于每帧一次全量 GPU 同步）。
        if (auto* nanite_pass = dynamic_cast<NaniteRenderPass*>(m_Pipeline.m_NanitePass.get()))
        {
            rp1->SetNaniteRenderer(nanite_pass->getNaniteRenderer());
        }

        // RP2：离屏后处理链，读 backup_odd 写 backup_even。
        //
        // 放在 RP1 之后而不是塞进 RP1 内部：RP1 是三个独立 render pass 的序列，
        // 再加一站会把"GBuffer / 延迟光照 / forward"和"显示变换"两件事混在一个
        // 对象里，将来加 FXAA / combine_ui 时又得拆。
        //
        // 失败了**不要** return：RP2 只是把 tonemap 从 blit 里挪出来，缺席时
        // RenderSystem 会退回"blit 自己 tonemap"那条老路，画面照旧。
        //
        // render_resource 只是给 RP2 每帧取 LUT 视图用的，可以是 nullptr ——
        // 那时 RP2 用 1x1 中性 texel 顶上，画面没有分级而已。
        m_AppleRp2 = std::make_unique<AppleRp2Chain>();
        if (!m_AppleRp2->Initialize(m_Pipeline.m_Rhi,
                                    m_AppleMainCameraFramebuffers.get(),
                                    dynamic_cast<RenderResource*>(init_info.render_resource.get())))
        {
            LOG_ERROR(ZRender,
                      "DesktopRenderPipelineModule(Metal): AppleRp2Chain init failed -- "
                      "falling back to tonemap inside AppleSceneBlit");
            m_AppleRp2.reset();
        }

        // SSAO：GBuffer 之后、延迟光照之前（RP1 的 DrawAmbientOcclusionPass 代调）。
        //
        // 失败了**不要** return：SSAO 是可选特性，RP1 没拿到它时延迟光照的 AO 槽
        // 绑 1x1 白图，光照与没有 SSAO 时逐位一致。MSL 只在运行时编译，构建期
        // 看不到错误 ⇒ 这里是它唯一可能失败的地方，必须降级而不是把编辑器拖崩。
        m_AppleSsao = std::make_unique<AppleSsaoPass>();
        if (!m_AppleSsao->Initialize(m_Pipeline.m_Rhi))
        {
            LOG_ERROR(ZRender,
                      "DesktopRenderPipelineModule(Metal): AppleSsaoPass init failed -- "
                      "deferred lighting falls back to the 1x1 white AO texture");
            m_AppleSsao.reset();
        }
        rp1->SetAmbientOcclusionPass(m_AppleSsao.get());

        LOG_INFO(ZRender,
                 "DesktopRenderPipelineModule(Metal): shadow passes + MainCameraRp1Pass initialized (rp2={} ssao={})",
                 m_AppleRp2 != nullptr,
                 m_AppleSsao != nullptr);
        return;
    }
#else
    #if defined(_WIN32)
    if (m_Pipeline.m_Rhi && m_Pipeline.m_Rhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        // DX-B8: post/UI passes live inside DX12MainCameraPass (Rp1 + BindlessTonemap + Rp2),
        // not as separate m_ColorGradingPass / m_FxaaPass / m_UiPass / m_CombineUiPass objects.
        // Shadow passes + main camera mirror the Vulkan pipeline slot layout for DeferredRender.
        RHIDescriptorSetLayout* per_mesh_layout = nullptr;
        if (!ShadowPassShared::CreatePerMeshDescriptorSetLayout(m_Pipeline.m_Rhi, per_mesh_layout))
        {
            LOG_ERROR(ZRender, "DesktopRenderPipelineModule(DX12): failed to create shadow per-mesh descriptor layout");
            return;
        }

        if (auto* render_resource = dynamic_cast<RenderResource*>(init_info.render_resource.get()))
        {
            render_resource->m_MeshDescriptorSetLayout = &ShadowPassShared::GetPerMeshLayoutPtr();
        }

        m_Pipeline.m_PointLightShadowPass = std::make_shared<PointLightShadowPass>();
        m_Pipeline.m_DirectionalLightPass = std::make_shared<DirectionalLightShadowPass>();
        m_Pipeline.m_MainCameraPass = std::make_shared<DX12MainCameraPass>();

        RenderPassCommonInfo pass_common_info;
        pass_common_info.rhi = m_Pipeline.m_Rhi;
        pass_common_info.render_resource = init_info.render_resource;

        m_Pipeline.m_PointLightShadowPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_DirectionalLightPass->SetCommonInfo(pass_common_info);
        m_Pipeline.m_MainCameraPass->SetCommonInfo(pass_common_info);

        m_Pipeline.m_PointLightShadowPass->Initialize(nullptr);
        m_Pipeline.m_DirectionalLightPass->Initialize(nullptr);

        #if defined(_WIN32)
        if (LogDx12DeviceLost(m_Pipeline.m_Rhi, " PointLightShadowPass::Initialize"))
        {
            return;
        }
        #endif

        static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())
            ->setPerMeshLayout(per_mesh_layout);
        static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())
            ->setPerMeshLayout(per_mesh_layout);

        m_Pipeline.m_PointLightShadowPass->PostInitialize();
        #if defined(_WIN32)
        if (LogDx12DeviceLost(m_Pipeline.m_Rhi, " PointLightShadowPass::PostInitialize"))
        {
            return;
        }
        #endif
        m_Pipeline.m_DirectionalLightPass->PostInitialize();
        #if defined(_WIN32)
        if (LogDx12DeviceLost(m_Pipeline.m_Rhi, " DirectionalLightShadowPass::PostInitialize"))
        {
            return;
        }
        #endif

        auto dx12_main_camera = static_cast<DX12MainCameraPass*>(m_Pipeline.m_MainCameraPass.get());
        dx12_main_camera->m_PointLightShadowColorImageView =
            static_cast<RenderPass*>(m_Pipeline.m_PointLightShadowPass.get())->GetFramebufferImageViews()[0];
        dx12_main_camera->m_DirectionalLightShadowColorImageView =
            static_cast<RenderPass*>(m_Pipeline.m_DirectionalLightPass.get())->m_Framebuffer.attachments[0].view;

        MainCameraPassInitInfo camera_init_info {};
        camera_init_info.enable_fxaa = init_info.enable_fxaa;
        m_Pipeline.m_MainCameraPass->Initialize(&camera_init_info);

        if (auto* render_resource = dynamic_cast<RenderResource*>(init_info.render_resource.get()))
        {
            render_resource->m_MaterialDescriptorSetLayout =
                &dx12_main_camera->getRp1Pass().GetMaterialDescriptorSetLayoutPtr();
        }

        // Nanite 的集群绘制必须发生在**某个 GBuffer pass 开着的时候**，而它自己的
        // Render() 在帧里更早的位置（那时一个 pass 都没有）。所以把渲染器交给 RP1：
        // 由 DrawGBufferPass 在游戏视口的网格绘制之后追加那一次间接绘制。
        //
        // 不交的话 Nanite 会退回自己的离屏 target：那条路是"自己开一次性命令缓冲 +
        // 提交 + 等待"，等于每帧一次全量 GPU 同步，而且画进一张没人读的图。
        if (auto* nanite_pass = dynamic_cast<NaniteRenderPass*>(m_Pipeline.m_NanitePass.get()))
        {
            dx12_main_camera->getRp1Pass().SetNaniteRenderer(nanite_pass->getNaniteRenderer());
        }

        m_Pipeline.m_UiPass = std::make_shared<UIPass>();
        m_Pipeline.m_UiPass->SetCommonInfo(pass_common_info);
        UIPassInitInfo ui_init_info {};
        // UI pass writes to backup_even (HDR format), so use HDR render pass.
        ui_init_info.render_pass = dx12_main_camera->getRp2HdrRenderPass();
        if (ui_init_info.render_pass != nullptr)
        {
            m_Pipeline.m_UiPass->Initialize(&ui_init_info);
            dx12_main_camera->getRp2Pass().SetUiPass(static_cast<RenderPass*>(m_Pipeline.m_UiPass.get()));
        }

        LOG_INFO(ZRender, "DesktopRenderPipelineModule(DX12): shadow passes + main camera initialized");
        return;
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    m_Pipeline.m_PointLightShadowPass = std::make_shared<PointLightShadowPass>();
    m_Pipeline.m_DirectionalLightPass = std::make_shared<DirectionalLightShadowPass>();
    m_Pipeline.m_MainCameraPass = std::make_shared<MainCameraPass>();
    m_Pipeline.m_ToneMappingPass = std::make_shared<BindlessTonemapPass>();
    m_Pipeline.m_ColorGradingPass = std::make_shared<ColorGradingPass>();
    m_Pipeline.m_UiPass = std::make_shared<UIPass>();
    m_Pipeline.m_CombineUiPass = std::make_shared<CombineUIPass>();
    m_Pipeline.m_PickPass = std::make_shared<PickPass>();
    m_Pipeline.m_FxaaPass = std::make_shared<FXAAPass>();
    m_Pipeline.m_BloomPass = std::make_shared<BloomPass>();
    m_Pipeline.m_TaaPass = std::make_shared<TAAPass>();
    m_Pipeline.m_ParticlePass = std::make_shared<ParticlePass>();

    RenderPassCommonInfo pass_common_info;
    pass_common_info.rhi = m_Pipeline.m_Rhi;
    pass_common_info.render_resource = init_info.render_resource;

    m_Pipeline.m_PointLightShadowPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_DirectionalLightPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_MainCameraPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_ToneMappingPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_ColorGradingPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_UiPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_CombineUiPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_PickPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_FxaaPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_BloomPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_TaaPass->SetCommonInfo(pass_common_info);
    m_Pipeline.m_ParticlePass->SetCommonInfo(pass_common_info);

    m_Pipeline.m_PointLightShadowPass->Initialize(nullptr);
    m_Pipeline.m_DirectionalLightPass->Initialize(nullptr);

    MainCameraPass* main_camera_pass =
        static_cast<MainCameraPass*>(m_Pipeline.m_MainCameraPass.get());
    RenderPass* _main_camera_pass =
        static_cast<RenderPass*>(m_Pipeline.m_MainCameraPass.get());
    std::shared_ptr<ParticlePass> particle_pass =
        std::static_pointer_cast<ParticlePass>(m_Pipeline.m_ParticlePass);

    ParticlePassInitInfo particle_init_info {};
    particle_init_info.m_ParticleManager = GET_SYSTEM(ParticleManager);
    m_Pipeline.m_ParticlePass->Initialize(&particle_init_info);

    main_camera_pass->m_PointLightShadowColorImageView =
        static_cast<RenderPass*>(m_Pipeline.m_PointLightShadowPass.get())->GetFramebufferImageViews()[0];
    main_camera_pass->m_DirectionalLightShadowColorImageView =
        static_cast<RenderPass*>(m_Pipeline.m_DirectionalLightPass.get())->m_Framebuffer.attachments[0].view;

    MainCameraPassInitInfo main_camera_init_info;
    main_camera_init_info.enable_fxaa = init_info.enable_fxaa;
    main_camera_pass->SetParticlePass(particle_pass);
    // 兄弟 pass 一次性注册（见 `MainCameraPass::SetPostPasses`）。它们都是 RP1/RP2 内的
    // **subpass** 而不是独立 render pass，所以只能由 MainCameraPass 持有并在 subpass
    // 边界上依次调用 —— 也因此不再出现在 Draw 的形参表里。
    main_camera_pass->SetPostPasses(std::static_pointer_cast<ColorGradingPass>(m_Pipeline.m_ColorGradingPass),
                                    std::static_pointer_cast<FXAAPass>(m_Pipeline.m_FxaaPass),
                                    std::static_pointer_cast<BindlessTonemapPass>(m_Pipeline.m_ToneMappingPass),
                                    std::static_pointer_cast<RenderPass>(m_Pipeline.m_UiPass),
                                    std::static_pointer_cast<CombineUIPass>(m_Pipeline.m_CombineUiPass));
    m_Pipeline.m_MainCameraPass->Initialize(&main_camera_init_info);

    static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get())->SetupParticlePass();

    std::vector<RHIDescriptorSetLayout*> descriptor_layouts = _main_camera_pass->GetDescriptorSetLayouts();
    static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())
        ->setPerMeshLayout(descriptor_layouts[MainCameraPass::LayoutType::_per_mesh]);
    static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())
        ->setPerMeshLayout(descriptor_layouts[MainCameraPass::LayoutType::_per_mesh]);

    m_Pipeline.m_PointLightShadowPass->PostInitialize();
    m_Pipeline.m_DirectionalLightPass->PostInitialize();

    // BindlessTonemapPass owns its own RP/FB; it just needs the source
    // (RP1's backup_odd) and target (RP2's backup_even) image views plus
    // the swapchain extent. The init render_pass field is unused here
    // (legacy ToneMappingPass needed it to bind into main_camera's RP).
    // TAA: first link of the pre-tonemap chain. It reads RP1's HDR colour + the scene
    // depth (RP1 hands it off as DEPTH_STENCIL_READ_ONLY_OPTIMAL precisely for this) and
    // keeps its own history, so it only needs the format and the extent + two views.
    TAAPassInitInfo taa_init_info;
    taa_init_info.hdr_format = RHI_FORMAT_R16G16B16A16_SFLOAT;
    m_Pipeline.m_TaaPass->Initialize(&taa_init_info);
    main_camera_pass->SetTaaPass(std::static_pointer_cast<TAAPass>(m_Pipeline.m_TaaPass));
    static_cast<TAAPass*>(m_Pipeline.m_TaaPass.get())
        ->UpdateAfterFramebufferRecreate(m_Pipeline.m_Rhi->GetSwapchainInfo().extent.width,
                                         m_Pipeline.m_Rhi->GetSwapchainInfo().extent.height,
                                         _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_backup_buffer_odd],
                                         m_Pipeline.m_Rhi->GetDepthImageInfo().depth_image_view);

    // Bloom: next link. Its input is the TAA resolve when TAA is on, the raw HDR scene
    // otherwise -- GetHdrSourceForBloom() owns that decision.
    BloomPassInitInfo bloom_init_info;
    bloom_init_info.hdr_format = RHI_FORMAT_R16G16B16A16_SFLOAT;
    m_Pipeline.m_BloomPass->Initialize(&bloom_init_info);
    main_camera_pass->SetBloomPass(std::static_pointer_cast<BloomPass>(m_Pipeline.m_BloomPass));
    static_cast<BloomPass*>(m_Pipeline.m_BloomPass.get())
        ->UpdateAfterFramebufferRecreate(m_Pipeline.m_Rhi->GetSwapchainInfo().extent.width,
                                         m_Pipeline.m_Rhi->GetSwapchainInfo().extent.height,
                                         main_camera_pass->GetHdrSourceForBloom());

    BindlessTonemapPassInitInfo tone_mapping_init_info;
    // Same source as MainCameraPass::GetHdrSourceForTonemap() resolves to after a resize:
    // the bloom composite when bloom is live, the raw HDR scene otherwise.
    tone_mapping_init_info.source_hdr_view = main_camera_pass->GetHdrSourceForTonemap();
    tone_mapping_init_info.target_ldr_view =
        _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_backup_buffer_even];
    tone_mapping_init_info.target_ldr_format = RHI_FORMAT_R16G16B16A16_SFLOAT;
    tone_mapping_init_info.width = m_Pipeline.m_Rhi->GetSwapchainInfo().extent.width;
    tone_mapping_init_info.height = m_Pipeline.m_Rhi->GetSwapchainInfo().extent.height;
    m_Pipeline.m_ToneMappingPass->Initialize(&tone_mapping_init_info);
    // Allocate / refresh the bindless slot for the source HDR view so
    // that the very first Draw() doesn't sample an unbound descriptor.
    static_cast<BindlessTonemapPass*>(m_Pipeline.m_ToneMappingPass.get())
        ->UpdateAfterFramebufferRecreate(tone_mapping_init_info.source_hdr_view,
                                         tone_mapping_init_info.target_ldr_view,
                                         tone_mapping_init_info.width,
                                         tone_mapping_init_info.height);

    ColorGradingPassInitInfo color_grading_init_info;
    color_grading_init_info.render_pass = _main_camera_pass->GetRenderPass();
    color_grading_init_info.input_attachment =
        _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_backup_buffer_even];
    m_Pipeline.m_ColorGradingPass->Initialize(&color_grading_init_info);

    UIPassInitInfo ui_init_info;
    ui_init_info.render_pass = _main_camera_pass->GetRenderPass();
    m_Pipeline.m_UiPass->Initialize(&ui_init_info);

    CombineUIPassInitInfo combine_ui_init_info;
    combine_ui_init_info.render_pass = _main_camera_pass->GetRenderPass();
    combine_ui_init_info.scene_input_attachment =
        _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_backup_buffer_odd];
    combine_ui_init_info.ui_input_attachment =
        _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_backup_buffer_even];
    m_Pipeline.m_CombineUiPass->Initialize(&combine_ui_init_info);

    PickPassInitInfo pick_init_info;
    pick_init_info.per_mesh_layout = descriptor_layouts[MainCameraPass::LayoutType::_per_mesh];
    m_Pipeline.m_PickPass->Initialize(&pick_init_info);

    FXAAPassInitInfo fxaa_init_info;
    fxaa_init_info.render_pass = _main_camera_pass->GetRenderPass();
    fxaa_init_info.input_attachment =
        _main_camera_pass->GetFramebufferImageViews()[_main_camera_pass_post_process_buffer_odd];
    m_Pipeline.m_FxaaPass->Initialize(&fxaa_init_info);

    // Everything is wired now, so EnableTaa can safely RewireHdrChain() and
    // point bloom / tone mapping at the resolved history output.
    main_camera_pass->EnableTaa(init_info.enable_taa);
    main_camera_pass->EnableBloom(init_info.enable_bloom);
    LOG_INFO(ZRender, "RenderPipeline: TAA {} bloom {}", init_info.enable_taa ? "enabled" : "disabled",
             init_info.enable_bloom ? "enabled" : "disabled");
    #endif  // Z_HAS_VULKAN
#endif      // __APPLE__
}

void DesktopRenderPipelineModule::Shutdown()
{
    // Release the path's passes (their dtors free GPU resources). The caller
    // (RenderPipeline::SetActiveModule via RenderSystem) guarantees the GPU is idle
    // and no in-flight frame references these passes. Reset the composite/post passes
    // before the shadow + main-camera passes they read from.
    m_Pipeline.m_CombineUiPass.reset();
    m_Pipeline.m_UiPass.reset();
    m_Pipeline.m_FxaaPass.reset();
    // ~BloomPass releases its own mip chain (RenderPassBase has no virtual dtor), so a
    // plain reset is enough; it goes before tone mapping, which samples its output.
    m_Pipeline.m_BloomPass.reset();
    // ~TAAPass releases its own resolve + history targets (no virtual dtor on the base).
    m_Pipeline.m_TaaPass.reset();
    m_Pipeline.m_ColorGradingPass.reset();
    m_Pipeline.m_ToneMappingPass.reset();
    m_Pipeline.m_PickPass.reset();
    m_Pipeline.m_ParticlePass.reset();
    m_Pipeline.m_MainCameraPass.reset();
    m_Pipeline.m_DirectionalLightPass.reset();
    m_Pipeline.m_PointLightShadowPass.reset();
    m_Pipeline.m_LumenPass.reset();
    m_Pipeline.m_NanitePass.reset();
#if defined(__APPLE__)
    // RP1 只是借用，先解引用再销毁，避免它拿着已释放的 attachment。
    if (auto* rp1 = dynamic_cast<MainCameraRp1Pass*>(m_Pipeline.m_MainCameraPass.get()))
    {
        rp1->SetNaniteRenderer(nullptr);
        rp1->SetFramebufferResources(nullptr);
        rp1->SetAmbientOcclusionPass(nullptr);
    }
    // RP2 只是借用 attachment，先销毁再销毁提供者。
    m_AppleRp2.reset();
    m_AppleSsao.reset();
    if (m_AppleMainCameraFramebuffers)
    {
        m_AppleMainCameraFramebuffers->Shutdown();
        m_AppleMainCameraFramebuffers.reset();
    }
#endif
}

void DesktopRenderPipelineModule::BuildDrawLists(std::shared_ptr<RenderResourceBase> render_resource,
                                                 RHIDrawList& out_draw_list)
{
    out_draw_list.Clear();
    (void)render_resource;

#if defined(__APPLE__)
    // 每帧对一次尺寸：Initialize() 时 swapchain 还没就绪，attachment 是 0x0，
    // 必须等真尺寸到了重建一次，否则 GetSceneColorView() 永远是 nullptr。
    // （见 MainCameraFramebufferResources::SyncExtent 的注释。）
    if (m_AppleMainCameraFramebuffers != nullptr && m_AppleMainCameraFramebuffers->SyncExtent())
    {
        UpdateAfterRecreate();
    }

    const auto post_ui_callbacks = m_Pipeline.m_PostUiRenderCallbacks;
    const auto show_skybox = m_Pipeline.m_IsShowSkybox;

    if (m_Pipeline.m_DirectionalLightPass)
    {
        out_draw_list.Add(
            "DirectionalShadow",
            [this]() {
                static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())->Draw();
            });
    }
    if (m_Pipeline.m_PointLightShadowPass)
    {
        out_draw_list.Add(
            "PointShadow",
            [this]() { static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())->Draw(); });
    }
    if (m_Pipeline.m_MainCameraPass)
    {
        out_draw_list.Add(
            "MainCamera",
            [this, show_skybox]() {
                auto* rp1 = static_cast<MainCameraRp1Pass*>(m_Pipeline.m_MainCameraPass.get());
                // 编辑器 gizmo 的开关和选中轴**每帧**从 pipeline 上取过来。以前这两
                // 个数从来没传进 RP1（对比 DX12 分支：那里每次都赋），于是 axis 就算
                // 有绘制路径也会因为 `m_IsShowAxis` 恒为 false 而什么都不画。
                rp1->m_IsShowAxis   = m_Pipeline.m_IsShowAxis;
                rp1->m_SelectedAxis = m_Pipeline.m_SelectedAxis;
                rp1->DrawGBufferPass(show_skybox);
                // SSAO 读 GBuffer 的深度 + 法线、写自己的离屏 RG8；延迟光照紧接着
                // 采样它。顺序不能换：放到延迟光照之后，这一帧采到的就是兜底白图。
                rp1->DrawAmbientOcclusionPass();
                rp1->DrawDeferredLightingPass(show_skybox);
                rp1->DrawForwardLightingPass(show_skybox);
            });
    }
    // RP2：离屏后处理（backup_odd -> backup_even）。必须在 MainCamera **之后**
    // （它读的是 RP1 的产物），也必须在 swapchain pass **之前**（RenderSystem
    // 在 draw list 跑完之后才开 swapchain pass，两个 pass 套着开是非法的）。
    //
    // 用 GetOutputView() 而不是 IsReady() 当门：和 RenderSystem 那边给 blit 的
    // 判据是同一个，不会出现"RP2 说跑过了但 blit 还在 tonemap"（或反过来）。
    if (m_AppleRp2 != nullptr && m_AppleRp2->GetOutputView() != nullptr)
    {
        out_draw_list.Add(
            "MainCameraRp2",
            [this]() { m_AppleRp2->Record(m_Pipeline.m_Rhi->GetCurrentCommandBuffer()); });
    }

    // PostUI 仍然留在列表里，但**只在没有场景 pass 时才自己执行**。有场景时 UI
    // 由 RenderSystem::Tick 在 swapchain pass 里跑（见那边的注释）：RP1 画的是
    // 离屏 target，draw list 是在 swapchain pass 打开之前被执行完的，在那里
    // PostUI 会往一个还没 begin 的 pass 里录命令。
    if (!m_Pipeline.m_MainCameraPass)
    {
        out_draw_list.Add(
            "PostUI",
            [post_ui_callbacks]() {
                for (const auto& callback : post_ui_callbacks)
                {
                    if (callback)
                    {
                        callback();
                    }
                }
            });
    }
    return;
#else
    #if defined(_WIN32)
    if (m_Pipeline.m_Rhi && m_Pipeline.m_Rhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        const auto post_ui_callbacks = m_Pipeline.m_PostUiRenderCallbacks;
        const auto show_skybox = m_Pipeline.m_IsShowSkybox;

        if (m_Pipeline.m_DirectionalLightPass)
        {
            out_draw_list.Add(
                "DirectionalShadow",
                [this]() {
                    static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())->Draw();
                });
        }
        if (m_Pipeline.m_PointLightShadowPass && !MegaLights::IsEnabled())
        {
            out_draw_list.Add(
                "PointShadow",
                [this]() {
                    static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())->Draw();
                });
        }
        if (m_Pipeline.m_MainCameraPass)
        {
            out_draw_list.Add(
                "MainCamera",
                [this, post_ui_callbacks, show_skybox]() {
                    DX12MainCameraPass* main_camera_pass =
                        static_cast<DX12MainCameraPass*>(m_Pipeline.m_MainCameraPass.get());
                    main_camera_pass->m_IsShowAxis = m_Pipeline.m_IsShowAxis;
                    main_camera_pass->m_SelectedAxis = m_Pipeline.m_SelectedAxis;
                    main_camera_pass->Draw(post_ui_callbacks, show_skybox);
                });
        }
        return;
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    if (m_Pipeline.m_DirectionalLightPass)
    {
        out_draw_list.Add(
            "DirectionalShadow",
            [this]() { static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())->Draw(); });
    }
    if (m_Pipeline.m_PointLightShadowPass && !MegaLights::IsEnabled())
    {
        out_draw_list.Add(
            "PointShadow",
            [this]() { static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())->Draw(); });
    }
    if (m_Pipeline.m_MainCameraPass)
    {
        // 主相机那条链（RP1 / BindlessTonemap / RP2）由 pass 自己声明，模块不再拼
        // "谁传给谁"的 lambda —— 换顺序改的是 `MainCameraPass::AppendToDrawList`，
        // 不是这里的调用点，也不是 C++ 签名。
        RenderPassContext context;
        context.post_ui_callbacks = m_Pipeline.m_PostUiRenderCallbacks;
        context.show_skybox = m_Pipeline.m_IsShowSkybox;
        context.show_axis = m_Pipeline.m_IsShowAxis;
        context.selected_axis = m_Pipeline.m_SelectedAxis;
        m_Pipeline.m_MainCameraPass->AppendToDrawList(out_draw_list, context);
    }

    out_draw_list.Add(
        "DebugDraw",
        [this]() {
            VulkanRHI* vulkan_rhi = static_cast<VulkanRHI*>(m_Pipeline.m_Rhi);
            GET_SYSTEM(DebugDrawManager)->Draw(vulkan_rhi->m_CurrentSwapchainImageIndex);
        });
    #endif
#endif
}

void DesktopRenderPipelineModule::SubmitDrawLists(RHI* rhi,
                                                  std::shared_ptr<RenderResourceBase> render_resource,
                                                  const RHIDrawList& draw_list)
{
#if defined(__APPLE__)
    (void)rhi;
    (void)render_resource;

    // Apple 上这个函数目前**没有调用者**（`RenderSystem::Tick` 直接
    // `draw_list.ExecuteAll()`，不走 `SubmitDrawLists`），但仍然把粒子的两步推进
    // 委托给基类那对共享方法，免得将来某条路径切过来又漏一次 —— 见
    // RenderPipelineBase::PrepareParticlesForDraw 的注释。
    m_Pipeline.PrepareParticlesForDraw(m_Pipeline.m_Rhi->GetCurrentCommandBuffer());

    draw_list.ExecuteAll();

    m_Pipeline.AdvanceParticlesAfterDraw();
    return;
#else
    #if defined(_WIN32)
    if (rhi && rhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        if (!render_resource)
        {
            render_resource = m_Pipeline.m_RenderResource;
        }
        if (auto* dx12_resource = dynamic_cast<RenderResource*>(render_resource.get()))
        {
            dx12_resource->ResetRingBufferOffset(rhi->GetCurrentFrameIndex());
        }

        rhi->WaitForFences();
        rhi->ResetCommandPool();
        const bool skip_frame = rhi->PrepareBeforePass([this]() { UpdateAfterRecreate(); });
        if (skip_frame)
        {
            m_Pipeline.notifySkippedFrameRender();
            return;
        }

        draw_list.ExecuteAll();
        rhi->SubmitRendering([this]() { UpdateAfterRecreate(); });
        return;
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    VulkanRHI* vulkan_rhi = static_cast<VulkanRHI*>(rhi);
    RenderResource* vulkan_resource = static_cast<RenderResource*>(render_resource.get());

    vulkan_resource->ResetRingBufferOffset(vulkan_rhi->m_CurrentFrameIndex);

    auto perf_now = []() { timespec ts {}; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; };
    const double perf_t0 = perf_now();
    vulkan_rhi->WaitForFences();
    const double perf_t1 = perf_now();
    vulkan_rhi->ResetCommandPool();
    const double perf_t2 = perf_now();

    const bool recreate_swapchain = vulkan_rhi->PrepareBeforePass([this]() { UpdateAfterRecreate(); });
    if (recreate_swapchain)
    {
        m_Pipeline.notifySkippedFrameRender();
        return;
    }

    // 和 Apple 那条路径共用同一对方法：录制前递命令缓冲句柄，录制后拷深度法线 +
    // simulate。以前这两步在这里硬写（static_cast 拿 ParticlePass），Apple 分支
    // 只能照抄一份 —— 抄漏了就静止不动，见 RenderPipelineBase 的注释。
    m_Pipeline.PrepareParticlesForDraw(
        static_cast<MainCameraPass*>(m_Pipeline.m_MainCameraPass.get())->GetRenderCommandBuffer());

    draw_list.ExecuteAll();
    const double perf_t3 = perf_now();

    vulkan_rhi->SubmitRendering([this]() { UpdateAfterRecreate(); });
    const double perf_t4 = perf_now();
    m_Pipeline.AdvanceParticlesAfterDraw();

    static uint64_t s_perf_n = 0;
    static double s_w[4] = {0,0,0,0};
    s_w[0] += perf_t1 - perf_t0; s_w[1] += perf_t2 - perf_t1;
    s_w[2] += perf_t3 - perf_t2; s_w[3] += perf_t4 - perf_t3;
    if (++s_perf_n >= 60)
    {
        if (FILE* pf = std::fopen("/sdcard/Download/DSH-Go/zengine-logs/zengine-perf-stages.log", "a"); pf != nullptr)
        {
            std::fprintf(pf, "wait=%.2f reset=%.2f exec=%.2f submit=%.2f\n",
                         s_w[0]/s_perf_n, s_w[1]/s_perf_n, s_w[2]/s_perf_n, s_w[3]/s_perf_n);
            std::fclose(pf);
        }
        s_perf_n = 0; s_w[0] = s_w[1] = s_w[2] = s_w[3] = 0.0;
    }

    // Frame-end diagnosis: read back after the frame's commands were submitted,
    // so the dumped mips are the same frame the shaders sampled. Offline capture
    // is triggered by a flag file (see BloomPass::DumpChain).
    // std::filesystem::exists on /sdcard (FUSE) costs ~300 ms per call, so only
    // poll the trigger every 300 frames instead of every frame.
    static uint32_t s_dump_poll = 0;
    if (++s_dump_poll >= 300)
    {
        s_dump_poll = 0;
        if (auto* bloom = dynamic_cast<BloomPass*>(m_Pipeline.m_BloomPass.get()))
        {
            bloom->DumpChain("/sdcard/Download/DSH-Go/zengine-dump",
                             "/sdcard/Download/DSH-Go/zengine-dump.flag");
        }
    }
    const double perf_t5 = perf_now();
    static uint64_t s_tail_n = 0; static double s_tail = 0.0;
    s_tail += perf_t5 - perf_t4;
    if (++s_tail_n >= 60)
    {
        if (FILE* pf = std::fopen("/sdcard/Download/DSH-Go/zengine-logs/zengine-perf-tail.log", "a"); pf != nullptr)
        { std::fprintf(pf, "after_t4=%.2f\n", s_tail / s_tail_n); std::fclose(pf); }
        s_tail_n = 0; s_tail = 0.0;
    }
    #else
    (void)rhi;
    (void)render_resource;
    (void)draw_list;
    #endif
#endif
}

void DesktopRenderPipelineModule::UpdateAfterRecreate()
{
#if defined(__APPLE__)
    // resize 会销毁重建 framebuffer。RP1 手里那两份东西是跨帧保持的（Nanite 的
    // GBuffer 注入、延迟光照读的 GBuffer 输入附件），不及时换掉就会拿着已销毁的
    // 句柄 —— 这正是"resize 之后场景变白"的来源。
    if (m_AppleMainCameraFramebuffers)
    {
        m_AppleMainCameraFramebuffers->UpdateAfterFramebufferRecreate();
    }
    if (auto* rp1 = dynamic_cast<MainCameraRp1Pass*>(m_Pipeline.m_MainCameraPass.get()))
    {
        rp1->RefreshNaniteInjection();
        rp1->RefreshDeferredLightingInputAttachments();
    }
    // 粒子的深度 / 法线副本是按 swapchain 尺寸建的，Initialize() 那一刻尺寸还是 0x0
    // （Apple 的 swapchain 要等第一帧才就绪），所以真正的第一次建图就发生在这里。
    if (m_Pipeline.m_ParticlePass)
    {
        static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get())->UpdateAfterFramebufferRecreate();
    }
    for (const auto& callback : m_Pipeline.m_FramebufferRecreateCallbacks)
    {
        if (callback)
        {
            callback();
        }
    }
    return;
#else
    #if defined(_WIN32)
    if (m_Pipeline.m_Rhi && m_Pipeline.m_Rhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        if (m_Pipeline.m_MainCameraPass)
        {
            static_cast<DX12MainCameraPass*>(m_Pipeline.m_MainCameraPass.get())->UpdateAfterFramebufferRecreate();
        }
        for (const auto& callback : m_Pipeline.m_FramebufferRecreateCallbacks)
        {
            if (callback)
            {
                callback();
            }
        }
        return;
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    if (!m_Pipeline.m_MainCameraPass || !m_Pipeline.m_PickPass || !m_Pipeline.m_ParticlePass)
    {
        return;
    }

    // resize 后要重连的附件**只有一处真相**：MainCameraPass 自己的附件表。原来这里
    // 手工把 5 个兄弟 pass 的 input attachment 一个个重指过去（backup_odd /
    // backup_even / post_process_odd 三个下标抄了 5 遍），现在整段搬进
    // `MainCameraPass::UpdateAfterFramebufferRecreate()`，见那里的注释。
    static_cast<MainCameraPass*>(m_Pipeline.m_MainCameraPass.get())->UpdateAfterFramebufferRecreate();

    static_cast<PickPass*>(m_Pipeline.m_PickPass.get())->RecreateFramebuffer();
    static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get())->UpdateAfterFramebufferRecreate();
    GET_SYSTEM(DebugDrawManager)->UpdateAfterRecreateSwapchain();
    #endif  // Z_HAS_VULKAN
#endif      // __APPLE__
}

uint32_t DesktopRenderPipelineModule::GetGuidOfPickedMesh(const Vector2& picked_uv)
{
#if defined(__APPLE__)
    (void)picked_uv;
    return 0;
#else
    #if defined(Z_HAS_VULKAN)
    if (m_Pipeline.m_PickPass == nullptr)
    {
        return 0;
    }

    PickPass& pick_pass = *(static_cast<PickPass*>(m_Pipeline.m_PickPass.get()));
    return pick_pass.Pick(picked_uv);
    #else
    (void)picked_uv;
    return 0;
    #endif  // Z_HAS_VULKAN
#endif      // __APPLE__
}

RHIRenderPass* DesktopRenderPipelineModule::GetUIRenderPass() const
{
#if defined(__APPLE__)
    return nullptr;
#else
    #if defined(_WIN32)
    if (m_Pipeline.m_Rhi && m_Pipeline.m_Rhi->getGraphicsAPI() == GraphicsAPI::DirectX12)
    {
        if (m_Pipeline.m_MainCameraPass == nullptr)
        {
            return nullptr;
        }
        // Return HDR render pass for backward compatibility.
        // TODO: callers should explicitly request HDR or LDR.
        return static_cast<DX12MainCameraPass*>(m_Pipeline.m_MainCameraPass.get())->getRp2HdrRenderPass();
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    if (m_Pipeline.m_MainCameraPass == nullptr)
    {
        return nullptr;
    }

    return static_cast<RenderPass*>(m_Pipeline.m_MainCameraPass.get())->GetRenderPass();
    #else
    return nullptr;
    #endif  // Z_HAS_VULKAN
#endif      // __APPLE__
}

RHIImageView* DesktopRenderPipelineModule::GetUiLayerColorView() const
{
#if defined(__APPLE__)
    return nullptr;
#else
    #if defined(_WIN32)
    if (m_Pipeline.m_Rhi && m_Pipeline.m_Rhi->getGraphicsAPI() == GraphicsAPI::DirectX12 && m_Pipeline.m_MainCameraPass)
    {
        return static_cast<DX12MainCameraPass*>(m_Pipeline.m_MainCameraPass.get())->getUiLayerColorView();
    }
    #endif
    #if defined(Z_HAS_VULKAN)
    if (m_Pipeline.m_MainCameraPass == nullptr)
    {
        return nullptr;
    }
    const auto views = static_cast<RenderPass*>(m_Pipeline.m_MainCameraPass.get())->GetFramebufferImageViews();
    if (views.size() > _main_camera_pass_backup_buffer_even)
    {
        return views[_main_camera_pass_backup_buffer_even];
    }
    #endif
    return nullptr;
#endif  // __APPLE__
}

RHIImageView* DesktopRenderPipelineModule::GetSceneColorView() const
{
#if defined(__APPLE__)
    // resize 会重建 framebuffer，所以调用方必须**每帧**重新取，不能缓存。
    if (m_AppleMainCameraFramebuffers == nullptr)
    {
        return nullptr;
    }
    // RP2 这一帧跑得了 ⇒ 读它变换过的输出；否则退回 RP1 的 backup_odd。
    //
    // 判据直接复用 AppleRp2Chain::GetOutputView()（它和 CanRender() 是同一套），
    // 不在这里另写一份"RP2 起没起来" —— 两份判据只要差一帧，blit 就会直通读到
    // 一张从没被写过的 backup_even，整屏黑且只在 resize 那一帧出现。
    if (m_AppleRp2 != nullptr)
    {
        if (RHIImageView* rp2_output = m_AppleRp2->GetOutputView())
        {
            return rp2_output;
        }
    }
    // RP1 三个 pass 走完，场景（含天空）落在 backup_odd 上 —— 延迟光照和 forward
    // 都往它里写。线性 HDR，blit 得自己做显示变换。
    return m_AppleMainCameraFramebuffers->getAttachmentView(_main_camera_pass_backup_buffer_odd);
#else
    // 其它平台直接画进 swapchain（RP2 的 combine_ui 那一步），没有"离屏场景色"
    // 这个概念。
    return nullptr;
#endif
}

bool DesktopRenderPipelineModule::IsSceneColorTonemapped() const
{
#if defined(__APPLE__)
    // "返回的那张图是不是 RP2 的输出" 和 GetSceneColorView() 必须逐字一致，否则
    // 画面要么二次 tonemap（发灰）要么漏 tonemap（死白 + 死黑）。
    return m_AppleRp2 != nullptr && m_AppleRp2->GetOutputView() != nullptr;
#else
    return false;
#endif
}

SsaoFrameStats DesktopRenderPipelineModule::GetAmbientOcclusionStats() const
{
    SsaoFrameStats stats {};
    stats.enabled = SsaoSettings::IsEnabled() ? 1u : 0u;
#if defined(__APPLE__)
    if (m_AppleSsao != nullptr)
    {
        stats.ready     = m_AppleSsao->IsReady() ? 1u : 0u;
        stats.ran       = m_AppleSsao->GetOutputView() != nullptr ? 1u : 0u;
        stats.viewports = m_AppleSsao->GetLastViewportCount();
    }
    // 生效那一步：延迟光照这一帧真的绑上了 AO 图（不是 1x1 兜底）。
    if (const auto* rp1 = dynamic_cast<const MainCameraRp1Pass*>(m_Pipeline.m_MainCameraPass.get()))
    {
        stats.bound = rp1->IsAmbientOcclusionBound() ? 1u : 0u;
    }
#endif
    return stats;
}

void DesktopRenderPipelineModule::FinishDx12ShadowPassDescriptorSetup()
{
#if defined(_WIN32)
    if (m_Pipeline.m_Rhi == nullptr || m_Pipeline.m_Rhi->getGraphicsAPI() != GraphicsAPI::DirectX12)
    {
        return;
    }

    if (m_Pipeline.m_PointLightShadowPass)
    {
        static_cast<PointLightShadowPass*>(m_Pipeline.m_PointLightShadowPass.get())->FinishDescriptorSetup();
    }
    if (m_Pipeline.m_DirectionalLightPass)
    {
        static_cast<DirectionalLightShadowPass*>(m_Pipeline.m_DirectionalLightPass.get())->FinishDescriptorSetup();
    }
#else
    (void)0;
#endif
}

void DesktopRenderPipelineModule::ConsumeParticleSwapData(RenderSwapData& swap_data, RenderSwapContext& swap_context)
{
    // 以前整段被一个**后端宏**门住 ⇒ Metal 和 DX12 都走"只清门闩"那条分支：粒子
    // 数据每帧从逻辑线程送过来，然后被原地丢掉。
    //
    // 正确的判据不是"是不是某个后端"，而是"这一套管线有没有粒子 pass" —— 和
    // particle 无关的后端（mobile）自然没有，那才该退回基类。见 §3.14。
    //
    // 注：别在注释里逐字引用那个后端宏 —— AppleSceneBlitSmokeTest 是拿文本匹配
    // 钉"消费侧已经没有后端门"的，注释里出现一次就会把契约蒙过去。
    if (!m_Pipeline.m_ParticlePass)
    {
        RenderPipelineModule::ConsumeParticleSwapData(swap_data, swap_context);
        return;
    }

    if (swap_data.m_ParticleSubmitRequest.has_value())
    {
        ParticlePass* particle_pass = static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get());

        int emitter_count = swap_data.m_ParticleSubmitRequest->GetEmitterCount();
        particle_pass->SetEmitterCount(emitter_count);

        for (int index = 0; index < emitter_count; ++index)
        {
            const ParticleEmitterDesc& desc = swap_data.m_ParticleSubmitRequest->GetEmitterDesc(index);
            particle_pass->CreateEmitter(index, desc);
        }

        particle_pass->InitializeEmitters();

        swap_context.ResetPartilceBatchSwapData();
    }
    if (swap_data.m_EmitterTickRequest.has_value())
    {
        static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get())
            ->SetTickIndices(swap_data.m_EmitterTickRequest->m_EmitterIndices);
        swap_context.ResetEmitterTickSwapData();
    }

    if (swap_data.m_EmitterTransformRequest.has_value())
    {
        static_cast<ParticlePass*>(m_Pipeline.m_ParticlePass.get())
            ->SetTransformIndices(swap_data.m_EmitterTransformRequest->m_TransformDescs);
        swap_context.ResetEmitterTransformSwapData();
    }
}
