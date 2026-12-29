// 檔案日誌（US-32，T-259）：寫檔停住時記日誌與暫停都不停住；檔名、格式、等級、保留天數；
// qFatal、exit()、正常移除都寫完；重複安裝與移除。
#include "gated_sink.h"

#include "../playback/output_fixture.h"
#include "logging/logger.h"

#include <catch2/catch_test_macros.hpp>

#include <QDate>
#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <windows.h>

using namespace std::chrono_literals;
using auralis::core::flushFileLogger;
using auralis::core::formatLogLine;
using auralis::core::installFileLogger;
using auralis::core::installLogSink;
using auralis::core::uninstallFileLogger;
using auralis::test::GatedSink;
using auralis::test::waitUntil;

Q_LOGGING_CATEGORY(lcTest, "auralis.test")

namespace {

/// 測試中途失敗時也移除日誌、還原等級。
struct LoggerGuard {
    ~LoggerGuard() {
        uninstallFileLogger();
        QLoggingCategory::setFilterRules(QString());
        qunsetenv("AURALIS_LOG_LEVEL");
    }
};

QStringList linesOf(const QByteArray& text) {
    return QString::fromUtf8(text)
        .remove(QLatin1Char('\r'))
        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

/// 「[等級] 分類: 內容」；時間或執行緒的格式不對時是空的。
QStringList withoutTime(const QStringList& lines) {
    static const QRegularExpression format(
        QStringLiteral("^\\d{4}-\\d\\d-\\d\\dT\\d\\d:\\d\\d:\\d\\d\\.\\d{3} (\\[[A-Z]+\\]) \\d+ "
                       "(.*)$"));
    QStringList result;
    for (const QString& line : lines) {
        const auto match = format.match(line);
        result.append(match.captured(1) + QLatin1Char(' ') + match.captured(2));
    }
    return result;
}

/// 用另一個控制代碼鎖住檔案從 from 起的範圍，讓那裡的寫入真的失敗。
class TailLock {
public:
    TailLock(const QString& path, qint64 from)
        : m_file(CreateFileW(reinterpret_cast<const wchar_t*>(path.utf16()),
                             GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr)) {
        m_locked = m_file != INVALID_HANDLE_VALUE &&
                   LockFile(m_file, static_cast<DWORD>(from), 0, MAXDWORD, 0);
    }
    ~TailLock() {
        if (m_file != INVALID_HANDLE_VALUE) {
            CloseHandle(m_file); // 鎖也跟著放開
        }
    }
    TailLock(const TailLock&) = delete;
    TailLock& operator=(const TailLock&) = delete;
    bool locked() const { return m_locked; }

private:
    HANDLE m_file;
    bool m_locked = false;
};

QTemporaryDir testDir() {
    return QTemporaryDir(QStringLiteral(AURALIS_TEST_TMP "/logger-XXXXXX"));
}

struct ProbeResult {
    bool ended = false;
    bool success = false;
    QByteArray errorOutput;
};

ProbeResult runProbe(const QString& mode, const QString& path) {
    QProcess process;
    process.start(QStringLiteral(AURALIS_LOGGER_PROBE), {mode, path});
    ProbeResult result;
    result.ended = process.waitForFinished(60000);
    if (!result.ended) {
        process.kill();
        process.waitForFinished();
    }
    result.success = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    result.errorOutput = process.readAllStandardError();
    return result;
}

QtMessageHandler installedHandler() {
    const QtMessageHandler current = qInstallMessageHandler(nullptr);
    qInstallMessageHandler(current);
    return current;
}

} // namespace

TEST_CASE("US-32（T-259）：寫檔停住時記日誌不停住") {
    const LoggerGuard guard;
    const auto out = GatedSink::create(true);
    installLogSink(out->sink());
    qCInfo(lcTest) << "一般";
    REQUIRE(waitUntil([&] { return out->gate.entered.load(); }));
    qCWarning(lcTest) << "警告";
    qCCritical(lcTest) << "錯誤";
    CHECK(out->lines().isEmpty());
    CHECK_FALSE(out->gate.expired.load()); // 記日誌的執行緒沒有等到寫檔返回

    out->gate.release();
    REQUIRE(flushFileLogger());
    CHECK(withoutTime(out->lines()) == QStringList{QStringLiteral("[INFO] auralis.test: 一般"),
                                                   QStringLiteral("[WARN] auralis.test: 警告"),
                                                   QStringLiteral("[ERROR] auralis.test: 錯誤")});
}

TEST_CASE("US-32（T-259）：寫檔停住時按暫停不停住，輸出關閉的那行之後照樣寫") {
    Fixture f;
    f.service.setOutputBackend(std::make_unique<TestBackend>(f.device("a")));
    f.service.playFrom({f.add(QStringLiteral("a"), 5.0)}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() > 200; }));

    const LoggerGuard guard;
    const auto out = GatedSink::create(true);
    installLogSink(out->sink());
    qCInfo(lcTest) << "先卡住寫檔";
    REQUIRE(waitUntil([&] { return out->gate.entered.load(); }));
    f.service.pause();
    CHECK(f.service.state() == State::Paused);
    CHECK_FALSE(out->gate.expired.load());

    out->gate.release();
    REQUIRE(flushFileLogger());
    CHECK(out->lines().filter(QStringLiteral("輸出串流關閉")).size() == 1);
}

