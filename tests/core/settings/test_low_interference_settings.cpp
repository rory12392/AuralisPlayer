// 低干擾播放的設定（US-32）：每個 core/ 鍵的預設、壞值、寫檔後重新讀取，總開關與各項的實際生效。
#include "settings/low_interference_settings.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <vector>

using auralis::core::LowInterferenceSettings;
using Item = LowInterferenceSettings::Item;

namespace {

struct BoolCase {
    const char* key;
    bool fallback;
    bool (*get)(const LowInterferenceSettings&);
    void (*set)(LowInterferenceSettings&, bool);
};

template <Item item> constexpr BoolCase itemCase(const char* key, bool fallback) {
    return {key, fallback, [](const LowInterferenceSettings& s) { return s.setting(item); },
            [](LowInterferenceSettings& s, bool on) {
                s.setSetting(item, on);
            }};
}

const std::vector<BoolCase> kBools{
    {"lowInterference", false, [](const LowInterferenceSettings& s) { return s.mode(); },
     [](LowInterferenceSettings& s, bool on) {
         s.setMode(on);
     }},
    itemCase<Item::MemoryPlayback>("memoryPlayback", false),
    itemCase<Item::DeferBackground>("deferBackground", false),
    itemCase<Item::PowerThrottlingOff>("powerThrottlingOff", true),
    itemCase<Item::PreventSleep>("preventSleep", true),
    itemCase<Item::RaisePriority>("raisePriority", false),
};

struct IntCase {
    const char* key;
    int fallback;
    std::vector<int> allowed;
    std::vector<const char*> bad;
    int (LowInterferenceSettings::*get)() const;
    void (LowInterferenceSettings::*set)(int);
};

const std::vector<IntCase> kInts{
    {"memoryPlaybackLimitMiB",
     2048,
     {512, 1024, 2048, 4096, 8192},
     {"0", "513", "-512", "16384", "很多", ""},
     &LowInterferenceSettings::memoryPlaybackLimitMiB,
     &LowInterferenceSettings::setMemoryPlaybackLimitMiB},
    {"decodeAheadMs",
     500,
     {500, 1000, 2000},
     {"0", "750", "-500", "1000.5", "abc", ""},
     &LowInterferenceSettings::decodeAheadMs,
     &LowInterferenceSettings::setDecodeAheadMs},
    {"deviceBufferMs",
     0,
     {0, 20, 50, 100},
     {"1", "-20", "200", "abc", ""},
     &LowInterferenceSettings::deviceBufferMs,
     &LowInterferenceSettings::setDeviceBufferMs},
};

struct SettingsFile {
    SettingsFile() { REQUIRE(dir.isValid()); }
    /// 手改設定檔：core/ 段只有這一個鍵。
    QByteArray write(const char* key, const char* value) const {
        const QByteArray text = QByteArrayLiteral("[core]\n") + key + '=' + value + '\n';
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(text);
        return text;
    }
    QByteArray read() const {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    }

    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) +
                      QStringLiteral("/low-interference-XXXXXX")};
    QString path = dir.filePath(QStringLiteral("settings.ini"));
};

} // namespace

TEST_CASE("US-32：低干擾的開關沒有記過時是預設值，不寫檔") {
    const SettingsFile file;
    const LowInterferenceSettings settings(file.path);
    for (const BoolCase& item : kBools) {
        INFO(item.key);
        CHECK(item.get(settings) == item.fallback);
    }
    for (const IntCase& item : kInts) {
        INFO(item.key);
        CHECK((settings.*item.get)() == item.fallback);
    }
    CHECK_FALSE(QFile::exists(file.path));
}

