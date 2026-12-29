#include "startup_error.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include <algorithm>

#include <windows.h>

namespace auralis::app {

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(StartupError)
};

/// 資料庫旁邊的升級備份（<資料庫檔名>.bak-v<版本>）裡，這一版開得了的最新一份的檔名；沒有時為空。
QString newestUsableBackup(const QFileInfo& database, int supportedVersion) {
    const QString prefix = database.fileName() + QStringLiteral(".bak-v");
    int newest = 0;
    for (const QString& name :
         database.absoluteDir().entryList({prefix + QLatin1Char('*')}, QDir::Files)) {
        const int version = name.mid(prefix.size()).toInt(); // 不是數字時是 0
        if (version <= supportedVersion) {
            newest = std::max(newest, version);
        }
    }
    return newest > 0 ? prefix + QString::number(newest) : QString();
}

} // namespace

QString databaseErrorText(const core::MigrationResult& result, const QString& databasePath,
                          int supportedVersion, const QString& logPath) {
    const QFileInfo database(databasePath);
    const QString folder = Text::tr("資料夾：") + QDir::toNativeSeparators(database.absolutePath());
    const QString gap = QStringLiteral("\n\n");
    if (!result.databaseTooNew()) {
        return Text::tr("無法開啟或升級音樂庫資料庫。") + gap + Text::tr("原因：") +
               result.error().message + gap + folder + QLatin1Char('\n') + Text::tr("日誌檔：") +
               QDir::toNativeSeparators(logPath);
    }
    const QString text =
        Text::tr("音樂庫資料庫是由較新版本的 AuralisPlayer 建立的，這一版無法開啟。"
                 "請改用較新的版本。") +
        gap;
    const QString backup = newestUsableBackup(database, supportedVersion);
    if (backup.isEmpty()) {
        return text + folder;
    }
    return text +
           Text::tr("若要繼續用這一版，可以把備份檔還原成 library.db，但會失去升級後新增的資料。") +
           gap + folder + QLatin1Char('\n') + Text::tr("備份檔：") + backup;
}

void showStartupError(const QString& text) {
    const QString title = Text::tr("AuralisPlayer 無法啟動");
    MessageBoxW(nullptr, reinterpret_cast<const wchar_t*>(text.utf16()),
                reinterpret_cast<const wchar_t*>(title.utf16()),
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

} // namespace auralis::app
