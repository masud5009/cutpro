#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/serialization/template_serializer.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include <filesystem>
#include <vector>

namespace cutpro::app {

// Manages reusable `.cptpl` project templates (built-in + user-imported/saved), template
// instantiation, active `PlaceholderSlot` status, undoable media swap (1-click or drag-and-drop),
// and exporting the current project as a `.cptpl` template.
class TemplateController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList availableTemplates READ availableTemplates NOTIFY templatesChanged)
    Q_PROPERTY(bool activeProjectHasPlaceholders READ activeProjectHasPlaceholders NOTIFY activeSlotsChanged)
    Q_PROPERTY(QVariantList activePlaceholderSlots READ activePlaceholderSlots NOTIFY activeSlotsChanged)
    Q_PROPERTY(int totalSlotCount READ totalSlotCount NOTIFY activeSlotsChanged)
    Q_PROPERTY(int filledSlotCount READ filledSlotCount NOTIFY activeSlotsChanged)
    Q_PROPERTY(int unfilledSlotCount READ unfilledSlotCount NOTIFY activeSlotsChanged)
    Q_PROPERTY(int durationPolicyIndex READ durationPolicyIndex WRITE setDurationPolicyIndex NOTIFY durationPolicyChanged)
    Q_PROPERTY(QString lastSwapWarning READ lastSwapWarning NOTIFY lastSwapWarningChanged)
    Q_PROPERTY(QVariantList candidateClipsForTemplateExport READ candidateClipsForTemplateExport NOTIFY activeSlotsChanged)

public:
    explicit TemplateController(ProjectController& projectController,
                                MediaBinModel& mediaBinModel,
                                QObject* parent = nullptr);

    [[nodiscard]] QVariantList availableTemplates() const { return availableTemplates_; }
    [[nodiscard]] bool activeProjectHasPlaceholders() const noexcept {
        return !activePlaceholderSlots_.isEmpty();
    }
    [[nodiscard]] QVariantList activePlaceholderSlots() const { return activePlaceholderSlots_; }
    [[nodiscard]] int totalSlotCount() const noexcept { return totalSlotCount_; }
    [[nodiscard]] int filledSlotCount() const noexcept { return filledSlotCount_; }
    [[nodiscard]] int unfilledSlotCount() const noexcept { return unfilledSlotCount_; }

    // 0 = TrimToSlot (default), 1 = FitSpeedToSlot
    [[nodiscard]] int durationPolicyIndex() const noexcept { return durationPolicyIndex_; }
    void setDurationPolicyIndex(int policyIdx);

    [[nodiscard]] QString lastSwapWarning() const { return lastSwapWarning_; }
    [[nodiscard]] QVariantList candidateClipsForTemplateExport() const;

    [[nodiscard]] std::filesystem::path userTemplatesDirectory() const;

    Q_INVOKABLE void refreshTemplates();
    Q_INVOKABLE bool applyTemplate(const QString& templateIdOrPath);
    Q_INVOKABLE bool importTemplateUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool importTemplatePath(const QString& filePath);

    Q_INVOKABLE bool saveCurrentAsTemplate(const QString& name,
                                           const QString& category,
                                           const QString& description,
                                           const QStringList& placeholderClipIds,
                                           const QString& optionalDestFilePath = QString());

    Q_INVOKABLE bool saveCurrentAsTemplateToUrl(const QString& name,
                                                const QString& category,
                                                const QString& description,
                                                const QStringList& placeholderClipIds,
                                                const QUrl& fileUrl);

    Q_INVOKABLE bool replacePlaceholderSlot(const QString& slotId,
                                            const QString& assetId = QString(),
                                            int policyOverride = -1);

    Q_INVOKABLE bool replacePlaceholderByClipId(const QString& clipId,
                                                const QString& assetId = QString(),
                                                int policyOverride = -1);

Q_SIGNALS:
    void templatesChanged();
    void activeSlotsChanged();
    void durationPolicyChanged();
    void lastSwapWarningChanged();

private:
    struct CatalogEntry {
        core::TemplatePackage package;
        std::filesystem::path sourcePath;
        bool isBuiltIn = false;
    };

    void rebuildActiveSlots();
    void setLastSwapWarning(const QString& warning);
    [[nodiscard]] QString resolveEffectiveAssetId(const QString& requestedAssetId) const;
    static std::filesystem::path locateBuiltInTemplatesDirectory();
    static QString formatSecondsCompact(double sec);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;

    std::vector<CatalogEntry> catalog_;
    QVariantList availableTemplates_;
    QVariantList activePlaceholderSlots_;
    int totalSlotCount_ = 0;
    int filledSlotCount_ = 0;
    int unfilledSlotCount_ = 0;
    int durationPolicyIndex_ = 0;
    QString lastSwapWarning_;
};

} // namespace cutpro::app
