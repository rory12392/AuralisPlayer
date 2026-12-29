#include "shell/settings_catalog.h"

#include <QVariantMap>

namespace auralis::ui {

QVariantList SettingsCatalog::merged(const QVariantList& moduleSections) {
    const auto entry = [](const QString& id, const QString& title) {
        return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("title"), title}};
    };
    QVariantList list{entry(QStringLiteral("library"), tr("音樂資料夾")),
                      entry(QStringLiteral("output"), tr("輸出")),
                      entry(QStringLiteral("playback"), tr("播放"))};
    for (const QVariant& section : moduleSections) {
        const QVariantMap map = section.toMap();
        list.append(entry(map.value(QStringLiteral("id")).toString(),
                          map.value(QStringLiteral("title")).toString()));
    }
    list.append(entry(QStringLiteral("plugins"), tr("外掛")));
    list.append(entry(QStringLiteral("appearance"), tr("外觀")));
    list.append(entry(QStringLiteral("about"), tr("關於")));
    return list;
}

} // namespace auralis::ui
