#pragma once

#include "Runtime/Core/Math/Vector2.h"
#include "Runtime/Function/Render/RenderPassBase.h"
#include "Runtime/Function/Render/RenderingThread/RHIDrawList.h"
#include "Runtime/Function/Render/SsaoSettings.h"

#include <array>
#include <functional>
#include <memory>
#include <vector>

class RHI;
class RHIRenderPass;
class RenderResourceBase;
class RenderScene;
class RenderCamera;
class RenderSwapContext;
class WindowUI;
class RenderPipelineModule;
class DesktopRenderPipelineModule;
class MobileRenderPipelineModule;

struct RenderSwapData;

struct RenderPipelineInitInfo
{
    bool enable_fxaa {false};
    bool enable_taa {false};
    bool enable_bloom {true};
    std::shared_ptr<RenderResourceBase> render_resource;
    std::string ui_pass_name;
};

class RenderPipelineBase
{
    friend class RenderSystem;
    // Render-path modules own the pass assembly + draw-list build, operating on
    // this host's pass slots / shared state. They are the only other class family
    // allowed to touch the protected pass members directly.
    friend class RenderPipelineModule;
    friend class DesktopRenderPipelineModule;
    friend class MobileRenderPipelineModule;

public:
    // 渲染回调类型
    using RenderCallback = std::function<void()>;

    virtual ~RenderPipelineBase() = default;

    virtual void clear() {};

    virtual void Initialize(RenderPipelineInitInfo init_info) = 0;

    virtual void PreparePassData(std::shared_ptr<RenderResourceBase> render_resource);

    // 每帧推进 Lumen（纯 CPU：距离场 + 表面缓存 + 辐照度 probe 网格）。
    //
    // 调用点在 RenderSystem 的帧命令里，紧跟在场景可见性更新之后 —— GI 读的是
    // 场景实体，必须等它们更新完；它又必须早于 PreparePassData，因为后者上传
    // 本帧的 GPU 资源。
    //
    // `LumenRenderPass::Render()` 以前**一个调用者都没有**，所以整条链（距离场 →
    // 表面缓存 → probe 网格）从来没在真实帧循环里跑过。没有 Lumen pass 时这里是
    // no-op，所以 Mobile 管线和剥掉 Lumen 的配置都不受影响。
    virtual void UpdateLumen(std::shared_ptr<RenderScene> render_scene,
                             std::shared_ptr<RenderCamera> camera,
                             float delta_time);

    // 每帧推进 Nanite（场景 → 集群实例 → 逐簇裁剪 → 渲染批次）。
    //
    // 和 Lumen 一样是**纯 CPU** 的：Nanite 今天没有 shader、也没有间接绘制，通道的
    // 终点只是"产出渲染批次"。放在帧里和 Lumen 同一个位置：读场景实体，所以必须在
    // 可见性更新之后；要早于 PreparePassData，因为后者上传本帧的 GPU 资源。
    //
    // `NaniteRenderPass::Render()` 以前**一个调用者都没有**（全代码库没有任何地方
    // 构造过 NaniteRenderPass，也没有地方填 NaniteRenderer 的实例），所以集群构建、
    // 裁剪、批次组装从来没在真实帧循环里跑过。没有 Nanite pass 时这里是 no-op。
    virtual void UpdateNanite(std::shared_ptr<RenderScene> render_scene,
                              std::shared_ptr<RenderCamera> camera,
                              float delta_time);

    // Nanite pass 的只读入口。给心跳探针用：Nanite 以前只在"并行渲染 + DX12"那一
    // 条 Tick 路径上被调用（其余三条路径从来不推进它），而它静默退化时**不报任何
    // 错**，只能靠探针把"实例数 / 可见集群数"打出来才能分辨。没有 Nanite pass
    // （或它不是 Nanite）时返回 nullptr。
    class NaniteRenderPass* GetNanitePass() const;

