// AutoEQ／Equalizer APO 匯入（AC-21-4、AC-21-1 的範圍、D-173 正值前級增益）：解讀、略過的行、
// 單檔上限、編碼、失敗不建立預設組、重名序號、不修改原檔。
#include "dsp_test_helpers.h"
#include "eq_importer.h"
#include "equalizer_controller.h"
#include "fake_playback_service.h"
#include "preset_test_helpers.h"

#include <auralis/dialogs.h>

#include <catch2/catch_test_macros.hpp>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringEncoder>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <cstring>

using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;

namespace {

QString fixture(const char* name) {
    return QStringLiteral(AURALIS_DSP_FIXTURES "/") + QString::fromUtf8(name);
}

QString readFixture(const char* name) {
    QFile file(fixture(name));
    REQUIRE(file.open(QIODevice::ReadOnly));
    return QString::fromUtf8(file.readAll());
}

/// 記下選檔對話框的請求；回呼由測試決定什麼時候呼叫。
class FakeDialogs final : public auralis::Dialogs {
public:
    void chooseFolder(const QString&, PathsCallback) override {}
    void chooseFiles(const QString& title, const QStringList& nameFilters,
                     PathsCallback done) override {
        lastTitle = title;
        lastFilters = nameFilters;
        pending = std::move(done);
    }
    void chooseSaveFile(const QString&, const QString&, const QStringList&,
                        PathsCallback) override {}
    void confirm(const auralis::ConfirmRequest&, std::function<void(bool)>) override {}

    QString lastTitle;
    QStringList lastFilters;
    PathsCallback pending;
};

struct Session {
    std::unique_ptr<SwitchableDatabase> db;
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    std::unique_ptr<EqPresetStore> store;
    std::unique_ptr<EqualizerController> eq;
    FakeDialogs dialogs;
    std::unique_ptr<EqImporter> importer;

    explicit Session(const PresetEnv& env) : db(env.database()), settings(env.settings()) {
        store = std::make_unique<EqPresetStore>(*db);
        eq = std::make_unique<EqualizerController>(*settings, playback, *store,
                                                   std::make_shared<EqShared>());
        importer = std::make_unique<EqImporter>(dialogs, *eq);
    }

    int presetCount() const { return static_cast<int>(eq->presets().size()); }
};

/// 寫一個測試用的匯入檔到 env 的暫存資料夾。
QString writeFile(const PresetEnv& env, const QString& name, const QByteArray& bytes) {
    const QString path = env.dir.filePath(name);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(bytes) == bytes.size());
    return path;
}

QByteArray fixtureBytes(const char* name) {
    QFile file(fixture(name));
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

QList<int> skippedLines(const AutoEqParse& parse, AutoEqSkip reason) {
    QList<int> lines;
    for (const AutoEqSkippedLine& line : parse.skipped) {
        if (line.reason == reason) {
            lines.append(line.line);
        }
    }
    return lines;
}

} // namespace

TEST_CASE("AC-21-4：Preamp 加 10 段照檔案順序放進第 1–10 段") {
    const AutoEqParse parse = parseAutoEq(readFixture("autoeq_ten.txt"));
    CHECK(parse.bandCount == 10);
    CHECK(parse.skipped.isEmpty());
    CHECK_FALSE(parse.preampClamped);
    CHECK(parse.values.preampDb == -6.2);
    const EqBand& first = parse.values.bands[0];
    CHECK(first.enabled);
    CHECK(first.type == EqFilterType::LowShelf);
    CHECK(first.freqHz == 105.0);
    CHECK(first.gainDb == 5.5);
    CHECK(first.q == 0.7);
    CHECK(parse.values.bands[1].type == EqFilterType::Peak);
    CHECK(parse.values.bands[1].gainDb == -2.3);
    CHECK(parse.values.bands[9].type == EqFilterType::HighShelf);
    CHECK(parse.values.bands[9].freqHz == 10000.0);
    CHECK(validValues(parse.values));
}

