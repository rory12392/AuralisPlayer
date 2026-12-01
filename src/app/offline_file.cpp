#include "offline_file.h"

#include <QFileInfo>
#include <QtEndian>

#include <cstring>

namespace auralis::app {

namespace {

constexpr qsizetype kDsfBlockBytes = 4096;
/// WAV 的 RIFF 大小欄是 32 位元：資料加標頭不能超過 4 GB。
constexpr qint64 kWavLimit = 0xFFFFFFFFll - 128;

void appendU16(QByteArray& out, quint16 value) {
    const quint16 le = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&le), sizeof(le));
}

void appendU32(QByteArray& out, quint32 value) {
    const quint32 le = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&le), sizeof(le));
}

void appendU64(QByteArray& out, quint64 value) {
    const quint64 le = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&le), sizeof(le));
}

/// 一個位元組的位元順序反過來（MSB first ↔ LSB first）。
constexpr std::array<quint8, 256> kReversed = [] {
    std::array<quint8, 256> table{};
    for (int value = 0; value < 256; ++value) {
        quint8 reversed = 0;
        for (int bit = 0; bit < 8; ++bit) {
            if (value & (1 << bit)) {
                reversed = static_cast<quint8>(reversed | (0x80 >> bit));
            }
        }
        table[static_cast<std::size_t>(value)] = reversed;
    }
    return table;
}();

/// DSF 的 channel type：1 單聲道、2 立體聲、3 三聲道、4 四聲道（quad）、6 五聲道、7 5.1。
quint32 dsfChannelType(quint16 channels) {
    switch (channels) {
    case 1:
    case 2:
    case 3:
    case 4:
        return channels;
    case 5:
        return 6;
    case 6:
        return 7;
    default:
        return 0;
    }
}

bool isDsd(const AudioFormat& format) {
    return format.dsdRate > 0;
}

Error writerError(const QString& message) {
    return Error{message, 0, QStringLiteral("RenderFileWriter")};
}

} // namespace

RenderFileWriter::RenderFileWriter(const QString& path) : m_path(path), m_file(path) {
    m_kind = QFileInfo(path).suffix().compare(QStringLiteral("dsf"), Qt::CaseInsensitive) == 0
                 ? Kind::Dsf
                 : Kind::Wav;
}

RenderFileWriter::~RenderFileWriter() {
    cancel();
}

Result<bool> RenderFileWriter::begin(const AudioFormat& format) {
    if (m_kind == Kind::Wav && isDsd(format)) {
        return writerError(QStringLiteral("處理鏈的輸出是 DSD，--out 要用 .dsf"));
    }
    if (m_kind == Kind::Dsf && !isDsd(format)) {
        return writerError(QStringLiteral("處理鏈的輸出是 PCM，--out 要用 .wav"));
    }
    if (m_kind == Kind::Dsf && dsfChannelType(format.channels) == 0) {
        return writerError(
            QStringLiteral("DSF 只能放 1–6 聲道（這首 %1 聲道）").arg(format.channels));
    }
    m_format = format;
    if (!m_file.open(QIODevice::WriteOnly)) {
        return writerError(QStringLiteral("無法建立輸出檔：%1").arg(m_file.errorString()));
    }
    if (m_kind == Kind::Dsf) {
        m_blocks.assign(format.channels, {});
        m_blockFill = 0;
    }
    // 先寫大小為 0 的標頭佔位，finish() 回頭填
    const QByteArray header = m_kind == Kind::Wav ? wavHeader() : dsfHeader();
    if (!writeBytes(header.constData(), header.size())) {
        return writerError(m_error);
    }
    return true;
}

bool RenderFileWriter::write(const std::byte* data, qint64 frames) {
    if (m_kind == Kind::Dsf) {
        return writeDsf(data, frames);
    }
    const qint64 bytes = frames * m_format.bytesPerFrame();
    if (m_dataBytes + bytes > kWavLimit) {
        m_error = QStringLiteral("輸出超過 WAV 的 4 GB 上限，請用 --seconds 縮短");
        return false;
    }
    if (!writeBytes(reinterpret_cast<const char*>(data), bytes)) {
        return false;
    }
    m_dataBytes += bytes;
    m_frames += frames;
    return true;
}

bool RenderFileWriter::writeDsf(const std::byte* data, qint64 frames) {
    // 核心的排列：每框每聲道 4 位元組交錯、MSB first → DSF 各聲道的區塊、LSB first
    const int channels = m_format.channels;
    const auto* bytes = reinterpret_cast<const quint8*>(data);
    for (qint64 f = 0; f < frames; ++f) {
        for (int ch = 0; ch < channels; ++ch) {
            const quint8* in = bytes + (f * channels + ch) * 4;
            quint8* out = m_blocks[static_cast<std::size_t>(ch)].data() + m_blockFill;
            for (int b = 0; b < 4; ++b) {
                out[b] = kReversed[in[b]];
            }
        }
        m_blockFill += 4;
        if (m_blockFill == kDsfBlockBytes && !flushDsfBlocks()) {
            return false;
        }
    }
    m_frames += frames;
    return true;
}

