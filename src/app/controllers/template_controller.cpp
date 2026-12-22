#include "controllers/template_controller.h"

#include <cutpro/core/commands/template_commands.h>

#include <QCoreApplication>
#include <QDir>
#include <QVariantMap>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>
#include <set>
#include <system_error>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fsPathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString stdStrToQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] std::string slugifyTemplateId(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool lastUnderscore = false;
    for (const char ch : text) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) != 0) {
            out.push_back(static_cast<char>(std::tolower(uch)));
            lastUnderscore = false;
        } else if (!out.empty() && !lastUnderscore) {
            out.push_back('_');
            lastUnderscore = true;
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? "custom_template" : out;
}

[[nodiscard]] QString mediaTypeBadge(core::PlaceholderMediaType type) {
    switch (type) {
        case core::PlaceholderMediaType::Video:
            return QStringLiteral("Video");
        case core::PlaceholderMediaType::Audio:
            return QStringLiteral("Audio");
        case core::PlaceholderMediaType::Image:
            return QStringLiteral("Image");
        case core::PlaceholderMediaType::Any:
        default:
            return QStringLiteral("Media");
    }
}

[[nodiscard]] std::string inferAspectLabel(int width, int height) {
    if (width <= 0 || height <= 0) {
        return "16:9";
    }
    const int g = std::gcd(width, height);
    const int rw = width / g;
    const int rh = height / g;
    if (rw == 16 && rh == 9) return "16:9";
    if (rw == 9 && rh == 16) return "9:16";
    if (rw == 1 && rh == 1) return "1:1";
    if (rw == 4 && rh == 5) return "4:5";
    return std::to_string(rw) + ":" + std::to_string(rh);
}

[[nodiscard]] core::RationalTime computeSequenceEndTime(const core::Sequence& seq) {
    core::RationalTime maxEnd{0, seq.frameRate};
    for (const core::Track& t : seq.tracks) {
        for (const core::Clip& c : t.clips) {
            const core::RationalTime end = c.timelineRange().end();
            if (end > maxEnd) {
                maxEnd = end;
            }
        }
    }
    return maxEnd;
}

} // namespace

TemplateController::TemplateController(ProjectController& projectController,
                                       MediaBinModel& mediaBinModel,
                                       QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel) {
    std::error_code ec;
    std::filesystem::create_directories(userTemplatesDirectory(), ec);

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        setLastSwapWarning(QString());
        rebuildActiveSlots();
    });
    connect(&projectController_,
            &ProjectController::projectMutated,
            this,
            &TemplateController::rebuildActiveSlots);

    refreshTemplates();
    rebuildActiveSlots();
}

std::filesystem::path TemplateController::userTemplatesDirectory() const {
    return projectController_.appDataRoot() / "templates";
}

std::filesystem::path TemplateController::locateBuiltInTemplatesDirectory() {
    std::vector<std::filesystem::path> candidates;
    if (QCoreApplication::instance() != nullptr) {
        const std::filesystem::path appDir = qStringToFsPath(QCoreApplication::applicationDirPath());
        candidates.push_back(appDir / "assets" / "templates");
        candidates.push_back(appDir / ".." / "assets" / "templates");
        candidates.push_back(appDir / ".." / ".." / "assets" / "templates");
    }
    const std::filesystem::path cwd = qStringToFsPath(QDir::currentPath());
    candidates.push_back(cwd / "assets" / "templates");
    candidates.push_back(cwd / ".." / "assets" / "templates");
    candidates.push_back(cwd / ".." / ".." / "assets" / "templates");

    std::error_code ec;
    for (const auto& dir : candidates) {
        if (std::filesystem::exists(dir, ec) && std::filesystem::is_directory(dir, ec)) {
            return std::filesystem::weakly_canonical(dir, ec);
        }
    }
    return {};
}

QString TemplateController::formatSecondsCompact(double sec) {
    const double clamped = std::max(0.0, sec);
    return QStringLiteral("%1s").arg(clamped, 0, 'f', 1);
}

void TemplateController::setDurationPolicyIndex(int policyIdx) {
    const int normalized = (policyIdx == 1) ? 1 : 0;
    if (durationPolicyIndex_ != normalized) {
        durationPolicyIndex_ = normalized;
        Q_EMIT durationPolicyChanged();
    }
}

