#pragma once

#include <auralis/library_query.h>
#include <auralis/search_provider.h>

#include <QObject>
#include <QThreadPool>

#include <functional>

namespace auralis {
class Navigator;
class PlaybackService;
} // namespace auralis

namespace auralis::mod::lib {

class SearchController;

/// 指令面板的搜尋提供者 library（S-23，AC-37-3）。
/// - 「曲目」（組 id tracks）：和所有曲目頁（S-07）同一個查詢與預設排序；總數只有全部列得下時才知道
///   （LibraryQuery 沒有計數）。
/// - 「專輯與藝人」（組 id albums）：搜尋字串切成詞的規則同上。藝人比名稱，專輯比名稱與專輯藝人；
///   藝人是藝人頁的分組（專輯藝人），排在專輯前面，專輯也多時最多占一半。
/// - 執行：曲目播放那一首、專輯從第一首播、藝人開藝人頁；接著播與加到佇列最後時，
///   專輯與藝人都是全部曲目。播放與加入佇列照使用者選的順序生效：前面選的專輯還在讀時，後面選的
///   單曲排在它後面；沒有在等的就馬上執行。
/// 執行緒：只在 UI 執行緒使用；讀音樂庫在自己的工作執行緒，以 queued 呼叫交回。
class LibrarySearchProvider : public QObject {
    Q_OBJECT

public:
    LibrarySearchProvider(LibraryQuery& library, PlaybackService& playback,
                          SearchController& search, Navigator& navigator,
                          QObject* parent = nullptr);
    /// 等工作執行緒結束（同 shutdown()）。
    ~LibrarySearchProvider() override;

    /// 交給 UiRegistry::addSearchProvider 的登記內容；函式參照這個物件。
    SearchProvider provider();

    /// 模組停止時：丟掉排隊中的工作、等正在讀的結束。之後不再回覆，
    /// 等待中的播放與加入佇列也不執行。
    void shutdown();

private:
    void search(const SearchQuery& query, const SearchReply& reply);
    void activate(const QString& groupId, const QString& itemId, SearchAction action);
    void showAll(const QString& text);
    /// 在工作執行緒讀符合 filter 而且 keep 的曲目，回來後照 action 播放或加入佇列。
    void runWithTracks(const TrackFilter& filter, std::function<bool(const TrackInfo&)> keep,
                       SearchAction action);
    /// 在工作執行緒取得曲目再執行 action；只有一條工作執行緒，所以依呼叫的順序生效。
    void runLater(std::function<QList<TrackRef>()> read, SearchAction action);
    void run(const QList<TrackRef>& tracks, SearchAction action);

    LibraryQuery& m_library;
    PlaybackService& m_playback;
    SearchController& m_search;
    Navigator& m_navigator;
    /// 還在等工作執行緒的動作數；不是 0 時單曲也要排在後面。
    int m_waiting = 0;
    bool m_stopped = false;
    // 最後宣告、最先解構：解構時先等讀取結束
    QThreadPool m_pool;
};

} // namespace auralis::mod::lib