bool RenderFileWriter::flushDsfBlocks() {
    for (auto& block : m_blocks) {
        if (!writeBytes(reinterpret_cast<const char*>(block.data()), kDsfBlockBytes)) {
            return false;
        }
        m_dataBytes += kDsfBlockBytes;
    }
    m_blockFill = 0;
    return true;
}

bool RenderFileWriter::writeBytes(const char* data, qint64 size) {
    if (m_file.write(data, size) != size) {
        m_error = QStringLiteral("寫入輸出檔失敗：%1").arg(m_file.errorString());
        return false;
    }
    return true;
}

Result<bool> RenderFileWriter::finish() {
    if (!m_file.isOpen()) {
        return writerError(QStringLiteral("輸出檔沒有開始寫"));
    }
    if (m_kind == Kind::Dsf && m_blockFill > 0) {
        for (auto& block : m_blocks) {
            std::memset(block.data() + m_blockFill, 0,
                        static_cast<std::size_t>(kDsfBlockBytes - m_blockFill));
        }
        if (!flushDsfBlocks()) {
            cancel();
            return writerError(m_error);
        }
    }
    const QByteArray header = m_kind == Kind::Wav ? wavHeader() : dsfHeader();
    if (!m_file.seek(0) || !writeBytes(header.constData(), header.size())) {
        if (m_error.isEmpty()) {
            m_error = QStringLiteral("寫入輸出檔失敗：%1").arg(m_file.errorString());
        }
        cancel();
        return writerError(m_error);
    }
    if (!m_file.commit()) {
        return writerError(QStringLiteral("無法存成 %1：%2").arg(m_path, m_file.errorString()));
    }
    return true;
}

void RenderFileWriter::cancel() {
    if (m_file.isOpen()) {
        m_file.cancelWriting();
        m_file.commit(); // 取消後的 commit 只刪暫存檔、不動正式檔名
    }
}

QByteArray RenderFileWriter::wavHeader() const {
    const quint16 channels = m_format.channels;
    const quint16 container = m_format.container;
    const quint32 blockAlign = static_cast<quint32>(m_format.bytesPerFrame());
    const bool extensible = (!m_format.isFloat && m_format.bits != container) || channels > 2;
    QByteArray fmt;
    appendU16(fmt, extensible ? 0xFFFE : (m_format.isFloat ? 3 : 1));
    appendU16(fmt, channels);
    appendU32(fmt, m_format.rate);
    appendU32(fmt, m_format.rate * blockAlign);
    appendU16(fmt, static_cast<quint16>(blockAlign));
    appendU16(fmt, container);
    if (extensible) {
        appendU16(fmt, 22);
        appendU16(fmt, m_format.bits);
        appendU32(fmt, channels == 1 ? 0x4 : channels == 2 ? 0x3 : 0);
        // KSDATAFORMAT_SUBTYPE_PCM／IEEE_FLOAT：{0000000x-0000-0010-8000-00AA00389B71}
        appendU32(fmt, m_format.isFloat ? 3 : 1);
        fmt.append("\x00\x00\x10\x00\x80\x00\x00\xAA\x00\x38\x9B\x71", 12);
    }
    QByteArray header;
    header.append("RIFF", 4);
    appendU32(header, static_cast<quint32>(4 + 8 + fmt.size() + 8 + m_dataBytes));
    header.append("WAVEfmt ", 8);
    appendU32(header, static_cast<quint32>(fmt.size()));
    header.append(fmt);
    header.append("data", 4);
    appendU32(header, static_cast<quint32>(m_dataBytes));
    return header;
}

QByteArray RenderFileWriter::dsfHeader() const {
    constexpr quint64 kHeaderBytes = 28 + 52 + 12;
    QByteArray header;
    header.append("DSD ", 4);
    appendU64(header, 28);
    appendU64(header, kHeaderBytes + static_cast<quint64>(m_dataBytes));
    appendU64(header, 0); // 沒有 ID3 標籤
    header.append("fmt ", 4);
    appendU64(header, 52);
    appendU32(header, 1); // 格式版本
    appendU32(header, 0); // DSD raw
    appendU32(header, dsfChannelType(m_format.channels));
    appendU32(header, m_format.channels);
    appendU32(header, m_format.dsdRate);
    appendU32(header, 1); // 每樣本 1 位元，LSB first
    appendU64(header, static_cast<quint64>(m_frames) * 32);
    appendU32(header, static_cast<quint32>(kDsfBlockBytes));
    appendU32(header, 0);
    header.append("data", 4);
    appendU64(header, 12 + static_cast<quint64>(m_dataBytes));
    return header;
}

} // namespace auralis::app