void TemplateController::setLastSwapWarning(const QString& warning) {
    if (lastSwapWarning_ != warning) {
        lastSwapWarning_ = warning;
        Q_EMIT lastSwapWarningChanged();
    }
}

void TemplateController::refreshTemplates() {
    std::vector<CatalogEntry> entries;
    std::set<std::string> seenIds;

    auto appendFromDirectory = [&](const std::filesystem::path& dir, bool builtIn) {
        if (dir.empty()) {
            return;
        }
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            return;
        }

        std::vector<std::filesystem::path> files;
        for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) break;
            if (item.is_regular_file(ec) && item.path().extension() == ".cptpl") {
                files.push_back(item.path());
            }
        }
        std::sort(files.begin(), files.end());

        for (const auto& file : files) {
            auto loaded = core::loadTemplateFromFile(file);
            if (!loaded) {
                continue;
            }
            const std::string tid = loaded->manifest.templateId.empty()
                                        ? file.stem().string()
                                        : loaded->manifest.templateId;
            if (seenIds.contains(tid)) {
                continue;
            }
            seenIds.insert(tid);
            entries.push_back(CatalogEntry{
                .package = std::move(loaded.value()),
                .sourcePath = file,
                .isBuiltIn = builtIn,
            });
        }
    };

    appendFromDirectory(locateBuiltInTemplatesDirectory(), true);

    // Ensure built-in starter templates are always available even if running from an isolated cwd
    for (auto& pkg : core::buildBuiltInStarterTemplates()) {
        if (!seenIds.contains(pkg.manifest.templateId)) {
            seenIds.insert(pkg.manifest.templateId);
            entries.push_back(CatalogEntry{
                .package = std::move(pkg),
                .sourcePath = {},
                .isBuiltIn = true,
            });
        }
    }

    appendFromDirectory(userTemplatesDirectory(), false);

    QVariantList uiList;
    uiList.reserve(static_cast<qsizetype>(entries.size()));
    for (const CatalogEntry& entry : entries) {
        const core::TemplateManifest& m = entry.package.manifest;
        const double durSec = m.totalDuration.toSecondsDouble();
        QVariantMap item;
        item.insert(QStringLiteral("templateId"), stdStrToQString(m.templateId));
        item.insert(QStringLiteral("name"), stdStrToQString(m.templateName));
        item.insert(QStringLiteral("category"),
                    m.category.empty() ? QStringLiteral("Custom") : stdStrToQString(m.category));
        item.insert(QStringLiteral("aspectLabel"),
                    m.aspectLabel.empty() ? QStringLiteral("16:9") : stdStrToQString(m.aspectLabel));
        item.insert(QStringLiteral("description"), stdStrToQString(m.description));
        item.insert(QStringLiteral("author"), stdStrToQString(m.author));
        item.insert(QStringLiteral("durationSeconds"), durSec);
        item.insert(QStringLiteral("durationText"), formatSecondsCompact(durSec));
        item.insert(QStringLiteral("slotCount"), static_cast<int>(m.placeholders.size()));
        item.insert(QStringLiteral("filePath"), fsPathToQString(entry.sourcePath));
        item.insert(QStringLiteral("isBuiltIn"), entry.isBuiltIn);
        uiList.push_back(std::move(item));
    }

    catalog_ = std::move(entries);
    availableTemplates_ = std::move(uiList);
    Q_EMIT templatesChanged();
}

