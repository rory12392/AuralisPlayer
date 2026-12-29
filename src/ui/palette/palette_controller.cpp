#include "palette/palette_controller.h"

#include <QPointer>

#include <utility>

namespace auralis::ui {

PaletteController::PaletteController(core::UiRegistryImpl& registry, core::SearchHub& hub,
                                     QObject* parent)
    : QAbstractListModel(parent), m_registry(registry), m_hub(hub) {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &PaletteController::runQuery);
    m_collect.setSingleShot(true);
    m_collect.setInterval(kCollectMs);
    connect(&m_collect, &QTimer::timeout, this, [this] {
        m_applied = true;
        rebuild();
    });
    m_giveUp.setSingleShot(true);
    m_giveUp.setInterval(kGiveUpMs);
    connect(&m_giveUp, &QTimer::timeout, this, [this] {
        m_settled = true;
        rebuild();
        runPending();
    });
    connect(&m_hub, &core::SearchHub::resultsChanged, this, &PaletteController::onHubChanged);
    // 模組停下來時收回它的指令
    connect(&m_registry, &core::UiRegistryImpl::changed, this, [this] {
        if (m_opened) {
            m_commands = m_registry.commands().list();
            rebuild();
        }
    });
}

int PaletteController::currentKind() const {
    return m_current < 0 ? static_cast<int>(RowKind::Header) : m_rows.at(m_current).kind;
}

QString PaletteController::currentTitle() const {
    return m_current < 0 ? QString() : m_rows.at(m_current).title;
}

void PaletteController::open(const QString& text) {
    if (m_opened) {
        return;
    }
    m_opened = true;
    m_commands = m_registry.commands().list();
    m_moved = false;
    m_text = text;
    emit textChanged();
    if (searching()) {
        // 直接打字的第一個字不用去抖
        setRows({}, {}, {});
        runQuery();
    } else {
        rebuild();
    }
    emit openedChanged();
}

void PaletteController::close() {
    if (!m_opened) {
        return;
    }
    m_opened = false;
    m_pending.reset();
    cancelQuery();
    ++m_generation;
    m_levelId.clear();
    m_levelTitle.clear();
    m_options.clear();
    m_text.clear();
    setRows({}, {}, {});
    emit levelChanged();
    emit textChanged();
    emit openedChanged();
}

void PaletteController::setText(const QString& text) {
    if (!m_opened || m_text == text) {
        return;
    }
    m_text = text;
    m_picked = false;
    m_pending.reset();
    emit textChanged();
    if (m_levelId.isEmpty()) {
        schedule();
    } else {
        rebuild();
    }
}

void PaletteController::schedule() {
    if (searching()) {
        m_debounce.start();
        return;
    }
    // 空的輸入不用問提供者，馬上換成常用指令
    cancelQuery();
    rebuild();
}

void PaletteController::cancelQuery() {
    m_debounce.stop();
    m_collect.stop();
    m_giveUp.stop();
    m_applied = false;
    m_settled = false;
    // 先清 m_queryText：hub 清空時的通知就不會換掉畫面，舊的列留著，等新的結果到了再換
    m_queryText.clear();
    m_hub.cancel();
}

void PaletteController::runQuery() {
    cancelQuery();
    m_queryText = m_text;
    m_replies = 0;
    m_expected = static_cast<qsizetype>(m_registry.searchProviders().size());
    // 提供者可能在 search() 裡就回覆：先數，送完再一起看
    m_sending = true;
    m_hub.search(m_queryText, kPaletteGroupLimit);
    m_sending = false;
    if (m_replies >= m_expected) {
        m_applied = true;
        m_settled = true;
        rebuild();
        runPending();
        return;
    }
    m_collect.start();
    m_giveUp.start();
}

void PaletteController::onHubChanged() {
    if (!m_opened || m_queryText.isEmpty()) {
        return;
    }
    ++m_replies;
    if (m_sending) {
        return;
    }
    if (m_replies >= m_expected) {
        m_collect.stop();
        m_giveUp.stop();
        m_applied = true;
        m_settled = true;
    }
    if (m_applied) {
        rebuild();
        runPending();
    }
}

void PaletteController::rebuild() {
    if (!m_opened) {
        return;
    }
    if (!m_levelId.isEmpty()) {
        rebuildOptions();
    } else if (!searching() || m_applied) {
        rebuildResults();
    }
}

void PaletteController::rebuildResults() {
    if (!searching()) {
        setRows(paletteCommandRows(m_registry.commands(), m_commands, {}).rows, {}, {});
        return;
    }
    PaletteSection section = paletteResultRows(m_hub);
    const PaletteSection commands =
        paletteCommandRows(m_registry.commands(), m_commands, m_queryText);
    section.rows += commands.rows;
    section.count += commands.count;
    if (section.rows.isEmpty()) {
        setRows({}, m_settled ? tr("0 筆") : QString(),
                m_settled ? tr("找不到「%1」").arg(m_queryText.trimmed()) : QString());
        return;
    }
    setRows(section.rows, (section.atLeast ? tr("至少 %1 筆") : tr("%1 筆")).arg(section.count),
            {});
}

void PaletteController::rebuildOptions() {
    const QList<PaletteRow> rows = paletteOptionRows(m_options, m_text);
    QString empty;
    if (rows.isEmpty()) {
        empty = !m_optionsLoaded      ? tr("正在讀取…")
                : m_options.isEmpty() ? tr("沒有可以選的項目")
                                      : tr("找不到「%1」").arg(m_text.trimmed());
    }
    setRows(rows, m_optionsLoaded ? tr("%1 筆").arg(rows.size()) : QString(), empty);
}

