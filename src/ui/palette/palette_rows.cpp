#include "palette/palette_rows.h"

#include "palette/palette_controller.h"

#include <auralis/library_query.h>

#include <QCoreApplication>
#include <QHash>
#include <QStringList>

#include <algorithm>

namespace auralis::ui {

namespace {

using RowKind = PaletteController::RowKind;

PaletteRow headerRow(const QString& title) {
    PaletteRow row;
    row.kind = static_cast<int>(RowKind::Header);
    row.title = title;
    row.usable = false;
    return row;
}

/// 正規化後用空白分開的詞；每個詞都要在 haystack（也是正規化過的）裡。
bool containsAll(const QString& haystack, const QStringList& words) {
    return std::all_of(words.begin(), words.end(),
                       [&](const QString& word) { return haystack.contains(word); });
}

QStringList searchWords(const QString& text) {
    return normalizeSearchText(text).split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

} // namespace

QString PaletteRow::key() const {
    return QStringList{QString::number(kind), providerId, groupId, id}.join(QLatin1Char('\n'));
}

PaletteSection paletteResultRows(const core::SearchHub& hub) {
    PaletteSection section;
    const auto groups = hub.groups();
    // 每個提供者最後一個有內容的組：「顯示全部結果」放在它後面
    QHash<QString, qsizetype> lastGroup;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        if (!groups.at(i).group.items.isEmpty()) {
            lastGroup.insert(groups.at(i).providerId, i);
        }
    }
    for (qsizetype i = 0; i < groups.size(); ++i) {
        const auto& [providerId, group] = groups.at(i);
        if (group.items.isEmpty()) {
            continue;
        }
        section.rows.append(headerRow(group.title));
        for (const auto& item :
             group.items.first(std::min<qsizetype>(group.items.size(), kPaletteGroupLimit))) {
            PaletteRow row;
            row.kind = static_cast<int>(RowKind::Result);
            row.providerId = providerId;
            row.groupId = group.id;
            row.id = item.id;
            row.title = item.title;
            row.subtitle = item.subtitle;
            row.detail = item.detail;
            section.rows.append(row);
        }
        section.atLeast = section.atLeast || group.total < 0;
        section.count += group.total < 0 ? static_cast<int>(group.items.size()) : group.total;
        if (lastGroup.value(providerId) == i && hub.canShowAll(providerId)) {
            PaletteRow row;
            row.kind = static_cast<int>(RowKind::ShowAll);
            row.providerId = providerId;
            row.title = QCoreApplication::translate("PaletteController", "在所有曲目顯示全部結果");
            section.rows.append(row);
        }
    }
    return section;
}

PaletteSection paletteCommandRows(const core::CommandRegistry& registry,
                                  const QList<core::CommandRegistry::Info>& commands,
                                  const QString& text) {
    PaletteSection section;
    const QStringList words = searchWords(text);
    for (const auto& command : commands) {
        const QStringList names = QStringList{command.title} + command.aliases;
        if (!containsAll(normalizeSearchText(names.join(QLatin1Char('\n'))), words)) {
            continue;
        }
        if (++section.count > kPaletteGroupLimit) {
            continue;
        }
        if (section.rows.isEmpty()) {
            section.rows.append(headerRow(
                words.isEmpty() ? QCoreApplication::translate("PaletteController", "常用指令")
                                : QCoreApplication::translate("PaletteController", "指令")));
        }
        PaletteRow row;
        row.kind = static_cast<int>(RowKind::Command);
        row.id = command.id;
        row.title = command.title;
        row.detail = registry.value(command.id);
        row.usable = registry.isEnabled(command.id);
        row.hasOptions = command.hasOptions;
        section.rows.append(row);
    }
    return section;
}

QList<PaletteRow> paletteOptionRows(const QList<UiCommandOption>& options, const QString& text) {
    QList<PaletteRow> rows;
    const QStringList words = searchWords(text);
    for (const auto& option : options) {
        if (!containsAll(normalizeSearchText(option.title + QLatin1Char('\n') + option.description),
                         words)) {
            continue;
        }
        PaletteRow row;
        row.kind = static_cast<int>(RowKind::Option);
        row.id = option.id;
        row.title = option.title;
        row.subtitle = option.description;
        row.marked = option.current;
        rows.append(row);
    }
    return rows;
}

} // namespace auralis::ui
