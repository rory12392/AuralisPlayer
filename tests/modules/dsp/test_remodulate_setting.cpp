// 「DSD 重新調變」的設定（US-31，T-223）：探問外掛、開關出現的條件、交給核心的轉換器、狀態行。
#include "engine_helpers.h"
#include "fake_playback_service.h"
#include "plugin_rate_converter.h"
#include "preset_test_helpers.h"
#include "remodulate_probe.h"
#include "upsample_controller.h"
#include "upsample_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <thread>
#include <vector>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::DsdFormat;
using auralis::RateConversionStatus;
using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;
using namespace auralis::mod::dsp;

namespace {

const QString kKey = QStringLiteral("upsample/remodulateDsd");
const QList<quint32> kDsdRates{2822400, 5644800, 11289600, 22579200};

DeviceCaps caps(QList<quint32> dsdRates = kDsdRates) {
    return DeviceCaps{{44100, 352800, 705600}, 24, std::move(dsdRates)};
}

/// 記下被問了哪些來源；accept 決定哪些 PCM 取樣率調變成 dsdRate。
class ProbeConverter final : public auralis::RateConverter {
public:
    QString name() const override { return QStringLiteral("探問"); }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source, const DeviceCaps&) override {
        asked.push_back(source);
        if (!accept(source.rate)) {
            return std::nullopt;
        }
        const quint32 rate = rateFor ? rateFor(source.rate) : dsdRate;
        return AudioFormat{0, 1, 32, source.channels, false, rate};
    }
    auralis::Result<bool> prepare(const AudioFormat&, const AudioFormat&) override { return true; }
    auralis::RateConvertResult process(const double*, qint64, double*, qint64) noexcept override {
        return {};
    }
    qint64 latencyFrames() const noexcept override { return 0; }
    auralis::RateConvertResult drain(double*, qint64) noexcept override { return {}; }
    void reset() noexcept override {}
    QString lastError() const override { return {}; }

    std::vector<quint32> rates() const {
        std::vector<quint32> list;
        for (const AudioFormat& format : asked) {
            list.push_back(format.rate);
        }
        return list;
    }
    std::function<bool(quint32)> accept = [](quint32) {
        return false;
    };
    quint32 dsdRate = 22579200;
    /// 有設時每個 PCM 取樣率各自調變成不同的速率，不看 dsdRate。
    std::function<quint32(quint32)> rateFor;
    std::vector<AudioFormat> asked;
};

/// 一次「程式啟動」：第一個外掛是官方的（不輸出 DSD 由 fakeUpsampler().outputDsd 決定）。
struct Session {
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    FakeProcessorChain chain;
    FakeNotifier notifier;
    std::unique_ptr<UpsampleController> up;

    explicit Session(const PresetEnv& env) : settings(env.settings()) {
        up = std::make_unique<UpsampleController>(*settings, playback, chain,
                                                  QList<UpsamplePlugin>{officialPlugin()}, nullptr,
                                                  &notifier, nullptr);
    }
    bool accepts() const { return chain.current != nullptr && chain.current->acceptsDsdSource(); }
};

RateConversionStatus conversion(RateConversionStatus::State state) {
    RateConversionStatus status;
    status.state = state;
    status.sourceRate = 2822400;
    status.intermediateRate = 352800;
    status.outputRate = 11289600;
    return status;
}

} // namespace

