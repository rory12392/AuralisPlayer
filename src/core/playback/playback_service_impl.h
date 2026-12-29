#pragma once

#include "audio/next_track.h"
#include "audio/output_registry_impl.h"
#include "audio/playback_engine.h"
#include "audio/processor_chain_impl.h"
#include "audio/source_registry_impl.h"
#include "playback/playback_queue.h"
#include "playback/playback_service_memory.h"
#include "playback/playback_service_session.h"
#include "playback/underrun_log.h"

#include <auralis/playback_service.h>

#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace auralis::core {

/// 毫秒與樣本框換算用的每秒樣本框數（PlaybackService 的幾個實作檔共用）。
inline qint64 framesPerSecond(const AudioFormat& format) {
    return format.rate > 0 ? format.rate : format.dsdRate / 32;
}

/// PlaybackService 的實作：佇列（PlaybackQueue）＋播放引擎＋下一首提供者。
/// UI 執行緒擁有；引擎在準備執行緒向它要下一首（nextTrackAfter），那裡只碰有鎖的佇列與 token 表、
/// 開檔，訊號排進 UI 執行緒才發。
/// 正在聽哪一首、播完沒、裝置錯誤都由 50 毫秒的計時器輪詢引擎得知（poll）。
/// 開始播放（開檔、探測格式、開裝置、預填緩衝）在自己的背景執行緒做，UI 執行緒只送出要求，
/// 完成時在 UI 執行緒收到結果再發狀態訊號（Architecture §5）。要求有序號：之後的操作（播放別首、
/// 停止、跳轉、暫停）取代還沒完成的要求，舊的結果晚到時丟掉。要求還沒完成時引擎歸背景執行緒，
/// UI 執行緒不碰它（音量除外）。
class PlaybackServiceImpl final : public PlaybackService, private NextTrackProvider {
    Q_OBJECT

public:
    PlaybackServiceImpl(SourceRegistryImpl& sources, OutputRegistryImpl& outputs,
                        ProcessorChainImpl& processors, QObject* parent = nullptr);
    /// seed 決定隨機播放的順序（測試用）。
    PlaybackServiceImpl(SourceRegistryImpl& sources, OutputRegistryImpl& outputs,
                        ProcessorChainImpl& processors, quint32 seed, QObject* parent = nullptr);
    ~PlaybackServiceImpl() override;

    void playFrom(const QList<TrackRef>& tracks, int index) override;
    void enqueueNext(const QList<TrackRef>& tracks) override;
    void enqueueLast(const QList<TrackRef>& tracks) override;
    void playAt(int index) override;
    void remove(const QList<quint64>& ids) override;
    void move(int from, int to) override;
    void clear() override;
    QList<QueueEntry> queue() const override { return m_queue.entries(); }
    int currentIndex() const override { return m_queue.currentIndex(); }
    std::optional<QueueEntry> currentEntry() const override { return m_queue.current(); }

    void play() override;
    void pause() override;
    void togglePause() override;
    void stop() override;
    void next() override;
    void previous() override;
    void seek(qint64 positionMs) override;

    State state() const override { return m_state; }
    qint64 positionMs() const override { return m_positionMs; }
    qint64 durationMs() const override { return m_durationMs; }
    RepeatMode repeatMode() const override { return m_queue.repeat(); }
    void setRepeatMode(RepeatMode mode) override;
    bool shuffle() const override { return m_queue.shuffle(); }
    void setShuffle(bool on) override;
    OutputStatus outputStatus() const override { return m_output; }

    int volume() const override { return m_engine.volume(); }
    void setVolume(int percent) override;
    bool volumeAvailable() const override { return m_volumeAvailable; }
    QString volumeUnavailableReason() const override;
    RateConversionStatus rateConversion() const override { return m_rateStatus; }
    PlaybackSnapshot snapshot() const override;

    /// 核心內部：指定輸出後端（測試用 Capture；之後輸出面板選裝置時用）。會先停止播放。
    /// 沒有指定時，第一次播放用 OutputRegistry 的第一個輸出路徑的第一個裝置。
    void setOutputBackend(std::unique_ptr<IOutputBackend> backend);

