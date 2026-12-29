#pragma once

#include <QElapsedTimer>
#include <QMetaObject>
#include <QtTypes>

#include <functional>
#include <memory>
#include <vector>

class QQuickWindow;

namespace auralis::app {

/// 記下視窗每一次換幀的時間（流暢度量測用）。時間在繪圖執行緒換好幀的當下記，不經 UI 執行緒排隊，
/// 所以 UI 執行緒忙的時候也準。物件本身只能在 UI 執行緒使用。
class FrameProbe {
public:
    explicit FrameProbe(QQuickWindow* window);
    ~FrameProbe();
    FrameProbe(const FrameProbe&) = delete;
    FrameProbe& operator=(const FrameProbe&) = delete;

    qint64 nowNs() const;

    /// 開始與結束記錄相鄰兩次換幀的間隔（奈秒）。
    void startRecording();
    std::vector<qint64> stopRecording();

    /// 等一串條件依序成立：每一個都記「條件成立後第一個同步進場景、而且已經換出去的幀」的時間。
    /// 條件在 UI 執行緒、每一幀同步之前檢查；前一個成立才檢查下一個，同一幀可以連續成立。
    void watch(std::vector<std::function<bool()>> conditions);
    /// 全部都換出去了。
    bool reached() const;
    /// 每個條件換幀的時間（nowNs 的時間軸）；還沒到的是 -1。
    std::vector<qint64> reachedNs() const;

private:
    struct State;
    std::shared_ptr<State> m_state;
    std::vector<QMetaObject::Connection> m_connections;
};

} // namespace auralis::app
