#pragma once

#include <cutpro/core/model/media_library.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::core {

// Copies a project and all files it needs into one folder, so that it can move to another disk or
// computer. The project and the files it uses now stay as they are.

struct CollectChoices {
    std::filesystem::path folder; // Is made. It may exist when it is empty.
    std::string name;             // Of the project file, without ending
    bool onlyUsed = false;        // Leaves out files that are not on a timeline
    std::vector<std::filesystem::path> fonts;
};

struct CollectSize {
    std::size_t files = 0;
    std::uint64_t bytes = 0;
    std::vector<std::filesystem::path> missing;
};

struct CollectProgress {
    std::uint64_t doneBytes = 0;
    std::uint64_t totalBytes = 0;
    std::size_t file = 0; // The one that is copied, from 1
    std::size_t files = 0;
};

struct CollectResult {
    std::filesystem::path projectFile;
    std::size_t files = 0;
    std::uint64_t bytes = 0;
    std::vector<std::filesystem::path> missing; // Were already gone
};

// What `collectProject` would copy. Looks at the disk.
[[nodiscard]] CollectSize measureCollection(const Project& project, const CollectChoices& choices);

// Called after every part of a file, so that it can also wait
using CollectReport = std::function<void(const CollectProgress&)>;

// When it fails or is stopped, everything it had written is removed again.
[[nodiscard]] Result<CollectResult> collectProject(Project project,
                                                   const CollectChoices& choices,
                                                   const CollectReport& report,
                                                   std::stop_token stop);

// A name without the characters that Windows does not allow in file names
[[nodiscard]] std::string safeFileName(std::string name);

// `parent / name`, or "name 2", "name 3" ... when that is taken
[[nodiscard]] std::filesystem::path freeFolder(const std::filesystem::path& parent, const std::string& name);

} // namespace cutpro::core