    /// 輸出面板的一個選項：輸出路徑（工廠名稱）＋裝置。
    struct OutputChoice {
        QString backend;
        QString deviceId;
        QString deviceName;
        friend bool operator==(const OutputChoice&, const OutputChoice&) = default;
    };
    /// 核心內部：換輸出路徑或裝置（輸出面板，AC-02-6），播放中時從目前位置繼續。
    /// 新裝置開不了（被佔用、不見了）時換回原本的輸出、從原位置繼續播，回傳原因；
    /// 新裝置不支援目前曲目的格式時照 AC-02-2 跳到下一首。停止或暫停時只記下選擇。
    Result<bool> switchOutput(const OutputChoice& choice);
    /// 目前選的輸出；還沒選、也還沒播過時是空的（第一次播放時選第一個輸出路徑的第一個裝置）。
    OutputChoice outputChoice() const { return m_choice; }
    /// 核心內部：解碼超前（500／1000／2000 毫秒）與裝置緩衝（0 是裝置預設；20／50／100 毫秒）。
    /// 播放中改了，下一次輪詢從目前位置重開裝置生效（之前連續改幾次只重開一次）；停止、暫停時
    /// 不做事，下一次播放生效；開檔途中等那次做完再重開。只存值，不讀寫設定檔。
    void setBuffering(int decodeAheadMs, int deviceBufferMs);
    /// 核心內部：先把目前與下一首整個讀進記憶體再播（AC-32-1）；limitBytes 是單檔上限，超過的照
    /// 一般方式。播放中開啟從下一首生效、立刻開始預讀；關閉時正在播的用記憶體到這首結束。
    /// 不等讀檔；只存值，不讀寫設定檔。預設關閉。
    void setMemoryPlayback(bool on, qint64 limitBytes);
    /// 核心內部：快照裡低干擾各項的來源，UI 執行緒。
    /// snapshot() 在播放中與暫停中呼叫，停止時不呼叫。
    /// 來源要用的東西先拆掉時，拆之前傳空的進來。
    void setLowInterferenceSource(std::function<void(LowInterferenceStatus&)> source) {
        m_lowInterferenceSource = std::move(source);
    }
    /// 核心內部：輪詢一次引擎（計時器每 50 毫秒呼叫；測試直接呼叫）。
    void poll();
    /// 核心內部：等送出的開始播放要求在背景做完（含開不了而接著送出的下一首），結果在這裡處理，
    /// 回傳時狀態訊號都已發出。會等開檔，所以只給換輸出（switchOutput）、命令列截圖與測試用。
    void waitForStart();
    /// 核心內部：關程式時收模組之前呼叫。照「停止」發訊號；回傳後不再呼叫音源工廠、處理器與輸出，也
    /// 不能再播。直接停、不淡出；會等手上那次開檔或讀檔（原本在解構時等）。重複呼叫不做事。
    void shutdown();
    /// 核心內部：給測試讀欠載次數。
    const PlaybackEngine& engine() const { return m_engine; }
    /// 核心內部：給測試換讀檔器、看內容。
    PlaybackContentCache& contentCache() { return m_memory.cache(); }
    /// 輸出監看（ModuleHost::outputMonitor() 的實體，引擎擁有）。
    OutputMonitor& outputMonitor() { return m_engine.monitor(); }

signals:
    /// 核心內部（播放紀錄，AC-30-1）：開始送出一首的聲音，在同一次的 trackChanged 之前發。
    /// continuing 為 true 是接著同一次播放從目前位置重開（暫停後繼續、要重開的跳轉、換輸出、
    /// 處理器或轉換器要求重開、裝置錯誤後繼續）；false 是新的一次（從位置 0 開始、自動接續、
    /// 重複單曲重播）。
    void playStarted(bool continuing);
    /// 核心內部（播放紀錄）：播放中不重開裝置的跳轉，在新位置的 positionChanged 之前發。
    void seeked();
    /// 核心內部（外掛的當掉標記，AC-25-3）：引擎可能在用輸出外掛。true 在開始播放的要求交給背景
    /// 執行緒之前同步發，接收端在這裡寫好的標記一定早於外掛啟動；false 在引擎真的停好之後才發
    /// （取消開檔時要等背景做完）。換首、跳過開不了的、重開裝置時維持 true。解構時不發。
    void engineInUseChanged(bool inUse);

private:
    /// 交給引擎的每一首的資訊（token 每次交出都不同，重複單曲重播也是新的）。
    struct TokenInfo {
        quint64 entryId = 0;
        qint64 durationMs = -1;
        /// 音源每秒幾個樣本框（毫秒與樣本框換算）。
        qint64 sourceRate = 0;
        /// 從記憶體播放，或沒有的原因。
        TrackMemory memory;
    };

    std::optional<EngineTrack> nextTrack() override { return std::nullopt; }
    std::optional<EngineTrack> nextTrackAfter(quint64 token,
                                              const std::function<bool()>& cancelled) override;

