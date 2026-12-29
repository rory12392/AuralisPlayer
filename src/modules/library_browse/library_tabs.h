#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
} // namespace auralis

namespace auralis::mod::lib {

/// 音樂庫頁的分頁（畫面規格 S-21，T-200，AC-10-7），由側欄的四列切換（T-232），
/// QML 以單例 LibraryTabs 取用。
/// - tab：目前的分頁（albums／artists／folders／tracks），存 LIB/tab，重新啟動後保留；
///   沒存過或值不認得時是 albums。
/// - 四頁是同一個側欄頁 library（開頁參數 tab）；
///   舊的頁面 id library/albums 等是別名（tabForPage）。
/// - 換分頁一律用 Navigator.open，tab 由 follow 跟著目前的頁面改。
/// - 專輯分頁開專輯詳細頁前記下捲動位置，返回時取一次（takeAlbumsScroll）。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class LibraryTabs : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(LibraryTabs)
    QML_SINGLETON
    Q_PROPERTY(QString tab READ tab WRITE setTab NOTIFY tabChanged)
    Q_PROPERTY(int index READ index NOTIFY tabChanged)
    Q_PROPERTY(QStringList tabs READ tabs CONSTANT)

public:
    /// settings 為 nullptr 時只記在記憶體（測試用）。
    explicit LibraryTabs(ModuleSettings* settings, QObject* parent = nullptr);

    QString tab() const { return m_tab; }
    /// 不認得的分頁不理。
    void setTab(const QString& tab);
    int index() const;
    static QStringList tabs();

    /// 目前分頁往後（step 1）或往前（step -1）的分頁，循環（Ctrl+Tab／Ctrl+Shift+Tab）。
    Q_INVOKABLE QString nextTab(int step) const;
    /// 這個頁面 id 與開頁參數要開的分頁：舊 id 的別名、library 的 tab 參數；
    /// 空字串＝不指定（library 沒帶 tab 時照上次的分頁），或不是音樂庫的分頁。
    Q_INVOKABLE QString tabForPage(const QString& pageId, const QVariantMap& params) const;
    /// library 或四個舊 id 之一（不含專輯詳細頁 library/album）。
    Q_INVOKABLE bool isLibraryPage(const QString& pageId) const;
    /// 目前的頁面換成這一頁：tab 改成它的分頁，回傳 tab；不是音樂庫頁時 tab 不動、回傳空字串。
    /// Navigator 只記頁與參數，所以這裡自己記一份走過的頁面：
    /// 返回到沒帶 tab 的 library 時也回到當時的分頁。同一頁重複呼叫沒有作用。
    Q_INVOKABLE QString follow(const QString& pageId, const QVariantMap& params);

    /// 開專輯詳細頁前記下專輯分頁的捲動位置（contentY）。
    Q_INVOKABLE void setAlbumsScroll(qreal contentY) { m_albumsScroll = contentY; }
    /// 取出記下的捲動位置並清掉；沒有時回傳負數。
    Q_INVOKABLE qreal takeAlbumsScroll();

    /// 「前往藝人」的 request 參數（每次不同）要不要套用：和上次套用的相同時回傳 false，
    /// 藝人頁重新建立時才不會蓋掉使用者改選的藝人；沒帶（無效的 QVariant）時每次都套用。
    Q_INVOKABLE bool takeArtistRequest(const QVariant& request);

    /// 模組 start() 時設定、stop() 之後清掉；QML 引擎取單例時用它。
    static void setInstance(LibraryTabs* instance);
    static LibraryTabs* create(QQmlEngine*, QJSEngine*);

signals:
    void tabChanged();

private:
    struct Visit {
        QString pageId;
        QVariantMap params;
        QString tab; ///< 離開時的分頁
    };

    ModuleSettings* m_settings;
    QString m_tab;
    QList<Visit> m_visits; ///< 最後一筆是目前的頁面
    qreal m_albumsScroll = -1;
    QVariant m_artistRequest;
};

} // namespace auralis::mod::lib
