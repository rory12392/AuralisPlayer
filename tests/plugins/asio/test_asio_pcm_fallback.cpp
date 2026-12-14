// ASIO 暫切原生 DSD 之後切不回 PCM 的退路（T-195，M-09 審查 D1）：實際驅動沒遇過，
// 用包住假驅動、讓 kAsioSetIoFormat(PCM) 失敗的驅動證明：重開驅動一次，PCM 協商照常；
// 重開後仍失敗才照原本的錯誤處理（樣本格式不支援、整首跳過，AC-02-2）。
#include "asio_backend.h"
#include "fake_asio.h"

#include <auralis/rate_converter.h>

#include <QtLogging>

#include <catch2/catch_test_macros.hpp>

#include <set>

using auralis::AudioFormat;
using auralis::DeviceCapsSource;
using auralis::OutputErrorKind;
using auralis::mod::out::AsioBackend;
using auralis::mod::out::AsioDriverEntry;
using auralis::test::FakeAsio;
using namespace std::chrono_literals;

namespace {

/// 包住假驅動：指定的第幾次 kAsioSetIoFormat(PCM)（從 1 起算）回 ASE_NotPresent，驅動留在 DSD；
/// 也可以讓重開後的 init 失敗。其餘呼叫照轉給假驅動。
class PcmRefusingAsio final : public IASIO {
public:
    explicit PcmRefusingAsio(FakeAsio& inner) : m_inner(inner) {}

    std::set<int> refusedPcmCalls;
    bool refuseAllPcm = false;
    bool failReinit = false;
    int pcmCalls = 0;
    int inits = 0;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        return m_inner.QueryInterface(id, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return m_inner.AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return m_inner.Release(); }
    ASIOBool init(void* window) override {
        ++inits;
        if (inits > 1 && failReinit) {
            return ASIOFalse;
        }
        return m_inner.init(window);
    }
    void getDriverName(char* name) override { m_inner.getDriverName(name); }
    long getDriverVersion() override { return m_inner.getDriverVersion(); }
    void getErrorMessage(char* text) override { m_inner.getErrorMessage(text); }
    ASIOError start() override { return m_inner.start(); }
    ASIOError stop() override { return m_inner.stop(); }
    ASIOError getChannels(long* in, long* out) override { return m_inner.getChannels(in, out); }
    ASIOError getLatencies(long* in, long* out) override { return m_inner.getLatencies(in, out); }
    ASIOError getBufferSize(long* minSize, long* maxSize, long* preferred, long* gran) override {
        return m_inner.getBufferSize(minSize, maxSize, preferred, gran);
    }
    ASIOError canSampleRate(ASIOSampleRate rate) override { return m_inner.canSampleRate(rate); }
    ASIOError getSampleRate(ASIOSampleRate* rate) override { return m_inner.getSampleRate(rate); }
    ASIOError setSampleRate(ASIOSampleRate rate) override { return m_inner.setSampleRate(rate); }
    ASIOError getClockSources(ASIOClockSource* sources, long* count) override {
        return m_inner.getClockSources(sources, count);
    }
    ASIOError setClockSource(long reference) override { return m_inner.setClockSource(reference); }
    ASIOError getSamplePosition(ASIOSamples* position, ASIOTimeStamp* stamp) override {
        return m_inner.getSamplePosition(position, stamp);
    }
    ASIOError getChannelInfo(ASIOChannelInfo* info) override {
        return m_inner.getChannelInfo(info);
    }
    ASIOError createBuffers(ASIOBufferInfo* infos, long count, long frames,
                            ASIOCallbacks* callbacks) override {
        return m_inner.createBuffers(infos, count, frames, callbacks);
    }
    ASIOError disposeBuffers() override { return m_inner.disposeBuffers(); }
    ASIOError controlPanel() override { return m_inner.controlPanel(); }
    ASIOError future(long selector, void* params) override {
        if (selector == kAsioSetIoFormat &&
            static_cast<ASIOIoFormat*>(params)->FormatType == kASIOPCMFormat) {
            ++pcmCalls;
            if (refuseAllPcm || refusedPcmCalls.count(pcmCalls) != 0) {
                return ASE_NotPresent;
            }
        }
        return m_inner.future(selector, params);
    }
    ASIOError outputReady() override { return m_inner.outputReady(); }

private:
    FakeAsio& m_inner;
};

/// 每次 create 都回傳同一個驅動物件，並記下建立次數（重開＝第二次建立）。
class CountingDrivers final : public auralis::mod::out::AsioDrivers {
public:
    explicit CountingDrivers(IASIO* driver) : m_driver(driver) {}
    QList<AsioDriverEntry> list() override { return {entry()}; }
    auralis::Result<IASIO*> create(const QString&) override {
        ++creates;
        return m_driver;
    }
    static AsioDriverEntry entry() {
        return {QStringLiteral("{0B2C0F3E-1111-2222-3333-444455556666}"),
                QStringLiteral("假的 ASIO")};
    }
    int creates = 0;

private:
    IASIO* m_driver;
};

struct Rig {
    FakeAsio fake;
    PcmRefusingAsio driver{fake};
    std::shared_ptr<CountingDrivers> drivers = std::make_shared<CountingDrivers>(&driver);
    Rig() { fake.preferredFrames = 512; }
    std::unique_ptr<AsioBackend> backend() {
        return std::make_unique<AsioBackend>(drivers, CountingDrivers::entry(), 0, 1000ms);
    }
};

AudioFormat pcm44() {
    AudioFormat format;
    format.rate = 44100;
    format.bits = 16;
    format.container = 16;
    format.channels = 2;
    return format;
}

AudioFormat dsd64() {
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    return format;
}

/// 收集這段期間的警告日誌。
struct WarningLog {
    static inline QStringList lines;
    QtMessageHandler previous;
    WarningLog() {
        lines.clear();
        previous = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& message) {
                if (type == QtWarningMsg) {
                    lines << message;
                }
            });
    }
    ~WarningLog() { qInstallMessageHandler(previous); }
    bool contains(const QString& text) const {
        for (const QString& line : lines) {
            if (line.contains(text)) {
                return true;
            }
        }
        return false;
    }
};

} // namespace

