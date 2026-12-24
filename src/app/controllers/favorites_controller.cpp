#include "controllers/favorites_controller.h"

#include <QJsonArray>
#include <QVariantMap>

namespace cutpro::app {

namespace {

const QStringList kKinds{QStringLiteral("effect"), QStringLiteral("filter"), QStringLiteral("transition"),
                         QStringLiteral("sound"), QStringLiteral("sticker")};

} // namespace

FavoritesController::FavoritesController(const std::filesystem::path& appDataRoot, QObject* parent)
    : QObject(parent), file_(appDataRoot / "favorites.json") {
    file_.load([this](const QJsonObject& saved) { apply(saved); });
}

void FavoritesController::apply(const QJsonObject& saved) {
    for (const QString& kind : kKinds) {
        QStringList list;
        for (const auto& entry : saved.value(kind).toArray()) {
            const QString id = entry.toString();
            if (!id.isEmpty() && !list.contains(id) && list.size() < kMaxPerKind) {
                list.push_back(id);
            }
        }
        ids_.insert(kind, list);
    }
    loaded_ = true;
    ++revision_;
    Q_EMIT changed();
}

bool FavoritesController::has(const QString& kind, const QString& id) const {
    const auto it = ids_.constFind(kind);
    return it != ids_.constEnd() && it->contains(id);
}

bool FavoritesController::toggle(const QString& kind, const QString& id) {
    if (!loaded_ || id.isEmpty() || !kKinds.contains(kind)) {
        return false;
    }
    QStringList& list = ids_[kind];
    if (!list.removeOne(id)) {
        list.push_front(id);
        while (list.size() > kMaxPerKind) {
            list.pop_back();
        }
    }
    ++revision_;
    Q_EMIT changed();
    save();
    return true;
}

QVariantList FavoritesController::pick(const QString& kind, const QVariantList& items) const {
    QVariantList out;
    for (const QVariant& item : items) {
        if (has(kind, item.toMap().value(QStringLiteral("id")).toString())) {
            out.push_back(item);
        }
    }
    return out;
}

void FavoritesController::save() {
    QJsonObject content{{QStringLiteral("version"), 1}};
    for (auto it = ids_.constBegin(); it != ids_.constEnd(); ++it) {
        content.insert(it.key(), QJsonArray::fromStringList(it.value()));
    }
    file_.save(content);
}

} // namespace cutpro::app
