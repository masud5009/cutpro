#pragma once

#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/result.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <cstdint>
#include <memory>

namespace cutpro::render {

// Draws the scenes of the stock library on the GPU, offscreen and in any size. A shader is loaded
// when the first scene that needs it is drawn. Use from one thread at a time.
class StockRenderer {
public:
    StockRenderer(RhiContext& context, TexturePool& pool);
    ~StockRenderer();

    StockRenderer(const StockRenderer&) = delete;
    StockRenderer& operator=(const StockRenderer&) = delete;

    // `phase` is the position in the loop; whole numbers show the same frame. Opaque RGBA.
    [[nodiscard]] core::Result<ReadbackRgbaFrame> render(const core::StockItem& item,
                                                         std::uint32_t width,
                                                         std::uint32_t height,
                                                         double phase);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::render