    virtual void BuildDrawLists(std::shared_ptr<RenderResourceBase> render_resource, RHIDrawList& out_draw_list);
    virtual void SubmitDrawLists(RHI* rhi,
                                 std::shared_ptr<RenderResourceBase> render_resource,
                                 const RHIDrawList& draw_list);
    virtual void DeferredRender(RHI* rhi, std::shared_ptr<RenderResourceBase> render_resource);

    // Consume logic-thread particle swap payloads on the render thread. Default
    // implementation only clears pending flags (DX12 / backends without ParticlePass).
    virtual void ConsumeParticleSwapData(RenderSwapData& swap_data, RenderSwapContext& swap_context);

    // 粒子的每帧推进必须夹在"本帧 draw list 录制"的两头，缺一半就**静止不动**：
    //   · PrepareParticlesForDraw()   —— 录制**之前**：ParticlePass::Draw() 要把
    //     命令录进当前帧的命令缓冲，句柄必须先递过去；
    //   · AdvanceParticlesAfterDraw() —— 录制**之后**：拷贝本帧刚画完的深度 / 法线，
    //     再跑 simulate（算出的存活数是下一帧 Draw 的 instanceCount）。
    //
    // 这两步以前只写在 `DesktopRenderPipelineModule::SubmitDrawLists` 里，而
    // Apple(Metal) 那条精简 Tick **根本不走 SubmitDrawLists** —— `RenderSystem::Tick`
    // 直接 `draw_list.ExecuteAll()`。于是 Metal 上粒子永远静止：compute 管线建好了、
    // billboard 也每帧在画、swap 数据也送到了，但 `Simulate()` 一次都没跑 ⇒ 存活数
    // 恒为 0，而且**不报任何错**。
    //
    // 抽成基类上的两个普通方法（不是虚函数）：两条 Tick 路径各调各的，谁都不会再漏。
    // 没有粒子 pass 时两个都是 no-op。
    void PrepareParticlesForDraw(RHICommandBuffer* command_buffer);
    void AdvanceParticlesAfterDraw();

    // 心跳用：这一套管线有没有粒子 pass。nullptr = 没有（老行为 / 建管线失败）。
    // 和 Nanite 那个 `GetNanitePass()` 一个道理 —— "没有 pass" 和 "有 pass 但没东西
    // 可画" 在画面上长得一模一样，只能靠这个分清。
    RenderPassBase* GetParticlePass() const { return m_ParticlePass.get(); }

    void InitializeUIRenderBackend(WindowUI* window_ui);
    virtual uint32_t GetGuidOfPickedMesh(const Vector2& picked_uv) = 0;

    void SetAxisVisibleState(bool state);
    bool IsAxisVisibleState() const;
    void SetSkyboxVisibleState(ViewportType viewport_type, bool state);
    bool IsSkyboxVisibleState(ViewportType viewport_type) const;
    void SetSelectedAxis(size_t selected_axis);
    size_t GetSelectedAxis() const;

    // UI 渲染后的回调注册接口（供 Editor 注入 ImGui 渲染）
    void registerPostUIRenderCallback(RenderCallback callback)
    {
        m_PostUiRenderCallbacks.push_back(std::move(callback));
    }

    void clearPostUIRenderCallbacks() { m_PostUiRenderCallbacks.clear(); }

    // 获取回调列表（供 MainCameraPass 调用）
    const std::vector<RenderCallback>& getPostUIRenderCallbacks() const { return m_PostUiRenderCallbacks; }

    // 获取 RHI（供 Editor 创建 UI Pass 使用）
    RHI* GetRHI() const { return m_Rhi; }

    // 获取 UI subpass 使用的 render pass（供 Editor 创建 UI Pass 使用）
    virtual RHIRenderPass* GetUIRenderPass() const { return nullptr; }

    // RP2 UI subpass color target (backup_even). nullptr when not on the main-camera path.
    virtual RHIImageView* GetUiLayerColorView() const { return nullptr; }