TEST_CASE("AC-03-0：問完原生 DSD 速率切不回 PCM 時重開驅動一次，PCM 照常開啟、DSD 速率當不知道") {
    Rig rig;
    rig.driver.refusedPcmCalls = {1};
    WarningLog log;
    auto backend = rig.backend();
    const auto opened = backend->open(pcm44());
    REQUIRE(opened.hasValue());
    CHECK(opened.value().rate == 44100);
    // 重開＝放掉原本的驅動物件、重新建立並 init 一次
    CHECK(rig.drivers->creates == 2);
    CHECK(rig.driver.inits == 2);
    CHECK(rig.fake.releases == 1);
    CHECK_FALSE(rig.fake.dsdIo);
    CHECK_FALSE(rig.fake.createdDsd);
    // 切回失敗那一輪問到的 DSD 速率不可信：清空（不知道）；PCM 的能力照舊
    DeviceCapsSource& source = *backend;
    const auto caps = source.deviceCaps(2);
    CHECK(caps.dsdRates.isEmpty());
    CHECK_FALSE(caps.rates.isEmpty());
    CHECK(log.contains(QStringLiteral("切不回 PCM")));
    backend->close();
    CHECK(rig.fake.releases == 2);
}

TEST_CASE("AC-02-2：重開驅動後仍切不回 PCM，照原本的錯誤處理（格式不支援、整首跳過），只重開一次") {
    Rig rig;
    rig.driver.refuseAllPcm = true;
    auto backend = rig.backend();
    const auto opened = backend->open(pcm44());
    REQUIRE_FALSE(opened.hasValue());
    CHECK(backend->lastErrorKind() == OutputErrorKind::FormatNotSupported);
    CHECK(rig.drivers->creates == 2);
    // 沒有在 DSD 狀態建立緩衝
    CHECK_FALSE(rig.fake.buffersAlive);
}

TEST_CASE("AC-03-0：重開驅動時 init 失敗，回報啟動失敗而不當掉，驅動已放掉") {
    Rig rig;
    rig.driver.refusedPcmCalls = {1};
    rig.driver.failReinit = true;
    auto backend = rig.backend();
    const auto opened = backend->open(pcm44());
    REQUIRE_FALSE(opened.hasValue());
    CHECK(opened.error().call == QStringLiteral("IASIO::init"));
    CHECK(rig.drivers->creates == 2);
    CHECK(rig.fake.releases == 2);
    backend->close();
    CHECK(rig.fake.releases == 2);
}

TEST_CASE("AC-04-2：原生 DSD 設不上位元率、切不回 PCM 時重開驅動，改送 DoP") {
    Rig rig;
    rig.fake.unsupportedDsdRates = {2822400};
    // 第 1 次切回 PCM 是問能力之後（成功）；第 2 次是放棄原生 DSD 時（失敗）
    rig.driver.refusedPcmCalls = {2};
    auto backend = rig.backend();
    const auto opened = backend->open(dsd64());
    REQUIRE(opened.hasValue());
    CHECK(backend->dsdPath() == AsioBackend::DsdPath::Dop);
    CHECK(opened.value().rate == 176400);
    CHECK(rig.drivers->creates == 2);
    CHECK_FALSE(rig.fake.createdDsd);
}