void TemplateController::rebuildActiveSlots() {
    QVariantList slotsUi;
    int total = 0;
    int filled = 0;

    const core::Project& proj = projectController_.project();
    if (!proj.templateManifest.placeholders.empty()) {
        for (const core::PlaceholderSlot& slot : proj.templateManifest.placeholders) {
            ++total;
            if (slot.filled) {
                ++filled;
            }

            QString currentAssetName;
            if (slot.filled) {
                for (const auto& [_, seq] : proj.sequences) {
                    for (const core::Track& t : seq.tracks) {
                        for (const core::Clip& c : t.clips) {
                            if (c.id == slot.boundClipId) {
                                if (const auto* ms = std::get_if<core::MediaClipSource>(&c.source)) {
                                    if (const auto aIt = proj.assets.find(ms->assetId);
                                        aIt != proj.assets.end() && !aIt->second.filePath.empty()) {
                                        currentAssetName = stdStrToQString(aIt->second.name);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            const double durSec = slot.targetDuration.toSecondsDouble();
            QVariantMap sm;
            sm.insert(QStringLiteral("slotId"), stdStrToQString(slot.id.value()));
            sm.insert(QStringLiteral("label"), stdStrToQString(slot.label));
            sm.insert(QStringLiteral("clipId"), stdStrToQString(slot.boundClipId.value()));
            sm.insert(QStringLiteral("expectedType"), mediaTypeBadge(slot.expectedMediaType));
            sm.insert(QStringLiteral("durationSeconds"), durSec);
            sm.insert(QStringLiteral("durationText"), formatSecondsCompact(durSec));
            sm.insert(QStringLiteral("hint"), stdStrToQString(slot.hint));
            sm.insert(QStringLiteral("filled"), slot.filled);
            sm.insert(QStringLiteral("assetName"), currentAssetName);
            slotsUi.push_back(std::move(sm));
        }
    }

    activePlaceholderSlots_ = std::move(slotsUi);
    totalSlotCount_ = total;
    filledSlotCount_ = filled;
    unfilledSlotCount_ = std::max(0, total - filled);
    Q_EMIT activeSlotsChanged();
}

QVariantList TemplateController::candidateClipsForTemplateExport() const {
    QVariantList result;
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return result;
    }

    std::set<core::LinkGroupId> seenLinkGroups;

    // List video media clips first so linked A/V clips show their primary Video clip cleanly
    for (const core::Track& track : seq->tracks) {
        if (track.type == core::TrackType::Audio) {
            continue;
        }
        for (const core::Clip& clip : track.clips) {
            if (!std::holds_alternative<core::MediaClipSource>(clip.source)) {
                continue;
            }
            if (clip.linkGroupId.has_value()) {
                seenLinkGroups.insert(*clip.linkGroupId);
            }
            QVariantMap m;
            m.insert(QStringLiteral("clipId"), stdStrToQString(clip.id.value()));
            m.insert(QStringLiteral("name"), stdStrToQString(clip.name));
            m.insert(QStringLiteral("trackName"), stdStrToQString(track.name));
            m.insert(QStringLiteral("durationText"),
                     formatSecondsCompact(clip.duration.toSecondsDouble()));
            result.push_back(std::move(m));
        }
    }

    // Include standalone unlinked audio media clips as well
    for (const core::Track& track : seq->tracks) {
        if (track.type != core::TrackType::Audio) {
            continue;
        }
        for (const core::Clip& clip : track.clips) {
            if (!std::holds_alternative<core::MediaClipSource>(clip.source)) {
                continue;
            }
            if (clip.linkGroupId.has_value() && seenLinkGroups.contains(*clip.linkGroupId)) {
                continue;
            }
            QVariantMap m;
            m.insert(QStringLiteral("clipId"), stdStrToQString(clip.id.value()));
            m.insert(QStringLiteral("name"), stdStrToQString(clip.name));
            m.insert(QStringLiteral("trackName"), stdStrToQString(track.name));
            m.insert(QStringLiteral("durationText"),
                     formatSecondsCompact(clip.duration.toSecondsDouble()));
            result.push_back(std::move(m));
        }
    }

    return result;
}

bool TemplateController::applyTemplate(const QString& templateIdOrPath) {
    const std::string key = templateIdOrPath.trimmed().toStdString();
    if (key.empty()) {
        return false;
    }

    const core::TemplatePackage* chosenPkg = nullptr;
    core::TemplatePackage loadedFromDisk;

    for (const CatalogEntry& entry : catalog_) {
        if (entry.package.manifest.templateId == key ||
            (!entry.sourcePath.empty() &&
             fsPathToQString(entry.sourcePath) == templateIdOrPath.trimmed())) {
            chosenPkg = &entry.package;
            break;
        }
    }

    if (chosenPkg == nullptr) {
        const std::filesystem::path fsPath = qStringToFsPath(templateIdOrPath.trimmed());
        auto diskRes = core::loadTemplateFromFile(fsPath);
        if (!diskRes) {
            projectController_.setStatusMessage(
                QStringLiteral("Template load failed: ") +
                stdStrToQString(diskRes.error().message));
            return false;
        }
        loadedFromDisk = std::move(diskRes.value());
        chosenPkg = &loadedFromDisk;
    }

    auto instRes = core::instantiateTemplate(*chosenPkg);
    if (!instRes) {
        projectController_.setStatusMessage(QStringLiteral("Template instantiation failed: ") +
                                            stdStrToQString(instRes.error().message));
        return false;
    }

    const QString tplName = stdStrToQString(chosenPkg->manifest.templateName);
    const int slotsN = static_cast<int>(chosenPkg->manifest.placeholders.size());
    projectController_.loadInstantiatedProject(
        std::move(instRes.value()),
        QStringLiteral("Applied template '%1' (%2 placeholder slots)").arg(tplName).arg(slotsN));
    return true;
}

bool TemplateController::importTemplateUrl(const QUrl& fileUrl) {
    return importTemplatePath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool TemplateController::importTemplatePath(const QString& filePath) {
    const std::filesystem::path srcPath = qStringToFsPath(filePath.trimmed());
    auto loaded = core::loadTemplateFromFile(srcPath);
    if (!loaded) {
        projectController_.setStatusMessage(QStringLiteral("Invalid template file: ") +
                                            stdStrToQString(loaded.error().message));
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(userTemplatesDirectory(), ec);

    const std::string baseSlug = slugifyTemplateId(
        loaded->manifest.templateId.empty() ? loaded->manifest.templateName
                                            : loaded->manifest.templateId);
    const std::filesystem::path destPath = userTemplatesDirectory() / (baseSlug + ".cptpl");
    if (srcPath != destPath) {
        const auto saveRes = core::saveTemplateToFile(loaded.value(), destPath);
        if (!saveRes) {
            projectController_.setStatusMessage(QStringLiteral("Failed to import template: ") +
                                                stdStrToQString(saveRes.error().message));
            return false;
        }
    }

    refreshTemplates();
    projectController_.setStatusMessage(QStringLiteral("Imported template '%1'")
                                            .arg(stdStrToQString(loaded->manifest.templateName)));
    return true;
}

bool TemplateController::saveCurrentAsTemplateToUrl(const QString& name,
                                                    const QString& category,
                                                    const QString& description,
                                                    const QStringList& placeholderClipIds,
                                                    const QUrl& fileUrl) {
    const QString path = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    return saveCurrentAsTemplate(name, category, description, placeholderClipIds, path);
}

bool TemplateController::saveCurrentAsTemplate(const QString& name,
                                               const QString& category,
                                               const QString& description,
                                               const QStringList& placeholderClipIds,
                                               const QString& optionalDestFilePath) {
    const QString trimmedName =
        name.trimmed().isEmpty() ? projectController_.projectName() : name.trimmed();
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        projectController_.setStatusMessage(QStringLiteral("No active sequence to export"));
        return false;
    }

    core::TemplateManifest manifest;
    manifest.templateName = trimmedName.toStdString();
    manifest.templateId = slugifyTemplateId(manifest.templateName);
    manifest.category =
        category.trimmed().isEmpty() ? "Custom" : category.trimmed().toStdString();
    manifest.description = description.trimmed().toStdString();
    manifest.author = "User";
    manifest.aspectLabel = inferAspectLabel(seq->width, seq->height);
    manifest.totalDuration = computeSequenceEndTime(*seq);

    std::vector<core::ClipId> clipIds;
    clipIds.reserve(static_cast<std::size_t>(placeholderClipIds.size()));
    for (const QString& cid : placeholderClipIds) {
        if (!cid.trimmed().isEmpty()) {
            clipIds.emplace_back(cid.trimmed().toStdString());
        }
    }

    auto pkgRes = core::exportProjectToTemplate(projectController_.project(),
                                                std::move(manifest),
                                                clipIds);
    if (!pkgRes) {
        projectController_.setStatusMessage(QStringLiteral("Template export failed: ") +
                                            stdStrToQString(pkgRes.error().message));
        return false;
    }

    std::filesystem::path targetPath;
    if (!optionalDestFilePath.trimmed().isEmpty()) {
        targetPath = qStringToFsPath(optionalDestFilePath.trimmed());
        if (!targetPath.has_extension()) {
            targetPath.replace_extension(".cptpl");
        }
    } else {
        std::error_code ec;
        std::filesystem::create_directories(userTemplatesDirectory(), ec);
        targetPath = userTemplatesDirectory() / (pkgRes->manifest.templateId + ".cptpl");
    }

    const auto saveRes = core::saveTemplateToFile(pkgRes.value(), targetPath);
    if (!saveRes) {
        projectController_.setStatusMessage(QStringLiteral("Template save failed: ") +
                                            stdStrToQString(saveRes.error().message));
        return false;
    }

    // Also register in user templates library if exported to an external file path
    const std::filesystem::path libCopy =
        userTemplatesDirectory() / (pkgRes->manifest.templateId + ".cptpl");
    if (targetPath != libCopy) {
        std::error_code ec;
        std::filesystem::create_directories(userTemplatesDirectory(), ec);
        (void)core::saveTemplateToFile(pkgRes.value(), libCopy);
    }

    refreshTemplates();
    projectController_.setStatusMessage(
        QStringLiteral("Saved template '%1' (%2)")
            .arg(trimmedName, fsPathToQString(targetPath.filename())));
    return true;
}

QString TemplateController::resolveEffectiveAssetId(const QString& requestedAssetId) const {
    if (!requestedAssetId.trimmed().isEmpty()) {
        return requestedAssetId.trimmed();
    }
    if (!mediaBinModel_.selectedAssetId().isEmpty()) {
        return mediaBinModel_.selectedAssetId();
    }
    return mediaBinModel_.firstAssetId();
}

bool TemplateController::replacePlaceholderSlot(const QString& slotId,
                                                const QString& assetId,
                                                int policyOverride) {
    const QString effectiveAssetId = resolveEffectiveAssetId(assetId);
    if (slotId.trimmed().isEmpty() || effectiveAssetId.isEmpty()) {
        projectController_.setStatusMessage(
            QStringLiteral("Import or select a media clip in Media Bin first"));
        return false;
    }

    const int polIdx = (policyOverride == 0 || policyOverride == 1) ? policyOverride
                                                                    : durationPolicyIndex_;
    const auto policy = (polIdx == 1) ? core::PlaceholderDurationPolicy::FitSpeedToSlot
                                      : core::PlaceholderDurationPolicy::TrimToSlot;

    auto cmd = std::make_unique<core::ReplacePlaceholderMediaCommand>(
        core::PlaceholderId{slotId.trimmed().toStdString()},
        core::AssetId{effectiveAssetId.toStdString()},
        policy);
    auto* rawCmd = cmd.get();

    if (!projectController_.executeCommand(std::move(cmd))) {
        return false;
    }

    if (rawCmd->hasInsufficientDurationWarning()) {
        const QString warn = stdStrToQString(rawCmd->warningMessage());
        setLastSwapWarning(warn);
        projectController_.setStatusMessage(warn);
    } else {
        setLastSwapWarning(QString());
        if (policy == core::PlaceholderDurationPolicy::FitSpeedToSlot) {
            projectController_.setStatusMessage(
                QStringLiteral("Replaced slot (speed fitted to %1x)")
                    .arg(rawCmd->appliedSpeedRate(), 0, 'f', 2));
        } else {
            projectController_.setStatusMessage(QStringLiteral("Replaced template placeholder"));
        }
    }
    return true;
}

bool TemplateController::replacePlaceholderByClipId(const QString& clipId,
                                                    const QString& assetId,
                                                    int policyOverride) {
    const auto& manifest = projectController_.project().templateManifest;
    if (manifest.placeholders.empty()) {
        return false;
    }
    const core::PlaceholderSlot* slot =
        manifest.findSlotForClip(core::ClipId{clipId.trimmed().toStdString()});
    if (slot == nullptr) {
        return false;
    }
    return replacePlaceholderSlot(stdStrToQString(slot->id.value()), assetId, policyOverride);
}

} // namespace cutpro::app
