#include <cutpro/ai/segmentation/matting_backend.h>

#pragma warning(push, 0)
#include <onnxruntime_cxx_api.h>
#pragma warning(pop)

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::array<float, 3> sampleNv12OrP010NormalizedRgb(
    const media::VideoFrame& vf,
    float u01,
    float v01) noexcept {
    const float fx = std::clamp(u01, 0.0f, 1.0f) * static_cast<float>(vf.width - 1U);
    const float fy = std::clamp(v01, 0.0f, 1.0f) * static_cast<float>(vf.height - 1U);
    const auto x = static_cast<std::uint32_t>(std::lround(fx));
    const auto y = static_cast<std::uint32_t>(std::lround(fy));
    const std::uint32_t uvX = std::min(x / 2U, (vf.width / 2U) - 1U);
    const std::uint32_t uvY = std::min(y / 2U, (vf.height / 2U) - 1U);

    float yNorm = 0.0f;
    float cbNorm = 0.0f;
    float crNorm = 0.0f;
    const bool fullRange = (vf.colorSpace.range == core::ColorRange::Full);

    if (vf.format == media::VideoPixelFormat::P010LE) {
        const auto* rowY = reinterpret_cast<const std::uint16_t*>(
            vf.planeY.data() + static_cast<std::size_t>(y) * vf.strideY);
        const auto* rowUV = reinterpret_cast<const std::uint16_t*>(
            vf.planeUV.data() + static_cast<std::size_t>(uvY) * vf.strideUV);
        const float y16 = static_cast<float>(rowY[x]);
        const float u16 = static_cast<float>(rowUV[uvX * 2U + 0]);
        const float v16 = static_cast<float>(rowUV[uvX * 2U + 1]);
        if (fullRange) {
            yNorm = std::clamp(y16 / 65472.0f, 0.0f, 1.0f);
            cbNorm = (u16 - 32768.0f) / 65472.0f;
            crNorm = (v16 - 32768.0f) / 65472.0f;
        } else {
            yNorm = std::clamp((y16 - 4096.0f) / 56064.0f, 0.0f, 1.0f);
            cbNorm = (u16 - 32768.0f) / 57344.0f;
            crNorm = (v16 - 32768.0f) / 57344.0f;
        }
    } else {
        const float rawY = static_cast<float>(
            vf.planeY[static_cast<std::size_t>(y) * vf.strideY + x]);
        const std::size_t uvOff =
            static_cast<std::size_t>(uvY) * vf.strideUV + static_cast<std::size_t>(uvX) * 2U;
        const float rawU = static_cast<float>(vf.planeUV[uvOff + 0]);
        const float rawV = static_cast<float>(vf.planeUV[uvOff + 1]);
        if (fullRange) {
            yNorm = std::clamp(rawY / 255.0f, 0.0f, 1.0f);
            cbNorm = (rawU - 128.0f) / 255.0f;
            crNorm = (rawV - 128.0f) / 255.0f;
        } else {
            yNorm = std::clamp((rawY - 16.0f) / 219.0f, 0.0f, 1.0f);
            cbNorm = (rawU - 128.0f) / 224.0f;
            crNorm = (rawV - 128.0f) / 224.0f;
        }
    }

    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    if (vf.colorSpace.matrix == core::MatrixCoefficients::BT601) {
        r = yNorm + 1.402f * crNorm;
        g = yNorm - 0.344136f * cbNorm - 0.714136f * crNorm;
        b = yNorm + 1.772f * cbNorm;
    } else if (vf.colorSpace.matrix == core::MatrixCoefficients::BT2020NCL) {
        r = yNorm + 1.4746f * crNorm;
        g = yNorm - 0.164553f * cbNorm - 0.571353f * crNorm;
        b = yNorm + 1.8814f * cbNorm;
    } else {
        r = yNorm + 1.5748f * crNorm;
        g = yNorm - 0.187324f * cbNorm - 0.468124f * crNorm;
        b = yNorm + 1.8556f * cbNorm;
    }

    return {
        std::clamp(r, 0.0f, 1.0f),
        std::clamp(g, 0.0f, 1.0f),
        std::clamp(b, 0.0f, 1.0f),
    };
}

