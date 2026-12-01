#include "offline_render.h"

#include "library/cue_tracks.h"
#include "modules/core_services.h"
#include "modules/module_manager.h"
#include "offline_backend.h"
#include "offline_file.h"
#include "offline_paths.h"
#include "settings/volume_settings.h"

#include <auralis/dsd.h>

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

Q_LOGGING_CATEGORY(lcRender, "auralis.render")

namespace auralis::app {

namespace {

void printTo(FILE* stream, const QByteArray& text) {
    std::fwrite(text.constData(), 1, static_cast<size_t>(text.size()), stream);
    std::fflush(stream);
}

Error renderError(const QString& message) {
    return Error{message, 0, QStringLiteral("renderTrack")};
}

/// 原生 DSD 包裝器：轉換器調變出來的 DSD 框原封不動交給離線後端（寫成 DSF）。
/// DoP 只是傳輸用的包裝，內容相同，離線算圖不需要；DSD 來源曲目也照原樣寫出。
class NativeDsdSink final : public DsdSink {
public:
    QString name() const override { return QStringLiteral("原生 DSD（離線算圖）"); }
    Result<AudioFormat> open(const DsdFormat& format) override {
        m_frameBytes = format.bytesPerFrame();
        AudioFormat out;
        out.dsdRate = format.dsdRate;
        out.bits = 1;
        out.container = 32;
        out.channels = format.channels;
        return out;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override {
        std::memcpy(out, dsd, static_cast<std::size_t>(dsdFrames * m_frameBytes));
        return dsdFrames;
    }

private:
    int m_frameBytes = 0;
};

/// 每秒幾個音源樣本框；DSD 的一個樣本框是每聲道 32 個位元。
qint64 framesPerSecond(const AudioFormat& format) {
    return format.rate > 0 ? format.rate : format.dsdRate / 32;
}

QJsonObject formatJson(const AudioFormat& format) {
    return {{QStringLiteral("rate"), static_cast<qint64>(format.rate)},
            {QStringLiteral("dsdRate"), static_cast<qint64>(format.dsdRate)},
            {QStringLiteral("bits"), format.bits},
            {QStringLiteral("container"), format.container},
            {QStringLiteral("channels"), format.channels},
            {QStringLiteral("float"), format.isFloat}};
}

int fail(int code, const QString& message) {
    qCWarning(lcRender).noquote() << message;
    printTo(stderr, QStringLiteral("離線算圖：%1\n").arg(message).toUtf8());
    return code;
}

} // namespace

OfflineRenderOptions::OfflineRenderOptions()
    : m_render(
          QStringLiteral("render"),
          QStringLiteral("開發建置的離線算圖：輸入檔走和播放相同的處理鏈（ReplayGain → 等化器 → "
                         "升頻 → 音量），不開輸出裝置，寫到 --out（.wav 或 .dsf，只准在資料夾"
                         "或 AURALIS_RESEARCH_DIR 底下）"),
          QStringLiteral("輸入檔")),
      m_seconds(QStringLiteral("seconds"), QStringLiteral("搭配 --render：只算這麼多秒"),
                QStringLiteral("秒")),
      m_start(QStringLiteral("start"), QStringLiteral("搭配 --render：從第幾秒開始"),
              QStringLiteral("秒")),
      m_overwrite(QStringLiteral("overwrite"),
                  QStringLiteral("搭配 --render：輸出檔已存在時取代（預設拒絕）")) {}

void OfflineRenderOptions::addTo(QCommandLineParser& parser) const {
    parser.addOptions({m_render, m_seconds, m_start, m_overwrite});
}

bool OfflineRenderOptions::requested(const QCommandLineParser& parser) const {
    return parser.isSet(m_render) || parser.isSet(m_seconds) || parser.isSet(m_start) ||
           parser.isSet(m_overwrite);
}

Result<OfflineRenderRequest> OfflineRenderOptions::read(const QCommandLineParser& parser,
                                                        const QString& output,
                                                        const QString& workingDir) const {
    const auto invalid = [](const QString& message) {
        return Error{message, 0, QStringLiteral("OfflineRenderOptions::read")};
    };
    if (!parser.isSet(m_render) || parser.value(m_render).isEmpty()) {
        return invalid(QStringLiteral("--seconds、--start、--overwrite 要搭配 --render <輸入檔>"));
    }
    if (output.isEmpty()) {
        return invalid(QStringLiteral("--render 要搭配 --out <輸出.wav 或 .dsf>"));
    }
    OfflineRenderRequest request;
    request.input = QDir::toNativeSeparators(
        QDir::cleanPath(QDir(workingDir).absoluteFilePath(parser.value(m_render))));
    request.output = output;
    request.overwrite = parser.isSet(m_overwrite);
    bool valid = true;
    if (parser.isSet(m_seconds)) {
        request.seconds = parser.value(m_seconds).toDouble(&valid);
        if (!valid || !(request.seconds > 0.0)) {
            return invalid(QStringLiteral("--seconds 要是大於 0 的秒數"));
        }
    }
    if (parser.isSet(m_start)) {
        request.start = parser.value(m_start).toDouble(&valid);
        if (!valid || !(request.start >= 0.0)) {
            return invalid(QStringLiteral("--start 要是 0 以上的秒數"));
        }
    }
    return request;
}

Result<RenderSummary> renderTrack(core::EngineTrack track, core::ProcessorChainImpl& chain,
                                  int volume, const QString& outputPath) {
    RenderFileWriter writer(outputPath);
    OfflineBackend backend(writer);
    core::PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<NativeDsdSink>());
    engine.setVolume(volume);
    auto started = engine.play(std::move(track), backend);
    if (!started) {
        writer.cancel();
        return renderError(started.error().message);
    }
    std::optional<QString> failure;
    while (true) {
        // 先看結束了沒再看錯誤：曲尾的 drain 出錯時，轉換器的錯誤標記在解碼結束之前就設好
        const bool finished = engine.isFinished();
        if (const auto converter = engine.rateConverterError()) {
            failure = QStringLiteral("升頻外掛出錯：%1").arg(*converter);
        } else if (const auto output = engine.outputError()) {
            failure = output->error.message;
        } else if (const auto decode = finished ? engine.decodeError() : std::nullopt) {
            failure = decode->message;
        }
        if (failure || finished) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    RenderSummary summary;
    summary.status = engine.status();
    // 停引擎時離線後端把手上那一段寫完才結束
    engine.stop();
    if (failure) {
        writer.cancel();
        return renderError(*failure);
    }
    if (auto finished = writer.finish(); !finished) {
        return renderError(finished.error().message);
    }
    summary.frames = writer.frames();
    return summary;
}

int runOfflineRender(const OfflineRenderRequest& request, core::CoreServices& services,
                     core::ModuleManager& modules, const QString& dataDir,
                     const QString& settingsPath) {
    const QFileInfo input(request.input);
    if (!input.isFile()) {
        return fail(kRenderFailed, QStringLiteral("找不到輸入檔：%1").arg(request.input));
    }
    RenderOutputRules rules;
    rules.allowedRoots = {dataDir, qEnvironmentVariable("AURALIS_RESEARCH_DIR")};
    rules.forbiddenRoots = services.libraryManager.folders();
    rules.input = request.input;
    rules.overwrite = request.overwrite;
    const auto output = checkRenderOutput(request.output, QDir::currentPath(), rules);
    if (!output) {
        return fail(kRenderRejected, output.error().message);
    }
    // 處理器、轉換器都由模組依資料夾裡的設定註冊
    modules.startAll();
    auto opened = core::openTrack(TrackRef{request.input, 0}, services.sources);
    if (!opened) {
        return fail(kRenderFailed,
                    QStringLiteral("無法開啟輸入檔：%1").arg(opened.error().message));
    }
    core::EngineTrack track = std::move(opened).value();
    const qint64 rate = framesPerSecond(track.source->format());
    track.offsetFrame = std::llround(request.start * static_cast<double>(rate));
    if (request.seconds > 0.0) {
        const qint64 end = track.startFrame + track.offsetFrame +
                           std::llround(request.seconds * static_cast<double>(rate));
        track.endFrame = track.endFrame >= 0 ? std::min(track.endFrame, end) : end;
    }
    const AudioFormat sourceFormat = track.source->format();
    const int volume = core::savedVolume(settingsPath);
    qCInfo(lcRender).noquote() << "離線算圖" << request.input << "→" << output.value() << "音量"
                               << volume;
    const auto rendered =
        renderTrack(std::move(track), services.processors, volume, output.value());
    if (!rendered) {
        return fail(kRenderFailed, rendered.error().message);
    }
    const RenderSummary& summary = rendered.value();
    const QJsonObject json{
        {QStringLiteral("input"), request.input},
        {QStringLiteral("output"), output.value()},
        {QStringLiteral("sourceFormat"), formatJson(sourceFormat)},
        {QStringLiteral("outputFormat"), formatJson(summary.status.outputFormat)},
        {QStringLiteral("frames"), summary.frames},
        {QStringLiteral("volume"), volume},
        {QStringLiteral("bitPerfect"), summary.status.bitPerfect},
        {QStringLiteral("reasons"), QJsonArray::fromStringList(summary.status.reasons)}};
    printTo(stdout, QJsonDocument(json).toJson(QJsonDocument::Compact) + '\n');
    return 0;
}

} // namespace auralis::app
