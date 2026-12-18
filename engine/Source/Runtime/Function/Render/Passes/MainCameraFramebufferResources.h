// DX-B1: RHI-only MainCamera RP1/RP2 attachments + framebuffers (backend agnostic).
// Vulkan MainCameraPass will eventually delegate here; DX12 uses this in DX-B1.

#pragma once

#include "Runtime/Function/Render/RenderPass.h"

#include <cstdint>
#include <vector>

class RHI;

struct MainCameraPassInitInfo : RenderPassInitInfo
{
    bool enable_fxaa {false};
};

class MainCameraFramebufferResources
{
public:
    bool Initialize(RHI* rhi, bool enable_fxaa);
    void Shutdown();

    // Swapchain resize: rebuild images + framebuffers (render passes are kept).
    void UpdateAfterFramebufferRecreate();

    // 当前这套 attachment / framebuffer 是按多大建的。
    const RHIExtent2D& GetExtent() const { return m_Extent; }

    // swapchain 尺寸和建的时候不一样就走一次 resize，返回是否真的重建了。
    //
    // Apple 上必须有这个自愈：**Initialize() 跑在 swapchain 就绪之前**，那时
    // `GetSwapchainInfo().extent` 还是 (0,0)，所有 attachment 都是 0x0 ——
    // `GetSceneColorView()` 于是恒 nullptr，全屏 blit 没有源图，屏幕永远是清屏色。
    // 以前只有窗口 resize 才触发重建，所以"第一次拿到真尺寸"这一步从来没人做。
    bool SyncExtent();

    // RP1 – Simplified: 3 independent render passes (no subpasses).
    // G-Buffer Pass: writes GBufferA, GBufferB, GBufferC, Depth.
    RHIRenderPass* getGBufferRenderPass() const { return m_GBufferRenderPass; }
    RHIFramebuffer* getGBufferFramebuffer() const { return m_GBufferFramebuffer; }

    // Deferred Lighting Pass: reads G-Buffer, writes BackupOdd (includes sky).
    RHIRenderPass* getDeferredLightingRenderPass() const { return m_DeferredLightingRenderPass; }
    RHIFramebuffer* getDeferredLightingFramebuffer() const { return m_DeferredLightingFramebuffer; }

    // Forward Lighting Pass: reads/writes BackupOdd (transparent objects).
    RHIRenderPass* getForwardLightingRenderPass() const { return m_ForwardLightingRenderPass; }
    RHIFramebuffer* getForwardLightingFramebuffer() const { return m_ForwardLightingFramebuffer; }

    // RP2 – UE-style: separate simple render passes (no subpasses).
    // HDR pass: for color_grading / fxaa (backup_odd/backup_even, R16G16B16A16_SFLOAT).
    // LDR pass: for combine_ui (swapchain, R8G8B8A8_UNORM).
    RHIRenderPass* getRp2HdrRenderPass() const { return m_Rp2HdrRenderPass; }
    RHIRenderPass* getRp2LdrRenderPass() const { return m_Rp2LdrRenderPass; }

    // RP2 framebuffers (one per post-process step).
    RHIFramebuffer* getRp2ColorGradingFramebuffer() const { return m_Rp2ColorGradingFramebuffer; }
    RHIFramebuffer* getRp2FxaaFramebuffer() const { return m_Rp2FxaaFramebuffer; }
    const std::vector<RHIFramebuffer*>& getRP2Framebuffers() const { return m_SwapchainFramebuffers; }

    // DLSS stage 2: motion-vector target (RGBA16F, RG holds the velocity).
    RHIRenderPass* getMotionVectorRenderPass() const { return m_MotionVectorRenderPass; }
    RHIFramebuffer* getMotionVectorFramebuffer() const { return m_MotionVectorFramebuffer; }
    RHIImage* getMotionVectorImage() const { return m_MotionVectorImage; }
    RHIImageView* getMotionVectorView() const { return m_MotionVectorView; }

    // DLSS stage 4: UAV-capable scaling output target (same format/size as the
    // swapchain so the upscaled result can be copied to the backbuffer). A DXGI
    // backbuffer cannot carry ALLOW_UNORDERED_ACCESS, hence this dedicated image.
    RHIImage* getDlssOutputImage() const { return m_DlssOutputImage; }
    RHIImageView* getDlssOutputView() const { return m_DlssOutputView; }

    const std::vector<RenderPass::FrameBufferAttachment>& getAttachments() const
    {
        return m_Framebuffer.attachments;
    }

    RHIImageView* getAttachmentView(uint32_t attachment_index) const;
    RHIImage* getAttachmentImage(uint32_t attachment_index) const;

private:
    void SetupAttachments();
    void SetupGBufferPass();
    void SetupDeferredLightingPass();
    void SetupForwardLightingPass();
    void SetupRenderPass2();  // RP2 remains unchanged (HDR/LDR passes).
    void SetupFramebuffers();
    void SetupMotionVectorPass();
    void SetupDlssOutputTarget();
    void DestroyAttachments();
    void DestroyFramebuffers();

    RHIRenderPass* m_MotionVectorRenderPass {nullptr};
    RHIFramebuffer* m_MotionVectorFramebuffer {nullptr};
    RHIImage* m_MotionVectorImage {nullptr};
    RHIImageView* m_MotionVectorView {nullptr};
    RHIImage* m_DlssOutputImage {nullptr};
    RHIImageView* m_DlssOutputView {nullptr};

    RHI* m_Rhi {nullptr};
    bool m_EnableFxaa {false};
    bool m_Initialized {false};

    // 这套 attachment / framebuffer 是按哪个尺寸建的（见 SyncExtent）。
    RHIExtent2D m_Extent {0, 0};

    // Color/post attachments (indices match render_pass.h _main_camera_pass_*).
    // Stores all attachment images/views for RP1 and RP2.
    RenderPass::Framebuffer m_Framebuffer;

    // RP1 – Simplified: 3 independent render passes (no subpasses).
    // G-Buffer Pass: writes GBufferA, GBufferB, GBufferC, Depth.
    RHIRenderPass* m_GBufferRenderPass {nullptr};
    RHIFramebuffer* m_GBufferFramebuffer {nullptr};

    // Deferred Lighting Pass: reads G-Buffer, writes BackupOdd (includes sky).
    RHIRenderPass* m_DeferredLightingRenderPass {nullptr};
    RHIFramebuffer* m_DeferredLightingFramebuffer {nullptr};

    // Forward Lighting Pass: reads/writes BackupOdd (transparent objects).
    RHIRenderPass* m_ForwardLightingRenderPass {nullptr};
    RHIFramebuffer* m_ForwardLightingFramebuffer {nullptr};

    // RP2 – UE-style: separate simple render passes (no subpasses).
    RHIRenderPass* m_Rp2HdrRenderPass {nullptr};  // For color_grading/fxaa (HDR format R16G16B16A16_SFLOAT)
    RHIRenderPass* m_Rp2LdrRenderPass {nullptr};  // For combine_ui (LDR/swapchain format)
    RHIFramebuffer* m_Rp2ColorGradingFramebuffer {nullptr};  // Writes backup_odd (or post_odd)
    RHIFramebuffer* m_Rp2FxaaFramebuffer {nullptr};          // Writes backup_even
    std::vector<RHIFramebuffer*> m_SwapchainFramebuffers;     // One per swapchain image (combine_ui writes to swapchain)
};