TEST_CASE("AC-31-1：中間 PCM 從 352.8 kHz 起由低到高問，以 32 位元浮點問，第一個能調變的就採用") {
    struct Case {
        quint32 dsdRate;
        std::vector<quint32> candidates;
    };
    const Case cases[] = {{2822400, {352800}},
                          {5644800, {352800, 705600}},
                          {11289600, {352800, 705600, 1411200}},
                          {3072000, {384000}},
                          {6144000, {384000, 768000}}};
    for (const Case& c : cases) {
        CAPTURE(c.dsdRate);
        // 調變出來的是同一族的 DSD512：來源的整數倍
        const quint32 output = c.dsdRate % 3072000 == 0 ? 24576000 : 22579200;
        const DeviceCaps device = caps({output});
        ProbeConverter none;
        CHECK_FALSE(remodulationPcm(none, DsdFormat{c.dsdRate, 2}, device).has_value());
        CHECK(none.rates() == c.candidates);
        CHECK(none.asked.front() == AudioFormat{c.candidates.front(), 32, 32, 2, true, 0});
        // 只收最高的那一個時問到它為止；都收時用最低的
        ProbeConverter highest;
        highest.accept = [&](quint32 rate) {
            return rate == c.candidates.back();
        };
        highest.dsdRate = output;
        const auto found = remodulationPcm(highest, DsdFormat{c.dsdRate, 2}, device);
        REQUIRE(found.has_value());
        CHECK(found->rate == c.candidates.back());
        ProbeConverter all;
        all.accept = [](quint32) {
            return true;
        };
        all.dsdRate = output;
        const auto lowest = remodulationPcm(all, DsdFormat{c.dsdRate, 2}, device);
        REQUIRE(lowest.has_value());
        CHECK(lowest->rate == c.candidates.front());
        CHECK(all.asked.size() == 1);
        // 裝置收不下它調變出來的速率時不採用
        CHECK_FALSE(remodulationPcm(all, DsdFormat{c.dsdRate, 2}, caps({2822400})).has_value());
    }
}

TEST_CASE("AC-31-1：候選調變出來的速率不高於來源、或不是整數倍時，試下一個候選") {
    // 352.8 kHz 只調得到 lowRate，705.6 kHz 調得到 DSD256；來源是 DSD128
    const DsdFormat source{5644800, 2};
    const DeviceCaps device = caps({2822400, 5644800, 8467200, 11289600});
    for (const quint32 lowRate : {2822400u, 5644800u, 8467200u}) {
        CAPTURE(lowRate);
        ProbeConverter converter;
        converter.accept = [](quint32) {
            return true;
        };
        converter.rateFor = [lowRate](quint32 rate) {
            return rate == 352800 ? lowRate : 11289600u;
        };
        const auto found = remodulationPcm(converter, source, device);
        REQUIRE(found.has_value());
        CHECK(found->rate == 705600);
        CHECK(converter.rates() == std::vector<quint32>{352800, 705600});
        // 每個候選都不符合時沒有結果
        converter.rateFor = [lowRate](quint32) {
            return lowRate;
        };
        CHECK_FALSE(remodulationPcm(converter, source, device).has_value());
    }
}

TEST_CASE("AC-31-1：交給核心的轉換器用同一個判斷，最低的候選不夠高時回下一個") {
    AuralisRateConverterApi api = *fakeUpsamplerApi();
    api.outputFormat = [](const AuralisAudioFormat* source, const AuralisDeviceCaps*,
                          AuralisAudioFormat* output) -> AuralisResult {
        *output = *source;
        output->rate = 0;
        output->dsdRate = source->rate == 352800 ? 2822400 : 11289600;
        return AURALIS_OK;
    };
    PluginRateConverter converter(&api, QStringLiteral("測試"), 384000, true);
    const auto pcm = converter.pcmForDsdSource(DsdFormat{5644800, 2}, caps());
    REQUIRE(pcm.has_value());
    CHECK(pcm->rate == 705600);
}

TEST_CASE("AC-31-4：只有較高的候選調得到更高的 DSD 時，也算能重新調變") {
    ProbeConverter converter;
    converter.accept = [](quint32) {
        return true;
    };
    converter.rateFor = [](quint32 rate) {
        return rate == 352800 ? 2822400u : 11289600u;
    };
    CHECK(canRemodulate(converter));
}

TEST_CASE("AC-31-1：開關只收 true、false、1、0，其他文字當成預設（關），不改寫設定") {
    fakeUpsampler().reset();
    fakeUpsampler().outputDsd = true;
    struct Case {
        QString text;
        bool on;
    };
    const Case cases[] = {{QStringLiteral("true"), true},     {QStringLiteral("1"), true},
                          {QStringLiteral("false"), false},   {QStringLiteral("0"), false},
                          {QStringLiteral("invalid"), false}, {QStringLiteral("2"), false},
                          {QStringLiteral("yes"), false},     {QStringLiteral(""), false}};
    for (const Case& c : cases) {
        CAPTURE(c.text.toStdString());
        PresetEnv env;
        env.settings()->setValue(kKey, c.text);
        env.settings()->setValue(QStringLiteral("upsample/enabled"), true);
        Session s(env);
        REQUIRE(s.up->remodulateAvailable());
        CHECK(s.up->remodulateDsd() == c.on);
        CHECK(s.accepts() == c.on);
        CHECK(s.settings->value(kKey).toString() == c.text);
    }
}

