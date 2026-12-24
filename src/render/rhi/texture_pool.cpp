#include <cutpro/render/rhi/texture_pool.h>

#include <algorithm>
#include <utility>

namespace cutpro::render {

struct PooledTexture::SharedPoolState {
    struct IdleNode {
        TextureBucketKey key;
        QRhiTexture* texture = nullptr;
        std::size_t byteSize = 0;
    };

    mutable std::mutex mutex;
    QRhi* rhi = nullptr;
    bool rhiAlive = false;

    std::size_t maxBytes = 0;  // Never more than this, also while a picture is drawn
    std::size_t keepBytes = 0; // Unused textures go when there is more than this
    std::size_t activeBytes = 0;
    std::size_t idleBytes = 0;
    std::size_t activeCount = 0;

    std::uint64_t allocations = 0;
    std::uint64_t reuseHits = 0;
    std::uint64_t evictions = 0;

    // Front = MRU idle texture, Back = LRU idle texture
    std::list<IdleNode> idleLru;
    std::unordered_map<TextureBucketKey,
                       std::list<std::list<IdleNode>::iterator>,
                       TextureBucketKeyHash>
        bucketIndex;

    explicit SharedPoolState(QRhi* inRhi, std::size_t inMaxBytes)
        : rhi(inRhi), rhiAlive(inRhi != nullptr), maxBytes(inMaxBytes), keepBytes(inMaxBytes) {
        if (rhi != nullptr) {
            rhi->addCleanupCallback(this, [this](QRhi*) {
                std::scoped_lock lock(mutex);
                destroyAllIdleLocked();
                rhi = nullptr;
                rhiAlive = false;
            });
        }
    }

    ~SharedPoolState() {
        std::scoped_lock lock(mutex);
        destroyAllIdleLocked();
        if (rhiAlive && rhi != nullptr) {
            rhi->removeCleanupCallback(this);
            rhi = nullptr;
            rhiAlive = false;
        }
    }

    void destroyAllIdleLocked() {
        for (auto& node : idleLru) {
            delete node.texture;
            node.texture = nullptr;
        }
        idleLru.clear();
        bucketIndex.clear();
        idleBytes = 0;
    }

    void evictIdleUntilFitsLocked(std::size_t neededBytes) {
        while (!idleLru.empty() && (activeBytes + idleBytes + neededBytes) > keepBytes) {
            IdleNode victim = idleLru.back();
            auto backIt = std::prev(idleLru.end());

            if (const auto bIt = bucketIndex.find(victim.key); bIt != bucketIndex.end()) {
                bIt->second.remove(backIt);
                if (bIt->second.empty()) {
                    bucketIndex.erase(bIt);
                }
            }
            idleLru.pop_back();
            idleBytes = (victim.byteSize <= idleBytes) ? (idleBytes - victim.byteSize) : 0;
            delete victim.texture;
            ++evictions;
        }
    }

    void returnTexture(QRhiTexture* tex, const TextureBucketKey& key, std::size_t bytes) {
        if (tex == nullptr) {
            return;
        }
        std::scoped_lock lock(mutex);
        activeBytes = (bytes <= activeBytes) ? (activeBytes - bytes) : 0;
        if (activeCount > 0) {
            --activeCount;
        }

        if (!rhiAlive || rhi == nullptr || bytes > keepBytes) {
            delete tex;
            if (rhiAlive && bytes > keepBytes) {
                ++evictions;
            }
            return;
        }

        evictIdleUntilFitsLocked(bytes);
        if ((activeBytes + idleBytes + bytes) > keepBytes) {
            delete tex;
            ++evictions;
            return;
        }

        idleLru.push_front(IdleNode{key, tex, bytes});
        bucketIndex[key].push_front(idleLru.begin());
        idleBytes += bytes;
    }
};

PooledTexture::PooledTexture(std::shared_ptr<SharedPoolState> state,
                             QRhiTexture* texture,
                             TextureBucketKey key,
                             std::size_t byteSize) noexcept
    : state_(std::move(state)), texture_(texture), key_(key), byteSize_(byteSize) {}

PooledTexture::~PooledTexture() {
    reset();
}

PooledTexture::PooledTexture(PooledTexture&& other) noexcept
    : state_(std::move(other.state_)),
      texture_(std::exchange(other.texture_, nullptr)),
      key_(other.key_),
      byteSize_(std::exchange(other.byteSize_, 0)) {}

PooledTexture& PooledTexture::operator=(PooledTexture&& other) noexcept {
    if (this != &other) {
        reset();
        state_ = std::move(other.state_);
        texture_ = std::exchange(other.texture_, nullptr);
        key_ = other.key_;
        byteSize_ = std::exchange(other.byteSize_, 0);
    }
    return *this;
}

void PooledTexture::reset() {
    if (texture_ != nullptr && state_) {
        state_->returnTexture(texture_, key_, byteSize_);
    }
    texture_ = nullptr;
    state_.reset();
    byteSize_ = 0;
}

TexturePool::TexturePool(QRhi* rhi, std::size_t maxBytes)
    : state_(std::make_shared<PooledTexture::SharedPoolState>(rhi, maxBytes)) {}

TexturePool::TexturePool(QRhi* rhi, const core::MemoryBudgetManager& budgetManager)
    : TexturePool(rhi, budgetManager.currentBudgets().gpuTexturePoolMaxBytes) {}

TexturePool::~TexturePool() {
    clearIdle();
}

std::size_t TexturePool::estimateTextureBytes(std::uint32_t width,
                                              std::uint32_t height,
                                              QRhiTexture::Format format) noexcept {
    std::size_t bpp = 4;
    switch (format) {
        case QRhiTexture::R8:
        case QRhiTexture::RED_OR_ALPHA8:
            bpp = 1;
            break;
        case QRhiTexture::RG8:
        case QRhiTexture::R16:
        case QRhiTexture::R16F:
        case QRhiTexture::D16:
            bpp = 2;
            break;
        case QRhiTexture::RGBA8:
        case QRhiTexture::BGRA8:
        case QRhiTexture::RG16:
        case QRhiTexture::R32F:
        case QRhiTexture::RGB10A2:
        case QRhiTexture::D24:
        case QRhiTexture::D24S8:
        case QRhiTexture::D32F:
            bpp = 4;
            break;
        case QRhiTexture::RGBA16F:
            bpp = 8;
            break;
        case QRhiTexture::RGBA32F:
            bpp = 16;
            break;
        default:
            bpp = 4;
            break;
    }
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * bpp;
}

core::Result<PooledTexture> TexturePool::acquire(std::uint32_t width,
                                                 std::uint32_t height,
                                                 QRhiTexture::Format format,
                                                 QRhiTexture::Flags flags) {
    if (width == 0 || height == 0 || format == QRhiTexture::UnknownFormat) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid texture dimensions or format");
    }

