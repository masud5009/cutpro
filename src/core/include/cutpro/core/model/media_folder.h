#pragma once

#include <cutpro/core/model/ids.h>

#include <string>

namespace cutpro::core {

// A folder of the media panel. It only sorts the files of the project; nothing moves on the disk.
struct MediaFolder {
    MediaFolderId id;
    std::string name;
    MediaFolderId parentId; // Empty: at the top

    [[nodiscard]] friend bool operator==(const MediaFolder&, const MediaFolder&) noexcept = default;
};

} // namespace cutpro::core