TEST_CASE("AC-31-4：能不能重新調變看外掛收不收 DSD 解出來的 PCM，而且調得到更高的 DSD") {
    ProbeConverter none;
    CHECK_FALSE(canRemodulate(none));
    ProbeConverter same;
    same.accept = [](quint32) {
        return true;
    };
    same.dsdRate = 2822400; // 只會輸出 DSD64：沒有比任何來源高
    CHECK_FALSE(canRemodulate(same));
    same.dsdRate = 5644800;
    CHECK(canRemodulate(same));
}

TEST_CASE("AC-31-4：兩個包裝同時問同一個外掛的格式時不會重疊；處理不用等") {
    // 外掛的 outputFormat：停在裡面直到測試放行，記下最多同時有幾個在裡面
    static std::atomic<int> inside;
    static std::atomic<int> most;
    static std::atomic<bool> letGo;
    inside = 0;
    most = 0;
    letGo = false;
    fakeUpsampler().reset();
    AuralisRateConverterApi api = *fakeUpsamplerApi();
    api.outputFormat = [](const AuralisAudioFormat* source, const AuralisDeviceCaps*,
                          AuralisAudioFormat* output) -> AuralisResult {
        const int now = ++inside;
        int seen = most.load();
        while (seen < now && !most.compare_exchange_weak(seen, now)) {
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!letGo && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        *output = *source;
        output->rate = 0;
        output->dsdRate = 11289600;
        --inside;
        return AURALIS_OK;
    };
    PluginRateConverter playing(&api, QStringLiteral("播放用"), 384000, true);
    PluginRateConverter probing(&api, QStringLiteral("探問用"), 384000);
    const AudioFormat pcm{352800, 32, 32, 2, true, 0};
    REQUIRE(playing.prepare(AudioFormat{44100, 32, 32, 2, true, 0}, pcm).hasValue());

    std::optional<AudioFormat> probed;
    std::optional<AudioFormat> planned;
    std::thread first([&] { probed = probing.outputFormat(pcm, caps()); });
    while (inside == 0) {
        std::this_thread::yield();
    }
    std::atomic<bool> asking{false};
    std::thread second([&] {
        asking = true;
        planned = playing.pcmForDsdSource(DsdFormat{2822400, 2}, caps());
    });
    while (!asking) {
        std::this_thread::yield();
    }
    // 沒有鎖時第二個馬上就進去；只等一小段，電腦忙時頂多漏抓，不會誤報
    for (int i = 0; i < 200 && most < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // 外掛還停在 outputFormat 裡，處理、排空、重設照樣做得完
    const std::vector<double> in(64 * 2);
    std::vector<double> out(64 * 8 * 2);
    CHECK(playing.process(in.data(), 64, out.data(), 64 * 8).consumed == 64);
    CHECK(playing.drain(out.data(), 64).produced == 0);
    playing.reset();
    CHECK(inside >= 1);
    CHECK_FALSE(letGo);
    letGo = true;
    first.join();
    second.join();
    CHECK(most == 1);
    REQUIRE(probed.has_value());
    CHECK(probed->dsdRate == 11289600);
    CHECK(planned == pcm);
}

TEST_CASE("AC-31-4：只有不輸出 DSD 的外掛時沒有這個開關，設定檔手動寫 true 也不作用") {
    fakeUpsampler().reset();
    PresetEnv env;
    env.settings()->setValue(kKey, true);
    env.settings()->setValue(QStringLiteral("upsample/enabled"), true);
    Session s(env);
    CHECK(s.up->enabled());
    CHECK_FALSE(s.up->remodulateAvailable());
    CHECK_FALSE(s.up->remodulateDsd());
    REQUIRE(s.chain.current != nullptr);
    CHECK_FALSE(s.accepts());
    s.up->setRemodulateDsd(true);
    CHECK_FALSE(s.accepts());
    CHECK(s.settings->value(kKey, false).toBool()); // 設定值保留
    // 狀態行照舊
    emit s.playback.rateConversionChanged(conversion(RateConversionStatus::State::Dsd));
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：DSD 曲目不升頻"));
}

TEST_CASE("AC-31-1：外掛能輸出 DSD 時出現開關，預設關閉；開關立即換一個轉換器並記進設定") {
    fakeUpsampler().reset();
    fakeUpsampler().outputDsd = true;
    PresetEnv env;
    Session s(env);
    CHECK(s.up->remodulateAvailable());
    CHECK_FALSE(s.up->remodulateDsd());
    s.up->setEnabled(true);
    CHECK_FALSE(s.accepts());
    CHECK(s.chain.converterCalls == 1);
    s.up->setRemodulateDsd(true);
    CHECK(s.chain.converterCalls == 2);
    CHECK(s.accepts());
    CHECK(s.settings->value(kKey, false).toBool());
    const auto pcm = s.chain.current->pcmForDsdSource(DsdFormat{2822400, 2}, caps());
    REQUIRE(pcm.has_value());
    CHECK(*pcm == AudioFormat{352800, 32, 32, 2, true, 0});
    s.up->setRemodulateDsd(true); // 沒變：不多重開一次
    s.up->refreshRemodulation();
    CHECK(s.chain.converterCalls == 2);
    s.up->setRemodulateDsd(false);
    CHECK(s.chain.converterCalls == 3);
    CHECK_FALSE(s.accepts());
    CHECK(fakeUpsampler().creates == 0); // 探問只問格式，不建立轉換器
}

TEST_CASE("AC-31-4：外掛改成不能輸出 DSD 時，重新探問後開關消失、換回不收 DSD 的轉換器") {
    fakeUpsampler().reset();
    fakeUpsampler().outputDsd = true;
    PresetEnv env;
    env.settings()->setValue(kKey, true);
    env.settings()->setValue(QStringLiteral("upsample/enabled"), true);
    Session s(env);
    CHECK(s.accepts());
    fakeUpsampler().outputDsd = false;
    int changes = 0;
    QObject::connect(s.up.get(), &UpsampleController::changed, [&] { ++changes; });
    s.up->refreshRemodulation();
    CHECK(changes == 1);
    CHECK_FALSE(s.up->remodulateAvailable());
    CHECK_FALSE(s.accepts());
    fakeUpsampler().outputDsd = true;
    s.up->refreshRemodulation();
    CHECK(s.up->remodulateDsd());
    CHECK(s.accepts());
}

TEST_CASE("AC-31-2：狀態行寫出三個速率；開著卻直通時寫原因，「轉 PCM」時照舊") {
    using State = RateConversionStatus::State;
    fakeUpsampler().reset();
    fakeUpsampler().outputDsd = true;
    PresetEnv env;
    Session s(env);
    s.up->setEnabled(true);
    emit s.playback.rateConversionChanged(conversion(State::Dsd));
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：DSD 曲目不升頻"));
    s.up->setRemodulateDsd(true);
    CHECK(s.up->statusText() == QStringLiteral("目前這首 DSD 直通：裝置不收更高的 DSD 速率"));
    CHECK(s.up->panelStatusText() == QStringLiteral("DSD 直通：裝置不收更高的 DSD 速率"));
    s.playback.setOutput(QStringLiteral("WASAPI 獨占"), {QStringLiteral("DSD 轉 PCM")}, {});
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：DSD 曲目不升頻"));
    s.playback.setOutput(QStringLiteral("WASAPI 獨占"), {}, {});
    emit s.playback.rateConversionChanged(conversion(State::DsdRemodulated));
    CHECK(s.up->statusText() ==
          QStringLiteral("目前這首 DSD64 → PCM 352.8 kHz → DSD256（重新調變）"));
    CHECK(s.up->panelStatusText() == QStringLiteral("DSD64 → PCM 352.8 kHz → DSD256（重新調變）"));
}
