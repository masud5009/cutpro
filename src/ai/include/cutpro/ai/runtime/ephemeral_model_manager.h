#pragma once

#include <cutpro/core/result.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct whisper_context;

namespace cutpro::ai {

struct WhisperModelPreset {
    std::string id;            // e.g. "tiny-q5_1", "base-q5_1", "small-q5_1"
    std::string displayName;   // Human-friendly studio label
    std::string fileName;      // Expected GGML `.bin` file name
    std::uint64_t estimatedBytes = 0;
    bool multilingual = true;
};

// Ephemeral on-demand AI model residency manager (`AGENTS.md` Section 1).
// Guarantees zero idle AI RAM footprint on 8–16 GB laptops: model contexts (`whisper_context*`
// and future ONNX sessions) are loaded ONLY inside an RAII `ModelLease<T>` for an active
// background job and unloaded immediately when the lease leaves scope (on success, error, or
// cancellation).
class EphemeralModelManager {
public:
    template <typename HandleT>
    class ModelLease {
    public:
        ModelLease() noexcept = default;

        ModelLease(HandleT* rawHandle,
                   std::uint64_t trackedBytes,
                   EphemeralModelManager* owner,
                   std::function<void(HandleT*)> deleter) noexcept
            : handle_(rawHandle),
              trackedBytes_(trackedBytes),
              owner_(owner),
              deleter_(std::move(deleter)) {}

        ~ModelLease() { reset(); }

        ModelLease(const ModelLease&) = delete;
        ModelLease& operator=(const ModelLease&) = delete;

        ModelLease(ModelLease&& other) noexcept
            : handle_(std::exchange(other.handle_, nullptr)),
              trackedBytes_(std::exchange(other.trackedBytes_, 0)),
              owner_(std::exchange(other.owner_, nullptr)),
              deleter_(std::move(other.deleter_)) {}

        ModelLease& operator=(ModelLease&& other) noexcept {
            if (this != &other) {
                reset();
                handle_ = std::exchange(other.handle_, nullptr);
                trackedBytes_ = std::exchange(other.trackedBytes_, 0);
                owner_ = std::exchange(other.owner_, nullptr);
                deleter_ = std::move(other.deleter_);
            }
            return *this;
        }

        void reset() noexcept {
            if (handle_ != nullptr) {
                HandleT* toFree = std::exchange(handle_, nullptr);
                if (deleter_) {
                    deleter_(toFree);
                }
                if (owner_ != nullptr) {
                    owner_->onLeaseReleased(trackedBytes_);
                    owner_ = nullptr;
                }
                trackedBytes_ = 0;
            }
        }

        [[nodiscard]] HandleT* get() const noexcept { return handle_; }
        [[nodiscard]] HandleT* operator->() const noexcept { return handle_; }
        [[nodiscard]] explicit operator bool() const noexcept { return handle_ != nullptr; }
        [[nodiscard]] std::uint64_t trackedBytes() const noexcept { return trackedBytes_; }

    private:
        HandleT* handle_ = nullptr;
        std::uint64_t trackedBytes_ = 0;
        EphemeralModelManager* owner_ = nullptr;
        std::function<void(HandleT*)> deleter_;
    };

    using WhisperContextLease = ModelLease<whisper_context>;

    explicit EphemeralModelManager(std::filesystem::path modelsRootDir = {});

    [[nodiscard]] static const std::vector<WhisperModelPreset>& builtInWhisperPresets();
    [[nodiscard]] static const WhisperModelPreset* findWhisperPreset(std::string_view presetId) noexcept;
    [[nodiscard]] static std::filesystem::path defaultWhisperModelsDirectory(
        const std::filesystem::path& appDataRoot = {});

    [[nodiscard]] const std::filesystem::path& whisperModelsDirectory() const noexcept {
        return whisperModelsDir_;
    }
    void setWhisperModelsDirectory(std::filesystem::path dir);

    [[nodiscard]] std::filesystem::path resolveWhisperModelPath(
        std::string_view presetIdOrFileName,
        const std::filesystem::path& customOverridePath = {}) const;

    [[nodiscard]] bool isWhisperModelAvailableOnDisk(
        std::string_view presetIdOrFileName,
        const std::filesystem::path& customOverridePath = {}) const;

    // Loads a `whisper_context*` from `modelPath` (CPU + quantized GGML) wrapped in an RAII lease
    // that calls `whisper_free` immediately when destroyed.
    [[nodiscard]] core::Result<WhisperContextLease> acquireWhisperContext(
        const std::filesystem::path& modelPath,
        bool useGpuIfSupported = false);

    // Generic RAII lease helper for mock backends & future ONNX sessions.
    template <typename HandleT, typename LoaderFn, typename DeleterFn>
    [[nodiscard]] core::Result<ModelLease<HandleT>> acquireCustomModel(
        std::uint64_t trackedBytes,
        LoaderFn&& loaderFn,
        DeleterFn&& deleterFn) {
        core::Result<HandleT*> loaded = loaderFn();
        if (!loaded) {
            return core::Err(loaded.error().code, loaded.error().message);
        }
        if (loaded.value() == nullptr) {
            return core::Err(core::ErrorCode::InternalError, "Model loader returned null handle");
        }
        const std::uint64_t safeBytes = std::max<std::uint64_t>(1, trackedBytes);
        onLeaseAcquired(safeBytes);
        return ModelLease<HandleT>(
            loaded.value(), safeBytes, this, std::forward<DeleterFn>(deleterFn));
    }

    [[nodiscard]] bool isLoaded() const noexcept {
        return activeLeases_.load(std::memory_order_acquire) > 0;
    }
    [[nodiscard]] std::uint32_t activeLeaseCount() const noexcept {
        return activeLeases_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t loadedBytes() const noexcept {
        return loadedBytes_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t peakLoadedBytes() const noexcept {
        return peakLoadedBytes_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t totalLoadsCompleted() const noexcept {
        return totalLoads_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t totalUnloadsCompleted() const noexcept {
        return totalUnloads_.load(std::memory_order_acquire);
    }

    // Queries `whisper_print_system_info()` build capabilities string (CPU SIMD / threads / backends).
    [[nodiscard]] static std::string whisperSystemInfo();

private:
    void onLeaseAcquired(std::uint64_t bytes) noexcept;
    void onLeaseReleased(std::uint64_t bytes) noexcept;

    std::filesystem::path whisperModelsDir_;
    std::atomic<std::uint32_t> activeLeases_{0};
    std::atomic<std::uint64_t> loadedBytes_{0};
    std::atomic<std::uint64_t> peakLoadedBytes_{0};
    std::atomic<std::uint64_t> totalLoads_{0};
    std::atomic<std::uint64_t> totalUnloads_{0};
};

} // namespace cutpro::ai
