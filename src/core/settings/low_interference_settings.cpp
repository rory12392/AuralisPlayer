#include "settings/low_interference_settings.h"

#include <QSettings>

#include <algorithm>
#include <initializer_list>

namespace auralis::core {

namespace {

// 鍵名照 <段>/<camelCase>
struct BoolKey {
    const char* key;
    bool fallback;
};

struct IntKey {
    const char* key;
    int fallback;
    std::initializer_list<int> allowed;

    bool accepts(int value) const {
        return std::find(allowed.begin(), allowed.end(), value) != allowed.end();
    }
};

constexpr BoolKey kMode{"core/lowInterference", false};
/// 順序和 LowInterferenceSettings::Item 相同。
constexpr std::array<BoolKey, 5> kItems{{{"core/memoryPlayback", false},
                                         {"core/deferBackground", false},
                                         {"core/powerThrottlingOff", true},
                                         {"core/preventSleep", true},
                                         {"core/raisePriority", false}}};
const IntKey kMemoryPlaybackLimit{
    "core/memoryPlaybackLimitMiB", 2048, {512, 1024, 2048, 4096, 8192}};
const IntKey kDecodeAhead{"core/decodeAheadMs", 500, {500, 1000, 2000}};
const IntKey kDeviceBuffer{"core/deviceBufferMs", 0, {0, 20, 50, 100}};

/// 只收 true、false、1、0：QVariant::toBool() 會把不認得的文字當成 true。
bool readBool(const QSettings& settings, const BoolKey& key) {
    const QString text = settings.value(QLatin1String(key.key)).toString();
    if (text == QLatin1String("true") || text == QLatin1String("1")) {
        return true;
    }
    if (text == QLatin1String("false") || text == QLatin1String("0")) {
        return false;
    }
    return key.fallback;
}

int readInt(const QSettings& settings, const IntKey& key) {
    bool ok = false;
    const int value = settings.value(QLatin1String(key.key)).toString().toInt(&ok);
    return ok && key.accepts(value) ? value : key.fallback;
}

/// 值不同才寫；寫了回傳 true。QSettings 解構時存檔。
template <typename T>
bool store(const QString& settingsPath, const char* key, T& current, T value) {
    if (current == value) {
        return false;
    }
    current = value;
    QSettings settings(settingsPath, QSettings::IniFormat);
    settings.setValue(QLatin1String(key), value);
    return true;
}

} // namespace

LowInterferenceSettings::LowInterferenceSettings(QString settingsPath, QObject* parent)
    : QObject(parent), m_settingsPath(std::move(settingsPath)) {
    const QSettings settings(m_settingsPath, QSettings::IniFormat);
    m_mode = readBool(settings, kMode);
    for (size_t i = 0; i < kItems.size(); ++i) {
        m_items[i] = readBool(settings, kItems[i]);
    }
    m_memoryPlaybackLimitMiB = readInt(settings, kMemoryPlaybackLimit);
    m_decodeAheadMs = readInt(settings, kDecodeAhead);
    m_deviceBufferMs = readInt(settings, kDeviceBuffer);
}

void LowInterferenceSettings::setMode(bool on) {
    if (store(m_settingsPath, kMode.key, m_mode, on)) {
        emit changed();
    }
}

bool LowInterferenceSettings::setting(Item item) const {
    return m_items[static_cast<size_t>(item)];
}

void LowInterferenceSettings::setSetting(Item item, bool on) {
    const auto index = static_cast<size_t>(item);
    if (store(m_settingsPath, kItems[index].key, m_items[index], on)) {
        emit changed();
    }
}

void LowInterferenceSettings::setMemoryPlaybackLimitMiB(int value) {
    if (kMemoryPlaybackLimit.accepts(value) &&
        store(m_settingsPath, kMemoryPlaybackLimit.key, m_memoryPlaybackLimitMiB, value)) {
        emit changed();
    }
}

void LowInterferenceSettings::setDecodeAheadMs(int value) {
    if (kDecodeAhead.accepts(value) &&
        store(m_settingsPath, kDecodeAhead.key, m_decodeAheadMs, value)) {
        emit changed();
    }
}

void LowInterferenceSettings::setDeviceBufferMs(int value) {
    if (kDeviceBuffer.accepts(value) &&
        store(m_settingsPath, kDeviceBuffer.key, m_deviceBufferMs, value)) {
        emit changed();
    }
}

} // namespace auralis::core
