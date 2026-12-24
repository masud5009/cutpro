#include <cutpro/ai/imaging/finders.h>

namespace cutpro::ai {

std::unique_ptr<IFaceFinder> makeSystemFaceFinder() {
    return nullptr;
}

std::unique_ptr<ITextFinder> makeSystemTextFinder() {
    return nullptr;
}

} // namespace cutpro::ai