TEST_CASE("US-32：低干擾的開關只收 true、false、1、0，其他當成預設值而且不改寫檔案") {
    for (const BoolCase& item : kBools) {
        for (const char* good : {"true", "1"}) {
            const SettingsFile file;
            file.write(item.key, good);
            INFO(item.key << '=' << good);
            CHECK(item.get(LowInterferenceSettings(file.path)));
        }
        for (const char* good : {"false", "0"}) {
            const SettingsFile file;
            file.write(item.key, good);
            INFO(item.key << '=' << good);
            CHECK_FALSE(item.get(LowInterferenceSettings(file.path)));
        }
        for (const char* bad : {"maybe", "2", "yes", "off", "", "true, false"}) {
            const SettingsFile file;
            const QByteArray text = file.write(item.key, bad);
            INFO(item.key << '=' << bad);
            CHECK(item.get(LowInterferenceSettings(file.path)) == item.fallback);
            CHECK(file.read() == text);
        }
    }
}

TEST_CASE("US-32：低干擾的數值不在合法值裡時當成預設值而且不改寫檔案") {
    for (const IntCase& item : kInts) {
        for (const char* bad : item.bad) {
            const SettingsFile file;
            const QByteArray text = file.write(item.key, bad);
            INFO(item.key << '=' << bad);
            const LowInterferenceSettings settings(file.path);
            CHECK((settings.*item.get)() == item.fallback);
            CHECK(file.read() == text);
        }
    }
}

TEST_CASE("US-32：低干擾的開關改了立刻存檔、發一次 changed，重新讀取相同") {
    for (const BoolCase& item : kBools) {
        INFO(item.key);
        const SettingsFile file;
        LowInterferenceSettings settings(file.path);
        QSignalSpy changed(&settings, &LowInterferenceSettings::changed);
        for (const bool value : {!item.fallback, item.fallback}) {
            changed.clear();
            item.set(settings, value);
            CHECK(changed.count() == 1);
            item.set(settings, value);
            CHECK(changed.count() == 1);
            // 原本的物件還在：不靠解構才寫
            CHECK(QSettings(file.path, QSettings::IniFormat)
                      .value(QStringLiteral("core/") + QLatin1String(item.key))
                      .toString() == (value ? QStringLiteral("true") : QStringLiteral("false")));
            const LowInterferenceSettings again(file.path);
            for (const BoolCase& other : kBools) {
                INFO("讀回 " << other.key);
                CHECK(other.get(again) == (other.key == item.key ? value : other.fallback));
            }
        }
    }
}

TEST_CASE("US-32：低干擾的數值改了立刻存檔，重新讀取相同；不合法的值不寫") {
    for (const IntCase& item : kInts) {
        INFO(item.key);
        const SettingsFile file;
        LowInterferenceSettings settings(file.path);
        QSignalSpy changed(&settings, &LowInterferenceSettings::changed);
        (settings.*item.set)(7);
        CHECK((settings.*item.get)() == item.fallback);
        CHECK(changed.count() == 0);
        CHECK_FALSE(QFile::exists(file.path));
        for (const int value : item.allowed) {
            INFO(value);
            (settings.*item.set)(value);
            CHECK((settings.*item.get)() == value);
            CHECK((LowInterferenceSettings(file.path).*item.get)() == value);
        }
        CHECK(changed.count() >= static_cast<int>(item.allowed.size()) - 1);
    }
}

TEST_CASE("AC-32-5：總開關打開時五項都生效，各項的設定不動，關掉後回到原本") {
    const SettingsFile file;
    LowInterferenceSettings settings(file.path);
    settings.setSetting(Item::PreventSleep, false);
    settings.setSetting(Item::DeferBackground, true);
    const std::vector<std::pair<Item, bool>> own{{Item::MemoryPlayback, false},
                                                 {Item::DeferBackground, true},
                                                 {Item::PowerThrottlingOff, true},
                                                 {Item::PreventSleep, false},
                                                 {Item::RaisePriority, false}};
    for (const bool mode : {false, true, false}) {
        settings.setMode(mode);
        for (const auto& [item, value] : own) {
            INFO("總開關 " << mode << "，第 " << static_cast<int>(item) << " 項");
            CHECK(settings.setting(item) == value);
            CHECK(settings.effective(item) == (mode || value));
        }
        // 數值不受總開關影響
        CHECK(settings.decodeAheadMs() == 500);
        CHECK(settings.deviceBufferMs() == 0);
        CHECK(settings.memoryPlaybackLimitMiB() == 2048);
    }
}