void bilinearResizeFloatMatteToR8(const float* srcAlpha,
                                  std::uint32_t srcW,
                                  std::uint32_t srcH,
                                  std::uint32_t srcChannelStride,
                                  bool srcIsPlanar,
                                  std::size_t srcNumChannels,
                                  std::size_t targetChannelIdx,
                                  std::uint8_t* dstR8,
                                  std::uint32_t dstW,
                                  std::uint32_t dstH) noexcept {
    auto readAlpha = [&](std::uint32_t x, std::uint32_t y) noexcept -> float {
        const std::size_t idx = static_cast<std::size_t>(y) * srcW + x;
        float v = 0.0f;
        if (srcIsPlanar) {
            v = srcAlpha[targetChannelIdx * srcChannelStride + idx];
        } else {
            v = srcAlpha[idx * srcNumChannels + targetChannelIdx];
        }
        return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
    };

    if (srcW == dstW && srcH == dstH) {
        for (std::uint32_t y = 0; y < dstH; ++y) {
            for (std::uint32_t x = 0; x < dstW; ++x) {
                const float a = readAlpha(x, y);
                dstR8[static_cast<std::size_t>(y) * dstW + x] =
                    static_cast<std::uint8_t>(std::lround(a * 255.0f));
            }
        }
        return;
    }

    for (std::uint32_t dy = 0; dy < dstH; ++dy) {
        const float v = (dstH > 1U)
                            ? (static_cast<float>(dy) / static_cast<float>(dstH - 1U)) *
                                  static_cast<float>(srcH - 1U)
                            : 0.0f;
        const auto y0 = static_cast<std::uint32_t>(std::floor(v));
        const std::uint32_t y1 = std::min(srcH - 1U, y0 + 1U);
        const float wy = v - static_cast<float>(y0);

        for (std::uint32_t dx = 0; dx < dstW; ++dx) {
            const float u = (dstW > 1U)
                                ? (static_cast<float>(dx) / static_cast<float>(dstW - 1U)) *
                                      static_cast<float>(srcW - 1U)
                                : 0.0f;
            const auto x0 = static_cast<std::uint32_t>(std::floor(u));
            const std::uint32_t x1 = std::min(srcW - 1U, x0 + 1U);
            const float wx = u - static_cast<float>(x0);

            const float a00 = readAlpha(x0, y0);
            const float a10 = readAlpha(x1, y0);
            const float a01 = readAlpha(x0, y1);
            const float a11 = readAlpha(x1, y1);
            const float top = a00 + (a10 - a00) * wx;
            const float bot = a01 + (a11 - a01) * wx;
            const float blended = std::clamp(top + (bot - top) * wy, 0.0f, 1.0f);

            dstR8[static_cast<std::size_t>(dy) * dstW + dx] =
                static_cast<std::uint8_t>(std::lround(blended * 255.0f));
        }
    }
}

} // namespace