TEST_CASE("AC-21-4：寬鬆寫法與 OFF；不支援、超出範圍、超過 10 段、無法解讀的行列出") {
    const AutoEqParse parse = parseAutoEq(readFixture("autoeq_mixed.txt"));
    CHECK(parse.bandCount == 10);
    // filter 2 :  off   pk   fc 200hz   gain -1,5db   q 0,7
    const EqBand& off = parse.values.bands[1];
    CHECK_FALSE(off.enabled);
    CHECK(off.freqHz == 200.0);
    CHECK(off.gainDb == -1.5);
    CHECK(off.q == 0.7);
    // FILTER 3: ON LSC Fc 50 Hz Gain +4 dB Q .7
    CHECK(parse.values.bands[2].type == EqFilterType::LowShelf);
    CHECK(parse.values.bands[2].gainDb == 4.0);
    CHECK(parse.values.bands[2].q == 0.7);
    // 第 4 段是 Filter 11（中間的都略過）
    CHECK(parse.values.bands[3].type == EqFilterType::HighShelf);
    CHECK(parse.values.bands[9].freqHz == 800.0);
    CHECK(skippedLines(parse, AutoEqSkip::UnsupportedType) == QList<int>({7, 8, 9}));
    // 頻率 30000、增益 nan、Q inf、增益 +20
    CHECK(skippedLines(parse, AutoEqSkip::OutOfRange) == QList<int>({10, 11, 12, 13}));
    CHECK(skippedLines(parse, AutoEqSkip::TooManyBands) == QList<int>({21, 22}));
    CHECK(skippedLines(parse, AutoEqSkip::Unreadable) == QList<int>({23, 24}));
    CHECK(parse.skipped.size() == 11);
    CHECK(parse.skipped.first().text == QStringLiteral("Filter 4: ON LP Fc 18000 Hz Q 0.71"));
    CHECK(validValues(parse.values));
}

TEST_CASE("AC-21-1：正值 Preamp 改用 0 dB、記下原值；低於 −30 dB 或非有限值的 Preamp 不匯入") {
    AutoEqParse parse = parseAutoEq(QStringLiteral("Preamp: +2.0 dB\nFilter 1: ON PK Fc 1000 Hz "
                                                   "Gain 3 dB Q 1"));
    CHECK(parse.preampClamped);
    CHECK(parse.originalPreampDb == 2.0);
    CHECK(parse.values.preampDb == 0.0);
    CHECK(parse.skipped.isEmpty());

    parse = parseAutoEq(QStringLiteral("Preamp: -40 dB\nPreamp: nan dB\nPreamp: abc dB\n"
                                       "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1"));
    CHECK_FALSE(parse.preampClamped);
    CHECK(parse.values.preampDb == 0.0);
    CHECK(skippedLines(parse, AutoEqSkip::OutOfRange) == QList<int>({1, 2}));
    CHECK(skippedLines(parse, AutoEqSkip::Unreadable) == QList<int>({3}));

    parse = parseAutoEq(QStringLiteral("Filter 1: ON PK Fc -inf Hz Gain 3 dB Q 1\n"
                                       "Filter 2: ON PK Fc 1000 Hz Gain 3 dB Q 0.05"));
    CHECK(parse.bandCount == 0);
    CHECK(skippedLines(parse, AutoEqSkip::OutOfRange) == QList<int>({1, 2}));
}

TEST_CASE("AC-21-4：匯入成為新的預設組、名稱取檔名，等化器開關不變；結果列出略過的行") {
    PresetEnv env;
    Session s(env);
    const QString path =
        writeFile(env, QStringLiteral("HD 650 ParametricEQ.txt"), fixtureBytes("autoeq_mixed.txt"));
    REQUIRE(s.importer->importFile(path));
    CHECK(s.importer->status() == QStringLiteral("success"));
    CHECK(s.importer->presetName() == QStringLiteral("HD 650 ParametricEQ"));
    CHECK(s.eq->currentName() == QStringLiteral("HD 650 ParametricEQ"));
    CHECK_FALSE(s.eq->enabled());
    CHECK(s.importer->bandCount() == 10);
    CHECK(s.importer->preampClamped());
    CHECK(s.importer->originalPreamp() == 2.0);
    CHECK(s.eq->preamp() == 0.0);
    CHECK(s.eq->values().bands[1].enabled == false);
    const QVariantList skipped = s.importer->skippedLines();
    REQUIRE(skipped.size() == 11);
    const QVariantMap first = skipped.first().toMap();
    CHECK(first.value(QStringLiteral("line")).toInt() == 7);
    CHECK(first.value(QStringLiteral("reason")).toString() == QStringLiteral("不支援的濾波器類型"));
    CHECK(skipped.at(3).toMap().value(QStringLiteral("reason")).toString() ==
          QStringLiteral("數值超出範圍"));
    CHECK(skipped.at(7).toMap().value(QStringLiteral("reason")).toString() ==
          QStringLiteral("超過 10 段"));
    CHECK(skipped.at(9).toMap().value(QStringLiteral("reason")).toString() ==
          QStringLiteral("無法解讀"));

    // 開著的等化器匯入後仍開著
    s.eq->setEnabled(true);
    REQUIRE(s.importer->importFile(path));
    CHECK(s.eq->enabled());
    // 重名加「 2」
    CHECK(s.eq->currentName() == QStringLiteral("HD 650 ParametricEQ 2"));
}

