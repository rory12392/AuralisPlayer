#pragma once

#include <QObject>
#include <QString>

#include <array>

namespace auralis::core {

/// 低干擾播放的設定（US-32），記在 settings.ini 的 core/ 段，重新啟動後沿用。這裡是這些鍵唯一的
/// 讀寫處，各功能的類別只收設定值。建立時讀一次；壞值（讀不成該型別或不在合法值裡）當成預設值，
/// 不改寫檔案。寫入立刻存檔。執行緒：UI 執行緒。
class LowInterferenceSettings final : public QObject {
    Q_OBJECT

public:
    /// 總開關（低干擾模式）涵蓋的五項。
    enum class Item {
        MemoryPlayback,
        DeferBackground,
        PowerThrottlingOff,
        PreventSleep,
        RaisePriority
    };
    Q_ENUM(Item)

    explicit LowInterferenceSettings(QString settingsPath, QObject* parent = nullptr);

    /// 總開關。改它不動各項自己的設定。
    bool mode() const { return m_mode; }
    void setMode(bool on);

    /// 該項自己的設定（不看總開關）。
    bool setting(Item item) const;
    void setSetting(Item item, bool on);
    /// 實際生效：總開關或該項自己的設定。
    bool effective(Item item) const { return m_mode || setting(item); }

    // 以下三個數值不受總開關影響。寫入不合法的值時不做事。

    /// 記憶體播放的單檔上限（MiB）：512、1024、2048（預設）、4096、8192。
    int memoryPlaybackLimitMiB() const { return m_memoryPlaybackLimitMiB; }
    void setMemoryPlaybackLimitMiB(int value);
    /// 解碼超前量（毫秒）：500（預設）、1000、2000。
    int decodeAheadMs() const { return m_decodeAheadMs; }
    void setDecodeAheadMs(int value);
    /// WASAPI 獨占的裝置緩衝（毫秒）：0（裝置預設，預設）、20、50、100。
    int deviceBufferMs() const { return m_deviceBufferMs; }
    void setDeviceBufferMs(int value);

signals:
    /// 任何一個值改了（已經存檔）；設成原本的值時不發。
    void changed();

private:
    QString m_settingsPath;
    bool m_mode = false;
    std::array<bool, 5> m_items{};
    int m_memoryPlaybackLimitMiB = 0;
    int m_decodeAheadMs = 0;
    int m_deviceBufferMs = 0;
};

} // namespace auralis::core