core::Result<MattingSessionStats> OnnxMattingBackend::processStream(
    const std::filesystem::path& modelPath,
    ExecutionProviderPreference providerPref,
    EphemeralModelManager& modelManager,
    const NextFramePullFn& pullNextFrame,
    const MatteProducedFn& onMatteProduced,
    std::uint32_t maxMatteHeight,
    std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Matting cancelled before model load");
    }

    // Ephemeral RAII load: `sessionLease` destroys `Ort::Session` immediately when `processStream` exits!
    auto sessionLeaseRes =
        OnnxSessionFactory::acquireSession(modelPath, providerPref, modelManager);
    if (!sessionLeaseRes) {
        return core::Err(sessionLeaseRes.error().code, sessionLeaseRes.error().message);
    }
    OnnxSessionLease sessionLease = std::move(sessionLeaseRes.value());

    MattingSessionStats stats;
    stats.activeProvider = sessionLease->activeProvider;
    stats.fellBackToCpu = sessionLease->fellBackToCpu;

    auto runWithSession = [&](OnnxSessionInstance& inst) -> core::Result<void> {
        Ort::Session& sess = *inst.session;
        Ort::AllocatorWithDefaultOptions allocator;

        const std::size_t inputCount = sess.GetInputCount();
        const std::size_t outputCount = sess.GetOutputCount();
        if (inputCount == 0 || outputCount == 0) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "ONNX matting model has zero inputs or outputs");
        }

        auto inputNameAlloc = sess.GetInputNameAllocated(0, allocator);
        const char* inputNamePtr = inputNameAlloc.get();

        std::vector<Ort::AllocatedStringPtr> outputNameAllocs;
        std::vector<const char*> outputNamePtrs;
        outputNameAllocs.reserve(outputCount);
        outputNamePtrs.reserve(outputCount);
        for (std::size_t i = 0; i < outputCount; ++i) {
            outputNameAllocs.push_back(sess.GetOutputNameAllocated(i, allocator));
            outputNamePtrs.push_back(outputNameAllocs.back().get());
        }

        const Ort::TypeInfo inTypeInfo = sess.GetInputTypeInfo(0);
        const auto inTensorInfo = inTypeInfo.GetTensorTypeAndShapeInfo();
        const std::vector<std::int64_t> modelInShape = inTensorInfo.GetShape();
        if (modelInShape.size() != 4) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "ONNX matting model input must be a 4D tensor ([1,3,H,W] or [1,H,W,3])");
        }

        const bool isNhwc = (modelInShape[3] == 3 && modelInShape[1] != 3);
        const std::int64_t fixedModelH = isNhwc ? modelInShape[1] : modelInShape[2];
        const std::int64_t fixedModelW = isNhwc ? modelInShape[2] : modelInShape[3];

        Ort::MemoryInfo cpuMemInfo =
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        std::vector<float> inputBuffer;

        std::size_t frameIdx = 0;
        while (!stopToken.stop_requested()) {
            auto nextRes = pullNextFrame(stopToken);
            if (!nextRes) {
                return core::Err(nextRes.error().code, nextRes.error().message);
            }
            const std::shared_ptr<const media::VideoFrame>& vf = nextRes.value();
            if (!vf) {
                break; // End of stream!
            }

            // Compute bounded output `R8` matte dimensions (never upscaling above `maxMatteHeight`)
            const std::uint32_t safeCapH = std::max<std::uint32_t>(16U, maxMatteHeight);
            std::uint32_t outMatteW = vf->width;
            std::uint32_t outMatteH = vf->height;
            if (outMatteH > safeCapH) {
                const double scale = static_cast<double>(safeCapH) / static_cast<double>(outMatteH);
                outMatteH = (safeCapH + 1U) & ~1U;
                outMatteW = std::max<std::uint32_t>(
                    2U, (static_cast<std::uint32_t>(std::lround(vf->width * scale)) + 1U) & ~1U);
            }

            // Resolve dynamic `-1` input dims cleanly (cap at 512px for low-spec speed!)
            const std::uint32_t inH =
                (fixedModelH > 0)
                    ? static_cast<std::uint32_t>(fixedModelH)
                    : std::min<std::uint32_t>(512U, std::max<std::uint32_t>(16U, outMatteH));
            const std::uint32_t inW =
                (fixedModelW > 0)
                    ? static_cast<std::uint32_t>(fixedModelW)
                    : std::min<std::uint32_t>(512U, std::max<std::uint32_t>(16U, outMatteW));

            const std::size_t planeElems = static_cast<std::size_t>(inW) * inH;
            inputBuffer.resize(planeElems * 3U);

            for (std::uint32_t y = 0; y < inH; ++y) {
                const float v01 = (inH > 1U)
                                      ? (static_cast<float>(y) / static_cast<float>(inH - 1U))
                                      : 0.0f;
                for (std::uint32_t x = 0; x < inW; ++x) {
                    const float u01 = (inW > 1U)
                                          ? (static_cast<float>(x) / static_cast<float>(inW - 1U))
                                          : 0.0f;
                    const auto rgb = sampleNv12OrP010NormalizedRgb(*vf, u01, v01);
                    const std::size_t pxIdx = static_cast<std::size_t>(y) * inW + x;
                    if (isNhwc) {
                        inputBuffer[pxIdx * 3U + 0] = rgb[0];
                        inputBuffer[pxIdx * 3U + 1] = rgb[1];
                        inputBuffer[pxIdx * 3U + 2] = rgb[2];
                    } else {
                        inputBuffer[0 * planeElems + pxIdx] = rgb[0];
                        inputBuffer[1 * planeElems + pxIdx] = rgb[1];
                        inputBuffer[2 * planeElems + pxIdx] = rgb[2];
                    }
                }
            }

            const std::array<std::int64_t, 4> concreteShape =
                isNhwc ? std::array<std::int64_t, 4>{1, inH, inW, 3}
                       : std::array<std::int64_t, 4>{1, 3, inH, inW};

            Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
                cpuMemInfo,
                inputBuffer.data(),
                inputBuffer.size(),
                concreteShape.data(),
                concreteShape.size());

            std::vector<Ort::Value> outputs = sess.Run(Ort::RunOptions{nullptr},
                                                       &inputNamePtr,
                                                       &inputTensor,
                                                       1,
                                                       outputNamePtrs.data(),
                                                       outputNamePtrs.size());
            if (outputs.empty() || !outputs[0].IsTensor()) {
                return core::Err(core::ErrorCode::DecodeError,
                                 "ONNX matting model returned no output tensor");
            }

            const Ort::Value& alphaOut = outputs[0];
            const std::vector<std::int64_t> outShape =
                alphaOut.GetTensorTypeAndShapeInfo().GetShape();
            const float* outData = alphaOut.GetTensorData<float>();

            std::uint32_t tenW = inW;
            std::uint32_t tenH = inH;
            bool outPlanar = true;
            std::size_t outChannels = 1;
            std::size_t fgChanIdx = 0;

            if (outShape.size() == 4) {
                if (outShape[1] == 1 || outShape[1] == 2) {
                    outPlanar = true;
                    outChannels = static_cast<std::size_t>(outShape[1]);
                    fgChanIdx = (outChannels == 2) ? 1U : 0U;
                    tenH = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[2]));
                    tenW = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[3]));
                } else {
                    outPlanar = false;
                    tenH = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[1]));
                    tenW = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[2]));
                    outChannels = static_cast<std::size_t>(std::max<std::int64_t>(1, outShape[3]));
                    fgChanIdx = (outChannels == 2) ? 1U : 0U;
                }
            } else if (outShape.size() == 3) {
                tenH = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[1]));
                tenW = static_cast<std::uint32_t>(std::max<std::int64_t>(1, outShape[2]));
            }

            auto matte = std::make_shared<AlphaMatteFrame>();
            matte->width = outMatteW;
            matte->height = outMatteH;
            matte->strideBytes = outMatteW;
            matte->pts = vf->pts;
            matte->duration = vf->duration;
            matte->r8Pixels.resize(static_cast<std::size_t>(outMatteW) * outMatteH);

            bilinearResizeFloatMatteToR8(outData,
                                         tenW,
                                         tenH,
                                         tenW * tenH,
                                         outPlanar,
                                         outChannels,
                                         fgChanIdx,
                                         matte->r8Pixels.data(),
                                         outMatteW,
                                         outMatteH);

            ++stats.framesProcessed;
            if (!onMatteProduced(std::move(matte), frameIdx++)) {
                return core::Err(core::ErrorCode::Cancelled, "Matting stopped by consumer");
            }
        }

        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Matting cancelled");
        }
        return core::Result<void>::ok();
    };

    try {
        const auto runRes = runWithSession(*sessionLease.get());
        if (!runRes) {
            return core::Err(runRes.error().code, runRes.error().message);
        }
    } catch (const Ort::Exception& ex) {
        // Runtime DirectML execution failure -> release GPU session and transparently retry on CPU!
        if (sessionLease->activeProvider == "DirectML" &&
            providerPref == ExecutionProviderPreference::Auto && stats.framesProcessed == 0) {
            sessionLease.reset();
            auto cpuLeaseRes = OnnxSessionFactory::acquireSession(
                modelPath, ExecutionProviderPreference::ForceCpu, modelManager);
            if (!cpuLeaseRes) {
                return core::Err(cpuLeaseRes.error().code, cpuLeaseRes.error().message);
            }
            sessionLease = std::move(cpuLeaseRes.value());
            stats.activeProvider = "CPU";
            stats.fellBackToCpu = true;
            try {
                const auto retryRes = runWithSession(*sessionLease.get());
                if (!retryRes) {
                    return core::Err(retryRes.error().code, retryRes.error().message);
                }
                return stats;
            } catch (const Ort::Exception& cpuEx) {
                return core::Err(core::ErrorCode::DecodeError,
                                 std::string("ONNX CPU fallback execution failed: ") +
                                     cpuEx.what());
            }
        }
        return core::Err(core::ErrorCode::DecodeError,
                         std::string("ONNX Runtime inference failed: ") + ex.what());
    }

    return stats;
}

} // namespace cutpro::ai
