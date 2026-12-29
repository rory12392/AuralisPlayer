// PaletteController 給 QML 的那一面：清單模型的欄位與單例的建立；以及等全部結果才執行的 Enter。
#include "palette/palette_controller.h"
#include "shell/core_bindings.h"

#include <QJSEngine>
#include <QQmlEngine>

namespace auralis::ui {

int PaletteController::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant PaletteController::data(const QModelIndex& index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }
    const PaletteRow& row = m_rows.at(index.row());
    switch (role) {
    case KindRole:
        return row.kind;
    case Qt::DisplayRole:
    case TitleRole:
        return row.title;
    case SubtitleRole:
        return row.subtitle;
    case DetailRole:
        return row.detail;
    case MarkedRole:
        return row.marked;
    case UsableRole:
        return row.usable;
    default:
        return {};
    }
}

QHash<int, QByteArray> PaletteController::roleNames() const {
    return {{KindRole, "kind"},     {TitleRole, "title"},   {SubtitleRole, "subtitle"},
            {DetailRole, "detail"}, {MarkedRole, "marked"}, {UsableRole, "usable"}};
}

bool PaletteController::waitForResults(Action action) {
    m_pending.reset();
    // 等到上限時先顯示已經有的；一列都沒有的話還不算出現
    const bool shown = m_applied && m_queryText == m_text && (m_settled || m_current >= 0);
    // 「顯示全部結果」執行時自己會先送出目前的文字，不用等
    const bool chosen = m_current >= 0 && (m_picked || m_rows.at(m_current).kind ==
                                                           static_cast<int>(RowKind::ShowAll));
    if (!m_levelId.isEmpty() || !searching() || shown || chosen) {
        return false;
    }
    m_pending = action;
    if (m_debounce.isActive()) {
        runQuery();
    }
    return true;
}

void PaletteController::runPending() {
    // 先顯示的部分結果不算：查得慢的那一筆還沒到，會執行到別的
    if (!m_pending || !m_settled) {
        return;
    }
    if (m_current >= 0) {
        activate(static_cast<int>(*m_pending));
    } else {
        m_pending.reset();
    }
}

PaletteController* PaletteController::create(QQmlEngine*, QJSEngine*) {
    auto* palette = detail::palette();
    Q_ASSERT_X(palette, "PaletteController", "主程式要在建立 QML 引擎前呼叫 bindCoreServices");
    // 核心的 SearchHub 擁有它，QML 的垃圾回收不能刪
    QJSEngine::setObjectOwnership(palette, QJSEngine::CppOwnership);
    return palette;
}

} // namespace auralis::ui
