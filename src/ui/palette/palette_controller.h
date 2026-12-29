#pragma once

#include "palette/palette_rows.h"

#include <QAbstractListModel>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <optional>

class QQmlEngine;
class QJSEngine;

namespace auralis::ui {

/// 指令面板（US-37 AC-37-3、畫面規格 S-23）的狀態與結果列：QML 以單例 PaletteModel 取用。
/// 把輸入的文字去抖後交給 SearchHub，合併搜尋結果與 CommandRegistry 的指令成一份扁平的列
/// （小標、結果、「顯示全部結果」、指令、第二層選項）。鍵盤焦點留在輸入框，選取列是 currentIndex。
/// 每一列自己帶執行需要的 id。改過字、新的結果還沒出現時按 Enter，等提供者全部回覆（或到上限）
/// 才執行；改字之後自己選了一列的，執行的就是畫面上那一列。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class PaletteController : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(PaletteModel)
    QML_SINGLETON
    Q_PROPERTY(bool opened READ opened NOTIFY openedChanged)
    /// 輸入框的文字；第二層時是選項的篩選字。
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    /// 選取的列；沒有可以選的列時是 -1。
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY currentChanged)
    /// 選取那一列的種類（RowKind）與標題；沒有時是 Header 與空字串。
    Q_PROPERTY(int currentKind READ currentKind NOTIFY currentChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY currentChanged)
    /// 「12 筆」；有一組不知道總數時是「至少 12 筆」。沒有查詢文字時是空字串。
    Q_PROPERTY(QString countText READ countText NOTIFY rowsChanged)
    /// 沒有任何列時的說明（找不到、正在讀取）；還在等結果時是空字串。
    Q_PROPERTY(QString emptyText READ emptyText NOTIFY rowsChanged)
    /// 第二層時是那個指令的標題，第一層是空字串。
    Q_PROPERTY(QString levelTitle READ levelTitle NOTIFY levelChanged)

public:
    enum class RowKind { Header, Result, ShowAll, Command, Option };
    Q_ENUM(RowKind)
    /// 和 SearchAction 同順序：Enter、Shift+Enter、Ctrl+Enter。
    enum class Action { Activate, PlayNext, Enqueue };
    Q_ENUM(Action)
    enum Role {
        KindRole = Qt::UserRole + 1,
        TitleRole,
        SubtitleRole,
        DetailRole,
        /// 第二層：目前用的那一項。
        MarkedRole,
        /// 現在能不能執行（停用的指令是 false）。
        UsableRole,
    };

    /// 按鍵停下來這麼久才查詢。
    static constexpr int kDebounceMs = 50;
    /// 等全部提供者回覆的上限；到了先顯示已經有的，之後到的再補上。
    static constexpr int kCollectMs = 120;
    /// 還有提供者沒回覆時，過這麼久才寫「找不到」。
    static constexpr int kGiveUpMs = 2000;

    PaletteController(core::UiRegistryImpl& registry, core::SearchHub& hub,
                      QObject* parent = nullptr);

    bool opened() const { return m_opened; }
    QString text() const { return m_text; }
    void setText(const QString& text);
    int currentIndex() const { return m_current; }
    int currentKind() const;
    QString currentTitle() const;
    QString countText() const { return m_countText; }
    QString emptyText() const { return m_emptyText; }
    QString levelTitle() const { return m_levelTitle; }

    /// 打開並帶入文字（直接打字時是第一個字）；已經開著時不做事。
    Q_INVOKABLE void open(const QString& text = {});
    Q_INVOKABLE void close();
    /// 上下鍵：移到前後一個可以選的列，跨組、跳過小標與停用的指令，到頭不繞回。
    Q_INVOKABLE void move(int step);
    /// Tab：跳到（下一個）「顯示全部結果」。
    Q_INVOKABLE void moveToShowAll();
    /// Shift+Tab：回到第一筆。
    Q_INVOKABLE void moveToFirst();
    /// 對選取的列執行；做了事就關閉面板（有第二層的指令是進第二層）。
    /// 這次輸入的結果還沒出現時先記住，提供者全部回覆或到 kGiveUpMs 時執行一次。
    Q_INVOKABLE void activate(int action = 0);
    /// 滑鼠點一列＝選它再 Enter。
    Q_INVOKABLE void activateRow(int row);
    /// Esc：第二層回上一層，第一層關閉。
    Q_INVOKABLE void back();
    /// 指令右邊的值變了（例：裝置剛列舉完）：開著第一層時重讀一次，選取的列不變。
    Q_INVOKABLE void refreshValues() {
        if (m_levelId.isEmpty()) {
            rebuild();
        }
    }

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    static PaletteController* create(QQmlEngine*, QJSEngine*);

signals:
    void openedChanged();
    void textChanged();
    void currentChanged();
    void rowsChanged();
    void levelChanged();

private:
    bool searching() const { return !m_text.trimmed().isEmpty(); }
    void schedule();
    void runQuery();
    void onHubChanged();
    void cancelQuery();
    /// 依目前的層與查詢重組全部的列。
    void rebuild();
    void rebuildResults();
    void rebuildOptions();
    void setRows(QList<PaletteRow> rows, const QString& countText, const QString& emptyText);
    void setCurrent(int row);
    /// 第一個可以選的列；沒有時 -1。
    int firstUsable() const;
    void enterOptions(const PaletteRow& command);
    void leaveOptions();
    bool execute(const PaletteRow& row, Action action);
    /// 畫面上還是舊的列、使用者也沒有另外選時，記住動作並回傳 true；會先丟掉之前記住的。
    bool waitForResults(Action action);
    /// 結果更新後：全部回覆或到上限時，有可用的列就執行記住的動作，沒有就丟掉。
    void runPending();

    core::UiRegistryImpl& m_registry;
    core::SearchHub& m_hub;
    bool m_opened = false;
    QString m_text;
    QList<PaletteRow> m_rows;
    int m_current = -1;
    /// 使用者移動過選取：結果更新時跟著同一筆，否則停在第一筆。
    bool m_moved = false;
    /// 改字之後使用者自己選了一列（方向鍵、Tab、滑鼠）。
    bool m_picked = false;
    /// 等這次查詢全部回覆才執行的動作。
    std::optional<Action> m_pending;
    QString m_countText;
    QString m_emptyText;

    /// 打開時讀一次的指令清單（登記處有變動時重讀）。
    QList<core::CommandRegistry::Info> m_commands;

    // 查詢：m_queryText 是最後送出的文字；全部回覆或等到上限之前，畫面留著舊的列
    QTimer m_debounce;
    QTimer m_collect;
    QTimer m_giveUp;
    QString m_queryText;
    bool m_sending = false;
    bool m_applied = false;
    bool m_settled = false;
    qsizetype m_replies = 0;
    qsizetype m_expected = 0;

    // 第二層：m_generation 換掉之後才到的選項丟掉
    quint64 m_generation = 0;
    QString m_levelId;
    QString m_levelTitle;
    QList<UiCommandOption> m_options;
    bool m_optionsLoaded = false;
    QString m_parentText;
    QString m_parentKey;
};

} // namespace auralis::ui
