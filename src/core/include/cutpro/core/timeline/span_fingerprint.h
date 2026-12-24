#pragma once

#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <string>

namespace cutpro::core {

// 16 hex digits that stand for everything visible in these frames: equal text means equal pictures,
// so a finished rendering can be used again, also after an undo or in another session. Sound,
// names and small copies do not count. Reads the size and date of the media files, so it does not
// belong on the UI thread. Empty if it cannot be told. `fromProxies` gives the text for a rendering
// that was read from small copies, which is less sharp.
[[nodiscard]] std::string spanFingerprint(const SequenceSnapshot& sequence, const FrameSpan& span, bool fromProxies = false);

} // namespace cutpro::core
