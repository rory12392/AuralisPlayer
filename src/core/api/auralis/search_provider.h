#pragma once

#include <QList>
#include <QString>

#include <functional>

namespace auralis {

/// 搜尋結果的一筆。
struct SearchItem {
    /// 執行時原樣交還 SearchProvider::activate，同一組裡不重複。
    QString id;
    QString title;
    /// 次要文字（例：藝人）與右側說明（例：格式、長度），可以空白。
    QString subtitle;
    QString detail;
    /// CoverService 的封面 key；沒有封面時空白。
    QString coverKey;
};

/// 搜尋結果的一組（例：「曲目」）。
struct SearchGroup {
    /// 同一個提供者裡不重複。
    QString id;
    QString title;
    /// 小的排前面，和其他提供者的組一起排。
    int order = 0;
    /// 符合的總數；不知道時 −1。
    int total = -1;
    QList<SearchItem> items;
};

/// 一次查詢。可以複製到工作執行緒。
struct SearchQuery {
    QString text;
    /// 每組最多幾筆。
    int limit = 0;
    /// 這個查詢是否已經過期（使用者又打了字、關了面板）。任何執行緒都能呼叫；
    /// 過期後的回覆會被丟掉，工作執行緒看到 true 就可以提早結束。一定有給。
    std::function<bool()> expired;
};

/// 交回結果。只在 UI 執行緒呼叫，可以在 SearchProvider::search 裡直接呼叫，也可以之後才呼叫。
/// 每次都給這個提供者目前的全部組別：同一個查詢再次回覆時取代上一次的。
/// 查詢已經過期、提供者已經收回（模組停下來）或被取代之後才呼叫時不做事。
using SearchReply = std::function<void(const QList<SearchGroup>& groups)>;

/// 對一筆結果做的事。
enum class SearchAction {
    /// 主要動作：播放或開啟（Enter）。
    Activate,
    /// 接著播（Shift+Enter）。
    PlayNext,
    /// 加到佇列最後（Ctrl+Enter）。
    Enqueue,
};

/// 搜尋提供者，用 UiRegistry::addSearchProvider 登記。
/// 執行緒：所有函式都由核心在 UI 執行緒呼叫，不能在裡面等：查詢由提供者自己丟到工作執行緒，
/// 查完用 queued 呼叫回到 UI 執行緒再回覆。丟出的例外由核心接住、寫日誌，只少這個提供者的結果。
/// 模組停下來時核心收回它登記的提供者，之後不再呼叫這些函式，所以可以捕捉模組自己的物件。
struct SearchProvider {
    /// 例：library。重複的 id 後登記的取代先登記的。
    QString id;
    std::function<void(const SearchQuery& query, SearchReply reply)> search;
    /// 執行一筆結果。
    std::function<void(const QString& groupId, const QString& itemId, SearchAction action)>
        activate;
    /// 選填：顯示這段文字的全部結果（例：開「所有曲目」頁）。
    std::function<void(const QString& text)> showAll;
};

} // namespace auralis
