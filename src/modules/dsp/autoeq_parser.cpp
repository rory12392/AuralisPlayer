#include "autoeq_parser.h"

#include <QLocale>
#include <QRegularExpression>

#include <cmath>
#include <limits>
#include <optional>

namespace auralis::mod::dsp {

namespace {

constexpr auto kOptions = QRegularExpression::CaseInsensitiveOption;

/// 數值：可帶正負號、小數點可以是逗號（歐系地區的 Equalizer APO 設定）；
/// nan／inf 認得出來，但不是有限值。
std::optional<double> parseNumber(QString text) {
    text.replace(QLatin1Char(','), QLatin1Char('.'));
    const QString lower = text.toLower();
    const QString unsignedText =
        lower.startsWith(QLatin1Char('+')) || lower.startsWith(QLatin1Char('-')) ? lower.mid(1)
                                                                                 : lower;
    if (unsignedText == QLatin1String("nan")) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (unsignedText == QLatin1String("inf") || unsignedText == QLatin1String("infinity")) {
        const double inf = std::numeric_limits<double>::infinity();
        return lower.startsWith(QLatin1Char('-')) ? -inf : inf;
    }
    if (text.startsWith(QLatin1Char('+'))) {
        text.remove(0, 1);
    }
    bool ok = false;
    const double value = QLocale::c().toDouble(text, &ok);
    if (!ok) {
        return std::nullopt;
    }
    return value;
}

std::optional<EqFilterType> filterType(const QString& token) {
    const QString key = token.toLower();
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

} // namespace

AutoEqParse parseAutoEq(const QString& text) {
    static const QRegularExpression lineBreak(QStringLiteral("\r\n|\r|\n"));
    static const QRegularExpression preampLine(QStringLiteral(R"(^preamp\s*:\s*(\S+?)\s*db$)"),
                                               kOptions);
    static const QRegularExpression filterStart(QStringLiteral(R"(^filter\b)"), kOptions);
    // 「Filter 3: ON PK …」：編號可省略（Equalizer APO 也接受「Filter: ON …」）
    static const QRegularExpression filterHead(
        QStringLiteral(R"(^filter\s*\d*\s*:\s*(\S+)\s+(\S+)\s*(.*)$)"), kOptions);
    static const QRegularExpression filterParams(
        QStringLiteral(R"(^fc\s*(\S+?)\s*hz\s+gain\s*(\S+?)\s*db\s+q\s*(\S+)$)"), kOptions);

    AutoEqParse result;
    result.values = flatValues();
    const QStringList lines = text.split(lineBreak);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const auto skip = [&](AutoEqSkip reason) {
            result.skipped.append({static_cast<int>(i + 1), line, reason});
        };

        if (const auto preamp = preampLine.match(line); preamp.hasMatch()) {
            const auto db = parseNumber(preamp.captured(1));
            if (!db) {
                skip(AutoEqSkip::Unreadable);
            } else if (std::isfinite(*db) && *db > kMaxPreampDb) {
                // 正值超出 AC-21-1 的上限：改用 0 dB，結果寫出原值（不默默改值）
                result.values.preampDb = kMaxPreampDb;
                result.preampClamped = true;
                result.originalPreampDb = *db;
            } else if (!validPreamp(*db)) {
                skip(AutoEqSkip::OutOfRange);
            } else {
                result.values.preampDb = *db;
                result.preampClamped = false;
            }
            continue;
        }

        if (!filterStart.match(line).hasMatch()) {
            skip(AutoEqSkip::Unreadable);
            continue;
        }
        const auto head = filterHead.match(line);
        if (!head.hasMatch()) {
            skip(AutoEqSkip::Unreadable);
            continue;
        }
        const QString state = head.captured(1).toLower();
        if (state != QLatin1String("on") && state != QLatin1String("off")) {
            skip(AutoEqSkip::Unreadable);
            continue;
        }
        const auto type = filterType(head.captured(2));
        if (!type) {
            skip(AutoEqSkip::UnsupportedType);
            continue;
        }
        const auto params = filterParams.match(head.captured(3));
        if (!params.hasMatch()) {
            skip(AutoEqSkip::Unreadable);
            continue;
        }
        const auto freq = parseNumber(params.captured(1));
        const auto gain = parseNumber(params.captured(2));
        const auto q = parseNumber(params.captured(3));
        if (!freq || !gain || !q) {
            skip(AutoEqSkip::Unreadable);
            continue;
        }
        const EqBand band{state == QLatin1String("on"), *type, *freq, *gain, *q};
        if (!validBand(band)) {
            skip(AutoEqSkip::OutOfRange);
            continue;
        }
        if (result.bandCount >= kBandCount) {
            skip(AutoEqSkip::TooManyBands);
            continue;
        }
        result.values.bands[static_cast<std::size_t>(result.bandCount)] = band;
        ++result.bandCount;
    }
    return result;
}

} // namespace auralis::mod::dsp
