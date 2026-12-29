#pragma once

#include "frame_probe.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QString>
#include <Qt>

#include <functional>
#include <memory>
#include <vector>

class QQuickItem;
class QQuickWindow;

namespace auralis::core {
struct CoreServices;
}

namespace auralis::app {

struct KeyPress {
    int key = 0;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    QString text = {};
};

/// 一項回應時間的紀錄；第一次是暖機。
struct ResponseSeries {
    QString name;
    std::vector<double> ms = {};
    /// 其中按鍵處理函式花的時間（當場做完的部分）；剩下的是排版、同步與繪圖。
    std::vector<double> handlerMs = {};
    int timeouts = 0;

    /// limitMs 是 0 時不判定有沒有達標。
    QJsonObject json(double limitMs) const;
};

/// 流暢度量測共用的動作：等待、找元件、送按鍵並量到畫面換出去、用 Capture 後端播放。
/// 等待用巢狀的事件迴圈，畫面照常更新；視窗被關掉之後每個等待都馬上返回。只能在 UI 執行緒用。
class SmoothnessRunner {
public:
    SmoothnessRunner(QQuickWindow* window, core::CoreServices& services);

    QQuickWindow* window() const { return m_window; }
    core::CoreServices& services() const { return m_services; }
    FrameProbe& probe() { return m_probe; }

    bool closed() const { return *m_closed; }
    /// 第一個錯誤；空的表示沒有。
    QString error() const;
    void fail(const QString& error);

    void wait(int ms) const;
    bool waitUntil(const std::function<bool()>& condition, int timeoutMs) const;

    QQuickItem* item(const char* name) const;
    /// 清單看得到、而且有內容。
    bool shown(const char* name) const;
    /// 等清單出現、筆數不再增加（分批載入完）；等不到時記下錯誤。
    bool ready(const char* name);
    /// 按鍵只送到使用中的視窗，和實際操作一樣；拿不到焦點時記下錯誤。
    bool activate();

    /// 送出一次按鍵（按下＋放開）。
    void send(const KeyPress& key) const;
    /// 等畫面靜下來、送出按鍵，等 conditions 依序成立並換出去；每個條件的時間加進對應的 series。
    /// 視窗失去焦點（有人在用電腦）或開太久時記下錯誤，不再量下去。
    void press(const KeyPress& key, std::vector<std::function<bool()>> conditions,
               const std::vector<ResponseSeries*>& series);

    /// 用 Capture 後端（不開實體裝置）依序播放資料夾裡的檔案；播不出來時記下錯誤。
    bool beginPlaying(const QString& folder);
    /// 停止播放，回傳這段期間的欠載次數與最低水位。
    QJsonObject endPlaying();

private:
    /// 記下錯誤，之後的等待與按鍵都馬上返回。
    void stop(const QString& error);

    QQuickWindow* m_window;
    core::CoreServices& m_services;
    std::shared_ptr<bool> m_closed = std::make_shared<bool>(false);
    FrameProbe m_probe;
    QElapsedTimer m_opened;
    QElapsedTimer m_played;
    QString m_error;
};

} // namespace auralis::app