    // Apple(Metal) 专用：场景结果所在的离屏 attachment，由当前 render-path 模块
    // 提供（金属上没有 RP2，结果不会自己进 swapchain）。其它平台 nullptr。
    // 见 AppleSceneBlit.h。
    //
    // RP2 起来之后这里返回的是 **RP2 的输出**（backup_even，已做过显示变换）；
    // RP2 没起来时才是 RP1 的 backup_odd（线性 HDR）。两者的区别由下面的
    // IsSceneColorTonemapped() 表达 —— 调用方必须照它决定还要不要 tonemap。
    virtual RHIImageView* GetSceneColorView() const { return nullptr; }

    // Apple(Metal) 专用：GetSceneColorView() 那张图**是否已经做过显示变换**。
    //
    // 每帧问，不要缓存：RP2 是跟着 framebuffer 走的，swapchain 头几帧还没尺寸，
    // RP2 那一帧跑不了，源图会退回 backup_odd。
    //
    // 其它平台恒 false —— 那边 RP2 自己把结果写进 swapchain，压根不走这条路径。
    virtual bool IsSceneColorTonemapped() const { return false; }

    // SSAO 的每帧统计（心跳探针）。目前只有 Apple/Metal 有实现，其它平台全 0。
    virtual SsaoFrameStats GetAmbientOcclusionStats() const { return {}; }

    void registerFramebufferRecreateCallback(RenderCallback callback)
    {
        m_FramebufferRecreateCallbacks.push_back(std::move(callback));
    }

    void clearFramebufferRecreateCallbacks() { m_FramebufferRecreateCallbacks.clear(); }

    // Invoked when SubmitDrawLists bails before post-UI callbacks (swapchain not ready, etc.).
    void registerSkippedFrameCallback(RenderCallback callback)
    {
        m_SkippedFrameCallbacks.push_back(std::move(callback));
    }

    void clearSkippedFrameCallbacks() { m_SkippedFrameCallbacks.clear(); }

    void notifySkippedFrameRender() const;

    const std::vector<RenderCallback>& getFramebufferRecreateCallbacks() const
    {
        return m_FramebufferRecreateCallbacks;
    }

    // 获取 render resource（供 Editor 创建 UI Pass 使用）
    virtual std::shared_ptr<RenderResourceBase> GetRenderResource() const { return m_RenderResource; }

    RenderPassBase* GetMainCameraPass() const { return m_MainCameraPass.get(); }

protected:
    RHI* m_Rhi;

    // Render resource the pipeline was initialized with. Lives on the base so the
    // active render-path module (friend) can read it (e.g. SubmitDrawLists fallback)
    // and GetRenderResource() can return it for the editor UI pass.
    std::shared_ptr<RenderResourceBase> m_RenderResource;

    bool m_IsShowAxis {false};
    std::array<bool, 2> m_IsShowSkybox {true, true};
    size_t m_SelectedAxis {3};

    std::shared_ptr<RenderPassBase> m_DirectionalLightPass;
    std::shared_ptr<RenderPassBase> m_PointLightShadowPass;
    std::shared_ptr<RenderPassBase> m_MainCameraPass;
    std::shared_ptr<RenderPassBase> m_LumenPass;
    std::shared_ptr<RenderPassBase> m_NanitePass;
    std::shared_ptr<RenderPassBase> m_ColorGradingPass;
    std::shared_ptr<RenderPassBase> m_FxaaPass;
    std::shared_ptr<RenderPassBase> m_BloomPass;
    std::shared_ptr<RenderPassBase> m_TaaPass;
    std::shared_ptr<RenderPassBase> m_ToneMappingPass;
    std::shared_ptr<RenderPassBase> m_UiPass;
    std::shared_ptr<RenderPassBase> m_CombineUiPass;
    std::shared_ptr<RenderPassBase> m_PickPass;
    std::shared_ptr<RenderPassBase> m_ParticlePass;

    // UI 渲染后的回调列表
    std::vector<RenderCallback> m_PostUiRenderCallbacks;

    // Swapchain / main-camera framebuffer recreate (e.g. ImGui DX12 device objects).
    std::vector<RenderCallback> m_FramebufferRecreateCallbacks;

    // Editor ImGui: release game-thread wait when the RHI frame is skipped.
    std::vector<RenderCallback> m_SkippedFrameCallbacks;
};