#include <cutpro/render/rhi/readback_helper.h>

#include <cstring>

namespace cutpro::render {

core::Result<ReadbackRgbaFrame> ReadbackHelper::readbackTexture(QRhi* rhi, QRhiTexture* texture) {
    if (rhi == nullptr || texture == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument, "QRhi or source texture is null");
    }

    const QSize sz = texture->pixelSize();
    if (sz.width() <= 0 || sz.height() <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Source texture has empty dimensions");
    }

    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess || cb == nullptr) {
        return core::Err(core::ErrorCode::InvalidState,
                         "QRhi::beginOffscreenFrame failed during texture readback");
    }

    QRhiReadbackResult rbResult;
    bool completed = false;
    rbResult.completed = [&completed]() { completed = true; };

    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
    batch->readBackTexture(QRhiReadbackDescription(texture), &rbResult);
    cb->resourceUpdate(batch);

    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
        return core::Err(core::ErrorCode::InvalidState,
                         "QRhi::endOffscreenFrame failed during texture readback");
    }
    if (!completed) {
        (void)rhi->finish();
    }

    const auto outW = static_cast<std::uint32_t>(rbResult.pixelSize.width());
    const auto outH = static_cast<std::uint32_t>(rbResult.pixelSize.height());
    const std::size_t tightRowBytes = static_cast<std::size_t>(outW) * 4U;
    const auto totalRawBytes = static_cast<std::size_t>(rbResult.data.size());

    if (!completed || outW == 0 || outH == 0 || totalRawBytes < tightRowBytes * outH) {
        return core::Err(core::ErrorCode::InvalidState,
                         "GPU texture readback returned incomplete pixel payload");
    }

    const std::size_t srcRowPitch = totalRawBytes / outH;
    const bool flipVertically = rhi->isYUpInFramebuffer();
    const bool swizzleBgra = (rbResult.format == QRhiTexture::BGRA8);

    ReadbackRgbaFrame out;
    out.width = outW;
    out.height = outH;
    out.strideBytes = static_cast<std::uint32_t>(tightRowBytes);
    out.pixels.resize(tightRowBytes * outH);

    const auto* rawSrc = reinterpret_cast<const std::uint8_t*>(rbResult.data.constData());
    for (std::uint32_t y = 0; y < outH; ++y) {
        const std::uint32_t srcY = flipVertically ? (outH - 1U - y) : y;
        const std::uint8_t* srcRow = rawSrc + static_cast<std::size_t>(srcY) * srcRowPitch;
        std::uint8_t* dstRow = out.pixels.data() + static_cast<std::size_t>(y) * tightRowBytes;

        if (!swizzleBgra) {
            std::memcpy(dstRow, srcRow, tightRowBytes);
        } else {
            for (std::uint32_t x = 0; x < outW; ++x) {
                dstRow[x * 4U + 0] = srcRow[x * 4U + 2];
                dstRow[x * 4U + 1] = srcRow[x * 4U + 1];
                dstRow[x * 4U + 2] = srcRow[x * 4U + 0];
                dstRow[x * 4U + 3] = srcRow[x * 4U + 3];
            }
        }
    }

    return out;
}

} // namespace cutpro::render
