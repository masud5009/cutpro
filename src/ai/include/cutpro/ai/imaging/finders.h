#pragma once

#include <cutpro/ai/imaging/picture.h>

#include <memory>
#include <string>
#include <vector>

namespace cutpro::ai {

// Finds upright faces. Boxes run from the eyebrows to the chin.
class IFaceFinder {
public:
    virtual ~IFaceFinder() = default;
    [[nodiscard]] virtual core::Result<std::vector<PictureRect>> find(const Picture& picture) = 0;
};

// Finds the words that can be read in a picture.
class ITextFinder {
public:
    virtual ~ITextFinder() = default;
    [[nodiscard]] virtual core::Result<std::vector<PictureRect>> find(const Picture& picture) = 0;
};

// The detectors of the operating system; they run on this computer only. Null where there are none.
[[nodiscard]] std::unique_ptr<IFaceFinder> makeSystemFaceFinder();
[[nodiscard]] std::unique_ptr<ITextFinder> makeSystemTextFinder();

} // namespace cutpro::ai
