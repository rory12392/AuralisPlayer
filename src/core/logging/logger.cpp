#include "logging/logger.h"

#include "library/file_enumerator.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>

#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <windows.h>

#include <fcntl.h>
#include <io.h>

namespace auralis::core {

namespace {

constexpr int kLogRetentionDays = 7;

std::mutex g_mutex; // 只保護下面這個指標，不在裡面等寫檔
std::shared_ptr<LogWriter> g_writer;
QtMessageHandler g_previous = nullptr;

/// 沒走到 main 結尾的 exit() 也寫完佇列（外掛呼叫的，只有和主程式共用同一份 C 執行階段時才會走到
/// 這裡）；要比上面的變數早解構，所以放在後面。
struct DrainAtExit {
    ~DrainAtExit() { uninstallFileLogger(); }
} g_drainAtExit;

std::shared_ptr<LogWriter> currentWriter() {
    const std::lock_guard lock(g_mutex);
    return g_writer;
}

void writeToStderr(const QByteArray& lines) {
    std::fwrite(lines.constData(), 1, static_cast<size_t>(lines.size()), stderr);
}

void handler(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    const QByteArray line = formatLogLine(type, context.category, message);
    // 寫檔時 Qt 自己記的（例：寫檔失敗）不再排進佇列，不然會一直寫下去
    const auto writer = LogWriter::onWriterThread() ? nullptr : currentWriter();
    if (!writer || !writer->push(line, type != QtDebugMsg && type != QtInfoMsg)) {
        writeToStderr(line);
        return;
    }
    if (type == QtFatalMsg) {
        writer->waitWritten(kLogDrainLimit); // 返回後 Qt 就結束程式
    }
}

void applyLevel(const QString& level) {
    // Qt 的規則：比設定等級低的類別關掉
    QString rules;
    if (level == u"error") {
        rules = QStringLiteral("*.debug=false\n*.info=false\n*.warning=false");
    } else if (level == u"warning") {
        rules = QStringLiteral("*.debug=false\n*.info=false");
    } else if (level == u"debug") {
        rules = QStringLiteral("*.debug=true");
    } else {
        rules = QStringLiteral("*.debug=false\n*.info=true");
    }
    QLoggingCategory::setFilterRules(rules);
}

void removeOldLogs(const QDir& dir) {
    const QDateTime cutoff = QDateTime::currentDateTime().addDays(-kLogRetentionDays);
    const auto files = dir.entryInfoList({QStringLiteral("auralis-*.log")}, QDir::Files);
    for (const QFileInfo& info : files) {
        if (info.lastModified() < cutoff) {
            QFile::remove(info.absoluteFilePath());
        }
    }
}

/// 只要附加的權限：每次寫入都由 Windows 接在當時的檔尾，任何時候都蓋不到已有的內容。
/// QFile 自己的 Append 只在開檔時移到檔尾，前一個程式還在寫完剩下的日誌時會互相蓋掉。
/// 失敗時 GetLastError() 是原因。
bool openAppendOnly(QFile& file, const QString& path) {
    const std::wstring native = toLongPath(QDir::toNativeSeparators(path));
    const HANDLE handle = CreateFileW(
        native.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_APPEND);
    if (fd == -1) {
        CloseHandle(handle);
        SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        return false;
    }
    return file.open(fd, QIODevice::Append | QIODevice::Text, QFileDevice::AutoCloseHandle);
}

} // namespace

Result<QString> installFileLogger(const QString& dataDir) {
    QDir dir(dataDir + QStringLiteral("/logs"));
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        return Error{QStringLiteral("無法建立日誌資料夾：") + dir.absolutePath(), 0,
                     QStringLiteral("QDir::mkpath")};
    }
    removeOldLogs(dir);

    const QString path = dir.absoluteFilePath(
        QStringLiteral("auralis-%1.log").arg(QDate::currentDate().toString(Qt::ISODate)));
    auto file = std::make_shared<QFile>();
    if (!openAppendOnly(*file, path)) {
        const DWORD code = GetLastError();
        return Error{QStringLiteral("無法開啟日誌檔：") + path + QStringLiteral("（") +
                         qt_error_string(static_cast<int>(code)) + QStringLiteral("）"),
                     HRESULT_FROM_WIN32(code), QStringLiteral("CreateFileW")};
    }

    applyLevel(qEnvironmentVariable("AURALIS_LOG_LEVEL").trimmed().toLower());
    installLogSink([file = std::move(file)](const QByteArray& lines) {
        file->write(lines);
        file->flush();
        writeToStderr(lines);
    });
    return path;
}

void installLogSink(LogSink sink) {
    const auto writer = std::make_shared<LogWriter>(std::move(sink));
    std::shared_ptr<LogWriter> old;
    {
        const std::lock_guard lock(g_mutex);
        old = std::exchange(g_writer, writer);
    }
    const QtMessageHandler previous = qInstallMessageHandler(handler);
    if (previous != handler) {
        g_previous = previous;
    }
    // 前一個寫完才開始寫新的，順序不變；這段時間記的在新的佇列裡等
    if (old) {
        old->stop(kLogDrainLimit);
    }
    writer->start();
}

bool flushFileLogger(std::chrono::milliseconds limit) {
    const auto writer = currentWriter();
    return !writer || writer->waitWritten(limit);
}

void uninstallFileLogger() {
    std::shared_ptr<LogWriter> writer;
    {
        const std::lock_guard lock(g_mutex);
        if (!g_writer) {
            return;
        }
        qInstallMessageHandler(g_previous);
        writer = std::exchange(g_writer, nullptr);
    }
    writer->stop(kLogDrainLimit);
}

} // namespace auralis::core