    /// 緩衝大小的設定（setBuffering）。
    struct Buffering {
        int decodeAheadMs = 500;
        int deviceBufferMs = 0;
    };

    /// 背景執行緒的一個要求：開始播放 entry，或（entry 空的）只把引擎停下來。
    struct StartJob {
        quint64 seq = 0;
        std::optional<QueueEntry> entry;
        qint64 offsetMs = 0;
        IOutputBackend* backend = nullptr;
        std::shared_ptr<DsdSink> dsdSink;
        std::shared_ptr<DsdToPcm> dsdToPcm;
        Buffering buffering;
        /// 不在記憶體裡時要不要等它讀完（只有記憶體播放開著時有意義）。
        MemorySourceRegistry::Mode memoryMode = MemorySourceRegistry::Mode::Read;
        quint64 readId = 0; ///< PlaybackMemory::startReading()
        /// 停引擎之前先把正在送的聲音淡出（fadeOutEngine）；還沒開始就被取代時留給取代它的那個。
        bool fadeOut = false;
    };
    /// 要求做完的結果（交回 UI 執行緒）。
    struct StartResult {
        quint64 seq = 0;
        std::optional<QueueEntry> entry;
        qint64 offsetMs = 0;
        /// 開不了檔（AC-01-3）。
        std::optional<Error> openError;
        /// 開了檔但輸出開不了或啟動失敗；種類與 DSD 包裝器不相容在下面兩欄。
        std::optional<Error> startError;
        OutputErrorKind errorKind = OutputErrorKind::Other;
        bool dsdRejected = false;
        quint64 token = 0;
        AudioFormat outputFormat;
        /// 這次用的緩衝大小，與輸出照不照裝置緩衝的設定。
        Buffering buffering;
        bool deviceBufferUsed = false;
    };

    /// 開檔並登記 token；可以在任何執行緒呼叫。後三個只有記憶體播放開著時用到。
    Result<EngineTrack> openTrack(const QueueEntry& entry, qint64 offsetMs,
                                  MemorySourceRegistry::Mode mode, quint64 readId,
                                  const std::function<bool()>& cancelled);
    std::optional<TokenInfo> tokenInfo(quint64 token) const;
    /// 從 entry 的 offsetMs 開始播（送出要求，不等）；開不了的跳到下一首（AC-01-3）。
    /// 沒有能播的就停止。automatic：接著上一首自動播的，不等整個檔讀進記憶體。
    void startEntry(std::optional<QueueEntry> entry, qint64 offsetMs = 0, bool automatic = false);
    /// startEntry 與跳過開不了的曲目時用：照 m_startTries 限制最多試整個佇列一輪。
    void requestStart(std::optional<QueueEntry> entry, qint64 offsetMs);
    /// 把要求交給背景執行緒（取代還沒開始的那個）；之後引擎歸背景執行緒，直到結果回來。
    void postJob(StartJob job);
    /// 背景執行緒：一個一個做要求。
    void starterLoop();
    void quitStarter(); ///< UI 執行緒：放棄還沒做的要求，等它結束。
    StartResult runJob(StartJob job);
    /// UI 執行緒：處理背景交回的結果（舊序號的丟掉）。
    void drainStartResults();
    void finishStart(const StartResult& result);
    /// 開不了或裝置不支援：記下、接著試下一首。
    void skipAndContinue(const QueueEntry& entry, const QString& reason);
    /// 記下開不了的曲目並通知（AC-01-3）。
    void markUnplayable(const QueueEntry& entry, const QString& reason);
    IOutputBackend* ensureBackend();
    void onTokenChanged(quint64 token);
    void onFinished();
    /// 停下引擎，之後不接著播。
    void stopEngine();
    /// 停下引擎但接著就要重開：不發 engineInUseChanged(false)；結果沒有重開時由呼叫端補發。
    void haltEngine();
    void setEngineInUse(bool inUse);
    /// 從目前位置重開前（AC-20-3）：引擎在 UI 執行緒手上（沒有開始中的要求）時呼叫，請背景執行緒
    /// 先淡出再停，不等（裝置緩衝長時要 0.3 秒以上）。之後引擎歸背景執行緒，接著一定要呼叫
    /// startEntry()。
    void fadeOutEngine();
    void stopWithError(const QString& error);
    /// 裝置錯誤給使用者看的原因（AC-02-4）；技術細節寫進日誌。
    QString deviceErrorText(OutputErrorKind kind, const Error& error) const;
    void setState(State state);
    void setPosition(qint64 positionMs);
    void updateOutputStatus();