void PaletteController::setRows(QList<PaletteRow> rows, const QString& countText,
                                const QString& emptyText) {
    const QString key = m_moved && m_current >= 0 ? m_rows.at(m_current).key() : QString();
    if (rows != m_rows) {
        beginResetModel();
        m_rows = std::move(rows);
        // 重設期間 m_current 不能指到不存在的列
        m_current = -1;
        endResetModel();
    }
    m_picked = false;
    m_countText = countText;
    m_emptyText = emptyText;
    emit rowsChanged();
    // 移動過就跟著同一筆；沒移動過、或那一筆不見了，回到第一筆
    int target = -1;
    for (int row = 0; !key.isEmpty() && row < m_rows.size(); ++row) {
        if (m_rows.at(row).usable && m_rows.at(row).key() == key) {
            target = row;
            break;
        }
    }
    if (target < 0) {
        m_moved = false;
        target = firstUsable();
    }
    setCurrent(target);
}

int PaletteController::firstUsable() const {
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).usable) {
            return row;
        }
    }
    return -1;
}

void PaletteController::setCurrent(int row) {
    m_current = row;
    // 列號沒變、內容換了也要通知：QML 靠它更新按鍵說明並把選取列捲進來
    emit currentChanged();
}

void PaletteController::move(int step) {
    for (int row = m_current + step; step != 0 && row >= 0 && row < m_rows.size(); row += step) {
        if (m_rows.at(row).usable) {
            m_moved = true;
            m_picked = true;
            m_pending.reset(); // 改選了，等待中的 Enter 不能套到這一列
            setCurrent(row);
            return;
        }
    }
}

void PaletteController::moveToShowAll() {
    const auto count = static_cast<int>(m_rows.size());
    for (int offset = 1; offset <= count; ++offset) {
        const int row = (m_current + offset + count) % count;
        if (m_rows.at(row).kind == static_cast<int>(RowKind::ShowAll)) {
            m_moved = true;
            m_pending.reset();
            setCurrent(row);
            return;
        }
    }
}

void PaletteController::moveToFirst() {
    m_moved = false;
    m_picked = true;
    m_pending.reset();
    setCurrent(firstUsable());
}

void PaletteController::activate(int action) {
    if (!m_opened || action < static_cast<int>(Action::Activate) ||
        action > static_cast<int>(Action::Enqueue) || waitForResults(static_cast<Action>(action)) ||
        m_current < 0) {
        return;
    }
    // 複製：執行時可能換頁或讓結果更新，m_rows 會變
    const PaletteRow row = m_rows.at(m_current);
    if (row.kind == static_cast<int>(RowKind::Command) && row.hasOptions) {
        if (action == static_cast<int>(Action::Activate)) {
            enterOptions(row);
        }
        return;
    }
    if (execute(row, static_cast<Action>(action))) {
        close();
    }
}

void PaletteController::activateRow(int row) {
    if (row < 0 || row >= m_rows.size() || !m_rows.at(row).usable) {
        return;
    }
    m_moved = true;
    m_picked = true;
    setCurrent(row);
    activate();
}

bool PaletteController::execute(const PaletteRow& row, Action action) {
    if (row.kind == static_cast<int>(RowKind::Result)) {
        return m_hub.activate(row.providerId, row.groupId, row.id,
                              static_cast<SearchAction>(action));
    }
    // 「接著播」「加到佇列最後」只對搜尋結果有意義
    if (action != Action::Activate) {
        return false;
    }
    if (row.kind == static_cast<int>(RowKind::ShowAll)) {
        if (m_queryText != m_text) {
            // 還沒送出的那幾個字也要算進去：清單要和輸入框一樣
            runQuery();
        }
        return m_hub.showAll(row.providerId);
    }
    if (row.kind == static_cast<int>(RowKind::Command)) {
        return m_registry.commands().run(row.id);
    }
    return m_registry.commands().choose(m_levelId, row.id);
}

void PaletteController::enterOptions(const PaletteRow& command) {
    // 先換好狀態再要選項：指令可能馬上就回覆
    m_debounce.stop();
    m_parentText = m_text;
    m_parentKey = command.key();
    m_levelId = command.id;
    m_levelTitle = command.title;
    m_options.clear();
    m_optionsLoaded = false;
    m_moved = false;
    m_text.clear();
    emit levelChanged();
    emit textChanged();
    rebuild();
    const quint64 generation = ++m_generation;
    const bool asked = m_registry.commands().requestOptions(
        command.id, [self = QPointer<PaletteController>(this),
                     generation](const QList<UiCommandOption>& options) {
            // 面板關了、回上一層或改開別的指令之後才到的丟掉
            if (!self || self->m_generation != generation) {
                return;
            }
            self->m_options = options;
            self->m_optionsLoaded = true;
            self->rebuild();
        });
    if (!asked) {
        leaveOptions();
    }
}

void PaletteController::leaveOptions() {
    ++m_generation;
    m_levelId.clear();
    m_levelTitle.clear();
    m_options.clear();
    m_text = m_parentText;
    emit levelChanged();
    emit textChanged();
    if (searching() && m_queryText != m_text) {
        // 進第二層時這段文字還沒查過：選項的列不能留著
        setRows({}, {}, {});
        runQuery();
        return;
    }
    rebuild();
    // 回到剛才那個指令上
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).usable && m_rows.at(row).key() == m_parentKey) {
            m_moved = true;
            setCurrent(row);
            break;
        }
    }
}

void PaletteController::back() {
    if (m_levelId.isEmpty()) {
        close();
    } else {
        leaveOptions();
    }
}

} // namespace auralis::ui
