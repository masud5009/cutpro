#pragma once

#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/pipeline/export_session.h>

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::export_engine {

// A finished rendering of some frames of a timeline, used in place of the clips while they play
struct PreviewRender {
    core::FrameSpan span;
    std::string fingerprint; // See `core::spanFingerprint`
    std::filesystem::path file;
    std::uint64_t bytes = 0;
};

// The renderings on the disk, all in one folder of their own. Their names say what they show, so
// they are found again in another session. The oldest go when there is no room for a new one.
// Thread-safe; the functions read and write files.
class PreviewRenderStore {
public:
    PreviewRenderStore(std::filesystem::path folder, std::uint64_t maxBytes);

    // Reads the folder and removes what a crash left half done
    void scan();
    [[nodiscard]] std::vector<PreviewRender> all() const;
    [[nodiscard]] std::filesystem::path fileFor(const core::FrameSpan& span, const std::string& fingerprint) const;
    [[nodiscard]] bool has(const core::FrameSpan& span, const std::string& fingerprint) const;
    // Of a file that is now in the folder
    void add(PreviewRender render);
    // Removes the files, except those that something still reads
    void clear();
    [[nodiscard]] std::uint64_t usedBytes() const;

private:
    void makeRoomLocked();

    std::filesystem::path folder_;
    std::uint64_t maxBytes_;
    mutable std::mutex mutex_;
    std::vector<PreviewRender> renders_; // Oldest first
};

// Draws the frames into a small, quickly readable video without sound. `fromProxies` reads the small
// copies where there are some, like the preview does; otherwise it reads the original media.
[[nodiscard]] core::Result<PreviewRender> renderPreview(const core::SequenceSnapshot& sequence,
                                                        const core::FrameSpan& span, const std::string& fingerprint,
                                                        const std::filesystem::path& file,
                                                        const ExportProgressCallback& onProgress = {},
                                                        std::stop_token stop = {}, bool fromProxies = false);

// `spans` without the frames in `done`, in pieces of at most `maxCount` frames
[[nodiscard]] std::vector<core::FrameSpan> piecesToRender(const std::vector<core::FrameSpan>& spans,
                                                          std::vector<core::FrameSpan> done, std::int64_t maxCount);

} // namespace cutpro::export_engine