    // ---- 下一首（playback_service_next.cpp） ----

    /// 佇列改變後：引擎最近一次要到的那首和現在的佇列不符就撤回。
    void afterQueueChange();
    /// 最近一次向佇列要下一首時選的，現在再選一次是不是不同了（已經換到那首、還沒要過時 false）。
    bool askedNextOutdated() const;
    /// 重新開始播放：之前要過的不再算。引擎停好之後呼叫，任何執行緒。
    void forgetAskedNext();
    /// 從一首往下走一步：下一首（沒有時空的），與途中越過、開不了的。
    struct NextStep {
        std::optional<QueueEntry> next;
        QList<quint64> skipped;
    };
    /// automatic 的意思同 PlaybackQueue::nextAfter。
    NextStep stepFrom(quint64 id, bool automatic) const;
    /// 真的越過 ids 了：提早準備時發現開不了、還沒通知過的，現在照順序各通知一次（AC-01-3）。
    void notifySkipped(const QList<quint64>& ids);
    /// 自動接續：通知越過的，再從 id 的下一首開始播（沒有就停止）。
    void startNextAfter(quint64 id);
    /// 提早準備時發現開不了的一首，還沒通知。
    struct SkippedTrack {
        quint64 entryId = 0;
        TrackRef track;
        QString reason;
    };
    /// 取走記下的那首（沒有時空的）。
    std::optional<SkippedTrack> takeSkipped(quint64 id);

    /// 輪詢時：轉換器出錯（關掉它、通知）或設定改變，正在播的受影響就從目前位置重開
    /// （AC-20-3、AC-20-7）。重開了回傳 true。
    bool checkRateConverter();
    /// 輪詢時：處理器要求重做（AC-21-6），正在播的收不回緩衝（經轉換器、DSD 轉 PCM）就從目前位置
    /// 重開；PCM 由引擎自己收回重做，DSD 直通不做事。重開了回傳 true。
    bool checkProcessorRedo();
    /// 輪詢的最後：緩衝大小的設定和這次開裝置時用的不同，就從目前位置重開。要在曲目與位置更新之後
    /// 呼叫，才不會回到上一首。trackEnded（PlaybackEnginePosition::ended）時直接從下一首開始。
    void checkBuffering(bool trackEnded);

    // ---- 記憶體播放（playback_service_memory.cpp，UI 執行緒，都不等讀檔） ----

    /// 正在播（或暫停在）的那首是怎麼開的。
    TrackMemory playingMemory() const { return tokenInfo(m_token).value_or(TokenInfo{}).memory; }
    /// 播放中：請預讀執行緒先讀下一首；和上次相同就不做事。
    void updatePreload();
    /// 要改播 entry（空的是只停止）之前，m_pendingEntry 還是舊的時呼叫：預讀的不再需要就放棄。
    void yieldPreload(const std::optional<QueueEntry>& entry);
    /// 不該再留著的放掉：停止時全部；設定關閉時只留正在播的，暫停中也不留。
    void releaseMemory();
    /// 填快照裡記憶體播放的狀態。
    void fillMemoryStatus(LowInterferenceStatus& status) const;

    // ---- 狀態快照（playback_service_snapshot.cpp） ----

    /// 開始播放成功（引擎回到 UI 執行緒手上）：從停止開始的是新的一次，否則接著累計。
    void beginSnapshot();
    /// 把引擎的最低水位、欠載與經過的時間加進這次播放（每次輪詢）。
    void collectSnapshot();
    /// 引擎要停止或交給背景執行緒之前：收最後一次、留下當時的快照，之後不再碰引擎。
    void freezeSnapshot();
    PlaybackSnapshot liveSnapshot() const;
    /// 欠載變多時寫日誌（AC-32-6）；stopping 為 true 是引擎要停了，還沒寫的現在寫。
    void logUnderruns(bool stopping);

    SourceRegistryImpl& m_sources;
    OutputRegistryImpl& m_outputs;
    ProcessorChainImpl& m_processors;
    PlaybackQueue m_queue;
    std::unique_ptr<IOutputBackend> m_backend;
    OutputChoice m_choice;

    mutable std::mutex m_tokenMutex;
    std::unordered_map<quint64, TokenInfo> m_tokens;
    quint64 m_nextToken = 1;

