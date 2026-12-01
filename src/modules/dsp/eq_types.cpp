#include "eq_types.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace auralis::mod::dsp {

namespace {

constexpr int kFormatVersion = 1;

bool finiteIn(double value, double low, double high) {
    return std::isfinite(value) && value >= low && value <= high;
}

/// JSON 數字欄位；不是數字時回傳 NaN（之後的範圍檢查會拒絕）。
double numberField(const QJsonObject& object, const QString& key) {
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toDouble() : std::nan("");
}

} // namespace

EqValues flatValues() {
    EqValues values;
    constexpr std::array<double, kBandCount> kFrequencies = {
        31.0, 62.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
    for (int i = 0; i < kBandCount; ++i) {
        values.bands[i].freqHz = kFrequencies[i];
    }
    return values;
}

bool validFrequency(double hz) {
    return finiteIn(hz, kMinFreqHz, kMaxFreqHz);
}

bool validGain(double db) {
    return finiteIn(db, kMinGainDb, kMaxGainDb);
}

bool validQ(double q) {
    return finiteIn(q, kMinQ, kMaxQ);
}

bool validPreamp(double db) {
    return finiteIn(db, kMinPreampDb, kMaxPreampDb);
}

bool validBand(const EqBand& band) {
    return validFrequency(band.freqHz) && validGain(band.gainDb) && validQ(band.q);
}

bool validValues(const EqValues& values) {
    return validPreamp(values.preampDb) &&
           std::all_of(values.bands.begin(), values.bands.end(), validBand);
}

QString filterTypeKey(EqFilterType type) {
    switch (type) {
    case EqFilterType::LowShelf:
        return QStringLiteral("lsc");
    case EqFilterType::HighShelf:
        return QStringLiteral("hsc");
    case EqFilterType::Peak:
        break;
    }
    return QStringLiteral("pk");
}

std::optional<EqFilterType> filterTypeFromKey(const QString& key) {
    if (key == QLatin1String("pk")) {
        return EqFilterType::Peak;
    }
    if (key == QLatin1String("lsc")) {
        return EqFilterType::LowShelf;
    }
    if (key == QLatin1String("hsc")) {
        return EqFilterType::HighShelf;
    }
    return std::nullopt;
}

QString encodeBands(const EqValues& values) {
    QJsonArray bands;
    for (const EqBand& band : values.bands) {
        bands.append(QJsonObject{{QStringLiteral("enabled"), band.enabled},
                                 {QStringLiteral("type"), filterTypeKey(band.type)},
                                 {QStringLiteral("freq_hz"), band.freqHz},
                                 {QStringLiteral("gain_db"), band.gainDb},
                                 {QStringLiteral("q"), band.q}});
    }
    const QJsonObject root{{QStringLiteral("version"), kFormatVersion},
                           {QStringLiteral("bands"), bands}};
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

std::optional<std::array<EqBand, kBandCount>> decodeBands(const QString& json) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const QJsonObject root = document.object();
    // 不認得的版本當成讀不到（不猜、不改寫）
    if (root.value(QStringLiteral("version")).toInt(-1) != kFormatVersion) {
        return std::nullopt;
    }
    const QJsonValue bandsValue = root.value(QStringLiteral("bands"));
    if (!bandsValue.isArray() || bandsValue.toArray().size() != kBandCount) {
        return std::nullopt;
    }
    const QJsonArray array = bandsValue.toArray();
    std::array<EqBand, kBandCount> bands{};
    for (int i = 0; i < kBandCount; ++i) {
        if (!array.at(i).isObject()) {
            return std::nullopt;
        }
        const QJsonObject object = array.at(i).toObject();
        const QJsonValue enabled = object.value(QStringLiteral("enabled"));
        const auto type = filterTypeFromKey(object.value(QStringLiteral("type")).toString());
        if (!enabled.isBool() || !type) {
            return std::nullopt;
        }
        EqBand band;
        band.enabled = enabled.toBool();
        band.type = *type;
        band.freqHz = numberField(object, QStringLiteral("freq_hz"));
        band.gainDb = numberField(object, QStringLiteral("gain_db"));
        band.q = numberField(object, QStringLiteral("q"));
        if (!validBand(band)) {
            return std::nullopt;
        }
        bands[i] = band;
    }
    return bands;
}

ClipCheck checkClipping(const EqValues& values) {
    ClipCheck check;
    for (const EqBand& band : values.bands) {
        if (band.enabled && band.gainDb > check.maxBoostDb) {
            check.maxBoostDb = band.gainDb;
        }
    }
    check.mayClip = check.maxBoostDb + values.preampDb > 0.0;
    check.suggestedPreampDb = std::max(kMinPreampDb, -check.maxBoostDb);
    return check;
}

QList<int> bandsAtOrAboveNyquist(const EqValues& values, double sampleRate) {
    QList<int> skipped;
    if (!(sampleRate > 0.0)) {
        return skipped;
    }
    const double nyquist = sampleRate / 2.0;
    for (int i = 0; i < kBandCount; ++i) {
        if (values.bands[i].freqHz >= nyquist) {
            skipped.append(i);
        }
    }
    return skipped;
}

QString uniqueName(const QString& base, const QStringList& taken) {
    if (!taken.contains(base)) {
        return base;
    }
    for (int n = 2;; ++n) {
        const QString candidate = QStringLiteral("%1 %2").arg(base).arg(n);
        if (!taken.contains(candidate)) {
            return candidate;
        }
    }
}

} // namespace auralis::mod::dsp
