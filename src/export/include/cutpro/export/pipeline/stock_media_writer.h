#pragma once

#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/result.h>

#include <filesystem>
#include <functional>
#include <stop_token>

namespace cutpro::export_engine {

// "<folder>/<id>_<shape>.mp4" or ".jpg"
[[nodiscard]] std::filesystem::path stockFilePath(const std::filesystem::path& folder,
                                                  const core::StockItem& item,
                                                  core::StockShape shape);

// Draws a stock picture or clip and saves it as JPEG or as H.264 in MP4. The file appears only when
// it is complete; stopping leaves nothing behind. Runs for some seconds, so not on the UI thread.
[[nodiscard]] core::Result<void> writeStockFile(const core::StockItem& item,
                                                core::StockSize size,
                                                const std::filesystem::path& path,
                                                const std::function<void(double)>& progress = {},
                                                std::stop_token stop = {});

} // namespace cutpro::export_engine
