#pragma once

#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/model/media_folder.h>
#include <cutpro/core/model/sequence.h>
#include <cutpro/core/result.h>
#include <cutpro/core/version.h>

#include <map>
#include <optional>
#include <string>

namespace cutpro::core {

using AssetLibrary = std::map<AssetId, MediaAsset>;
using SequenceMap = std::map<SequenceId, Sequence>;

struct Project {
    int schemaVersion = currentSchemaVersion();
    std::string name = "Untitled Project";
    AssetLibrary assets;
    SequenceMap sequences;
    std::optional<SequenceId> activeSequenceId;
    TemplateManifest templateManifest;
    std::vector<MulticamGroup> multicams;
    std::vector<MediaFolder> mediaFolders;

    // Returns true if nesting `candidateNestedSequenceId` inside `hostSequenceId`
    // would form a direct or indirect cycle in the project's sequence graph.
    [[nodiscard]] bool wouldCreateCycle(const SequenceId& hostSequenceId,
                                        const SequenceId& candidateNestedSequenceId) const;

    // Validates that all SequenceClipSource references exist and form a cycle-free DAG.
    [[nodiscard]] Result<void> validateSequenceGraph() const;

    [[nodiscard]] friend bool operator==(const Project&, const Project&) noexcept = default;
};

} // namespace cutpro::core