    const std::size_t bytes = estimateTextureBytes(width, height, format);
    const TextureBucketKey key{width, height, format, static_cast<int>(flags)};

    std::scoped_lock lock(state_->mutex);
    if (!state_->rhiAlive || state_->rhi == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "TexturePool QRhi instance is not active");
    }
    if (bytes > state_->maxBytes) {
        return core::Err(core::ErrorCode::OutOfRange,
                         "Requested GPU texture exceeds TexturePool maxBytes budget");
    }

    // 1. Reuse matching idle texture from bucket in O(1)
    if (const auto bIt = state_->bucketIndex.find(key);
        bIt != state_->bucketIndex.end() && !bIt->second.empty()) {
        const auto lruIt = bIt->second.front();
        bIt->second.pop_front();
        if (bIt->second.empty()) {
            state_->bucketIndex.erase(bIt);
        }

        QRhiTexture* reused = lruIt->texture;
        state_->idleLru.erase(lruIt);
        state_->idleBytes = (bytes <= state_->idleBytes) ? (state_->idleBytes - bytes) : 0;
        state_->activeBytes += bytes;
        ++state_->activeCount;
        ++state_->reuseHits;
        return PooledTexture(state_, reused, key, bytes);
    }

    // 2. Evict LRU idle textures until the new allocation fits, if it can
    state_->evictIdleUntilFitsLocked(bytes);
    if ((state_->activeBytes + state_->idleBytes + bytes) > state_->maxBytes) {
        return core::Err(core::ErrorCode::OutOfRange,
                         "TexturePool budget exhausted by active leased textures");
    }

    std::unique_ptr<QRhiTexture> created(state_->rhi->newTexture(
        format, QSize(static_cast<int>(width), static_cast<int>(height)), 1, flags));
    if (!created || !created->create()) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to create GPU QRhiTexture");
    }

    state_->activeBytes += bytes;
    ++state_->activeCount;
    ++state_->allocations;
    return PooledTexture(state_, created.release(), key, bytes);
}

void TexturePool::setMaxBytes(std::size_t maxBytes) {
    std::scoped_lock lock(state_->mutex);
    state_->maxBytes = maxBytes;
    state_->keepBytes = maxBytes;
    state_->evictIdleUntilFitsLocked(0);
}

void TexturePool::setKeepBytes(std::size_t keepBytes) {
    std::scoped_lock lock(state_->mutex);
    state_->keepBytes = std::min(keepBytes, state_->maxBytes);
    state_->evictIdleUntilFitsLocked(0);
}

void TexturePool::clearIdle() {
    std::scoped_lock lock(state_->mutex);
    state_->destroyAllIdleLocked();
}

std::size_t TexturePool::maxBytes() const {
    std::scoped_lock lock(state_->mutex);
    return state_->maxBytes;
}

std::size_t TexturePool::usedBytes() const {
    std::scoped_lock lock(state_->mutex);
    return state_->activeBytes + state_->idleBytes;
}

std::size_t TexturePool::activeBytes() const {
    std::scoped_lock lock(state_->mutex);
    return state_->activeBytes;
}

std::size_t TexturePool::idleBytes() const {
    std::scoped_lock lock(state_->mutex);
    return state_->idleBytes;
}

std::size_t TexturePool::activeCount() const {
    std::scoped_lock lock(state_->mutex);
    return state_->activeCount;
}

std::size_t TexturePool::idleCount() const {
    std::scoped_lock lock(state_->mutex);
    return state_->idleLru.size();
}

std::uint64_t TexturePool::allocationCount() const {
    std::scoped_lock lock(state_->mutex);
    return state_->allocations;
}

std::uint64_t TexturePool::reuseHitCount() const {
    std::scoped_lock lock(state_->mutex);
    return state_->reuseHits;
}

std::uint64_t TexturePool::evictionCount() const {
    std::scoped_lock lock(state_->mutex);
    return state_->evictions;
}

} // namespace cutpro::render
