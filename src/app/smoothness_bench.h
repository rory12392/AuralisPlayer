#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

class QQuickWindow;

namespace auralis::core {
struct CoreServices;
}

namespace auralis::app {

/// 開發建置的 --self-check --bench-smoothness（AC-37-8）。
struct SmoothnessOptions {
    /// 每秒捲動的像素：快速捲動，封面牆約一秒 25 列、曲目清單約一秒 100 列。
    static constexpr int kDefaultSpeed = 6000;

    /// 量哪個音樂資料夾（加進音樂庫、掃描完再量）；空的表示不量。
    QString library;
    /// 量哪一部分（smoothnessParts）：捲動、清單與播放鍵、切頁、指令面板、啟動與記憶體。分開量，視窗每次才不會開太久。
    QString part;
    /// 量的時候用 Capture 後端播放這個資料夾的檔案，並回報欠載次數；空的表示不播。
    QString play;
    int speed = kDefaultSpeed;
};

/// 認得的 part。
inline QStringList smoothnessParts() {
    return {QStringLiteral("scroll"), QStringLiteral("keys"), QStringLiteral("pages"),
            QStringLiteral("palette"), QStringLiteral("startup")};
}

/// 在 window 上量 options.part，做完（或量不到、視窗被關掉）時以結果呼叫 done。
/// 量不到時結果有 error 欄位。sinceStart 從 main 開始計時。
/// 在主視窗建立好、模組啟動後、進入事件迴圈前或之後呼叫都可以；只能在 UI 執行緒呼叫。
void startSmoothnessBench(QQuickWindow* window, core::CoreServices& services,
                          const SmoothnessOptions& options, const QElapsedTimer& sinceStart,
                          std::function<void(QJsonObject)> done);

} // namespace auralis::app
