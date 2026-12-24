#pragma once

#include "support/json_settings_file.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <filesystem>
#include <vector>

namespace cutpro::app {

// The keyboard shortcuts of the app and the user's changes to them, which are kept in
// `<appData>/shortcuts.json`. Keys are texts such as "Ctrl+Shift+Z". What an action does is up to
// the main window, which looks at its id.
class ShortcutController : public QObject {
    Q_OBJECT

    // `{id, group, title, keys, worksInText, whileMulticam}`, for the key handlers of the window
    Q_PROPERTY(QVariantList actions READ actions NOTIFY changed)
    // Id -> the keys to show in menus and tooltips; empty when the action has none
    Q_PROPERTY(QVariantMap labels READ labels NOTIFY changed)
    Q_PROPERTY(int changedCount READ changedCount NOTIFY changed)

public:
    static constexpr int kMaxKeysPerAction = 3;

    explicit ShortcutController(const std::filesystem::path& appDataRoot, QObject* parent = nullptr);

    [[nodiscard]] QVariantList actions() const;
    [[nodiscard]] QVariantMap labels() const;
    [[nodiscard]] int changedCount() const { return static_cast<int>(custom_.size()); }

    // Rows for the editor: group headers `{header: true, title}` and actions
    // `{header: false, id, title, keys, isChanged}` whose title or keys contain `search`.
    Q_INVOKABLE [[nodiscard]] QVariantList rows(const QString& search) const;

    // The text for a key press, or an empty one for a press that cannot be a shortcut.
    Q_INVOKABLE [[nodiscard]] QString keysFromPress(int key, int modifiers) const;
    // Title of the action that uses these keys, other than `exceptId`.
    Q_INVOKABLE [[nodiscard]] QString usedBy(const QString& keys, const QString& exceptId) const;

    // Makes `keys` the only shortcut of an action, or adds them to the ones it has. Another action
    // that used them loses them.
    Q_INVOKABLE bool assign(const QString& id, const QString& keys, bool add);
    Q_INVOKABLE bool removeKeys(const QString& id, const QString& keys);
    Q_INVOKABLE bool reset(const QString& id);
    Q_INVOKABLE void resetAll();

    [[nodiscard]] QStringList keysOf(const QString& id) const;

    void shutdown() { file_.finish(); }

Q_SIGNALS:
    void changed();

private:
    struct Action {
        QString id;
        QString group;
        QString title;
        QStringList defaults;
        bool worksInText = false;   // Also while typing in a text field
        bool whileMulticam = false; // Only while the camera view is open
    };

    [[nodiscard]] static std::vector<Action> makeCatalog();
    [[nodiscard]] const Action* find(const QString& id) const;
    // Takes the keys away from every action but `exceptId`
    void release(const QString& keys, const QString& exceptId);
    void setKeys(const Action& action, const QStringList& keys);
    void apply(const QJsonObject& saved);
    void commit();

    std::vector<Action> catalog_;
    QHash<QString, QStringList> custom_; // Only actions that differ from their defaults
    bool loaded_ = false;
    JsonSettingsFile file_;
};

} // namespace cutpro::app
