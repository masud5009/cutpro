#pragma once

#include <cutpro/core/result.h>
#include <cutpro/render/graph/render_types.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <memory>
#include <vector>

namespace cutpro::render {

// Multi-layer GPU video compositor backed by `QRhi` and `TexturePool`.
// - Uploads `NV12` (`R8` + `RG8`) and `P010LE` (`R16` + `RG16`, with automatic 8-bit `NV12`
//   fallback if 16-bit UNORM textures are unsupported on a device) into recycled `PooledTexture`s.
// - Applies `ColorSpace`-aware YUV->RGB conversion (`BT.601`, `BT.709`, `BT.2020`, `Limited`/`Full`),
//   source orientation (`0`/`90`/`180`/`270`), normalized `Transform2D`, crop masking, and
//   premultiplied-alpha blending (`One`, `OneMinusSrcAlpha`).
// - Can record onto any external `QRhiCommandBuffer*` / `QRhiRenderTarget*` (for `QQuickRhiItem`
//   in Step 1.9) OR execute standalone headless offscreen renders & CPU readbacks (for Step 1.8
//   exports and automated `GoogleTest` pixel verification).
class Compositor {
public:
    Compositor(RhiContext& rhiContext, TexturePool& texturePool);
    ~Compositor();

    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    // Records the composite render pass onto an active `QRhiCommandBuffer*` and `target`.
    // Appends any per-layer plane `PooledTexture`s into `outTransientTextures` so the caller keeps
    // them alive until `endFrame` / `endOffscreenFrame` completes.
    [[nodiscard]] core::Result<void> recordCompositePass(
        QRhiCommandBuffer* cb,
        QRhiRenderTarget* target,
        QRhiRenderPassDescriptor* targetPassDesc,
        const RenderFrameDescriptor& desc,
        std::vector<PooledTexture>& outTransientTextures);

    // Records a Dual-Up (`OUT | IN`) side-by-side Trim Monitor pass onto the exact same `QRhi*`
    // command buffer & render target (reusing `TexturePool` intermediate `RGBA8` targets).
    [[nodiscard]] core::Result<void> recordDualCompositePass(
        QRhiCommandBuffer* cb,
        QRhiRenderTarget* target,
        QRhiRenderPassDescriptor* targetPassDesc,
        const DualRenderFrameDescriptor& dualDesc,
        std::vector<PooledTexture>& outTransientTextures);

    // Renders `desc` offscreen into a pooled `RGBA8` texture (`RenderTarget | UsedAsTransferSource`).
    [[nodiscard]] core::Result<PooledTexture> renderOffscreen(const RenderFrameDescriptor& desc);

    // Convenience helper rendering `desc` offscreen and reading back top-down `RGBA8` pixels.
    [[nodiscard]] core::Result<ReadbackRgbaFrame> renderToRgba8(const RenderFrameDescriptor& desc);

    // Headless helper rendering a Dual-Up (`OUT | IN`) frame offscreen and reading back `RGBA8`.
    [[nodiscard]] core::Result<ReadbackRgbaFrame> renderDualToRgba8(
        const DualRenderFrameDescriptor& dualDesc);

    [[nodiscard]] bool usesNativeP010Textures() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::render
