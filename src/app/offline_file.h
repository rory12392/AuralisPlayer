#pragma once

#include "offline_backend.h"

#include <QSaveFile>
#include <QString>

#include <array>
#include <vector>

namespace auralis::app {

/// 離線算圖的輸出檔：PCM 寫 WAV、DSD 寫 DSF（副檔名決定，和處理鏈的輸出不符時 begin() 拒絕）。
/// 先寫同資料夾的暫存檔，finish() 才改名成正式檔名；cancel()、finish() 失敗、或沒 finish() 就
/// 解構時暫存檔刪掉，所以失敗時不留半個檔。
/// WAV：樣本原樣寫出（交錯、小端、整數左對齊在容器裡）；16／32 位元整數是 PCM，32 位元浮點是
/// IEEE float，有效位元少於容器（24-in-32）或超過兩聲道時用 WAVE_FORMAT_EXTENSIBLE 記有效位元。
/// DSF：每聲道 4096 位元組一個區塊、LSB first（核心的 DSD 是 MSB first、每聲道 4 位元組交錯，
/// 寫的時候反轉每個位元組的位元順序並分到各聲道的區塊），最後一個區塊補 0。
/// 執行緒：begin()、finish()、cancel() 在呼叫端執行緒；write() 在離線後端的執行緒，
/// 兩者不同時進行（begin 在後端開始前、finish 在後端停止後）。
class RenderFileWriter final : public OfflineSink {
public:
    explicit RenderFileWriter(const QString& path);
    ~RenderFileWriter() override;

    Result<bool> begin(const AudioFormat& format) override;
    bool write(const std::byte* data, qint64 frames) override;
    QString error() const override { return m_error; }

    /// 寫完：補 DSF 最後一個區塊、填標頭的大小、改名成正式檔名。
    Result<bool> finish();
    /// 放棄：刪掉暫存檔。
    void cancel();

    /// 寫出的樣本框數（DSD 是每聲道 32 位元的框）。
    qint64 frames() const noexcept { return m_frames; }

private:
    enum class Kind { Wav, Dsf };

    QByteArray wavHeader() const;
    QByteArray dsfHeader() const;
    bool writeBytes(const char* data, qint64 size);
    bool writeDsf(const std::byte* data, qint64 frames);
    bool flushDsfBlocks();

    QString m_path;
    Kind m_kind = Kind::Wav;
    QSaveFile m_file;
    AudioFormat m_format;
    QString m_error;
    qint64 m_frames = 0;
    qint64 m_dataBytes = 0;
    /// DSF：各聲道正在填的區塊與填到哪。
    std::vector<std::array<quint8, 4096>> m_blocks;
    qsizetype m_blockFill = 0;
};

} // namespace auralis::app
