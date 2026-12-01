#pragma once

#include "biquad.h"
#include "eq_shared.h"

#include <auralis/audio_processor.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace auralis::mod::dsp {

/// 等化器在處理器鏈的排序權重（ReplayGain 100 之後、取樣率轉換器與音量之前，AC-21-7）。
inline constexpr int kEqualizerOrder = 200;

/// 參數式等化器（AC-21-1、2、6、7）：每首曲目一個實例，在解碼執行緒執行。
/// - isActive()：開關打開就是 true（包括「平坦」，AC-21-2）；關掉後淡出完畢才變 false，
///   之後引擎整數直通、逐位元相同。
/// - 參數變更：process() 每個區塊看共用設定的版本號，變了就在原地算好新的一組係數，
///   沿用每段的歷史樣本，舊組與新組交叉淡化 20 毫秒（不爆音，AC-21-6）。
/// - 頻率大於或等於 Nyquist（prepare 收到的取樣率的一半）的段略過。
/// - process() 不配置記憶體、不加鎖、不丟例外；需要的緩衝都在 prepare() 配好。
///   prepare() 失敗（配置不到記憶體、格式不合理）時這個實例不作用，播放照常直通（錯誤邊界）。
///   prepare() 時共用設定正在寫不算失敗：先直通，之後的區塊讀到就淡入。
class EqProcessor final : public IProcessor {
public:
    explicit EqProcessor(std::shared_ptr<const EqShared> shared);

    void prepare(const AudioFormat& format) override;
    bool isActive() const noexcept override;
    QString reason() const override;
    void process(double* samples, qint64 frames, int channels) noexcept override;

    /// 交叉淡化的長度（樣本框；測試用）。
    qint64 fadeFrames() const noexcept { return m_fadeFrames; }

private:
    /// 共用設定變了而且不在淡化中時，算好新的一組係數並開始交叉淡化。
    void startFadeIfChanged() noexcept;
    /// 一個聲道的一個樣本經過第 bank 組濾波器（前級增益＋10 段，Direct Form I）。
    double runBank(int bank, int channel, double x) noexcept;

    std::shared_ptr<const EqShared> m_shared;
    double m_rate = 0.0;
    int m_channels = 0;
    qint64 m_fadeFrames = 1;
    /// 兩組係數與它們各自的歷史樣本（每段每聲道 x1、x2、y1、y2）；m_current 是正在用的那組。
    std::array<EqCoefficientSet, 2> m_sets{};
    std::array<std::vector<double>, 2> m_state;
    int m_current = 0;
    /// 淡化進行到第幾個樣本框；−1 表示沒有在淡化。
    qint64 m_fadePos = -1;
    bool m_targetEnabled = false;
    std::uint32_t m_targetVersion = 0;
    /// prepare() 時共用設定正在寫、還沒讀到：目前是直通，下一個區塊一定要再讀一次。
    bool m_pendingRead = false;
    /// prepare() 成功。
    std::atomic<bool> m_ready{false};
    /// 正在用的那組不改變訊號而且沒有在淡化（關閉且淡出完畢）。isActive() 可能從別的執行緒讀。
    std::atomic<bool> m_idle{true};
};

/// 註冊到 ProcessorChain 的工廠（名稱「等化器」，權重 kEqualizerOrder）。
class EqProcessorFactory final : public IProcessorFactory {
public:
    explicit EqProcessorFactory(std::shared_ptr<const EqShared> shared);
    QString name() const override;
    std::unique_ptr<IProcessor> create() override;

private:
    std::shared_ptr<const EqShared> m_shared;
};

} // namespace auralis::mod::dsp
