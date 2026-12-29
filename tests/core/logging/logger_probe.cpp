// 日誌測試用的子行程（US-32，T-259）：qFatal 與 exit() 會結束行程，所以另外開一個來測。
// 用法：auralis_logger_probe <模式> <路徑>
//   file        installFileLogger(路徑)，記幾行後正常移除
//   fatal       寫檔很慢，記 200 行後 qFatal
//   exit        寫檔很慢，記 200 行後直接 exit(0)，沒有移除
//   fatal-stuck 寫檔永遠不返回，qFatal 仍然要結束
#include "logging/logger.h"

#include <QFile>
#include <QLoggingCategory>

#include <cstdlib>
#include <memory>
#include <thread>

#include <crtdbg.h>

using namespace std::chrono_literals;

Q_LOGGING_CATEGORY(lcProbe, "auralis.probe")

namespace {

void logLines() {
    for (int i = 0; i < 200; ++i) {
        qCInfo(lcProbe) << "第" << i << "行";
    }
}

} // namespace

int main(int argc, char* argv[]) {
    // qFatal 最後呼叫 abort：不跳對話框、不送錯誤報告
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    if (argc != 3) {
        return 2;
    }
    const QByteArray mode = argv[1];
    const QString path = QString::fromLocal8Bit(argv[2]);

    if (mode == "file") {
        if (!auralis::core::installFileLogger(path)) {
            return 2;
        }
        logLines();
        qCWarning(lcProbe) << "最後一行";
        auralis::core::uninstallFileLogger();
        return 0;
    }
    if (mode == "fatal-stuck") {
        auralis::core::installLogSink(
            [](const QByteArray&) { std::this_thread::sleep_for(std::chrono::hours(1)); });
        logLines();
        qCFatal(lcProbe) << "嚴重錯誤";
    }

    auto file = std::make_shared<QFile>(path);
    if (!file->open(QIODevice::WriteOnly)) {
        return 2;
    }
    // 每批先停一下：呼叫端沒有等的話，行程結束時檔案還是空的
    auralis::core::installLogSink([file](const QByteArray& lines) {
        std::this_thread::sleep_for(300ms);
        file->write(lines);
        file->flush();
    });
    logLines();
    if (mode == "fatal") {
        qCFatal(lcProbe) << "嚴重錯誤";
    }
    std::exit(0);
}