TEST_CASE("AC-21-4：重新啟動後匯入的預設組還在、值相同") {
    PresetEnv env;
    const QString path = writeFile(env, QStringLiteral("耳機.txt"), fixtureBytes("autoeq_ten.txt"));
    EqValues imported;
    {
        Session s(env);
        REQUIRE(s.importer->importFile(path));
        imported = s.eq->values();
    }
    Session again(env);
    CHECK(again.eq->currentName() == QStringLiteral("耳機"));
    CHECK(again.eq->values() == imported);
}

TEST_CASE("AC-21-4：只有不支援的行時算失敗，不建立預設組、不切換") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    const QString before = s.eq->currentName();
    const QString path =
        writeFile(env, QStringLiteral("壞的.txt"), fixtureBytes("autoeq_unsupported.txt"));
    CHECK_FALSE(s.importer->importFile(path));
    CHECK(s.importer->status() == QStringLiteral("failure"));
    CHECK(s.importer->fileName() == QStringLiteral("壞的.txt"));
    CHECK(s.importer->failure() == QStringLiteral("沒有可匯入的濾波器"));
    CHECK(s.importer->skippedLines().isEmpty());
    CHECK(s.presetCount() == 2);
    CHECK(s.eq->currentName() == before);
}

TEST_CASE("AC-21-4：超過 64 KiB 不讀；讀不到的路徑；二進位垃圾沒有濾波器") {
    PresetEnv env;
    Session s(env);
    // 上限剛好 64 KiB：開頭是有效的濾波器，後面用註解補滿
    QByteArray exact = fixtureBytes("autoeq_ten.txt");
    exact.append(QByteArray(EqImporter::kMaxFileBytes - exact.size(), '#'));
    REQUIRE(exact.size() == EqImporter::kMaxFileBytes);
    CHECK(s.importer->importFile(writeFile(env, QStringLiteral("exact.txt"), exact)));

    QByteArray big = exact + "#";
    CHECK_FALSE(s.importer->importFile(writeFile(env, QStringLiteral("big.txt"), big)));
    CHECK(s.importer->failure() == QStringLiteral("檔案超過 64 KiB"));

    CHECK_FALSE(s.importer->importFile(env.dir.filePath(QStringLiteral("不存在.txt"))));
    CHECK(s.importer->failure() == QStringLiteral("無法讀取這個檔案"));
    CHECK_FALSE(s.importer->importFile(env.dir.path()));
    CHECK(s.importer->failure() == QStringLiteral("無法讀取這個檔案"));

    QByteArray garbage;
    for (int i = 0; i < 4096; ++i) {
        garbage.append(static_cast<char>((i * 73 + 11) % 256));
    }
    CHECK_FALSE(s.importer->importFile(writeFile(env, QStringLiteral("garbage.txt"), garbage)));
    CHECK(s.importer->failure() == QStringLiteral("沒有可匯入的濾波器"));
    CHECK(s.presetCount() == 2); // 平坦＋exact
}

TEST_CASE("AC-21-4：UTF-16（BOM）與 UTF-8 BOM 的檔案照樣解讀") {
    PresetEnv env;
    Session s(env);
    const QString text = readFixture("autoeq_ten.txt");
    QStringEncoder le(QStringEncoder::Utf16LE, QStringEncoder::Flag::WriteBom);
    const QByteArray utf16 = le.encode(text);
    REQUIRE(s.importer->importFile(writeFile(env, QStringLiteral("le.txt"), utf16)));
    CHECK(s.importer->bandCount() == 10);
    CHECK(s.eq->values().preampDb == -6.2);

    QStringEncoder be(QStringEncoder::Utf16BE, QStringEncoder::Flag::WriteBom);
    const QByteArray utf16be = be.encode(text);
    REQUIRE(s.importer->importFile(writeFile(env, QStringLiteral("be.txt"), utf16be)));
    CHECK(s.importer->bandCount() == 10);

    const QByteArray utf8Bom = QByteArray("\xEF\xBB\xBF") + text.toUtf8();
    REQUIRE(s.importer->importFile(writeFile(env, QStringLiteral("bom.txt"), utf8Bom)));
    CHECK(s.importer->skippedLines().isEmpty());
}

