#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <unordered_map>

namespace cutpro::core {

// How much smaller the frames of each video file can be decoded for the preview, without showing
// less than the canvas can: 2 (half the width and height) or 4. Files that are missing here are
// needed in full. The same for the whole timeline, so playback never has to start a file again.
[[nodiscard]] std::unordered_map<AssetId, int> previewShrinks(const SequenceSnapshot& sequence);

} // namespace cutpro::core
