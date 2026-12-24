#include <cutpro/render/stock/stock_renderer.h>

#include <cutpro/render/rhi/rhi_headers.h>

#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace cutpro::render {

namespace {

constexpr std::array<const char*, 4> kFragments{
    ":/cutpro/shaders/stock/stock_nature.frag.qsb",
    ":/cutpro/shaders/stock/stock_abstract.frag.qsb",
    ":/cutpro/shaders/stock/stock_light.frag.qsb",
    ":/cutpro/shaders/stock/stock_texture.frag.qsb",
};

struct Uniforms { // Matches `StockUniforms` in the shaders
    float clipSpaceCorr[16];
    float view[4];
    float params[4];
    float color[4][4];
};

} // namespace

struct StockRenderer::Impl {
    Impl(RhiContext& c, TexturePool& p) : context(c), pool(p) {}

    [[nodiscard]] core::Result<void> prepare(std::size_t shader) {
        QRhi* rhi = context.rhi();
        if (rhi == nullptr) {
            return core::Err(core::ErrorCode::InvalidState, "QRhi context is null");
        }
        if (!uniforms) {
            uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Uniforms)));
            bindings.reset(rhi->newShaderResourceBindings());
            bindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(
                0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, uniforms.get())});
            if (!uniforms->create() || !bindings->create()) {
                uniforms.reset();
                return core::Err(core::ErrorCode::InvalidState, "Could not create the stock renderer's buffers");
            }
        }
        if (pipelines[shader]) {
            return core::Result<void>::ok();
        }
        const auto vertex = loadEmbeddedShader(":/cutpro/shaders/stock/stock_quad.vert.qsb");
        if (!vertex) return core::Err(vertex.error().code, vertex.error().message);
        const auto fragment = loadEmbeddedShader(kFragments[shader]);
        if (!fragment) return core::Err(fragment.error().code, fragment.error().message);
        if (!passDescriptor) {
            // Every target has this format, so one descriptor fits them all
            std::unique_ptr<QRhiTexture> probe(rhi->newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1, QRhiTexture::RenderTarget));
            if (!probe->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Could not create a stock render target");
            }
            std::unique_ptr<QRhiTextureRenderTarget> target(
                rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(probe.get()))));
            passDescriptor.reset(target->newCompatibleRenderPassDescriptor());
        }
        std::unique_ptr<QRhiGraphicsPipeline> pipe(rhi->newGraphicsPipeline());
        pipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        pipe->setShaderStages({QRhiShaderStage(QRhiShaderStage::Vertex, vertex.value()),
                               QRhiShaderStage(QRhiShaderStage::Fragment, fragment.value())});
        pipe->setVertexInputLayout({});
        pipe->setShaderResourceBindings(bindings.get());
        pipe->setRenderPassDescriptor(passDescriptor.get());
        if (!pipe->create()) {
            return core::Err(core::ErrorCode::InvalidState, "Could not create a stock scene pipeline");
        }
        pipelines[shader] = std::move(pipe);
        return core::Result<void>::ok();
    }

    RhiContext& context;
    TexturePool& pool;
    std::unique_ptr<QRhiBuffer> uniforms;
    std::unique_ptr<QRhiShaderResourceBindings> bindings;
    std::unique_ptr<QRhiRenderPassDescriptor> passDescriptor;
    std::array<std::unique_ptr<QRhiGraphicsPipeline>, kFragments.size()> pipelines;
};

StockRenderer::StockRenderer(RhiContext& context, TexturePool& pool) : impl_(std::make_unique<Impl>(context, pool)) {
    ensureRenderShadersRegistered();
}

StockRenderer::~StockRenderer() = default;

core::Result<ReadbackRgbaFrame> StockRenderer::render(const core::StockItem& item,
                                                      std::uint32_t width,
                                                      std::uint32_t height,
                                                      double phase) {
    const auto shader = static_cast<std::size_t>(item.shader);
    if (width < 2 || height < 2 || width > 7680 || height > 7680 || shader >= kFragments.size() || !std::isfinite(phase)) {
        return core::Err(core::ErrorCode::InvalidArgument, "Unsupported size or scene for a stock picture");
    }
    if (const auto ready = impl_->prepare(shader); !ready) {
        return core::Err(ready.error().code, ready.error().message);
    }
    QRhi* rhi = impl_->context.rhi();
    auto texture = impl_->pool.acquire(width, height, QRhiTexture::RGBA8,
                                       QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource);
    if (!texture) {
        return core::Err(texture.error().code, texture.error().message);
    }
    std::unique_ptr<QRhiTextureRenderTarget> target(
        rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(texture->get()))));
    target->setRenderPassDescriptor(impl_->passDescriptor.get());
    if (!target->create()) {
        return core::Err(core::ErrorCode::InvalidState, "Could not create a stock render target");
    }

    Uniforms u{};
    std::memcpy(u.clipSpaceCorr, rhi->clipSpaceCorrMatrix().constData(), sizeof(u.clipSpaceCorr));
    u.view[0] = static_cast<float>(width);
    u.view[1] = static_cast<float>(height);
    u.view[2] = static_cast<float>(phase - std::floor(phase));
    u.view[3] = item.seed;
    u.params[0] = static_cast<float>(item.scene);
    u.params[1] = item.scale;
    u.params[2] = item.amount;
    u.params[3] = item.overlay ? 1.0f : 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t c = 0; c < 3; ++c) {
            u.color[i][c] = static_cast<float>((item.colors[i] >> (16U - 8U * c)) & 0xFFU) / 255.0f;
        }
        u.color[i][3] = 1.0f;
    }

    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess || cb == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Could not start drawing a stock picture");
    }
    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
    batch->updateDynamicBuffer(impl_->uniforms.get(), 0, sizeof(u), &u);
    cb->beginPass(target.get(), QColor(0, 0, 0), {1.0f, 0}, batch);
    cb->setGraphicsPipeline(impl_->pipelines[shader].get());
    cb->setViewport({0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)});
    cb->setShaderResources(impl_->bindings.get());
    cb->draw(4);
    cb->endPass();
    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
        return core::Err(core::ErrorCode::InvalidState, "Could not finish drawing a stock picture");
    }
    return ReadbackHelper::readbackTexture(rhi, texture->get());
}

} // namespace cutpro::render
