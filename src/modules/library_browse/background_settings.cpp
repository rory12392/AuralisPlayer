#include "background_settings.h"

namespace auralis::mod::lib {

BackgroundSettings::BackgroundSettings(ModuleSettings& inner) : m_inner(inner) {
    // 一次寫一個，後設的值不會被先設的蓋掉
    m_pool.setMaxThreadCount(1);
}

BackgroundSettings::~BackgroundSettings() {
    flush();
}

QVariant BackgroundSettings::value(const QString& key, const QVariant& defaultValue) const {
    {
        const std::lock_guard lock(m_mutex);
        if (const auto it = m_values.constFind(key); it != m_values.cend()) {
            return it->isValid() ? *it : defaultValue;
        }
    }
    return m_inner.value(key, defaultValue);
}

void BackgroundSettings::setValue(const QString& key, const QVariant& value) {
    change(key, value);
}

bool BackgroundSettings::contains(const QString& key) const {
    {
        const std::lock_guard lock(m_mutex);
        if (const auto it = m_values.constFind(key); it != m_values.cend()) {
            return it->isValid();
        }
    }
    return m_inner.contains(key);
}

void BackgroundSettings::remove(const QString& key) {
    change(key, {});
}

void BackgroundSettings::flush() {
    m_pool.waitForDone();
}

void BackgroundSettings::change(const QString& key, const QVariant& value) {
    {
        const std::lock_guard lock(m_mutex);
        m_values.insert(key, value);
        m_waiting.insert(key);
    }
    m_pool.start([this] { writeOne(); });
}

void BackgroundSettings::writeOne() {
    QString key;
    QVariant value;
    {
        const std::lock_guard lock(m_mutex);
        if (m_waiting.isEmpty()) {
            return; // 同一個鍵連續改：前一次已經寫了最後的值
        }
        key = *m_waiting.cbegin();
        m_waiting.remove(key);
        value = m_values.value(key);
    }
    if (value.isValid()) {
        m_inner.setValue(key, value);
    } else {
        m_inner.remove(key);
    }
    const std::lock_guard lock(m_mutex);
    if (!m_waiting.contains(key)) {
        m_values.remove(key); // 寫好了，之後從檔案讀
    }
}

} // namespace auralis::mod::lib
