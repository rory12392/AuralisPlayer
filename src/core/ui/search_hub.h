#pragma once

#include "ui/ui_registry_impl.h"

#include <auralis/search_provider.h>

#include <QList>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>
#include <vector>

namespace auralis::core {

/// 搜尋的分派器：把查詢送給全部搜尋提供者，收回覆、丟掉過期的，合併成依 order 排好的組別。
/// 一個提供者丟例外時只少它的組別。去抖與畫面由指令面板做。只在 UI 執行緒使用。
class SearchHub final : public QObject {
    Q_OBJECT

public:
    /// 一組結果與它的提供者；執行時兩個 id 一起交回來。
    struct Group {
        QString providerId;
        SearchGroup group;
    };

    explicit SearchHub(UiRegistryImpl& registry, QObject* parent = nullptr);
    ~SearchHub() override;

    /// 開始新的查詢：上一個查詢過期、結果清空，文字原樣送給每個提供者。
    void search(const QString& text, int limit);
    /// 目前的查詢過期、結果清空（例：面板關閉）。
    void cancel();

    /// 目前查詢已經回覆的組別：依 order，同 order 時依提供者登記的順序與它回覆的順序。
    QList<Group> groups() const;

    /// 對一筆結果執行動作，交還給它的提供者；提供者已經不在或丟例外時回傳 false。
    bool activate(const QString& providerId, const QString& groupId, const QString& itemId,
                  SearchAction action);
    /// 這個提供者有沒有「顯示全部結果」。
    bool canShowAll(const QString& providerId) const;
    /// 請提供者顯示目前查詢文字的全部結果；沒有這個功能、提供者已經不在或丟例外時回傳 false。
    bool showAll(const QString& providerId);

signals:
    /// groups() 變了：收到回覆、開始新查詢或取消時清空、提供者失敗或收回。
    void resultsChanged();

private:
    /// 這次查詢問過的一個提供者；weak_ptr 失效表示它已經收回或被取代。
    struct Slot {
        std::weak_ptr<const SearchProvider> provider;
        QString providerId;
        QList<SearchGroup> groups;
    };
    void accept(quint64 generation, const std::shared_ptr<const SearchProvider>& provider,
                const QList<SearchGroup>& groups);
    /// 移掉符合條件的提供者；它們原本有組別時發出 resultsChanged。
    template <typename Predicate> void dropSlots(Predicate predicate);

    UiRegistryImpl& m_registry;
    QString m_text;
    /// 查詢的世代；工作執行緒經 SearchQuery::expired 讀，所以是 atomic、和查詢共同擁有。
    std::shared_ptr<std::atomic<quint64>> m_generation = std::make_shared<std::atomic<quint64>>(0);
    std::vector<Slot> m_slots;
};

} // namespace auralis::core
