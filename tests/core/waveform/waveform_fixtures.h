#pragma once

// 波形輪廓測試共用（T-235）：已知振幅的 PCM、已知位元密度的 DSF、輪廓的比對、.mem 音源。

#include <auralis/audio_format.h>
#include <auralis/audio_source.h>

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace auralis::test {

/// 一段固定振幅的聲音：amplitude 是滿刻度的比例。
struct Segment {
    double seconds = 0.0;
    double amplitude = 0.0;
};

AudioFormat pcmFormat(quint32 rate, quint16 bits, bool isFloat = false);

/// 依序接起來的幾段 ±amplitude 方波（每框換號），所有聲道相同，所以每一點的峰值都已知。
QByteArray segmentsPcm(const AudioFormat& format, const std::vector<Segment>& segments);

/// 把 pcm 編成 FLAC；失敗時丟 std::runtime_error。
void writeSegmentsFlac(const QString& path, const AudioFormat& format, const QByteArray& pcm);

/// DSF（立體聲、DSD64 的 multiple 倍），依序每段 seconds 秒、每個位元組都是 pattern。
struct DsdSegment {
    double seconds = 0.0;
    unsigned char pattern = 0x69;
};
void writeDsdSegments(const QString& path, int multiple, const std::vector<DsdSegment>& segments);

/// 進階輸出模組的 DSF／DFF 音源：主程式由模組登記，核心測試自己加進 SourceRegistry。
std::shared_ptr<ISourceFactory> dsdFactory();

/// peaks 第 from 到 to 點（不含）是否都在 amplitude 的 ±tolerance（0–255 的格數）裡。
bool peaksNear(const QByteArray& peaks, int from, int to, double amplitude, int tolerance = 2);

/// ToneFactory 給這個檔案的振幅：0.mem 到 3.mem 是 0.2、0.4、0.6、0.8，每首都不同。
double toneAmplitude(const QString& path);

/// 副檔名 .mem 的音源：輸出 seconds 秒、振幅 toneAmplitude(path) 的 CD 格式，不開檔。
/// realFiles 為 true 時改用 FFmpeg 真的開檔（檔案要先寫好）。每讀一次加一，再呼叫 onRead
/// （測試用來停住或改狀態）。failAfter 不是負的時，讀了那麼多次之後回傳錯誤。
class ToneFactory final : public ISourceFactory {
public:
    explicit ToneFactory(double toneSeconds = 5.0) : seconds(toneSeconds) {}
    QString name() const override { return QStringLiteral("測試音"); }
    QStringList extensions() const override { return {QStringLiteral("mem")}; }
    Result<std::unique_ptr<IAudioSource>> open(const QString& path) override;

    double seconds;
    bool realFiles = false;
    std::atomic<int> opened = 0;
    std::atomic<int> reads = 0;
    std::atomic<int> failAfter = -1;
    /// 在工作執行緒呼叫；開始播放前設好，之後不改。
    std::function<void(const QString& path, int read)> onRead;
};

} // namespace auralis::test