TEST_CASE("US-32（T-259）：寫檔時自己記的日誌不排進佇列，不會一直寫下去") {
    const LoggerGuard guard;
    const auto out = GatedSink::create(false);
    installLogSink([inner = out->sink()](const QByteArray& lines) {
        qCWarning(lcTest) << "寫檔失敗";
        inner(lines);
    });
    qCInfo(lcTest) << "一行";
    REQUIRE(flushFileLogger());
    uninstallFileLogger();
    CHECK(withoutTime(out->lines()) == QStringList{QStringLiteral("[INFO] auralis.test: 一行")});
    CHECK(out->batches() == 1);
}

TEST_CASE("US-32（T-259）：日誌的檔名、格式、等級與保留 7 天") {
    const LoggerGuard guard;
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    REQUIRE(QDir(dir.path()).mkpath(QStringLiteral("logs")));
    const auto makeOld = [&](const QString& name, int days) {
        const QString path = dir.filePath(QStringLiteral("logs/") + name);
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.flush();
        REQUIRE(file.setFileTime(QDateTime::currentDateTime().addDays(-days),
                                 QFileDevice::FileModificationTime));
        return path;
    };
    const QString expired = makeOld(QStringLiteral("auralis-2020-01-01.log"), 8);
    const QString kept = makeOld(QStringLiteral("auralis-2020-01-02.log"), 6);

    const auto log = [](const char* level) {
        qputenv("AURALIS_LOG_LEVEL", level);
    };
    log("");
    const QString day = QDate::currentDate().toString(Qt::ISODate);
    const auto path = installFileLogger(dir.path());
    REQUIRE(path.hasValue());
    CHECK(path.value().contains(QStringLiteral("/logs/auralis-") + day.left(8)));
    CHECK_FALSE(QFile::exists(expired));
    CHECK(QFile::exists(kept));
    qCDebug(lcTest) << "不寫";
    qCInfo(lcTest).noquote() << "中文 100%1";
    uninstallFileLogger();
    log("warning");
    REQUIRE(installFileLogger(dir.path()).hasValue());
    qCInfo(lcTest) << "不寫";
    qCWarning(lcTest) << "警告";
    uninstallFileLogger();

    const QByteArray text = readFile(path.value());
    CHECK(text.count("\r\n") == 2);
    CHECK(withoutTime(linesOf(text)) ==
          QStringList{QStringLiteral("[INFO] auralis.test: 中文 100%1"),
                      QStringLiteral("[WARN] auralis.test: 警告")});
}

TEST_CASE("US-32（T-259）：重複安裝時各行都在、順序不變；移除後還原原本的訊息處理") {
    const LoggerGuard guard;
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const QtMessageHandler before = installedHandler();
    uninstallFileLogger(); // 沒有安裝時不做事
    CHECK(installedHandler() == before);

    QString path;
    QStringList expected;
    for (int round = 0; round < 3; ++round) {
        const auto installed = installFileLogger(dir.path());
        REQUIRE(installed.hasValue());
        path = installed.value();
        for (int i = 0; i < 500; ++i) {
            qCInfo(lcTest) << round << i;
            expected.append(QStringLiteral("[INFO] auralis.test: %1 %2").arg(round).arg(i));
        }
    }
    uninstallFileLogger();
    CHECK(installedHandler() == before);
    CHECK(withoutTime(linesOf(readFile(path))) == expected);
    uninstallFileLogger();
    CHECK(installedHandler() == before);

    REQUIRE(installFileLogger(dir.path()).hasValue()); // 移除後可以再安裝
    qCInfo(lcTest) << "再一次";
    uninstallFileLogger();
    CHECK(linesOf(readFile(path)).size() == expected.size() + 1);
}

