#pragma once

#include "audio/next_track.h"
#include "audio/next_track_preparer.h"
#include "audio/output_monitor_impl.h"
#include "audio/playback_engine_state.h"
#include "audio/playback_engine_status.h"
#include "audio/playback_engine_types.h"
#include "audio/processor_chain_impl.h"
#include "audio/render_fade.h"
#include "audio/ring_buffer.h"
#include "audio/sample_convert.h"
#include "audio/volume_processor.h"

#include <auralis/audio_output.h>
#include <auralis/audio_source.h>
#include <auralis/dsd.h>
#include <auralis/rate_converter.h>

#include <QStringList>

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace auralis::core {

/// 播放引擎：解碼執行緒（音源 → 處理器鏈或 DSD 包裝器 → 環形緩衝）＋輸出後端的即時音訊執行緒
/// （環形緩衝 → 裝置）。佇列、上下首、狀態訊號由 PlaybackService 在上層處理。
/// 位元完美：沒有處理器作用時整數樣本原封不動直通到後端。
/// 無縫（US-05）：目前曲目剩約 30 秒時向 NextTrackProvider 要下一首；格式相同就在同一個裝置上
/// 緊接著寫進緩衝（中間沒有任何靜音），不同時排空緩衝、送短靜音、重開裝置再接著播。
/// 開下一首、跳到起點、關掉上一首在準備執行緒（NextTrackPreparer），硬碟停頓時不卡解碼（P-186）。
/// 執行緒：公開方法在非即時執行緒呼叫，同一時間只有一條（PlaybackService 的 UI 執行緒，
/// 或它開始播放時的背景執行緒，兩者交接時有同步）；setVolume() 例外。
/// render() 由後端的音訊執行緒呼叫。
class PlaybackEngine final : private IRenderSource {
public:
    /// 一首曲目開始播放時的狀態（playback_engine_status.h）。
    using Status = PlaybackEngineStatus;

    explicit PlaybackEngine(ProcessorChainImpl& processors);
    ~PlaybackEngine() override;
    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    /// DSD 音源要經過的包裝器（DoP、原生 DSD、轉 PCM，由進階輸出模組提供）；
    /// nullptr 表示不能播 DSD。從下一首開始生效。
    void setDsdSink(std::shared_ptr<DsdSink> sink);
    /// DSD 重新調變（US-31）用的 DSD 轉浮點 PCM；nullptr 時 DSD 一律直通。停止時呼叫。
    void setDsdToPcm(std::shared_ptr<DsdToPcm> converter) { m_dsdToPcm = std::move(converter); }

    /// 音量（0–100%，預設 100）。100% 時不經過任何處理，整數樣本直通（位元完美）；其他值時
    /// 64 位元浮點處理後 TPDF 抖動回原位元深度，接在處理器鏈之後。播放中改變時不重開裝置：
    /// 增益以短斜坡連續過渡，緩衝裡還沒送出的資料（留約 0.1 秒）收回來用新音量重做，
    /// 所以大約 0.1 秒多就聽得到（裝置緩衝長時留得更多：100 毫秒時約 0.2–0.3 秒）。
    /// DoP、原生 DSD 的位元流不受影響
    /// （status().volumeAvailable 為 false）；DSD 轉 PCM 時接在包裝器之後，
    /// 播放中改變不重做緩衝，約緩衝長度（setDecodeAheadMs()）後聽得到。
    /// 任何非即時執行緒都可以呼叫。
    void setVolume(int percent) noexcept;
    int volume() const noexcept { return m_volume.percent(); }

    /// 正在聽到的曲目與位置（playback_engine_types.h）。
    using Position = PlaybackEnginePosition;

    /// 下一首提供者；nullptr 表示播完目前這首就結束。provider 要活到引擎解構或換掉為止
    /// （只 stop() 不夠：停止時不等進行中的呼叫）。換成不同的提供者時，等進行中的呼叫結束才回來。
    /// 可以在播放中設定，從下一次要下一首時生效。
    void setNextTrackProvider(NextTrackProvider* provider);

    /// 解碼超前的長度（毫秒，預設 500）：環形緩衝要蓋過介面卡頓、掃描等造成的解碼延遲。
    /// 下一次開裝置（play()、換格式重開）才生效。任何非即時執行緒都可以呼叫。
    void setDecodeAheadMs(int milliseconds) noexcept {
        m_decodeAheadMs.store(milliseconds, std::memory_order_relaxed);
    }

    /// 停掉目前的曲目，開始播 source。先在呼叫端執行緒把緩衝填滿才啟動後端，所以第一個裝置緩衝
    /// 就有資料。backend 在 stop() 之前都要有效。失敗時回傳 Error，引擎回到停止狀態。
    Result<Status> play(std::unique_ptr<IAudioSource> source, IOutputBackend& backend);
    /// 同上，可以指定區段與識別碼（CUE 曲目從區段起點播到終點）。
    /// cancelled 回傳 true 時（開裝置之後、預填的每個區塊之間、啟動後端之前檢查）放棄：
    /// 回到停止狀態、回傳 Error，不啟動後端（開始播放的要求已經被更新的操作取代）。
    Result<Status> play(EngineTrack track, IOutputBackend& backend,
                        const std::function<bool()>& cancelled = {});
    /// 停止後端與解碼執行緒並關閉裝置。沒有在播時什麼都不做。不等準備到一半的下一首。
    void stop();
    /// 從目前位置重開之前（AC-20-3、AC-21-6）：停解碼執行緒，緩衝裡接下來的聲音淡出、再送一段靜音，
    /// 裝置已經在送靜音才回傳，之後照常 stop()。DoP、原生 DSD 不淡出、直接換成靜音。
    void fadeOut();
    /// 跳到正在聽的曲目的 frame（音源樣本框，從區段起點算），不重開裝置：解碼執行緒請音訊執行緒
    /// 丟掉緩衝裡舊位置的資料、音源 seek、重新填緩衝。回傳 false 表示這時做不到（沒在播、已經解完、
    /// 或下一首已經寫進緩衝），上層改用 play() 帶 offsetFrame 重來。
    /// 回傳 true 之後、解碼執行緒處理之前就換到下一首時，這次跳轉放棄。
    bool seek(qint64 frame);
    /// 撤回已預開、還沒開始解碼的下一首（佇列改變時用）：解碼執行緒丟掉它，之後重新向提供者要。
    /// 下一首已經寫進緩衝時撤不回，上層在 position().token 換過去時自己處理。
    void invalidateNextTrack() noexcept;

    bool isPlaying() const noexcept { return m_backend != nullptr; }
    /// 曲目已解碼到結尾（或解碼失敗），沒有下一首，而且緩衝裡的資料都送進裝置了。
    bool isFinished() const noexcept;
    /// 解碼中途失敗的原因（isFinished() 之後才有意義）；沒有失敗時為空。
    /// 換格式時重開裝置失敗也在這裡（position().token 是開不了的那首，
    /// 種類看後端的 lastErrorKind()，處理方式和 play() 失敗相同）。
    std::optional<Error> decodeError() const;
    /// 最近一次開輸出是不是因為 DSD 包裝器和輸出路徑不相容而沒開（DoP、原生 DSD 遇到會改動訊號的
    /// 路徑，例：WASAPI 共享）：上層當成裝置不支援這首而跳過（AC-02-2）。play() 失敗後在同一條
    /// 執行緒讀。
    bool dsdPathRejected() const noexcept { return m_dsdPathRejected; }
    /// 正在聽到的曲目與位置（同格式接續時，換到下一首的時間點以送進裝置的資料為準）。
    Position position() const;
    /// 播放中輸出裝置失敗（被拔除、被佔用，AC-02-4）的原因：後端已停止取資料，
    /// 上層要呼叫 stop() 並顯示原因，裝置恢復後再 play()。沒有失敗或沒有在播時為空。
    std::optional<OutputError> outputError() const {
        return m_backend ? m_backend->playbackError() : std::nullopt;
    }
    /// 目前的狀態；處理器設定中途改變時 bitPerfect 與 reasons 會跟著變。
    /// 接續時跟著正在聽到的曲目換（和 position() 同一個判斷）；已經解碼完、還在聽的那首，
    /// 處理器維持換到下一首當時的（之後改的設定不影響已經處理好的資料）。
    Status status() const;
    /// 這次開啟裝置以來，從緩衝送進裝置的樣本框數（不含補的靜音；換格式重開裝置時歸零）。
    qint64 renderedFrames() const noexcept {
        return m_renderedFrames.load(std::memory_order_relaxed);
    }
    /// 欠載次數：解碼還沒結束、緩衝卻不夠裝置要的量（換格式時刻意排空的不算）。
    qint64 underruns() const noexcept { return m_underruns.load(std::memory_order_relaxed); }

    // ---- 狀態快照用（playback_engine_snapshot.cpp） ----

    /// 緩衝目前的水位與解碼執行緒填得到的水位（毫秒）；沒有緩衝時 -1。
    struct BufferLevel {
        double currentMs = -1;
        double fullMs = -1;
    };
    BufferLevel bufferLevel() const;
    /// 取走上次呼叫（或 play()）之後的最低水位（毫秒）；刻意排空的不算，沒有量到時 -1。
    double takeLowestBufferMs() noexcept;
    /// 目前這次 play() 之前的欠載總次數（underruns() 每次 play() 歸零，這個不歸零）。
    qint64 underrunsBeforePlay() const noexcept { return m_level.pastUnderruns; }

    /// 這次 play() 開始時從處理器鏈取的取樣率轉換器的世代（PlaybackService 比對設定有沒有變）。
    quint64 rateConverterGeneration() const noexcept { return m_rate.generation; }
    /// 這次播放用的轉換器（沒有時 nullptr）；出錯時上層用它把處理器鏈裡的同一個關掉。
    const RateConverter* rateConverter() const noexcept { return m_rate.converter.get(); }
    /// 轉換器回報錯誤的原因（AC-20-7）：解碼執行緒已停止送轉換後的資料，上層要關掉轉換器、
    /// 通知使用者，再從目前位置重開。沒有錯誤時為空。
    std::optional<QString> rateConverterError() const;
    /// 這次 play() 開始時處理器鏈的重做世代（PlaybackService 從這裡起比對有沒有新的要求）。
    quint64 processorRedoGeneration() const noexcept { return m_redo.startGeneration; }
    /// 正在解碼的這首收不回緩衝重做（經轉換器、DSD 轉 PCM：濾波狀態移不回去），
    /// 處理器的重做要求要由上層從目前位置重開。DSD 直通（不經處理器）與 PCM 為 false。
    bool redoNeedsRestart() const;
    /// 輸出監看（US-23）：音量之後、寫進環形緩衝的 PCM 副本，給 ModuleHost::outputMonitor()。
    OutputMonitorImpl& monitor() noexcept { return m_monitor; }

private:
    // 內部用的型別與常數（kChunkFrames 等）在 playback_engine_types.h
    using TrackMark = PlaybackEngineTrackMark;
    using OutputPlan = PlaybackEngineOutputPlan;
    using Prefill = PlaybackEnginePrefill;

    /// 每秒幾個樣本框；DSD 的一個樣本框是每聲道 32 個位元。
    static qint64 framesPerSecond(const AudioFormat& format) noexcept;

    qint64 render(std::byte* dest, qint64 frames) noexcept override;

    /// 解碼一個區塊寫進緩衝；到結尾或失敗時回傳 false。呼叫前要確定緩衝有一個區塊的空間。
    bool produceChunk();
    /// play() 啟動後端前把緩衝填滿；cancelled 成立就停在區塊之間。回傳 false 表示已解到結尾或失敗
    /// （已標記解碼結束）。
    bool prefill(const std::function<bool()>& cancelled);
    /// 目前曲目解到結尾時呼叫：有下一首時換過去（格式不同時標記要重開裝置）並回傳 true。
    /// 下一首還沒準備好時標記 m_awaitingNext 並回傳 true，好了再呼叫一次。
    bool advanceSource();
    /// 剩約 30 秒時（或解到結尾時）請準備執行緒要下一首，每首只問一次；好了就收下（不等）。
    void prefetchNext();
    /// 依曲目格式準備處理器或 DSD 包裝器、開裝置、配置緩衝；play() 與換格式時用。
    /// 目前的 DSD 包裝器能不能經過 backend：不改變位元流的包裝器（DoP、原生 DSD）遇到會改動訊號的
    /// 路徑（共享模式）時回傳 Error 並記下 dsdPathRejected()。
    Result<bool> checkDsdPath(const IOutputBackend& backend);
    /// track 交給處理器的 prepareTrack()。
    Result<Status> openOutput(const AudioFormat& sourceFormat, const TrackRef& track,
                              IOutputBackend& backend);
    /// 讓 track（已經移到開始的位置）成為目前解碼的曲目，記下它在緩衝裡的開始位置；上一首的音源
    /// 交給準備執行緒關。seekError 是移到開始位置失敗的原因：記下是哪一首之後回傳它。
    Result<bool> beginTrack(EngineTrack track, std::optional<Error> seekError);
    /// 換格式：排空緩衝、送短靜音、重開裝置、寫入短靜音後接著播下一首（解碼執行緒）。
    bool switchOutput();
    /// 寫入 milliseconds 毫秒的數位靜音（DSD 經包裝器轉成它的靜音封包）；緩衝沒空間時等。
    /// 等的時候要求停止就回傳 false。
    bool writeSilence(int milliseconds);
    /// 開裝置時（音訊執行緒沒在跑）準備 render 補的靜音：DSD 是包裝器轉換過的靜音碼，PCM 是 0。
    void prepareSilence();
    /// 即時路徑：把 bytes 個位元組補成靜音，接續上一個送出的框的封包相位（DoP 標記交替）。
    void padSilence(std::byte* dest, std::size_t bytes) noexcept;
    void writeToRing(const std::byte* data, qint64 frames);
    /// 換上新的緩衝與它的狀態、水位單位（同一把鎖內，其他執行緒才不會讀到舊的緩衝或混到兩種格式）。
    /// outputChunkFrames 是寫入前要有的空間。
    void replaceRing(std::unique_ptr<RingBuffer> ring, const Status& status,
                     qint64 outputChunkFrames);
    /// 送出 rendered 框時聽到的是哪一首；沒有標記時 nullptr。要拿著 m_stateMutex。
    const TrackMark* heardMark(qint64 rendered) const;
    /// 聽到的那首的狀態與它的處理器，還沒排進原因、還沒加上音量（status() 用）。
    /// 要拿著 m_stateMutex。
    Status heardStatus() const;
    /// m_processors 裡作用中的處理器的原因，照處理順序。會配置，不在即時執行緒呼叫；
    /// 要拿著 m_stateMutex。
    QStringList activeProcessors() const;
    /// 關裝置前要補幾框靜音：至少 frames，裝置緩衝更長時蓋過它。
    qint64 closingSilence(qint64 frames) const noexcept;
    /// 寫進緩衝之前記錄水位（低點一定在寫入之前）。
    void recordLevel() noexcept;
    /// 處理 seek() 的要求（解碼執行緒）；到結尾或失敗時回傳 false。
    bool handleSeek();
    /// 跳轉後把緩衝填滿，再恢復欠載計數；要求停止或又有新的跳轉時提早離開（計數由之後的處理恢復）。
    /// 到結尾或失敗時回傳 false。
    bool refillAfterSeek();
    /// 處理 invalidateNextTrack()（解碼執行緒）。
    void dropNext();
    /// 準備中與準備好的下一首都不要了，交給準備執行緒關；不等它。
    void releaseNext();
    /// 音量或處理器設定改變後（解碼執行緒）：請音訊執行緒把緩衝裡還沒送出的資料從尾端收回
    /// （留 kRedoKeepMs
    /// 與兩個裝置緩衝中較長的），音源移回對應的位置，之後的區塊用新設定重做。只收回目前解碼的這首、
    /// 增益已經穩定之後的部分；volume 為 true 時採用新音量。處理器參與時先空跑、接續處交叉淡化。
    /// 音源移不回去時回傳 false。
    bool redoBuffer(bool volume);
    /// 從 from 讀到 to（音源樣本框）只經處理器、不寫緩衝：讓處理器的濾波歷史對上接續處。
    bool prerollProcessors(qint64 from, qint64 to);
    /// 重做的接續處：把 data 開頭還在淡化範圍內的樣本框和收回的舊資料交叉淡化（PCM、不經轉換器）。
    void blendRedo(std::byte* data, qint64 frames);
    /// DSD 曲目開裝置前：目前的包裝器轉 PCM 時準備音量（斜坡長度、浮點緩衝）並回傳 true；
    /// DoP、原生 DSD 回傳 false（音量不可用）。
    bool prepareDsdVolume(const AudioFormat& outputFormat, qint64 outputChunkFrames);
    /// DSD 的 frames 個樣本框經包裝器轉換後寫進緩衝；轉 PCM 時先套用音量。
    void produceDsdChunk(qint64 frames);
    /// 即時路徑（render 開頭）：照 redoBuffer() 的要求收回緩衝尾端的資料。
    void serveUnwrite() noexcept;
    /// 音源樣本框換算成輸出格式的樣本框（DSD 包裝後框數不同）。
    qint64 toOutputFrames(qint64 sourceFrames) const noexcept;
    bool hasRoomForChunk() const noexcept;
    /// 填緩衝的迴圈還能不能再解一個區塊：沒等著重開裝置或下一首、轉換器沒出錯、緩衝有空間。
    bool canProduce() const noexcept;

    // ---- 取樣率轉換（playback_engine_convert.cpp） ----

    /// 依目前的轉換器與裝置能力決定（outputFormat 在這裡問，非即時執行緒）。
    OutputPlan planOutput(const AudioFormat& source);
    /// 開裝置前：有轉換器時問後端的裝置能力（後端有實作 DeviceCapsSource 才有）。
    /// 開裝置前問不到時，開了之後再問一次（開了才知道能力的後端，T-143）。
    void queryDeviceCaps(IOutputBackend& backend, quint16 channels);
    /// PCM 曲目開裝置前（playback_engine_output.cpp）：依裝置能力決定輸出格式、準備轉換器與音量，
    /// 寫進 status.outputFormat 與每次寫進緩衝的最大框數。
    /// 轉換器輸出 DSD 時接 DSD 包裝器；送不出（checkDsdOutput）時回傳 Error。
    Result<OutputPlan> preparePcmOutput(const AudioFormat& sourceFormat,
                                        const IOutputBackend& backend, Status& status,
                                        qint64& outputChunkFrames);
    /// 轉換器的 DSD 輸出送不送得出（包裝器、路徑、裝置的 DSD 速率）；不行時記下 dsdPathRejected()。
    Result<bool> checkDsdOutput(const AudioFormat& output, const IOutputBackend& backend);
    /// 轉換器的延遲換成緩衝裡的框數（沒經轉換器時 0）。
    qint64 converterLatency() const noexcept;
    /// 準備 input → output 的轉換與它的緩衝（解碼執行緒或 play() 的呼叫端，可以配置）。
    /// 失敗時記成轉換器錯誤並回傳 false（這首改照原取樣率）。
    bool startConverter(const AudioFormat& input, const AudioFormat& output);
    /// samples 的 frames 個來源框（已經過處理器）轉換後經音量寫進緩衝。
    /// 轉換器出錯時停止送出並回傳 false；要求停止時也回傳 false。
    bool convertChunk(const double* samples, qint64 frames, int channels);
    /// 曲尾或換格式前：推出濾波器裡剩下的樣本寫進緩衝。出錯或要求停止時回傳 false。
    bool drainConverter();
    /// 轉換後的 frames 個輸出框經音量、抖動寫進緩衝（等到緩衝有空間）。
    bool writeConverted(qint64 frames);
    /// 轉換器出錯：記下原因、停止送出（緩衝裡剩下的照常送完，補的靜音不算欠載）。
    void failConverter(QString message);
    /// 依 plan 更新狀態裡的轉換資訊與處理說明（換曲、開裝置時）。
    void applyPlan(Status& status, const OutputPlan& plan) const;

    // ---- DSD 重新調變（playback_engine_remodulate.cpp） ----

    /// 有沒有可能重新調變：轉換器收 DSD、有 DsdToPcm、包裝器送的是 DSD。不成立時 DSD 照原本的路，
    /// 連裝置能力都不問。
    bool canRemodulate() const;
    /// DSD 曲目直通，還是經轉換器調變成更高的 DSD（問轉換器，非即時執行緒）。
    OutputPlan planDsdOutput(const AudioFormat& source);
    /// DSD 曲目開裝置前（playback_engine_output.cpp）：準備重新調變，或（條件不合、準備失敗）
    /// 照原本的方式只準備包裝器與音量。寫進 status 與每次寫進緩衝的最大框數。
    Result<OutputPlan> prepareDsdOutput(const AudioFormat& sourceFormat, Status& status,
                                        qint64& outputChunkFrames);
    /// 照 plan 準備 DsdToPcm、包裝器、轉換器與緩衝；做不到時回傳 false（這首直通）。
    bool prepareRemodulation(const OutputPlan& plan, Status& status, qint64& outputChunkFrames);
    /// 讀進來的 frames 個 DSD 框轉成 PCM，經處理器、音量、轉換器寫進緩衝。
    void produceRemodulated(qint64 frames);
    /// 輸出是調變出來的 DSD 時：處理器與音量都在轉換器之前以浮點 PCM 處理（AC-28-4、AC-31-3）。
    void processBeforeModulator(double* samples, qint64 frames, int channels);
    /// 清掉轉換器（與重新調變時 DsdToPcm）的濾波狀態。
    void resetConversion();
    /// 處理器：依曲目建立並以 format（PCM 是來源格式，DSD 是轉出來的 PCM 格式）
    /// prepareTrack，換掉目前的一組，前一首作用中的處理器留在它的標記。
    /// DoP、原生 DSD 沒有處理器；DSD 轉 PCM 不建 ReplayGain。
    void replaceProcessors(const AudioFormat& format, const TrackRef& track, bool dsd,
                           bool dsdToPcm);
    void decodeLoop();
    void finishDecoding(std::optional<Error> error);
    /// 後端開始送資料時記下時間與欠載計數；關後端前寫一筆這段串流的時間、欠載增量、格式、後端
    /// （有欠載時是警告，T-159）。都在非即時執行緒（play()／stop() 或換格式的解碼執行緒）。
    void beginStreamLog();
    void logStreamClosed();

    ProcessorChainImpl& m_chain;
    std::shared_ptr<DsdSink> m_dsdSink;
    std::shared_ptr<DsdToPcm> m_dsdToPcm;

    // 以下在 play() 設定、stop() 清掉；播放中只有解碼執行緒碰（m_ring 與原子變數除外）。
    // 解碼執行緒換曲目時改 m_processors、m_status、m_marks，與換掉 m_ring 時要拿 m_stateMutex，
    // 其他執行緒讀它們（status()、position()、bufferLevel()）也要拿；音訊執行緒讀 m_ring 不拿
    // （換的時候後端已經停了）。
    IOutputBackend* m_backend = nullptr;
    std::unique_ptr<IAudioSource> m_source;
    std::vector<std::unique_ptr<IProcessor>> m_processors;
    std::shared_ptr<DsdSink> m_activeDsdSink;
    Status m_status;
    mutable std::mutex m_stateMutex;
    std::deque<TrackMark> m_marks;
    PlaybackEngineSegment m_segment;
    /// 下一首：問了沒、收到結果了沒、收到的（空的表示沒有下一首）、它移到開始位置失敗的原因。
    bool m_askedNext = false;
    bool m_nextReady = false;
    std::optional<EngineTrack> m_next;
    std::optional<Error> m_nextSeekError;
    /// 目前這首解到結尾了，在等下一首準備好。
    bool m_awaitingNext = false;
    bool m_reopenPending = false;
    Prefill m_prefill = Prefill::Off;
    qint64 m_writtenFrames = 0;
    PlaybackEngineRedo m_redo;
    std::unique_ptr<RingBuffer> m_ring;
    PlaybackEngineLevel m_level;
    std::vector<std::byte> m_readBuffer;
    std::vector<std::byte> m_dsdBuffer;
    std::vector<double> m_floatBuffer;
    TpdfDither m_dither;
    /// 音量：接在 m_processors 之後；整個引擎一個，換曲時增益連續。
    VolumeProcessor m_volume;
    std::optional<Error> m_error;
    /// openOutput() 因 DSD 包裝器和輸出路徑不相容而沒開裝置（dsdPathRejected()）。
    bool m_dsdPathRejected = false;
    /// 取樣率轉換：轉換器、裝置能力、下一首的輸出格式、緩衝、錯誤（原因由 m_stateMutex 保護）。
    PlaybackEngineRate m_rate;
    std::thread m_decodeThread;

    // 即時路徑讀的值：play() 啟動後端前寫好，播放中不變
    int m_outputFrameBytes = 0;
    /// render 補的靜音；送出框數與相位只有音訊執行緒碰，補了幾框（paddedFrames）是原子變數。
    PlaybackEngineSilence m_silence;

    std::atomic<bool> m_stopDecoding{false};
    std::atomic<bool> m_decodeDone{false};
    std::atomic<qint64> m_renderedFrames{0};
    std::atomic<qint64> m_underruns{0};
    /// 這次開裝置以來，render() 一次被要求的最大框數（裝置緩衝的長度）；還沒要過時 0。
    /// 播放中只有音訊執行緒寫。
    std::atomic<qint64> m_maxRenderFrames{0};
    std::atomic<int> m_decodeAheadMs{500};
    /// 讀取的結尾是 m_renderedFrames（和播放位置同一個來源），所以宣告在它之後。
    OutputMonitorImpl m_monitor{m_renderedFrames};
    /// 這段輸出串流開始的時間（沒有在送時為空）與當時的欠載計數（logStreamClosed() 用）。
    std::optional<std::chrono::steady_clock::time_point> m_streamStart;
    qint64 m_streamUnderruns = 0;
    /// 執行緒之間的要求旗標（換格式與跳轉、收回、丟下一首、音量）。
    PlaybackEngineRequests m_requests;
    /// fadeOut() 的淡出（音訊執行緒套用）。
    RenderFade m_fade;
    /// 準備執行緒，整個引擎一條。不碰上面的任何成員；最後宣告、最先拆，
    /// 拆的時候等進行中的呼叫結束、把交給它的音源關完。
    NextTrackPreparer m_preparer;
};

} // namespace auralis::core