    /// 準備執行緒寫、UI 執行緒讀的（m_nextMutex 保護）。拿著它時可以再拿佇列的鎖，反過來不行；
    /// 不開檔、不發訊號。
    mutable std::mutex m_nextMutex;
    /// 最近一次向佇列要下一首：替哪個 token 要的、接在哪一首後面、選了哪首（0 是沒有下一首）。
    struct AskedNext {
        quint64 token = 0;
        quint64 afterId = 0;
        quint64 chosenId = 0;
    };
    AskedNext m_askedNext;
    std::vector<SkippedTrack> m_skippedTracks;

    // 以下只在 UI 執行緒
    State m_state = State::Stopped;
    /// 最後一次 engineInUseChanged 的值。
    bool m_engineInUse = false;
    quint64 m_token = 0;
    qint64 m_positionMs = 0;
    qint64 m_durationMs = -1;
    qint64 m_sourceRate = 0;
    qint64 m_outputRate = 0;
    QString m_outputError;
    OutputStatus m_output;
    /// m_output.reasons 裡音量那一項的位置，沒有音量那一項時是它該插入的位置（輸出端的原因之前，
    /// T-194）；不能調音量或沒在播時 -1。暫停中、換首開檔途中改音量時照這個位置換掉或插入。
    qsizetype m_outputVolumeAt = -1;
    /// m_output.reasons 在 m_outputVolumeAt 那一項是不是音量的原因。
    bool m_outputHasVolume = false;
    /// 目前的曲目能不能調音量（DSD 直通時不能）；停止時回到 true。
    bool m_volumeAvailable = true;
    /// 正在播的曲目經不經轉換器（暫停時、換首開檔途中保留，停止時 Off）。
    RateConversionStatus m_rateStatus;
    /// 這次播放開始時用的轉換器世代（和處理器鏈的比對，知道設定改了沒）。
    quint64 m_converterGeneration = 0;
    /// 看過的處理器重做要求的世代，與上次因它重開、重新開始播放的時間（拖曳時兩次重開之間
    /// 照常播一段；重開要多久看裝置緩衝，所以不從送出要求時算）。
    quint64 m_redoGeneration = 0;
    std::chrono::steady_clock::time_point m_lastRedoRestart{};
    /// 上次因處理器要求送出的重開的序號：被取代、開不了時結果的序號不同，就不更新上面的時間。
    quint64 m_redoSeq = 0;
    /// 緩衝大小：設定的、這次開裝置時用的，與目前的輸出照不照裝置緩衝的設定。
    Buffering m_buffering;
    Buffering m_activeBuffering;
    bool m_deviceBufferUsed = false;
    /// 這次播放的累計、上次累計到的時間，與引擎停止或交出前的最後一份快照。
    PlaybackSession m_session;
    std::chrono::steady_clock::time_point m_sessionTick{};
    PlaybackSnapshot m_lastSnapshot;
    UnderrunLog m_underrunLog;
    std::function<void(LowInterferenceStatus&)> m_lowInterferenceSource;
    /// 引擎在 UI 執行緒手上而且正在播：快照可以直接讀它。
    bool m_snapshotLive = false;
    QTimer m_timer;
    /// 有要求還沒回來：引擎在背景執行緒手上，poll() 與輸出狀態不讀它。
    bool m_starting = false;
    /// 還沒回來的開始播放要求的曲目與位置（只停止的要求沒有）；上下首、跳轉、暫停以它為準。
    std::optional<QueueEntry> m_pendingEntry;
    qint64 m_pendingOffset = 0;
    /// 這次開始還能試幾首（開不了的一首一首跳過，最多整個佇列一輪）。
    qsizetype m_startTries = 0;
    bool m_automaticStart = false; ///< startEntry() 的 automatic；跳過開不了的之後照舊

    // 背景執行緒與 UI 執行緒交接要求與結果（m_startMutex 保護）
    std::mutex m_startMutex;
    std::condition_variable m_startWake;
    std::condition_variable m_startIdle;
    std::optional<StartJob> m_job;
    bool m_jobRunning = false;
    bool m_quit = false;
    std::deque<StartResult> m_results;
    /// 最新要求的序號；背景執行緒看到不同就放棄手上的要求。
    std::atomic<quint64> m_startSeq{0};
    std::thread m_starter;

    /// 內容快取與預讀執行緒；開始播放的背景執行緒與引擎的準備執行緒會用到，所以比引擎晚拆。
    PlaybackMemory m_memory;
    /// 換輸出途中（switchOutput 會等開始播放）：不等讀檔，失敗換回去之前也不放掉內容。
    bool m_switchingOutput = false;

    // 最後宣告、最先解構：引擎停下來之後才拆掉它會呼叫的佇列與 token 表
    PlaybackEngine m_engine;
};

} // namespace auralis::core