TEST_CASE("US-32（T-259）：檔案一直寫不進去時不蓋掉已有的日誌，恢復後接著寫") {
    const LoggerGuard guard;
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const auto path = installFileLogger(dir.path());
    REQUIRE(path.hasValue());
    for (int i = 0; i < 20; ++i) {
        qCInfo(lcTest) << "原有" << i;
    }
    REQUIRE(flushFileLogger());
    const QByteArray before = readFile(path.value());
    REQUIRE(linesOf(before).size() == 20);
    {
        // 鎖住檔尾以後的範圍：寫檔像磁碟滿一樣失敗，已有的內容仍然寫得進去
        const TailLock lock(path.value(), before.size());
        REQUIRE(lock.locked());
        for (int i = 0; i < 4; ++i) {
            qCInfo(lcTest) << "失敗" << i;
            REQUIRE(flushFileLogger()); // 一次一批
        }
        CHECK(QFileInfo(path.value()).size() == before.size()); // 真的沒寫進去
    }
    qCInfo(lcTest) << "恢復";
    uninstallFileLogger();
    const QByteArray after = readFile(path.value());
    CHECK(after.startsWith(before));
    CHECK(linesOf(after).last().endsWith(QStringLiteral("恢復")));
}

TEST_CASE("US-32（T-259）：別的程式也在寫同一個日誌檔時，不蓋掉它寫的") {
    const LoggerGuard guard;
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const auto path = installFileLogger(dir.path());
    REQUIRE(path.hasValue());
    QStringList expected;
    for (int i = 0; i < 3; ++i) {
        qCInfo(lcTest).noquote() << QStringLiteral("這裡 %1").arg(i);
        REQUIRE(flushFileLogger());
        QFile other(path.value());
        REQUIRE(other.open(QIODevice::Append));
        other.write(formatLogLine(QtInfoMsg, "other", QStringLiteral("別的 %1").arg(i)));
        other.close();
        expected << QStringLiteral("[INFO] auralis.test: 這裡 %1").arg(i)
                 << QStringLiteral("[INFO] other: 別的 %1").arg(i);
    }
    uninstallFileLogger();
    CHECK(withoutTime(linesOf(readFile(path.value()))) == expected);
}

TEST_CASE("US-32（T-259）：正常移除時檔案寫完，stderr 照樣輸出同樣的內容") {
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const ProbeResult result = runProbe(QStringLiteral("file"), dir.path());
    REQUIRE(result.ended);
    CHECK(result.success);
    const QFileInfoList files =
        QDir(dir.filePath(QStringLiteral("logs"))).entryInfoList(QDir::Files);
    REQUIRE(files.size() == 1);
    const QStringList lines = linesOf(readFile(files.first().absoluteFilePath()));
    REQUIRE(lines.size() == 201);
    CHECK(lines.last().contains(QStringLiteral("最後一行")));
    CHECK(linesOf(result.errorOutput) == lines);
}

TEST_CASE("US-32（T-259）：qFatal 結束程式前寫完，包括前面排隊的") {
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("fatal.log"));
    const ProbeResult result = runProbe(QStringLiteral("fatal"), path);
    REQUIRE(result.ended);
    CHECK_FALSE(result.success);
    const QStringList lines = withoutTime(linesOf(readFile(path)));
    REQUIRE(lines.size() == 201);
    CHECK(lines.last() == QStringLiteral("[FATAL] auralis.probe: 嚴重錯誤"));
}

TEST_CASE("US-32（T-259）：寫檔永遠不返回時，qFatal 到時限仍然結束程式") {
    const ProbeResult result = runProbe(QStringLiteral("fatal-stuck"), QStringLiteral("-"));
    CHECK(result.ended);
    CHECK_FALSE(result.success);
}

TEST_CASE("US-32（T-259）：沒有移除就 exit() 時也寫完") {
    const QTemporaryDir dir = testDir();
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("exit.log"));
    const ProbeResult result = runProbe(QStringLiteral("exit"), path);
    REQUIRE(result.ended);
    CHECK(result.success);
    CHECK(linesOf(readFile(path)).size() == 200);
}
