#pragma once

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace auralis::ui {

/// 設定頁（S-16）的分區清單，設定頁與指令面板的「開啟設定：<分區名>」共用。QML 以單例
/// SettingsCatalog 取用。每一項是 { id, title }：音樂資料夾 → 輸出 → 播放 → 各模組的分區 →
/// 外掛 → 外觀 → 關於。核心分區的標題要和那一區自己的標題相同（tst_command_palette 會比對）。
// 由 QML 引擎建立的單例，型別註冊會繼承它，所以不能標 final
class SettingsCatalog : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    /// moduleSections 是 UiRegistry.settingsSections（依 order 排好）。
    Q_INVOKABLE QVariantList sections(const QVariantList& moduleSections) const {
        return merged(moduleSections);
    }
    static QVariantList merged(const QVariantList& moduleSections);
};

} // namespace auralis::ui
