#include "waveform_fixtures.h"

#include "../audio/engine_helpers.h"
#include "../audio/signal_writer.h"
#include "dsd_source.h"
#include "library_fixtures.h"

#include "audio/ffmpeg_source.h"

#include <QFileInfo>

#include <cmath>
#include <cstring>
#include <stdexcept>

namespace auralis::test {

namespace {

template <typename T> void putLe(QByteArray& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out.append(static_cast<char>((value >> (8 * i)) & 0xff));
    }
}

class ToneSource final : public IAudioSource {
public:
    ToneSource(ToneFactory& factory, QString path, std::unique_ptr<IAudioSource> inner)
        : m_factory(factory), m_path(std::move(path)), m_inner(std::move(inner)) {}
    AudioFormat format() const override { return m_inner->format(); }
    qint64 lengthFrames() const override { return m_inner->lengthFrames(); }
    Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        const int read = ++m_factory.reads;
        if (m_factory.onRead) {
            m_factory.onRead(m_path, read);
        }
        if (m_factory.failAfter >= 0 && read > m_factory.failAfter) {
            return Error{QStringLiteral("測試的讀取失敗"), 0, QStringLiteral("read")};
        }
        return m_inner->read(dest, maxFrames);
    }
    Result<qint64> seek(qint64 frame) override { return m_inner->seek(frame); }

private:
    ToneFactory& m_factory;
    QString m_path;
    std::unique_ptr<IAudioSource> m_inner;
};

} // namespace

AudioFormat pcmFormat(quint32 rate, quint16 bits, bool isFloat) {
    AudioFormat format;
    format.rate = rate;
    format.bits = bits;
    format.container = bits == 16 ? 16 : 32;
    format.channels = 2;
    format.isFloat = isFloat;
    return format;
}

QByteArray segmentsPcm(const AudioFormat& format, const std::vector<Segment>& segments) {
    QByteArray pcm;
    for (const Segment& segment : segments) {
        const auto frames = static_cast<qint64>(std::llround(segment.seconds * format.rate));
        QByteArray part(frames * format.bytesPerFrame(), Qt::Uninitialized);
        char* out = part.data();
        for (qint64 frame = 0; frame < frames; ++frame) {
            const double value = frame % 2 == 0 ? segment.amplitude : -segment.amplitude;
            for (int channel = 0; channel < format.channels; ++channel) {
                if (format.isFloat) {
                    const auto sample = static_cast<float>(value);
                    std::memcpy(out, &sample, sizeof(sample));
                } else if (format.container == 16) {
                    const auto sample = static_cast<qint16>(std::lround(value * 32767.0));
                    std::memcpy(out, &sample, sizeof(sample));
                } else {
                    const double full = std::ldexp(1.0, format.bits - 1) - 1.0;
                    const auto sample = static_cast<qint32>(
                        static_cast<quint32>(std::llround(value * full)) << (32 - format.bits));
                    std::memcpy(out, &sample, sizeof(sample));
                }
                out += format.container / 8;
            }
        }
        pcm.append(part);
    }
    return pcm;
}

void writeSegmentsFlac(const QString& path, const AudioFormat& format, const QByteArray& pcm) {
    const QString why = encodeFile(path, "flac", "flac", format, pcm);
    if (!why.isEmpty()) {
        throw std::runtime_error(why.toStdString());
    }
}

void writeDsdSegments(const QString& path, int multiple, const std::vector<DsdSegment>& segments) {
    constexpr quint32 kBlock = 4096;
    const quint32 rate = 2822400U * static_cast<quint32>(multiple);
    QByteArray channel;
    for (const DsdSegment& segment : segments) {
        channel.append(static_cast<qsizetype>(segment.seconds * rate / 8),
                       static_cast<char>(segment.pattern));
    }
    const quint64 samples = static_cast<quint64>(channel.size()) * 8;
    const qsizetype blocks = (channel.size() + kBlock - 1) / kBlock;
    channel.append(blocks * kBlock - channel.size(), '\0');
    const quint64 dataBytes = static_cast<quint64>(channel.size()) * 2;
    QByteArray out("DSD ", 4);
    putLe<quint64>(out, 28);
    putLe<quint64>(out, 28 + 52 + 12 + dataBytes);
    putLe<quint64>(out, 0);
    out.append("fmt ", 4);
    putLe<quint64>(out, 52);
    for (const quint32 value : {1U, 0U, 2U, 2U, rate, 1U}) {
        putLe<quint32>(out, value);
    }
    putLe<quint64>(out, samples);
    putLe<quint32>(out, kBlock);
    putLe<quint32>(out, 0);
    out.append("data", 4);
    putLe<quint64>(out, 12 + dataBytes);
    for (qsizetype block = 0; block < blocks; ++block) {
        const QByteArray part = channel.mid(block * kBlock, kBlock);
        out.append(part);
        out.append(part);
    }
    writeBytes(path, out);
}

std::shared_ptr<ISourceFactory> dsdFactory() {
    return std::make_shared<mod::out::DsdSourceFactory>();
}

bool peaksNear(const QByteArray& peaks, int from, int to, double amplitude, int tolerance) {
    for (int i = from; i < to; ++i) {
        const int value = static_cast<unsigned char>(peaks.at(i));
        if (std::abs(value - amplitude * 255.0) > tolerance) {
            return false;
        }
    }
    return true;
}

double toneAmplitude(const QString& path) {
    return 0.2 * (QFileInfo(path).baseName().toInt() + 1);
}

Result<std::unique_ptr<IAudioSource>> ToneFactory::open(const QString& path) {
    ++opened;
    std::unique_ptr<IAudioSource> inner;
    if (realFiles) {
        auto file = core::FfmpegSourceFactory().open(path);
        if (!file) {
            return file.error();
        }
        inner = std::move(file.value());
    } else {
        inner = std::make_unique<MemorySource>(cd(),
                                               segmentsPcm(cd(), {{seconds, toneAmplitude(path)}}));
    }
    return std::unique_ptr<IAudioSource>(
        std::make_unique<ToneSource>(*this, path, std::move(inner)));
}

} // namespace auralis::test
