#pragma once

#include "support/json_settings_file.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <filesystem>

namespace cutpro::app {

// The items of the built-in libraries that the user marked. They belong to the user, not to a
// project, and are kept in `<appData>/favorites.json`.
// Kinds: "effect", "filter", "transition", "sound", "sticker".
class FavoritesController : public QObject {
    Q_OBJECT

    // Goes up with every change, so that bindings on the functions below are updated
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    static constexpr int kMaxPerKind = 500;

    explicit FavoritesController(const std::filesystem::path& appDataRoot, QObject* parent = nullptr);

    [[nodiscard]] int revision() const noexcept { return revision_; }

    Q_INVOKABLE [[nodiscard]] bool has(const QString& kind, const QString& id) const;
    // Newest first
    Q_INVOKABLE [[nodiscard]] QStringList ids(const QString& kind) const { return ids_.value(kind); }
    Q_INVOKABLE bool toggle(const QString& kind, const QString& id);
    // The favorites among `items`, which are maps with an "id". Keeps their order.
    Q_INVOKABLE [[nodiscard]] QVariantList pick(const QString& kind, const QVariantList& items) const;

    void shutdown() { file_.finish(); }

Q_SIGNALS:
    void changed();

private:
    void apply(const QJsonObject& saved);
    void save();

    QHash<QString, QStringList> ids_;
    int revision_ = 0;
    bool loaded_ = false; // Until then nothing can be marked, so the file is never overwritten unread
    JsonSettingsFile file_;
};

} // namespace cutpro::app
