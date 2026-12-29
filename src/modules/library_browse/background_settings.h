#pragma once

#include <auralis/module_settings.h>

#include <QHash>
#include <QSet>
#include <QThreadPool>

#include <mutex>

namespace auralis::mod::lib {

/// 在背景寫檔的 ModuleSettings：讀取馬上看得到新值，寫回 settings.ini 在自己的工作執行緒做。
/// 每次寫入都要同步存一次檔，磁碟忙時要 0.1 到 2 秒，會卡住切頁這類每次都存設定的動作（AC-37-8）。
/// - 還沒寫的同一個鍵只寫最後的值。
/// - flush()（模組停止時）與解構會等寫完，最後的值不會掉。
/// 執行緒：可以在任何執行緒呼叫。inner 要活得比這個物件久。
class BackgroundSettings final : public ModuleSettings {
public:
    explicit BackgroundSettings(ModuleSettings& inner);
    ~BackgroundSettings() override;

    QVariant value(const QString& key, const QVariant& defaultValue = {}) const override;
    void setValue(const QString& key, const QVariant& value) override;
    bool contains(const QString& key) const override;
    void remove(const QString& key) override;

    /// 等還沒寫的都寫完。
    void flush();

private:
    void change(const QString& key, const QVariant& value);
    void writeOne();

    ModuleSettings& m_inner;
    mutable std::mutex m_mutex;
    QHash<QString, QVariant> m_values; ///< 還沒寫好的值；無效的 QVariant＝要刪掉的鍵
    QSet<QString> m_waiting;           ///< 還沒開始寫的鍵
    QThreadPool m_pool;
};

} // namespace auralis::mod::lib
