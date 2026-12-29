#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QThreadPool>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class LibraryQuery;
} // namespace auralis

namespace auralis::mod::lib {

class AlbumsController;

/// 側欄「音樂庫」各列的數量（S-21，AC-37-1），QML 以單例 LibraryCounts 取用。
/// - 整個音樂庫的總數，不看篩選與搜尋；還沒有數字時是 -1。資料夾數由畫面讀核心的 Library.folders。
/// - 不為了數量多讀一次整個音樂庫：專輯頁或藝人頁讀好時（AlbumsController）直接用它的資料；
///   停在別的頁時只讀專輯清單（LibraryQuery::albums），曲目總數啟動時用核心的 Library.trackCount，
///   所以這時 tracks 仍是 -1。
/// - 掃描完成時更新；掃描中由畫面定時呼叫 refresh()，只數還沒算到的曲目。
/// 執行緒：只在 UI 執行緒使用；讀取在自己的工作執行緒，結果以 queued 呼叫交回。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class LibraryCounts : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(LibraryCounts)
    QML_SINGLETON
    Q_PROPERTY(int albums READ albums NOTIFY changed)
    /// 專輯藝人的分組數（和藝人頁左欄相同，不含「全部藝人」）。
    Q_PROPERTY(int artists READ artists NOTIFY changed)
    Q_PROPERTY(int tracks READ tracks NOTIFY changed)

public:
    /// 要在 albums 之後建立：掃描完成時先由它決定要不要重讀。
    LibraryCounts(LibraryQuery& library, AlbumsController& albums, QObject* parent = nullptr);
    /// 等工作執行緒結束（同 shutdown()）。
    ~LibraryCounts() override;

    int albums() const { return m_albumCount; }
    int artists() const { return m_artistCount; }
    int tracks() const { return m_trackCount; }

    /// 側欄第一次顯示：等一輪事件，讓目前的頁面先決定要不要讀整個音樂庫。
    Q_INVOKABLE void load();
    /// 掃描中定時呼叫；正在讀或剛更新過時略過。
    Q_INVOKABLE void refresh();

    /// 模組停止時：丟掉排隊中的讀取、等正在讀的結束。之後不再更新。
    void shutdown();

    static void setInstance(LibraryCounts* instance);
    static LibraryCounts* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();

private:
    enum class Tracks {
        Skip,   ///< 不數曲目
        Resume, ///< 從已知的數量接著數（掃描中只會變多）
        Recount ///< 重新數（掃描完成，可能變少）
    };
    void read(Tracks mode);
    void takeFromAlbums();
    /// trackCount 是 -1 時保留原本的曲目數。
    void apply(int albumCount, int artistCount, int trackCount);

    LibraryQuery& m_library;
    AlbumsController& m_albums;
    int m_albumCount = -1;
    int m_artistCount = -1;
    int m_trackCount = -1;
    bool m_busy = false;
    QElapsedTimer m_sinceUpdate;
    std::shared_ptr<std::atomic<quint64>> m_generation = std::make_shared<std::atomic<quint64>>(0);
    // 最後宣告、最先解構：解構時先等讀取結束
    QThreadPool m_pool;
};

} // namespace auralis::mod::lib