TEST_CASE("AC-21-4：匯入不修改原檔，也不在旁邊寫任何東西") {
    PresetEnv env;
    Session s(env);
    const QString folder = env.dir.filePath(QStringLiteral("source"));
    REQUIRE(QDir().mkpath(folder));
    const QString path = folder + QStringLiteral("/eq.txt");
    {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(fixtureBytes("autoeq_mixed.txt"));
    }
    // 修改時間調到過去，匯入如果寫了檔就看得出來
    const QDateTime old = QDateTime::currentDateTimeUtc().addDays(-3);
    {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadWrite));
        REQUIRE(file.setFileTime(old, QFileDevice::FileModificationTime));
    }
    const QByteArray hash =
        QCryptographicHash::hash(fixtureBytes("autoeq_mixed.txt"), QCryptographicHash::Sha256);
    const qint64 mtime = QFileInfo(path).lastModified().toMSecsSinceEpoch();

    REQUIRE(s.importer->importFile(path));

    QFile after(path);
    REQUIRE(after.open(QIODevice::ReadOnly));
    CHECK(QCryptographicHash::hash(after.readAll(), QCryptographicHash::Sha256) == hash);
    CHECK(QFileInfo(path).lastModified().toMSecsSinceEpoch() == mtime);
    CHECK(QDir(folder).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) ==
          QStringList{QStringLiteral("eq.txt")});
}

TEST_CASE("AC-21-4：「匯入預設組…」開檔對話框篩選 .txt，選了就匯入、取消不做事") {
    PresetEnv env;
    Session s(env);
    s.importer->choose();
    CHECK(s.dialogs.lastFilters == QStringList{QStringLiteral("參數文字檔 (*.txt)")});
    REQUIRE(s.dialogs.pending);
    s.dialogs.pending({});
    CHECK(s.importer->status().isEmpty());
    CHECK(s.presetCount() == 1);

    const QString path = writeFile(env, QStringLiteral("選的.txt"), fixtureBytes("autoeq_ten.txt"));
    s.importer->choose();
    s.dialogs.pending({path});
    CHECK(s.importer->status() == QStringLiteral("success"));
    CHECK(s.eq->currentName() == QStringLiteral("選的"));
    s.importer->clear();
    CHECK(s.importer->status().isEmpty());
}

TEST_CASE("AC-21-4：寫入失敗時算失敗、原因和保存失敗相同，不切換") {
    PresetEnv env;
    Session s(env);
    s.db->fail = true;
    const QString path = writeFile(env, QStringLiteral("a.txt"), fixtureBytes("autoeq_ten.txt"));
    CHECK_FALSE(s.importer->importFile(path));
    CHECK(s.importer->status() == QStringLiteral("failure"));
    CHECK(s.importer->failure() == s.eq->saveError());
    CHECK_FALSE(s.importer->failure().isEmpty());
    CHECK(s.eq->currentBuiltIn());
}

TEST_CASE("AC-21-4：讀檔途中失敗時算「無法讀取這個檔案」，不建立預設組、不切換") {
    // 先給一段有效的濾波器、接著讀取失敗：只讀到前半段也不能當成整個檔案匯入
    class FailingDevice final : public QIODevice {
    public:
        bool isSequential() const override { return true; }

    protected:
        qint64 readData(char* data, qint64 maxSize) override {
            if (m_sent) {
                return -1;
            }
            m_sent = true;
            const QByteArray head = "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1\n";
            const qint64 count = std::min<qint64>(maxSize, head.size());
            std::memcpy(data, head.constData(), static_cast<std::size_t>(count));
            return count;
        }
        qint64 writeData(const char*, qint64) override { return -1; }

    private:
        bool m_sent = false;
    };

    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    const QString before = s.eq->currentName();
    FailingDevice device;
    REQUIRE(device.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
    CHECK_FALSE(s.importer->importFrom(device, env.dir.filePath(QStringLiteral("中斷.txt"))));
    CHECK(s.importer->status() == QStringLiteral("failure"));
    CHECK(s.importer->fileName() == QStringLiteral("中斷.txt"));
    CHECK(s.importer->failure() == QStringLiteral("無法讀取這個檔案"));
    CHECK(s.presetCount() == 2);
    CHECK(s.eq->currentName() == before);
}

TEST_CASE("AC-21-4：結果的原文截到 60 字") {
    PresetEnv env;
    Session s(env);
    const QByteArray longLine = "Filter 2: ON LP Fc 18000 Hz Q 0.71 " + QByteArray(80, 'x');
    const QString path = writeFile(env, QStringLiteral("long.txt"),
                                   "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1\n" + longLine);
    REQUIRE(s.importer->importFile(path));
    const QString text =
        s.importer->skippedLines().first().toMap().value(QStringLiteral("text")).toString();
    CHECK(text.size() == EqImporter::kMaxShownChars + 1);
    CHECK(text.endsWith(QStringLiteral("…")));
}
