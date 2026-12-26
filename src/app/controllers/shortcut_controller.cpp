#include "controllers/shortcut_controller.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>

#include <algorithm>

namespace cutpro::app {

namespace {

// One spelling per shortcut; empty if the text is none
[[nodiscard]] QString normalized(const QString& keys) {
    const QKeySequence sequence = QKeySequence::fromString(keys, QKeySequence::PortableText);
    return sequence.count() == 1 && sequence[0].key() != Qt::Key_unknown
               ? sequence.toString(QKeySequence::PortableText)
               : QString();
}

} // namespace

std::vector<ShortcutController::Action> ShortcutController::makeCatalog() {
    std::vector<Action> all;
    const auto add = [&all](const char* group, const char* id, const char* title, QStringList keys,
                            bool worksInText = false, bool whileMulticam = false) {
        all.push_back({QString::fromLatin1(id), QString::fromLatin1(group), QString::fromLatin1(title),
                       std::move(keys), worksInText, whileMulticam});
    };
    const char* group = "Project";
    add(group, "project.save", "Save project", {"Ctrl+S"}, true);
    add(group, "project.saveAs", "Save project as", {"Ctrl+Shift+S"}, true);
    add(group, "project.open", "Open project", {"Ctrl+O"}, true);
    add(group, "project.export", "Export", {"Ctrl+E"}, true);
    add(group, "project.undo", "Undo", {"Ctrl+Z"}, true);
    add(group, "project.redo", "Redo", {"Ctrl+Y", "Ctrl+Shift+Z"}, true);

    group = "Playback";
    add(group, "play.toggle", "Play or pause", {"Space"});
    add(group, "play.back", "One frame back", {"Left"});
    add(group, "play.forward", "One frame forward", {"Right"});
    add(group, "play.start", "Go to the start", {"Home"});
    add(group, "play.end", "Go to the end", {"End"});

    add(group, "play.shuttleBack", "Play backwards, press again for faster", {"J"});
    add(group, "play.stop", "Stop", {"K"});
    add(group, "play.shuttle", "Play, press again for faster", {"L"});

    add(group, "render.slowParts", "Render the slow parts", {"Shift+Return"});
    add(group, "render.selection", "Render the selected clips", {});

    group = "Source monitor";
    add(group, "source.open", "Show the selected file, or go back to the timeline", {"Shift+O"});
    add(group, "source.markIn", "Mark in", {"I"});
    add(group, "source.markOut", "Mark out", {"O"});
    add(group, "source.goToIn", "Go to the in mark", {"Shift+I"});
    add(group, "source.goToOut", "Go to the out mark", {"Ctrl+Shift+O"});
    add(group, "source.clearMarks", "Clear the marks", {"Ctrl+Shift+X"});
    add(group, "source.insert", "Insert at the playhead", {","});
    add(group, "source.overwrite", "Overwrite at the playhead", {"."});

    group = "Editing";
    add(group, "edit.split", "Split at the playhead", {"S", "Ctrl+B"});
    add(group, "edit.copy", "Copy clips", {"Ctrl+C"});
    add(group, "edit.paste", "Paste clips at the playhead", {"Ctrl+V"});
    add(group, "edit.duplicate", "Duplicate clips", {"Ctrl+D"});
    add(group, "edit.copyAttributes", "Copy attributes", {"Ctrl+Alt+C"});
    add(group, "edit.pasteAttributes", "Paste attributes", {"Ctrl+Alt+V"});
    add(group, "edit.replace", "Replace clip", {"Ctrl+R"});
    add(group, "edit.delete", "Delete", {"Del"});
    add(group, "edit.rippleDelete", "Delete and close the gap", {"Shift+Del"});
    add(group, "edit.group", "Group clips", {"Ctrl+G"});
    add(group, "edit.ungroup", "Ungroup clips", {"Ctrl+Shift+G"});
    add(group, "edit.nest", "Nest clips into a sequence", {"Ctrl+Shift+N"});
    add(group, "edit.adjustment", "Insert an adjustment layer", {"Ctrl+Alt+A"});
    add(group, "edit.freeze", "Freeze frame", {});
    add(group, "edit.snapping", "Snapping on or off", {});

    group = "Tools";
    add(group, "tool.select", "Select", {"V"});
    add(group, "tool.ripple", "Ripple trim", {"B"});
    add(group, "tool.roll", "Roll", {"N"});
    add(group, "tool.slip", "Slip", {"Y"});
    add(group, "tool.slide", "Slide", {"U"});

    group = "Markers";
    add(group, "marker.add", "Add a marker at the playhead", {"M"});
    add(group, "marker.next", "Go to the next marker", {"Shift+M"});
    add(group, "marker.previous", "Go to the previous marker", {"Ctrl+Shift+M"});

    group = "View";
    add(group, "view.zoomIn", "Zoom the timeline in", {"="});
    add(group, "view.zoomOut", "Zoom the timeline out", {"-"});
    add(group, "view.curves", "Keyframe curves", {"Shift+K"});
    add(group, "view.scopes", "Video scopes", {"Alt+S"}, true);
    add(group, "view.mixer", "Audio mixer", {"Alt+M"}, true);
    add(group, "view.cameras", "Camera view", {"Alt+C"}, true);
    add(group, "view.popOutPreview", "Pop out or dock preview", {"Alt+P"}, true);

    group = "Multi-camera, while the camera view is open";
    for (int n = 1; n <= 9; ++n) {
        const QString digit = QString::number(n);
        all.push_back({QStringLiteral("camera.cut") + digit, QString::fromLatin1(group),
                       QStringLiteral("Cut to camera ") + digit, {digit}, false, true});
    }
    for (int n = 1; n <= 9; ++n) {
        const QString digit = QString::number(n);
        all.push_back({QStringLiteral("camera.change") + digit, QString::fromLatin1(group),
                       QStringLiteral("Change this piece to camera ") + digit, {QStringLiteral("Ctrl+") + digit},
                       false, true});
    }
    for (Action& action : all) {
        for (QString& keys : action.defaults) {
            keys = normalized(keys);
        }
    }
    return all;
}

ShortcutController::ShortcutController(const std::filesystem::path& appDataRoot, QObject* parent)
    : QObject(parent), catalog_(makeCatalog()), file_(appDataRoot / "shortcuts.json") {
    file_.load([this](const QJsonObject& saved) { apply(saved); });
}

const ShortcutController::Action* ShortcutController::find(const QString& id) const {
    const auto it = std::find_if(catalog_.begin(), catalog_.end(), [&](const Action& a) { return a.id == id; });
    return it != catalog_.end() ? &*it : nullptr;
}

QStringList ShortcutController::keysOf(const QString& id) const {
    if (const auto it = custom_.constFind(id); it != custom_.constEnd()) {
        return *it;
    }
    const Action* action = find(id);
    return action != nullptr ? action->defaults : QStringList();
}

void ShortcutController::apply(const QJsonObject& saved) {
    const QJsonObject keysById = saved.value(QStringLiteral("shortcuts")).toObject();
    QStringList taken;
    for (const Action& action : catalog_) {
        const QJsonValue value = keysById.value(action.id);
        if (!value.isArray()) {
            continue;
        }
        QStringList keys;
        for (const auto& entry : value.toArray()) {
            const QString text = normalized(entry.toString());
            if (!text.isEmpty() && !taken.contains(text) && keys.size() < kMaxKeysPerAction) {
                keys.push_back(text);
                taken.push_back(text);
            }
        }
        setKeys(action, keys);
    }
    // A default that a later version of the app added must not fight with a key the user chose
    for (const Action& action : catalog_) {
        if (!custom_.contains(action.id)) {
            QStringList keys = action.defaults;
            keys.removeIf([&](const QString& k) { return taken.contains(k); });
            setKeys(action, keys);
        }
    }
    loaded_ = true;
    Q_EMIT changed();
}

QVariantList ShortcutController::actions() const {
    QVariantList out;
    for (const Action& a : catalog_) {
        out.push_back(QVariantMap{{QStringLiteral("id"), a.id},
                                  {QStringLiteral("group"), a.group},
                                  {QStringLiteral("title"), a.title},
                                  {QStringLiteral("keys"), keysOf(a.id)},
                                  {QStringLiteral("worksInText"), a.worksInText},
                                  {QStringLiteral("whileMulticam"), a.whileMulticam}});
    }
    return out;
}

QVariantMap ShortcutController::labels() const {
    QVariantMap out;
    for (const Action& a : catalog_) {
        const QStringList keys = keysOf(a.id);
        out.insert(a.id, keys.isEmpty() ? QString() : keys.front());
    }
    return out;
}

QVariantList ShortcutController::rows(const QString& search) const {
    const QString wanted = search.trimmed();
    QVariantList out;
    QString group;
    for (const Action& a : catalog_) {
        const QStringList keys = keysOf(a.id);
        const bool shown = wanted.isEmpty() || a.title.contains(wanted, Qt::CaseInsensitive) ||
                           std::any_of(keys.begin(), keys.end(), [&](const QString& k) {
                               return k.contains(wanted, Qt::CaseInsensitive);
                           });
        if (!shown) {
            continue;
        }
        if (a.group != group) {
            group = a.group;
            out.push_back(QVariantMap{{QStringLiteral("header"), true}, {QStringLiteral("title"), group}});
        }
        out.push_back(QVariantMap{{QStringLiteral("header"), false},
                                  {QStringLiteral("id"), a.id},
                                  {QStringLiteral("title"), a.title},
                                  {QStringLiteral("keys"), keys},
                                  {QStringLiteral("isChanged"), custom_.contains(a.id)}});
    }
    return out;
}

QString ShortcutController::keysFromPress(int key, int modifiers) const {
    switch (key) {
    case 0:
    case Qt::Key_unknown:
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
    // These finish or leave things all over the app
    case Qt::Key_Escape:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return {};
    default:
        break;
    }
    Qt::KeyboardModifiers held = Qt::KeyboardModifiers(modifiers) &
                                 (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    // Shift is already part of signs such as "!" and "?"
    if (key > Qt::Key_Space && key < Qt::Key_Escape && !QChar(key).isLetterOrNumber()) {
        held &= ~Qt::ShiftModifier;
    }
    return normalized(QKeySequence(QKeyCombination(held, static_cast<Qt::Key>(key))).toString(QKeySequence::PortableText));
}

QString ShortcutController::usedBy(const QString& keys, const QString& exceptId) const {
    const QString wanted = normalized(keys);
    for (const Action& a : catalog_) {
        if (!wanted.isEmpty() && a.id != exceptId && keysOf(a.id).contains(wanted)) {
            return a.title;
        }
    }
    return {};
}

void ShortcutController::setKeys(const Action& action, const QStringList& keys) {
    if (keys == action.defaults) {
        custom_.remove(action.id);
    } else {
        custom_.insert(action.id, keys);
    }
}

void ShortcutController::release(const QString& keys, const QString& exceptId) {
    for (const Action& a : catalog_) {
        QStringList left = keysOf(a.id);
        if (a.id != exceptId && left.removeAll(keys) > 0) {
            setKeys(a, left);
        }
    }
}

bool ShortcutController::assign(const QString& id, const QString& keys, bool add) {
    const Action* action = find(id);
    const QString text = normalized(keys);
    if (!loaded_ || action == nullptr || text.isEmpty()) {
        return false;
    }
    release(text, id);
    QStringList next = add ? keysOf(id) : QStringList();
    next.removeAll(text);
    next.push_back(text);
    while (next.size() > kMaxKeysPerAction) {
        next.pop_front();
    }
    setKeys(*action, next);
    commit();
    return true;
}

bool ShortcutController::removeKeys(const QString& id, const QString& keys) {
    const Action* action = find(id);
    QStringList next = keysOf(id);
    if (!loaded_ || action == nullptr || next.removeAll(normalized(keys)) == 0) {
        return false;
    }
    setKeys(*action, next);
    commit();
    return true;
}

bool ShortcutController::reset(const QString& id) {
    const Action* action = find(id);
    if (!loaded_ || action == nullptr || !custom_.contains(id)) {
        return false;
    }
    for (const QString& keys : action->defaults) {
        release(keys, id);
    }
    custom_.remove(id);
    commit();
    return true;
}

void ShortcutController::resetAll() {
    if (loaded_ && !custom_.isEmpty()) {
        custom_.clear();
        commit();
    }
}

void ShortcutController::commit() {
    QJsonObject keysById;
    for (auto it = custom_.constBegin(); it != custom_.constEnd(); ++it) {
        keysById.insert(it.key(), QJsonArray::fromStringList(it.value()));
    }
    file_.save({{QStringLiteral("version"), 1}, {QStringLiteral("shortcuts"), keysById}});
    Q_EMIT changed();
}

} // namespace cutpro::app
