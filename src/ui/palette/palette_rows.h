#pragma once

#include "ui/search_hub.h"
#include "ui/ui_registry_impl.h"

#include <QList>
#include <QString>

namespace auralis::ui {

/// 指令面板的一列。執行需要的 id 都在列裡，不用回頭查產生它的那次搜尋。
struct PaletteRow {
    /// PaletteController::RowKind 的值。
    int kind = 0;
    /// 搜尋結果與「顯示全部結果」。
    QString providerId;
    QString groupId;
    /// 結果、指令或選項的 id。
    QString id;
    QString title;
    QString subtitle;
    QString detail;
    bool marked = false;
    bool usable = true;
    /// 指令有第二層。
    bool hasOptions = false;

    /// 同一筆東西在前後兩次結果裡相同；用來讓選取跟著它。
    QString key() const;
    bool operator==(const PaletteRow&) const = default;
};

/// 每組最多幾筆（S-23）。
inline constexpr int kPaletteGroupLimit = 5;

/// 一段列與它代表的總筆數。
struct PaletteSection {
    QList<PaletteRow> rows;
    int count = 0;
    /// 有一組只知道列出來的這些，不知道總數。
    bool atLeast = false;
};

/// 搜尋結果的列：每組一個小標與最多 5 筆，有「顯示全部結果」的提供者在它最後一組後面多一列。
PaletteSection paletteResultRows(const core::SearchHub& hub);

/// 符合文字的指令（標題與別名，不分大小寫、全形半形；用空白分開的每個詞都要有）；文字是空的時
/// 是前 5 個（常用指令）。目前的值與能不能用只問要顯示的那幾個。
PaletteSection paletteCommandRows(const core::CommandRegistry& registry,
                                  const QList<core::CommandRegistry::Info>& commands,
                                  const QString& text);

/// 第二層選項裡符合文字的列（標題與說明）。
QList<PaletteRow> paletteOptionRows(const QList<UiCommandOption>& options, const QString& text);

} // namespace auralis::ui
