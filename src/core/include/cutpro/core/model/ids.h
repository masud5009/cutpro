#pragma once

#include <compare>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace cutpro::core {

template <typename Tag>
class StrongId {
public:
    StrongId() = default;
    explicit StrongId(std::string idValue) : value_(std::move(idValue)) {}
    explicit StrongId(std::string_view idValue) : value_(idValue) {}
    explicit StrongId(const char* idValue) : value_(idValue != nullptr ? idValue : "") {}

    [[nodiscard]] const std::string& value() const noexcept { return value_; }
    [[nodiscard]] bool empty() const noexcept { return value_.empty(); }

    [[nodiscard]] friend bool operator==(const StrongId&, const StrongId&) noexcept = default;
    [[nodiscard]] friend auto operator<=>(const StrongId&, const StrongId&) noexcept = default;

private:
    std::string value_;
};

struct AssetIdTag {};
struct SequenceIdTag {};
struct TrackIdTag {};
struct ClipIdTag {};
struct EffectIdTag {};
struct MaskIdTag {};
struct TransitionIdTag {};
struct LinkGroupIdTag {};
struct PlaceholderIdTag {};
struct MarkerIdTag {};
struct MulticamIdTag {};
struct MediaFolderIdTag {};

using AssetId = StrongId<AssetIdTag>;
using SequenceId = StrongId<SequenceIdTag>;
using TrackId = StrongId<TrackIdTag>;
using ClipId = StrongId<ClipIdTag>;
using EffectId = StrongId<EffectIdTag>;
using MaskId = StrongId<MaskIdTag>;
using TransitionId = StrongId<TransitionIdTag>;
using LinkGroupId = StrongId<LinkGroupIdTag>;
using PlaceholderId = StrongId<PlaceholderIdTag>;
using MarkerId = StrongId<MarkerIdTag>;
using MulticamId = StrongId<MulticamIdTag>;
using MediaFolderId = StrongId<MediaFolderIdTag>;

} // namespace cutpro::core

namespace std {

template <typename Tag>
struct hash<cutpro::core::StrongId<Tag>> {
    [[nodiscard]] std::size_t operator()(const cutpro::core::StrongId<Tag>& id) const noexcept {
        return std::hash<std::string>{}(id.value());
    }
};

} // namespace std
