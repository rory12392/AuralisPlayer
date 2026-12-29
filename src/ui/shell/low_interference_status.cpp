#include "shell/low_interference_status.h"

#include <QCoreApplication>
#include <QStringList>
#include <QVariantMap>

#include <cmath>

namespace auralis::ui {

namespace {

using State = PlaybackSnapshot::State;
using Item = LowInterferenceStatus::Item;

struct Text {
    Q_DECLARE_TR_FUNCTIONS(LowInterference)
};

const QString kUnknown = QStringLiteral("—");

/// 四捨五入到毫秒；裝置緩衝可能不到 10 毫秒，那時寫一位小數。
QString milliseconds(double ms, bool decimals) {
    const QString number =
        decimals && ms < 9.95 ? QString::number(ms, 'f', 1) : QString::number(std::lround(ms));
    return Text::tr("%1 毫秒").arg(number);
}

QVariantMap row(const QString& name, const QString& value, bool emphasized = false) {
    return {{QStringLiteral("name"), name},
            {QStringLiteral("value"), value},
            {QStringLiteral("tone"), emphasized ? QStringLiteral("ink") : QStringLiteral("muted")}};
}

/// 會在播放時套用的一項。
struct Toggle {
    /// 設定頁的項目名稱。
    QString name;
    /// 「生效中：…」裡的說法。
    QString activeName;
    bool effective;
    Item actual;
    /// 播放中應該已經套用；沒有就是失敗了（暫緩由程式自己做，不會失敗）。
    bool canFail;
    /// 接在「開」後面的說明。
    QString detail;
};

QVariantMap toggleRow(const Toggle& item, State state) {
    if (item.actual == Item::On) {
        return row(item.name, Text::tr("開") + item.detail);
    }
    if (!item.effective) {
        return row(item.name, Text::tr("關"));
    }
    if (item.canFail && state == State::Playing && item.actual == Item::Off) {
        return row(item.name, Text::tr("沒有生效"), true);
    }
    return row(item.name, Text::tr("播放時生效"));
}

/// 記憶體播放退回的原因；不認得的與沒有退回時是空的。
QString memoryReason(const QString& fallback) {
    if (fallback == QLatin1String("tooLarge")) {
        return Text::tr("檔案超過上限");
    }
    if (fallback == QLatin1String("lowMemory")) {
        return Text::tr("記憶體不足");
    }
    if (fallback == QLatin1String("unsupported")) {
        return Text::tr("不支援這個格式");
    }
    if (fallback == QLatin1String("readFailed")) {
        return Text::tr("讀進記憶體失敗");
    }
    if (fallback == QLatin1String("notReady")) {
        return Text::tr("還沒讀完");
    }
    if (fallback == QLatin1String("nextTrack")) {
        return Text::tr("下一首生效");
    }
    return {};
}

QString memoryValue(const LowInterferenceInput& input, Item actual, const QString& reason) {
    // 播放中關掉設定時，這首仍從記憶體播完，所以先看實際狀態
    if (actual == Item::On) {
        return Text::tr("從記憶體播放");
    }
    if (!input.memoryPlayback) {
        return Text::tr("關");
    }
    if (reason.isEmpty()) {
        return Text::tr("播放時生效");
    }
    return input.memoryFallback == QLatin1String("nextTrack")
               ? reason
               : Text::tr("從檔案播放：%1").arg(reason);
}

QString sizeText(int mib) {
    return mib < 1024 ? QStringLiteral("%1 MiB").arg(mib)
                      : QStringLiteral("%1 GiB").arg(mib / 1024);
}

} // namespace

LowInterferenceTexts lowInterferenceTexts(const LowInterferenceInput& input) {
    const bool stopped = input.state == State::Stopped;
    const LowInterferenceStatus status = stopped ? LowInterferenceStatus{} : input.status;
    const double bufferMs = stopped ? -1 : input.bufferFullMs;
    const double deviceMs = stopped ? -1 : input.deviceBufferMs;
    const bool fellBack = deviceMs >= 0 && input.deviceBufferFellBack;

    const QList<Toggle> toggles{
        {Text::tr("播放中暫緩背景工作"), Text::tr("暫緩背景工作"), input.deferBackground,
         status.deferBackground, false,
         status.deferredJobs > 0 ? Text::tr("，已暫緩 %1 項").arg(status.deferredJobs) : QString()},
        {Text::tr("退出省電節流"),
         Text::tr("退出省電節流"),
         input.powerThrottlingOff,
         status.powerThrottlingOff,
         true,
         {}},
        {Text::tr("防止睡眠"),
         Text::tr("防止睡眠"),
         input.preventSleep,
         status.sleepPrevented,
         true,
         {}},
        {Text::tr("提高優先權"),
         Text::tr("提高優先權"),
         input.raisePriority,
         status.priorityRaised,
         true,
         {}},
    };

    LowInterferenceTexts texts;
    QStringList active;
    texts.rows.append(row(Text::tr("低干擾模式"), input.mode ? Text::tr("開") : Text::tr("關")));
    const QString reason = stopped ? QString() : memoryReason(input.memoryFallback);
    const bool fromMemory = status.memoryPlayback == Item::On;
    texts.rows.append(
        row(Text::tr("記憶體播放"), memoryValue(input, status.memoryPlayback, reason)));
    if (fromMemory) {
        active.append(Text::tr("記憶體播放"));
    } else if (input.memoryPlayback && !reason.isEmpty()) {
        texts.memoryFallback = Text::tr("這首從檔案播放：%1").arg(reason);
        if (input.memoryFallback == QLatin1String("tooLarge")) {
            texts.memoryFallback += Text::tr("（%1）").arg(sizeText(input.memoryLimitMiB));
        }
    }
    for (const Toggle& item : toggles) {
        texts.rows.append(toggleRow(item, input.state));
        if (item.actual == Item::On) {
            active.append(item.activeName);
        }
    }
    texts.rows.append(
        row(Text::tr("解碼超前"),
            bufferMs < 0 ? kUnknown : Text::tr("實際 %1").arg(milliseconds(bufferMs, false))));
    QString device = kUnknown;
    if (deviceMs >= 0) {
        device = Text::tr("實際 %1").arg(milliseconds(deviceMs, true));
        if (fellBack) {
            device = Text::tr("裝置不接受，改用裝置預設（%1）").arg(device);
        }
    }
    texts.rows.append(row(Text::tr("裝置緩衝"), device, fellBack));

    texts.buffer = Text::tr("緩衝 %1").arg(bufferMs < 0 ? kUnknown : milliseconds(bufferMs, false));
    texts.deviceBuffer =
        Text::tr("裝置 %1").arg(deviceMs < 0 ? kUnknown : milliseconds(deviceMs, true));
    const qint64 underruns = stopped ? -1 : input.underruns;
    texts.underruns =
        underruns < 0 ? Text::tr("欠載 %1").arg(kUnknown) : Text::tr("欠載 %1 次").arg(underruns);
    texts.hasUnderruns = underruns > 0;
    if (!stopped) {
        texts.active = Text::tr("生效中：%1")
                           .arg(active.isEmpty() ? Text::tr("無") : active.join(Text::tr("、")));
    }
    if (fellBack && input.requestedDeviceBufferMs > 0) {
        texts.fallback =
            Text::tr("裝置不接受 %1 毫秒的緩衝，改用裝置預設").arg(input.requestedDeviceBufferMs);
    }
    return texts;
}

} // namespace auralis::ui
