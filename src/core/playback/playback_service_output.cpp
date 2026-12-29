// PlaybackService：輸出面板的切換（AC-02-6）與裝置錯誤的文字（AC-02-4）。
#include "playback/playback_service_impl.h"

#include <QLoggingCategory>
#include <QScopeGuard>

Q_DECLARE_LOGGING_CATEGORY(lcPlayback)

namespace auralis::core {

Result<bool> PlaybackServiceImpl::switchOutput(const OutputChoice& choice) {
    const auto factory = m_outputs.find(choice.backend);
    if (!factory) {
        return Error{tr("找不到輸出路徑：%1").arg(choice.backend), 0,
                     QStringLiteral("PlaybackServiceImpl::switchOutput")};
    }
    auto created = factory->create(choice.deviceId);
    if (!created) {
        qCWarning(lcPlayback).noquote() << "建立輸出失敗：" << created.error().message;
        return Error{tr("找不到這個輸出裝置"), 0,
                     QStringLiteral("PlaybackServiceImpl::switchOutput")};
    }
    // 還在開檔時以要開的那首與位置為準
    const bool resume = m_state == State::Playing || m_pendingEntry.has_value();
    const qint64 at = m_pendingEntry ? m_pendingOffset : m_positionMs;
    const auto current = m_pendingEntry ? m_pendingEntry : m_queue.current();
    // 開不了而停止時先不放掉內容：換回原本的輸出還要用
    m_switchingOutput = true;
    const auto finished = qScopeGuard([this] {
        m_switchingOutput = false;
        releaseMemory();
    });
    haltEngine();
    // 換輸出要同步回報成敗（設定頁與輸出面板照回傳值顯示），而且背景執行緒停好才能換後端，
    // 所以這裡等開始播放做完（換輸出是少數操作，開檔的等待留在這裡）
    waitForStart();
    const PlaybackSession session = m_session;
    auto previous = std::move(m_backend);
    const OutputChoice previousChoice = m_choice;
    m_backend = std::move(created).value();
    m_choice = choice;
    // 換了裝置，之前那個裝置的錯誤不再適用
    m_outputError.clear();
    // 引擎已停：讓模組在新輸出開啟前換好 DSD 包裝器（startEntry 再讀註冊的包裝器）
    emit outputPathChanging(choice.backend);
    if (!resume || !current) {
        setEngineInUse(false);
        updateOutputStatus();
        return true;
    }
    startEntry(current, at);
    waitForStart();
    if (m_state == State::Playing || m_outputError.isEmpty() || !previous) {
        // 成功；或新裝置不支援這些曲目的格式而照 AC-02-2 跳過（不是裝置錯誤）
        return true;
    }
    // 新裝置開不了（被佔用、不見了）：換回原本的輸出、從原位置繼續播（畫面規格 S-14）
    const QString failure = m_outputError;
    m_backend = std::move(previous);
    m_choice = previousChoice;
    m_outputError.clear();
    m_session = session; // 中間因開不了而停過，仍然是同一次播放
    emit outputPathChanging(previousChoice.backend);
    startEntry(current, at);
    waitForStart();
    return Error{failure, 0, QStringLiteral("PlaybackServiceImpl::switchOutput")};
}

void PlaybackServiceImpl::setBuffering(int decodeAheadMs, int deviceBufferMs) {
    m_buffering = {decodeAheadMs, deviceBufferMs};
}

void PlaybackServiceImpl::checkBuffering(bool trackEnded) {
    const bool ahead = m_buffering.decodeAheadMs != m_activeBuffering.decodeAheadMs;
    const bool device =
        m_deviceBufferUsed && m_buffering.deviceBufferMs != m_activeBuffering.deviceBufferMs;
    const auto entry = m_queue.current();
    if ((!ahead && !device) || !entry) {
        return;
    }
    fadeOutEngine();
    if (trackEnded) {
        // 這首送完了、正要換格式：從它的結尾重開只會多開一次裝置
        startNextAfter(entry->id);
        return;
    }
    startEntry(entry, m_positionMs);
}

bool PlaybackServiceImpl::checkRateConverter() {
    bool restart = false;
    if (const auto failure = m_engine.rateConverterError()) {
        // 轉換器出錯（AC-20-7）：只關掉它（模組已經換成別的就不動），通知 DSP，
        // 再以原取樣率從目前位置繼續；解碼執行緒已經停止送轉換後的資料
        qCWarning(lcPlayback).noquote() << "取樣率轉換器錯誤：" << *failure;
        m_processors.clearRateConverter(m_engine.rateConverter());
        emit rateConverterFailed(*failure);
        restart = true;
    }
    const quint64 generation = m_processors.rateConverter().generation;
    if (generation != m_converterGeneration) {
        // 設定改了（開啟、關閉、換外掛）：引擎在開始播放時取轉換器，接續的曲目也照那時的設定，
        // 所以一律從目前位置重開，之後的曲目才用新的設定
        restart = true;
        m_converterGeneration = generation;
    }
    const auto entry = m_queue.current();
    if (!restart || !entry) {
        return false;
    }
    // 丟掉緩衝裡還沒播的部分，從目前位置以新的設定重開裝置（AC-20-3，允許短暫停頓）；
    // 關之前先淡出，切斷點不在有聲音的地方
    fadeOutEngine();
    startEntry(entry, m_positionMs);
    return true;
}

bool PlaybackServiceImpl::checkProcessorRedo() {
    // 拖曳等化器時要求接連而來：重新開始播放後至少播這麼久才再重開（不然一路都在停頓）
    constexpr auto kRestartInterval = std::chrono::milliseconds(250);
    const quint64 generation = m_processors.redoGeneration();
    if (generation == m_redoGeneration) {
        return false;
    }
    if (!m_engine.redoNeedsRestart()) {
        // PCM 由解碼執行緒自己收回緩衝重做；DSD 直通不經處理器
        m_redoGeneration = generation;
        return false;
    }
    const auto entry = m_queue.current();
    if (std::chrono::steady_clock::now() - m_lastRedoRestart < kRestartInterval || !entry) {
        return false; // 世代不記下：下一次輪詢再看
    }
    // 經轉換器、DSD 轉 PCM：濾波狀態移不回去，收不回緩衝，改從目前位置重開（允許短暫停頓）
    m_redoGeneration = generation;
    fadeOutEngine();
    startEntry(entry, m_positionMs);
    m_redoSeq = m_startSeq.load();
    return true;
}

QString PlaybackServiceImpl::deviceErrorText(OutputErrorKind kind, const Error& error) const {
    qCWarning(lcPlayback).noquote() << "輸出裝置錯誤：" << error.call << error.message;
    switch (kind) {
    case OutputErrorKind::DeviceBusy:
        return tr("裝置被其他程式使用中");
    case OutputErrorKind::DeviceLost:
        return tr("輸出裝置已中斷連線");
    case OutputErrorKind::Other:
    case OutputErrorKind::FormatNotSupported:
        break;
    }
    // 有 HRESULT 的是系統錯誤碼的說明，不給使用者看；其他是核心自己寫的中文原因
    return error.hresult != 0 ? tr("無法開啟輸出裝置") : error.message;
}

} // namespace auralis::core
